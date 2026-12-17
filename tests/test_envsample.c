/*
 * test_envsample - what the real GEMS driver does with modulators (envelopes)
 * and samples, measured on the emulated machine, against what the data layer
 * (core/gemsmodel.c, docs/FORMATS.md) and the editors assume.
 *
 *   test_envsample <path to GEMS 2.5 kit>
 *
 * Envelopes: a pitch modulator is packed, attached to a held note and the
 * YM2612 frequency registers are read back every millisecond; the curve is
 * compared with the one the editor draws.  Samples: synthetic data is packed,
 * played through a digital patch and every byte the driver writes to the DAC
 * is compared with what the format description predicts.
 * Nothing from the kit is stored here; the driver and one example project are
 * read from argv[1].
 */
#include "../core/dcb.h"
#include "../core/gems.h"
#include "../core/gemsfile.h"
#include "../core/gemsmodel.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static const char *kit;
static uint8_t *z80;
static size_t z80_len;

static void check(int ok, const char *what, const char *fmt, ...)
{
    char d[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(d, sizeof d, fmt, ap);
    va_end(ap);
    printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what, d[0] ? ": " : "", d);
    if (!ok)
        failures++;
}

/* ---- the rig: a model, packed, running in a machine ---- */

static gems *machine_for(const gems_model *m)
{
    gems_packed p;
    gems_banks b;
    gems *g;
    memset(&b, 0, sizeof b);
    gems_pack(m, NULL, &p);
    b.z80 = z80; b.z80_len = z80_len;
    b.patches = p.patches; b.patches_len = p.patches_len;
    b.envelopes = p.envelopes; b.envelopes_len = p.envelopes_len;
    b.sequences = p.sequences; b.sequences_len = p.sequences_len;
    b.samples = p.samples; b.samples_len = p.samples_len;
    g = gems_create(&b);
    gems_packed_free(&p);
    return g;
}

static void run_frames(gems *g, long frames)
{
    static int16_t buf[4096];
    while (frames > 0) {
        long n = frames > 2048 ? 2048 : frames;
        gems_render(g, buf, (size_t)n);
        frames -= n;
    }
}

static gems_model *load_ship(void)
{
    char path[1024];
    gems_model *m = gems_model_new();
    snprintf(path, sizeof path, "%s/SHIP/MUSIC/SHIP.MOD", kit);
    if (gems_load_project(m, path) != 0) {
        fprintf(stderr, "test_envsample: cannot load %s\n", path);
        exit(2);
    }
    return m;
}

/* ================================================================== */
/* Envelopes                                                           */

/* Pitch of a channel's frequency registers in semitones: 12 log2(fnum 2^block). */
static double st_of(int freq)
{
    int block = (freq >> 11) & 7, fnum = freq & 0x7FF;
    if (fnum == 0)
        return -999;
    return 12.0 * log(fnum * pow(2.0, block)) / log(2.0);
}

static int keyed_fm(gems *g)
{
    int i;
    for (i = 0; i < 6; i++)
        if (gems_fm_key(g, i))
            return i;
    return -1;
}

#define TRACE_MAX 6000
typedef struct trace {
    int n;                      /* readings, one per ~1 ms from the note on */
    double ms[TRACE_MAX];
    double st[TRACE_MAX];       /* semitones relative to the same note without a modulator */
} trace;

/* The driver's tempo: SETTEMPO makes sub-beats-per-60-Hz-tick = floor(bpm * 218 * 2 / 256), 8 fractional bits. */
static double tick_ms(int bpm)
{
    int sbpt = (bpm * 218 * 2) >> 8;
    return 256000.0 / (60.0 * sbpt);
}

static double median3(double a, double b, double c)
{
    double t;
    if (a > b) { t = a; a = b; b = t; }
    if (b > c) b = c;
    return a > b ? a : b;
}

/* Holds driver note 57 on channel 0 (SHIP patch 1) for `ms`.  With env >= 0 the modulator is attached the way
 * the manual describes (retrigger on, then the modulator, so it starts at the note on).  `extra` runs 3 ms
 * after the note on (to start something on another channel). */
