/* gemsfile.c - see gemsfile.h and docs/FORMATS.md. */
#include "gemsfile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PATCH_REC  80
#define ENV_REC   112
#define SEQ_REC    24
#define SAMP_REC   58
#define EV_REC     10

static unsigned rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static void wr16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint32_t rd32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

uint8_t *gems_read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf = NULL;
    size_t cap = 0, n = 0, got;
    if (!f)
        return NULL;
    for (;;) {
        if (n == cap) {
            uint8_t *nb;
            cap = cap ? cap * 2 : 65536;
            nb = (uint8_t *)realloc(buf, cap);
            if (!nb) { free(buf); fclose(f); return NULL; }
            buf = nb;
        }
        got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (got == 0)
            break;
    }
    if (ferror(f)) { free(buf); fclose(f); return NULL; }
    fclose(f);
    *len = n;
    return buf;
}

int gems_write_file(const char *path, const void *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    int ok;
    if (!f)
        return GEMS_FILE_OPEN;
    ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0)
        ok = 0;
    return ok ? GEMS_FILE_OK : GEMS_FILE_READ;
}

static void join(char *out, size_t cap, const char *dir, const char *name)
{
    size_t n = strlen(dir);
    if (n && (dir[n - 1] == '/' || dir[n - 1] == '\\'))
        snprintf(out, cap, "%s%s", dir, name);
    else
        snprintf(out, cap, "%s/%s", dir, name);
}

/* ------------------------------------------------------------------ */
/* Banks                                                               */

int gems_read_patch_bank(gems_model *m, const uint8_t *b, size_t len)
{
    int i;
    if (len != GEMS_PATCH_BNK_SIZE)
        return GEMS_FILE_FORMAT;
    memcpy(m->patch_header, b, GEMS_BANK_HEADER);
    for (i = 0; i < GEMS_SLOTS; i++) {
        const uint8_t *r = b + GEMS_BANK_HEADER + PATCH_REC * i;
        gems_patch *p = &m->patch[i];
        p->type = (int16_t)rd16(r);
        memcpy(p->name, r + 2, GEMS_PATCH_NAME_LEN);
        memcpy(p->data, r + 30, GEMS_PATCH_DATA_LEN);
    }
    memcpy(m->patch_trailer, b + len - GEMS_BANK_TRAILER, GEMS_BANK_TRAILER);
    return GEMS_FILE_OK;
}

void gems_write_patch_bank(const gems_model *m, uint8_t *b)
{
    int i;
    memcpy(b, m->patch_header, GEMS_BANK_HEADER);
    for (i = 0; i < GEMS_SLOTS; i++) {
        uint8_t *r = b + GEMS_BANK_HEADER + PATCH_REC * i;
        const gems_patch *p = &m->patch[i];
        wr16(r, (uint16_t)p->type);
        memcpy(r + 2, p->name, GEMS_PATCH_NAME_LEN);
        memcpy(r + 30, p->data, GEMS_PATCH_DATA_LEN);
    }
    memcpy(b + GEMS_PATCH_BNK_SIZE - GEMS_BANK_TRAILER, m->patch_trailer, GEMS_BANK_TRAILER);
}

int gems_read_env_bank(gems_model *m, const uint8_t *b, size_t len)
{
    int i, k;
    if (len != GEMS_ENV_BNK_SIZE)
        return GEMS_FILE_FORMAT;
    memcpy(m->env_header, b, GEMS_BANK_HEADER);
    for (i = 0; i < GEMS_SLOTS; i++) {
        const uint8_t *r = b + GEMS_BANK_HEADER + ENV_REC * i;
        gems_envelope *e = &m->env[i];
        e->type = (int16_t)rd16(r);
        memcpy(e->name, r + 2, GEMS_ENV_NAME_LEN);
        e->initial = (int16_t)rd16(r + 30);
        for (k = 0; k < GEMS_ENV_SEGMENTS; k++) {
            e->seg[k].len = (uint16_t)rd16(r + 32 + 4 * k);
            e->seg[k].slope = (int16_t)rd16(r + 34 + 4 * k);
        }
    }
    return GEMS_FILE_OK;
}

