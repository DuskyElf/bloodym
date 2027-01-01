#include "sink_linux.c"
#undef NDEBUG
#include <assert.h>
#include <string.h>

static struct {
    pa_usec_t now;
    size_t room;
    size_t written;
    int corked, ticks, stream_dead, server_silent, stopping;
    uint32_t rate;
    pa_stream_flags_t flags;
    pa_buffer_attr attr;
} fake;

static int token;

static void ignore_time_event(pa_time_event *e) { (void)e; }

static pa_mainloop_api api = { .time_free = ignore_time_event };

#define TOKEN(type) ((type *)(void *)&token)

pa_usec_t pa_rtclock_now(void) { return fake.now; }
pa_threaded_mainloop *pa_threaded_mainloop_new(void) { return TOKEN(pa_threaded_mainloop); }
pa_mainloop_api *pa_threaded_mainloop_get_api(pa_threaded_mainloop *m) { (void)m; return &api; }
int pa_threaded_mainloop_start(pa_threaded_mainloop *m) { (void)m; return 0; }
void pa_threaded_mainloop_stop(pa_threaded_mainloop *m) { (void)m; }
void pa_threaded_mainloop_free(pa_threaded_mainloop *m) { (void)m; }
void pa_threaded_mainloop_lock(pa_threaded_mainloop *m) { (void)m; }
void pa_threaded_mainloop_unlock(pa_threaded_mainloop *m) { (void)m; }
void pa_threaded_mainloop_signal(pa_threaded_mainloop *m, int wait) { (void)m; (void)wait; }

void pa_threaded_mainloop_wait(pa_threaded_mainloop *m) {
    (void)m;
    fake.ticks++;
    fake.now += BYM_TICK_US;
}

pa_context *pa_context_new(pa_mainloop_api *a, const char *name) { (void)a; (void)name; return TOKEN(pa_context); }
void pa_context_set_state_callback(pa_context *c, pa_context_notify_cb_t cb, void *u) { (void)c; (void)cb; (void)u; }
int pa_context_connect(pa_context *c, const char *s, pa_context_flags_t f, const pa_spawn_api *a) { (void)c; (void)s; (void)f; (void)a; return 0; }
void pa_context_disconnect(pa_context *c) { (void)c; }
void pa_context_unref(pa_context *c) { (void)c; }
int pa_context_errno(const pa_context *c) { (void)c; return PA_OK; }
const char *pa_strerror(int e) { (void)e; return "error"; }

pa_context_state_t pa_context_get_state(const pa_context *c) {
    (void)c;
    return fake.server_silent ? PA_CONTEXT_CONNECTING : PA_CONTEXT_READY;
}

pa_time_event *pa_context_rttime_new(const pa_context *c, pa_usec_t at, pa_time_event_cb_t cb, void *u) {
    (void)c;
    (void)at;
    (void)cb;
    (void)u;
    return TOKEN(pa_time_event);
}

void pa_context_rttime_restart(const pa_context *c, pa_time_event *e, pa_usec_t at) { (void)c; (void)e; (void)at; }

pa_stream *pa_stream_new(pa_context *c, const char *n, const pa_sample_spec *s, const pa_channel_map *m) {
    (void)c;
    (void)n;
    (void)m;
    fake.rate = s->rate;
    return TOKEN(pa_stream);
}

void pa_stream_set_state_callback(pa_stream *s, pa_stream_notify_cb_t cb, void *u) { (void)s; (void)cb; (void)u; }
void pa_stream_set_write_callback(pa_stream *s, pa_stream_request_cb_t cb, void *u) { (void)s; (void)cb; (void)u; }

int pa_stream_connect_playback(pa_stream *s, const char *d, const pa_buffer_attr *a, pa_stream_flags_t f, const pa_cvolume *v, pa_stream *o) {
    (void)s;
    (void)d;
    (void)v;
    (void)o;
    fake.attr = *a;
    fake.flags = f;
    return 0;
}

int pa_stream_disconnect(pa_stream *s) { (void)s; return 0; }
void pa_stream_unref(pa_stream *s) { (void)s; }
pa_stream_state_t pa_stream_get_state(const pa_stream *s) { (void)s; return fake.stream_dead ? PA_STREAM_FAILED : PA_STREAM_READY; }
size_t pa_stream_writable_size(const pa_stream *s) { (void)s; return fake.room; }

int pa_stream_write(pa_stream *s, const void *d, size_t n, pa_free_cb_t f, int64_t o, pa_seek_mode_t m) {
    (void)s;
    (void)d;
    (void)f;
    (void)o;
    (void)m;
    fake.room -= n;
    fake.written += n;
    return 0;
}

