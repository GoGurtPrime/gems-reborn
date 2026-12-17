/*
 * test_ship - runs the SHIP example's banks through the driver and checks
 * what comes out against what the kit's own documentation says should.
 *
 *   test_ship <path to GEMS 2.5 kit>
 */
#include "../core/dcb.h"
#include "../core/gems.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(int ok, const char *what, double got, double lo, double hi)
{
    printf("%s  %-46s %10.1f  (want %.1f to %.1f)\n", ok ? "ok  " : "FAIL", what, got, lo, hi);
    if (!ok)
        failures++;
}

static uint8_t *load(const char *kit, const char *rel, size_t *len)
{
    char path[1024];
    int line;
    uint8_t *p;
    snprintf(path, sizeof path, "%s/%s", kit, rel);
    p = dcb_load(path, len, &line);
    if (!p) {
        fprintf(stderr, "test_ship: cannot load %s (line %d)\n", path, line);
        exit(2);
    }
    return p;
}

/* Strength of one frequency in a block of mono samples (Goertzel). */
static double tone_power(const int16_t *stereo, size_t frames, double hz)
{
    double w = 2.0 * 3.14159265358979 * hz / GEMS_SAMPLE_RATE;
    double c = 2.0 * cos(w), s0, s1 = 0, s2 = 0;
    size_t i;
    for (i = 0; i < frames; i++) {
        s0 = stereo[i * 2] + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return (s1 * s1 + s2 * s2 - c * s1 * s2) / ((double)frames * frames);
}

int main(int argc, char **argv)
{
    gems_banks b;
    gems *g;
    static int16_t buf[2 * GEMS_SAMPLE_RATE];
    const char *kit;
    size_t i;

    if (argc != 2) {
        fprintf(stderr, "usage: test_ship <path to GEMS 2.5 kit>\n");
        return 2;
    }
    kit = argv[1];
    b.z80       = load(kit, "GEMS/Z80.ASM", &b.z80_len);
    b.patches   = load(kit, "SHIP/MUSIC/PBANK.ASM", &b.patches_len);
    b.envelopes = load(kit, "SHIP/MUSIC/MBANK.ASM", &b.envelopes_len);
    b.sequences = load(kit, "SHIP/MUSIC/SBANK.ASM", &b.sequences_len);
    b.samples   = load(kit, "SHIP/MUSIC/DBANK.ASM", &b.samples_len);

    /* 1. The driver starts and stays silent until asked. */
    g = gems_create(&b);
    if (!g) { fprintf(stderr, "gems_create failed\n"); return 2; }
    gems_render(g, buf, GEMS_SAMPLE_RATE / 2);
    {
        long peak = 0;
        for (i = GEMS_SAMPLE_RATE / 4; i < GEMS_SAMPLE_RATE / 2; i++)
            if (labs(buf[i * 2]) > peak) peak = labs(buf[i * 2]);
        check(peak < 50, "idle output level", (double)peak, 0, 50);
    }

    /* 2. Digital sample: SHIP's explosion is 6112 bytes at rate 5, which the
     *    manual gives as 10.4 kHz (YM timer A every 5 samples = 10653 Hz). */
    {
        unsigned long first = 0, last = 0, t = 0, prev = gems_dac_writes(g), n;
        gems_prog_change(g, 15, 18);
        gems_note_on(g, 15, 48);
        for (t = 0; t < 2UL * GEMS_SAMPLE_RATE; t += 16) {
            gems_render(g, buf, 16);
            n = gems_dac_writes(g);
            if (n != prev) {
                if (!first) first = t;
                last = t;
                prev = n;
            }
        }
        n = gems_dac_writes(g);
        check(n > 5800 && n < 6400, "explosion: bytes sent to the DAC", (double)n, 5800, 6400);
        {
            double secs = (double)(last - first) / GEMS_SAMPLE_RATE;
            double rate = secs > 0 ? n / secs : 0;
            check(rate > 10100 && rate < 10900, "explosion: playback rate, Hz", rate, 10100, 10900);
        }
    }

    /* 3. FM pitch: patch 1, note 57 (an A). */
    gems_destroy(g);
    g = gems_create(&b);
    gems_render(g, buf, GEMS_SAMPLE_RATE / 4);
    gems_prog_change(g, 0, 1);
    gems_note_on(g, 0, 57);                         /* A */
    gems_render(g, buf, GEMS_SAMPLE_RATE);
    {
        double best = 0, besthz = 0, hz;
        for (hz = 100; hz < 2000; hz *= 1.0145453349)       /* quarter-tone steps */
        {
            double p = tone_power(buf + GEMS_SAMPLE_RATE / 2, GEMS_SAMPLE_RATE / 4, hz);
            if (p > best) { best = p; besthz = hz; }
        }
        {
            /* FM patches are rich in overtones, so the strongest partial may
             * be any harmonic of the note; it must be a whole multiple of
             * some octave of A (55 Hz covers them all). */
            double h = besthz / 55.0;
            double off = h - floor(h + 0.5);
            printf("      strongest partial %.1f Hz\n", besthz);
            check(fabs(off) < 0.25 && h < 40, "FM note A: partial / 55 Hz, distance from whole", off, -0.25, 0.25);
        }
    }

    /* 4. Song 0 keeps the FM chip busy and ends up audible. */
    gems_destroy(g);
    g = gems_create(&b);
    gems_start_song(g, 0);
    {
        unsigned long w0;
        double sumsq = 0;
        gems_render(g, buf, GEMS_SAMPLE_RATE);
        w0 = gems_fm_writes(g);
        gems_render(g, buf, GEMS_SAMPLE_RATE);
        for (i = 0; i < GEMS_SAMPLE_RATE; i++)
            sumsq += (double)buf[i * 2] * buf[i * 2];
        check(gems_fm_writes(g) - w0 > 200, "song 0: FM writes in its 2nd second",
              (double)(gems_fm_writes(g) - w0), 200, 1e9);
        check(sqrt(sumsq / GEMS_SAMPLE_RATE) > 300, "song 0: RMS level in its 2nd second",
              sqrt(sumsq / GEMS_SAMPLE_RATE), 300, 32767);
    }
    gems_destroy(g);

    printf(failures ? "\n%d check(s) FAILED\n" : "\nall checks passed\n", failures);
    return failures ? 1 : 0;
}
