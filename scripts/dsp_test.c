#include "dsp.h"

#undef NDEBUG
#include <assert.h>
#include <complex.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAU 6.283185307179586
#define RATE 48000
#define SECOND RATE
#define CEILING 0.98855f

static const BymDspOpts PLAIN = { .normalize = 1, .limiter = 1 };
static const BymDspOpts UNLIMITED = { .normalize = 1 };

static float *silence(int32_t frames) {
    float *pcm = calloc((size_t)frames * 2, sizeof(*pcm));
    assert(pcm);
    return pcm;
}

static float *sine(int32_t rate, int32_t frames, double hz, double left, double right) {
    float *pcm = silence(frames);
    for (int32_t i = 0; i < frames; i++) {
        double wave = sin(TAU * hz * i / rate);
        pcm[i * 2] = (float)(left * wave);
        pcm[i * 2 + 1] = (float)(right * wave);
    }
    return pcm;
}

static float *noise(int32_t frames, double peak) {
    float *pcm = silence(frames);
    uint32_t seed = 1;
    for (int32_t i = 0; i < frames * 2; i++) {
        seed = seed * 1664525u + 1013904223u;
        pcm[i] = (float)(peak * (seed / 2147483648.0 - 1.0));
    }
    return pcm;
}

static float *constant(int32_t frames, float value) {
    float *pcm = silence(frames);
    for (int32_t i = 0; i < frames * 2; i++) pcm[i] = value;
    return pcm;
}

static BymDsp *dsp_with(int32_t rate, BymDspOpts opts) {
    BymDsp *dsp = bym_dsp_new(rate);
    assert(dsp);
    bym_dsp_set_opts(dsp, opts);
    return dsp;
}

static float peak_of(const float *pcm, int32_t from, int32_t to, int side) {
    float peak = 0.0f;
    for (int32_t i = from; i < to; i++) peak = fmaxf(peak, fabsf(pcm[i * 2 + side]));
    return peak;
}

static void assert_finite(const float *pcm, int32_t frames) {
    for (int32_t i = 0; i < frames * 2; i++) assert(isfinite(pcm[i]));
}

static int same_bits(const float *a, const float *b, int32_t frames) {
    return memcmp(a, b, (size_t)frames * 2 * sizeof(*a)) == 0;
}

static float *copy_of(const float *pcm, int32_t frames) {
    float *copy = silence(frames);
    memcpy(copy, pcm, (size_t)frames * 2 * sizeof(*copy));
    return copy;
}

static float first_sample(BymDsp *dsp, float value, int32_t volume, int32_t muted) {
    float pcm[2] = { value, value };
    bym_dsp_reset(dsp);
    bym_dsp_process(dsp, pcm, 1, volume, muted);
    assert(pcm[0] == pcm[1]);
    return pcm[0];
}

static void assert_untouched(BymDsp *dsp, double peak) {
    float *in = noise(SECOND, peak);
    in[0] = (float)peak;
    in[1] = -0.0f;
    in[2] = 1e-42f;
    float *out = copy_of(in, SECOND);
    for (int32_t at = 0; at < SECOND; at += 480) bym_dsp_process(dsp, out + at * 2, 480, 100, 0);
    assert(same_bits(in, out, SECOND));
    free(in);
    free(out);
}

static void defaults_pass_audio_bit_for_bit(void) {
    BymDsp *dsp = bym_dsp_new(RATE);
    assert(dsp);
    assert_untouched(dsp, 0.95);
    bym_dsp_set_opts(dsp, PLAIN);
    assert_untouched(dsp, 0.95);
    bym_dsp_set_opts(dsp, UNLIMITED);
    assert_untouched(dsp, 1.9);
    bym_dsp_free(dsp);
}

static void unknown_options_turn_effects_off(void) {
    BymDsp *dsp = dsp_with(RATE, (BymDspOpts){ 1, 1, BYM_EQ_COUNT, BYM_XFEED_COUNT });
    assert_untouched(dsp, 0.9);
    bym_dsp_set_opts(dsp, (BymDspOpts){ 1, 1, -1, -1 });
    assert_untouched(dsp, 0.9);
    bym_dsp_free(dsp);
}