void gems_write_env_bank(const gems_model *m, uint8_t *b)
{
    int i, k;
    memcpy(b, m->env_header, GEMS_BANK_HEADER);
    for (i = 0; i < GEMS_SLOTS; i++) {
        uint8_t *r = b + GEMS_BANK_HEADER + ENV_REC * i;
        const gems_envelope *e = &m->env[i];
        wr16(r, (uint16_t)e->type);
        memcpy(r + 2, e->name, GEMS_ENV_NAME_LEN);
        wr16(r + 30, (uint16_t)e->initial);
        for (k = 0; k < GEMS_ENV_SEGMENTS; k++) {
            wr16(r + 32 + 4 * k, e->seg[k].len);
            wr16(r + 34 + 4 * k, (uint16_t)e->seg[k].slope);
        }
    }
}

int gems_read_seq_bank(gems_model *m, const uint8_t *b, size_t len)
{
    int i;
    if (len != GEMS_SEQ_BNK_SIZE)
        return GEMS_FILE_FORMAT;
    memcpy(m->seq_header, b, GEMS_BANK_HEADER);
    for (i = 0; i < GEMS_SLOTS; i++)
        memcpy(m->seq[i].name, b + GEMS_BANK_HEADER + SEQ_REC * i, GEMS_SEQ_NAME_LEN);
    memcpy(m->seq_trailer, b + len - GEMS_BANK_TRAILER, GEMS_BANK_TRAILER);
    return GEMS_FILE_OK;
}

void gems_write_seq_bank(const gems_model *m, uint8_t *b)
{
    int i;
    memcpy(b, m->seq_header, GEMS_BANK_HEADER);
    for (i = 0; i < GEMS_SLOTS; i++)
        memcpy(b + GEMS_BANK_HEADER + SEQ_REC * i, m->seq[i].name, GEMS_SEQ_NAME_LEN);
    memcpy(b + GEMS_SEQ_BNK_SIZE - GEMS_BANK_TRAILER, m->seq_trailer, GEMS_BANK_TRAILER);
}

int gems_read_sample_bank(gems_model *m, const uint8_t *b, size_t len)
{
    int i;
    if (len != GEMS_SAMPLE_BNK_SIZE)
        return GEMS_FILE_FORMAT;
    memcpy(m->sample_header, b, GEMS_BANK_HEADER);
    for (i = 0; i < GEMS_SLOTS; i++) {
        const uint8_t *r = b + GEMS_BANK_HEADER + SAMP_REC * i;
        gems_sample *s = &m->sample[i];
        memcpy(s->name, r, GEMS_SAMPLE_NAME_LEN);
        memcpy(s->file, r + 24, GEMS_SAMPLE_FILE_LEN);
        s->file_len   = (uint16_t)rd16(r + 44);
        s->header     = (uint16_t)rd16(r + 46);
        s->loop_start = (uint16_t)rd16(r + 48);
        s->loop_end   = (uint16_t)rd16(r + 50);
        s->trailer    = (uint16_t)rd16(r + 52);
        s->rate       = (uint16_t)rd16(r + 54);
        s->flags      = (uint16_t)rd16(r + 56);
    }
    memcpy(m->sample_trailer, b + len - GEMS_BANK_TRAILER, GEMS_BANK_TRAILER);
    return GEMS_FILE_OK;
}

void gems_write_sample_bank(const gems_model *m, uint8_t *b)
{
    int i;
    memcpy(b, m->sample_header, GEMS_BANK_HEADER);
    for (i = 0; i < GEMS_SLOTS; i++) {
        uint8_t *r = b + GEMS_BANK_HEADER + SAMP_REC * i;
        const gems_sample *s = &m->sample[i];
        memcpy(r, s->name, GEMS_SAMPLE_NAME_LEN);
        memcpy(r + 24, s->file, GEMS_SAMPLE_FILE_LEN);
        wr16(r + 44, s->file_len);
        wr16(r + 46, s->header);
        wr16(r + 48, s->loop_start);
        wr16(r + 50, s->loop_end);
        wr16(r + 52, s->trailer);
        wr16(r + 54, s->rate);
        wr16(r + 56, s->flags);
    }
    memcpy(b + GEMS_SAMPLE_BNK_SIZE - GEMS_BANK_TRAILER, m->sample_trailer, GEMS_BANK_TRAILER);
}