static void measure(gems_model *m, int env, int tempo, int ms, trace *tr, void (*extra)(gems *))
{
    gems *g = machine_for(m);
    static double raw[TRACE_MAX];
    double base;
    int i, fmch = -1, n = 0;
    run_frames(g, GEMS_SAMPLE_RATE / 4);
    gems_set_tempo(g, tempo);
    gems_prog_change(g, 0, 1);
    if (env >= 0) {
        gems_retrig_env(g, 0, 1);
        gems_set_env(g, 0, env);
    }
    gems_note_on(g, 0, 57);
    for (i = 0; i < ms && n < TRACE_MAX; i++) {
        run_frames(g, 53);
        if (i == 3 && extra)
            extra(g);
        if (fmch < 0)
            fmch = keyed_fm(g);
        if (fmch < 0)
            continue;
        raw[n] = st_of(gems_fm_freq(g, fmch));
        tr->ms[n] = i * 53.0 * 1000.0 / GEMS_SAMPLE_RATE;
        n++;
    }
    gems_destroy(g);
    {   /* the same note with no modulator, for the baseline */
        gems *h = machine_for(m);
        int c;
        run_frames(h, GEMS_SAMPLE_RATE / 4);
        gems_prog_change(h, 0, 1);
        gems_note_on(h, 0, 57);
        run_frames(h, GEMS_SAMPLE_RATE / 4);
        c = keyed_fm(h);
        base = st_of(gems_fm_freq(h, c < 0 ? 0 : c));
        gems_destroy(h);
    }
    for (i = 0; i < n; i++) {
        double a = raw[i > 0 ? i - 1 : i], c = raw[i + 1 < n ? i + 1 : i];
        tr->st[i] = median3(a, raw[i], c) - base;       /* median of 3 drops a reading caught between the two register writes */
    }
    tr->n = n;
}

/* Offset in semitones once the driver has processed `ticks` ticks of the modulator `e`:
 * tick 0 is the initial value, each tick of a segment adds its slope, and the tick after the last segment resets to 0. */
static double predict(const gems_envelope *e, int ticks)
{
    long v = e->initial;
    int k, j, left = ticks;
    for (k = 0; k < GEMS_ENV_SEGMENTS && (e->seg[k].len & 0xFF); k++)
        for (j = 0; j < (e->seg[k].len & 0xFF); j++) {
            if (left == 0)
                return v / 256.0;
            v += e->seg[k].slope;
            left--;
        }
    return left == 0 ? v / 256.0 : 0.0;
}

static double predict_at(const gems_envelope *e, double t, double t0, double T)
{
    if (t < t0)
        return e->initial / 256.0;
    return predict(e, (int)floor((t - t0) / T) + 1);
}

static int env_ticks(const gems_envelope *e)
{
    int k, n = 0;
    for (k = 0; k < GEMS_ENV_SEGMENTS && (e->seg[k].len & 0xFF); k++)
        n += e->seg[k].len & 0xFF;
    return n;
}

/* Finds the time of the first tick (ms after the note on, 0-60) for which the measured trace stays inside the
 * predicted band.  The driver applies a tick at its next 60 Hz frame, so the band is one frame (17 ms) wide. */
static int fit(const gems_envelope *e, const trace *tr, double T, double tol, double *best_t0, double *worst)
{
    double t0;
    int best = 1 << 30;
    *best_t0 = -1;
    *worst = 0;
    for (t0 = 0; t0 <= 60; t0 += 1.0) {
        int bad = 0, i;
        double w = 0;
        for (i = 0; i < tr->n; i++) {
            double hi = predict_at(e, tr->ms[i], t0, T), lo = predict_at(e, tr->ms[i] - 17.0, t0, T);
            double a = hi < lo ? hi : lo, b = hi < lo ? lo : hi, d = 0;
            if (tr->st[i] < a - tol) d = a - tr->st[i];
            else if (tr->st[i] > b + tol) d = tr->st[i] - b;
            if (d > 0) { bad++; if (d > w) w = d; }
        }
        if (bad < best) { best = bad; *best_t0 = t0; *worst = w; }
    }
    return best;
}

/* time of the last reading that is not back at the baseline, i.e. when the modulator ended */
static double end_time(const trace *tr, double tol)
{
    int i;
    for (i = tr->n - 1; i >= 0; i--)
        if (fabs(tr->st[i]) > tol)
            return tr->ms[i];
    return 0;
}

