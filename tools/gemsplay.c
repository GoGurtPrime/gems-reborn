/*
 * gemsplay - plays a GEMS sequence through the original driver and writes
 * the result to a WAV file.
 *
 *   gemsplay --gems DIR [--bank DIR] [--song N] [--note CH:PATCH:NOTE]
 *            [--seconds S] [--out FILE] [--play [--volume V]]
 *
 * DIR is a copy of the GEMS 2.5 kit; the driver is read from DIR/GEMS/Z80.ASM
 * and the banks from DIR/SHIP/MUSIC unless --bank names another folder
 * holding PBANK.ASM, MBANK.ASM, SBANK.ASM and DBANK.ASM.
 */
#include "../core/dcb.h"
#include "../core/gems.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef GEMSPLAY_LIVE
#include <windows.h>
#include "../platform/win/engine.h"
#endif

static uint8_t *load(const char *dir, const char *name, size_t *len)
{
    char path[1024];
    int line = 0;
    uint8_t *p;

    snprintf(path, sizeof path, "%s/%s", dir, name);
    p = dcb_load(path, len, &line);
    if (!p) {
        if (line)
            fprintf(stderr, "gemsplay: %s: line %d is not a dc.b line I can read\n", path, line);
        else
            fprintf(stderr, "gemsplay: cannot read %s\n", path);
        exit(1);
    }
    return p;
}

