/*
 * gemssmf.c - Standard MIDI Files to and from GEMS sequences.  See gemssmf.h.
 */
#include "gemssmf.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Output buffer                                                       */

typedef struct obuf { uint8_t *p; size_t len, cap; int oom; } obuf;

static void put(obuf *b, int v)
{
    if (b->oom)
        return;
    if (b->len == b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 1024;
        uint8_t *np = (uint8_t *)realloc(b->p, nc);
        if (!np) { b->oom = 1; return; }
        b->p = np;
        b->cap = nc;
    }
    b->p[b->len++] = (uint8_t)v;
}

static void put_be(obuf *b, uint32_t v, int n)
{
    while (n--)
        put(b, (int)((v >> (8 * n)) & 0xFF));
}

static void put_vlq(obuf *b, uint32_t v)
{
    uint8_t tmp[5];
    int n = 0;
    tmp[n++] = (uint8_t)(v & 0x7F);
    while ((v >>= 7) != 0)
        tmp[n++] = (uint8_t)(0x80 | (v & 0x7F));
    while (n--)
        put(b, tmp[n]);
}

/* ------------------------------------------------------------------ */
/* Our sequencer-specific meta events: FF 7F len 7D 'G' 'E' 'M' 'S' kind ... */

static const uint8_t kTag[5] = { 0x7D, 'G', 'E', 'M', 'S' };

enum {
    K_HEADER = 'H',     /* version byte: the file was written here */
    K_DUR    = 'D',     /* lo hi: duration field of the next channel event in this track */
    K_RECORD = 'R',     /* 10 bytes: an event record with no MIDI form, as stored */
    K_END    = 'X'      /* 10 bytes: the end record as stored */
};

static void rec_put(uint8_t *r, const gems_event *e)
{
    r[0] = (uint8_t)e->time; r[1] = (uint8_t)(e->time >> 8);
    r[2] = (uint8_t)(e->time >> 16); r[3] = (uint8_t)(e->time >> 24);
    r[4] = e->channel; r[5] = e->status; r[6] = e->d1; r[7] = e->d2;
    r[8] = (uint8_t)e->dur; r[9] = (uint8_t)(e->dur >> 8);
}

static void rec_get(gems_event *e, const uint8_t *r)
{
    e->time = r[0] | (r[1] << 8) | ((uint32_t)r[2] << 16) | ((uint32_t)r[3] << 24);
    e->channel = r[4]; e->status = r[5]; e->d1 = r[6]; e->d2 = r[7];
    e->dur = (uint16_t)(r[8] | (r[9] << 8));
}

/* ------------------------------------------------------------------ */
/* Import                                                              */

typedef struct rawev {
    uint32_t tick;
    int      track;
    uint32_t idx;
    uint8_t  status, d1, d2;            /* status 0xFF: meta, d1 = its type; 0xF0: sysex */
    const uint8_t *data;
    uint32_t dlen;
} rawev;

typedef struct rawlist { rawev *v; size_t n, cap; } rawlist;

static int raw_add(rawlist *l, const rawev *e)
{
    if (l->n == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 256;
        rawev *np = (rawev *)realloc(l->v, nc * sizeof *np);
        if (!np) return 0;
        l->v = np;
        l->cap = nc;
    }
    l->v[l->n++] = *e;
    return 1;
}

static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static unsigned be16(const uint8_t *p) { return (unsigned)(p[0] << 8) | p[1]; }

static int read_vlq(const uint8_t *p, size_t end, size_t *pos, uint32_t *v)
{
    int i;
    *v = 0;
    for (i = 0; i < 4; i++) {
        if (*pos >= end) return 0;
        *v = (*v << 7) | (p[*pos] & 0x7F);
        if (!(p[(*pos)++] & 0x80)) return 1;
    }
    return 0;
}

