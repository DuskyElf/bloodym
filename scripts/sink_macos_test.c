#define _DEFAULT_SOURCE
#include <errno.h>
#include <pthread.h>

static int waits;

static int no_wait(pthread_cond_t *cv, pthread_mutex_t *mu, const struct timespec *at) {
    (void)cv;
    (void)mu;
    (void)at;
    waits++;
    return ETIMEDOUT;
}

#define pthread_cond_timedwait no_wait
#include "sink_macos.c"
#undef NDEBUG
#include <assert.h>

struct FakeQueue {
    AudioQueueBuffer bufs[BYM_AQ_BUFS];
    int allocated, queued, starts, refuse_enqueue, refuse_start;
    double played;
};

static struct FakeQueue fake;
static int stopping;

static struct {
    Float64 rate, opened_rate;
    int missing;
} output;

static OSStatus put(void *out, UInt32 *size, const void *value, UInt32 length) {
    assert(*size >= length);
    memcpy(out, value, length);
    *size = length;
    return noErr;
}

static OSStatus get_default_device(void *out, UInt32 *size) {
    AudioObjectID device = 77;
    return output.missing ? -1 : put(out, size, &device, sizeof(device));
}

OSStatus AudioObjectGetPropertyData(AudioObjectID id, const AudioObjectPropertyAddress *at, UInt32 qs, const void *q, UInt32 *size, void *out) {
    (void)qs;
    (void)q;
    UInt32 frames = 480;
    if (at->mSelector == kAudioHardwarePropertyDefaultOutputDevice) return get_default_device(out, size);
    assert(id == 77);
    if (at->mSelector == kAudioDevicePropertyNominalSampleRate) return put(out, size, &output.rate, sizeof(output.rate));
    return put(out, size, &frames, sizeof(frames));
}

OSStatus AudioQueueNewOutput(const AudioStreamBasicDescription *f, AudioQueueOutputCallback cb, void *u, void *l, void *m, UInt32 fl, AudioQueueRef *out) {
    output.opened_rate = f->mSampleRate;
    (void)cb;
    (void)u;
    (void)l;
    (void)m;
    (void)fl;
    *out = &fake;
    return noErr;
}

OSStatus AudioQueueAllocateBuffer(AudioQueueRef q, UInt32 bytes, AudioQueueBufferRef *out) {
    *out = &q->bufs[q->allocated++];
    (*out)->mAudioData = malloc(bytes);
    return noErr;
}

OSStatus AudioQueueEnqueueBuffer(AudioQueueRef q, AudioQueueBufferRef b, UInt32 n, const void *d) {
    (void)b;
    (void)n;
    (void)d;
    if (q->refuse_enqueue) return -50;
    q->queued++;
    return noErr;
}

OSStatus AudioQueueStart(AudioQueueRef q, const AudioTimeStamp *at) {
    (void)at;
    q->starts++;
    return q->refuse_start ? -66681 : noErr;
}

static int pauses;
OSStatus AudioQueuePause(AudioQueueRef q) { (void)q; pauses++; return noErr; }
OSStatus AudioQueueStop(AudioQueueRef q, bool now) { (void)q; (void)now; return noErr; }

OSStatus AudioQueueDispose(AudioQueueRef q, bool now) {
    (void)now;
    for (int i = 0; i < q->allocated; i++) free(q->bufs[i].mAudioData);
    return noErr;
}

OSStatus AudioQueueGetProperty(AudioQueueRef q, UInt32 id, void *out, UInt32 *size) {
    (void)q;
    (void)id;
    memset(out, 0, *size);
    return noErr;
}

OSStatus AudioQueueGetCurrentTime(AudioQueueRef q, void *line, AudioTimeStamp *out, bool *gap) {
    (void)line;
    (void)gap;
    out->mSampleTime = q->played;
    out->mFlags = kAudioTimeStampSampleTimeValid;
    return noErr;
}

static int stop_now(void *opaque) { return *(int *)opaque; }

static void reset_fakes(void) {
    memset(&fake, 0, sizeof(fake));
    memset(&output, 0, sizeof(output));
    output.rate = 48000;
    waits = 0;
    stopping = 0;
}

static BymSink *open_at(int32_t rate) {
    reset_fakes();
    BymSink *s = bym_sink_open(rate, (BymStop){ stop_now, &stopping }, NULL, 0);
    assert(s);
    return s;
}

static BymSink *fresh_sink(void) { return open_at(48000); }

static int write_frames(BymSink *s, int32_t frames, char *err) {
    static float pcm[4096 * 2];
    return bym_sink_write(s, pcm, frames, err, 64);
}

static void fill_queue(BymSink *s) {
    for (int i = 0; i < BYM_AQ_BUFS; i++) assert(write_frames(s, 480, NULL) == 0);
}

