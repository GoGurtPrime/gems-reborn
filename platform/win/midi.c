#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

#include "midi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* MIDI note 60 is C4; the driver counts C4 as 48 (the compiler subtracts 12 too). */
static int driver_note(int midi_note) { return midi_note - 12; }

void midi_router_init(midi_router *r, engine *e)
{
    memset(r, 0, sizeof *r);
    r->e = e;
    r->channel_override = -1;
}

static void held_set(midi_router *r, int ch, int note, int on)
{
    if (on) r->held[ch][note >> 3] |= (unsigned char)(1 << (note & 7));
    else    r->held[ch][note >> 3] &= (unsigned char)~(1 << (note & 7));
}

void midi_router_all_off(midi_router *r)
{
    int ch, n;
    for (ch = 0; ch < 16; ch++)
        for (n = 0; n < 128; n++)
            if (r->held[ch][n >> 3] & (1 << (n & 7)))
                engine_note_off(r->e, ch, driver_note(n));
    memset(r->held, 0, sizeof r->held);
}

void midi_router_feed(midi_router *r, int status, int d1, int d2)
{
    int kind = status & 0xF0;
    int ch = r->channel_override >= 0 ? r->channel_override : (status & 15);
    engine *e = r->e;

    r->messages++;
    r->last[0] = (unsigned char)status; r->last[1] = (unsigned char)d1; r->last[2] = (unsigned char)d2;
    switch (kind) {
    case 0x90:
        if (d1 < 12 || d1 > 107)
            break;                                  /* outside the chips' C0-B7 */
        if (d2) {
            held_set(r, ch, d1, 1);
            engine_note_on(e, ch, driver_note(d1));
            break;
        }
        /* fall through: note on with velocity 0 is a note off */
    case 0x80:
        if (d1 < 12 || d1 > 107)
            break;
        held_set(r, ch, d1, 0);
        engine_note_off(e, ch, driver_note(d1));
        break;
    case 0xC0:
        engine_prog_change(e, ch, d1);
        break;
    case 0xE0:
        /* 14-bit, 8192 centre; +-2 semitones as signed 8.8 */
        engine_pitch_bend(e, ch, ((d1 | (d2 << 7)) - 8192) * 512 / 8192);
        break;
    case 0xB0:
        switch (d1) {
        case 64: engine_sustain(e, ch, d2 >= 64); break;
        case 16: engine_set_tempo(e, d2 + 40); break;
        case 19: engine_set_priority(e, ch, d2); break;
        case 68: engine_retrig_env(e, ch, d2 >= 64); break;
        case 80: engine_set_env(e, ch, d2); break;
        case 82: engine_start_song(e, d2); break;
        case 120: case 123: midi_router_all_off(r); break;
        default: break;
        }
        break;
    default:
        break;
    }
}

/* ---- winmm ---- */

struct midi_in {
    HMIDIIN h;
    midi_router *r;
};

int midi_list_devices(char names[][64], int max)
{
    UINT n = midiInGetNumDevs(), i;
    int count = 0;
    for (i = 0; i < n && count < max; i++) {
        MIDIINCAPSA caps;
        if (midiInGetDevCapsA(i, &caps, sizeof caps) == MMSYSERR_NOERROR)
            snprintf(names[count], 64, "%s", caps.szPname);
        else
            snprintf(names[count], 64, "MIDI input %u", i);
        count++;
    }
    return count;
}

static void CALLBACK midi_proc(HMIDIIN h, UINT msg, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR p2)
{
    midi_in *m = (midi_in *)inst;
    (void)h; (void)p2;
    if (msg == MIM_DATA) {
        int status = (int)(p1 & 0xFF), d1 = (int)((p1 >> 8) & 0xFF), d2 = (int)((p1 >> 16) & 0xFF);
        if (status >= 0x80 && status < 0xF0)
            midi_router_feed(m->r, status, d1, d2);
    }
}

midi_in *midi_open(int index, midi_router *r)
{
    midi_in *m = (midi_in *)calloc(1, sizeof *m);
    if (!m)
        return NULL;
    m->r = r;
    if (midiInOpen(&m->h, (UINT)index, (DWORD_PTR)midi_proc, (DWORD_PTR)m, CALLBACK_FUNCTION) != MMSYSERR_NOERROR) {
        free(m);
        return NULL;
    }
    midiInStart(m->h);
    return m;
}

void midi_close(midi_in *m)
{
    if (!m)
        return;
    midiInStop(m->h);
    midiInReset(m->h);
    midiInClose(m->h);
    free(m);
}
