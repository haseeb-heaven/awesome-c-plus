/* Public interface of the C+ DOOM episode-one engine.
 * Ported from R44VC0RP/bloom (GPL-2.0). See NOTICE.
 */
#ifndef DOOM_ENGINE_H
#define DOOM_ENGINE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DOOM_W 320
#define DOOM_H 200
#define DOOM_AUDIO_FRAMES 1260 /* stereo frames per tick (1/35 s at 44100 Hz) */
#define DOOM_WAD_MAX 8388608u
#define DOOM_WAD_MD5 "f0cefca49926d00903cf57551d901abe"

/* Copies a shareware doom1.wad (must be <= DOOM_WAD_MAX bytes) into engine
 * state. Returns 0 on success, -1 when the size is out of range. */
int doom_load_wad(const void *data, unsigned long size);

/* Advances one 35 Hz tic. keys bits: 1 forward, 2 back, 4 turn left,
 * 8 turn right, 16 strafe left, 32 strafe right, 64 fire, 128 use,
 * 256 walk, 512..2048 weapon 1..5, 4096 automap. */
void doom_tick(uint32_t keys, float turn);

/* Last framebuffer, 320x200 RGBA8888 (little-endian bytes R,G,B,A). */
const uint32_t *doom_framebuffer(void);
/* Last 1/35 s stereo audio, interleaved float32, DOOM_AUDIO_FRAMES*2 samples. */
const float *doom_audio(void);

/* State inspection for the host HUD/autoplay driver. */
uint32_t doom_mode(void);
uint32_t doom_level(void);
uint32_t doom_tic(void);
void doom_player(float *x, float *y, float *a, int32_t *hp);
uint32_t doom_kills(void);
void doom_stats(uint32_t *kills, uint32_t *total_kills, uint32_t *items,
                uint32_t *secrets, uint32_t *key, uint32_t *own);

/* Save/restore the entire game state (for deterministic proof runs). */
unsigned long doom_state_size(void);
void doom_state_save(void *dst);
int doom_state_restore(const void *src);

/* Optional direct control for the menu/proof driver: start a given level
 * (1..9) fresh or continue, bypassing only the UI menus. */
void doom_start_level(uint32_t level, int fresh);
void doom_set_skill(uint32_t skill);

/* Deterministic autoplay driver for proof runs: fills this tic's key bits and
 * turn delta from the engine's own gameplay state (no state poking). */
void doom_bot_reset(void);
void doom_bot_think(uint32_t *keys_out, float *turn_out);

#ifdef __cplusplus
}
#endif

#endif