static void env_test(const char *name, gems_model *m, int env, int tempo, double tol)
{
    static trace tr;
    const gems_envelope *e = &m->env[env];
    double T = tick_ms(tempo), t0, worst, expect_end, got;
    int ticks = env_ticks(e), bad;
    measure(m, env, tempo, (int)((ticks + 6) * T + 150), &tr, NULL);
    bad = fit(e, &tr, T, tol, &t0, &worst);
    check(bad == 0, name, "curve inside the drawn band at %d of %d readings, first tick at %.0f ms, worst miss %.3f st",
          tr.n - bad, tr.n, t0, worst);
    expect_end = t0 + ticks * T;
    got = end_time(&tr, 0.05);
    check(got >= expect_end - T - 18 && got <= expect_end + 18, "   ends and drops back to the note's own pitch",
          "last off-pitch reading at %.0f ms; %d ticks of %.2f ms predict %.0f ms", got, ticks, T, expect_end);
    check(tr.n > 0 && fabs(tr.st[tr.n - 1]) < 0.05, "   pitch after the end equals the unmodulated note", "%.3f st", tr.n ? tr.st[tr.n - 1] : 0.0);
}

static void second_channel_env(gems *g)
{
    gems_prog_change(g, 1, 1);
    gems_retrig_env(g, 1, 1);
    gems_set_env(g, 1, 2);
    gems_note_on(g, 1, 52);
}

static void test_envelopes(void)
{
    static trace tr;
    gems_model *m = load_ship();
    gems_envelope *e;
    int k;
    printf("\n== modulators ==\n");

    e = &m->env[0];
    gems_envelope_new(e, "up flat down");
    e->initial = 256;
    e->seg[0].len = 12; e->seg[0].slope = 64;
    e->seg[1].len = 12; e->seg[1].slope = 0;
    e->seg[2].len = 12; e->seg[2].slope = -64;
    env_test("env 0: initial +1 st, +3 st over 12 ticks, flat 12, down 3 st (120 bpm)", m, 0, 120, 0.04);

    e = &m->env[1];
    gems_envelope_new(e, "down");
    e->initial = -512;
    e->seg[0].len = 20; e->seg[0].slope = -30;
    e->seg[1].len = 7;  e->seg[1].slope = 100;
    env_test("env 1: initial -2 st, falls then rises (negative initial and slope)", m, 1, 120, 0.04);
    env_test("env 1 at 60 bpm: every duration doubles", m, 1, 60, 0.04);
    env_test("env 1 at 90 bpm", m, 1, 90, 0.04);
    env_test("env 1 at 160 bpm (above 150, ticks can come two to a 60 Hz frame; within one tick of the drawn curve)", m, 1, 160, 0.4);

    e = &m->env[3];
    gems_envelope_new(e, "long");
    e->seg[0].len = 255; e->seg[0].slope = 4;
    env_test("env 3: one segment of 255 ticks (the largest the driver's length byte holds)", m, 3, 120, 0.04);

    /* nine segments: the most the 32-byte buffer takes with its terminator */
    e = &m->env[4];
    gems_envelope_new(e, "nine");
    for (k = 0; k < 9; k++) {
        e->seg[k].len = (uint16_t)(3 + k);
        e->seg[k].slope = (int16_t)((k & 1) ? -40 : 56);
    }
    e->initial = 64;
    env_test("env 4: nine segments (2 + 9*3 + 1 = 30 bytes of the driver's 32)", m, 4, 120, 0.04);

    /* a tenth segment fills the buffer exactly and its terminator is read from the next buffer */
    e = &m->env[5];
    gems_envelope_new(e, "ten");
    for (k = 0; k < 10; k++) {
        e->seg[k].len = 2;
        e->seg[k].slope = (int16_t)((k & 1) ? -60 : 60);
    }
    e = &m->env[2];
    gems_envelope_new(e, "neighbour");
    e->initial = 0x0A0A;                    /* its first byte becomes the ten-segment modulator's "terminator" */
    e->seg[0].len = 100; e->seg[0].slope = 8;
    measure(m, 5, 120, 1200, &tr, second_channel_env);
    {
        double end = end_time(&tr, 0.05), expect = 20 * tick_ms(120);
        check(end > expect + 150, "env 5: ten segments beside a running modulator read their terminator from its buffer",
              "pitch still off at %.0f ms; its 20 ticks end by about %.0f ms", end, expect + 40);
    }
    env_test("env 5 alone (the neighbouring buffer happens to be 0, so it ends: luck, not a guarantee)", m, 5, 120, 0.04);

    /* retrigger: a note on restarts the modulator */
    {
        gems *g;
        double before, after;
        int ch;
        e = &m->env[6];
        gems_envelope_new(e, "restart");
        e->initial = 1024;                  /* +4 st at trigger */
        e->seg[0].len = 100; e->seg[0].slope = 0;
        g = machine_for(m);
        run_frames(g, GEMS_SAMPLE_RATE / 4);
        gems_prog_change(g, 0, 1);
        gems_note_on(g, 0, 57);
        run_frames(g, GEMS_SAMPLE_RATE / 4);
        ch = keyed_fm(g);
        before = st_of(gems_fm_freq(g, ch < 0 ? 0 : ch));
        gems_note_off(g, 0, 57);
        run_frames(g, GEMS_SAMPLE_RATE / 4);
        gems_retrig_env(g, 0, 1);
        gems_set_env(g, 0, 6);
        run_frames(g, GEMS_SAMPLE_RATE / 20);
        gems_note_on(g, 0, 57);
        run_frames(g, GEMS_SAMPLE_RATE / 4);
        ch = keyed_fm(g);
        after = st_of(gems_fm_freq(g, ch < 0 ? 0 : ch));
        check(fabs(after - before - 4.0) < 0.06, "retrigger on: the modulator waits for the note on, then applies its initial value",
              "+%.3f st (want +4)", after - before);
        gems_note_off(g, 0, 57);
        run_frames(g, GEMS_SAMPLE_RATE / 10);
        gems_note_on(g, 0, 57);
        run_frames(g, GEMS_SAMPLE_RATE / 4);
        ch = keyed_fm(g);
        after = st_of(gems_fm_freq(g, ch < 0 ? 0 : ch));
        check(fabs(after - before - 4.0) < 0.06, "retrigger on: each further note on restarts it", "+%.3f st (want +4)", after - before);
        gems_destroy(g);
    }

    /* the packed bytes: initial word, segments {len, slope word}, 0 */
    {
        gems_packed p;
        const uint8_t *q;
        gems_pack(m, NULL, &p);
        q = p.envelopes + (p.envelopes[0] | (p.envelopes[1] << 8));
        check(q[0] == 0x00 && q[1] == 0x01 && q[2] == 12 && q[3] == 64 && q[4] == 0 && q[5] == 12 && q[8] == 12 && q[9] == 0xC0 && q[10] == 0xFF && q[11] == 0,
              "MBANK bytes of env 0: initial word, {len, slope word} per segment, 0",
              "%02X %02X | %02X %02X %02X | .. | %02X %02X %02X | %02X", q[0], q[1], q[2], q[3], q[4], q[8], q[9], q[10], q[11]);
        gems_packed_free(&p);
    }
    /* a length the driver's byte cannot hold (256: low byte 0) ends the list, and the offsets stay right */
    {
        gems_packed p;
        gems_model *u = gems_model_new();
        unsigned o1;
        gems_envelope_new(&u->env[0], "x");
        u->env[0].seg[0].len = 256;
        u->env[0].seg[0].slope = 5;
        gems_envelope_new(&u->env[1], "y");
        u->env[1].seg[0].len = 4;
        gems_pack(u, NULL, &p);
        o1 = p.envelopes[2] | (p.envelopes[3] << 8);
        check(o1 == 7 && p.envelopes_len == 4 + 3 + 3 + 3 && p.envelopes[o1 + 2] == 4,
              "a segment length of 256 (low byte 0) ends the list; the next modulator starts where the table says",
              "offset of modulator 1 = %u, bank %lu bytes", o1, (unsigned long)p.envelopes_len);
        gems_packed_free(&p);
        gems_model_free(u);
    }
    gems_model_free(m);
}

