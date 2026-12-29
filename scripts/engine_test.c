#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <errno.h>
#include <pthread.h>

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int raised;
} Signal;

static int hold_retries;
static int backoffs;
static Signal retrying = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static Signal blocked = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };

static void raise_signal(Signal *s) {
    pthread_mutex_lock(&s->mu);
    s->raised++;
    pthread_cond_signal(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

static void await_signal(Signal *s) {
    pthread_mutex_lock(&s->mu);
    while (!s->raised) pthread_cond_wait(&s->cv, &s->mu);
    s->raised--;
    pthread_mutex_unlock(&s->mu);
}

static int fake_timedwait(pthread_cond_t *cv, pthread_mutex_t *mu, const struct timespec *at) {
    (void)at;
    backoffs++;
    if (!hold_retries) return ETIMEDOUT;
    raise_signal(&retrying);
    return pthread_cond_wait(cv, mu);
}

#define pthread_cond_timedwait fake_timedwait
#include "engine.c"
#undef NDEBUG
#include <assert.h>
#include <libavutil/time.h>

#define RUNS 21
#define TONE_MS 1000
#define TONE_FRAMES (BYM_RATE * TONE_MS / 1000)

static char tone[256];

struct BymSink {
    BymStop stop;
};

static struct {
    int opens, writes, fail_at, fail_from, refuse_open, block_at, held, flushes;
    int64_t latency, frames, first_pcm_us, lost_us, back_us;
} fake;

BymSink *bym_sink_open(int32_t rate, BymStop stop, char *err, int32_t cap) {
    (void)rate;
    fake.opens++;
    if (fake.refuse_open) {
        snprintf(err, (size_t)cap, "no device");
        return NULL;
    }
    BymSink *s = calloc(1, sizeof(*s));
    s->stop = stop;
    return s;
}

static int32_t block_until_stopped(BymSink *s) {
    raise_signal(&blocked);
    while (!s->stop.callback(s->stop.opaque)) sched_yield();
    return -1;
}

static int32_t lose_device(void) {
    fake.lost_us = av_gettime_relative();
    return -1;
}

static void stamp_pcm(void) {
    int64_t now = av_gettime_relative();
    if (!fake.first_pcm_us) fake.first_pcm_us = now;
    if (fake.lost_us && !fake.back_us) fake.back_us = now;
}

int32_t bym_sink_write(BymSink *s, const float *pcm, int32_t frames, char *err, int32_t cap) {
    (void)pcm;
    (void)err;
    (void)cap;
    fake.writes++;
    if (fake.writes == fake.block_at) return block_until_stopped(s);
    if (fake.writes == fake.fail_at || (fake.fail_from && fake.writes >= fake.fail_from)) return lose_device();
    stamp_pcm();
    fake.frames += frames;
    return 0;
}

int64_t bym_sink_latency_ms(BymSink *s) { return s ? fake.latency : 0; }
void bym_sink_warm(void) {}
void bym_sink_hold(BymSink *s, int32_t on) { (void)s; fake.held = on; }
void bym_sink_wake(BymSink *s) { (void)s; }
void bym_sink_drain(BymSink *s) { (void)s; }
void bym_sink_flush(BymSink *s) { (void)s; fake.flushes++; }
void bym_sink_close(BymSink *s) { free(s); }

static void write_tone(const char *dir) {
    static int16_t pcm[TONE_FRAMES * 2];
    struct {
        uint32_t riff, size, wave, fmt, fmt_size;
        uint16_t format, channels;
        uint32_t rate, byte_rate;
        uint16_t align, bits;
        uint32_t data, data_size;
    } head = {
        MKTAG('R', 'I', 'F', 'F'), 36 + sizeof(pcm), MKTAG('W', 'A', 'V', 'E'), MKTAG('f', 'm', 't', ' '), 16,
        1, 2, BYM_RATE, BYM_RATE * 4, 4, 16, MKTAG('d', 'a', 't', 'a'), sizeof(pcm),
    };
    for (int i = 0; i < TONE_FRAMES * 2; i++) pcm[i] = (int16_t)(i / 2 % 96 * 100);
    snprintf(tone, sizeof(tone), "%s/tone.wav", dir);
    FILE *f = fopen(tone, "wb");
    assert(f && fwrite(&head, sizeof(head), 1, f) == 1 && fwrite(pcm, sizeof(pcm), 1, f) == 1);
    assert(fclose(f) == 0);
}

static BymEngine *load(const char *path) {
    BymEngine *e = bym_create(0);
    assert(e && bym_load(e, path, "") == 0);
    return e;
}

static void expect_end(BymEngine *e, int state, int failure, int64_t pos) {
    assert(bym_wait_done(e) == state);
    assert(bym_failure(e) == failure);
    assert(bym_pos_ms(e) == pos);
    bym_destroy(e);
}

static void a_lost_device_reopens_and_replays(void) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_at = 3;
    expect_end(load(tone), BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    assert(fake.opens == 2 && fake.frames > TONE_FRAMES - BYM_RATE / 1000);
}

static void a_dead_device_gives_up_where_it_was_heard(void) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_from = 4;
    fake.latency = 20;
    BymEngine *e = load(tone);
    assert(bym_wait_done(e) == BYM_FAILED);
    int64_t pos = bym_pos_ms(e);
    int64_t written_ms = fake.frames * 1000 / BYM_RATE;
    assert(pos > 0 && llabs(pos - (written_ms - fake.latency)) <= 1);
    expect_end(e, BYM_FAILED, BYM_FAILURE_OUTPUT, pos);
    assert(fake.opens == BYM_OUTPUT_TRIES);
}

static void a_missing_device_reports_output(void) {
    memset(&fake, 0, sizeof(fake));
    fake.refuse_open = 1;
    BymEngine *e = load(tone);
    bym_wait_done(e);
    uint8_t why[32];
    bym_last_error(e, why, sizeof(why));
    assert(strcmp((char *)why, "no device") == 0);
    expect_end(e, BYM_FAILED, BYM_FAILURE_OUTPUT, 0);
    assert(fake.opens == BYM_OUTPUT_TRIES);
}

static void stop_interrupts_a_blocked_write(void) {
    memset(&fake, 0, sizeof(fake));
    fake.block_at = 1;
    BymEngine *e = load(tone);
    await_signal(&blocked);
    bym_stop(e);
    expect_end(e, BYM_STOPPED, BYM_FAILURE_NONE, 0);
    assert(fake.opens == 1);
}

static void pause_holds_sink_immediately_and_wakes_waiter(void) {
    memset(&fake, 0, sizeof(fake));
    fake.block_at = 2;
    BymEngine *e = load(tone);
    await_signal(&blocked);
    uint64_t seq = bym_state_seq(e);
    bym_set_paused(e, 1);
    assert(fake.held == 1 && bym_state(e) == BYM_PAUSED);
    assert(bym_wait_change(e, seq) > seq);
    bym_unwatch(e);
    assert(bym_wait_change(e, bym_state_seq(e)) == 0);
    bym_stop(e);
    assert(bym_wait_done(e) == BYM_STOPPED && bym_failure(e) == BYM_FAILURE_NONE);
    bym_destroy(e);
}

static void a_new_song_interrupts_output_retries(void) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_at = 1;
    hold_retries = 1;
    BymEngine *e = load(tone);
    await_signal(&retrying);
    assert(bym_load(e, tone, "") == 0);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    hold_retries = 0;
}