/* Parses one MTrk body into `l`.  Returns 0 if damaged. */
static int parse_track(const uint8_t *p, size_t len, int track, rawlist *l, uint32_t *eot)
{
    size_t pos = 0;
    uint32_t tick = 0, idx = 0;
    int running = 0;
    while (pos < len) {
        uint32_t delta;
        rawev e;
        int st;
        if (!read_vlq(p, len, &pos, &delta)) return 0;
        tick += delta;
        if (pos >= len) return 0;
        memset(&e, 0, sizeof e);
        e.tick = tick;
        e.track = track;
        e.idx = idx++;
        st = p[pos];
        if (st & 0x80) {
            pos++;
        } else {
            if (!running) return 0;
            st = running;
        }
        if (st == 0xFF) {
            uint32_t n;
            running = 0;
            if (pos >= len) return 0;
            e.status = 0xFF;
            e.d1 = p[pos++];
            if (!read_vlq(p, len, &pos, &n) || n > len - pos) return 0;
            e.data = p + pos;
            e.dlen = n;
            pos += n;
            if (e.d1 == 0x2F) { *eot = tick; break; }
        } else if (st == 0xF0 || st == 0xF7) {
            uint32_t n;
            running = 0;
            e.status = 0xF0;
            if (!read_vlq(p, len, &pos, &n) || n > len - pos) return 0;
            e.data = p + pos;
            e.dlen = n;
            pos += n;
        } else {
            int nd = (st & 0xF0) == 0xC0 || (st & 0xF0) == 0xD0 ? 1 : 2;
            running = st;
            if (pos + (size_t)nd > len) return 0;
            e.status = (uint8_t)st;
            e.d1 = p[pos++] & 0x7F;
            if (nd == 2) e.d2 = p[pos++] & 0x7F;
        }
        if (!raw_add(l, &e)) return -1;
        if (tick > *eot) *eot = tick;
    }
    return 1;
}

static int raw_cmp(const void *a, const void *b)
{
    const rawev *x = (const rawev *)a, *y = (const rawev *)b;
    if (x->tick != y->tick) return x->tick < y->tick ? -1 : 1;
    if (x->track != y->track) return x->track < y->track ? -1 : 1;
    return x->idx < y->idx ? -1 : x->idx > y->idx ? 1 : 0;
}

static const uint8_t kKeptCC[] = { 7, 16, 18, 19, 64, 68, 70, 71, 72, 73, 75, 76, 80, 81, 82, 83, 84 };

static int kept_cc(int n)
{
    size_t i;
    for (i = 0; i < sizeof kKeptCC; i++)
        if (kKeptCC[i] == n) return 1;
    return 0;
}

static int is_ours(const rawev *e, int kind)
{
    return e->status == 0xFF && e->d1 == 0x7F && e->dlen >= 6 && !memcmp(e->data, kTag, 5) && e->data[5] == kind;
}

/* Does this channel event become a GEMS event? */
static int makes_event(const rawev *e)
{
    switch (e->status & 0xF0) {
    case 0x90: return e->d2 != 0;
    case 0xC0: case 0xE0: return 1;
    case 0xB0: return kept_cc(e->d1);
    default: return 0;
    }
}

typedef struct opennote { int ch, note; size_t ev; uint32_t tick; } opennote;