static void refused_buffers_stay_usable(void) {
    BymSink *s = fresh_sink();
    char err[64];
    fake.refuse_enqueue = 1;
    for (int i = 0; i < BYM_AQ_BUFS * 2; i++) assert(write_frames(s, 480, err) < 0);
    assert(strcmp(err, "AudioQueue error -50") == 0);
    fake.refuse_enqueue = 0;
    fill_queue(s);
    assert(waits == 0 && fake.queued == BYM_AQ_BUFS);
    bym_sink_close(s);
}

static void missing_callbacks_end_the_write(void) {
    BymSink *s = fresh_sink();
    char err[64];
    fill_queue(s);
    assert(write_frames(s, 480, err) < 0);
    assert(fake.starts == 2 && strcmp(err, "audio output stalled") == 0);
    bym_sink_close(s);
}

static void stop_ends_a_blocked_write(void) {
    BymSink *s = fresh_sink();
    fill_queue(s);
    stopping = 1;
    assert(write_frames(s, 480, NULL) < 0);
    assert(waits == 0);
    bym_sink_close(s);
}

static void a_queue_that_cannot_start_is_reported(void) {
    BymSink *s = fresh_sink();
    fake.refuse_start = 1;
    assert(write_frames(s, 480, NULL) < 0);
    bym_sink_close(s);
}

static void latency_counts_queue_and_device(void) {
    BymSink *s = fresh_sink();
    fill_queue(s);
    fake.played = 480;
    assert(bym_sink_latency_ms(s) == 30 + 20);
    bym_sink_close(s);
}

static void a_full_sink_holds_forty_ms(int32_t rate, int32_t packet) {
    BymSink *s = open_at(rate);
    stopping = 1;
    while (write_frames(s, packet, NULL) == 0) {}
    int64_t queued_ms = bym_sink_latency_ms(s) - 20;
    printf("%d Hz in packets of %d: %lld ms queued\n", rate, packet, (long long)queued_ms);
    assert(queued_ms == 40);
    bym_sink_close(s);
}

static void check_queue_length(void) {
    a_full_sink_holds_forty_ms(48000, 960);
    a_full_sink_holds_forty_ms(48000, 120);
    a_full_sink_holds_forty_ms(44100, 1024);
    a_full_sink_holds_forty_ms(384000, 4096);
}

static void a_partly_filled_buffer_is_drained_or_flushed(void) {
    BymSink *s = fresh_sink();
    assert(bym_sink_ready(s, 960) == 480 && bym_sink_ready(s, 100) == 100);
    assert(write_frames(s, 100, NULL) == 0 && fake.queued == 0);
    assert(bym_sink_ready(s, 960) == 380);
    bym_sink_drain(s);
    assert(fake.queued == 1 && fake.starts == 1 && fake.bufs[0].mAudioDataByteSize == 800);
    assert(write_frames(s, 100, NULL) == 0);
    bym_sink_flush(s);
    assert(fake.queued == 1 && bym_sink_ready(s, 960) == 480);
    bym_sink_close(s);
}

static void hold_pauses_and_resumes_queue_immediately(void) {
    BymSink *s = fresh_sink();
    pauses = 0;
    fill_queue(s);
    int before = fake.starts;
    bym_sink_hold(s, 1);
    assert(pauses == 1);
    bym_sink_hold(s, 1);
    assert(pauses == 1);
    bym_sink_hold(s, 0);
    assert(fake.starts == before + 1);
    bym_sink_close(s);
}

static void device_rate_is_read_or_zero(void) {
    reset_fakes();
    assert(bym_sink_device_rate() == 48000);
    output.rate = 44100;
    assert(bym_sink_device_rate() == 44100);
    output.rate = 0;
    assert(bym_sink_device_rate() == 0);
    output.missing = 1;
    assert(bym_sink_device_rate() == 0);
}

static void a_sink_opens_at_the_requested_rate(void) {
    int32_t rates[] = { 44100, 48000, 96000 };
    for (int i = 0; i < 3; i++) {
        BymSink *s = open_at(rates[i]);
        assert(bym_sink_rate(s) == rates[i] && output.opened_rate == rates[i]);
        bym_sink_close(s);
    }
    assert(bym_sink_rate(NULL) == 0);
}

int main(void) {
    refused_buffers_stay_usable();
    missing_callbacks_end_the_write();
    stop_ends_a_blocked_write();
    a_queue_that_cannot_start_is_reported();
    check_queue_length();
    latency_counts_queue_and_device();
    a_partly_filled_buffer_is_drained_or_flushed();
    hold_pauses_and_resumes_queue_immediately();
    device_rate_is_read_or_zero();
    a_sink_opens_at_the_requested_rate();
    return 0;
}
