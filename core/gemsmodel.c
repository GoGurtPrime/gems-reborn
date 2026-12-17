/* gemsmodel.c - see gemsmodel.h and docs/FORMATS.md. */
#include "gemsmodel.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Small buffers                                                       */

typedef struct bytes {
    uint8_t *p;
    size_t   len, cap;
    int      oom;
} bytes;

static void b_put(bytes *b, int v)
{
    if (!b || b->oom)
        return;
    if (b->len == b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 1024;
        uint8_t *np = (uint8_t *)realloc(b->p, ncap);
        if (!np) { b->oom = 1; return; }
        b->p = np;
        b->cap = ncap;
    }
    b->p[b->len++] = (uint8_t)v;
}

static void b_put16(bytes *b, unsigned v)
{
    b_put(b, (int)(v & 0xFF));
    b_put(b, (int)((v >> 8) & 0xFF));
}

/* Text in DOS form: every '\n' written becomes CR LF. */
typedef struct text {
    char  *p;
    size_t len, cap;
    int    oom;
    char   c;           /* comment character */
} text;

static void t_putc(text *t, char ch)
{
    if (t->oom)
        return;
    if (t->len + 2 >= t->cap) {
        size_t ncap = t->cap ? t->cap * 2 : 4096;
        char *np = (char *)realloc(t->p, ncap);
        if (!np) { t->oom = 1; return; }
        t->p = np;
        t->cap = ncap;
    }
    t->p[t->len++] = ch;
    t->p[t->len] = 0;
}

static void tf(text *t, const char *fmt, ...)
{
    char buf[1024];
    const char *s;
    va_list ap;
    if (!t)
        return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    for (s = buf; *s; s++) {
        if (*s == '\n')
            t_putc(t, '\r');
        t_putc(t, *s);
    }
}

/* A name field as the DOS editor printed it with %s (bounded here). */
static const char *fstr(const char *field, size_t n, char *out)
{
    size_t i;
    for (i = 0; i < n && field[i]; i++)
        out[i] = field[i];
    out[i] = 0;
    return out;
}

void gems_set_name(char *field, size_t field_len, const char *name)
{
    size_t i = 0;
    if (!field_len)
        return;
    if (name)
        for (; i + 1 < field_len && name[i]; i++)
            field[i] = name[i];
    for (; i < field_len; i++)
        field[i] = 0;
}

