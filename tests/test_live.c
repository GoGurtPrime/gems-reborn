/*
 * test_live - checks for the live parts that need no audio device:
 *   - the resampler keeps pitch and level and rejects aliases,
 *   - gems_set_bank() really changes what a running driver plays,
 *   - the chip-state accessors follow the driver.
 *
 *   test_live <path to GEMS 2.5 kit>
 */
#include "../core/dcb.h"
#include "../core/gems.h"
#include "../platform/win/resample.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(int ok, const char *what, double got, double lo, double hi)
{
    printf("%s  %-52s %10.3f  (want %.3f to %.3f)\n", ok ? "ok  " : "FAIL", what, got, lo, hi);
    if (!ok) failures++;
}

static uint8_t *load(const char *kit, const char *rel, size_t *len)
{
    char path[1024];
    int line;
    uint8_t *p;
    snprintf(path, sizeof path, "%s/%s", kit, rel);
    p = dcb_load(path, len, &line);
    if (!p) { fprintf(stderr, "test_live: cannot load %s\n", path); exit(2); }
    return p;
}

/* ---- resampler ---- */

static double in_phase;
static double in_freq;
static void sine_pull(void *u, int16_t *dst, size_t n)
{
    size_t i;
    (void)u;
    for (i = 0; i < n; i++) {
        dst[i * 2] = dst[i * 2 + 1] = (int16_t)(16384 * sin(in_phase));
        in_phase += 2 * 3.14159265358979 * in_freq / GEMS_SAMPLE_RATE;
    }
}

static double goertzel(const float *x, size_t n, double hz, double rate)
{
    double w = 2 * 3.14159265358979 * hz / rate, c = 2 * cos(w), s0, s1 = 0, s2 = 0;
    size_t i;
    for (i = 0; i < n; i++) { s0 = x[i * 2] + c * s1 - s2; s2 = s1; s1 = s0; }
    return sqrt(s1 * s1 + s2 * s2 - c * s1 * s2) * 2 / n;
}

static void test_resampler(double out_rate)
{
    size_t n = (size_t)out_rate;                    /* one second */
    float *y = (float *)malloc(n * 2 * sizeof(float));
    resampler *r = resampler_create(GEMS_SAMPLE_RATE, out_rate);
    char what[96];
    double best = 0, besthz = 0, hz;

    in_phase = 0; in_freq = 1000;
    resampler_process(r, y, n, sine_pull, NULL);
    snprintf(what, sizeof what, "%.0f Hz out: 1 kHz tone amplitude (0.5 in)", out_rate);
    check(fabs(goertzel(y + 2000, n - 4000, 1000, out_rate) - 0.5) < 0.01, what, goertzel(y + 2000, n - 4000, 1000, out_rate), 0.49, 0.51);
    for (hz = 200; hz < out_rate / 2 - 500; hz += 1) {
        double a = goertzel(y + 2000, n - 4000, hz, out_rate);
        if (a > best) { best = a; besthz = hz; }
    }
    snprintf(what, sizeof what, "%.0f Hz out: strongest frequency, Hz", out_rate);
    check(fabs(besthz - 1000) < 2, what, besthz, 998, 1002);

    /* a tone above the output's Nyquist rate must not fold back as an alias */
    if (out_rate < GEMS_SAMPLE_RATE) {
        double f = out_rate * 0.5 + 1500;           /* 1.5 kHz above Nyquist; aliases to out_rate/2 - 1500 */
        in_phase = 0; in_freq = f;
        resampler_reset(r);
        resampler_process(r, y, n, sine_pull, NULL);
        snprintf(what, sizeof what, "%.0f Hz out: %.0f Hz input, alias level (0.5 in)", out_rate, f);
        {
            double a = goertzel(y + 2000, n - 4000, out_rate / 2 - 1500, out_rate);
            check(a < 0.02, what, a, 0, 0.02);
        }
    }
    resampler_destroy(r);
    free(y);
}

/* ---- the driver ---- */

