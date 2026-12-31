/*
 * caudacity.h — shared constants of the caudacity audio editor.
 *
 * The editor works on one interleaved float32 audio buffer ("Audio") plus a
 * clipboard and a snapshot undo/redo history ("Session"). Every source file
 * in this app is Modern C+: the audio buffer, biquad filter, undo history
 * and editing session are C+ classes (dsp.hp) backed by the C+ stdlib
 * vector<float> and string containers, the codecs live in formats.hp, the
 * miniaudio playback/recording device in engine.hp, and the command language
 * and SDL3 GUI in script.hp / gui.hp.
 */
#ifndef CAUDACITY_H
#define CAUDACITY_H

#include <stddef.h>
#include <stdint.h>

#define CAU_VERSION "0.1.0"
#define CAU_MAX_CHANNELS 8
#define CAU_MAX_PATH 1024

/* Export formats. */
enum {
    CAU_FMT_WAV16 = 0,
    CAU_FMT_WAV24 = 1,
    CAU_FMT_WAV32F = 2,
    CAU_FMT_WAV32 = 3,
    CAU_FMT_AIFF16 = 4,
    CAU_FMT_AIFF24 = 5
};

#endif