static void volume_follows_a_perceptual_curve(void) {
    BymDsp *dsp = dsp_with(RATE, PLAIN);
    assert(first_sample(dsp, 0.5f, 100, 1) == 0.0f);
    assert(first_sample(dsp, 0.5f, 0, 0) == 0.0f);
    assert(first_sample(dsp, 0.5f, -5, 0) == 0.0f);
    assert(first_sample(dsp, 0.5f, 100, 0) == 0.5f);
    assert(first_sample(dsp, 0.5f, 140, 0) == 0.5f);
    double half = 20 * log10(first_sample(dsp, 0.5f, 50, 0) / 0.5);
    assert(fabs(half + 22.5) < 0.001);
    float last = 0.0f;
    for (int32_t volume = 1; volume <= 100; volume++) {
        float level = first_sample(dsp, 0.5f, volume, 0);
        assert(level > last);
        last = level;
    }
    bym_dsp_free(dsp);
}

static void volume_changes_glide_and_settle_exactly(void) {
    BymDsp *dsp = dsp_with(RATE, PLAIN);
    float *pcm = constant(SECOND, 0.5f);
    bym_dsp_process(dsp, pcm, 480, 100, 0);
    assert(pcm[0] == 0.5f && pcm[958] == 0.5f);
    bym_dsp_process(dsp, pcm + 960, SECOND - 480, 0, 0);
    for (int32_t i = 480; i < SECOND; i++) {
        float drop = pcm[i * 2 - 2] - pcm[i * 2];
        assert(drop >= 0.0f && drop < 0.003f);
    }
    float after_5_ms = pcm[(480 + 239) * 2];
    assert(fabs(after_5_ms / 0.5 - exp(-1.0)) < 0.01);
    assert(pcm[SECOND * 2 - 1] == 0.0f);
    bym_dsp_reset(dsp);
    pcm[0] = pcm[1] = 0.5f;
    bym_dsp_process(dsp, pcm, 1, 100, 0);
    assert(pcm[0] == 0.5f);
    free(pcm);
    bym_dsp_free(dsp);
}

static float with_loudness(BymDsp *dsp, int32_t mdb, int32_t known) {
    bym_dsp_set_track_loudness(dsp, mdb, known);
    return first_sample(dsp, 0.5f, 100, 0) / 0.5f;
}

static void loudness_only_ever_turns_down(void) {
    BymDsp *dsp = dsp_with(RATE, PLAIN);
    assert(fabs(with_loudness(dsp, 6000, 1) - 0.501187) < 1e-5);
    assert(fabs(with_loudness(dsp, 1, 1) - pow(10.0, -0.001 / 20)) < 1e-6);
    assert(fabs(with_loudness(dsp, INT32_MAX, 1) - pow(10.0, -24.0 / 20)) < 1e-6);
    assert(with_loudness(dsp, 0, 1) == 1.0f);
    assert(with_loudness(dsp, -6000, 1) == 1.0f);
    assert(with_loudness(dsp, INT32_MIN, 1) == 1.0f);
    assert(with_loudness(dsp, 6000, 0) == 1.0f);
    bym_dsp_set_opts(dsp, (BymDspOpts){ .limiter = 1 });
    assert(with_loudness(dsp, 6000, 1) == 1.0f);
    bym_dsp_free(dsp);
}

static void limiter_bounds(double level) {
    BymDsp *dsp = dsp_with(RATE, PLAIN);
    float *pcm = sine(RATE, SECOND, 997, level, level / 2);
    bym_dsp_process(dsp, pcm, SECOND, 100, 0);
    assert_finite(pcm, SECOND);
    assert(peak_of(pcm, 0, SECOND, 0) <= CEILING);
    assert(peak_of(pcm, 0, SECOND, 0) > 0.95f);
    for (int32_t i = 0; i < SECOND; i++) assert(fabsf(pcm[i * 2] - 2 * pcm[i * 2 + 1]) < 1e-6f);
    free(pcm);
    bym_dsp_free(dsp);
}

static void limiter_holds_overshoots_and_the_balance(void) {
    limiter_bounds(0.96);
    limiter_bounds(1.0);
    limiter_bounds(pow(10.0, 3.0 / 20));
    limiter_bounds(pow(10.0, 6.0 / 20));
    limiter_bounds(100.0);
}

