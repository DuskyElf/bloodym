#include "dsp.h"

#include <complex.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define BYM_TAU 6.283185307179586
#define BYM_RATE_MIN 8000
#define BYM_RATE_MAX 384000
#define BYM_CENTER_LIMIT 0.225
#define BYM_VOLUME_DB_PER_PCT 0.45
#define BYM_LOUDNESS_MAX_MDB 24000
#define BYM_RAMP_SECONDS 0.005
#define BYM_RAMP_DONE 1e-6
#define BYM_LIMIT_KNEE 0.95
#define BYM_LIMIT_CEILING 0.9885
#define BYM_LIMIT_RELEASE_SECONDS 0.05
#define BYM_LIMIT_DONE 1e-5
#define BYM_DENORMAL_FLOOR 1e-30
#define BYM_SCAN_POINTS 512
#define BYM_SCAN_FROM_HZ 5.0

typedef enum { LOW_SHELF, PEAK, HIGH_SHELF } Shape;

typedef struct {
    Shape shape;
    double hz;
    double db;
    double q;
} Band;

typedef struct {
    double b0, b1, b2, a1, a2;
    double z1[2];
    double z2[2];
} Biquad;

typedef struct {
    double hz;
    double db;
} Feed;

typedef struct {
    double a0_lo, b1_lo;
    double a0_hi, a1_hi, b1_hi;
    double gain;
    double lo[2];
    double hi[2];
    double last[2];
} Crossfeed;

typedef struct {
    double current;
    double target;
} Gain;

struct BymDsp {
    BymDspOpts opts;
    int32_t rate;
    int32_t loudness_mdb;
    int32_t primed;
    double ramp;
    double release;
    double preamp;
    double envelope;
    Gain track;
    Gain volume;
    Biquad bands[BYM_EQ_BANDS];
    Crossfeed crossfeed;
};

static const Band PRESETS[BYM_EQ_COUNT][BYM_EQ_BANDS] = {
    [BYM_EQ_HARMAN] = {
        { LOW_SHELF, 90, 3.5, 0.70 },
        { PEAK, 35, 0.8, 1.00 },
        { PEAK, 180, -0.8, 0.80 },
        { PEAK, 450, -0.4, 1.00 },
        { PEAK, 1000, 0.2, 1.00 },
        { PEAK, 1800, 0.6, 1.20 },
        { PEAK, 2900, 1.6, 1.10 },
        { PEAK, 4500, 0.8, 1.40 },
        { PEAK, 6500, -0.5, 2.00 },
        { HIGH_SHELF, 9500, 1.4, 0.70 },
    },
    [BYM_EQ_WARM] = {
        { LOW_SHELF, 120, 4.0, 0.70 },
        { PEAK, 60, 0.8, 1.00 },
        { PEAK, 220, 1.0, 0.80 },
        { PEAK, 400, 0.4, 1.00 },
        { PEAK, 900, -0.2, 1.00 },
        { PEAK, 1800, -0.6, 1.00 },
        { PEAK, 3000, -1.4, 0.90 },
        { PEAK, 4800, -1.2, 1.20 },
        { PEAK, 7000, -1.0, 1.50 },
        { HIGH_SHELF, 9000, -2.0, 0.70 },
    },
    [BYM_EQ_VOCAL] = {
        { LOW_SHELF, 90, -3.0, 0.70 },
        { PEAK, 45, -1.5, 0.90 },
        { PEAK, 200, -1.2, 0.90 },
        { PEAK, 350, -0.8, 1.00 },
        { PEAK, 900, 0.5, 1.00 },
        { PEAK, 1600, 1.6, 1.00 },
        { PEAK, 2600, 2.4, 0.90 },
        { PEAK, 3800, 1.6, 1.20 },
        { PEAK, 6800, -0.8, 2.50 },
        { HIGH_SHELF, 9500, 0.6, 0.70 },
    },
    [BYM_EQ_AIRPODS] = {
        { LOW_SHELF, 105, -1.2, 0.70 },
        { PEAK, 302, -1.7, 0.51 },
        { PEAK, 2374, 3.1, 2.32 },
        { PEAK, 75, 3.3, 1.05 },
        { PEAK, 5218, 2.5, 2.96 },
        { HIGH_SHELF, 10000, -0.2, 0.70 },
        { PEAK, 6854, -0.6, 6.00 },
        { PEAK, 428, -0.6, 4.23 },
        { PEAK, 314, 0.4, 3.61 },
        { PEAK, 978, 0.4, 4.91 },
    },
    [BYM_EQ_SONY_XM] = {
        { LOW_SHELF, 105, -4.2, 0.70 },
        { PEAK, 143, -5.2, 1.10 },
        { PEAK, 2289, 6.1, 1.57 },
        { PEAK, 56, 1.2, 1.19 },
        { PEAK, 5144, -3.2, 6.00 },
        { HIGH_SHELF, 10000, -1.0, 0.70 },
        { PEAK, 407, 1.7, 3.14 },
        { PEAK, 6715, 3.0, 5.99 },
        { PEAK, 1007, 1.0, 3.41 },
        { PEAK, 576, -1.2, 3.55 },
    },
    [BYM_EQ_HD650] = {
        { LOW_SHELF, 105, 6.4, 0.70 },
        { PEAK, 8800, 5.1, 1.42 },
        { PEAK, 118, -3.1, 0.50 },
        { PEAK, 37, 0.7, 3.96 },
        { PEAK, 3169, -1.7, 3.89 },
        { HIGH_SHELF, 10000, -2.1, 0.70 },
        { PEAK, 1227, -1.2, 2.53 },
        { PEAK, 2055, 1.2, 3.23 },
        { PEAK, 587, 0.4, 1.19 },
        { PEAK, 5332, -1.1, 5.75 },
    },
};