static int starts_unused(const char *field, size_t n)
{
    static const char u[] = "<Unused #";
    size_t i;
    for (i = 0; i < 9; i++) {
        if (i >= n || field[i] != u[i])
            return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Patches                                                             */

/* Operator (Yamaha numbering, 0-based) -> 6-byte block in register order
 * 30, 34, 38, 3C, i.e. operators 1, 3, 2, 4. */
static const int op_block[4] = { 0, 2, 1, 3 };
/* Operator -> channel-3 frequency pair: pairs are (A6,A2) (AC,A8) (AD,A9)
 * (AE,AA), which Yamaha's map gives to operators 4, 3, 1, 2. */
static const int op_ch3pair[4] = { 2, 3, 1, 0 };

static void setbits(uint8_t *b, int shift, int width, int v)
{
    int mask = ((1 << width) - 1) << shift;
    *b = (uint8_t)((*b & ~mask) | ((v << shift) & mask));
}
#define GETB(b, shift, width) (((b) >> (shift)) & ((1 << (width)) - 1))

void gems_fm_get(const gems_patch *p, gems_fm *f)
{
    const uint8_t *d = p->data;
    int i;
    memset(f, 0, sizeof *f);
    f->lfo_on   = GETB(d[0], 3, 1);
    f->lfo_freq = GETB(d[0], 0, 3);
    f->ch3_mode = GETB(d[1], 6, 1);
    f->fb       = GETB(d[2], 3, 3);
    f->alg      = GETB(d[2], 0, 3);
    f->left     = GETB(d[3], 7, 1);
    f->right    = GETB(d[3], 6, 1);
    f->ams      = GETB(d[3], 4, 2);
    f->pms      = GETB(d[3], 0, 3);
    for (i = 0; i < 4; i++) {
        const uint8_t *o = d + 4 + 6 * op_block[i];
        const uint8_t *c = d + 28 + 2 * op_ch3pair[i];
        gems_fm_op *op = &f->op[i];
        op->dt  = GETB(o[0], 4, 3);
        op->mul = GETB(o[0], 0, 4);
        op->tl  = GETB(o[1], 0, 7);
        op->rs  = GETB(o[2], 6, 2);
        op->ar  = GETB(o[2], 0, 5);
        op->am  = GETB(o[3], 7, 1);
        op->d1r = GETB(o[3], 0, 5);
        op->d2r = GETB(o[4], 0, 5);
        op->sl  = GETB(o[5], 4, 4);
        op->rr  = GETB(o[5], 0, 4);
        op->enabled = GETB(d[36], i, 1);
        f->ch3_block[i] = GETB(c[0], 3, 3);
        f->ch3_fnum[i]  = (GETB(c[0], 0, 3) << 8) | c[1];
    }
}

void gems_fm_set(gems_patch *p, const gems_fm *f)
{
    uint8_t *d = p->data;
    int i;
    setbits(&d[0], 3, 1, f->lfo_on);
    setbits(&d[0], 0, 3, f->lfo_freq);
    setbits(&d[1], 6, 1, f->ch3_mode);
    setbits(&d[2], 3, 3, f->fb);
    setbits(&d[2], 0, 3, f->alg);
    setbits(&d[3], 7, 1, f->left);
    setbits(&d[3], 6, 1, f->right);
    setbits(&d[3], 4, 2, f->ams);
    setbits(&d[3], 0, 3, f->pms);
    for (i = 0; i < 4; i++) {
        uint8_t *o = d + 4 + 6 * op_block[i];
        uint8_t *c = d + 28 + 2 * op_ch3pair[i];
        const gems_fm_op *op = &f->op[i];
        setbits(&o[0], 4, 3, op->dt);
        setbits(&o[0], 0, 4, op->mul);
        setbits(&o[1], 0, 7, op->tl);
        setbits(&o[2], 6, 2, op->rs);
        setbits(&o[2], 0, 5, op->ar);
        setbits(&o[3], 7, 1, op->am);
        setbits(&o[3], 0, 5, op->d1r);
        setbits(&o[4], 0, 5, op->d2r);
        setbits(&o[5], 4, 4, op->sl);
        setbits(&o[5], 0, 4, op->rr);
        setbits(&d[36], i, 1, op->enabled);
        setbits(&c[0], 3, 3, f->ch3_block[i]);
        setbits(&c[0], 0, 3, f->ch3_fnum[i] >> 8);
        c[1] = (uint8_t)f->ch3_fnum[i];
    }
}

void gems_psg_get(const gems_patch *p, gems_psg *s)
{
    const uint8_t *d = p->data;
    s->noise         = d[0] & 7;
    s->attack_rate   = d[1];
    s->sustain_level = d[2] & 15;
    s->attack_level  = d[3] & 15;
    s->decay_rate    = d[4];
    s->release_rate  = d[5];
}

void gems_psg_set(gems_patch *p, const gems_psg *s)
{
    uint8_t *d = p->data;
    setbits(&d[0], 0, 3, s->noise);
    d[1] = (uint8_t)s->attack_rate;
    setbits(&d[2], 0, 4, s->sustain_level);
    setbits(&d[3], 0, 4, s->attack_level);
    d[4] = (uint8_t)s->decay_rate;
    d[5] = (uint8_t)s->release_rate;
}

void gems_patch_new(gems_patch *p, int type, const char *name)
{
    int i;
    p->type = (int16_t)type;
    gems_set_name(p->name, sizeof p->name, name);
    memset(p->data, 0, sizeof p->data);
    if (type == GEMS_PATCH_FM) {
        /* Every FM patch in the kit ends in these bytes; taken as the
         * editor's defaults (inferred). */
        p->data[3] = 0xC0;                      /* left and right */
        for (i = 0; i < 4; i++) {
            p->data[28 + 2 * i] = 0x1F;
            p->data[29 + 2 * i] = 0xFF;
        }
        p->data[36] = 0x0F;                     /* all operators on */
    }
}

void gems_envelope_new(gems_envelope *e, const char *name)
{
    memset(e, 0, sizeof *e);
    e->type = GEMS_ENV_PITCH;
    gems_set_name(e->name, sizeof e->name, name);
}

double gems_rate_hz(int rate)
{
    /* The manual's nominal rates for codes 5-10 (4 means "the sample's
     * own rate" in a Samp Rate event, so has none of its own). */
    static const double hz[] = { 10400, 8700, 7300, 6500, 5800, 5200 };
    return rate >= 5 && rate <= 10 ? hz[rate - 5] : 0.0;
}

/* ------------------------------------------------------------------ */
/* Events                                                              */

void gems_event_decode(const gems_event *ev, gems_op *op)
{
    memset(op, 0, sizeof *op);
    op->time = ev->time;
    op->channel = ev->channel;
    op->dur = ev->dur;              /* kept on every kind: see gemsmodel.h */
    op->kind = GEMS_OP_IGNORED;
    switch (ev->status) {
    case 0x00:
        op->kind = GEMS_OP_END;
        break;
    case 0x90:
        op->a = ev->d1;
        op->b = ev->d2;
        op->dur = ev->dur;
        if (ev->d2)
            op->kind = GEMS_OP_NOTE;
        break;
    case 0xC0:
        op->kind = GEMS_OP_PROGRAM;
        op->a = ev->d1;
        break;
    case 0xE0:
        op->kind = GEMS_OP_PITCH_BEND;
        op->a = (int)(int16_t)(uint16_t)((ev->d2 << 4) + (ev->d1 >> 3) - 0x400);
        break;
    case 0xB0:
        op->a = ev->d2;
        switch (ev->d1) {
        case 7:  op->kind = GEMS_OP_VOLUME; break;
        case 16: op->kind = GEMS_OP_TEMPO; op->a = ev->d2 + 40; break;
        case 18: op->kind = GEMS_OP_MUTE; op->a = ev->d2 & 15; op->b = !(ev->d2 & 16); break;
        case 19: op->kind = GEMS_OP_PRIORITY; break;
        case 64: op->kind = GEMS_OP_SUSTAIN; op->a = ev->d2 >= 0x40; break;
        case 68: op->kind = GEMS_OP_ENV_RETRIGGER; op->a = ev->d2 >= 0x40; break;
        case 70: op->kind = GEMS_OP_SFX_TEMPO; op->a = 0; break;
        case 71: op->kind = GEMS_OP_SAMPLE_RATE; break;
        case 72: op->kind = GEMS_OP_LABEL; break;
        case 73: op->kind = GEMS_OP_GOTO; break;
        case 75: op->kind = GEMS_OP_IF; op->a = ev->d2 & 31; op->b = ev->d2 >> 5;
                 op->c = ev->dur & 0xFF; break;
        case 76: op->kind = GEMS_OP_STORE; op->b = ev->dur & 0xFF; break;
        case 80: op->kind = GEMS_OP_MODULATOR; break;
        case 81: op->kind = ev->d2 ? GEMS_OP_LOOP_START : GEMS_OP_LOOP_END; break;
        case 82: op->kind = GEMS_OP_START_SEQ; break;
        case 83: op->kind = GEMS_OP_START_SEQ; op->a = (ev->d2 + 0x80) & 0xFF; break;
        case 84: op->kind = GEMS_OP_SPECIAL; op->b = ev->dur & 0xFF; break;
        default: op->a = 0; break;
        }
        break;
    default:
        break;
    }
}

static int inbyte(int v) { return v >= 0 && v <= 255; }

int gems_event_encode(const gems_op *op, gems_event *ev)
{
    int a = op->a, b = op->b, c = op->c;
    memset(ev, 0, sizeof *ev);
    ev->time = op->time;
    ev->channel = (uint8_t)op->channel;
    ev->dur = (uint16_t)op->dur;    /* the value fields below replace its low byte */
    if (op->channel < 0 || op->channel > 255)
        return 0;
#define CC(n, v) do { ev->status = 0xB0; ev->d1 = (n); if (!inbyte(v)) return 0; ev->d2 = (uint8_t)(v); } while (0)
    switch (op->kind) {
    case GEMS_OP_END:
        return 1;
    case GEMS_OP_NOTE:
        if (!inbyte(a) || b < 1 || b > 255 || op->dur > 0xFFFF)
            return 0;
        ev->status = 0x90; ev->d1 = (uint8_t)a; ev->d2 = (uint8_t)b;
        ev->dur = (uint16_t)op->dur;
        return 1;
    case GEMS_OP_PROGRAM:
        if (!inbyte(a)) return 0;
        ev->status = 0xC0; ev->d1 = (uint8_t)a;
        return 1;
    case GEMS_OP_PITCH_BEND: {
        int x = a + 0x400;
        if (x < 0 || x > 0xFFF) return 0;
        ev->status = 0xE0; ev->d2 = (uint8_t)(x >> 4); ev->d1 = (uint8_t)((x & 15) << 3);
        return 1;
    }
    case GEMS_OP_VOLUME:        CC(7, a); return 1;
    case GEMS_OP_TEMPO:         CC(16, a - 40); return 1;
    case GEMS_OP_MUTE:          if (a < 0 || a > 15) return 0; CC(18, a | (b ? 0 : 16)); return 1;
    case GEMS_OP_PRIORITY:      CC(19, a); return 1;
    case GEMS_OP_SUSTAIN:       CC(64, a ? 127 : 0); return 1;
    case GEMS_OP_ENV_RETRIGGER: CC(68, a ? 127 : 0); return 1;
    case GEMS_OP_SFX_TEMPO:     CC(70, 0); return 1;
    case GEMS_OP_SAMPLE_RATE:   CC(71, a); return 1;
    case GEMS_OP_LABEL:         CC(72, a); return a < 128;
    case GEMS_OP_GOTO:          CC(73, a); return a < 128;
    case GEMS_OP_IF:
        if (a < 0 || a > 31 || b < 0 || b > 7 || !inbyte(c)) return 0;
        CC(75, a | (b << 5)); ev->dur = (uint16_t)((op->dur & 0xFF00) | c);
        return 1;
    case GEMS_OP_STORE:         CC(76, a); if (!inbyte(b)) return 0; ev->dur = (uint16_t)((op->dur & 0xFF00) | b); return 1;
    case GEMS_OP_MODULATOR:     CC(80, a); return 1;
    case GEMS_OP_LOOP_START:    if (a < 1) return 0; CC(81, a); return 1;
    case GEMS_OP_LOOP_END:      CC(81, 0); return 1;
    case GEMS_OP_START_SEQ:
        if (a >= 128) CC(83, a - 128); else CC(82, a);
        return 1;
    case GEMS_OP_SPECIAL:       CC(84, a); if (!inbyte(b)) return 0; ev->dur = (uint16_t)((op->dur & 0xFF00) | b); return 1;
    default:
        return 0;
    }
#undef CC
}

const char *gems_op_name(gems_op_kind k)
{
    static const char *const n[] = {
        "(ignored)", "Note", "Program", "Pitch Bend", "Volume", "Tempo", "Mute",
        "Priority", "Sustain", "Modulator Trigger", "SFX Tempo", "Samp Rate",
        "Label", "Goto", "If", "Store", "Modulator", "Loop Start", "Loop End",
        "Start Sequence", "Special", "End"
    };
    return (unsigned)k < sizeof n / sizeof n[0] ? n[k] : "?";
}

int gems_seq_insert(gems_sequence *s, size_t at, const gems_event *ev)
{
    if (at > s->count)
        at = s->count;
    if (s->count == s->cap) {
        size_t ncap = s->cap ? s->cap * 2 : 64;
        gems_event *np = (gems_event *)realloc(s->ev, ncap * sizeof *np);
        if (!np)
            return 0;
        s->ev = np;
        s->cap = ncap;
    }
    memmove(s->ev + at + 1, s->ev + at, (s->count - at) * sizeof *s->ev);
    s->ev[at] = *ev;
    s->count++;
    return 1;
}

void gems_seq_remove(gems_sequence *s, size_t at)
{
    if (at >= s->count)
        return;
    memmove(s->ev + at, s->ev + at + 1, (s->count - at - 1) * sizeof *s->ev);
    s->count--;
}

void gems_seq_sort(gems_sequence *s)
{
    size_t i, j;
    for (i = 1; i < s->count; i++) {            /* insertion sort: stable */
        gems_event e = s->ev[i];
        for (j = i; j > 0 && s->ev[j - 1].time > e.time; j--)
            s->ev[j] = s->ev[j - 1];
        s->ev[j] = e;
    }
}

void gems_seq_clear(gems_sequence *s)
{
    int i;
    free(s->ev);
    free(s->extra);
    for (i = 0; i < GEMS_MAX_CHANNELS; i++)
        free(s->raw[i]);
    s->ev = NULL;
    s->count = s->cap = 0;
    s->extra = NULL;
    s->extra_len = 0;
    memset(s->raw, 0, sizeof s->raw);
    memset(s->raw_len, 0, sizeof s->raw_len);
    s->raw_channels = 0;
    memset(&s->end, 0, sizeof s->end);
}

/* ------------------------------------------------------------------ */
/* The module                                                          */

static void unused_name(char *field, size_t n, int i)
{
    char buf[32];
    snprintf(buf, sizeof buf, "<Unused #%d>", i);
    gems_set_name(field, n, buf);
}

void gems_patch_clear(gems_model *m, int i)
{
    gems_patch *p = &m->patch[i];
    memset(p, 0, sizeof *p);
    p->type = GEMS_PATCH_UNUSED;
    unused_name(p->name, sizeof p->name, i);
}

void gems_env_clear(gems_model *m, int i)
{
    gems_envelope *e = &m->env[i];
    memset(e, 0, sizeof *e);
    e->type = GEMS_ENV_UNUSED;
    unused_name(e->name, sizeof e->name, i);
}

void gems_seq_free_slot(gems_model *m, int i)
{
    gems_seq_clear(&m->seq[i]);
    unused_name(m->seq[i].name, sizeof m->seq[i].name, i);
}

void gems_sample_clear(gems_model *m, int i)
{
    gems_sample *s = &m->sample[i];
    free(s->data);
    memset(s, 0, sizeof *s);
    unused_name(s->name, sizeof s->name, i);
}

gems_model *gems_model_new(void)
{
    gems_model *m = (gems_model *)calloc(1, sizeof *m);
    int i;
    if (!m)
        return NULL;
    gems_set_name((char *)m->patch_header, GEMS_BANK_HEADER, "<Untitled>");
    gems_set_name((char *)m->env_header, GEMS_BANK_HEADER, "<Untitled>");
    gems_set_name((char *)m->seq_header, GEMS_BANK_HEADER, "<Untitled>");
    gems_set_name((char *)m->sample_header, GEMS_BANK_HEADER, "<Untitled>");
    for (i = 0; i < GEMS_SLOTS; i++) {
        gems_patch_clear(m, i);
        gems_env_clear(m, i);
        unused_name(m->seq[i].name, sizeof m->seq[i].name, i);
        unused_name(m->sample[i].name, sizeof m->sample[i].name, i);
    }
    gems_set_name((char *)m->mod, GEMS_MOD_RECORD, ".");
    gems_set_name((char *)m->mod + GEMS_MOD_RECORD, GEMS_MOD_RECORD, "PATCH.BNK");
    gems_set_name((char *)m->mod + 2 * GEMS_MOD_RECORD, GEMS_MOD_RECORD, "SEQUENCE.BNK");
    gems_set_name(m->mod_file, sizeof m->mod_file, "SOUND.MOD");
    return m;
}

void gems_model_free(gems_model *m)
{
    int i;
    if (!m)
        return;
    for (i = 0; i < GEMS_SLOTS; i++) {
        gems_seq_clear(&m->seq[i]);
        free(m->sample[i].data);
    }
    free(m);
}

int gems_patch_used(const gems_model *m, int i)  { return m->patch[i].type != GEMS_PATCH_UNUSED; }
int gems_env_used(const gems_model *m, int i)    { return m->env[i].type != GEMS_ENV_UNUSED; }
int gems_seq_used(const gems_model *m, int i)    { return !starts_unused(m->seq[i].name, GEMS_SEQ_NAME_LEN); }
int gems_sample_used(const gems_model *m, int i) { return !starts_unused(m->sample[i].name, GEMS_SAMPLE_NAME_LEN); }

/* ------------------------------------------------------------------ */
/* The sequence compiler: a transcription of what the DOS editor does   */
/* (see FORMATS.md, "Compiling a sequence").                           */

static const uint8_t ccs[] = { 7, 16, 18, 19, 64, 68, 70, 71, 72, 73, 75, 76, 80, 81, 82, 83, 84 };

static int compiled(const gems_event *e)
{
    size_t i;
    switch (e->status) {
    case 0x90: return e->d2 != 0;
    case 0xC0: case 0xE0: return 1;
    case 0xB0:
        for (i = 0; i < sizeof ccs; i++)
            if (ccs[i] == e->d1)
                return 1;
        return 0;
    default:
        return 0;
    }
}

static int is_cc(const gems_event *e, int n) { return e->status == 0xB0 && e->d1 == n; }

static void put_var(bytes *b, unsigned v, int base)
{
    v &= 0xFFFF;
    if (v > 0xFFF) b_put(b, (int)(((v >> 12) & 63) + base));
    if (v > 0x3F)  b_put(b, (int)(((v >> 6) & 63) + base));
    b_put(b, (int)((v & 63) + base));
}

/* Events are ev[0..n); the list ends at n or at the first status 0. */
static void compile_ch(const gems_event *ev, size_t n, int ch, bytes *out)
{
    static const gems_event term = { 0, 0, 0, 0, 0, 0 };
    size_t first = out->len, i = 0, j;
    uint16_t del = 0xFFFF, dur = 0xFFFF;     /* 0xFFFF: not known */
    int pending = 0;                        /* re-run this event as a nop */
    size_t ifpos = 0;
    uint32_t maxend = 0;
    int labels[128];
    size_t gotos[256];
    int ngoto = 0, k;
    for (k = 0; k < 128; k++)
        labels[k] = -1;
#define EV(x) ((x) < n ? &ev[x] : &term)
    for (i = 0; i < n && ev[i].status != 0;) {
        const gems_event *e = &ev[i];
        int reproc = 0;
        if (e->channel != ch || !compiled(e)) { i++; continue; }

        if (out->len == first && e->time != 0) {
            put_var(out, e->time, 0xC0);
            b_put(out, 0x63);
            del = (uint16_t)e->time;
        }
        if (pending || ifpos)
            del = dur = 0xFFFF;
        if (is_cc(e, 75)) {
            const gems_event *p;
            for (j = i + 1; EV(j)->status != 0 && !(EV(j)->channel == ch && compiled(EV(j))); j++)
                ;
            p = EV(j);
            if (p->status != 0 && p->time == e->time &&
                !is_cc(p, 75) && !is_cc(p, 81) && !is_cc(p, 72)) {
                b_put(out, 0x71);
                b_put(out, e->d2 & 0x1F);
                b_put(out, e->d2 >> 5);
                b_put(out, e->dur & 0xFF);
                ifpos = out->len;
                b_put(out, 0);
                i = j;
                e = p;
            }
        }
        if (is_cc(e, 72)) {
            del = dur = 0xFFFF;
            labels[e->d2 & 127] = (int)(out->len - first);
        }
        if (e->status == 0x90 && e->d2 != 0 && !pending) {
            uint32_t end = e->time + e->dur;
            if (end > maxend)
                maxend = end;
            if (e->dur != dur) {
                dur = e->dur;
                put_var(out, dur, 0x80);
            }
            if (ifpos)
                dur = 0xFFFF;
        }
        if (ifpos) {
            b_put(out, 0xC0);
        } else if (!pending && is_cc(e, 81) && e->d2 != 0) {
            /* loop start: its wait goes on the nop that follows it */
        } else {
            uint16_t gap;
            for (j = i + 1; EV(j)->status != 0 && !(EV(j)->channel == ch && compiled(EV(j))); j++)
                ;
            if (EV(j)->status == 0)
                gap = (uint16_t)(e->time < maxend ? maxend - e->time : 0);
            else
                gap = (uint16_t)(EV(j)->time - e->time);
            if (gap != del) {
                del = gap;
                put_var(out, gap, 0xC0);
            }
        }
        if (pending) {
            pending = 0;
            b_put(out, 0x63);
        } else {
            switch (e->status) {
            case 0x90:
                b_put(out, e->d1 >= 12 ? (e->d1 - 12 > 95 ? 95 : e->d1 - 12) : 95);
                break;
            case 0xC0:
                b_put(out, 0x61);
                b_put(out, e->d1);
                break;
            case 0xE0: {
                unsigned v = ((unsigned)(e->d2 << 4) + (e->d1 >> 3) - 0x400) & 0xFFFF;
                b_put(out, 0x6C);
                b_put16(out, v);
                break;
            }
            case 0xB0:
                switch (e->d1) {
                case 7:  b_put(out, 0x72); b_put(out, 5); b_put(out, (0x7F - e->d2) & 0xFF); break;
                case 16: b_put(out, 0x68); b_put(out, e->d2); break;
                case 18: b_put(out, 0x69); b_put(out, e->d2); break;
                case 19: b_put(out, 0x6A); b_put(out, e->d2); break;
                case 64: b_put(out, 0x67); b_put(out, e->d2 >= 0x40); break;
                case 68: b_put(out, 0x66); b_put(out, e->d2 >= 0x40); break;
                case 70: b_put(out, 0x6D); break;
                case 71: b_put(out, 0x6E); b_put(out, e->d2); break;
                case 72: b_put(out, 0x63); break;
                case 73:
                    b_put(out, 0x6F);
                    if (ngoto < 256)
                        gotos[ngoto++] = out->len - first;
                    b_put(out, e->d2);
                    b_put(out, 0);
                    break;
                case 75: b_put(out, 0x63); break;
                case 76: b_put(out, 0x70); b_put(out, e->d2); b_put(out, e->dur & 0xFF); break;
                case 80: b_put(out, 0x62); b_put(out, e->d2); break;
                case 81:
                    if (e->d2) {
                        b_put(out, 0x64);
                        b_put(out, e->d2);
                        pending = 1;
                        reproc = 1;
                    } else {
                        b_put(out, 0x65);
                    }
                    break;
                case 82: b_put(out, 0x6B); b_put(out, e->d2); break;
                case 83: b_put(out, 0x6B); b_put(out, (e->d2 + 0x80) & 0xFF); break;
                case 84: b_put(out, 0x72); b_put(out, e->d2); b_put(out, e->dur & 0xFF); break;
                }
                break;
            }
        }
        if (ifpos) {
            if (!out->oom)
                out->p[ifpos] = (uint8_t)(out->len - ifpos - 1);
            ifpos = 0;
            pending = 1;
            reproc = 1;
        }
        if (!reproc)
            i++;
    }
#undef EV
    if (out->len != first) {
        b_put(out, 0x60);
        if (!out->oom) {
            for (k = 0; k < ngoto; k++) {
                size_t g = first + gotos[k];
                int l = labels[out->p[g] & 127];
                int off = l < 0 ? 0 : l - (int)(gotos[k] + 2);
                if (out->p[g] > 127)        /* label array overrun in GEMS */
                    off = 0;
                out->p[g] = (uint8_t)(off & 0xFF);
                out->p[g + 1] = (uint8_t)((off >> 8) & 0xFF);
            }
        }
    }
}

size_t gems_compile_channel(const gems_sequence *s, int channel, uint8_t *outp, size_t cap)
{
    bytes b = { NULL, 0, 0, 0 };
    size_t n;
    if (s->raw_channels) {
        if (channel >= s->raw_channels)
            return 0;
        n = s->raw_len[channel];
        if (outp)
            memcpy(outp, s->raw[channel], n < cap ? n : cap);
        return n;
    }
    compile_ch(s->ev, s->count, channel, &b);
    n = b.len;
    if (outp && b.p)
        memcpy(outp, b.p, n < cap ? n : cap);
    free(b.p);
    return b.oom ? 0 : n;
}

int gems_seq_channels(const gems_sequence *s)
{
    int ch;
    if (s->raw_channels)
        return s->raw_channels;
    for (ch = 0; ch < GEMS_MAX_CHANNELS; ch++)
        if (!gems_compile_channel(s, ch, NULL, 0))
            break;
    return ch;
}

/* ------------------------------------------------------------------ */
/* Compiling the module: bytes and .ASM text together                 */

static void put_list(bytes *b, text *t, const uint8_t *p, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        b_put(b, p[i]);
        if (t)
            tf(t, "%s$%02X", i % 8 ? "," : "\n\tdc.b\t", p[i]);
    }
}

static int patch_size(int type)
{
    switch ((unsigned)(uint16_t)type) {
    case 0: return 39;
    case 1: return 2;
    case 2: case 3: return 7;
    default: return 1;
    }
}

static void emit_patches(const gems_model *m, bytes *b, text *t)
{
    int last = -1, i;
    unsigned off;
    char nm[64];
    for (i = 0; i < GEMS_SLOTS; i++)
        if (gems_patch_used(m, i))
            last = i;
    tf(t, "*\n* Patch Offset Table\n*\n\n");
    off = (unsigned)(last + 1) * 2;
    for (i = 0; i <= last; i++) {
        off &= 0xFFFF;
        b_put16(b, off);
        tf(t, "\tdc.b\t$%02X,$%02X\t\t%c Offset to patch #%d: %u\n", off & 0xFF, (off >> 8) & 0xFF, t ? t->c : 0, i, off);
        off += (unsigned)patch_size(m->patch[i].type);
    }
    tf(t, "*\n* Patch Data\n*\n\n");
    for (i = 0; i <= last; i++) {
        const gems_patch *p = &m->patch[i];
        int n;
        const char *ty;
        switch ((unsigned)(uint16_t)p->type) {
        case 0: ty = "FM\n"; n = GEMS_FM_BYTES; break;
        case 1: ty = "DIG\n"; n = 1; break;
        case 2: ty = "PSG Tone\n"; n = GEMS_PSG_BYTES; break;
        case 3: ty = "PSG Noise\n"; n = GEMS_PSG_BYTES; break;
        default: ty = "Unknown Type!\n"; n = 0; break;
        }
        tf(t, "* Patch %d \"%s\": ", i, fstr(p->name, sizeof p->name, nm));
        tf(t, "%s", ty);
        if (n) {
            tf(t, "\tdc.b\t%d", p->type);
            b_put(b, p->type);
            if (p->type == GEMS_PATCH_DIGITAL) {
                tf(t, "\n\tdc.b\t$04");
                b_put(b, 4);
            } else {
                put_list(b, t, p->data, (size_t)n);
            }
            tf(t, "\n");
        } else {
            tf(t, "\tdc.b\t99\t\t%c unknown/undefined patch type\n", t ? t->c : 0);
            b_put(b, 99);
        }
    }
}

static int env_segments(const gems_envelope *e)
{
    int n = 0;
    while (n < GEMS_ENV_SEGMENTS && (e->seg[n].len & 0xFF) != 0)
        n++;
    return n;
}

static void emit_envelopes(const gems_model *m, bytes *b, text *t)
{
    int last = -1, i, k;
    unsigned off;
    char nm[64];
    for (i = 0; i < GEMS_SLOTS; i++)
        if (gems_env_used(m, i))
            last = i;
    tf(t, "*\n* Modulator Offset Table\n*\n\n");
    off = (unsigned)(last + 1) * 2;
    for (i = 0; i <= last; i++) {
        off &= 0xFFFF;
        b_put16(b, off);
        tf(t, "\tdc.b\t$%02X,$%02X\t\t%c Offset to modulator #%d: %u\n", off & 0xFF, (off >> 8) & 0xFF, t ? t->c : 0, i, off);
        off += m->env[i].type == GEMS_ENV_PITCH ? 3 + 3 * (unsigned)env_segments(&m->env[i]) : 3;
    }
    tf(t, "*\n* Modulator Data\n*\n\n");
    for (i = 0; i <= last; i++) {
        const gems_envelope *e = &m->env[i];
        tf(t, "* Modulator %d \"%s\": ", i, fstr(e->name, sizeof e->name, nm));
        if (e->type == GEMS_ENV_PITCH) {
            unsigned v = (uint16_t)e->initial;
            tf(t, "Pitch\n");
            tf(t, "\tdc.b\t$%02X,$%02X\t\t\t%c initial value = %d\n", v & 0xFF, (v >> 8) & 0xFF, t ? t->c : 0, e->initial);
            b_put16(b, v);
            for (k = 0; k < env_segments(e); k++) {
                unsigned s = (uint16_t)e->seg[k].slope;
                tf(t, "\tdc.b\t$%02X,$%02X,$%02X\t\t%c len = %d, slope = %d\n",
                   (unsigned)e->seg[k].len, s & 0xFF, (s >> 8) & 0xFF, t ? t->c : 0,
                   (int)(int16_t)e->seg[k].len, e->seg[k].slope);
                b_put(b, e->seg[k].len & 0xFF);
                b_put16(b, s);
            }
            tf(t, "\tdc.b\t0\n");
            b_put(b, 0);
        } else {
            tf(t, "Unused/Unknown Type!\n");
            tf(t, "\tdc.b\t0,0,0\n");
            b_put(b, 0); b_put(b, 0); b_put(b, 0);
        }
    }
}

static void upcase(char *s)
{
    for (; *s; s++)
        if (*s >= 'a' && *s <= 'z')
            *s = (char)(*s - 'a' + 'A');
}

static int emit_sequences(const gems_model *m, const gems_pack_opts *o, bytes *b, text *t, text *inc)
{
    int last = -1, i, ch;
    unsigned off;
    int nch[GEMS_SLOTS];
    static uint16_t len[GEMS_SLOTS][GEMS_MAX_CHANNELS];
    char nm[64];
    int wrapped = 0;
    bytes tmp = { NULL, 0, 0, 0 };

    if (o->all_sequences)
        last = GEMS_SLOTS - 1;
    else
        for (i = 0; i < GEMS_SLOTS; i++)
            if (gems_seq_used(m, i))
                last = i;
    tf(inc, "\tdc.b\t%d\t\t%c number of sequences is %d\n", last + 1, inc ? inc->c : 0, last + 1);

    for (i = 0; i <= last; i++) {
        nch[i] = 0;
        if (!gems_seq_used(m, i))
            continue;
        for (ch = 0; ch < GEMS_MAX_CHANNELS; ch++) {
            size_t n = gems_compile_channel(&m->seq[i], ch, NULL, 0);
            if (!n)
                break;
            if (n > 0xFFFF)
                wrapped = 1;
            len[i][ch] = (uint16_t)n;
            nch[i]++;
        }
    }

    tf(t, "*\n* Sequence Offset Table\n*\n\n");
    off = (unsigned)(last + 1) * 2;
    for (i = 0; i <= last; i++) {
        off &= 0xFFFF;
        b_put16(b, off);
        tf(t, "\tdc.b\t$%02X,$%02X\t\t%c Offset to sequence #%d: %u\n", off & 0xFF, (off >> 8) & 0xFF, t ? t->c : 0, i, off);
        strcpy(nm, fstr(m->seq[i].name, GEMS_SEQ_NAME_LEN, nm));
        upcase(nm);
        tf(inc, "\tdc.b\t'%s'\t%c name of sequence %d\n", nm, inc ? inc->c : 0, i);
        off += 1 + 2 * (unsigned)nch[i];
    }
    tf(t, "*\n* Sequence Descriptors\n*\n\n");
    for (i = 0; i <= last; i++) {
        tf(t, "* Sequence %d \"%s\"\n", i, fstr(m->seq[i].name, GEMS_SEQ_NAME_LEN, nm));
        tf(t, "\tdc.b\t$%02X\t\t\t%c channel count = %d\n", nch[i], t ? t->c : 0, nch[i]);
        b_put(b, nch[i]);
        for (ch = 0; ch < nch[i]; ch++) {
            if (off > 0xFFFF)
                wrapped = 1;
            off &= 0xFFFF;
            b_put16(b, off);
            tf(t, "\tdc.b\t$%02X,$%02X\t\t%c offset to channel %d = %u\n", off & 0xFF, (off >> 8) & 0xFF, t ? t->c : 0, ch, off);
            off += len[i][ch];
        }
    }
    tf(t, "*\n* Sequence Channel Data\n*\n\n");
    for (i = 0; i <= last; i++) {
        for (ch = 0; ch < nch[i]; ch++) {
            tmp.len = 0;
            if (m->seq[i].raw_channels) {
                size_t k;
                for (k = 0; k < m->seq[i].raw_len[ch]; k++)
                    b_put(&tmp, m->seq[i].raw[ch][k]);
            } else {
                compile_ch(m->seq[i].ev, m->seq[i].count, ch, &tmp);
            }
            if (tmp.oom)
                break;
            tf(t, "* Sequence %d, Channel %d:", i, ch);
            put_list(b, t, tmp.p, tmp.len);
            tf(t, "\n");
        }
    }
    if (tmp.oom && b)
        b->oom = 1;
    free(tmp.p);
    return wrapped;
}

/* The bytes the compiler takes from a sample file: from `header` on, with
 * the signed flag adding $80 and the packed flag folding byte pairs. */
static uint8_t sample_byte(const gems_sample *s, size_t *pos, uint8_t *last)
{
    if (s->data && *pos < s->data_len)
        *last = s->data[*pos];
    else if (!s->data)
        *last = (s->flags & GEMS_SAMPLE_SIGNED) ? 0x00 : 0x80;   /* silence */
    (*pos)++;
    return (uint8_t)(*last + ((s->flags & GEMS_SAMPLE_SIGNED) ? 0x80 : 0));
}

static void emit_samples(const gems_model *m, bytes *b, text *t)
{
    int last = -1, i;
    unsigned long off;
    char nm[64];
    for (i = 0; i < GEMS_SLOTS; i++)
        if (gems_sample_used(m, i))
            last = i;
    off = (unsigned long)(last + 1) * 12;
    tf(t, "*\n* Sample Descriptors\n*\n\n");
    for (i = 0; i <= last; i++) {
        const gems_sample *s = &m->sample[i];
        unsigned size, fl, v;
        if (!gems_sample_used(m, i)) {
            tf(t, "* Sample %d  - unused\n", i);
            tf(t, "\tdc.b\t0,0,0,0,0,0,0,0,0,0,0,0\n");
            for (v = 0; v < 12; v++)
                b_put(b, 0);
            continue;
        }
        tf(t, "* Sample %d \"%s\"\n", i, fstr(s->name, GEMS_SAMPLE_NAME_LEN, nm));
        fl = (((unsigned)s->flags & 0xF) << 4) + s->rate;
        tf(t, "\tdc.b\t$%02X\t\t\t%c sign,clip,looped,4Xfreq\n", fl & 0xFFFF, t ? t->c : 0);
        b_put(b, (int)(fl & 0xFF));
        tf(t, "\tdc.b\t$%02X,$%02X,$%02X\t\t%c offset = %ld\n",
           (unsigned)(off & 0xFF), (unsigned)((off >> 8) & 0xFF), (unsigned)((off >> 16) & 0xFF),
           t ? t->c : 0, (long)off);
        b_put(b, (int)(off & 0xFF));
        b_put(b, (int)((off >> 8) & 0xFF));
        b_put(b, (int)((off >> 16) & 0xFF));
        size = (uint16_t)(s->file_len - s->trailer - s->header);
        if (s->flags & GEMS_SAMPLE_PACKED)
            size >>= 1;
        off += size;
        tf(t, "\tdc.b\t0,0\t\t\t%c headers compiled out\n", t ? t->c : 0);
        b_put(b, 0); b_put(b, 0);
        if (s->flags & GEMS_SAMPLE_LOOPED) {
            v = (uint16_t)(s->loop_end + 1);
            tf(t, "\tdc.b\t$%02X,$%02X\t\t\t%c start to loop end = %u\n", v & 0xFF, v >> 8, t ? t->c : 0, v);
            b_put16(b, v);
            v = (uint16_t)(s->loop_end - s->loop_start + 1);
            tf(t, "\tdc.b\t$%02X,$%02X\t\t\t%c loop length = %u\n", v & 0xFF, v >> 8, t ? t->c : 0, v);
            b_put16(b, v);
            v = (uint16_t)(s->file_len - s->trailer - (uint16_t)(s->header + s->loop_end) - 1);
            tf(t, "\tdc.b\t$%02X,$%02X\t\t\t%c samples after loop end = %u\n", v & 0xFF, v >> 8, t ? t->c : 0, v);
            b_put16(b, v);
        } else {
            v = size;
            tf(t, "\tdc.b\t$%02X,$%02X\t\t\t%c total length = %u\n", v & 0xFF, v >> 8, t ? t->c : 0, v);
            b_put16(b, v);
            tf(t, "\tdc.b\t0,0,0,0\t\t\t%c no loop info\n", t ? t->c : 0);
            b_put(b, 0); b_put(b, 0); b_put(b, 0); b_put(b, 0);
        }
    }
    tf(t, "*\n* Sample Data\n*\n\n");
    for (i = 0; i <= last; i++) {
        const gems_sample *s = &m->sample[i];
        size_t pos = s->header, k, count;
        uint8_t lastb = 0;
        if (!gems_sample_used(m, i))
            continue;
        tf(t, "\n* Sample %d\n", i);
        count = (uint16_t)(s->file_len - s->header - s->trailer);
        if (s->flags & GEMS_SAMPLE_PACKED)
            count >>= 1;
        for (k = 0; k < count; k++) {
            uint8_t v = sample_byte(s, &pos, &lastb);
            if (s->flags & GEMS_SAMPLE_PACKED) {
                uint8_t w = sample_byte(s, &pos, &lastb);
                v = (uint8_t)(((v >> 4) & 0x0F) | (w & 0xF0));
            }
            b_put(b, v);
            if (t)
                tf(t, "%s$%02X", k % 8 ? "," : "\n\tdc.b\t", v);
        }
        tf(t, "\n");
    }
}

static const gems_pack_opts default_opts = { ';', 0 };

int gems_pack(const gems_model *m, const gems_pack_opts *o, gems_packed *out)
{
    bytes p = { NULL, 0, 0, 0 }, e = p, s = p, d = p;
    int wrapped;
    if (!o)
        o = &default_opts;
    memset(out, 0, sizeof *out);
    emit_patches(m, &p, NULL);
    emit_envelopes(m, &e, NULL);
    wrapped = emit_sequences(m, o, &s, NULL, NULL);
    emit_samples(m, &d, NULL);
    if (p.oom || e.oom || s.oom || d.oom) {
        free(p.p); free(e.p); free(s.p); free(d.p);
        return -1;
    }
    /* Never hand out NULL for an empty bank. */
    if (!p.p) p.p = (uint8_t *)malloc(1);
    if (!e.p) e.p = (uint8_t *)malloc(1);
    if (!s.p) s.p = (uint8_t *)malloc(1);
    if (!d.p) d.p = (uint8_t *)malloc(1);
    out->patches = p.p;   out->patches_len = p.len;
    out->envelopes = e.p; out->envelopes_len = e.len;
    out->sequences = s.p; out->sequences_len = s.len;
    out->samples = d.p;   out->samples_len = d.len;
    return wrapped ? 1 : 0;
}

void gems_packed_free(gems_packed *p)
{
    free(p->patches);
    free(p->envelopes);
    free(p->sequences);
    free(p->samples);
    memset(p, 0, sizeof *p);
}

char *gems_export_asm(const gems_model *m, const gems_pack_opts *o, int which, size_t *len)
{
    text t;
    if (!o)
        o = &default_opts;
    memset(&t, 0, sizeof t);
    t.c = o->comment ? o->comment : ';';
    t_putc(&t, 0);              /* make sure there is a buffer */
    t.len = 0;
    switch (which) {
    case 'P': emit_patches(m, NULL, &t); break;
    case 'M': emit_envelopes(m, NULL, &t); break;
    case 'S': emit_sequences(m, o, NULL, &t, NULL); break;
    case 'I': emit_sequences(m, o, NULL, NULL, &t); break;
    case 'D': emit_samples(m, NULL, &t); break;
    default: free(t.p); return NULL;
    }
    if (t.oom) {
        free(t.p);
        return NULL;
    }
    if (len)
        *len = t.len;
    return t.p;
}

/* ------------------------------------------------------------------ */
/* Unpacking driver banks                                              */

static unsigned rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }

