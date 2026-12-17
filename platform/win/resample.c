#include "resample.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define HALF   16                 /* taps each side of the interpolation point */
#define PHASES 256                /* table resolution per input sample */
#define CHUNK  64                 /* source frames pulled at a time */
#define BUFCAP 4096               /* frames of history + lookahead kept */

struct resampler {
    double step;                  /* input frames per output frame */
    double pos;                   /* position of the next output, in input frames from buf[0] */
    size_t n;                     /* frames in buf */
    float *buf;                   /* interleaved stereo */
    float *table;                 /* (2*HALF*PHASES + 2) kernel samples */
};

static double bessel_i0(double x)
{
    double sum = 1, term = 1;
    int k;
    for (k = 1; k < 30; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

resampler *resampler_create(double in_rate, double out_rate)
{
    resampler *r = (resampler *)calloc(1, sizeof *r);
    int i, len = 2 * HALF * PHASES + 2;
    double fc, beta = 8.0, norm;

    if (!r)
        return NULL;
    r->buf = (float *)calloc(BUFCAP * 2, sizeof(float));
    r->table = (float *)calloc((size_t)len, sizeof(float));
    if (!r->buf || !r->table) {
        resampler_destroy(r);
        return NULL;
    }
    r->step = in_rate / out_rate;
    /* low-pass at 0.94 of the lower Nyquist rate when going down */
    fc = (out_rate < in_rate ? out_rate / in_rate : 1.0) * 0.94;
    norm = bessel_i0(beta);
    for (i = 0; i < len; i++) {
        double x = (double)i / PHASES - HALF;           /* -HALF .. HALF */
        double w = fabs(x) < HALF ? bessel_i0(beta * sqrt(1 - (x / HALF) * (x / HALF))) / norm : 0;
        double a = 3.14159265358979323846 * fc * x;
        double s = fabs(a) < 1e-9 ? 1.0 : sin(a) / a;
        r->table[i] = (float)(fc * s * w);
    }
    resampler_reset(r);
    return r;
}

void resampler_destroy(resampler *r)
{
    if (!r)
        return;
    free(r->buf);
    free(r->table);
    free(r);
}

void resampler_reset(resampler *r)
{
    memset(r->buf, 0, BUFCAP * 2 * sizeof(float));
    r->n = HALF * 2;                    /* silent history */
    r->pos = HALF;
}

void resampler_process(resampler *r, float *out, size_t frames, resample_pull_fn pull, void *user)
{
    size_t o;
    int16_t tmp[CHUNK * 2];

    for (o = 0; o < frames; o++) {
        size_t base;
        double frac;
        int k;
        float l = 0, rr = 0;

        /* need frames up to base + HALF */
        while ((size_t)r->pos + HALF + 1 >= r->n) {
            size_t i, drop = (size_t)r->pos > HALF ? (size_t)r->pos - HALF : 0;
            if (r->n + CHUNK > BUFCAP) {            /* make room: drop what is behind us */
                memmove(r->buf, r->buf + drop * 2, (r->n - drop) * 2 * sizeof(float));
                r->n -= drop;
                r->pos -= (double)drop;
            }
            pull(user, tmp, CHUNK);
            for (i = 0; i < CHUNK * 2; i++)
                r->buf[r->n * 2 + i] = tmp[i] * (1.0f / 32768.0f);
            r->n += CHUNK;
        }
        base = (size_t)r->pos;
        frac = r->pos - (double)base;
        for (k = -HALF + 1; k <= HALF; k++) {
            double x = ((double)k - frac + HALF) * PHASES;
            size_t ti = (size_t)x;
            float f = (float)(x - (double)ti);
            float c = r->table[ti] + (r->table[ti + 1] - r->table[ti]) * f;
            const float *s = r->buf + (base + (size_t)(k + 0)) * 2;
            l += c * s[0];
            rr += c * s[1];
        }
        out[o * 2] = l;
        out[o * 2 + 1] = rr;
        r->pos += r->step;
    }
}
