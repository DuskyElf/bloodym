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
static Signal gated = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static Signal released = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };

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

#ifdef __linux__
#include <stdatomic.h>
#include <sys/resource.h>

static atomic_int asked_nice;

static int fake_setpriority(int which, id_t who, int nice_value) {
    if (which == PRIO_PROCESS && who == 0) atomic_store(&asked_nice, nice_value);
    return 0;
}

#define setpriority fake_setpriority
#endif
#define pthread_cond_timedwait fake_timedwait
#include "engine.c"
#undef NDEBUG
#include <assert.h>
#include <libavutil/time.h>
#include <math.h>

#define RUNS 21
#define TONE_MS 1000
#define TONE_FRAMES (BYM_RATE * TONE_MS / 1000)
#define CD_RATE 44100
#define TOP_RATE 384000
#define SLICE (BYM_RATE / 100)
#define SIX_DB_DOWN 0.501187f

static char tone[256];
static char resampled_tone[256];
static char first_half[256];
static char second_half[256];
static float heard_pcm[TOP_RATE * 2];

struct BymSink {
    BymStop stop;
    int32_t rate;
    int32_t has_room;
};

static struct {
    int opens, writes, fail_at, fail_from, refuse_open, block_at, gate_at, held, flushes, drains, closes;
    int32_t device_rate, only_rate, room;
    int64_t latency, frames, kept, first_pcm_us, lost_us, back_us;
} fake;

int32_t bym_sink_device_rate(void) { return fake.device_rate; }
int32_t bym_sink_rate(BymSink *s) { return s ? s->rate : 0; }

static void reset_fake(void) {
    memset(&fake, 0, sizeof(fake));
    fake.device_rate = BYM_RATE;
}

BymSink *bym_sink_open(int32_t rate, BymStop stop, char *err, int32_t cap) {
    fake.opens++;
    if (fake.refuse_open) {
        snprintf(err, (size_t)cap, "no device");
        return NULL;
    }
    BymSink *s = calloc(1, sizeof(*s));
    s->stop = stop;
    s->rate = fake.only_rate ? fake.only_rate : rate;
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

static void keep_pcm(const float *pcm, int32_t frames) {
    assert(fake.kept + frames <= TOP_RATE);
    memcpy(heard_pcm + fake.kept * 2, pcm, (size_t)frames * 2 * sizeof(float));
    fake.kept += frames;
    fake.frames += frames;
}

static void pass_gate(void) {
    if (fake.writes != fake.gate_at) return;
    raise_signal(&gated);
    await_signal(&released);
}

static int32_t await_room(BymSink *s) {
    if (s->has_room) return 0;
    fake.writes++;
    pass_gate();
    if (fake.writes == fake.block_at) return block_until_stopped(s);
    if (fake.writes == fake.fail_at || (fake.fail_from && fake.writes >= fake.fail_from)) return lose_device();
    s->has_room = 1;
    return 0;
}

int32_t bym_sink_ready(BymSink *s, int32_t frames) {
    if (await_room(s) < 0) return -1;
    return fake.room && fake.room < frames ? fake.room : frames;
}

int32_t bym_sink_write(BymSink *s, const float *pcm, int32_t frames, char *err, int32_t cap) {
    (void)err;
    (void)cap;
    if (await_room(s) < 0) return -1;
    s->has_room = 0;
    stamp_pcm();
    keep_pcm(pcm, frames);
    return 0;
}

int64_t bym_sink_latency_ms(BymSink *s) { return s ? fake.latency : 0; }
void bym_sink_warm(void) {}
void bym_sink_hold(BymSink *s, int32_t on) { (void)s; fake.held = on; }
void bym_sink_wake(BymSink *s) { (void)s; }
void bym_sink_drain(BymSink *s) { (void)s; fake.drains++; }
void bym_sink_flush(BymSink *s) {
    (void)s;
    fake.flushes++;
    fake.kept = 0;
}
void bym_sink_close(BymSink *s) {
    fake.closes++;
    free(s);
}

static int16_t tone_sample(int32_t frame) { return (int16_t)(frame % 9600 * 3 - 14400); }

static void write_tone(char *path, const char *dir, const char *name, uint32_t rate, int32_t from, int32_t frames) {
    static int16_t pcm[TONE_FRAMES * 2];
    uint32_t size = (uint32_t)frames * 4;
    struct {
        uint32_t riff, size, wave, fmt, fmt_size;
        uint16_t format, channels;
        uint32_t rate, byte_rate;
        uint16_t align, bits;
        uint32_t data, data_size;
    } head = {
        MKTAG('R', 'I', 'F', 'F'), 36 + size, MKTAG('W', 'A', 'V', 'E'), MKTAG('f', 'm', 't', ' '), 16,
        1, 2, rate, rate * 4, 4, 16, MKTAG('d', 'a', 't', 'a'), size,
    };
    for (int32_t i = 0; i < frames * 2; i++) pcm[i] = tone_sample(from + i / 2);
    snprintf(path, sizeof(tone), "%s/%s.wav", dir, name);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(&head, sizeof(head), 1, f) == 1 && fwrite(pcm, size, 1, f) == 1);
    assert(fclose(f) == 0);
}

