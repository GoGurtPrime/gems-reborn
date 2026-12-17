/*
 * test_formats - checks the editor-file model against the kit's own files.
 *
 *   test_formats <path to GEMS 2.5 kit>
 *
 * For SHIP/MUSIC and FMLIB:
 *   1. every editor file loads and saves back byte-identical;
 *   2. exporting gives the kit's .ASM files (bytes and, better, the text);
 *   3. unpacking the kit's exported banks and packing again is identical;
 *   4. patches and sequence events decode and re-encode without loss;
 *   5. (SHIP) the packed model plays song 0 like the kit's banks do.
 * Nothing from the kit is stored here: everything is read from argv[1].
 */
#include "../core/dcb.h"
#include "../core/gems.h"
#include "../core/gemsfile.h"
#include "../core/gemsmodel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static const char *kit;

static void check(int ok, const char *what, const char *detail)
{
    printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what, detail && *detail ? ": " : "", detail ? detail : "");
    if (!ok)
        failures++;
}

static uint8_t *kitfile(const char *rel, size_t *len)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", kit, rel);
    return gems_read_file(path, len);
}

static uint8_t *kitdcb(const char *rel, size_t *len)
{
    char path[1024];
    int line = 0;
    uint8_t *p;
    snprintf(path, sizeof path, "%s/%s", kit, rel);
    p = dcb_load(path, len, &line);
    if (!p) {
        fprintf(stderr, "test_formats: cannot load %s (line %d)\n", path, line);
        exit(2);
    }
    return p;
}

/* "identical" or where the first difference is. */
static int compare(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen, char *msg, size_t cap)
{
    size_t i, n = alen < blen ? alen : blen;
    for (i = 0; i < n && a[i] == b[i]; i++)
        ;
    if (i == n && alen == blen) {
        snprintf(msg, cap, "%lu bytes identical", (unsigned long)alen);
        return 1;
    }
    if (i < n)
        snprintf(msg, cap, "differ at byte %lu of %lu/%lu ($%02X vs $%02X)",
                 (unsigned long)i, (unsigned long)alen, (unsigned long)blen, a[i], b[i]);
    else
        snprintf(msg, cap, "lengths %lu vs %lu, equal up to there", (unsigned long)alen, (unsigned long)blen);
    return 0;
}

typedef int (*reader)(gems_model *, const uint8_t *, size_t);
typedef void (*writer)(const gems_model *, uint8_t *);

static void bank_roundtrip(gems_model *m, const char *dir, const char *name, size_t size, reader rd, writer wr)
{
    char rel[256], what[256], msg[256];
    size_t len;
    uint8_t *in, *out;
    snprintf(rel, sizeof rel, "%s/%s", dir, name);
    in = kitfile(rel, &len);
    snprintf(what, sizeof what, "%s load/save", rel);
    if (!in) { check(0, what, "cannot read"); return; }
    if (rd(m, in, len) != 0) { check(0, what, "will not load"); free(in); return; }
    out = (uint8_t *)malloc(size);
    wr(m, out);
    check(compare(out, size, in, len, msg, sizeof msg), what, msg);
    free(in);
    free(out);
}