int gems_smf_import(const uint8_t *buf, size_t len, unsigned flags, gems_sequence *out, gems_smf_info *info)
{
    gems_smf_info dummy;
    rawlist l = { NULL, 0, 0 };
    size_t pos, i;
    int format, ntrk, division, t = 0, r = GEMS_SMF_OK, ch;
    uint32_t eot0 = 0;
    int *pend = NULL;               /* per track: pending duration field, -1 none */
    opennote *open = NULL;
    size_t nopen = 0, capopen = 0;
    int have_end = 0;
    gems_event endrec;

    if (!info) info = &dummy;
    memset(info, 0, sizeof *info);
    for (ch = 0; ch < 16; ch++) info->channel_map[ch] = -1;
    memset(&endrec, 0, sizeof endrec);

    if (len < 14 || memcmp(buf, "MThd", 4) || be32(buf + 4) < 6 || be32(buf + 4) > len - 8)
        return GEMS_SMF_BAD;
    format = (int)be16(buf + 8);
    ntrk = (int)be16(buf + 10);
    division = (int)be16(buf + 12);
    info->format = format;
    info->tracks = ntrk;
    info->division = division;
    if (division & 0x8000) return GEMS_SMF_SMPTE;
    if (division == 0) return GEMS_SMF_BAD;
    if (format == 2) return GEMS_SMF_FORMAT2;
    if (format > 2) return GEMS_SMF_BAD;

    pos = 8 + be32(buf + 4);
    while (pos + 8 <= len && t < ntrk) {
        uint32_t n = be32(buf + pos + 4), eot = 0;
        if (n > len - pos - 8) { r = GEMS_SMF_BAD; break; }
        if (!memcmp(buf + pos, "MTrk", 4)) {
            int ok = parse_track(buf + pos + 8, n, t, &l, &eot);
            if (ok < 0) { r = GEMS_SMF_MEMORY; break; }
            if (!ok) { r = GEMS_SMF_BAD; break; }
            if (t == 0) eot0 = eot;
            t++;
        }
        pos += 8 + n;
    }
    if (r == GEMS_SMF_OK && t == 0) r = GEMS_SMF_BAD;
    if (r != GEMS_SMF_OK) { free(l.v); return r; }
    info->tracks = t;
    if (l.n) qsort(l.v, l.n, sizeof *l.v, raw_cmp);

    for (i = 0; i < l.n; i++)
        if (is_ours(&l.v[i], K_HEADER)) info->gems_file = 1;

    /* channel numbering */
    if (info->gems_file || !(flags & GEMS_SMF_COMPACT)) {
        for (i = 0; i < l.n; i++)
            if (l.v[i].status < 0xF0 && makes_event(&l.v[i]))
                info->channel_map[l.v[i].status & 15] = l.v[i].status & 15;
    } else {
        int used[16] = { 0 }, next = 0;
        for (i = 0; i < l.n; i++)
            if (l.v[i].status < 0xF0 && makes_event(&l.v[i]))
                used[l.v[i].status & 15] = 1;
        for (ch = 0; ch < 16; ch++)
            if (used[ch]) info->channel_map[ch] = next++;
    }

    pend = (int *)malloc(sizeof(int) * (size_t)(t + 1));
    if (!pend) { free(l.v); return GEMS_SMF_MEMORY; }
    for (ch = 0; ch <= t; ch++) pend[ch] = -1;

#define T24(tk) ((uint32_t)(((uint64_t)(tk) * 24 + (uint64_t)division / 2) / (uint64_t)division))
    for (i = 0; i < l.n && r == GEMS_SMF_OK; i++) {
        const rawev *e = &l.v[i];
        gems_event ev;
        uint32_t time = T24(e->tick);
        int kind = e->status & 0xF0, gch;
        memset(&ev, 0, sizeof ev);

        if (e->status == 0xFF) {
            if (e->d1 == 0x7F && e->dlen >= 6 && !memcmp(e->data, kTag, 5)) {
                int k = e->data[5];
                if (k == K_DUR && e->dlen >= 8) pend[e->track] = e->data[6] | (e->data[7] << 8);
                else if (k == K_RECORD && e->dlen >= 16) {
                    rec_get(&ev, e->data + 6);
                    if (ev.status == 0) { /* not an event: ignore */ }
                    else if (!gems_seq_insert(out, out->count, &ev)) r = GEMS_SMF_MEMORY;
                } else if (k == K_END && e->dlen >= 16) {
                    rec_get(&endrec, e->data + 6);
                    have_end = 1;
                }
            } else if (e->d1 == 0x51 && e->dlen >= 3 && !info->gems_file) {
                uint32_t us = ((uint32_t)e->data[0] << 16) | (e->data[1] << 8) | e->data[2];
                int bpm = us ? (int)((60000000.0 / us) + 0.5) : 120;
                if (bpm < 40 || bpm > 167) { info->clamped_tempos++; bpm = bpm < 40 ? 40 : 167; }
                ev.time = time; ev.channel = 0; ev.status = 0xB0; ev.d1 = 16; ev.d2 = (uint8_t)(bpm - 40);
                if (!gems_seq_insert(out, out->count, &ev)) r = GEMS_SMF_MEMORY;
                info->tempos++;
            } else if (e->d1 != 0x2F && e->d1 != 0x51 && !(e->d1 >= 1 && e->d1 <= 9) && e->d1 != 0x58 && e->d1 != 0x59 && e->d1 != 0x7F) {
                info->dropped_other++;
            }
            continue;
        }
        if (e->status == 0xF0) { info->dropped_other++; continue; }

        if (((uint64_t)e->tick * 24) % (uint64_t)division) info->rounded++;
        gch = info->channel_map[e->status & 15];
        if (kind == 0x80 || (kind == 0x90 && e->d2 == 0)) {
            size_t k;
            for (k = 0; k < nopen; k++)
                if (open[k].ch == (e->status & 15) && open[k].note == e->d1) break;
            if (k == nopen) { info->unmatched_offs++; continue; }
            {
                gems_event *n = &out->ev[open[k].ev];
                uint32_t d = time > n->time ? time - n->time : 0;
                if (d == 0 && e->tick > open[k].tick && !info->gems_file) d = 1;
                n->dur = (uint16_t)(d > 0xFFFF ? 0xFFFF : d);
                if (n->time + n->dur > info->length) info->length = n->time + n->dur;
            }
            memmove(open + k, open + k + 1, (nopen - k - 1) * sizeof *open);
            nopen--;
            continue;
        }
        if (!makes_event(e) || gch < 0) {
            if (kind == 0xB0) info->dropped_controllers++;
            else info->dropped_other++;
            continue;
        }
        ev.time = time;
        ev.channel = (uint8_t)gch;
        ev.status = (uint8_t)kind;
        ev.d1 = e->d1;
        ev.d2 = kind == 0xC0 ? 0 : e->d2;
        if (pend[e->track] >= 0 && kind != 0x90) { ev.dur = (uint16_t)pend[e->track]; }
        pend[e->track] = -1;
        if (!gems_seq_insert(out, out->count, &ev)) { r = GEMS_SMF_MEMORY; break; }
        if (time > info->length) info->length = time;
        switch (kind) {
        case 0x90:
            if (nopen == capopen) {
                size_t nc = capopen ? capopen * 2 : 64;
                opennote *np = (opennote *)realloc(open, nc * sizeof *np);
                if (!np) { r = GEMS_SMF_MEMORY; break; }
                open = np;
                capopen = nc;
            }
            open[nopen].ch = e->status & 15;
            open[nopen].note = e->d1;
            open[nopen].ev = out->count - 1;
            open[nopen].tick = e->tick;
            nopen++;
            info->notes++;
            break;
        case 0xC0: info->programs++; break;
        case 0xE0: info->bends++; break;
        default:   info->controllers++; if (e->d1 == 16) info->tempos++; break;
        }
    }
    /* notes never released end at the last event */
    if (r == GEMS_SMF_OK) {
        uint32_t last = T24(eot0);
        for (i = 0; i < l.n; i++) if (T24(l.v[i].tick) > last) last = T24(l.v[i].tick);
        for (i = 0; i < nopen; i++) {
            gems_event *n = &out->ev[open[i].ev];
            uint32_t d = last > n->time ? last - n->time : 1;
            n->dur = (uint16_t)(d > 0xFFFF ? 0xFFFF : d);
            if (n->time + n->dur > info->length) info->length = n->time + n->dur;
        }
        info->open_notes = (int)nopen;
    }
#undef T24
    free(open);
    free(pend);
    free(l.v);
    if (r != GEMS_SMF_OK) return r;

    /* Records from our meta events carry their own time; keep the list in time order. */
    gems_seq_sort(out);

    /* Another program's file: at one time on one channel, program changes and
     * controllers go before the notes (the compiler takes them in list order). */
    if (!info->gems_file && out->count) {
        gems_event *tmp = (gems_event *)malloc(out->count * sizeof *tmp);
        size_t a = 0, b, k, o = 0;
        if (!tmp) return GEMS_SMF_MEMORY;
        while (a < out->count) {
            b = a;
            while (b < out->count && out->ev[b].time == out->ev[a].time) b++;
            for (k = a; k < b; k++) if (out->ev[k].status != 0x90) tmp[o++] = out->ev[k];
            for (k = a; k < b; k++) if (out->ev[k].status == 0x90) tmp[o++] = out->ev[k];
            a = b;
        }
        memcpy(out->ev, tmp, out->count * sizeof *tmp);
        free(tmp);
    }

    for (ch = 0; ch < 16; ch++)
        if (info->channel_map[ch] >= 0 && info->channel_map[ch] + 1 > info->channels)
            info->channels = info->channel_map[ch] + 1;
    if (have_end) {
        out->end = endrec;
        out->end.status = 0;
    } else {
        memset(&out->end, 0, sizeof out->end);
        out->end.time = info->length;
    }
    return GEMS_SMF_OK;
}

