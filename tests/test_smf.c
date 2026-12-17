/*
 * test_smf - Standard MIDI File import and export (core/gemssmf.c).
 *
 *   test_smf [path to GEMS 2.5 kit]
 *
 * Without a kit: hand-made MIDI files (format 0 with running status, format 1,
 * odd divisions, things GEMS has no use for, damaged files) import to the
 * expected events, and a sequence holding every GEMS opcode exports and
 * imports back to the same events on every channel, compiling to the same
 * driver bytes.  With a kit: every used sequence of SHIP does the same.
 */
#include "../core/gemsfile.h"
#include "../core/gemsmodel.h"
#include "../core/gemssmf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(int ok, const char *what, const char *detail)
{
    printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what, detail && *detail ? ": " : "", detail ? detail : "");
    if (!ok)
        failures++;
}

/* ---- building MIDI files by hand ---- */

typedef struct mb { uint8_t p[8192]; size_t n; size_t trk; } mb;

static void b(mb *m, int v) { m->p[m->n++] = (uint8_t)v; }
static void b32(mb *m, uint32_t v) { b(m, v >> 24); b(m, (v >> 16) & 255); b(m, (v >> 8) & 255); b(m, v & 255); }
static void vlq(mb *m, uint32_t v)
{
    uint8_t t[5];
    int n = 0;
    t[n++] = v & 0x7F;
    while ((v >>= 7)) t[n++] = 0x80 | (v & 0x7F);
    while (n--) b(m, t[n]);
}
static void header(mb *m, int format, int ntrk, int division)
{
    m->n = 0;
    b(m, 'M'); b(m, 'T'); b(m, 'h'); b(m, 'd'); b32(m, 6);
    b(m, 0); b(m, format); b(m, 0); b(m, ntrk); b(m, division >> 8); b(m, division & 255);
}
static void track_begin(mb *m) { b(m, 'M'); b(m, 'T'); b(m, 'r'); b(m, 'k'); m->trk = m->n; b32(m, 0); }
static void track_end(mb *m)
{
    uint32_t n;
    b(m, 0); b(m, 0xFF); b(m, 0x2F); b(m, 0);
    n = (uint32_t)(m->n - m->trk - 4);
    m->p[m->trk] = n >> 24; m->p[m->trk + 1] = (n >> 16) & 255; m->p[m->trk + 2] = (n >> 8) & 255; m->p[m->trk + 3] = n & 255;
}

static int ev_is(const gems_event *e, uint32_t t, int ch, int st, int d1, int d2, int dur)
{
    return e->time == t && e->channel == ch && e->status == st && e->d1 == d1 && e->d2 == d2 && (dur < 0 || e->dur == dur);
}