static const Feed FEEDS[BYM_XFEED_COUNT] = {
    [BYM_XFEED_DEFAULT] = { 700, 4.5 },
    [BYM_XFEED_CMOY] = { 700, 6.0 },
    [BYM_XFEED_JMEIER] = { 650, 9.5 },
};

static double from_db(double db) {
    return pow(10.0, db / 20.0);
}

static double smoothing(double seconds, int32_t rate) {
    return 1.0 - exp(-1.0 / (seconds * rate));
}

static int32_t clamp_rate(int32_t rate) {
    if (rate < BYM_RATE_MIN) return BYM_RATE_MIN;
    return rate > BYM_RATE_MAX ? BYM_RATE_MAX : rate;
}

static int32_t known_or_off(int32_t choice, int32_t count) {
    return choice > 0 && choice < count ? choice : 0;
}

static Biquad normalized(const double b[3], const double a[3]) {
    return (Biquad){
        .b0 = b[0] / a[0],
        .b1 = b[1] / a[0],
        .b2 = b[2] / a[0],
        .a1 = a[1] / a[0],
        .a2 = a[2] / a[0],
    };
}

static Biquad peaking(double amp, double cosine, double alpha) {
    double b[3] = { 1 + alpha * amp, -2 * cosine, 1 - alpha * amp };
    double a[3] = { 1 + alpha / amp, -2 * cosine, 1 - alpha / amp };
    return normalized(b, a);
}

static Biquad shelving(double amp, double cosine, double alpha, double side) {
    double c = side * cosine;
    double slope = 2 * sqrt(amp) * alpha;
    double up = amp + 1;
    double down = amp - 1;
    double b[3] = {
        amp * (up - down * c + slope),
        side * 2 * amp * (down - up * c),
        amp * (up - down * c - slope),
    };
    double a[3] = {
        up + down * c + slope,
        side * -2 * (down + up * c),
        up + down * c - slope,
    };
    return normalized(b, a);
}

static Biquad design(const Band *band, int32_t rate) {
    double hz = fmin(band->hz, rate * BYM_CENTER_LIMIT);
    double w = BYM_TAU * hz / rate;
    double amp = pow(10.0, band->db / 40.0);
    double alpha = sin(w) / (2 * band->q);
    if (band->shape == PEAK) return peaking(amp, cos(w), alpha);
    return shelving(amp, cos(w), alpha, band->shape == LOW_SHELF ? 1.0 : -1.0);
}

static double response(const Biquad *bands, double w) {
    double complex z = cexp(-I * w);
    double total = 1.0;
    for (int i = 0; i < BYM_EQ_BANDS; i++) {
        const Biquad *f = &bands[i];
        double complex above = f->b0 + z * (f->b1 + z * f->b2);
        double complex below = 1.0 + z * (f->a1 + z * f->a2);
        total *= cabs(above) / cabs(below);
    }
    return total;
}

static double loudest_response(const Biquad *bands, int32_t rate) {
    double w = BYM_TAU * BYM_SCAN_FROM_HZ / rate;
    double step = pow(BYM_TAU / 2 / w, 1.0 / (BYM_SCAN_POINTS - 1));
    double loudest = 1.0;
    for (int i = 0; i < BYM_SCAN_POINTS; i++) {
        loudest = fmax(loudest, response(bands, w));
        w *= step;
    }
    return loudest;
}