/* ------------------------------------------------------------------ */
/* SEQn                                                                */

int gems_read_seq_events(gems_sequence *s, const uint8_t *b, size_t len)
{
    size_t pos;
    int ended = 0;
    gems_seq_clear(s);
    for (pos = 0; pos + EV_REC <= len; pos += EV_REC) {
        gems_event e;
        e.time = rd32(b + pos);
        e.channel = b[pos + 4];
        e.status = b[pos + 5];
        e.d1 = b[pos + 6];
        e.d2 = b[pos + 7];
        e.dur = (uint16_t)rd16(b + pos + 8);
        if (e.status == 0) {
            s->end = e;
            pos += EV_REC;
            ended = 1;
            break;
        }
        if (!gems_seq_insert(s, s->count, &e))
            return GEMS_FILE_MEMORY;
    }
    if (!ended && pos > len)
        pos = len;
    if (pos < len) {
        s->extra = (uint8_t *)malloc(len - pos);
        if (!s->extra)
            return GEMS_FILE_MEMORY;
        memcpy(s->extra, b + pos, len - pos);
        s->extra_len = len - pos;
    }
    return GEMS_FILE_OK;
}

uint8_t *gems_write_seq_events(const gems_sequence *s, size_t *len)
{
    size_t n = (s->count + 1) * EV_REC + s->extra_len, i;
    uint8_t *b = (uint8_t *)malloc(n ? n : 1), *r;
    if (!b)
        return NULL;
    for (i = 0; i <= s->count; i++) {
        const gems_event *e = i < s->count ? &s->ev[i] : &s->end;
        r = b + i * EV_REC;
        wr32(r, e->time);
        r[4] = e->channel;
        r[5] = i < s->count ? e->status : 0;
        r[6] = e->d1;
        r[7] = e->d2;
        wr16(r + 8, e->dur);
    }
    if (s->extra_len)
        memcpy(b + (s->count + 1) * EV_REC, s->extra, s->extra_len);
    *len = n;
    return b;
}

/* ------------------------------------------------------------------ */
/* Samples                                                             */

static void trimmed(const char *field, size_t n, char *out, size_t cap)
{
    size_t i, k = 0;
    for (i = 0; i < n && field[i] && k + 1 < cap; i++)
        out[k++] = field[i];
    while (k && (out[k - 1] == ' ' || out[k - 1] == '\t'))
        k--;
    out[k] = 0;
}

static const char *base_name(const char *path)
{
    const char *b = path, *p;
    for (p = path; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':')
            b = p + 1;
    return b;
}

int gems_import_sample(gems_model *m, int i, const char *path)
{
    gems_sample *s;
    size_t len, hdr = 0, body = 0;
    int was_used, is_signed = -1;
    uint8_t *d;
    char nm[64];
    if (i < 0 || i >= GEMS_SLOTS)
        return GEMS_FILE_FORMAT;
    d = gems_read_file(path, &len);
    if (!d)
        return GEMS_FILE_OPEN;
    if (len > 0xFFFF) {
        free(d);
        return GEMS_FILE_FORMAT;    /* the file length field is 16 bits */
    }
    body = len;
    if (len >= 12 && !memcmp(d, "FORM", 4) && !memcmp(d + 8, "8SVX", 4)) {
        size_t pos = 12;
        while (pos + 8 <= len) {
            size_t cl = ((size_t)d[pos + 4] << 24) | ((size_t)d[pos + 5] << 16) |
                        ((size_t)d[pos + 6] << 8) | d[pos + 7];
            if (!memcmp(d + pos, "BODY", 4)) {
                hdr = pos + 8;
                body = cl < len - hdr ? cl : len - hdr;
                is_signed = 1;
                break;
            }
            pos += 8 + cl + (cl & 1);
        }
    } else if (len >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WAVE", 4)) {
        size_t pos = 12;
        while (pos + 8 <= len) {
            size_t cl = rd32(d + pos + 4);
            if (!memcmp(d + pos, "data", 4)) {
                hdr = pos + 8;
                body = cl < len - hdr ? cl : len - hdr;
                is_signed = 0;
                break;
            }
            pos += 8 + cl + (cl & 1);
        }
    }
    s = &m->sample[i];
    was_used = gems_sample_used(m, i);
    free(s->data);
    s->data = d;
    s->data_len = len;
    s->file_len = (uint16_t)len;
    s->header = (uint16_t)hdr;
    s->trailer = (uint16_t)(len - hdr - body);
    gems_set_name(s->file, sizeof s->file, base_name(path));
    if (!was_used) {
        snprintf(nm, sizeof nm, "%s", base_name(path));
        gems_set_name(s->name, sizeof s->name, nm);
        s->rate = 5;                            /* 10.4 kHz */
        s->flags = 0;
        s->loop_start = s->loop_end = 0;
    }
    if (is_signed == 1)
        s->flags |= GEMS_SAMPLE_SIGNED;
    else if (is_signed == 0)
        s->flags &= (uint16_t)~GEMS_SAMPLE_SIGNED;
    return GEMS_FILE_OK;
}

