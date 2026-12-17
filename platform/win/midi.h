/* midi.h - MIDI input (winmm) and the mapping from MIDI messages to GEMS.
 *
 * The mapping follows the "MIDI equivalent" entries in the GEMS manual:
 *   note on/off, program change, pitch bend (+-2 semitones), and controllers
 *   16 tempo (value + 40 bpm)      64 sustain         19 priority
 *   68 modulator trigger mode      80 modulator #     82 start sequence
 * plus 120/123 (all sound / notes off), which the driver has no opcode for,
 * so held notes are tracked and released one by one. */
#ifndef GEMS_MIDI_H
#define GEMS_MIDI_H

#include "engine.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct midi_router {
    engine *e;
    int channel_override;           /* -1: use the message's own channel, else 0-15 */
    unsigned char held[16][16];     /* note bitmaps, 128 bits per channel */
    unsigned long messages;         /* messages routed so far */
    unsigned char last[3];          /* last message, for display */
} midi_router;

void midi_router_init(midi_router *r, engine *e);
/* One complete channel message (status, data1, data2).  Thread safe so far
 * as the engine is: call it from one thread at a time. */
void midi_router_feed(midi_router *r, int status, int d1, int d2);
void midi_router_all_off(midi_router *r);

typedef struct midi_in midi_in;
int  midi_list_devices(char names[][64], int max);
/* Opens device `index` (winmm numbering) and routes its messages through the
 * router.  NULL on failure. */
midi_in *midi_open(int index, midi_router *r);
void midi_close(midi_in *m);

#ifdef __cplusplus
}
#endif
#endif