static void limiter_survives_hostile_samples(void) {
    BymDsp *dsp = dsp_with(RATE, (BymDspOpts){ 1, 1, BYM_EQ_HARMAN, BYM_XFEED_DEFAULT });
    float *pcm = noise(SECOND, 3.0);
    pcm[10] = NAN;
    pcm[21] = INFINITY;
    pcm[30] = -INFINITY;
    pcm[41] = 3e38f;
    bym_dsp_process(dsp, pcm, SECOND, 100, 0);
    assert_finite(pcm, SECOND);
    assert(peak_of(pcm, 0, SECOND, 0) <= CEILING && peak_of(pcm, 0, SECOND, 1) <= CEILING);
    free(pcm);
    bym_dsp_free(dsp);
}

static void limiter_releases_smoothly_to_unity(void) {
    BymDsp *dsp = dsp_with(RATE, PLAIN);
    float *pcm = constant(SECOND, 0.4f);
    pcm[0] = pcm[1] = 2.0f;
    bym_dsp_process(dsp, pcm, SECOND, 100, 0);
    for (int32_t i = 2; i < SECOND; i++) assert(pcm[i * 2] >= pcm[i * 2 - 2]);
    double start = 1 - pcm[2] / 0.4;
    double later = 1 - pcm[2400 * 2] / 0.4;
    assert(start > 0.45 && fabs(later / start - exp(-1.0)) < 0.01);
    assert(pcm[SECOND * 2 - 2] == 0.4f);
    assert_untouched(dsp, 0.95);
    free(pcm);
    bym_dsp_free(dsp);
}

static void limiter_runs_after_volume_and_loudness(void) {
    BymDsp *dsp = dsp_with(RATE, PLAIN);
    assert(first_sample(dsp, 1.5f, 50, 0) == (float)(1.5 * pow(10.0, -22.5 / 20)));
    bym_dsp_set_track_loudness(dsp, 6000, 1);
    assert(first_sample(dsp, 1.5f, 100, 0) == (float)(1.5 * pow(10.0, -6.0 / 20)));
    bym_dsp_free(dsp);
}

static void limiter_off_leaves_overshoots_alone(void) {
    BymDsp *dsp = dsp_with(RATE, PLAIN);
    assert(first_sample(dsp, 1.5f, 100, 0) <= CEILING);
    bym_dsp_set_opts(dsp, UNLIMITED);
    float pcm[2] = { 1.5f, -1.5f };
    bym_dsp_process(dsp, pcm, 1, 100, 0);
    assert(pcm[0] == 1.5f && pcm[1] == -1.5f);
    bym_dsp_free(dsp);
}

static float *impulse_response(int32_t rate, int32_t preset) {
    BymDsp *dsp = dsp_with(rate, (BymDspOpts){ .eq_preset = preset });
    float *pcm = silence(rate / 2);
    pcm[0] = pcm[1] = 1.0f;
    bym_dsp_process(dsp, pcm, rate / 2, 100, 0);
    assert_finite(pcm, rate / 2);
    bym_dsp_free(dsp);
    return pcm;
}

static double level_at(const float *pcm, int32_t rate, double hz) {
    double complex turn = cexp(-I * (TAU * hz / rate));
    double complex phase = 1.0;
    double complex sum = 0.0;
    for (int32_t i = 0; i < rate / 2; i++) {
        sum += pcm[i * 2] * phase;
        phase *= turn;
    }
    return 20 * log10(cabs(sum));
}

static double relative(int32_t preset, double hz) {
    float *pcm = impulse_response(RATE, preset);
    double level = level_at(pcm, RATE, hz) - level_at(pcm, RATE, 1000);
    free(pcm);
    return level;
}

static void presets_have_their_intended_shape(void) {
    assert(relative(BYM_EQ_FLAT, 40) == 0.0);
    assert(relative(BYM_EQ_HARMAN, 40) > 2.5);
    assert(relative(BYM_EQ_HARMAN, 3000) > 1.0);
    assert(relative(BYM_EQ_HARMAN, 14000) > 0.5);
    assert(relative(BYM_EQ_WARM, 60) > 3.0);
    assert(relative(BYM_EQ_WARM, 3000) < -1.0);
    assert(relative(BYM_EQ_WARM, 12000) < -1.0);
    assert(relative(BYM_EQ_VOCAL, 2600) > 2.0);
    assert(relative(BYM_EQ_VOCAL, 40) < -3.0);
    assert(relative(BYM_EQ_AIRPODS, 300) < -1.0);
    assert(relative(BYM_EQ_AIRPODS, 2400) > 2.0);
    assert(relative(BYM_EQ_AIRPODS, 5200) > 1.5);
    assert(relative(BYM_EQ_SONY_XM, 120) < -5.0);
    assert(relative(BYM_EQ_SONY_XM, 200) < -3.0);
    assert(relative(BYM_EQ_SONY_XM, 2300) > 4.0);
    assert(relative(BYM_EQ_HD650, 40) > 4.0);
    assert(relative(BYM_EQ_HD650, 5000) > 0.5);
    assert(relative(BYM_EQ_HD650, 8000) > 3.0);
}