static void project(const char *dir, const char *modname, int play)
{
    static const struct { int which; const char *file; } exp[] = {
        { 'P', "PBANK.ASM" }, { 'M', "MBANK.ASM" }, { 'S', "SBANK.ASM" },
        { 'I', "SBANK.INC" }, { 'D', "DBANK.ASM" }
    };
    gems_model *m = gems_model_new(), *u = gems_model_new();
    char path[1024], rel[256], what[256], msg[256];
    gems_packed pk, pk2;
    uint8_t *kb[4];
    size_t kl[4], i, len;
    int r, k;

    printf("\n== %s/%s ==\n", dir, modname);
    snprintf(path, sizeof path, "%s/%s/%s", kit, dir, modname);
    r = gems_load_project(m, path);
    snprintf(what, sizeof what, "%s loads", modname);
    snprintf(msg, sizeof msg, "code %d", r);
    check(r == 0, what, msg);
    if (r != 0)
        return;

    /* 1. Editor files load and save byte-identical. */
    {
        uint8_t *in;
        snprintf(rel, sizeof rel, "%s/%s", dir, modname);
        in = kitfile(rel, &len);
        snprintf(what, sizeof what, "%s load/save", rel);
        check(in && compare(m->mod, GEMS_MOD_SIZE, in, len, msg, sizeof msg), what, msg);
        free(in);
    }
    {
        gems_model *t = gems_model_new();
        bank_roundtrip(t, dir, "PATCH.BNK", GEMS_PATCH_BNK_SIZE, gems_read_patch_bank, gems_write_patch_bank);
        bank_roundtrip(t, dir, "ENVELOPE.BNK", GEMS_ENV_BNK_SIZE, gems_read_env_bank, gems_write_env_bank);
        bank_roundtrip(t, dir, "SEQUENCE.BNK", GEMS_SEQ_BNK_SIZE, gems_read_seq_bank, gems_write_seq_bank);
        bank_roundtrip(t, dir, "SAMPLE.BNK", GEMS_SAMPLE_BNK_SIZE, gems_read_sample_bank, gems_write_sample_bank);
        gems_model_free(t);
    }
    for (k = 0; k < GEMS_SLOTS; k++) {
        uint8_t *in, *out;
        gems_sequence s;
        size_t olen;
        snprintf(rel, sizeof rel, "%s/SEQ%d", dir, k);
        in = kitfile(rel, &len);
        if (!in)
            continue;
        memset(&s, 0, sizeof s);
        gems_read_seq_events(&s, in, len);
        out = gems_write_seq_events(&s, &olen);
        snprintf(what, sizeof what, "%s load/save (%lu events)", rel, (unsigned long)s.count);
        check(compare(out, olen, in, len, msg, sizeof msg), what, msg);
        free(in);
        free(out);
        gems_seq_clear(&s);
    }

    /* 2. Export: bytes, then text. */
    r = gems_pack(m, NULL, &pk);
    check(r == 0, "pack", "");
    for (i = 0; i < 4; i++) {
        static const char *names[4] = { "PBANK.ASM", "MBANK.ASM", "SBANK.ASM", "DBANK.ASM" };
        const uint8_t *mine[4];
        size_t mlen[4];
        mine[0] = pk.patches;   mlen[0] = pk.patches_len;
        mine[1] = pk.envelopes; mlen[1] = pk.envelopes_len;
        mine[2] = pk.sequences; mlen[2] = pk.sequences_len;
        mine[3] = pk.samples;   mlen[3] = pk.samples_len;
        snprintf(rel, sizeof rel, "%s/%s", dir, names[i]);
        kb[i] = kitdcb(rel, &kl[i]);
        snprintf(what, sizeof what, "export bytes = dc.b of %s", rel);
        check(compare(mine[i], mlen[i], kb[i], kl[i], msg, sizeof msg), what, msg);
    }
    for (i = 0; i < sizeof exp / sizeof exp[0]; i++) {
        char *t = gems_export_asm(m, NULL, exp[i].which, &len);
        uint8_t *in;
        size_t ilen;
        snprintf(rel, sizeof rel, "%s/%s", dir, exp[i].file);
        in = kitfile(rel, &ilen);
        snprintf(what, sizeof what, "export text = %s", rel);
        check(t && in && compare((const uint8_t *)t, len, in, ilen, msg, sizeof msg), what, msg);
        free(t);
        free(in);
    }

    /* 3. Unpack the kit's banks, pack again. */
    r = gems_unpack(u, kb[0], kl[0], kb[1], kl[1], kb[2], kl[2], kb[3], kl[3]);
    snprintf(msg, sizeof msg, "result %d", r);
    check(r == 0, "unpack(kit banks) then pack is identical", msg);
    if (r >= 0 && gems_pack(u, NULL, &pk2) >= 0) {
        int raw = 0, nseq = 0;
        check(compare(pk2.patches, pk2.patches_len, kb[0], kl[0], msg, sizeof msg), "  patches", msg);
        check(compare(pk2.envelopes, pk2.envelopes_len, kb[1], kl[1], msg, sizeof msg), "  modulators", msg);
        check(compare(pk2.sequences, pk2.sequences_len, kb[2], kl[2], msg, sizeof msg), "  sequences", msg);
        check(compare(pk2.samples, pk2.samples_len, kb[3], kl[3], msg, sizeof msg), "  samples", msg);
        for (k = 0; k < GEMS_SLOTS; k++) {
            if (!gems_seq_used(u, k))
                continue;
            nseq++;
            if (u->seq[k].raw_channels)
                raw++;
        }
        snprintf(msg, sizeof msg, "%d of %d sequences came back as events (%d kept as bytes)", nseq - raw, nseq, raw);
        check(raw == 0, "  sequences decompile to editable events", msg);
        gems_packed_free(&pk2);
    }

    /* 4. Decode and re-encode. */
    {
        int fm = 0, fmok = 0, psg = 0, psgok = 0;
        for (k = 0; k < GEMS_SLOTS; k++) {
            gems_patch p = m->patch[k], q;
            if (p.type == GEMS_PATCH_FM) {
                gems_fm f;
                fm++;
                gems_fm_get(&p, &f);
                q = p;
                memset(q.data, 0, sizeof q.data);
                gems_fm_set(&q, &f);
                if (!memcmp(q.data, p.data, GEMS_FM_BYTES))
                    fmok++;
                else
                    printf("      FM patch %d: bits outside the decoded fields\n", k);
            } else if (p.type == GEMS_PATCH_PSG_TONE || p.type == GEMS_PATCH_PSG_NOISE) {
                gems_psg s;
                psg++;
                gems_psg_get(&p, &s);
                q = p;
                memset(q.data, 0, sizeof q.data);
                gems_psg_set(&q, &s);
                if (!memcmp(q.data, p.data, GEMS_PSG_BYTES))
                    psgok++;
            }
        }
        snprintf(msg, sizeof msg, "FM %d/%d, PSG %d/%d rebuilt from decoded fields alone", fmok, fm, psgok, psg);
        check(fmok == fm && psgok == psg, "patch decode/encode", msg);
    }
    {
        size_t total = 0, exact = 0;
        int chans = 0, chok = 0;
        for (k = 0; k < GEMS_SLOTS; k++) {
            gems_sequence *s = &m->seq[k], t;
            int ch, n;
            if (!gems_seq_used(m, k) || !s->count)
                continue;
            memset(&t, 0, sizeof t);
            for (i = 0; i < s->count; i++) {
                gems_op op;
                gems_event e;
                gems_event_decode(&s->ev[i], &op);
                total++;
                if (op.kind == GEMS_OP_IGNORED) {
                    e = s->ev[i];                   /* an editor keeps these as they are */
                } else if (!gems_event_encode(&op, &e)) {
                    printf("      seq %d event %lu will not encode\n", k, (unsigned long)i);
                    e = s->ev[i];
                }
                if (!memcmp(&e, &s->ev[i], sizeof e) ||
                    (e.time == s->ev[i].time && e.channel == s->ev[i].channel &&
                     e.status == s->ev[i].status && e.d1 == s->ev[i].d1 &&
                     e.d2 == s->ev[i].d2 && e.dur == s->ev[i].dur))
                    exact++;
                else if (total - exact <= 10)
                    printf("      seq %d event %lu: %02X %d %d dur %u -> %02X %d %d dur %u (%s)\n",
                           k, (unsigned long)i, s->ev[i].status, s->ev[i].d1, s->ev[i].d2, s->ev[i].dur,
                           e.status, e.d1, e.d2, e.dur, gems_op_name(op.kind));
                gems_seq_insert(&t, t.count, &e);
            }
            n = gems_seq_channels(s);
            for (ch = 0; ch < n; ch++) {
                size_t a = gems_compile_channel(s, ch, NULL, 0), b = gems_compile_channel(&t, ch, NULL, 0);
                uint8_t *pa = (uint8_t *)malloc(a + 1), *pb = (uint8_t *)malloc(b + 1);
                gems_compile_channel(s, ch, pa, a);
                gems_compile_channel(&t, ch, pb, b);
                chans++;
                if (a == b && !memcmp(pa, pb, a))
                    chok++;
                free(pa);
                free(pb);
            }
            gems_seq_clear(&t);
        }
        snprintf(msg, sizeof msg, "%lu/%lu events identical after decode/encode; %d/%d channels compile the same",
                 (unsigned long)exact, (unsigned long)total, chok, chans);
        check(chok == chans, "sequence decode/encode", msg);
    }

    /* 5. It plays like the kit's banks. */
    if (play) {
        gems_banks b;
        gems *g;
        static int16_t buf[2 * GEMS_SAMPLE_RATE];
        unsigned long w[2];
        int pass;
        b.z80 = kitdcb("GEMS/Z80.ASM", &b.z80_len);
        for (pass = 0; pass < 2; pass++) {
            if (pass == 0) {
                b.patches = kb[0]; b.patches_len = kl[0];
                b.envelopes = kb[1]; b.envelopes_len = kl[1];
                b.sequences = kb[2]; b.sequences_len = kl[2];
                b.samples = kb[3]; b.samples_len = kl[3];
            } else {
                b.patches = pk.patches; b.patches_len = pk.patches_len;
                b.envelopes = pk.envelopes; b.envelopes_len = pk.envelopes_len;
                b.sequences = pk.sequences; b.sequences_len = pk.sequences_len;
                b.samples = pk.samples; b.samples_len = pk.samples_len;
            }
            g = gems_create(&b);
            if (!g) { w[pass] = 0; continue; }
            gems_start_song(g, 0);
            for (k = 0; k < 5; k++)
                gems_render(g, buf, GEMS_SAMPLE_RATE);
            w[pass] = gems_fm_writes(g);
            gems_destroy(g);
        }
        snprintf(msg, sizeof msg, "kit banks %lu, packed model %lu FM writes in 5 s", w[0], w[1]);
        check(w[0] > 0 && w[0] == w[1], "song 0 plays the same", msg);
        free((void *)b.z80);
    }

    for (i = 0; i < 4; i++)
        free(kb[i]);
    gems_packed_free(&pk);
    gems_model_free(m);
    gems_model_free(u);
}