typedef struct {
    int64_t state, failure, pos, dur, frames, track, rate;
} Seen;

static Seen look(BymEngine *e) {
    int64_t out[BYM_SNAP_LEN];
    bym_snapshot(e, out);
    return (Seen){
        out[BYM_SNAP_STATE], out[BYM_SNAP_FAILURE], out[BYM_SNAP_POS], out[BYM_SNAP_DUR],
        out[BYM_SNAP_FRAMES], out[BYM_SNAP_TRACK], out[BYM_SNAP_RATE],
    };
}

static BymEngine *load(const char *path) {
    BymEngine *e = bym_create(0);
    assert(e && bym_load(e, path, "") == 0);
    return e;
}

static void expect_end(BymEngine *e, int state, int failure, int64_t pos) {
    assert(bym_wait_done(e) == state);
    assert(look(e).failure == failure);
    assert(look(e).pos == pos);
    bym_destroy(e);
}

static void a_resampled_song_plays_to_its_last_frame(void) {
    reset_fake();
    expect_end(load(resampled_tone), BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    printf("44.1 kHz second: %lld of %d frames\n", (long long)fake.frames, TONE_FRAMES);
    assert(fake.frames == TONE_FRAMES);
}

static BymEngine *load_gated(const char *path, int gate_at, int64_t latency) {
    reset_fake();
    fake.gate_at = gate_at;
    fake.latency = latency;
    BymEngine *e = bym_create(0);
    bym_set_volume(e, 100, 0);
    assert(bym_load(e, path, "") == 0);
    await_signal(&gated);
    return e;
}

static void a_seek_leaves_nothing_in_the_resampler(void) {
    BymEngine *e = load_gated(resampled_tone, 3, 0);
    bym_seek_ms(e, 0, 0);
    raise_signal(&released);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    printf("44.1 kHz second after a seek: %lld of %d frames\n", (long long)fake.kept, TONE_FRAMES);
    assert(fake.flushes == 1 && fake.kept == TONE_FRAMES);
}

static void await_ready(BymEngine *e) {
    pthread_mutex_lock(&e->mu);
    while (!e->next_ready) pthread_cond_wait(&e->cv, &e->mu);
    pthread_mutex_unlock(&e->mu);
}

static void await_opened_or_dropped(BymEngine *e) {
    pthread_mutex_lock(&e->mu);
    while (e->has_next_job || (e->next && !e->next_ready && !has_dropped_next(e))) pthread_cond_wait(&e->cv, &e->mu);
    pthread_mutex_unlock(&e->mu);
}

static BymEngine *load_pair(int64_t latency) {
    BymEngine *e = load_gated(first_half, 1, latency);
    bym_prepare(e, 7, second_half, "");
    await_ready(e);
    return e;
}

static void release_until(int write) {
    fake.gate_at = write;
    raise_signal(&released);
    await_signal(&gated);
}

static void expect_whole_tone(void) {
    assert(fake.kept == TONE_FRAMES);
    for (int32_t i = 0; i < TONE_FRAMES * 2; i++) assert(heard_pcm[i] == (float)tone_sample(i / 2) / 32768.0f);
}

static int writes_of_first_half(void) {
    reset_fake();
    expect_end(load(first_half), BYM_ENDED, BYM_FAILURE_NONE, TONE_MS / 2);
    return fake.writes;
}

static void a_ready_song_follows_without_a_gap(void) {
    BymEngine *e = load_pair(0);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED);
    Seen last = look(e);
    assert(last.track == 7 && last.pos == TONE_MS / 2 && last.dur == TONE_MS / 2);
    bym_destroy(e);
    expect_whole_tone();
    assert(fake.opens == 1 && fake.flushes == 0 && fake.drains == 1);
}