static void import_format0(void)
{
    mb m;
    gems_sequence s;
    gems_smf_info info;
    int r;
    char msg[256];

    header(&m, 0, 1, 480);
    track_begin(&m);
    vlq(&m, 0); b(&m, 0xFF); b(&m, 0x51); b(&m, 3); b(&m, 0x07); b(&m, 0xA1); b(&m, 0x20);   /* 120 bpm */
    vlq(&m, 0); b(&m, 0xFF); b(&m, 0x03); b(&m, 4); b(&m, 'T'); b(&m, 'e'); b(&m, 's'); b(&m, 't');
    vlq(&m, 0); b(&m, 0xC0); b(&m, 5);                                  /* program 5, ch 0 */
    vlq(&m, 0); b(&m, 0x90); b(&m, 60); b(&m, 100);                     /* C4 on */
    vlq(&m, 0); b(&m, 64); b(&m, 90);                                   /* running status: E4 on */
    vlq(&m, 240); b(&m, 0xB0); b(&m, 7); b(&m, 100);                    /* volume, tick 240 = 12 */
    vlq(&m, 0); b(&m, 10); b(&m, 64);                                   /* running: CC 10 pan (dropped) */
    vlq(&m, 0); b(&m, 0xE0); b(&m, 0); b(&m, 64);                       /* bend centre */
    vlq(&m, 0); b(&m, 0xA0); b(&m, 60); b(&m, 50);                      /* poly aftertouch (dropped) */
    vlq(&m, 0); b(&m, 0xF0); b(&m, 3); b(&m, 0x7E); b(&m, 0x7F); b(&m, 0xF7);   /* sysex (dropped) */
    vlq(&m, 240); b(&m, 0x90); b(&m, 60); b(&m, 0);                     /* C4 off (vel 0) at 480 = 24 */
    vlq(&m, 0); b(&m, 0x80); b(&m, 64); b(&m, 0);                       /* E4 off */
    vlq(&m, 480); b(&m, 0x92); b(&m, 67); b(&m, 80);                    /* MIDI ch 2, G4 at 960 = 48 */
    vlq(&m, 10); b(&m, 0xB2); b(&m, 81); b(&m, 127);                    /* loop start at tick 970 (rounds to 49) */
    vlq(&m, 230); b(&m, 0x82); b(&m, 67); b(&m, 0);                     /* off at 1200 = 60: dur 12 */
    vlq(&m, 0); b(&m, 0xFF); b(&m, 0x51); b(&m, 3); b(&m, 0x01); b(&m, 0x86); b(&m, 0xA0);   /* 600 bpm: clamped */
    vlq(&m, 0); b(&m, 0x80); b(&m, 70); b(&m, 0);                       /* stray off */
    vlq(&m, 0); b(&m, 0x91); b(&m, 72); b(&m, 1);                       /* MIDI ch 1 note never released */
    vlq(&m, 96); b(&m, 0xC1); b(&m, 9);
    track_end(&m);

    memset(&s, 0, sizeof s);
    r = gems_smf_import(m.p, m.n, GEMS_SMF_COMPACT, &s, &info);
    check(r == 0, "format 0 file imports", gems_smf_error(r));
    if (r) return;
    /* expected, compacted: MIDI ch 0 -> 0, ch 1 -> 1, ch 2 -> 2 */
    {
        int ok = s.count == 11;
        snprintf(msg, sizeof msg, "%d events", (int)s.count);
        check(ok, "event count", msg);
        if (!ok) { gems_seq_clear(&s); return; }
    }
    check(ev_is(&s.ev[0], 0, 0, 0xB0, 16, 80, 0), "tempo meta 120 bpm -> controller 16 = 80 on channel 0", "");
    check(ev_is(&s.ev[1], 0, 0, 0xC0, 5, 0, 0), "program change", "");
    check(ev_is(&s.ev[2], 0, 0, 0x90, 60, 100, 24), "note with velocity-0 off: duration 24", "");
    check(ev_is(&s.ev[3], 0, 0, 0x90, 64, 90, 24), "running status note with 0x80 off", "");
    check(ev_is(&s.ev[4], 12, 0, 0xB0, 7, 100, 0), "volume controller at 1/2 beat", "");
    check(ev_is(&s.ev[5], 12, 0, 0xE0, 0, 64, 0), "pitch bend bytes kept", "");
    check(ev_is(&s.ev[6], 48, 2, 0x90, 67, 80, 12), "MIDI channel 2 note: duration 12", "");
    check(ev_is(&s.ev[7], 49, 2, 0xB0, 81, 127, 0), "loop start, tick rounded to the nearest 1/24", "");
    check(ev_is(&s.ev[8], 60, 0, 0xB0, 16, 127, 0), "600 bpm clamped to 167", "");
    check(ev_is(&s.ev[9], 60, 1, 0x90, 72, 1, -1), "unreleased note kept", "");
    check(s.ev[10].status == 0xC0 && s.ev[10].time == 65 && s.ev[10].channel == 1, "program change on MIDI channel 1", "");
    check(info.dropped_controllers == 1 && info.dropped_other >= 2, "pan, aftertouch and sysex dropped and counted", "");
    check(info.unmatched_offs == 1 && info.open_notes == 1 && info.clamped_tempos == 1 && info.rounded == 2,
          "stray off, open note, clamped tempo, rounding counted", "");
    check(info.channels == 3 && info.channel_map[2] == 2, "three channels", "");
    gems_seq_clear(&s);
}