/* ------------------------------------------------------------------ */
/* Export                                                              */

typedef struct xev {
    uint32_t tick;
    int      cls;           /* 0: note off of a sounding note, 1: everything else */
    double   order;
    uint8_t  bytes[48];
    int      n;
} xev;

typedef struct xlist { xev *v; size_t n, cap; int oom; } xlist;

static xev *x_add(xlist *l, uint32_t tick, int cls, double order)
{
    xev *e;
    if (l->n == l->cap) {
        size_t nc = l->cap ? l->cap * 2 : 256;
        xev *np = (xev *)realloc(l->v, nc * sizeof *np);
        if (!np) { l->oom = 1; return NULL; }
        l->v = np;
        l->cap = nc;
    }
    e = &l->v[l->n++];
    memset(e, 0, sizeof *e);
    e->tick = tick;
    e->cls = cls;
    e->order = order;
    return e;
}

static int x_cmp(const void *a, const void *b)
{
    const xev *x = (const xev *)a, *y = (const xev *)b;
    if (x->tick != y->tick) return x->tick < y->tick ? -1 : 1;
    if (x->cls != y->cls) return x->cls < y->cls ? -1 : 1;
    return x->order < y->order ? -1 : x->order > y->order ? 1 : 0;
}

static void meta_ours(xev *e, int kind, const uint8_t *data, int n)
{
    int i;
    e->bytes[e->n++] = 0xFF;
    e->bytes[e->n++] = 0x7F;
    e->bytes[e->n++] = (uint8_t)(6 + n);
    for (i = 0; i < 5; i++) e->bytes[e->n++] = kTag[i];
    e->bytes[e->n++] = (uint8_t)kind;
    for (i = 0; i < n; i++) e->bytes[e->n++] = data[i];
}