static BymEngine *hold_at_boundary(int split) {
    BymEngine *e = load_pair(100);
    release_until(split + 2);
    Seen now = look(e);
    assert(now.state == BYM_PLAYING && now.track == 0 && now.pos >= 400 && now.pos < 500);
    return e;
}

static void the_next_song_shows_only_once_it_is_heard(int split) {
    BymEngine *e = hold_at_boundary(split);
    uint64_t seq = bym_state_seq(e);
    fake.gate_at = 0;
    raise_signal(&released);
    assert(bym_wait_change(e, seq) > seq && look(e).track == 7);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS / 2);
    expect_whole_tone();
}

static void a_seek_at_the_boundary_stays_in_the_song_that_is_heard(int split) {
    BymEngine *e = hold_at_boundary(split);
    bym_seek_ms(e, 7, 50);
    assert(look(e).pos >= 400);
    bym_seek_ms(e, 0, 0);
    release_until(split + 4);
    assert(look(e).track == 0 && look(e).pos < 400 && fake.flushes == 1);
    await_ready(e);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED && look(e).track == 7);
    bym_destroy(e);
    expect_whole_tone();
    assert(fake.opens == 1);
}

static void a_device_lost_at_the_boundary_replays_what_was_not_heard(int split) {
    BymEngine *e = hold_at_boundary(split);
    fake.fail_at = split + 2;
    fake.gate_at = split + 3;
    raise_signal(&released);
    await_signal(&gated);
    assert(look(e).track == 0 && fake.opens == 2);
    await_ready(e);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED && look(e).track == 7);
    bym_destroy(e);
}

static void a_pause_at_the_boundary_holds_and_resumes(int split) {
    BymEngine *e = hold_at_boundary(split);
    bym_set_paused(e, 1);
    assert(look(e).state == BYM_PAUSED && look(e).track == 0 && fake.held == 1);
    raise_signal(&released);
    bym_set_paused(e, 0);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS / 2);
    expect_whole_tone();
    assert(fake.held == 0 && fake.flushes == 0);
}

static void a_stop_at_the_boundary_stops_both_songs(int split) {
    BymEngine *e = hold_at_boundary(split);
    bym_stop(e);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_STOPPED);
    bym_destroy(e);
}

static void expect_only_first_half(BymEngine *e) {
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED && look(e).track == 0);
    bym_destroy(e);
    assert(fake.frames == TONE_FRAMES / 2 && fake.drains == 1);
}

static void a_withdrawn_or_broken_next_song_ends_as_before(void) {
    BymEngine *e = load_pair(0);
    bym_prepare(e, 0, "", "");
    expect_only_first_half(e);
    e = load_gated(first_half, 1, 0);
    bym_prepare(e, 7, "missing.wav", "");
    await_opened_or_dropped(e);
    expect_only_first_half(e);
}

static void the_last_song_prepared_is_the_one_that_follows(void) {
    BymEngine *e = load_pair(0);
    bym_prepare(e, 8, resampled_tone, "");
    await_ready(e);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED && look(e).track == 8 && look(e).dur == TONE_MS);
    bym_destroy(e);
    assert(fake.frames == TONE_FRAMES / 2 + TONE_FRAMES && fake.opens == 1);
}

static void check_boundary(void) {
    int split = writes_of_first_half();
    a_ready_song_follows_without_a_gap();
    the_next_song_shows_only_once_it_is_heard(split);
    a_seek_at_the_boundary_stays_in_the_song_that_is_heard(split);
    a_device_lost_at_the_boundary_replays_what_was_not_heard(split);
    a_pause_at_the_boundary_holds_and_resumes(split);
    a_stop_at_the_boundary_stops_both_songs(split);
    a_withdrawn_or_broken_next_song_ends_as_before();
    the_last_song_prepared_is_the_one_that_follows();
}