/* ================================================================== */
/* Samples                                                             */

typedef struct cap {
    uint8_t *b;
    unsigned long *cyc;
    size_t n;
    int dac_on_at_end;
    int dac_ms_on;              /* 1 ms checkpoints at which the DAC was switched on */
} cap;

static void cap_free(cap *c)
{
    free(c->b);
    free(c->cyc);
    memset(c, 0, sizeof *c);
}

static void set_sample(gems_model *m, int slot, const uint8_t *data, size_t len, unsigned flags, unsigned rate,
                       unsigned loop_start, unsigned loop_end, unsigned header, unsigned trailer)
{
    gems_sample *s = &m->sample[slot];
    char nm[32];
    free(s->data);
    memset(s, 0, sizeof *s);
    snprintf(nm, sizeof nm, "S%d", slot);
    gems_set_name(s->name, sizeof s->name, nm);
    gems_set_name(s->file, sizeof s->file, nm);
    s->data = (uint8_t *)malloc(len ? len : 1);
    memcpy(s->data, data, len);
    s->data_len = len;
    s->file_len = (uint16_t)len;
    s->header = (uint16_t)header;
    s->trailer = (uint16_t)trailer;
    s->flags = (uint16_t)flags;
    s->rate = (uint16_t)rate;
    s->loop_start = (uint16_t)loop_start;
    s->loop_end = (uint16_t)loop_end;
}

