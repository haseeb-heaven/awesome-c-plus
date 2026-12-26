/*
 * caudacity.h — shared types and entry points of the caudacity audio editor.
 *
 * The editor works on one interleaved float32 audio buffer ("Audio") plus a
 * clipboard and a snapshot undo/redo history ("Session"). Every source file
 * in this app is Modern C+ (compiled in the compiler's default safe mode):
 * DSP, WAV/AIFF codecs, the miniaudio decoder bridge, playback/recording,
 * the command language and the SDL3 GUI all operate on these structures.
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

typedef struct {
    int channels;
    int rate;
    size_t frames;
    size_t cap;
    float *data;
} Audio;

typedef struct {
    float *data;
    size_t frames;
    int channels;
    int rate;
} Snapshot;

typedef struct {
    Snapshot *undo;
    int undo_n;
    int undo_cap;
    Snapshot *redo;
    int redo_n;
    int redo_cap;
    int limit;
    size_t bytes_limit;
} History;

typedef struct {
    Audio a;
    Audio clip;
    int has_clip;
    History hist;
    size_t cursor;
    size_t sel_a;
    size_t sel_b;
    int sel_active;
    int dirty;
    char path[CAU_MAX_PATH];
    char status[256];
    int export_fmt;
} Session;

typedef struct {
    double b0, b1, b2, a1, a2;
} Biquad;

/* ---- audio buffer (dsp.hp) ---- */
void audio_init(Audio *a);
void audio_free(Audio *a);
int audio_reserve(Audio *a, size_t frames);
int audio_resize(Audio *a, size_t frames);
int audio_set(Audio *a, int channels, int rate, size_t frames);
int audio_clone(Audio *dst, const Audio *src);

/* ---- DSP (dsp.hp) ---- */
double dsp_peak(const Audio *a, size_t start, size_t end);
double dsp_peak_db(const Audio *a, size_t start, size_t end);
double dsp_rms(const Audio *a, size_t start, size_t end);
double dsp_rms_db(const Audio *a, size_t start, size_t end);
int dsp_gain(Audio *a, size_t start, size_t end, double gain);
int dsp_gain_db(Audio *a, size_t start, size_t end, double db);
int dsp_normalize(Audio *a, size_t start, size_t end, double peak_db, double *out_gain);
int dsp_fade(Audio *a, size_t start, size_t end, int fade_in, size_t fade_frames);
int dsp_silence(Audio *a, size_t start, size_t end);
int dsp_reverse(Audio *a, size_t start, size_t end);
int dsp_delete(Audio *a, size_t start, size_t end);
int dsp_insert(Audio *a, size_t at, const float *src, size_t frames, int src_channels);
int dsp_trim(Audio *a, size_t start, size_t end);
int dsp_convert_channels(Audio *a, int new_channels);

/* Biquad filter design (RBJ audio EQ cookbook) and application. */
int biquad_lowpass(Biquad *q, double rate, double freq, double qval);
int biquad_highpass(Biquad *q, double rate, double freq, double qval);
int biquad_peaking(Biquad *q, double rate, double freq, double qval, double gain_db);
int biquad_lowshelf(Biquad *q, double rate, double freq, double gain_db);
int biquad_highshelf(Biquad *q, double rate, double freq, double gain_db);
void dsp_biquad_apply(Audio *a, size_t start, size_t end, const Biquad *q);

/* ---- history / session (dsp.hp) ---- */
void session_init(Session *s);
void session_free(Session *s);
void session_set_audio(Session *s, Audio *a, const char *path);
void session_selection_clear(Session *s);
void session_selection_set(Session *s, size_t a, size_t b);
int session_selection_or_all(const Session *s, size_t *start, size_t *end);
void session_status(Session *s, const char *fmt, ...);
int history_push(Session *s);
int history_undo(Session *s);
int history_redo(Session *s);
void history_clear(Session *s);
int session_copy(Session *s, size_t start, size_t end);
int session_cut(Session *s, size_t start, size_t end);
int session_paste(Session *s, size_t at);
int session_trim(Session *s, size_t start, size_t end);
int session_silence(Session *s, size_t start, size_t end);
int session_fade(Session *s, size_t start, size_t end, int fade_in, size_t fade_frames);
int session_normalize(Session *s, size_t start, size_t end, double peak_db);
int session_amplify(Session *s, size_t start, size_t end, double db);
int session_reverse(Session *s, size_t start, size_t end);
int session_eq(Session *s, size_t start, size_t end, int band, double freq, double gain_db, double qval);
int session_filter(Session *s, size_t start, size_t end, int highpass, double freq, double qval);
int session_convert_channels(Session *s, int channels);
int session_undo(Session *s);
int session_redo(Session *s);

/* ---- formats (formats.hp) ---- */
int audio_load(const char *path, Audio *out, char *info, size_t info_len, char *err, size_t err_len);
int audio_write_file(const char *path, const Audio *a, int fmt, char *err, size_t err_len);
const char *format_name(int fmt);
int format_parse(const char *text, int *out_fmt);
const char *format_extension(int fmt);
int audio_parse_wav(const unsigned char *buf, size_t len, Audio *out, char *desc, size_t desc_len, char *err, size_t err_len);
int audio_parse_aiff(const unsigned char *buf, size_t len, Audio *out, char *desc, size_t desc_len, char *err, size_t err_len);
int audio_write_wav(const char *path, const Audio *a, int fmt, char *err, size_t err_len);
int audio_write_aiff(const char *path, const Audio *a, int fmt, char *err, size_t err_len);

/* ---- command language (script.hp) ---- */
int script_exec(Session *s, const char *line, char *err, size_t err_len);
int script_exec_argv(Session *s, int argc, char **argv, char *err, size_t err_len);
int script_parse_time(const char *tok, int rate, size_t *out_frames, char *err, size_t err_len);
int script_is_op(const char *name);

/* ---- audio device engine (engine.hp) ---- */
void engine_init(void *eng);
void engine_shutdown(void *eng);
int engine_play_start(void *eng, const Audio *a, size_t start, size_t end);
void engine_play_stop(void *eng);
int engine_play_active(void *eng);
size_t engine_play_position(void *eng);
int engine_recording(void *eng);
int engine_record_start(void *eng, int channels, int rate);
void engine_record_stop(void *eng, Audio *out, int keep);
int engine_record_blocking(void *eng, double seconds, int channels, int rate, Audio *out, char *err, size_t err_len);
int engine_play_blocking(void *eng, const Audio *a, size_t start, size_t end, char *err, size_t err_len);
const char *engine_backend(void *eng);

/* ---- GUI (gui.hp) ---- */
int gui_run(const char *file, const char *script, const char *shot_path, int export_fmt, char *err, size_t err_len);

#endif