static void import_format1(void)
{
    mb m;
    gems_sequence s;
    gems_smf_info info;
    int r;

    header(&m, 1, 2, 96);
    track_begin(&m);
    vlq(&m, 0); b(&m, 0xFF); b(&m, 0x51); b(&m, 3); b(&m, 0x09); b(&m, 0x27); b(&m, 0xC0);   /* 100 bpm */
    track_end(&m);
    track_begin(&m);
    vlq(&m, 0); b(&m, 0x99); b(&m, 36); b(&m, 100);     /* drums, MIDI channel 10 (9) */
    vlq(&m, 0); b(&m, 0xC9); b(&m, 3);                  /* program after the note at the same time */
    vlq(&m, 48); b(&m, 0x89); b(&m, 36); b(&m, 0);
    vlq(&m, 48); b(&m, 0x99); b(&m, 38); b(&m, 100);
    vlq(&m, 1); b(&m, 0x99); b(&m, 38); b(&m, 0);       /* 1-tick note: at least 1/24 */
    track_end(&m);

    memset(&s, 0, sizeof s);
    r = gems_smf_import(m.p, m.n, GEMS_SMF_COMPACT, &s, &info);
    check(r == 0 && s.count == 4, "format 1, two tracks, division 96", gems_smf_error(r));
    if (r == 0 && s.count == 4) {
        check(ev_is(&s.ev[0], 0, 0, 0xB0, 16, 60, 0), "tempo 100 bpm on channel 0", "");
        check(ev_is(&s.ev[1], 0, 0, 0xC0, 3, 0, 0) && ev_is(&s.ev[2], 0, 0, 0x90, 36, 100, 12),
              "drums compacted to channel 0; program moved before the note at the same time", "");
        check(ev_is(&s.ev[3], 24, 0, 0x90, 38, 100, 1), "very short note lasts 1/24 beat", "");
    }
    gems_seq_clear(&s);
    memset(&s, 0, sizeof s);
    r = gems_smf_import(m.p, m.n, 0, &s, &info);
    check(r == 0 && s.count == 4 && s.ev[2].channel == 9 && s.ev[0].channel == 0, "without compacting MIDI channel 10 stays channel 9", "");
    gems_seq_clear(&s);
}

static void import_errors(void)
{
    mb m;
    gems_sequence s;
    int r;
    memset(&s, 0, sizeof s);
    header(&m, 0, 1, 0xE728);   /* SMPTE 25 fps */
    track_begin(&m); track_end(&m);
    r = gems_smf_import(m.p, m.n, 0, &s, NULL);
    check(r == GEMS_SMF_SMPTE, "SMPTE division refused", gems_smf_error(r));
    header(&m, 2, 1, 96);
    track_begin(&m); track_end(&m);
    r = gems_smf_import(m.p, m.n, 0, &s, NULL);
    check(r == GEMS_SMF_FORMAT2, "format 2 refused", gems_smf_error(r));
    r = gems_smf_import((const uint8_t *)"RIFF....WAVEfmt ", 16, 0, &s, NULL);
    check(r == GEMS_SMF_BAD, "a WAV file refused", gems_smf_error(r));
    header(&m, 0, 1, 96);
    track_begin(&m);
    vlq(&m, 0); b(&m, 0x90); b(&m, 60); b(&m, 100);
    track_end(&m);
    r = gems_smf_import(m.p, m.n - 6, 0, &s, NULL);
    check(r == GEMS_SMF_BAD, "truncated file refused", gems_smf_error(r));
    header(&m, 0, 1, 96);
    track_begin(&m);
    vlq(&m, 0); b(&m, 60); b(&m, 100);                  /* data byte with no running status */
    track_end(&m);
    r = gems_smf_import(m.p, m.n, 0, &s, NULL);
    check(r == GEMS_SMF_BAD, "running status with nothing to run refused", gems_smf_error(r));
    gems_seq_clear(&s);
}

/* ---- round trip ---- */

static void add(gems_sequence *s, gems_op_kind k, uint32_t t, int ch, int a, int bb, int c, unsigned dur)
{
    gems_op op;
    gems_event e;
    memset(&op, 0, sizeof op);
    op.kind = k; op.time = t; op.channel = ch; op.a = a; op.b = bb; op.c = c; op.dur = dur;
    if (!gems_event_encode(&op, &e)) { printf("FAIL  encode %s\n", gems_op_name(k)); failures++; return; }
    gems_seq_insert(s, s->count, &e);
}