static void configure_eq(BymDsp *dsp) {
    dsp->preamp = 1.0;
    if (dsp->opts.eq_preset == BYM_EQ_FLAT) return;
    const Band *preset = PRESETS[dsp->opts.eq_preset];
    for (int i = 0; i < BYM_EQ_BANDS; i++) dsp->bands[i] = design(&preset[i], dsp->rate);
    dsp->preamp = 1.0 / loudest_response(dsp->bands, dsp->rate);
}

static void configure_crossfeed(BymDsp *dsp) {
    Feed feed = FEEDS[dsp->opts.crossfeed];
    double low_db = feed.db * -5.0 / 6.0 - 3.0;
    double low = from_db(low_db);
    double high = 1.0 - from_db(feed.db / 6.0 - 3.0);
    double high_hz = feed.hz * pow(2.0, (low_db - 20.0 * log10(high)) / 12.0);
    double low_pole = exp(-BYM_TAU * feed.hz / dsp->rate);
    double high_pole = exp(-BYM_TAU * high_hz / dsp->rate);
    dsp->crossfeed = (Crossfeed){
        .a0_lo = low * (1.0 - low_pole),
        .b1_lo = low_pole,
        .a0_hi = 1.0 - high * (1.0 - high_pole),
        .a1_hi = -high_pole,
        .b1_hi = high_pole,
        .gain = 1.0 / (1.0 - high + low),
    };
}

static void configure_rate(BymDsp *dsp, int32_t rate) {
    dsp->rate = rate;
    dsp->ramp = smoothing(BYM_RAMP_SECONDS, rate);
    dsp->release = smoothing(BYM_LIMIT_RELEASE_SECONDS, rate);
    configure_eq(dsp);
    configure_crossfeed(dsp);
}

BymDsp *bym_dsp_new(int32_t sample_rate) {
    BymDsp *dsp = calloc(1, sizeof(*dsp));
    if (!dsp) return NULL;
    dsp->opts = (BymDspOpts){ .normalize = 1, .limiter = 1 };
    dsp->envelope = 1.0;
    configure_rate(dsp, clamp_rate(sample_rate));
    return dsp;
}

void bym_dsp_free(BymDsp *dsp) {
    free(dsp);
}

static void clear_eq(BymDsp *dsp) {
    for (int i = 0; i < BYM_EQ_BANDS; i++) {
        memset(dsp->bands[i].z1, 0, sizeof(dsp->bands[i].z1));
        memset(dsp->bands[i].z2, 0, sizeof(dsp->bands[i].z2));
    }
}

static void clear_crossfeed(Crossfeed *x) {
    memset(x->lo, 0, sizeof(x->lo));
    memset(x->hi, 0, sizeof(x->hi));
    memset(x->last, 0, sizeof(x->last));
}

void bym_dsp_reset(BymDsp *dsp) {
    if (!dsp) return;
    clear_eq(dsp);
    clear_crossfeed(&dsp->crossfeed);
    dsp->envelope = 1.0;
    dsp->primed = 0;
}

void bym_dsp_set_rate(BymDsp *dsp, int32_t sample_rate) {
    if (!dsp) return;
    int32_t rate = clamp_rate(sample_rate);
    if (rate != dsp->rate) configure_rate(dsp, rate);
}

void bym_dsp_set_opts(BymDsp *dsp, BymDspOpts opts) {
    if (!dsp) return;
    BymDspOpts before = dsp->opts;
    opts.eq_preset = known_or_off(opts.eq_preset, BYM_EQ_COUNT);
    opts.crossfeed = known_or_off(opts.crossfeed, BYM_XFEED_COUNT);
    dsp->opts = opts;
    if (opts.eq_preset != before.eq_preset) configure_eq(dsp);
    if (opts.crossfeed != before.crossfeed) configure_crossfeed(dsp);
    if (!opts.limiter) dsp->envelope = 1.0;
}

void bym_dsp_set_track_loudness(BymDsp *dsp, int32_t loudness_mdb, int32_t has_loudness) {
    if (!dsp) return;
    dsp->loudness_mdb = has_loudness ? loudness_mdb : 0;
}

static double track_target(const BymDsp *dsp) {
    if (!dsp->opts.normalize || dsp->loudness_mdb <= 0) return 1.0;
    return from_db(-fmin(dsp->loudness_mdb, BYM_LOUDNESS_MAX_MDB) / 1000.0);
}

static double volume_target(int32_t volume_pct, int32_t muted) {
    if (muted || volume_pct <= 0) return 0.0;
    if (volume_pct >= 100) return 1.0;
    return from_db((volume_pct - 100) * BYM_VOLUME_DB_PER_PCT);
}