static void write_track(obuf *o, xlist *l, uint32_t end_tick)
{
    size_t i, start;
    uint32_t last = 0;
    if (l->n) qsort(l->v, l->n, sizeof *l->v, x_cmp);
    put(o, 'M'); put(o, 'T'); put(o, 'r'); put(o, 'k');
    start = o->len;
    put_be(o, 0, 4);
    for (i = 0; i < l->n; i++) {
        int k;
        put_vlq(o, l->v[i].tick - last);
        last = l->v[i].tick;
        for (k = 0; k < l->v[i].n; k++) put(o, l->v[i].bytes[k]);
    }
    put_vlq(o, end_tick > last ? end_tick - last : 0);
    put(o, 0xFF); put(o, 0x2F); put(o, 0x00);
    if (!o->oom) {
        uint32_t n = (uint32_t)(o->len - start - 4);
        o->p[start] = (uint8_t)(n >> 24); o->p[start + 1] = (uint8_t)(n >> 16);
        o->p[start + 2] = (uint8_t)(n >> 8); o->p[start + 3] = (uint8_t)n;
    }
}

/* Has a plain MIDI form (data bytes 0-127, a status MIDI knows). */
static int midi_form(const gems_event *e)
{
    switch (e->status) {
    case 0x90: return e->d2 != 0 && e->d1 < 128 && e->d2 < 128;
    case 0xB0: case 0xE0: return e->d1 < 128 && e->d2 < 128;
    case 0xC0: return e->d1 < 128;
    default: return 0;
    }
}