static void a_loud_sine_matches_the_measured_curve(void) {
    float *curve = impulse_response(RATE, BYM_EQ_SONY_XM);
    BymDsp *dsp = dsp_with(RATE, (BymDspOpts){ .eq_preset = BYM_EQ_SONY_XM });
    float *pcm = sine(RATE, SECOND, 2300, 1.0, 1.0);
    bym_dsp_process(dsp, pcm, SECOND, 100, 0);
    double heard = 20 * log10(peak_of(pcm, SECOND / 2, SECOND, 0));
    assert(fabs(heard - level_at(curve, RATE, 2300)) < 0.01);
    free(curve);
    free(pcm);
    bym_dsp_free(dsp);
}

static void preset_never_exceeds_unity(int32_t rate, int32_t preset) {
    float *pcm = impulse_response(rate, preset);
    double loudest = -100;
    for (double hz = 20; hz < rate * 0.49 && hz < 22000; hz *= 1.12) {
        loudest = fmax(loudest, level_at(pcm, rate, hz));
    }
    assert(loudest < 0.01);
    assert(loudest > -0.5);
    free(pcm);
}

static void preamp_offsets_every_boost(void) {
    for (int32_t preset = 1; preset < BYM_EQ_COUNT; preset++) {
        preset_never_exceeds_unity(44100, preset);
        preset_never_exceeds_unity(48000, preset);
        preset_never_exceeds_unity(96000, preset);
    }
}

static void preset_sounds_alike(int32_t rate, int32_t preset, double tolerance) {
    float *expected = impulse_response(48000, preset);
    float *actual = impulse_response(rate, preset);
    for (double hz = 40; hz < 5000; hz *= 2) {
        double gap = level_at(actual, rate, hz) - level_at(expected, 48000, hz);
        assert(fabs(gap) < tolerance);
    }
    free(expected);
    free(actual);
}

static void presets_sound_alike_at_any_rate(void) {
    for (int32_t preset = 1; preset < BYM_EQ_COUNT; preset++) {
        preset_sounds_alike(44100, preset, 0.3);
        preset_sounds_alike(96000, preset, 0.5);
    }
}

static void assert_same_output(BymDsp *a, BymDsp *b) {
    float *left = noise(4800, 0.5);
    float *right = copy_of(left, 4800);
    bym_dsp_process(a, left, 4800, 80, 0);
    bym_dsp_process(b, right, 4800, 80, 0);
    assert(same_bits(left, right, 4800));
    free(left);
    free(right);
}

static void rate_change_and_reset_match_a_fresh_start(void) {
    BymDspOpts opts = { 1, 1, BYM_EQ_SONY_XM, BYM_XFEED_CMOY };
    BymDsp *used = dsp_with(44100, opts);
    float *pcm = noise(SECOND, 1.5);
    bym_dsp_process(used, pcm, SECOND, 30, 0);
    bym_dsp_set_rate(used, 96000);
    bym_dsp_reset(used);
    BymDsp *fresh = dsp_with(96000, opts);
    assert_same_output(used, fresh);
    bym_dsp_reset(used);
    bym_dsp_reset(fresh);
    assert_same_output(used, fresh);
    free(pcm);
    bym_dsp_free(used);
    bym_dsp_free(fresh);
}

static void stays_stable(int32_t rate, int32_t preset) {
    BymDsp *dsp = dsp_with(rate, (BymDspOpts){ 1, 0, preset, BYM_XFEED_JMEIER });
    float *pcm = noise(SECOND, 1.0);
    memset(pcm + SECOND, 0, SECOND * sizeof(*pcm));
    bym_dsp_process(dsp, pcm, SECOND, 100, 0);
    assert_finite(pcm, SECOND);
    assert(peak_of(pcm, 0, SECOND, 0) < 8.0f);
    assert(peak_of(pcm, SECOND - 100, SECOND, 0) < 0.001f);
    free(pcm);
    bym_dsp_free(dsp);
}