static BymEngine *engine_at_full_volume(void) {
    BymEngine *e = bym_create(0);
    assert(e);
    bym_set_volume(e, 100, 0);
    bym_set_audio(e, 1, 1, BYM_EQ_FLAT, BYM_XFEED_OFF);
    return e;
}

static void expect_samples(int64_t at, int32_t from, int32_t count, float gain) {
    assert(at >= 0 && at + count <= fake.kept);
    for (int32_t i = 0; i < count * 2; i++) {
        float want = (float)tone_sample(from + i / 2) / 32768.0f * gain;
        assert(gain == 1.0f ? heard_pcm[at * 2 + i] == want : fabsf(heard_pcm[at * 2 + i] - want) < 1e-6f);
    }
}

static void expect_output(BymEngine *e, int64_t rate) {
    assert(look(e).rate == rate);
}

static void expect_untouched_cd(BymEngine *e) {
    assert(bym_load(e, resampled_tone, "") == 0);
    assert(bym_wait_done(e) == BYM_ENDED);
    expect_output(e, CD_RATE);
    bym_destroy(e);
    assert(fake.frames == CD_RATE && fake.opens == 1);
    expect_samples(0, 0, CD_RATE, 1.0f);
}

static void a_matching_output_rate_never_resamples(void) {
    int32_t device_rates[] = { 0, CD_RATE };
    for (int i = 0; i < 2; i++) {
        reset_fake();
        fake.device_rate = device_rates[i];
        expect_untouched_cd(engine_at_full_volume());
    }
}

static void a_sink_at_another_rate_is_followed(void) {
    reset_fake();
    fake.device_rate = CD_RATE;
    fake.only_rate = BYM_RATE;
    BymEngine *e = engine_at_full_volume();
    assert(bym_load(e, resampled_tone, "") == 0);
    assert(bym_wait_done(e) == BYM_ENDED);
    expect_output(e, BYM_RATE);
    bym_destroy(e);
    assert(fake.frames == TONE_FRAMES && fake.opens == 1);
}

static int32_t is_near_wrap(double at) {
    double in_ramp = fmod(at, 9600);
    return in_ramp < 64 || in_ramp > 9600 - 64 || at > CD_RATE - 64;
}

static void a_large_upsample_loses_nothing(void) {
    reset_fake();
    fake.device_rate = TOP_RATE;
    BymEngine *e = engine_at_full_volume();
    assert(bym_load(e, resampled_tone, "") == 0);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    printf("44.1 kHz second at 384 kHz: %lld of %d frames in %d writes\n", (long long)fake.kept, TOP_RATE, fake.writes);
    assert(fake.kept == TOP_RATE);
    for (int32_t i = 0; i < TOP_RATE; i++) {
        double at = (double)i * CD_RATE / TOP_RATE;
        double want = (fmod(at, 9600) * 3 - 14400) / 32768;
        assert(is_near_wrap(at) || fabs(heard_pcm[i * 2] - want) < 1e-3);
    }
}

static void play_loud(int32_t normalize, float gain) {
    reset_fake();
    BymEngine *e = engine_at_full_volume();
    bym_set_audio(e, normalize, 1, BYM_EQ_FLAT, BYM_XFEED_OFF);
    assert(bym_load_track(e, tone, "", 6000, 1) == 0);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    assert(fake.kept == TONE_FRAMES);
    expect_samples(0, 0, TONE_FRAMES, gain);
}

static void a_loud_song_is_turned_down_only_when_normalizing(void) {
    play_loud(1, SIX_DB_DOWN);
    play_loud(0, 1.0f);
}

static void a_loud_next_song_is_turned_down_without_a_gap(void) {
    BymEngine *e = load_gated(first_half, 1, 0);
    bym_prepare_track(e, 7, second_half, "", 6000, 1);
    await_ready(e);
    raise_signal(&released);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS / 2);
    assert(fake.kept == TONE_FRAMES && fake.opens == 1 && fake.drains == 1);
    expect_samples(0, 0, TONE_FRAMES / 2, 1.0f);
    int32_t settled = TONE_FRAMES / 2 + BYM_RATE / 10;
    expect_samples(settled, settled, TONE_FRAMES - settled, SIX_DB_DOWN);
}

