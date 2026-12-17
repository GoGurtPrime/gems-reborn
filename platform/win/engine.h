/* engine.h - the GEMS machine plus live audio output on Windows.
 *
 * THREADING.  The machine (core/gems.c) is not thread-safe, so exactly one
 * thread ever touches it: the audio thread, which wakes when WASAPI wants
 * more audio, renders into the device buffer, and applies commands.  Every
 * other thread (UI, MIDI) calls the engine_* functions below, which only
 * append a small record to a command queue guarded by a slim lock held for a
 * few instructions; the audio thread copies the queue out under the same lock
 * at the start of each wake-up and applies the records in order.  Nothing
 * waits for the audio thread and it never waits for the UI.  Meters travel
 * the other way: the audio thread publishes plain values the UI reads with
 * benign races (a torn read shows one slightly stale bar).
 *
 * Bank replacement copies the new bank on the calling thread and the audio
 * thread hands it to gems_set_bank().
 */
#ifndef GEMS_ENGINE_H
#define GEMS_ENGINE_H

#include "../../core/gems.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct engine engine;

typedef struct engine_device {
    char id[256];               /* UTF-8 endpoint id, pass to engine_start */
    char name[128];             /* friendly name */
    int  is_default;
} engine_device;

/* Lists active output devices; returns how many were stored (<= max). */
int engine_list_devices(engine_device *out, int max);

/* Builds the machine (banks are copied).  NULL on failure. */
engine *engine_create(const gems_banks *banks);
void engine_destroy(engine *e);

/* Opens the output device (NULL or "" = the default) and starts the audio
 * thread.  Returns 0 or a negative error; engine_error() describes it. */
int  engine_start(engine *e, const char *device_id);
void engine_stop(engine *e);
int  engine_running(const engine *e);
const char *engine_error(const engine *e);

/* Output level multiplier, 0..2. */
void engine_set_volume(engine *e, float volume);

/* GEMS calls, from any thread.  Same meaning as the gems_* functions. */
void engine_start_song(engine *e, int song);
void engine_stop_song(engine *e, int song);
void engine_set_tempo(engine *e, int tempo);
void engine_pause_all(engine *e);
void engine_resume_all(engine *e);
void engine_stop_all(engine *e);
void engine_prog_change(engine *e, int channel, int program);
void engine_note_on(engine *e, int channel, int note);
void engine_note_off(engine *e, int channel, int note);
void engine_pitch_bend(engine *e, int channel, int bend);
void engine_sustain(engine *e, int channel, int on);
void engine_set_priority(engine *e, int channel, int priority);
void engine_set_env(engine *e, int channel, int envelope);
void engine_retrig_env(engine *e, int channel, int on);
void engine_set_bank(engine *e, gems_bank_id which, const uint8_t *data, size_t len);

/* Reads from any thread. */
#define ENGINE_SCOPE 4096
typedef struct engine_meters {
    int   fm_key[6];            /* operators keyed on, bit mask */
    unsigned long fm_keyons[6];
    int   fm_freq[6];
    int   psg_atten[4];         /* 0 loudest .. 15 off */
    int   psg_period[4];
    int   dac_active;           /* sample data was written recently */
    float peak_l, peak_r;       /* peak since the last call, 0..1 */
    unsigned long fm_writes, psg_writes, dac_writes;
    uint8_t fm_reg[2][256];     /* last value written to each YM2612 register */
    gems_seq_chan seq[16];      /* the driver's channel control blocks (gems_seq_state) */
    int   seq_sbpt;             /* driver tempo: sub-beats per 60 Hz tick x 256, -1 unknown */
    unsigned long long frames;  /* machine frames rendered so far (GEMS_SAMPLE_RATE) */
} engine_meters;
void engine_get_meters(engine *e, engine_meters *m);       /* resets the peaks */
/* Copies the most recent `n` (<= ENGINE_SCOPE) mono frames at GEMS_SAMPLE_RATE. */
void engine_get_scope(engine *e, int16_t *out, int n);

typedef struct engine_stats {
    int    device_rate;         /* Hz the device runs at */
    int    device_channels;
    int    period_frames;       /* the device's wake-up period */
    int    buffer_frames;       /* its buffer */
    double buffer_ms;           /* average audio queued ahead of the speaker, ms */
    double period_ms;
    double stream_latency_ms;   /* what WASAPI reports for the stream */
    unsigned long callbacks;    /* audio thread wake-ups that produced audio */
    unsigned long underruns;    /* wake-ups that found the device buffer empty */
    unsigned long frames_out;   /* device frames written */
    unsigned long commands;     /* commands applied */
    unsigned long dropped;      /* commands dropped because the queue was full */
    unsigned long banks;        /* bank replacements applied */
    int    low_latency;         /* IAudioClient3 small-period path in use */
    char   device_name[128];
} engine_stats;
void engine_get_stats(engine *e, engine_stats *s);

/* Test hook: renders frames without a device (no audio thread running). */
void engine_render_offline(engine *e, int16_t *out, size_t frames);

#ifdef __cplusplus
}
#endif
#endif