/* Per channel: same records in the same order, and the same compiled bytes. */
static int same_channels(const gems_sequence *a, const gems_sequence *b, char *msg, size_t cap)
{
    int ch;
    for (ch = 0; ch < 256; ch++) {
        size_t i = 0, j = 0, la, lb;
        uint8_t *ca, *cb;
        for (;;) {
            while (i < a->count && a->ev[i].channel != ch) i++;
            while (j < b->count && b->ev[j].channel != ch) j++;
            if (i == a->count || j == b->count) break;
            if (memcmp(&a->ev[i], &b->ev[j], sizeof a->ev[i]) &&
                !(a->ev[i].time == b->ev[j].time && a->ev[i].channel == b->ev[j].channel && a->ev[i].status == b->ev[j].status &&
                  a->ev[i].d1 == b->ev[j].d1 && a->ev[i].d2 == b->ev[j].d2 && a->ev[i].dur == b->ev[j].dur)) {
                snprintf(msg, cap, "channel %d differs at its event %d (t %u st %02X %d %d dur %u vs t %u st %02X %d %d dur %u)", ch, (int)i,
                         a->ev[i].time, a->ev[i].status, a->ev[i].d1, a->ev[i].d2, a->ev[i].dur,
                         b->ev[j].time, b->ev[j].status, b->ev[j].d1, b->ev[j].d2, b->ev[j].dur);
                return 0;
            }
            i++; j++;
        }
        if (i != a->count || j != b->count) {
            while (i < a->count && a->ev[i].channel != ch) i++;
            while (j < b->count && b->ev[j].channel != ch) j++;
            if (i != a->count || j != b->count) { snprintf(msg, cap, "channel %d has a different number of events", ch); return 0; }
        }
        if (ch < GEMS_MAX_CHANNELS) {
            la = gems_compile_channel(a, ch, NULL, 0);
            lb = gems_compile_channel(b, ch, NULL, 0);
            ca = (uint8_t *)malloc(la + 1); cb = (uint8_t *)malloc(lb + 1);
            gems_compile_channel(a, ch, ca, la);
            gems_compile_channel(b, ch, cb, lb);
            if (la != lb || memcmp(ca, cb, la)) { snprintf(msg, cap, "channel %d compiles differently", ch); free(ca); free(cb); return 0; }
            free(ca); free(cb);
        }
    }
    if (a->end.time != b->end.time || a->end.channel != b->end.channel || a->end.d1 != b->end.d1 ||
        a->end.d2 != b->end.d2 || a->end.dur != b->end.dur) {
        snprintf(msg, cap, "end record differs (t %u ch %d %d %d dur %u vs t %u ch %d %d %d dur %u)", a->end.time, a->end.channel,
                 a->end.d1, a->end.d2, a->end.dur, b->end.time, b->end.channel, b->end.d1, b->end.d2, b->end.dur);
        return 0;
    }
    snprintf(msg, cap, "%d events", (int)a->count);
    return 1;
}