/* Editing: every kind of op encodes and decodes back. */
static void ops(void)
{
    static const gems_op cases[] = {
        { GEMS_OP_NOTE, 0, 1, 60, 100, 0, 24 }, { GEMS_OP_PROGRAM, 0, 0, 5, 0, 0, 0 },
        { GEMS_OP_PITCH_BEND, 0, 0, -256, 0, 0, 0 }, { GEMS_OP_PITCH_BEND, 0, 0, 1023, 0, 0, 0 },
        { GEMS_OP_VOLUME, 0, 0, 100, 0, 0, 0 }, { GEMS_OP_TEMPO, 0, 0, 120, 0, 0, 0 },
        { GEMS_OP_MUTE, 0, 0, 3, 1, 0, 0 }, { GEMS_OP_MUTE, 0, 0, 3, 0, 0, 0 },
        { GEMS_OP_PRIORITY, 0, 0, 9, 0, 0, 0 }, { GEMS_OP_SUSTAIN, 0, 0, 1, 0, 0, 0 },
        { GEMS_OP_ENV_RETRIGGER, 0, 0, 1, 0, 0, 0 }, { GEMS_OP_SFX_TEMPO, 0, 0, 0, 0, 0, 0 },
        { GEMS_OP_SAMPLE_RATE, 0, 0, 6, 0, 0, 0 }, { GEMS_OP_LABEL, 0, 0, 4, 0, 0, 0 },
        { GEMS_OP_GOTO, 0, 0, 4, 0, 0, 0 }, { GEMS_OP_IF, 0, 0, 7, 3, 99, 0 },
        { GEMS_OP_STORE, 0, 0, 7, 12, 0, 0 }, { GEMS_OP_MODULATOR, 0, 0, 2, 0, 0, 0 },
        { GEMS_OP_LOOP_START, 0, 0, 127, 0, 0, 0 }, { GEMS_OP_LOOP_END, 0, 0, 0, 0, 0, 0 },
        { GEMS_OP_START_SEQ, 0, 0, 3, 0, 0, 0 }, { GEMS_OP_START_SEQ, 0, 0, 200, 0, 0, 0 },
        { GEMS_OP_SPECIAL, 0, 0, 4, 30, 0, 0 }
    };
    size_t i;
    int ok = 0;
    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        gems_event e;
        gems_op o;
        if (gems_event_encode(&cases[i], &e)) {
            gems_event_decode(&e, &o);
            if (o.kind == cases[i].kind && o.a == cases[i].a && o.b == cases[i].b &&
                o.c == cases[i].c && o.channel == cases[i].channel &&
                (o.kind != GEMS_OP_NOTE || o.dur == cases[i].dur))
                ok++;
            else
                printf("      %s: came back as %s %d %d %d\n", gems_op_name(cases[i].kind),
                       gems_op_name(o.kind), o.a, o.b, o.c);
        }
    }
    {
        char msg[64];
        snprintf(msg, sizeof msg, "%d/%d", ok, (int)(sizeof cases / sizeof cases[0]));
        check(ok == (int)(sizeof cases / sizeof cases[0]), "every op kind encodes and decodes", msg);
    }
}