static void le16(FILE *f, unsigned v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void le32(FILE *f, unsigned long v) { le16(f, (unsigned)(v & 0xFFFF)); le16(f, (unsigned)(v >> 16)); }

static void wav_header(FILE *f, unsigned long frames)
{
    unsigned long bytes = frames * 4;
    fwrite("RIFF", 1, 4, f); le32(f, 36 + bytes);
    fwrite("WAVEfmt ", 1, 8, f); le32(f, 16);
    le16(f, 1); le16(f, 2);
    le32(f, GEMS_SAMPLE_RATE); le32(f, (unsigned long)GEMS_SAMPLE_RATE * 4);
    le16(f, 4); le16(f, 16);
    fwrite("data", 1, 4, f); le32(f, bytes);
}

static void usage(void)
{
    fprintf(stderr,
        "usage: gemsplay --gems DIR [--bank DIR] [--song N] [--note CH:PATCH:NOTE]\n"
        "                [--seconds S] [--out FILE] [--play [--volume V]]\n"
        "  --gems DIR     the GEMS 2.5 kit (driver read from DIR/GEMS/Z80.ASM)\n"
        "  --bank DIR     folder with PBANK/MBANK/SBANK/DBANK.ASM (default DIR/SHIP/MUSIC)\n"
        "  --song N       sequence number to start (default 0; -1 for none)\n"
        "  --note C:P:N   also play one note: channel, patch number, note number\n"
        "  --seconds S    how long to record (default 30)\n"
        "  --out FILE     WAV file to write (default gems.wav)\n"
#ifdef GEMSPLAY_LIVE
        "  --play         play through the default audio device instead of writing a WAV\n"
        "  --volume V     playback level, 0 to 2 (default 0.5)\n"
#endif
        );
    exit(2);
}

int main(int argc, char **argv)
{
    const char *kit = NULL, *bankdir = NULL, *out = "gems.wav";
    char z80dir[1024], defbank[1024];
    int song = 0, seconds = 30, i;
    int note_ch = -1, note_patch = 0, note_num = 0, play = 0;
    double volume = 0.5;
    gems_banks b;
    gems *g;
    FILE *f;
    int16_t buf[2 * 4096];
    unsigned long total, done = 0;
    long peak = 0;
    double sumsq = 0;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--gems") && v)         { kit = v; i++; }
        else if (!strcmp(a, "--bank") && v)    { bankdir = v; i++; }
        else if (!strcmp(a, "--song") && v)    { song = atoi(v); i++; }
        else if (!strcmp(a, "--note") && v) {
            if (sscanf(v, "%d:%d:%d", &note_ch, &note_patch, &note_num) != 3
                || note_ch < 0 || note_ch > 15)
                usage();
            i++;
        }
        else if (!strcmp(a, "--seconds") && v) { seconds = atoi(v); i++; }
        else if (!strcmp(a, "--out") && v)     { out = v; i++; }
#ifdef GEMSPLAY_LIVE
        else if (!strcmp(a, "--play"))         { play = 1; }
        else if (!strcmp(a, "--volume") && v)  { volume = atof(v); i++; }
#endif
        else usage();
    }
    if (!kit || seconds <= 0 || song < -1 || song > 255)
        usage();

    snprintf(z80dir, sizeof z80dir, "%s/GEMS", kit);
    snprintf(defbank, sizeof defbank, "%s/SHIP/MUSIC", kit);
    if (!bankdir)
        bankdir = defbank;

    b.z80       = load(z80dir, "Z80.ASM", &b.z80_len);
    b.patches   = load(bankdir, "PBANK.ASM", &b.patches_len);
    b.envelopes = load(bankdir, "MBANK.ASM", &b.envelopes_len);
    b.sequences = load(bankdir, "SBANK.ASM", &b.sequences_len);
    b.samples   = load(bankdir, "DBANK.ASM", &b.samples_len);
    fprintf(stderr, "driver %lu bytes; patches %lu, envelopes %lu, sequences %lu, samples %lu\n",
            (unsigned long)b.z80_len, (unsigned long)b.patches_len, (unsigned long)b.envelopes_len,
            (unsigned long)b.sequences_len, (unsigned long)b.samples_len);

#ifdef GEMSPLAY_LIVE
    if (play) {
        engine *e = engine_create(&b);
        engine_stats st;
        int t;
        if (!e || engine_start(e, NULL) != 0) {
            fprintf(stderr, "gemsplay: cannot start audio: %s\n", e ? engine_error(e) : "out of memory");
            return 1;
        }
        engine_set_volume(e, (float)volume);
        if (song >= 0)
            engine_start_song(e, song);
        if (note_ch >= 0) {
            engine_prog_change(e, note_ch, note_patch);
            engine_note_on(e, note_ch, note_num);
        }
        for (t = 0; t < seconds * 10; t++)
            Sleep(100);
        engine_get_stats(e, &st);
        fprintf(stderr, "played %d s on %s at %d Hz: buffer %.1f ms, %lu callbacks, %lu underruns\n",
                seconds, st.device_name, st.device_rate, st.buffer_ms, st.callbacks, st.underruns);
        engine_destroy(e);
        return 0;
    }
#else
    (void)play; (void)volume;
#endif
    g = gems_create(&b);
    if (!g) {
        fprintf(stderr, "gemsplay: could not set up the machine (driver image too large?)\n");
        return 1;
    }
    if (song >= 0)
        gems_start_song(g, song);
    if (note_ch >= 0) {
        gems_prog_change(g, note_ch, note_patch);
        gems_note_on(g, note_ch, note_num);
    }

    f = fopen(out, "wb");
    if (!f) {
        fprintf(stderr, "gemsplay: cannot write %s\n", out);
        return 1;
    }
    total = (unsigned long)seconds * GEMS_SAMPLE_RATE;
    wav_header(f, total);
    while (done < total) {
        size_t n = total - done > 4096 ? 4096 : (size_t)(total - done), k;
        gems_render(g, buf, n);
        for (k = 0; k < n * 2; k++) {
            long s = buf[k];
            unsigned char le[2];
            if (labs(s) > peak) peak = labs(s);
            sumsq += (double)s * s;
            le[0] = (unsigned char)(s & 255);
            le[1] = (unsigned char)((s >> 8) & 255);
            fwrite(le, 1, 2, f);
        }
        done += (unsigned long)n;
    }
    fclose(f);

    fprintf(stderr, "song %d, %d s -> %s\n", song, seconds, out);
    fprintf(stderr, "chip writes: FM %lu (of which sample data %lu), PSG %lu\n",
            gems_fm_writes(g), gems_dac_writes(g), gems_psg_writes(g));
    fprintf(stderr, "peak %ld of 32767, mean square %.0f\n", peak, sumsq / (total * 2.0));
    gems_destroy(g);
    return 0;
}