static void extreme_rates_stay_stable(void) {
    const int32_t rates[] = { INT32_MIN, 0, 8000, 11025, 22050, 192000, 384000, INT32_MAX };
    for (size_t i = 0; i < sizeof(rates) / sizeof(*rates); i++) {
        for (int32_t preset = 0; preset < BYM_EQ_COUNT; preset++) stays_stable(rates[i], preset);
    }
}

static void crossfeed_levels(int32_t mode, double hz, float levels[2]) {
    BymDsp *dsp = dsp_with(RATE, (BymDspOpts){ .crossfeed = mode });
    float *pcm = sine(RATE, SECOND, hz, 0.5, 0.0);
    bym_dsp_process(dsp, pcm, SECOND, 100, 0);
    levels[0] = peak_of(pcm, SECOND / 2, SECOND, 0);
    levels[1] = peak_of(pcm, SECOND / 2, SECOND, 1);
    free(pcm);
    bym_dsp_free(dsp);
}

static double separation_db(int32_t mode, double hz) {
    float levels[2];
    crossfeed_levels(mode, hz, levels);
    assert(levels[0] > 0.0f && levels[1] > 0.0f);
    return 20 * log10(levels[0] / levels[1]);
}

static void crossfeed_bleeds_lows_more_than_highs(void) {
    const double feeds[BYM_XFEED_COUNT] = { 0, 4.5, 6.0, 9.5 };
    for (int32_t mode = 1; mode < BYM_XFEED_COUNT; mode++) {
        assert(fabs(separation_db(mode, 20) - feeds[mode]) < 0.6);
        assert(separation_db(mode, 8000) > feeds[mode] + 15);
    }
    float off[2];
    crossfeed_levels(BYM_XFEED_OFF, 100, off);
    assert(off[0] > 0.49f && off[1] == 0.0f);
}

static void crossfeed_keeps_centered_bass_level(void) {
    for (int32_t mode = 1; mode < BYM_XFEED_COUNT; mode++) {
        BymDsp *dsp = dsp_with(RATE, (BymDspOpts){ .crossfeed = mode });
        float *pcm = constant(SECOND, 0.5f);
        bym_dsp_process(dsp, pcm, SECOND, 100, 0);
        assert(fabsf(pcm[SECOND * 2 - 2] - 0.5f) < 1e-5f);
        assert(pcm[SECOND * 2 - 2] == pcm[SECOND * 2 - 1]);
        free(pcm);
        bym_dsp_free(dsp);
    }
}

static void empty_calls_are_harmless(void) {
    float pcm[2] = { 0.5f, 0.5f };
    bym_dsp_free(NULL);
    bym_dsp_reset(NULL);
    bym_dsp_set_rate(NULL, RATE);
    bym_dsp_set_opts(NULL, PLAIN);
    bym_dsp_set_track_loudness(NULL, 0, 0);
    bym_dsp_process(NULL, pcm, 1, 0, 0);
    BymDsp *dsp = dsp_with(RATE, PLAIN);
    bym_dsp_process(dsp, NULL, 1, 0, 0);
    bym_dsp_process(dsp, pcm, 0, 0, 0);
    bym_dsp_process(dsp, pcm, -1, 0, 0);
    assert(pcm[0] == 0.5f);
    bym_dsp_free(dsp);
}

int main(void) {
    defaults_pass_audio_bit_for_bit();
    unknown_options_turn_effects_off();
    volume_follows_a_perceptual_curve();
    volume_changes_glide_and_settle_exactly();
    loudness_only_ever_turns_down();
    limiter_holds_overshoots_and_the_balance();
    limiter_survives_hostile_samples();
    limiter_releases_smoothly_to_unity();
    limiter_runs_after_volume_and_loudness();
    limiter_off_leaves_overshoots_alone();
    presets_have_their_intended_shape();
    a_loud_sine_matches_the_measured_curve();
    preamp_offsets_every_boost();
    presets_sound_alike_at_any_rate();
    rate_change_and_reset_match_a_fresh_start();
    extreme_rates_stay_stable();
    crossfeed_bleeds_lows_more_than_highs();
    crossfeed_keeps_centered_bass_level();
    empty_calls_are_harmless();
    puts("dsp tests passed");
    return 0;
}
