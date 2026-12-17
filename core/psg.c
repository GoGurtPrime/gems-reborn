/* psg.c - SN76489 tone and noise generator.  See psg.h. */
#include "psg.h"

/* 2 dB per step, full scale 2000 per channel */
static const int volume[16] = {
    2000, 1589, 1262, 1002, 796, 632, 502, 399,
    317, 252, 200, 159, 126, 100, 80, 0
};

void psg_reset(psg *p)
{
    int i;
    for (i = 0; i < 4; i++) {
        p->period[i] = 0;
        p->atten[i] = 15;
        p->counter[i] = 1;
        p->out[i] = 0;
    }
    p->lfsr = 0x8000;
    p->latch = 0;
    p->noise_flip = 0;
}

void psg_write(psg *p, uint8_t v)
{
    int ch, is_vol;

    if (v & 0x80) {
        p->latch = (v >> 4) & 7;
        ch = p->latch >> 1;
        is_vol = p->latch & 1;
        if (is_vol) {
            p->atten[ch] = v & 15;
        } else if (ch == 3) {
            p->period[3] = v & 7;
            p->lfsr = 0x8000;
        } else {
            p->period[ch] = (uint16_t)((p->period[ch] & 0x3F0) | (v & 15));
        }
    } else {
        ch = p->latch >> 1;
        is_vol = p->latch & 1;
        if (is_vol) {
            p->atten[ch] = v & 15;
        } else if (ch == 3) {
            p->period[3] = v & 7;
            p->lfsr = 0x8000;
        } else {
            p->period[ch] = (uint16_t)((p->period[ch] & 0x00F) | ((v & 0x3F) << 4));
        }
    }
}

static void noise_shift(psg *p)
{
    int fb;
    if (p->period[3] & 4)
        fb = ((p->lfsr ^ (p->lfsr >> 3)) & 1);      /* white: taps 0 and 3 */
    else
        fb = p->lfsr & 1;                           /* periodic */
    p->lfsr = (uint16_t)((p->lfsr >> 1) | (fb << 15));
    p->out[3] = (uint8_t)(p->lfsr & 1);
}

int psg_step(psg *p)
{
    int i, mix = 0;

    for (i = 0; i < 3; i++) {
        if (--p->counter[i] == 0) {
            p->counter[i] = p->period[i] ? p->period[i] : 1;
            /* a period of 0 or 1 gives a steady high level (used for sample playback tricks) */
            if (p->period[i] <= 1) {
                p->out[i] = 1;
            } else {
                p->out[i] ^= 1;
                if (i == 2 && (p->period[3] & 3) == 3 && p->out[2])
                    noise_shift(p);                 /* noise clocked by tone 2 */
            }
        }
        if (p->out[i])
            mix += volume[p->atten[i]];
    }

    if ((p->period[3] & 3) != 3) {
        if (--p->counter[3] == 0) {
            p->counter[3] = (uint16_t)(0x10 << (p->period[3] & 3));
            /* the noise register shifts on every other toggle of its divider */
            p->noise_flip ^= 1;
            if (p->noise_flip)
                noise_shift(p);
        }
    }
    if (p->lfsr & 1)
        mix += volume[p->atten[3]];
    return mix;
}