static int same(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen)
{
    return alen == blen && (alen == 0 || memcmp(a, b, alen) == 0);
}

/* Reads the length of a delay/duration run at p (same prefix bits). */
static size_t var_at(const uint8_t *p, size_t n, size_t pos, unsigned *v)
{
    size_t k = pos;
    unsigned kind = p[pos] & 0xC0, x = 0;
    while (k < n && (p[k] & 0xC0) == kind) {
        x = (x << 6) | (p[k] & 0x3F);
        k++;
    }
    *v = x & 0xFFFF;
    return k - pos;
}

static int op_len(const uint8_t *p, size_t n, size_t pos)
{
    unsigned c = p[pos], v;
    if (c >= 0x80)
        return (int)var_at(p, n, pos, &v);
    if (c < 0x60) return 1;
    switch (c) {
    case 0x60: case 0x63: case 0x65: case 0x6D: return 1;
    case 0x6C: case 0x6F: case 0x70: case 0x72: return 3;
    case 0x71: return 5;
    default:
        return c <= 0x72 ? 2 : -1;
    }
}

/* Turns one channel of driver bytes back into events, mirroring the
 * compiler.  Returns 0 if it meets something the compiler never makes. */
static int decompile(const uint8_t *p, size_t n, int ch, gems_sequence *s)
{
    size_t pos = 0;
    long targets[128];
    int ntarget = 0, k, events = 0, after = 0;   /* after: 1 loop start, 2 if */
    uint32_t t = 0;
    long del = -1, dur = -1;
    gems_op op;
    gems_event ev;

    /* Goto targets become labels 0, 1, 2... */
    while (pos < n) {
        int l = op_len(p, n, pos);
        if (l <= 0)
            return 0;
        if (p[pos] == 0x6F && pos + 3 <= n) {
            long target = (long)pos + 3 + (int16_t)rd16(p + pos + 1);
            for (k = 0; k < ntarget && targets[k] != target; k++)
                ;
            if (k == ntarget) {
                if (ntarget == 128)
                    return 0;
                targets[ntarget++] = target;
            }
        }
        if (p[pos] == 0x60)
            break;
        pos += (size_t)l;
    }

#define EMIT() do { op.time = t; op.channel = ch; \
        if (!gems_event_encode(&op, &ev) || !gems_seq_insert(s, s->count, &ev)) return 0; \
        events++; } while (0)
