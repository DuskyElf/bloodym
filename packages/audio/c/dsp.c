#include "dsp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define BYM_TAU 6.283185307179586
#define BYM_RATE_MIN 8000
#define BYM_RATE_MAX 384000
#define BYM_CENTER_LIMIT 0.225
#define BYM_CUSTOM_CENTER_LIMIT 0.45
#define BYM_VOLUME_DB_PER_PCT 0.45
#define BYM_LOUDNESS_MAX_MDB 24000
#define BYM_RAMP_SECONDS 0.005
#define BYM_GLIDE_SECONDS 0.02
#define BYM_RING_DONE 1e-6
#define BYM_RAMP_DONE 1e-6
#define BYM_LIMIT_KNEE 0.95
#define BYM_LIMIT_CEILING 0.9885
#define BYM_LIMIT_RELEASE_SECONDS 0.05
#define BYM_LIMIT_DONE 1e-5
#define BYM_DENORMAL_FLOOR 1e-30
#define BYM_SCAN_POINTS 2048
#define BYM_SCAN_FROM_HZ 5.0

typedef enum {
    LOW_SHELF = BYM_BAND_LOW_SHELF,
    PEAK = BYM_BAND_PEAK,
    HIGH_SHELF = BYM_BAND_HIGH_SHELF
} Shape;

typedef struct {
    Shape shape;
    double hz;
    double db;
    double q;
} Band;

typedef struct {
    double b0, b1, b2, a1, a2;
} Coeffs;

typedef struct {
    Coeffs now;
    Coeffs goal;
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
    double mix;
} FeedCoeffs;

typedef struct {
    FeedCoeffs now;
    FeedCoeffs goal;
    int32_t glide;
    double lo[2];
    double hi[2];
    double last[2];
} Crossfeed;

typedef struct {
    double current;
    double target;
} Gain;

typedef struct {
    double n0, n1, n2;
    double d0, d1, d2;
} ScanPoly;

struct BymDsp {
    BymDspOpts opts;
    int32_t rate;
    int32_t loudness_mdb;
    int32_t primed;
    int32_t glide;
    int32_t eq_on;
    int32_t active_count;
    Biquad *active[BYM_EQ_BANDS];
    double ramp;
    double release;
    double envelope;
    Gain preamp;
    Gain track;
    Gain volume;
    Band custom[BYM_EQ_BANDS];
    Biquad bands[BYM_EQ_BANDS];
    Crossfeed crossfeed;
};