static void quit_interrupts_output_retries(void) {
    memset(&fake, 0, sizeof(fake));
    fake.refuse_open = 1;
    hold_retries = 1;
    BymEngine *e = load(tone);
    await_signal(&retrying);
    bym_destroy(e);
    hold_retries = 0;
}

static void expect_undecodable(const char *dir, const uint8_t *head, size_t head_len, int copies) {
    char path[256];
    snprintf(path, sizeof(path), "%s/unreadable", dir);
    FILE *f = fopen(path, "wb");
    assert(f);
    uint8_t body[64];
    memset(body, 0xFF, sizeof(body));
    memcpy(body, head, head_len);
    for (int i = 0; i < copies; i++) fwrite(body, 1, sizeof(body), f);
    fclose(f);
    expect_end(load(path), BYM_FAILED, BYM_FAILURE_DECODE, 0);
}

static void unreadable_audio_reports_decode(const char *dir) {
    memset(&fake, 0, sizeof(fake));
    static const uint8_t adts[7] = { 0xFF, 0xF1, 0x50, 0x80, 0x08, 0x1F, 0xFC };
    expect_undecodable(dir, (const uint8_t *)"plain", 5, 4);
    expect_undecodable(dir, adts, sizeof(adts), 400);
}

static int by_size(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a;
    int64_t y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

static void report(const char *name, int64_t *us) {
    qsort(us, RUNS, sizeof(*us), by_size);
    printf("%s: median %lld us, max %lld us (%d runs)\n", name, (long long)us[RUNS / 2], (long long)us[RUNS - 1], RUNS);
}

static int64_t play_fixture(BymEngine *e, int fail_at) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_at = fail_at;
    int64_t asked_us = av_gettime_relative();
    assert(bym_load(e, tone, "") == 0);
    assert(bym_wait_done(e) == BYM_ENDED);
    return asked_us;
}

static void measure_latency(void) {
    int64_t play[RUNS], recovery[RUNS];
    BymEngine *e = load(tone);
    bym_wait_done(e);
    backoffs = 0;
    for (int i = 0; i < RUNS; i++) {
        int64_t asked_us = play_fixture(e, 0);
        play[i] = fake.first_pcm_us - asked_us;
        play_fixture(e, 3);
        assert(fake.opens == 1 && fake.back_us >= fake.lost_us && fake.frames > TONE_FRAMES - BYM_RATE / 1000);
        recovery[i] = fake.back_us - fake.lost_us;
    }
    assert(backoffs == 0);
    bym_destroy(e);
    report("play to first PCM", play);
    report("lost output to next PCM", recovery);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    write_tone(argv[1]);
    a_lost_device_reopens_and_replays();
    a_dead_device_gives_up_where_it_was_heard();
    a_missing_device_reports_output();
    stop_interrupts_a_blocked_write();
    pause_holds_sink_immediately_and_wakes_waiter();
    a_new_song_interrupts_output_retries();
    quit_interrupts_output_retries();
    unreadable_audio_reports_decode(argv[1]);
    measure_latency();
    return 0;
}