static int32_t differs_between(int64_t from, int64_t to) {
    int32_t changed = 0;
    for (int64_t i = from; i < to; i++) changed += heard_pcm[i * 2] != (float)tone_sample((int32_t)i) / 32768.0f;
    return changed;
}

static BymEngine *load_into_a_full_sink(void) {
    BymEngine *e = load_gated(tone, 3, 0);
    fake.room = SLICE;
    return e;
}

static void expect_change_from(BymEngine *e, int32_t before) {
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    assert(fake.kept == TONE_FRAMES && fake.opens == 1 && fake.flushes == 0);
    expect_samples(0, 0, before, 1.0f);
    assert(differs_between(before, before + SLICE) > SLICE / 2);
    assert(differs_between(before, fake.kept) > TONE_FRAMES / 2);
}

static void hear_change(int32_t eq_preset, int32_t crossfeed) {
    BymEngine *e = load_into_a_full_sink();
    int32_t before = (int32_t)fake.kept;
    bym_set_audio(e, 1, 1, eq_preset, crossfeed);
    raise_signal(&released);
    expect_change_from(e, before);
}

static void hear_mute(void) {
    BymEngine *e = load_into_a_full_sink();
    int32_t before = (int32_t)fake.kept;
    bym_set_volume(e, 100, 1);
    raise_signal(&released);
    expect_change_from(e, before);
}

static void a_change_made_while_the_sink_is_full_is_heard_next(void) {
    hear_change(BYM_EQ_WARM, BYM_XFEED_OFF);
    hear_change(BYM_EQ_FLAT, BYM_XFEED_CMOY);
    hear_mute();
}

static void set_boost(BymEngine *e, int32_t gain_tenths, int32_t count) {
    int32_t packed[BYM_EQ_BANDS * 4] = { BYM_BAND_LOW_SHELF, 100, gain_tenths, 70 };
    bym_set_eq_bands(e, packed, count);
}

static void custom_bands_apply_while_playing(void) {
    BymEngine *e = load_into_a_full_sink();
    int32_t before = (int32_t)fake.kept;
    set_boost(e, 60, BYM_EQ_BANDS);
    bym_set_audio(e, 1, 1, BYM_EQ_CUSTOM, BYM_XFEED_OFF);
    raise_signal(&released);
    for (int32_t i = 0; i < 200; i++) set_boost(e, 60 + i % 60, BYM_EQ_BANDS);
    expect_change_from(e, before);
}

static void malformed_bands_are_ignored(void) {
    reset_fake();
    BymEngine *e = engine_at_full_volume();
    set_boost(e, 120, BYM_EQ_BANDS - 1);
    bym_set_eq_bands(e, NULL, BYM_EQ_BANDS);
    set_boost(NULL, 120, BYM_EQ_BANDS);
    bym_set_audio(e, 1, 1, BYM_EQ_CUSTOM, BYM_XFEED_OFF);
    assert(bym_load(e, tone, "") == 0);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    expect_samples(0, 0, TONE_FRAMES, 1.0f);
}

static void a_next_song_at_another_rate_follows_on_a_new_sink(void) {
    reset_fake();
    fake.device_rate = 0;
    fake.gate_at = 1;
    BymEngine *e = engine_at_full_volume();
    assert(bym_load(e, first_half, "") == 0);
    await_signal(&gated);
    expect_output(e, BYM_RATE);
    bym_prepare_track(e, 7, resampled_tone, "", 6000, 1);
    await_ready(e);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED);
    expect_output(e, CD_RATE);
    assert(look(e).track == 7 && look(e).dur == TONE_MS);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    assert(fake.opens == 2 && fake.drains == 2 && fake.flushes == 0);
    assert(fake.kept == TONE_FRAMES / 2 + CD_RATE);
    expect_samples(0, 0, TONE_FRAMES / 2, 1.0f);
    expect_samples(TONE_FRAMES / 2, 0, CD_RATE, SIX_DB_DOWN);
}

static void check_output_rates(void) {
    a_matching_output_rate_never_resamples();
    a_sink_at_another_rate_is_followed();
    a_large_upsample_loses_nothing();
    a_next_song_at_another_rate_follows_on_a_new_sink();
}

