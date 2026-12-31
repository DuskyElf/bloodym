#ifndef BLOODYM_DSP_H
#define BLOODYM_DSP_H

#include <stdint.h>

#define BYM_EQ_BANDS 10

enum {
    BYM_EQ_FLAT = 0,
    BYM_EQ_HARMAN = 1,
    BYM_EQ_WARM = 2,
    BYM_EQ_VOCAL = 3,
    BYM_EQ_AIRPODS = 4,
    BYM_EQ_SONY_XM = 5,
    BYM_EQ_HD650 = 6,
    BYM_EQ_CUSTOM = 7,
    BYM_EQ_COUNT = 8
};

enum {
    BYM_BAND_LOW_SHELF = 0,
    BYM_BAND_PEAK = 1,
    BYM_BAND_HIGH_SHELF = 2
};

enum {
    BYM_XFEED_OFF = 0,
    BYM_XFEED_DEFAULT = 1,
    BYM_XFEED_CMOY = 2,
    BYM_XFEED_JMEIER = 3,
    BYM_XFEED_COUNT = 4
};

typedef struct {
    int32_t normalize;
    int32_t limiter;
    int32_t eq_preset;
    int32_t crossfeed;
} BymDspOpts;

typedef struct {
    int32_t shape;
    int32_t hz;
    int32_t gain_tenths;
    int32_t q_centi;
} BymEqBand;

typedef struct BymDsp BymDsp;

BymDsp *bym_dsp_new(int32_t sample_rate);
void bym_dsp_free(BymDsp *dsp);
void bym_dsp_reset(BymDsp *dsp);
void bym_dsp_set_rate(BymDsp *dsp, int32_t sample_rate);
void bym_dsp_set_opts(BymDsp *dsp, BymDspOpts opts);
void bym_dsp_set_custom_eq(BymDsp *dsp, const BymEqBand bands[BYM_EQ_BANDS]);
void bym_dsp_set_track_loudness(BymDsp *dsp, int32_t loudness_mdb, int32_t has_loudness);
void bym_dsp_process(BymDsp *dsp, float *pcm, int32_t frames, int32_t volume_pct, int32_t muted);

#endif