#define ADVANCE() do { if (del < 0) return 0; t += (uint32_t)del; } while (0)

    pos = 0;
    while (pos < n) {
        unsigned c = p[pos], v;
        memset(&op, 0, sizeof op);
        for (k = 0; k < ntarget; k++)
            if (targets[k] == (long)pos)
                break;
        if (k < ntarget) {                      /* a label: [delay] nop */
            if (c >= 0xC0) {
                pos += var_at(p, n, pos, &v);
                del = v;
            }
            if (pos >= n || p[pos] != 0x63)
                return 0;
            pos++;
            op.kind = GEMS_OP_LABEL;
            op.a = k;
            EMIT();
            ADVANCE();
            continue;
        }
        if (c >= 0xC0) { pos += var_at(p, n, pos, &v); del = v; continue; }
        if (c >= 0x80) { pos += var_at(p, n, pos, &v); dur = v; continue; }
        if (c == 0x60)
            return pos + 1 == n;
        if (c == 0x63) {
            pos++;
            if (after || (events == 0 && t == 0)) {
                after = 0;                      /* compiler's own nop */
            } else {
                op.kind = GEMS_OP_LABEL;        /* a label nothing jumps to */
                op.a = 127 - ntarget;
                if (op.a < 0)
                    return 0;
                EMIT();
            }
            ADVANCE();
            continue;
        }
        if (after == 1)
            return 0;                           /* loop start needs its nop */
        if (c < 0x60) {
            if (dur < 0)
                return 0;
            op.kind = GEMS_OP_NOTE;
            op.a = (int)c + 12;
            op.b = 64;
            op.dur = (unsigned)dur;
            pos++;
            EMIT();
            ADVANCE();
            continue;
        }
        if (op_len(p, n, pos) < 0 || pos + (size_t)op_len(p, n, pos) > n)
            return 0;
        switch (c) {
        case 0x61: op.kind = GEMS_OP_PROGRAM; op.a = p[pos + 1]; break;
        case 0x62: op.kind = GEMS_OP_MODULATOR; op.a = p[pos + 1]; break;
        case 0x64: op.kind = GEMS_OP_LOOP_START; op.a = p[pos + 1]; break;
        case 0x65: op.kind = GEMS_OP_LOOP_END; break;
        case 0x66: if (p[pos + 1] > 1) return 0; op.kind = GEMS_OP_ENV_RETRIGGER; op.a = p[pos + 1]; break;
        case 0x67: if (p[pos + 1] > 1) return 0; op.kind = GEMS_OP_SUSTAIN; op.a = p[pos + 1]; break;
        case 0x68: op.kind = GEMS_OP_TEMPO; op.a = p[pos + 1] + 40; break;
        case 0x69: {
            unsigned d2 = p[pos + 1];
            if (d2 & 0xE0) return 0;
            op.kind = GEMS_OP_MUTE; op.a = d2 & 15; op.b = !(d2 & 16);
            break;
        }
        case 0x6A: op.kind = GEMS_OP_PRIORITY; op.a = p[pos + 1]; break;
        case 0x6B: op.kind = GEMS_OP_START_SEQ; op.a = p[pos + 1]; break;
        case 0x6C: op.kind = GEMS_OP_PITCH_BEND; op.a = (int16_t)rd16(p + pos + 1); break;
        case 0x6D: op.kind = GEMS_OP_SFX_TEMPO; break;
        case 0x6E: op.kind = GEMS_OP_SAMPLE_RATE; op.a = p[pos + 1]; break;
        case 0x6F: {
            long target = (long)pos + 3 + (int16_t)rd16(p + pos + 1);
            for (k = 0; k < ntarget && targets[k] != target; k++)
                ;
            op.kind = GEMS_OP_GOTO; op.a = k;
            break;
        }
        case 0x70: op.kind = GEMS_OP_STORE; op.a = p[pos + 1]; op.b = p[pos + 2]; break;
        case 0x71:
            if (p[pos + 1] > 31 || p[pos + 2] > 7) return 0;
            op.kind = GEMS_OP_IF; op.a = p[pos + 1]; op.b = p[pos + 2]; op.c = p[pos + 3];
            break;
        case 0x72:
            if (p[pos + 1] == 5) { op.kind = GEMS_OP_VOLUME; op.a = (0x7F - p[pos + 2]) & 0xFF; }
            else { op.kind = GEMS_OP_SPECIAL; op.a = p[pos + 1]; op.b = p[pos + 2]; }
            break;
        default:
            return 0;
        }
        pos += (size_t)op_len(p, n, pos);
        EMIT();
        if (c == 0x64) { after = 1; continue; }     /* waits on its nop */
        if (c == 0x71) { after = 2; continue; }     /* the guarded op is next */
        ADVANCE();
    }