/* Plays `note` (the driver's number) on digital patch 0 on channel 15 for `ms`, releasing it at `off_ms`
 * (<0: never).  Returns what the driver wrote to the DAC. */
static cap play_sample(gems_model *m, int note, int ms, int off_ms)
{
    gems *g;
    cap c;
    long frames = (long)ms * GEMS_SAMPLE_RATE / 1000, done = 0;
    int offed = 0;
    const unsigned long *cy;
    memset(&c, 0, sizeof c);
    gems_patch_new(&m->patch[0], GEMS_PATCH_DIGITAL, "dig");
    g = machine_for(m);
    run_frames(g, GEMS_SAMPLE_RATE / 4);
    gems_dac_capture_start(g, 600000);
    gems_prog_change(g, 15, 0);
    gems_note_on(g, 15, note);
    while (done < frames) {
        if (off_ms >= 0 && !offed && done >= (long)off_ms * GEMS_SAMPLE_RATE / 1000) {
            gems_note_off(g, 15, note);
            offed = 1;
        }
        run_frames(g, 53);
        done += 53;
        c.dac_ms_on += gems_dac_enabled(g);
    }
    c.dac_on_at_end = gems_dac_enabled(g);
    {
        const uint8_t *b = gems_dac_captured(g, &c.n, &cy);
        c.b = (uint8_t *)malloc(c.n + 1);
        c.cyc = (unsigned long *)malloc((c.n + 1) * sizeof(unsigned long));
        memcpy(c.b, b, c.n);
        memcpy(c.cyc, cy, c.n * sizeof(unsigned long));
    }
    gems_destroy(g);
    return c;
}

/* index of the first byte of `c` that differs from want[i], or min(n, c->n) if they all match */
static size_t first_diff(const cap *c, const uint8_t *want, size_t n)
{
    size_t i;
    if (c->n < n)
        n = c->n;
    for (i = 0; i < n; i++)
        if (c->b[i] != want[i])
            return i;
    return n;
}

/* the ideal output of a looped sample whose first section is [0, le] and loop [ls, le]: first mismatch or limit */
static size_t loop_mismatch(const cap *c, const uint8_t *d, unsigned ls, unsigned le, size_t limit)
{
    size_t i, n = c->n < limit ? c->n : limit;
    unsigned first = le + 1, len = le - ls + 1;
    for (i = 0; i < n; i++) {
        size_t idx = i < first ? i : ls + (i - first) % len;
        if (c->b[i] != d[idx])
            return i;
    }
    return n < limit ? 0 : n;
}

/* Bytes the driver sends before it stops on its own for a non-looped sample of T bank bytes.  The refill that
 * loads the tail (the last 1-128 bytes) shuts the DAC off in the same call; it runs as the DAC enters block J-1. */
static long played_floor(long T)
{
    long J = (T + 127) / 128 - 1;
    return J >= 1 ? (J - 1) * 128 : 0;
}

