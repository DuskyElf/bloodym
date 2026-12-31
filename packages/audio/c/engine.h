#ifndef BLOODYM_ENGINE_H
#define BLOODYM_ENGINE_H

#include <stdint.h>

typedef struct BymEngine BymEngine;

enum { BYM_SNAP_STATE, BYM_SNAP_FAILURE, BYM_SNAP_POS, BYM_SNAP_DUR, BYM_SNAP_FRAMES, BYM_SNAP_TRACK, BYM_SNAP_RATE, BYM_SNAP_LEN };

BymEngine *bym_create(int32_t null_output);
void bym_destroy(BymEngine *engine);
int32_t bym_load(BymEngine *engine, const char *url, const char *user_agent);
int32_t bym_load_track(BymEngine *engine, const char *url, const char *user_agent, int32_t loudness_mdb, int32_t has_loudness);
void bym_set_paused(BymEngine *engine, int32_t paused);
void bym_stop(BymEngine *engine);
void bym_prepare(BymEngine *engine, uint64_t track, const char *url, const char *user_agent);
void bym_prepare_track(BymEngine *engine, uint64_t track, const char *url, const char *user_agent, int32_t loudness_mdb, int32_t has_loudness);
void bym_seek_ms(BymEngine *engine, uint64_t track, int64_t target_ms);
void bym_set_volume(BymEngine *engine, int32_t volume_pct, int32_t muted);
void bym_set_audio(BymEngine *engine, int32_t normalize, int32_t limiter, int32_t eq_preset, int32_t crossfeed);
void bym_set_eq_bands(BymEngine *engine, const int32_t *packed, int32_t count);
void bym_snapshot(BymEngine *engine, int64_t *out);
uint64_t bym_state_seq(BymEngine *engine);
uint64_t bym_wait_change(BymEngine *engine, uint64_t seen_seq);
void bym_unwatch(BymEngine *engine);
int32_t bym_wait_done(BymEngine *engine);
int32_t bym_last_error(BymEngine *engine, uint8_t *buf, int32_t cap);
uint64_t bym_rss_kb(void);

#endif