#undef EMIT
#undef ADVANCE
    return 0;                                       /* no end byte */
}

static int unpack_sequences(gems_model *m, const uint8_t *s, size_t slen)
{
    unsigned count, i, ch;
    int bad = 0;
    if (slen < 2)
        return slen == 0 ? 0 : -1;
    count = rd16(s) / 2;
    if (count > GEMS_SLOTS || (size_t)count * 2 > slen)
        return -1;
    for (i = 0; i < count; i++) {
        unsigned off = rd16(s + 2 * i), nch;
        gems_sequence *q = &m->seq[i];
        char nm[32];
        if (off >= slen)
            return -1;
        nch = s[off];
        if (nch > GEMS_MAX_CHANNELS || off + 1 + 2 * nch > slen)
            return -1;
        if (nch == 0 && i + 1 < count)
            continue;                               /* unused slot */
        snprintf(nm, sizeof nm, "Sequence #%u", i);
        gems_set_name(q->name, sizeof q->name, nm);
        for (ch = 0; ch < nch; ch++) {
            unsigned co = rd16(s + off + 1 + 2 * ch), end = co;
            if (co >= slen)
                return -1;
            /* the channel runs to its end byte; find it by walking ops */
            while (end < slen) {
                int l = op_len(s, slen, end);
                if (l <= 0) { end = (unsigned)slen; break; }
                if (s[end] == 0x60) { end++; break; }
                end += (unsigned)l;
            }
            q->raw[ch] = (uint8_t *)malloc(end - co ? end - co : 1);
            if (!q->raw[ch])
                return -1;
            memcpy(q->raw[ch], s + co, end - co);
            q->raw_len[ch] = end - co;
        }
        q->raw_channels = (int)nch;
        /* Try to express the channels as events; keep the bytes if not. */
        {
            gems_sequence trial;
            int ok = 1;
            memset(&trial, 0, sizeof trial);
            for (ch = 0; ch < nch && ok; ch++)
                ok = decompile(q->raw[ch], q->raw_len[ch], (int)ch, &trial);
            if (ok) {
                gems_seq_sort(&trial);
                for (ch = 0; ch < nch && ok; ch++) {
                    bytes b = { NULL, 0, 0, 0 };
                    compile_ch(trial.ev, trial.count, (int)ch, &b);
                    ok = !b.oom && same(b.p, b.len, q->raw[ch], q->raw_len[ch]);
                    free(b.p);
                }
                if (ok) {       /* and the channel count must come out the same */
                    bytes b = { NULL, 0, 0, 0 };
                    compile_ch(trial.ev, trial.count, (int)nch, &b);
                    ok = b.len == 0;
                    free(b.p);
                }
            }
            if (ok) {
                q->ev = trial.ev;
                q->count = trial.count;
                q->cap = trial.cap;
                if (q->count)
                    q->end.time = q->ev[q->count - 1].time;
                for (ch = 0; ch < nch; ch++) {
                    free(q->raw[ch]);
                    q->raw[ch] = NULL;
                    q->raw_len[ch] = 0;
                }
                q->raw_channels = 0;
            } else {
                free(trial.ev);
                bad = 1;
            }
        }
    }
    (void)bad;      /* raw channels still re-pack exactly */
    return 0;
}