static void check_sound(void) {
    a_loud_song_is_turned_down_only_when_normalizing();
    a_loud_next_song_is_turned_down_without_a_gap();
    a_change_made_while_the_sink_is_full_is_heard_next();
    custom_bands_apply_while_playing();
    malformed_bands_are_ignored();
}

static void a_lost_device_reopens_and_replays(void) {
    reset_fake();
    fake.fail_at = 3;
    expect_end(load(tone), BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    assert(fake.opens == 2 && fake.frames > TONE_FRAMES - BYM_RATE / 1000);
}

static void a_replacement_device_plays_at_its_own_rate(void) {
    BymEngine *e = load_gated(resampled_tone, 3, 0);
    expect_output(e, BYM_RATE);
    fake.device_rate = CD_RATE;
    fake.fail_at = 3;
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED);
    expect_output(e, CD_RATE);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    assert(fake.opens == 2 && fake.closes == 2);
    expect_samples(fake.kept - CD_RATE / 2, CD_RATE / 2, CD_RATE / 2, 1.0f);
}

static void a_dead_device_gives_up_where_it_was_heard(void) {
    reset_fake();
    fake.fail_from = 4;
    fake.latency = 20;
    BymEngine *e = load(tone);
    assert(bym_wait_done(e) == BYM_FAILED);
    int64_t pos = look(e).pos;
    int64_t written_ms = fake.frames * 1000 / BYM_RATE;
    assert(pos > 0 && llabs(pos - (written_ms - fake.latency)) <= 1);
    expect_end(e, BYM_FAILED, BYM_FAILURE_OUTPUT, pos);
    assert(fake.opens == BYM_OUTPUT_TRIES);
}

static void a_missing_device_reports_output(void) {
    reset_fake();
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
    reset_fake();
    fake.block_at = 1;
    BymEngine *e = load(tone);
    await_signal(&blocked);
    bym_stop(e);
    expect_end(e, BYM_STOPPED, BYM_FAILURE_NONE, 0);
    assert(fake.opens == 1);
}

static void pause_holds_sink_immediately_and_wakes_waiter(void) {
    reset_fake();
    fake.block_at = 2;
    BymEngine *e = load(tone);
    await_signal(&blocked);
    uint64_t seq = bym_state_seq(e);
    bym_set_paused(e, 1);
    assert(fake.held == 1 && look(e).state == BYM_PAUSED);
    assert(bym_wait_change(e, seq) > seq);
    bym_unwatch(e);
    assert(bym_wait_change(e, bym_state_seq(e)) == 0);
    bym_stop(e);
    assert(bym_wait_done(e) == BYM_STOPPED && look(e).failure == BYM_FAILURE_NONE);
    bym_destroy(e);
}

static void a_new_song_interrupts_output_retries(void) {
    reset_fake();
    fake.fail_at = 1;
    hold_retries = 1;
    BymEngine *e = load(tone);
    await_signal(&retrying);
    assert(bym_load(e, tone, "") == 0);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    hold_retries = 0;
}

static void quit_interrupts_output_retries(void) {
    reset_fake();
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
    reset_fake();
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
    reset_fake();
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

static void the_audio_thread_asks_for_high_priority(void) {
#ifdef __linux__
    assert(atomic_load(&asked_nice) < 0);
#endif
}

int main(int argc, char **argv) {
    assert(argc == 2);
    write_tone(tone, argv[1], "tone", BYM_RATE, 0, TONE_FRAMES);
    write_tone(resampled_tone, argv[1], "resampled", CD_RATE, 0, CD_RATE);
    write_tone(first_half, argv[1], "first", BYM_RATE, 0, TONE_FRAMES / 2);
    write_tone(second_half, argv[1], "second", BYM_RATE, TONE_FRAMES / 2, TONE_FRAMES / 2);
    a_resampled_song_plays_to_its_last_frame();
    the_audio_thread_asks_for_high_priority();
    a_seek_leaves_nothing_in_the_resampler();
    check_boundary();
    check_output_rates();
    check_sound();
    a_lost_device_reopens_and_replays();
    a_replacement_device_plays_at_its_own_rate();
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