int gems_save_sample(const gems_model *m, int i, const char *path)
{
    const gems_sample *s = &m->sample[i];
    if (!s->data)
        return GEMS_FILE_FORMAT;
    return gems_write_file(path, s->data, s->data_len);
}

/* ------------------------------------------------------------------ */
/* Projects                                                            */

void gems_mod_bank_names(const gems_model *m, char *patch, char *env,
                         char *seq, char *sample, size_t each)
{
    trimmed((const char *)m->mod + GEMS_MOD_RECORD, GEMS_MOD_RECORD, patch, each);
    trimmed((const char *)m->mod + 2 * GEMS_MOD_RECORD, GEMS_MOD_RECORD, seq, each);
    if (!patch[0]) snprintf(patch, each, "PATCH.BNK");
    if (!seq[0]) snprintf(seq, each, "SEQUENCE.BNK");
    snprintf(env, each, "ENVELOPE.BNK");
    snprintf(sample, each, "SAMPLE.BNK");
}

static int ends_with_mod(const char *p)
{
    size_t n = strlen(p);
    return n >= 4 && p[n - 4] == '.' &&
           (p[n - 3] == 'M' || p[n - 3] == 'm') &&
           (p[n - 2] == 'O' || p[n - 2] == 'o') &&
           (p[n - 1] == 'D' || p[n - 1] == 'd');
}

typedef int (*bank_reader)(gems_model *, const uint8_t *, size_t);

static int load_bank(gems_model *m, const char *dir, const char *name, bank_reader rd)
{
    char path[1024];
    size_t len;
    uint8_t *b;
    int r;
    join(path, sizeof path, dir, name);
    b = gems_read_file(path, &len);
    if (!b)
        return GEMS_FILE_OPEN;
    r = rd(m, b, len);
    free(b);
    return r;
}

