/* dcb.c - see dcb.h. */
#include "dcb.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *p;
    size_t len, cap;
} bytes;

static int push(bytes *b, int v)
{
    if (b->len == b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 4096;
        uint8_t *np = (uint8_t *)realloc(b->p, ncap);
        if (!np)
            return 0;
        b->p = np;
        b->cap = ncap;
    }
    b->p[b->len++] = (uint8_t)v;
    return 1;
}

/* One line, already known to contain operands for dc.b starting at s. */
static int parse_operands(const char *s, const char *end, bytes *b)
{
    while (s < end) {
        while (s < end && ((unsigned char)*s <= ' ' || *s == ','))
            s++;
        if (s >= end || *s == ';')
            return 1;
        if (*s == '\'' || *s == '"') {
            char q = *s++;
            while (s < end && *s != q)
                if (!push(b, (unsigned char)*s++))
                    return 0;
            if (s >= end)
                return 0;                   /* unterminated string */
            s++;
        } else {
            long v = 0;
            int digits = 0, base = 10, neg = 0;
            if (*s == '-') { neg = 1; s++; }
            if (s < end && *s == '$') { base = 16; s++; }
            while (s < end && isxdigit((unsigned char)*s)) {
                int d = isdigit((unsigned char)*s) ? *s - '0'
                                                   : tolower((unsigned char)*s) - 'a' + 10;
                if (d >= base)
                    return 0;
                v = v * base + d;
                digits++;
                s++;
            }
            if (!digits || v > 255)
                return 0;
            if (!push(b, (int)((neg ? -v : v) & 0xFF)))
                return 0;
        }
    }
    return 1;
}

uint8_t *dcb_parse(const char *text, size_t len, size_t *out_len, int *err_line)
{
    bytes b = {0, 0, 0};
    const char *s = text, *end = text + len;
    int line = 0;

    while (s < end) {
        const char *eol = (const char *)memchr(s, '\n', (size_t)(end - s));
        const char *le = eol ? eol : end;
        const char *p = s;
        line++;

        while (p < le && (*p == ' ' || *p == '\t'))
            p++;
        if (le - p >= 4 && tolower((unsigned char)p[0]) == 'd' && tolower((unsigned char)p[1]) == 'c'
            && p[2] == '.' && tolower((unsigned char)p[3]) == 'b') {
            if (!parse_operands(p + 4, le, &b)) {
                free(b.p);
                if (err_line) *err_line = line;
                return NULL;
            }
        }
        /* anything else (comments, blank lines, labels) carries no bytes */
        s = eol ? eol + 1 : end;
    }

    if (!b.p)
        b.p = (uint8_t *)malloc(1);
    *out_len = b.len;
    return b.p;
}

uint8_t *dcb_load(const char *path, size_t *out_len, int *err_line)
{
    FILE *f = fopen(path, "rb");
    char *text;
    long size;
    uint8_t *r;

    if (err_line) *err_line = 0;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    text = (char *)malloc(size > 0 ? (size_t)size : 1);
    if (!text || fread(text, 1, (size_t)size, f) != (size_t)size) {
        free(text);
        fclose(f);
        return NULL;
    }
    fclose(f);
    r = dcb_parse(text, (size_t)size, out_len, err_line);
    free(text);
    return r;
}