static void round_trip_all_opcodes(void)
{
    gems_sequence s, t;
    gems_smf_info info;
    uint8_t *f;
    size_t n;
    int r;
    char msg[300];

    memset(&s, 0, sizeof s);
    gems_set_name(s.name, sizeof s.name, "Every opcode");
    add(&s, GEMS_OP_TEMPO, 0, 0, 132, 0, 0, 0);
    add(&s, GEMS_OP_PROGRAM, 0, 0, 7, 0, 0, 5590);          /* leftover duration field */
    add(&s, GEMS_OP_LOOP_START, 0, 0, 127, 0, 0, 0);
    add(&s, GEMS_OP_NOTE, 0, 0, 60, 64, 0, 12);
    add(&s, GEMS_OP_NOTE, 12, 0, 60, 64, 0, 12);            /* same pitch right after: off before on */
    add(&s, GEMS_OP_NOTE, 24, 0, 62, 1, 0, 0);              /* zero length */
    add(&s, GEMS_OP_PITCH_BEND, 24, 0, -1024, 0, 0, 0);
    add(&s, GEMS_OP_PITCH_BEND, 30, 0, 1023, 0, 0, 0);
    add(&s, GEMS_OP_VOLUME, 30, 0, 90, 0, 0, 0);
    add(&s, GEMS_OP_MUTE, 30, 0, 3, 1, 0, 0);
    add(&s, GEMS_OP_PRIORITY, 31, 0, 100, 0, 0, 0);
    add(&s, GEMS_OP_SUSTAIN, 32, 0, 1, 0, 0, 0);
    add(&s, GEMS_OP_ENV_RETRIGGER, 33, 0, 1, 0, 0, 0);
    add(&s, GEMS_OP_SFX_TEMPO, 34, 0, 0, 0, 0, 0);
    add(&s, GEMS_OP_SAMPLE_RATE, 35, 0, 7, 0, 0, 0);
    add(&s, GEMS_OP_LABEL, 36, 0, 5, 0, 0, 0);
    add(&s, GEMS_OP_IF, 37, 0, 3, GEMS_IF_LE, 9, 0x1200);   /* relation 5: a data byte over 127 */
    add(&s, GEMS_OP_GOTO, 37, 0, 5, 0, 0, 0);
    add(&s, GEMS_OP_STORE, 38, 0, 4, 77, 0, 0);
    add(&s, GEMS_OP_MODULATOR, 39, 0, 2, 0, 0, 0);
    add(&s, GEMS_OP_START_SEQ, 40, 0, 200, 0, 0, 0);        /* 128+: controller 83 */
    add(&s, GEMS_OP_START_SEQ, 40, 0, 3, 0, 0, 0);
    add(&s, GEMS_OP_SPECIAL, 41, 0, 5, 30, 0, 0);
    add(&s, GEMS_OP_LOOP_END, 48, 0, 0, 0, 0, 0);
    add(&s, GEMS_OP_NOTE, 0, 1, 36, 127, 0, 48);
    add(&s, GEMS_OP_NOTE, 48, 1, 107, 64, 0, 65535);        /* longest */
    add(&s, GEMS_OP_NOTE, 0, 3, 12, 64, 0, 6);              /* channel 2 skipped */
    gems_seq_sort(&s);
    {   /* a velocity-0 note record (ignored by the compiler) and a non-MIDI status: kept as records */
        gems_event e;
        memset(&e, 0, sizeof e);
        e.time = 6; e.channel = 1; e.status = 0x90; e.d1 = 40; e.d2 = 0; e.dur = 3;
        gems_seq_insert(&s, 2, &e);
        e.time = 6; e.channel = 1; e.status = 0xA0; e.d1 = 1; e.d2 = 2; e.dur = 9;
        gems_seq_insert(&s, 3, &e);
        gems_seq_sort(&s);
    }
    s.end.time = 65583;
    s.end.d1 = 76; s.end.d2 = 14; s.end.dur = 850;              /* leftovers in the end record, as SHIP's SEQ1 has */

    f = gems_smf_export(&s, &n);
    check(f != NULL && n > 100 && !memcmp(f, "MThd", 4), "a sequence with every opcode exports", "");
    if (!f) return;
    memset(&t, 0, sizeof t);
    r = gems_smf_import(f, n, GEMS_SMF_COMPACT, &t, &info);
    check(r == 0 && info.gems_file && info.format == 1 && info.division == 96, "it imports as one of ours (exact mode)", gems_smf_error(r));
    check(same_channels(&s, &t, msg, sizeof msg), "every channel's events and compiled bytes survive the round trip", msg);
    gems_seq_clear(&t);
    free(f);
    gems_seq_clear(&s);
}

static void round_trip_kit(const char *kit)
{
    char path[1024];
    gems_model *m = gems_model_new();
    int i, done = 0, ok = 1;
    char msg[300] = "";
    snprintf(path, sizeof path, "%s/SHIP/MUSIC/SHIP.MOD", kit);
    if (gems_load_project(m, path) < 0) { check(0, "load SHIP", path); gems_model_free(m); return; }
    for (i = 0; i < GEMS_SLOTS; i++) {
        gems_sequence t;
        uint8_t *f;
        size_t n;
        if (!gems_seq_used(m, i)) continue;
        f = gems_smf_export(&m->seq[i], &n);
        memset(&t, 0, sizeof t);
        if (!f || gems_smf_import(f, n, 0, &t, NULL) != 0 || !same_channels(&m->seq[i], &t, msg, sizeof msg)) {
            ok = 0;
            printf("      sequence %d: %s\n", i, msg);
        }
        done++;
        gems_seq_clear(&t);
        free(f);
    }
    snprintf(msg, sizeof msg, "%d sequences", done);
    check(ok && done > 0, "SHIP's sequences export and import back to the same events and driver bytes", msg);
    gems_model_free(m);
}

int main(int argc, char **argv)
{
    import_format0();
    import_format1();
    import_errors();
    round_trip_all_opcodes();
    if (argc > 1) round_trip_kit(argv[1]);
    else printf("(no kit given: SHIP round trip skipped)\n");
    printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures ? 1 : 0;
}