/* Packs a model holding only `s` in slot 0, unpacks it, and checks that it
 * comes back as events that pack to the same bytes. */
static void repack_one(const gems_sequence *s, const char *what)
{
    gems_model *m = gems_model_new(), *u = gems_model_new();
    gems_packed a, b;
    char msg[256];
    int r, ok;
    size_t i;
    gems_set_name(m->seq[0].name, GEMS_SEQ_NAME_LEN, "test");
    for (i = 0; i < s->count; i++)
        gems_seq_insert(&m->seq[0], i, &s->ev[i]);
    gems_pack(m, NULL, &a);
    r = gems_unpack(u, a.patches, a.patches_len, a.envelopes, a.envelopes_len,
                    a.sequences, a.sequences_len, a.samples, a.samples_len);
    gems_pack(u, NULL, &b);
    ok = r == 0 && compare(b.sequences, b.sequences_len, a.sequences, a.sequences_len, msg, sizeof msg);
    if (ok && u->seq[0].raw_channels) {
        ok = 0;
        snprintf(msg, sizeof msg, "%lu bytes; re-packs but kept as bytes, not events", (unsigned long)a.sequences_len);
    } else if (ok) {
        snprintf(msg, sizeof msg, "%lu bytes, %d channels, %lu events back",
                 (unsigned long)a.sequences_len, gems_seq_channels(&m->seq[0]), (unsigned long)u->seq[0].count);
    }
    check(ok, what, msg);
    gems_packed_free(&a);
    gems_packed_free(&b);
    gems_model_free(m);
    gems_model_free(u);
}