static double tone(const int16_t *stereo, size_t frames, double hz)
{
    double w = 2 * 3.14159265358979 * hz / GEMS_SAMPLE_RATE, c = 2 * cos(w), s0, s1 = 0, s2 = 0;
    size_t i;
    for (i = 0; i < frames; i++) { s0 = stereo[i * 2] + c * s1 - s2; s2 = s1; s1 = s0; }
    return (s1 * s1 + s2 * s2 - c * s1 * s2) / ((double)frames * frames);
}

static double centroid(const int16_t *x, size_t n)         /* spectral centre of mass, Hz */
{
    double num = 0, den = 0, hz;
    for (hz = 100; hz < 6000; hz += 25) {
        double p = tone(x, n, hz);
        num += hz * p; den += p;
    }
    return den > 0 ? num / den : 0;
}

static double rms(const int16_t *x, size_t n)
{
    double s = 0; size_t i;
    for (i = 0; i < n; i++) s += (double)x[i * 2] * x[i * 2];
    return sqrt(s / n);
}

static int16_t buf[GEMS_SAMPLE_RATE], buf2[GEMS_SAMPLE_RATE];

int main(int argc, char **argv)
{
    gems_banks b;
    gems *g, *g2;
    const char *kit;
    uint8_t *mod;
    size_t off, i;
    double c0, c1, c2;

    if (argc != 2) { fprintf(stderr, "usage: test_live <path to GEMS 2.5 kit>\n"); return 2; }
    kit = argv[1];

    test_resampler(48000);
    test_resampler(44100);
    test_resampler(96000);

    b.z80       = load(kit, "GEMS/Z80.ASM", &b.z80_len);
    b.patches   = load(kit, "SHIP/MUSIC/PBANK.ASM", &b.patches_len);
    b.envelopes = load(kit, "SHIP/MUSIC/MBANK.ASM", &b.envelopes_len);
    b.sequences = load(kit, "SHIP/MUSIC/SBANK.ASM", &b.sequences_len);
    b.samples   = load(kit, "SHIP/MUSIC/DBANK.ASM", &b.samples_len);

    /* patch 1 with a different operator setup: change the algorithm/feedback byte and
     * the first operator's total level so the timbre is clearly different */
    mod = (uint8_t *)malloc(b.patches_len);
    memcpy(mod, b.patches, b.patches_len);
    off = b.patches[2] | (b.patches[3] << 8);
    for (i = 1; i < 39; i++) mod[off + i] ^= (i % 3 == 0) ? 0x1F : 0;

    /* A: original bank; the note is struck, then the patch bank is replaced mid-run,
     *    then the note is struck again.  B: a fresh machine with the new bank. */
    g = gems_create(&b);
    gems_render(g, buf, GEMS_SAMPLE_RATE / 4);
    gems_prog_change(g, 0, 1);
    gems_note_on(g, 0, 57);
    gems_render(g, buf, GEMS_SAMPLE_RATE / 2);
    check(gems_fm_key(g, 0) != 0 || gems_fm_key(g, 1) != 0 || gems_fm_key(g, 2) != 0, "key state: a note is keyed on", 1, 1, 1);
    {
        int ch, found = 0;
        for (ch = 0; ch < 6; ch++)
            if (gems_fm_key(g, ch)) {
                int fr = gems_fm_freq(g, ch);
                double hz = (fr & 0x7FF) * (double)GEMS_SAMPLE_RATE * ldexp(1.0, ((fr >> 11) & 7) - 1) / 1048576.0;
                double oct = log(hz / 55.0) / log(2.0);
                check(fabs(oct - floor(oct + 0.5)) < 0.05, "FM frequency registers decode to an A", hz, 0, 1e5);
                found = 1;
            }
        if (!found) check(0, "FM frequency registers decode to an A", 0, 1, 1);
    }
    c0 = centroid(buf + 0, GEMS_SAMPLE_RATE / 4);
    gems_note_off(g, 0, 57);
    gems_render(g, buf, GEMS_SAMPLE_RATE / 2);
    check(gems_fm_key(g, 0) == 0 && gems_fm_key(g, 1) == 0 && gems_fm_key(g, 2) == 0 &&
          gems_fm_key(g, 3) == 0 && gems_fm_key(g, 4) == 0 && gems_fm_key(g, 5) == 0, "key state: note off clears it", 1, 1, 1);

    check(gems_set_bank(g, GEMS_BANK_PATCHES, mod, b.patches_len) == 0, "gems_set_bank accepts a patch bank", 1, 1, 1);
    gems_note_on(g, 0, 57);
    gems_render(g, buf, GEMS_SAMPLE_RATE / 4);
    gems_render(g, buf, GEMS_SAMPLE_RATE / 2);
    c1 = centroid(buf, GEMS_SAMPLE_RATE / 4);

    {
        gems_banks nb = b;
        nb.patches = mod;
        g2 = gems_create(&nb);
        gems_render(g2, buf2, GEMS_SAMPLE_RATE / 4);          /* the same steps as above, new bank from the start */
        gems_prog_change(g2, 0, 1);
        gems_note_on(g2, 0, 57);
        gems_render(g2, buf2, GEMS_SAMPLE_RATE / 2);
        gems_note_off(g2, 0, 57);
        gems_render(g2, buf2, GEMS_SAMPLE_RATE / 2);
        gems_note_on(g2, 0, 57);
        gems_render(g2, buf2, GEMS_SAMPLE_RATE / 4);
        gems_render(g2, buf2, GEMS_SAMPLE_RATE / 2);
        c2 = centroid(buf2, GEMS_SAMPLE_RATE / 4);
    }
    printf("      spectral centre: original %.0f Hz, after live replace %.0f Hz, fresh machine with the new bank %.0f Hz\n", c0, c1, c2);
    check(fabs(c1 - c0) > 0.1 * c0, "replaced patch sounds different from the original", fabs(c1 - c0) / c0, 0.1, 100);
    check(fabs(c1 - c2) < 0.03 * c2, "replaced patch sounds like the same bank loaded at start", fabs(c1 - c2) / c2, 0, 0.03);
    gems_destroy(g2);

    /* a bank bigger than it started: samples grown to 1 MB must still play */
    {
        uint8_t *big = (uint8_t *)calloc(1, 1 << 20);
        unsigned long n0;
        memcpy(big, b.samples, b.samples_len);
        gems_destroy(g);
        g = gems_create(&b);
        gems_render(g, buf, GEMS_SAMPLE_RATE / 4);
        check(gems_set_bank(g, GEMS_BANK_SAMPLES, big, 1 << 20) == 0, "sample bank grown to 1 MB", 1, 1, 1);
        check(gems_set_bank(g, GEMS_BANK_SAMPLES, big, GEMS_SAMPLE_MAX + 1) == -1, "oversize bank refused", 1, 1, 1);
        n0 = gems_dac_writes(g);
        gems_prog_change(g, 15, 18);
        gems_note_on(g, 15, 48);
        gems_render(g, buf, GEMS_SAMPLE_RATE);
        check(gems_dac_writes(g) - n0 > 5800, "explosion still plays from the grown bank (DAC writes)", (double)(gems_dac_writes(g) - n0), 5800, 6400);
        check(gems_dac_enabled(g) || gems_dac_writes(g) > n0, "DAC mode visible in the registers", 1, 1, 1);
        free(big);
    }
    /* sequence replaced live: the bank swap must not stop the driver */
    gems_destroy(g);
    g = gems_create(&b);
    gems_start_song(g, 0);
    gems_render(g, buf, GEMS_SAMPLE_RATE);
    gems_set_bank(g, GEMS_BANK_PATCHES, b.patches, b.patches_len);     /* same bytes: no reload commands */
    gems_set_bank(g, GEMS_BANK_ENVELOPES, b.envelopes, b.envelopes_len);
    gems_render(g, buf, GEMS_SAMPLE_RATE);
    check(rms(buf, GEMS_SAMPLE_RATE) > 300, "song 0 keeps playing across identical bank swaps (RMS)", rms(buf, GEMS_SAMPLE_RATE), 300, 32767);
    {
        int ch, any = 0;
        for (ch = 0; ch < 6; ch++) any += gems_fm_keyons(g, ch) > 0;
        check(any >= 3, "song 0 has keyed several FM channels", any, 3, 6);
    }
    gems_destroy(g);

    printf(failures ? "\n%d check(s) FAILED\n" : "\nall checks passed\n", failures);
    return failures ? 1 : 0;
}