static int unpack_patches(gems_model *m, const uint8_t *p, size_t plen)
{
    unsigned count, i;
    if (plen < 2)
        return plen == 0 ? 0 : -1;
    count = rd16(p) / 2;
    if (count > GEMS_SLOTS || (size_t)count * 2 > plen)
        return -1;
    for (i = 0; i < count; i++) {
        unsigned off = rd16(p + 2 * i);
        gems_patch *q = &m->patch[i];
        char nm[32];
        if (off >= plen)
            return -1;
        snprintf(nm, sizeof nm, "Patch #%u", i);
        switch (p[off]) {
        case GEMS_PATCH_FM:
            if (off + 1 + GEMS_FM_BYTES > plen) return -1;
            gems_patch_new(q, GEMS_PATCH_FM, nm);
            memcpy(q->data, p + off + 1, GEMS_FM_BYTES);
            break;
        case GEMS_PATCH_DIGITAL:
            gems_patch_new(q, GEMS_PATCH_DIGITAL, nm);
            break;
        case GEMS_PATCH_PSG_TONE:
        case GEMS_PATCH_PSG_NOISE:
            if (off + 1 + GEMS_PSG_BYTES > plen) return -1;
            gems_patch_new(q, p[off], nm);
            memcpy(q->data, p + off + 1, GEMS_PSG_BYTES);
            break;
        default:
            /* An unused slot; the last slot is always a used one, so an
             * unknown type there is kept as "unknown" (still emits 99). */
            if (i + 1 == count)
                gems_patch_new(q, 98, nm);
            break;
        }
    }
    return 0;
}