static void add(gems_sequence *s, uint32_t t, int ch, gems_op_kind k, int a, int b, int c, unsigned dur)
{
    gems_op o;
    gems_event e;
    o.kind = k; o.time = t; o.channel = ch; o.a = a; o.b = b; o.c = c; o.dur = dur;
    if (gems_event_encode(&o, &e))
        gems_seq_insert(s, s->count, &e);
}

static void decompiler(void)
{
    gems_sequence s;
    int k;
    char rel[64], what[128];
    printf("\n== compile / decompile ==\n");
    /* Every SEQn file in the kit, used by its bank or not. */
    for (k = 0; k < 8; k++) {
        size_t len;
        uint8_t *in;
        snprintf(rel, sizeof rel, "SHIP/MUSIC/SEQ%d", k);
        in = kitfile(rel, &len);
        if (!in)
            continue;
        memset(&s, 0, sizeof s);
        gems_read_seq_events(&s, in, len);
        snprintf(what, sizeof what, "%s compiled, unpacked, packed", rel);
        repack_one(&s, what);
        gems_seq_clear(&s);
        free(in);
    }
    /* Every opcode, with a label, goto, if, loops and long values. */
    memset(&s, 0, sizeof s);
    add(&s, 0, 0, GEMS_OP_PROGRAM, 3, 0, 0, 0);
    add(&s, 0, 0, GEMS_OP_ENV_RETRIGGER, 1, 0, 0, 0);
    add(&s, 0, 0, GEMS_OP_MODULATOR, 2, 0, 0, 0);
    add(&s, 0, 0, GEMS_OP_LABEL, 5, 0, 0, 0);
    add(&s, 0, 0, GEMS_OP_NOTE, 60, 100, 0, 12);
    add(&s, 6, 0, GEMS_OP_PITCH_BEND, -300, 0, 0, 0);
    add(&s, 12, 0, GEMS_OP_IF, 3, GEMS_IF_NE, 5, 0);
    add(&s, 12, 0, GEMS_OP_GOTO, 5, 0, 0, 0);
    add(&s, 12, 0, GEMS_OP_STORE, 3, 5, 0, 0);
    add(&s, 24, 0, GEMS_OP_LOOP_START, 3, 0, 0, 0);
    add(&s, 24, 0, GEMS_OP_NOTE, 72, 90, 0, 5000);
    add(&s, 36, 0, GEMS_OP_LOOP_END, 0, 0, 0, 0);
    add(&s, 36, 0, GEMS_OP_SPECIAL, 4, 30, 0, 0);
    add(&s, 48, 0, GEMS_OP_VOLUME, 100, 0, 0, 0);
    add(&s, 48, 0, GEMS_OP_SUSTAIN, 1, 0, 0, 0);
    add(&s, 48, 0, GEMS_OP_MUTE, 2, 1, 0, 0);
    add(&s, 48, 0, GEMS_OP_TEMPO, 150, 0, 0, 0);
    add(&s, 48, 0, GEMS_OP_PRIORITY, 40, 0, 0, 0);
    add(&s, 5000, 0, GEMS_OP_START_SEQ, 130, 0, 0, 0);
    add(&s, 5000, 0, GEMS_OP_SAMPLE_RATE, 7, 0, 0, 0);
    add(&s, 5000, 0, GEMS_OP_SFX_TEMPO, 0, 0, 0, 0);
    add(&s, 70000, 0, GEMS_OP_NOTE, 40, 1, 0, 100);
    add(&s, 0, 1, GEMS_OP_NOTE, 50, 64, 0, 24);
    add(&s, 24, 1, GEMS_OP_LOOP_START, 127, 0, 0, 0);
    add(&s, 24, 1, GEMS_OP_NOTE, 52, 64, 0, 24);
    add(&s, 48, 1, GEMS_OP_LOOP_END, 0, 0, 0, 0);
    gems_seq_sort(&s);
    repack_one(&s, "every opcode compiled, unpacked, packed");
    gems_seq_clear(&s);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_formats <path to GEMS 2.5 kit>\n");
        return 2;
    }
    kit = argv[1];
    ops();
    project("SHIP/MUSIC", "SHIP.MOD", 1);
    project("FMLIB", "DEMO.MOD", 0);
    project("FMLIB", "SOUND.MOD", 0);
    decompiler();
    printf(failures ? "\n%d check(s) FAILED\n" : "\nall checks passed\n", failures);
    return failures ? 1 : 0;
}
