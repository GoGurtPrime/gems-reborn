/*
 * gemssmf.h - Standard MIDI Files to and from GEMS sequences.
 *
 * A GEMS sequence (gems_sequence, gemsmodel.h) is already a MIDI-like event
 * list in 1/24 beats, so the mapping is direct:
 *
 *   MIDI                         GEMS event
 *   note on + matching off       note (status $90) with its duration
 *   program change               program change ($C0)
 *   pitch bend                   pitch bend ($E0), the two data bytes as they are
 *   controller 7, 16, 18, 19,    the same controller ($B0): the opcodes the
 *   64, 68, 70-73, 75, 76,       GEMS compiler gives a meaning to (volume, tempo,
 *   80-84                        mute, priority, sustain, loops, labels...)
 *   tempo meta event (FF 51)     controller 16 = bpm - 40 on channel 0
 *                                (clamped to GEMS's 40-167 bpm)
 *
 * Everything else (other controllers, aftertouch, sysex, other meta events)
 * has no GEMS meaning and is dropped and counted.  Times are rounded to the
 * nearest 1/24 beat; a quarter note is one beat.
 *
 * Export writes a format 1 file at 96 ticks per beat: a conductor track
 * (name, tempo map for other programs to show) and one track per GEMS channel
 * on the MIDI channel of the same number.  What MIDI cannot carry (the value
 * byte of If, Store and Special, which GEMS keeps in the record's duration
 * field, leftover duration fields, records with no MIDI form) travels in
 * sequencer-specific meta events (FF 7F, id $7D "GEMS"), so a file this
 * module wrote imports back to the same events on every channel.  Other
 * programs ignore those.
 *
 * Plain C99, no I/O.
 */
#ifndef GEMS_SMF_H
#define GEMS_SMF_H

#include "gemsmodel.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    GEMS_SMF_OK         =  0,
    GEMS_SMF_BAD        = -1,   /* not a MIDI file, or a damaged one */
    GEMS_SMF_SMPTE      = -2,   /* SMPTE time division: not supported */
    GEMS_SMF_FORMAT2    = -3,   /* format 2 (independent patterns): not supported */
    GEMS_SMF_MEMORY     = -4,
    GEMS_SMF_CHANNELS   = -5    /* (never: MIDI has 16 channels, GEMS 16) */
};

/* Import options. */
enum {
    GEMS_SMF_COMPACT = 1    /* number the MIDI channels in use 0, 1, 2... in order
                               (a GEMS sequence stops at its first empty channel);
                               otherwise MIDI channel n becomes GEMS channel n */
};

typedef struct gems_smf_info {
    int format, tracks, division;       /* from the header */
    int gems_file;                      /* written by gems_smf_export: read exactly */
    int notes, programs, bends, controllers, tempos;   /* events made */
    int dropped_controllers;            /* controllers GEMS has no meaning for */
    int dropped_other;                  /* aftertouch, sysex, other meta events */
    int unmatched_offs;                 /* note offs with no note sounding */
    int open_notes;                     /* notes never released: ended at the last event */
    int clamped_tempos;                 /* tempos outside 40-167 bpm */
    int rounded;                        /* events not on a 1/24 beat boundary */
    int channels;                       /* GEMS channels used */
    int channel_map[16];                /* MIDI channel -> GEMS channel, -1 if unused */
    uint32_t length;                    /* last event or note end, 1/24 beats */
} gems_smf_info;

/* Reads a format 0 or 1 Standard MIDI File into `out`, which must be empty
 * (zeroed, or cleared with gems_seq_clear).  The name is left alone.  `info`
 * may be NULL.  Returns GEMS_SMF_OK or a negative code. */
int gems_smf_import(const uint8_t *buf, size_t len, unsigned flags,
                    gems_sequence *out, gems_smf_info *info);

/* Writes `s` as a format 1 file.  Returns a malloc'd buffer (free it), or
 * NULL if out of memory. */
uint8_t *gems_smf_export(const gems_sequence *s, size_t *len);

const char *gems_smf_error(int code);

#ifdef __cplusplus
}
#endif
#endif
