#ifndef BLOODYM_ENGINE_H
#define BLOODYM_ENGINE_H

#include <stdint.h>

typedef struct BymEngine BymEngine;

BymEngine *bym_create(int32_t null_output);
void bym_destroy(BymEngine *engine);
int32_t bym_load(BymEngine *engine, const char *url, const char *user_agent);
void bym_set_paused(BymEngine *engine, int32_t paused);
void bym_stop(BymEngine *engine);
void bym_seek_ms(BymEngine *engine, int64_t target_ms);
void bym_set_volume(BymEngine *engine, int32_t volume_pct, int32_t muted);
int32_t bym_state(BymEngine *engine);
int32_t bym_failure(BymEngine *engine);
int64_t bym_pos_ms(BymEngine *engine);
int64_t bym_dur_ms(BymEngine *engine);
uint64_t bym_frames_decoded(BymEngine *engine);
uint64_t bym_state_seq(BymEngine *engine);
uint64_t bym_wait_change(BymEngine *engine, uint64_t seen_seq);
void bym_unwatch(BymEngine *engine);
int32_t bym_wait_done(BymEngine *engine);
int32_t bym_last_error(BymEngine *engine, uint8_t *buf, int32_t cap);
uint64_t bym_rss_kb(void);

#endif