static int unpack_envelopes(gems_model *m, const uint8_t *e, size_t elen)
{
    unsigned count, i, k;
    if (elen < 2)
        return elen == 0 ? 0 : -1;
    count = rd16(e) / 2;
    if (count > GEMS_SLOTS || (size_t)count * 2 > elen)
        return -1;
    for (i = 0; i < count; i++) {
        unsigned off = rd16(e + 2 * i);
        gems_envelope *q = &m->env[i];
        char nm[32];
        if (off + 3 > elen)
            return -1;
        snprintf(nm, sizeof nm, "Modulator #%u", i);
        gems_envelope_new(q, nm);
        q->initial = (int16_t)rd16(e + off);
        off += 2;
        for (k = 0; off < elen && e[off] != 0; k++) {
            if (k == GEMS_ENV_SEGMENTS || off + 3 > elen)
                return -1;
            q->seg[k].len = e[off];
            q->seg[k].slope = (int16_t)rd16(e + off + 1);
            off += 3;
        }
    }
    return 0;
}

static int unpack_samples(gems_model *m, const uint8_t *d, size_t dlen)
{
    unsigned long first = (unsigned long)dlen;
    unsigned i, count;
    /* The table runs up to the first sample's data. */
    for (i = 0; (size_t)(i + 1) * 12 <= dlen && (unsigned long)(i + 1) * 12 <= first; i++) {
        const uint8_t *q = d + 12 * i;
        int k, zero = 1;
        for (k = 0; k < 12; k++)
            if (q[k]) zero = 0;
        if (!zero) {
            unsigned long o = q[1] | ((unsigned long)q[2] << 8) | ((unsigned long)q[3] << 16);
            if (o < first)
                first = o;
        }
    }
    if (first % 12 || first > dlen)
        return dlen == 0 ? 0 : -1;
    count = (unsigned)(first / 12);
    if (count > GEMS_SLOTS)
        return -1;
    for (i = 0; i < count; i++) {
        const uint8_t *q = d + 12 * i;
        gems_sample *s = &m->sample[i];
        unsigned long o = q[1] | ((unsigned long)q[2] << 8) | ((unsigned long)q[3] << 16);
        unsigned fl = q[0] >> 4, a = rd16(q + 6), b = rd16(q + 8), c = rd16(q + 10);
        unsigned long datalen, flen, k;
        int zero = 1;
        char nm[32];
        for (k = 0; k < 12; k++)
            if (q[k]) zero = 0;
        if (zero)
            continue;
        snprintf(nm, sizeof nm, "Sample #%u", i);
        gems_set_name(s->name, sizeof s->name, nm);
        snprintf(nm, sizeof nm, "SAMP%u.RAW", i);
        gems_set_name(s->file, sizeof s->file, nm);
        s->rate = q[0] & 15;
        s->flags = (uint16_t)fl;
        if (fl & GEMS_SAMPLE_LOOPED) {
            flen = (unsigned long)a + c;            /* loop end + 1 + after */
            s->loop_end = (uint16_t)(a - 1);
            s->loop_start = (uint16_t)(s->loop_end - b + 1);
        } else {
            flen = (fl & GEMS_SAMPLE_PACKED) ? 2UL * a : a;
        }
        datalen = (fl & GEMS_SAMPLE_PACKED) ? flen >> 1 : flen;
        if (o + datalen > dlen || flen > 0xFFFF)
            return -1;
        s->file_len = (uint16_t)flen;
        s->data_len = (size_t)flen;
        s->data = (uint8_t *)malloc(flen ? flen : 1);
        if (!s->data)
            return -1;
        {
            uint8_t sg = (fl & GEMS_SAMPLE_SIGNED) ? 0x80 : 0;
            for (k = 0; k < datalen; k++) {
                uint8_t v = d[o + k];
                if (fl & GEMS_SAMPLE_PACKED) {
                    s->data[2 * k] = (uint8_t)(((v & 0x0F) << 4) - sg);
                    s->data[2 * k + 1] = (uint8_t)((v & 0xF0) - sg);
                } else {
                    s->data[k] = (uint8_t)(v - sg);
                }
            }
            if ((fl & GEMS_SAMPLE_PACKED) && (flen & 1))
                s->data[flen - 1] = 0;
        }
    }
    return 0;
}

int gems_unpack(gems_model *m,
                const uint8_t *p, size_t plen, const uint8_t *e, size_t elen,
                const uint8_t *s, size_t slen, const uint8_t *d, size_t dlen)
{
    gems_packed pk;
    int r = 0, i;
    for (i = 0; i < GEMS_SLOTS; i++) {
        gems_patch_clear(m, i);
        gems_env_clear(m, i);
        gems_seq_free_slot(m, i);
        gems_sample_clear(m, i);
    }
    if (unpack_patches(m, p, plen) < 0) return -1;
    if (unpack_envelopes(m, e, elen) < 0) return -2;
    if (unpack_sequences(m, s, slen) < 0) return -3;
    if (unpack_samples(m, d, dlen) < 0) return -4;
    if (gems_pack(m, NULL, &pk) < 0)
        return -5;
    if (!same(pk.patches, pk.patches_len, p, plen))     r |= 1;
    if (!same(pk.envelopes, pk.envelopes_len, e, elen)) r |= 2;
    if (!same(pk.sequences, pk.sequences_len, s, slen)) r |= 4;
    if (!same(pk.samples, pk.samples_len, d, dlen))     r |= 8;
    gems_packed_free(&pk);
    return r;
}