#define PPQ 96
#define TK(t) ((uint32_t)(t) * (PPQ / 24))

uint8_t *gems_smf_export(const gems_sequence *s, size_t *len)
{
    obuf o = { NULL, 0, 0, 0 };
    xlist cond = { NULL, 0, 0, 0 }, tr = { NULL, 0, 0, 0 };
    unsigned used = 0;
    int ch, ntracks = 1, tempo0 = 0;
    size_t i;
    uint32_t end_tick = TK(s->end.time);
    uint8_t rec[10];

    for (i = 0; i < s->count; i++) {
        const gems_event *e = &s->ev[i];
        uint32_t t = TK(e->time) + (e->status == 0x90 && midi_form(e) ? TK(e->dur) : 0);
        if (t > end_tick) end_tick = t;
        if (e->channel < 16) used |= 1u << e->channel;
        if (e->status == 0xB0 && e->d1 == 16 && e->time == 0) tempo0 = 1;
    }
    for (ch = 0; ch < 16; ch++) if (used & (1u << ch)) ntracks++;

    put(&o, 'M'); put(&o, 'T'); put(&o, 'h'); put(&o, 'd');
    put_be(&o, 6, 4);
    put_be(&o, 1, 2);
    put_be(&o, (uint32_t)ntracks, 2);
    put_be(&o, PPQ, 2);

    /* conductor: our header, the name, 4/4, tempo map, the end record */
    {
        xev *e;
        uint8_t v = 1;
        size_t n = strnlen(s->name, GEMS_SEQ_NAME_LEN), k;
        if ((e = x_add(&cond, 0, 1, -3))) meta_ours(e, K_HEADER, &v, 1);
        if ((e = x_add(&cond, 0, 1, -2))) {
            e->bytes[e->n++] = 0xFF; e->bytes[e->n++] = 0x03; e->bytes[e->n++] = (uint8_t)n;
            for (k = 0; k < n && e->n < (int)sizeof e->bytes; k++) e->bytes[e->n++] = (uint8_t)s->name[k];
        }
        if ((e = x_add(&cond, 0, 1, -1))) {
            static const uint8_t ts[] = { 0xFF, 0x58, 4, 4, 2, 24, 8 };
            memcpy(e->bytes, ts, sizeof ts); e->n = (int)sizeof ts;
        }
        rec_put(rec, &s->end);
        if ((e = x_add(&cond, 0, 1, -0.5))) meta_ours(e, K_END, rec, 10);
        if (!tempo0 && (e = x_add(&cond, 0, 1, -0.25))) {
            static const uint8_t t120[] = { 0xFF, 0x51, 3, 0x07, 0xA1, 0x20 };
            memcpy(e->bytes, t120, sizeof t120); e->n = (int)sizeof t120;
        }
        for (i = 0; i < s->count; i++) {
            const gems_event *g = &s->ev[i];
            if (g->status == 0xB0 && g->d1 == 16 && g->d2 < 128 && (e = x_add(&cond, TK(g->time), 1, (double)i))) {
                uint32_t us = (uint32_t)(60000000.0 / (g->d2 + 40) + 0.5);
                e->bytes[e->n++] = 0xFF; e->bytes[e->n++] = 0x51; e->bytes[e->n++] = 3;
                e->bytes[e->n++] = (uint8_t)(us >> 16); e->bytes[e->n++] = (uint8_t)(us >> 8); e->bytes[e->n++] = (uint8_t)us;
            }
            if (g->channel >= 16 && (e = x_add(&cond, TK(g->time), 1, (double)i))) {
                rec_put(rec, g);
                meta_ours(e, K_RECORD, rec, 10);
            }
        }
        write_track(&o, &cond, end_tick);
    }

    for (ch = 0; ch < 16; ch++) {
        xev *e;
        if (!(used & (1u << ch))) continue;
        tr.n = 0;
        if ((e = x_add(&tr, 0, 1, -1))) {
            char nm[16];
            int k, n;
            nm[0] = 'C'; nm[1] = 'h'; nm[2] = 'a'; nm[3] = 'n'; nm[4] = 'n'; nm[5] = 'e'; nm[6] = 'l'; nm[7] = ' ';
            n = 8;
            if (ch >= 10) nm[n++] = (char)('0' + ch / 10);
            nm[n++] = (char)('0' + ch % 10);
            e->bytes[e->n++] = 0xFF; e->bytes[e->n++] = 0x03; e->bytes[e->n++] = (uint8_t)n;
            for (k = 0; k < n; k++) e->bytes[e->n++] = (uint8_t)nm[k];
        }
        for (i = 0; i < s->count; i++) {
            const gems_event *g = &s->ev[i];
            uint32_t t = TK(g->time);
            if (g->channel != ch) continue;
            if (!midi_form(g)) {
                if ((e = x_add(&tr, t, 1, (double)i))) { rec_put(rec, g); meta_ours(e, K_RECORD, rec, 10); }
                continue;
            }
            if (!(e = x_add(&tr, t, 1, (double)i))) break;
            if (g->status != 0x90 && g->dur) {
                uint8_t d[2] = { (uint8_t)g->dur, (uint8_t)(g->dur >> 8) };
                meta_ours(e, K_DUR, d, 2);
                e->bytes[e->n++] = 0;               /* delta 0 before the event itself */
            }
            e->bytes[e->n++] = (uint8_t)(g->status | ch);
            e->bytes[e->n++] = g->d1;
            if (g->status != 0xC0) e->bytes[e->n++] = g->d2;
            if (g->status == 0x90) {
                xev *off = g->dur ? x_add(&tr, t + TK(g->dur), 0, (double)i) : x_add(&tr, t, 1, i + 0.5);
                if (off) { off->bytes[0] = (uint8_t)(0x80 | ch); off->bytes[1] = g->d1; off->bytes[2] = 0; off->n = 3; }
            }
        }
        write_track(&o, &tr, end_tick);
    }
    free(cond.v);
    free(tr.v);
    if (o.oom || cond.oom || tr.oom) { free(o.p); return NULL; }
    *len = o.len;
    return o.p;
}

const char *gems_smf_error(int code)
{
    switch (code) {
    case GEMS_SMF_OK:       return "ok";
    case GEMS_SMF_BAD:      return "not a Standard MIDI File, or a damaged one";
    case GEMS_SMF_SMPTE:    return "the file counts time in SMPTE frames, which is not supported (only beats)";
    case GEMS_SMF_FORMAT2:  return "format 2 files (independent patterns) are not supported";
    case GEMS_SMF_MEMORY:   return "out of memory";
    case GEMS_SMF_CHANNELS: return "too many channels";
    default:                return "unknown error";
    }
}