int pa_stream_get_latency(pa_stream *s, pa_usec_t *us, int *negative) { (void)s; (void)us; (void)negative; return -PA_ERR_NODATA; }
pa_operation *pa_stream_cork(pa_stream *s, int on, pa_stream_success_cb_t cb, void *u) { (void)s; (void)cb; (void)u; fake.corked = on; return NULL; }
pa_operation *pa_stream_flush(pa_stream *s, pa_stream_success_cb_t cb, void *u) { (void)s; (void)cb; (void)u; return NULL; }
pa_operation *pa_stream_drain(pa_stream *s, pa_stream_success_cb_t cb, void *u) { (void)s; (void)cb; (void)u; return TOKEN(pa_operation); }
pa_operation_state_t pa_operation_get_state(const pa_operation *o) { (void)o; return PA_OPERATION_RUNNING; }
void pa_operation_cancel(pa_operation *o) { (void)o; }
void pa_operation_unref(pa_operation *o) { (void)o; }

static int stop_now(void *opaque) { (void)opaque; return fake.stopping; }

static BymSink *fresh_sink(size_t room) {
    memset(&fake, 0, sizeof(fake));
    fake.room = room;
    BymSink *s = bym_sink_open(48000, (BymStop){ stop_now, NULL }, NULL, 0);
    assert(s);
    return s;
}

static const float pcm[960];

static void pause_corks_and_flush_releases(void) {
    BymSink *s = fresh_sink(8192);
    bym_sink_hold(s, 1);
    assert(fake.corked);
    bym_sink_hold(s, 0);
    assert(!fake.corked);
    bym_sink_hold(s, 1);
    bym_sink_flush(s);
    assert(!fake.corked);
    bym_sink_close(s);
}

static void a_silent_server_ends_write_and_drain(void) {
    BymSink *s = fresh_sink(1924);
    char err[64];
    assert(bym_sink_ready(s, 480) == 240 && bym_sink_ready(s, 100) == 100);
    assert(bym_sink_write(s, pcm, 480, err, 64) < 0);
    assert(fake.written == 1920 && strcmp(err, "audio output stalled") == 0);
    assert(bym_sink_latency_ms(s) == 5 && bym_sink_ready(s, 480) < 0);
    bym_sink_drain(s);
    bym_sink_close(s);
}

static void stop_and_dead_streams_do_not_wait(void) {
    BymSink *s = fresh_sink(0);
    fake.stopping = 1;
    assert(bym_sink_ready(s, 480) < 0 && bym_sink_write(s, pcm, 480, NULL, 0) < 0);
    fake.stopping = 0;
    fake.stream_dead = 1;
    assert(bym_sink_write(s, pcm, 480, NULL, 0) < 0);
    assert(fake.ticks == 0);
    bym_sink_close(s);
}

static void an_unanswered_connection_gives_up(void) {
    memset(&fake, 0, sizeof(fake));
    fake.server_silent = 1;
    assert(!bym_sink_open(48000, (BymStop){ stop_now, NULL }, NULL, 0));
}

static void expect_forty_ms_buffer(int32_t rate) {
    uint32_t bytes_per_ms = (uint32_t)rate * BYM_FRAME_BYTES / 1000;
    printf("%d Hz: tlength %u bytes, %u ms\n", rate, fake.attr.tlength, fake.attr.tlength / bytes_per_ms);
    assert(fake.attr.tlength / bytes_per_ms == 40 && fake.attr.minreq / bytes_per_ms == 10);
    assert(fake.attr.tlength % BYM_FRAME_BYTES == 0 && fake.attr.minreq % BYM_FRAME_BYTES == 0);
    assert(fake.attr.maxlength == fake.attr.tlength * 4);
}

static void streams_keep_their_native_rate(void) {
    memset(&fake, 0, sizeof(fake));
    assert(bym_sink_device_rate() == 0 && bym_sink_rate(NULL) == 0);
    int32_t rates[] = { 44100, 48000, 192000 };
    for (int i = 0; i < 3; i++) {
        BymSink *s = bym_sink_open(rates[i], (BymStop){ stop_now, NULL }, NULL, 0);
        assert(s && bym_sink_rate(s) == rates[i] && fake.rate == (uint32_t)rates[i]);
        assert(fake.flags & PA_STREAM_ADJUST_LATENCY);
        expect_forty_ms_buffer(rates[i]);
        bym_sink_close(s);
    }
}

int main(void) {
    pause_corks_and_flush_releases();
    a_silent_server_ends_write_and_drain();
    stop_and_dead_streams_do_not_wait();
    an_unanswered_connection_gives_up();
    streams_keep_their_native_rate();
    return 0;
}