static const Band PRESETS[BYM_EQ_COUNT][BYM_EQ_BANDS] = {
    [BYM_EQ_HARMAN] = {
        { PEAK, 35, 0.8, 1.00 },
        { LOW_SHELF, 90, 3.5, 0.70 },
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
        { PEAK, 60, 0.8, 1.00 },
        { LOW_SHELF, 120, 4.0, 0.70 },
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
        { PEAK, 45, -1.5, 0.90 },
        { LOW_SHELF, 90, -3.0, 0.70 },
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
        { PEAK, 75, 3.3, 1.05 },
        { LOW_SHELF, 105, -1.2, 0.70 },
        { PEAK, 302, -1.7, 0.51 },
        { PEAK, 314, 0.4, 3.61 },
        { PEAK, 428, -0.6, 4.23 },
        { PEAK, 978, 0.4, 4.91 },
        { PEAK, 2374, 3.1, 2.32 },
        { PEAK, 5218, 2.5, 2.96 },
        { PEAK, 6854, -0.6, 6.00 },
        { HIGH_SHELF, 10000, -0.2, 0.70 },
    },
    [BYM_EQ_SONY_XM] = {
        { PEAK, 56, 1.2, 1.19 },
        { LOW_SHELF, 105, -4.2, 0.70 },
        { PEAK, 143, -5.2, 1.10 },
        { PEAK, 407, 1.7, 3.14 },
        { PEAK, 576, -1.2, 3.55 },
        { PEAK, 1007, 1.0, 3.41 },
        { PEAK, 2289, 6.1, 1.57 },
        { PEAK, 5144, -3.2, 6.00 },
        { PEAK, 6715, 3.0, 5.99 },
        { HIGH_SHELF, 10000, -1.0, 0.70 },
    },
    [BYM_EQ_HD650] = {
        { PEAK, 37, 0.7, 3.96 },
        { LOW_SHELF, 105, 6.4, 0.70 },
        { PEAK, 118, -3.1, 0.50 },
        { PEAK, 587, 0.4, 1.19 },
        { PEAK, 1227, -1.2, 2.53 },
        { PEAK, 2055, 1.2, 3.23 },
        { PEAK, 3169, -1.7, 3.89 },
        { PEAK, 5332, -1.1, 5.75 },
        { PEAK, 8800, 5.1, 1.42 },
        { HIGH_SHELF, 10000, -2.1, 0.70 },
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

static int32_t clamp(int32_t value, int32_t low, int32_t high) {
    if (value < low) return low;
    return value > high ? high : value;
}

static int32_t clamp_rate(int32_t rate) {
    return clamp(rate, BYM_RATE_MIN, BYM_RATE_MAX);
}

static int32_t known_or_off(int32_t choice, int32_t count) {
    return choice > 0 && choice < count ? choice : 0;
}

static Coeffs normalized(const double b[3], const double a[3]) {
    return (Coeffs){
        .b0 = b[0] / a[0],
        .b1 = b[1] / a[0],
        .b2 = b[2] / a[0],
        .a1 = a[1] / a[0],
        .a2 = a[2] / a[0],
    };
}

static Coeffs peaking(double amp, double cosine, double alpha) {
    double b[3] = { 1 + alpha * amp, -2 * cosine, 1 - alpha * amp };
    double a[3] = { 1 + alpha / amp, -2 * cosine, 1 - alpha / amp };
    return normalized(b, a);
}

static Coeffs shelving(double amp, double cosine, double alpha, double side) {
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

static Coeffs design(const Band *band, int32_t rate, double center_limit) {
    double hz = fmin(band->hz, rate * center_limit);
    double w = BYM_TAU * hz / rate;
    double amp = pow(10.0, band->db / 40.0);
    double alpha = sin(w) / (2 * band->q);
    if (band->shape == PEAK) return peaking(amp, cos(w), alpha);
    return shelving(amp, cos(w), alpha, band->shape == LOW_SHELF ? 1.0 : -1.0);
}

static int32_t is_unity(const Coeffs *f) {
    return f->b0 == 1.0 && f->b1 == f->a1 && f->b2 == f->a2;
}

static ScanPoly poly_of(const Coeffs *f) {
    double bs = f->b0 + f->b1 + f->b2;
    double as = 1.0 + f->a1 + f->a2;
    return (ScanPoly){
        .n0 = bs * bs,
        .n1 = -4.0 * (f->b0 * f->b1 + 4.0 * f->b0 * f->b2 + f->b1 * f->b2),
        .n2 = 16.0 * f->b0 * f->b2,
        .d0 = as * as,
        .d1 = -4.0 * (f->a1 + 4.0 * f->a2 + f->a1 * f->a2),
        .d2 = 16.0 * f->a2,
    };
}

static int collect_polys(const Biquad *bands, ScanPoly *out) {
    int count = 0;
    for (int i = 0; i < BYM_EQ_BANDS; i++) {
        if (!is_unity(&bands[i].goal)) out[count++] = poly_of(&bands[i].goal);
    }
    return count;
}

static double response_sq(const ScanPoly *polys, int count, double s) {
    double total = 1.0;
    for (int i = 0; i < count; i++) {
        const ScanPoly *p = &polys[i];
        double num = p->n0 + s * (p->n1 + s * p->n2);
        double den = p->d0 + s * (p->d1 + s * p->d2);
        total *= num / den;
    }
    return total;
}

static double loudest_response(const Biquad *bands, int32_t rate) {
    ScanPoly polys[BYM_EQ_BANDS];
    int count = collect_polys(bands, polys);
    if (count == 0) return 1.0;
    double w = BYM_TAU * BYM_SCAN_FROM_HZ / rate;
    double step = pow(BYM_TAU / 2 / w, 1.0 / (BYM_SCAN_POINTS - 1));
    double loudest = 1.0;
    for (int i = 0; i < BYM_SCAN_POINTS; i++) {
        double phi = sin(0.5 * w);
        loudest = fmax(loudest, response_sq(polys, count, phi * phi));
        w *= step;
    }
    return sqrt(loudest);
}

static Coeffs unity_with_poles_of(const Coeffs *f) {
    return (Coeffs){ .b0 = 1.0, .b1 = f->a1, .b2 = f->a2, .a1 = f->a1, .a2 = f->a2 };
}

static void aim_band(Biquad *f, const Band *band, int32_t rate, double center_limit) {
    f->goal = band->db == 0.0 ? unity_with_poles_of(&f->now) : design(band, rate, center_limit);
}

static void aim_bands(BymDsp *dsp) {
    int is_custom = dsp->opts.eq_preset == BYM_EQ_CUSTOM;
    const Band *chosen = is_custom ? dsp->custom : PRESETS[dsp->opts.eq_preset];
    double limit = is_custom ? BYM_CUSTOM_CENTER_LIMIT : BYM_CENTER_LIMIT;
    for (int i = 0; i < BYM_EQ_BANDS; i++) aim_band(&dsp->bands[i], &chosen[i], dsp->rate, limit);
}

static void aim_eq(BymDsp *dsp) {
    aim_bands(dsp);
    dsp->preamp.target = 1.0 / loudest_response(dsp->bands, dsp->rate);
    dsp->glide = (int32_t)(BYM_GLIDE_SECONDS * dsp->rate);
}

static void settle_eq(BymDsp *dsp) {
    for (int i = 0; i < BYM_EQ_BANDS; i++) dsp->bands[i].now = dsp->bands[i].goal;
    dsp->preamp.current = dsp->preamp.target;
    dsp->glide = 0;
}

static FeedCoeffs design_feed(Feed feed, int32_t rate) {
    double low_db = feed.db * -5.0 / 6.0 - 3.0;
    double low = from_db(low_db);
    double high = 1.0 - from_db(feed.db / 6.0 - 3.0);
    double high_hz = feed.hz * pow(2.0, (low_db - 20.0 * log10(high)) / 12.0);
    double low_pole = exp(-BYM_TAU * feed.hz / rate);
    double high_pole = exp(-BYM_TAU * high_hz / rate);
    return (FeedCoeffs){
        .a0_lo = low * (1.0 - low_pole),
        .b1_lo = low_pole,
        .a0_hi = 1.0 - high * (1.0 - high_pole),
        .a1_hi = -high_pole,
        .b1_hi = high_pole,
        .gain = 1.0 / (1.0 - high + low),
        .mix = 1.0,
    };
}

static void clear_crossfeed(Crossfeed *x) {
    memset(x->lo, 0, sizeof(x->lo));
    memset(x->hi, 0, sizeof(x->hi));
    memset(x->last, 0, sizeof(x->last));
}

static void start_crossfeed(Crossfeed *x) {
    x->now = x->goal;
    x->now.mix = 0.0;
    clear_crossfeed(x);
}

static void aim_crossfeed(BymDsp *dsp) {
    Crossfeed *x = &dsp->crossfeed;
    int32_t is_off = dsp->opts.crossfeed == BYM_XFEED_OFF;
    x->goal = is_off ? x->now : design_feed(FEEDS[dsp->opts.crossfeed], dsp->rate);
    if (is_off) x->goal.mix = 0.0;
    if (x->now.mix == 0.0) start_crossfeed(x);
    x->glide = (int32_t)(BYM_GLIDE_SECONDS * dsp->rate);
}

static void settle_crossfeed(Crossfeed *x) {
    x->now = x->goal;
    x->glide = 0;
}

static int32_t is_feeding(const Crossfeed *x) {
    return x->now.mix != 0.0 || x->goal.mix != 0.0;
}

static void configure_rate(BymDsp *dsp, int32_t rate) {
    dsp->rate = rate;
    dsp->ramp = smoothing(BYM_RAMP_SECONDS, rate);
    dsp->release = smoothing(BYM_LIMIT_RELEASE_SECONDS, rate);
    aim_eq(dsp);
    aim_crossfeed(dsp);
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
    memset(dsp->bands, 0, sizeof(dsp->bands));
    aim_bands(dsp);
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
    if (opts.eq_preset != before.eq_preset) aim_eq(dsp);
    if (opts.crossfeed != before.crossfeed) aim_crossfeed(dsp);
    if (!opts.limiter) dsp->envelope = 1.0;
}

static Band clamped(BymEqBand band) {
    int is_shelf = band.shape == BYM_BAND_LOW_SHELF || band.shape == BYM_BAND_HIGH_SHELF;
    return (Band){
        .shape = is_shelf ? (Shape)band.shape : PEAK,
        .hz = clamp(band.hz, 20, 20000),
        .db = clamp(band.gain_tenths, -120, 120) / 10.0,
        .q = clamp(band.q_centi, 30, 1000) / 100.0,
    };
}

void bym_dsp_set_custom_eq(BymDsp *dsp, const BymEqBand bands[BYM_EQ_BANDS]) {
    if (!dsp || !bands) return;
    for (int i = 0; i < BYM_EQ_BANDS; i++) dsp->custom[i] = clamped(bands[i]);
    if (dsp->opts.eq_preset == BYM_EQ_CUSTOM) aim_eq(dsp);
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
    settle_eq(dsp);
    settle_crossfeed(&dsp->crossfeed);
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

static void step_coeffs(Biquad *f, double share) {
    f->now.b0 += (f->goal.b0 - f->now.b0) * share;
    f->now.b1 += (f->goal.b1 - f->now.b1) * share;
    f->now.b2 += (f->goal.b2 - f->now.b2) * share;
    f->now.a1 += (f->goal.a1 - f->now.a1) * share;
    f->now.a2 += (f->goal.a2 - f->now.a2) * share;
}

static void glide_eq(BymDsp *dsp) {
    if (dsp->glide == 0) return;
    double share = 1.0 / dsp->glide;
    for (int i = 0; i < BYM_EQ_BANDS; i++) step_coeffs(&dsp->bands[i], share);
    dsp->preamp.current += (dsp->preamp.target - dsp->preamp.current) * share;
    dsp->glide--;
}

static double run_biquad(Biquad *f, int side, double in) {
    double out = f->now.b0 * in + f->z1[side];
    f->z1[side] = f->now.b1 * in - f->now.a1 * out + f->z2[side];
    f->z2[side] = f->now.b2 * in - f->now.a2 * out;
    return out;
}

static void apply_eq(BymDsp *dsp, double frame[2]) {
    int32_t n = dsp->active_count;
    for (int32_t i = 0; i < n; i++) {
        Biquad *f = dsp->active[i];
        frame[0] = run_biquad(f, 0, frame[0]);
        frame[1] = run_biquad(f, 1, frame[1]);
    }
}

static void glide_crossfeed(Crossfeed *x) {
    if (x->glide == 0) return;
    double share = 1.0 / x->glide;
    x->now.a0_lo += (x->goal.a0_lo - x->now.a0_lo) * share;
    x->now.b1_lo += (x->goal.b1_lo - x->now.b1_lo) * share;
    x->now.a0_hi += (x->goal.a0_hi - x->now.a0_hi) * share;
    x->now.a1_hi += (x->goal.a1_hi - x->now.a1_hi) * share;
    x->now.b1_hi += (x->goal.b1_hi - x->now.b1_hi) * share;
    x->now.gain += (x->goal.gain - x->now.gain) * share;
    x->now.mix += (x->goal.mix - x->now.mix) * share;
    x->glide--;
}

static void apply_crossfeed(Crossfeed *x, double frame[2]) {
    glide_crossfeed(x);
    const FeedCoeffs *f = &x->now;
    for (int side = 0; side < 2; side++) {
        double in = frame[side];
        x->lo[side] = f->a0_lo * in + f->b1_lo * x->lo[side];
        x->hi[side] = f->a0_hi * in + f->a1_hi * x->last[side] + f->b1_hi * x->hi[side];
        x->last[side] = in;
    }
    double wet = f->gain * f->mix;
    double dry = 1.0 - f->mix;
    frame[0] = (x->hi[0] + x->lo[1]) * wet + frame[0] * dry;
    frame[1] = (x->hi[1] + x->lo[0]) * wet + frame[1] * dry;
}

static double limit_target(double peak) {
    if (peak <= BYM_LIMIT_KNEE) return 1.0;
    double room = BYM_LIMIT_CEILING - BYM_LIMIT_KNEE;
    double bent = BYM_LIMIT_CEILING - room * exp((BYM_LIMIT_KNEE - peak) / room);
    return bent / peak;
}

static void apply_limiter(BymDsp *dsp, double frame[2]) {
    double peak = fmax(fabs(frame[0]), fabs(frame[1]));
    if (dsp->envelope == 1.0 && peak <= BYM_LIMIT_KNEE) return;
    double released = dsp->envelope + (1.0 - dsp->envelope) * dsp->release;
    if (1.0 - released < BYM_LIMIT_DONE) released = 1.0;
    dsp->envelope = fmin(released, limit_target(peak));
    scale(frame, dsp->envelope);
}

static int32_t band_ringing(const Biquad *f) {
    double left = fmax(fabs(f->z1[0]), fabs(f->z2[0]));
    double right = fmax(fabs(f->z1[1]), fabs(f->z2[1]));
    return fmax(left, right) > BYM_RING_DONE;
}

static int32_t collect_active(BymDsp *dsp) {
    int32_t n = 0;
    for (int i = 0; i < BYM_EQ_BANDS; i++) {
        if (dsp->glide > 0 || !is_unity(&dsp->bands[i].now) || band_ringing(&dsp->bands[i])) {
            dsp->active[n++] = &dsp->bands[i];
        }
    }
    return n;
}

static double finite_or_silent(float sample) {
    return isfinite(sample) ? sample : 0.0;
}

static double next_preamp(BymDsp *dsp) {
    if (dsp->glide == 0) return step_gain(&dsp->preamp, dsp->ramp);
    glide_eq(dsp);
    return dsp->preamp.current;
}

static void process_frame(BymDsp *dsp, float *pcm) {
    double frame[2] = { finite_or_silent(pcm[0]), finite_or_silent(pcm[1]) };
    scale(frame, step_gain(&dsp->track, dsp->ramp) * next_preamp(dsp));
    if (dsp->eq_on) apply_eq(dsp, frame);
    if (is_feeding(&dsp->crossfeed)) apply_crossfeed(&dsp->crossfeed, frame);
    scale(frame, step_gain(&dsp->volume, dsp->ramp));
    if (dsp->opts.limiter) apply_limiter(dsp, frame);
    pcm[0] = (float)frame[0];
    pcm[1] = (float)frame[1];
}

static int32_t is_steady_plain(const BymDsp *dsp) {
    return !dsp->eq_on && !is_feeding(&dsp->crossfeed)
        && dsp->track.current == dsp->track.target
        && dsp->preamp.current == dsp->preamp.target
        && dsp->volume.current == dsp->volume.target;
}

static void process_plain(BymDsp *dsp, float *pcm, int32_t frames) {
    double gain = dsp->track.current * dsp->preamp.current * dsp->volume.current;
    int32_t limit = dsp->opts.limiter;
    for (int32_t i = 0; i < frames; i++) {
        double frame[2] = { finite_or_silent(pcm[i * 2]), finite_or_silent(pcm[i * 2 + 1]) };
        if (gain != 1.0) scale(frame, gain);
        if (limit) apply_limiter(dsp, frame);
        pcm[i * 2] = (float)frame[0];
        pcm[i * 2 + 1] = (float)frame[1];
    }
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
    dsp->active_count = collect_active(dsp);
    dsp->eq_on = dsp->active_count > 0;
    if (is_steady_plain(dsp)) {
        process_plain(dsp, pcm, frames);
        return;
    }
    for (int32_t i = 0; i < frames; i++) process_frame(dsp, pcm + (size_t)i * 2);
    flush_denormals(dsp);
}
