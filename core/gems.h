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

/* The four banks.  Each has its own fixed region of the 24-bit "68000
 * space", so a bank can be replaced by a larger one at any time as long as
 * it fits the capacity below. */
typedef enum gems_bank {
    GEMS_BANK_PATCHES, GEMS_BANK_ENVELOPES, GEMS_BANK_SEQUENCES, GEMS_BANK_SAMPLES,
    GEMS_NBANKS
} gems_bank_id;
#define GEMS_PATCH_MAX  0x040000u       /* 256 KB */
#define GEMS_ENV_MAX    0x040000u       /* 256 KB */
#define GEMS_SEQ_MAX    0x100000u       /*   1 MB */
#define GEMS_SAMPLE_MAX 0x800000u       /*   8 MB */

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

/* Replaces a bank while the driver runs.  The data is copied.  Returns 0, or
 * -1 if it is larger than the bank's capacity.  For the patch bank the driver
 * is also told to reload every patch whose bytes changed (command 3) so
 * channels using it pick up the edit at their next note.  Sequences, envelopes
 * and samples are read from the bank as they play, so they just change.
 * Call it from the thread that calls gems_render(). */
int gems_set_bank(gems *g, gems_bank_id which, const uint8_t *data, size_t len);
const uint8_t *gems_bank(const gems *g, gems_bank_id which, size_t *len);

/* Read-only views of what the driver has done to the chips, for meters.
 * They reflect writes the Z80 has made, in the render position reached so far. */
int  gems_fm_key(const gems *g, int ch);              /* FM channel 0-5: operators keyed on (bit mask, 0 = off) */
unsigned long gems_fm_keyons(const gems *g, int ch);  /* key-on events so far */
int  gems_fm_freq(const gems *g, int ch);             /* block << 11 | f-number */
int  gems_fm_reg(const gems *g, int part, int reg);   /* last value written to a YM2612 register */
int  gems_dac_enabled(const gems *g);                 /* sample playback mode on (register 2B) */
int  gems_psg_period(const gems *g, int ch);          /* tone 0-2: 10-bit divider; 3: noise control */
int  gems_psg_attenuation(const gems *g, int ch);     /* 0 loudest .. 15 off */

/* For tests and debugging. */
const uint8_t *gems_z80_ram(const gems *g);            /* 8192 bytes */
unsigned long  gems_fm_writes(const gems *g);          /* YM2612 data writes so far */
unsigned long  gems_psg_writes(const gems *g);
unsigned long  gems_dac_writes(const gems *g);         /* writes to YM register 2A */
/* Records each byte written to the DAC (up to `max`) with the Z80 cycle count at the write
 * (3,579,545 Hz); restarting clears it.  Returns 0 or -1 (out of memory). */
int            gems_dac_capture_start(gems *g, size_t max);
const uint8_t *gems_dac_captured(const gems *g, size_t *n, const unsigned long **cycles);
unsigned long  gems_z80_cycles(const gems *g);

/* Read-only view of the driver's sequencer, for a playhead.  It reads the
 * GEMS 2.5 driver's 16 channel control blocks (CCBs, 32 bytes each at Z80
 * $1B80; offsets as named in Z80.ASM: CCBADDR +3..5, CCBFLAGS +6, CCBTIMER
 * +7..8, CCBSNUM +14, CCBVCHAN +15, CCBLOOP0-3 +16..27) and its tempo word
 * SBPT (sub-beats per 60 Hz tick, 8 fraction bits; found 5 bytes before the
 * address the reset vector jumps to).  Another driver version may lay these
 * out differently. */
typedef struct gems_seq_chan {
    int  in_use;        /* CCBFLAGS bit 0 */
    int  running;       /* bit 4 (not paused) */
    int  muted;         /* bit 1 */
    int  sfx_tempo;     /* bit 3: runs at 150 bpm */
    int  seq, vchan;    /* sequence number and channel within the sequence */
    long offset;        /* next byte it reads, as an offset into the sequence bank (-1 if outside it) */
    long tag;           /* first byte of its 16-byte read-ahead buffer, same terms (-1 if invalid) */
    int  remaining;     /* sub-beats (1/24 beat) until it reads again: -CCBTIMER */
    int  loops[4];      /* loop stack counters: 0 free, 127 endless, else passes left */
    int  patch;         /* CCBPNUM */
} gems_seq_chan;
/* Fills out[16]; *sbpt (may be NULL) gets SBPT, or -1 if it cannot be found.
 * Returns the number of CCBs in use. */
int gems_seq_state(const gems *g, gems_seq_chan out[16], int *sbpt);

#ifdef __cplusplus
}
#endif
#endif