int gems_load_project(gems_model *m, const char *path)
{
    char dir[1024], fp[1024], pn[128], en[128], sn[128], dn[128];
    int i, r;
    if (ends_with_mod(path)) {
        const char *b = base_name(path);
        size_t n = (size_t)(b - path);
        uint8_t *mod;
        size_t len;
        if (n >= sizeof dir)
            return GEMS_FILE_OPEN;
        memcpy(dir, path, n);
        dir[n] = 0;
        if (!n)
            snprintf(dir, sizeof dir, ".");
        mod = gems_read_file(path, &len);
        if (!mod)
            return GEMS_FILE_OPEN;
        if (len != GEMS_MOD_SIZE) {
            free(mod);
            return GEMS_FILE_FORMAT;
        }
        memcpy(m->mod, mod, GEMS_MOD_SIZE);
        free(mod);
        gems_set_name(m->mod_file, sizeof m->mod_file, b);
    } else {
        snprintf(dir, sizeof dir, "%s", path);
    }
    gems_mod_bank_names(m, pn, en, sn, dn, sizeof pn);
    if ((r = load_bank(m, dir, pn, gems_read_patch_bank)) < 0) return r;
    if ((r = load_bank(m, dir, en, gems_read_env_bank)) < 0) return r;
    if ((r = load_bank(m, dir, sn, gems_read_seq_bank)) < 0) return r;
    if ((r = load_bank(m, dir, dn, gems_read_sample_bank)) < 0) return r;

    for (i = 0; i < GEMS_SLOTS; i++) {
        size_t len;
        uint8_t *b;
        gems_seq_clear(&m->seq[i]);
        if (!gems_seq_used(m, i))
            continue;
        snprintf(pn, sizeof pn, "SEQ%d", i);
        join(fp, sizeof fp, dir, pn);
        b = gems_read_file(fp, &len);
        if (!b)
            continue;
        r = gems_read_seq_events(&m->seq[i], b, len);
        free(b);
        if (r < 0)
            return r;
    }
    for (i = 0; i < GEMS_SLOTS; i++) {
        gems_sample *s = &m->sample[i];
        free(s->data);
        s->data = NULL;
        s->data_len = 0;
        if (!gems_sample_used(m, i))
            continue;
        trimmed(s->file, GEMS_SAMPLE_FILE_LEN, pn, sizeof pn);
        if (!pn[0])
            continue;
        join(fp, sizeof fp, dir, pn);
        s->data = gems_read_file(fp, &s->data_len);
        if (!s->data)
            s->data_len = 0;
    }
    return GEMS_FILE_OK;
}

int gems_save_project(const gems_model *m, const char *dir)
{
    static uint8_t buf[GEMS_ENV_BNK_SIZE];      /* the largest bank */
    char fp[1024], pn[128], en[128], sn[128], dn[128];
    int i, r;
    gems_mod_bank_names(m, pn, en, sn, dn, sizeof pn);
    join(fp, sizeof fp, dir, m->mod_file[0] ? m->mod_file : "SOUND.MOD");
    if ((r = gems_write_file(fp, m->mod, GEMS_MOD_SIZE)) < 0) return r;
    gems_write_patch_bank(m, buf);
    join(fp, sizeof fp, dir, pn);
    if ((r = gems_write_file(fp, buf, GEMS_PATCH_BNK_SIZE)) < 0) return r;
    gems_write_env_bank(m, buf);
    join(fp, sizeof fp, dir, en);
    if ((r = gems_write_file(fp, buf, GEMS_ENV_BNK_SIZE)) < 0) return r;
    gems_write_seq_bank(m, buf);
    join(fp, sizeof fp, dir, sn);
    if ((r = gems_write_file(fp, buf, GEMS_SEQ_BNK_SIZE)) < 0) return r;
    gems_write_sample_bank(m, buf);
    join(fp, sizeof fp, dir, dn);
    if ((r = gems_write_file(fp, buf, GEMS_SAMPLE_BNK_SIZE)) < 0) return r;
    for (i = 0; i < GEMS_SLOTS; i++) {
        uint8_t *b;
        size_t len;
        if (!gems_seq_used(m, i))
            continue;
        b = gems_write_seq_events(&m->seq[i], &len);
        if (!b)
            return GEMS_FILE_MEMORY;
        snprintf(pn, sizeof pn, "SEQ%d", i);
        join(fp, sizeof fp, dir, pn);
        r = gems_write_file(fp, b, len);
        free(b);
        if (r < 0)
            return r;
    }
    return GEMS_FILE_OK;
}

int gems_write_exports(const gems_model *m, const gems_pack_opts *opts, const char *dir)
{
    static const struct { int which; const char *name; } files[] = {
        { 'P', "PBANK.ASM" }, { 'M', "MBANK.ASM" }, { 'S', "SBANK.ASM" },
        { 'I', "SBANK.INC" }, { 'D', "DBANK.ASM" }
    };
    char fp[1024];
    size_t i, len;
    int r;
    for (i = 0; i < sizeof files / sizeof files[0]; i++) {
        char *t = gems_export_asm(m, opts, files[i].which, &len);
        if (!t)
            return GEMS_FILE_MEMORY;
        join(fp, sizeof fp, dir, files[i].name);
        r = gems_write_file(fp, t, len);
        free(t);
        if (r < 0)
            return r;
    }
    return GEMS_FILE_OK;
}
