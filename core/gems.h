/*
 * gems.h - a Genesis sound system in a box, running the original GEMS Z80
 * driver unmodified.
 *
 * The machine is just the part of a Genesis the driver can see: a Z80 with
 * 8 KB of RAM, a YM2612, an SN76489, the bank register and a window onto
 * "68000 space" holding the four GEMS data banks.  The functions below are
 * the same calls a game makes through GEMS.A (gemsstartsong and friends);
 * they put the same bytes into the driver's command queue.
 *
 * Plain C, no platform calls: the caller supplies the driver image and the
 * banks as byte buffers and pulls audio out with gems_render().
 */
#ifndef GEMS_H
#define GEMS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Output rate of the YM2612 on an NTSC Genesis: 53693175 / 1008 Hz. */
#define GEMS_SAMPLE_RATE 53267

typedef struct gems gems;

typedef struct gems_banks {
    const uint8_t *z80;      size_t z80_len;      /* driver image (Z80.ASM bytes) */
    const uint8_t *patches;  size_t patches_len;  /* PBANK */
    const uint8_t *envelopes;size_t envelopes_len;/* MBANK */
    const uint8_t *sequences;size_t sequences_len;/* SBANK */
    const uint8_t *samples;  size_t samples_len;  /* DBANK */
} gems_banks;

/* Builds the machine, loads the driver and sends it the bank pointers
 * (what gemsinit does).  The buffers are copied.  NULL if out of memory or
 * the driver image is larger than Z80 RAM. */
gems *gems_create(const gems_banks *banks);
void  gems_destroy(gems *g);

/* Runs the machine and writes `frames` stereo frames (interleaved, signed
 * 16-bit, GEMS_SAMPLE_RATE Hz). */
void gems_render(gems *g, int16_t *out, size_t frames);

/* The GEMS.A calls.  Each queues bytes for the driver; they are fed to it
 * as its command queue has room, in order. */
void gems_start_song(gems *g, int song);
void gems_stop_song(gems *g, int song);
void gems_set_tempo(gems *g, int tempo);
void gems_pause_all(gems *g);
void gems_resume_all(gems *g);
void gems_stop_all(gems *g);
void gems_lock_channel(gems *g, int channel);
void gems_unlock_channel(gems *g, int channel);
void gems_prog_change(gems *g, int channel, int program);
void gems_note_on(gems *g, int channel, int note);
void gems_note_off(gems *g, int channel, int note);
void gems_set_priority(gems *g, int channel, int priority);
void gems_pitch_bend(gems *g, int channel, int bend);   /* signed 8.8 semitones */
void gems_set_env(gems *g, int channel, int envelope);
void gems_retrig_env(gems *g, int channel, int on);
void gems_sustain(gems *g, int channel, int on);

/* For tests and debugging. */
const uint8_t *gems_z80_ram(const gems *g);            /* 8192 bytes */
unsigned long  gems_fm_writes(const gems *g);          /* YM2612 data writes so far */
unsigned long  gems_psg_writes(const gems *g);
unsigned long  gems_dac_writes(const gems *g);         /* writes to YM register 2A */

#ifdef __cplusplus
}
#endif
#endif