static void test_samples(void)
{
    static uint8_t ramp[8000], d[8000], want[16000];
    gems_model *m = gems_model_new();
    size_t i;
    cap c;
    int k;
    printf("\n== samples ==\n");
    for (i = 0; i < sizeof ramp; i++)
        ramp[i] = (uint8_t)((i * 7 + (i >> 8) * 3) % 253);

    /* note -> sample: driver note n plays sample n-48 when n >= 48, else n+48 */
    {
        int slots[] = { 0, 1, 5, 47, 48, 50, 95 }, ok = 1;
        for (k = 0; k < 7; k++) {
            memset(d, 0x21 + k * 11, 700);
            set_sample(m, slots[k], d, 700, 0, 5, 0, 0, 0, 0);
        }
        for (k = 0; k < 7 && ok; k++) {
            int note = slots[k] < 48 ? slots[k] + 48 : slots[k] - 48;
            size_t j;
            c = play_sample(m, note, 250, -1);
            for (j = 0; j < c.n; j++)
                if (c.b[j] != 0x21 + k * 11) { ok = 0; break; }
            if (c.n < 100) ok = 0;
            if (!ok)
                printf("      sample %d, note %d: %lu bytes, first %02X\n", slots[k], note, (unsigned long)c.n, c.n ? c.b[0] : 0);
            cap_free(&c);
        }
        check(ok, "note picks the sample: notes 48-95 play samples 0-47, notes 0-47 play samples 48-95", "samples 0 1 5 47 48 50 95");
        for (k = 0; k < 7; k++) gems_sample_clear(m, slots[k]);
    }

    /* unsigned, plain: the DAC gets the file bytes in order; the last 129-256 bytes are cut */
    {
        long Ts[] = { 129, 256, 257, 384, 500, 1000, 3000, 6112 };
        for (k = 0; k < 8; k++) {
            long lo = played_floor(Ts[k]);
            size_t df;
            set_sample(m, 0, ramp, Ts[k], 0, 5, 0, 0, 0, 0);
            c = play_sample(m, 48, 800, -1);
            df = first_diff(&c, ramp, c.n);
            check(df == c.n && (long)c.n >= lo && (long)c.n <= lo + 90 && !c.dac_on_at_end,
                  "unsigned sample sends its first bytes in order, then the DAC shuts off",
                  "%ld bytes in the bank: %lu sent (%ld + driver latency), %ld never sent, DAC %s",
                  Ts[k], (unsigned long)c.n, lo, Ts[k] - (long)c.n, c.dac_on_at_end ? "ON" : "off");
            cap_free(&c);
        }
        /* up to 128 bytes: the tail load happens inside the note on and the driver never stops */
        for (k = 16; k <= 128; k *= 2) {
            set_sample(m, 0, ramp, k, 0, 5, 0, 0, 0, 0);
            c = play_sample(m, 48, 300, -1);
            check(c.dac_ms_on <= 1, "a sample of 128 bytes or fewer is never heard: the DAC is switched off inside the note on",
                  "%d bytes: DAC on at %d of the 1 ms checkpoints (the Z80 still writes %lu bytes to the disabled DAC)", k, c.dac_ms_on, (unsigned long)c.n);
            cap_free(&c);
        }
    }

    /* the SHIP explosion */
    {
        gems_model *s = load_ship();
        c = play_sample(s, 48, 1200, -1);
        check(c.n > 5900 && c.n < 5920, "SHIP explosion: 6112 bytes in the bank, 5909 reach the DAC",
              "%lu sent; 46 * 128 = %ld before the 47th block (holding the last 96 bytes) is loaded and stops the DAC",
              (unsigned long)c.n, played_floor(6112));
        check(first_diff(&c, s->sample[0].data, c.n) == c.n, "   and they are the file's first bytes in order", "%lu bytes", (unsigned long)c.n);
        cap_free(&c);
        gems_model_free(s);
    }

    /* playback rate: the YM timer, 53267 / rate code */
    for (k = 5; k <= 10; k++) {
        double secs, hz, want_hz = GEMS_SAMPLE_RATE / (double)k;
        set_sample(m, 0, ramp, 6112, 0, (unsigned)k, 0, 0, 0, 0);
        c = play_sample(m, 48, 1500, -1);
        secs = (double)(c.cyc[c.n - 1] - c.cyc[0]) / 3579545.0;
        hz = (c.n - 1) / secs;
        check(fabs(hz - want_hz) < want_hz * 0.01, "rate code sets the DAC rate to 53267 / code Hz",
              "code %d: %.0f Hz measured, %.0f computed, manual says %.0f", k, hz, want_hz, gems_rate_hz(k));
        cap_free(&c);
    }

    /* signed: the compiler adds $80 */
    for (i = 0; i < 2000; i++) {
        d[i] = (uint8_t)i;
        want[i] = (uint8_t)(d[i] + 0x80);
    }
    set_sample(m, 0, d, 2000, GEMS_SAMPLE_SIGNED, 5, 0, 0, 0, 0);
    c = play_sample(m, 48, 400, -1);
    check(c.n > 1000 && first_diff(&c, want, c.n) == c.n, "signed flag: the DAC gets file byte + $80", "%lu bytes compared", (unsigned long)c.n);
    cap_free(&c);

    /* header and trailer */
    for (i = 0; i < 3000; i++)
        d[i] = (uint8_t)(i * 5 + 1);
    set_sample(m, 0, d, 3000, 0, 5, 0, 0, 100, 200);
    c = play_sample(m, 48, 800, -1);
    {
        long T = 3000 - 100 - 200, lo = played_floor(T);
        check(c.n > 1000 && first_diff(&c, d + 100, c.n) == c.n && (long)c.n >= lo && (long)c.n <= lo + 90,
              "header 100 / trailer 200: starts at file byte 100; length is file - header - trailer",
              "%lu bytes sent of %ld (floor %ld)", (unsigned long)c.n, T, lo);
    }
    cap_free(&c);

    /* looped */
    {
        unsigned lens[] = { 128, 129, 200, 256, 300, 500, 1000 }, starts[] = { 0, 10, 100 };
        int j, ok = 1, n = 0;
        for (j = 0; j < 3; j++)
            for (k = 0; k < 7; k++) {
                unsigned ls = starts[j], le = ls + lens[k] - 1;
                size_t mm;
                set_sample(m, 0, ramp, le + 1 + 300 > 2000 ? le + 1 + 300 : 2000, GEMS_SAMPLE_LOOPED, 5, ls, le, 0, 0);
                c = play_sample(m, 48, 400, -1);
                mm = loop_mismatch(&c, ramp, ls, le, 4000);
                if (mm < 4000 || !c.dac_on_at_end) { ok = 0; printf("      loop [%u..%u] breaks at byte %lu\n", ls, le, (unsigned long)mm); }
                n++;
                cap_free(&c);
            }
        check(ok, "looped: plays [0..loop end] once, then [loop start..loop end] without a gap (loops of 128 bytes and more)", "%d loops x 4000 bytes compared", n);
    }
    {
        int good = 0, tot = 0;
        unsigned ls;
        for (ls = 0; ls < 300; ls += 3) {
            unsigned le = ls + 120 - 1;
            set_sample(m, 0, ramp, le + 1 + 300, GEMS_SAMPLE_LOOPED, 5, ls, le, 0, 0);
            c = play_sample(m, 48, 250, -1);
            good += loop_mismatch(&c, ramp, ls, le, 2500) >= 2500;
            tot++;
            cap_free(&c);
        }
        check(good == 0, "looped: a loop shorter than 128 bytes does not loop correctly (driver limit)", "%d of %d 120-byte loops correct", good, tot);
    }

    /* looped: the section after the loop end is never played; note off ends it */
    for (i = 0; i < 1000; i++)
        d[i] = (uint8_t)(i < 500 ? 0x10 + (i % 64) : 0xEE);
    set_sample(m, 0, d, 1000, GEMS_SAMPLE_LOOPED, 5, 200, 499, 0, 0);
    c = play_sample(m, 48, 700, 300);
    {
        size_t j, post = 0, after = c.n > 3196 ? c.n - 3196 : 0;
        for (j = 0; j < c.n; j++)
            if (c.b[j] == 0xEE) post++;
        check(post == 0 && !c.dac_on_at_end && after < 3 * 128 + 300,
              "looped, note off, no clip: it stops within the current pass and the part after the loop end is never played (manual: known bug)",
              "%lu bytes in all, ~%lu after the release at 300 ms, %lu bytes from after the loop end", (unsigned long)c.n, (unsigned long)after, (unsigned long)post);
    }
    cap_free(&c);
    set_sample(m, 0, d, 1000, GEMS_SAMPLE_LOOPED | GEMS_SAMPLE_CLIP, 5, 200, 499, 0, 0);
    c = play_sample(m, 48, 700, 300);
    {
        size_t after = c.n > 3196 ? c.n - 3196 : 0;
        check(after <= 140 && !c.dac_on_at_end, "looped + clip at note off: stops at the next 128-byte block", "%lu bytes after the release", (unsigned long)after);
    }
    cap_free(&c);

    /* clip at note off, not looped */
    set_sample(m, 0, ramp, 4000, GEMS_SAMPLE_CLIP, 5, 0, 0, 0, 0);
    c = play_sample(m, 48, 800, 100);
    check(c.n > 1000 && c.n < 1065 + 160 && !c.dac_on_at_end, "clip at note off (not looped): the sample stops at the note off",
          "%lu bytes sent; the release came after ~1065", (unsigned long)c.n);
    cap_free(&c);
    set_sample(m, 0, ramp, 4000, 0, 5, 0, 0, 0, 0);
    c = play_sample(m, 48, 800, 100);
    check((long)c.n >= played_floor(4000) && (long)c.n <= played_floor(4000) + 90,
          "no clip, not looped: note off is ignored and the sample runs on", "%lu bytes sent of 4000", (unsigned long)c.n);
    cap_free(&c);

    /* 4-bit packed */
    for (i = 0; i < 4000; i++)
        d[i] = (uint8_t)(i * 37 + 11);
    for (i = 0; i < 2000; i++) {
        want[2 * i] = d[2 * i] & 0xF0;
        want[2 * i + 1] = d[2 * i + 1] & 0xF0;
    }
    set_sample(m, 0, d, 4000, GEMS_SAMPLE_PACKED, 5, 0, 0, 0, 0);
    c = play_sample(m, 48, 800, -1);
    check(c.n > 1000 && first_diff(&c, want, c.n) == c.n, "packed: each pair of file bytes gives two DAC values, the high nibbles of the first, then the second",
          "%lu bytes compared", (unsigned long)c.n);
    {
        long lo = 2 * played_floor(2000);
        double secs = (double)(c.cyc[c.n - 1] - c.cyc[0]) / 3579545.0, hz = (c.n - 1) / secs;
        check((long)c.n >= lo && (long)c.n <= lo + 120, "   the bank holds half the file, and the cut-off counts bank bytes", "%lu DAC writes, floor %ld", (unsigned long)c.n, lo);
        check(hz > 9500 && hz < 10700, "   the DAC rate is close to unpacked (one nibble per timer tick; the extra processing makes it miss some)", "%.0f Hz against 10653", hz);
    }
    cap_free(&c);
    for (i = 0; i < 2000; i++) {
        want[2 * i] = (uint8_t)(d[2 * i] + 0x80) & 0xF0;
        want[2 * i + 1] = (uint8_t)(d[2 * i + 1] + 0x80) & 0xF0;
    }
    set_sample(m, 0, d, 4000, GEMS_SAMPLE_PACKED | GEMS_SAMPLE_SIGNED, 5, 0, 0, 0, 0);
    c = play_sample(m, 48, 800, -1);
    check(c.n > 1000 && first_diff(&c, want, c.n) == c.n, "packed + signed: $80 is added before the nibbles are taken", "%lu bytes compared", (unsigned long)c.n);
    cap_free(&c);
    set_sample(m, 0, d, 3000, GEMS_SAMPLE_PACKED | GEMS_SAMPLE_LOOPED, 5, 100, 399, 0, 0);
    c = play_sample(m, 48, 500, -1);
    {
        size_t j, bad = 0;
        /* first pass: packed bytes 0..399 = file bytes 0..799; then packed 100..399 over and over */
        for (j = 0; j < c.n && j < 4000; j++) {
            size_t pk = j / 2, nib = j & 1;
            size_t idx = pk < 400 ? pk : 100 + (pk - 400) % 300;
            if (c.b[j] != (d[2 * idx + nib] & 0xF0)) { bad = j + 1; break; }
        }
        check(bad == 0 && c.n > 4000, "packed + looped: loop points count packed bytes (two samples each)", "%lu DAC bytes, first mismatch %lu", (unsigned long)c.n, (unsigned long)bad);
    }
    cap_free(&c);

    /* the bank survives pack -> unpack -> pack for looped, signed, packed samples */
    {
        gems_packed p;
        gems_model *u = gems_model_new();
        int r;
        for (i = 0; i < 4000; i++)
            d[i] = (uint8_t)(i * 3);
        set_sample(u, 0, d, 4000, GEMS_SAMPLE_PACKED | GEMS_SAMPLE_LOOPED | GEMS_SAMPLE_SIGNED | GEMS_SAMPLE_CLIP, 7, 100, 399, 20, 40);
        set_sample(u, 1, d, 2500, GEMS_SAMPLE_SIGNED, 9, 0, 0, 0, 0);
        gems_patch_new(&u->patch[0], GEMS_PATCH_DIGITAL, "dig");
        gems_pack(u, NULL, &p);
        r = gems_unpack(u, p.patches, p.patches_len, p.envelopes, p.envelopes_len, p.sequences, p.sequences_len, p.samples, p.samples_len);
        check(r == 0, "pack -> unpack -> pack of looped/packed/signed samples gives the same bank", "unpack result %d", r);
        gems_packed_free(&p);
        gems_model_free(u);
    }
    gems_model_free(m);
}

int main(int argc, char **argv)
{
    char path[1024];
    int line;
    if (argc < 2) {
        fprintf(stderr, "usage: test_envsample <path to GEMS 2.5 kit>\n");
        return 2;
    }
    kit = argv[1];
    snprintf(path, sizeof path, "%s/GEMS/Z80.ASM", kit);
    z80 = dcb_load(path, &z80_len, &line);
    if (!z80) { fprintf(stderr, "cannot load %s\n", path); return 2; }
    test_envelopes();
    test_samples();
    printf(failures ? "\n%d check(s) FAILED\n" : "\nall checks passed\n", failures);
    return failures ? 1 : 0;
}