static void aim_gains(BymDsp *dsp, int32_t volume_pct, int32_t muted) {
    dsp->track.target = track_target(dsp);
    dsp->volume.target = volume_target(volume_pct, muted);
    if (dsp->primed) return;
    dsp->track.current = dsp->track.target;
    dsp->volume.current = dsp->volume.target;
    dsp->primed = 1;
}

static double step_gain(Gain *gain, double ramp) {
    if (gain->current == gain->target) return gain->current;
    gain->current += (gain->target - gain->current) * ramp;
    if (fabs(gain->target - gain->current) < BYM_RAMP_DONE) gain->current = gain->target;
    return gain->current;
}

static void scale(double frame[2], double gain) {
    frame[0] *= gain;
    frame[1] *= gain;
}

static double run_biquad(Biquad *f, int side, double in) {
    double out = f->b0 * in + f->z1[side];
    f->z1[side] = f->b1 * in - f->a1 * out + f->z2[side];
    f->z2[side] = f->b2 * in - f->a2 * out;
    return out;
}

static void apply_eq(BymDsp *dsp, double frame[2]) {
    scale(frame, dsp->preamp);
    for (int i = 0; i < BYM_EQ_BANDS; i++) {
        frame[0] = run_biquad(&dsp->bands[i], 0, frame[0]);
        frame[1] = run_biquad(&dsp->bands[i], 1, frame[1]);
    }
}

static void apply_crossfeed(Crossfeed *x, double frame[2]) {
    for (int side = 0; side < 2; side++) {
        double in = frame[side];
        x->lo[side] = x->a0_lo * in + x->b1_lo * x->lo[side];
        x->hi[side] = x->a0_hi * in + x->a1_hi * x->last[side] + x->b1_hi * x->hi[side];
        x->last[side] = in;
    }
    frame[0] = (x->hi[0] + x->lo[1]) * x->gain;
    frame[1] = (x->hi[1] + x->lo[0]) * x->gain;
}

static double limit_target(double peak) {
    if (peak <= BYM_LIMIT_KNEE) return 1.0;
    double room = BYM_LIMIT_CEILING - BYM_LIMIT_KNEE;
    double bent = BYM_LIMIT_CEILING - room * exp((BYM_LIMIT_KNEE - peak) / room);
    return bent / peak;
}

static void apply_limiter(BymDsp *dsp, double frame[2]) {
    double released = dsp->envelope + (1.0 - dsp->envelope) * dsp->release;
    if (1.0 - released < BYM_LIMIT_DONE) released = 1.0;
    double peak = fmax(fabs(frame[0]), fabs(frame[1]));
    dsp->envelope = fmin(released, limit_target(peak));
    scale(frame, dsp->envelope);
}

static double finite_or_silent(float sample) {
    return isfinite(sample) ? sample : 0.0;
}

static void process_frame(BymDsp *dsp, float *pcm) {
    double frame[2] = { finite_or_silent(pcm[0]), finite_or_silent(pcm[1]) };
    scale(frame, step_gain(&dsp->track, dsp->ramp));
    if (dsp->opts.eq_preset != BYM_EQ_FLAT) apply_eq(dsp, frame);
    if (dsp->opts.crossfeed != BYM_XFEED_OFF) apply_crossfeed(&dsp->crossfeed, frame);
    scale(frame, step_gain(&dsp->volume, dsp->ramp));
    if (dsp->opts.limiter) apply_limiter(dsp, frame);
    pcm[0] = (float)frame[0];
    pcm[1] = (float)frame[1];
}

static void flush(double state[2]) {
    if (fabs(state[0]) < BYM_DENORMAL_FLOOR) state[0] = 0.0;
    if (fabs(state[1]) < BYM_DENORMAL_FLOOR) state[1] = 0.0;
}

static void flush_denormals(BymDsp *dsp) {
    for (int i = 0; i < BYM_EQ_BANDS; i++) {
        flush(dsp->bands[i].z1);
        flush(dsp->bands[i].z2);
    }
    flush(dsp->crossfeed.lo);
    flush(dsp->crossfeed.hi);
}

void bym_dsp_process(BymDsp *dsp, float *pcm, int32_t frames, int32_t volume_pct, int32_t muted) {
    if (!dsp || !pcm || frames <= 0) return;
    aim_gains(dsp, volume_pct, muted);
    for (int32_t i = 0; i < frames; i++) process_frame(dsp, pcm + (size_t)i * 2);
    flush_denormals(dsp);
}
