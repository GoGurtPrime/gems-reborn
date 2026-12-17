/* psg.h - SN76489 as fitted to the Genesis (16-bit noise register). */
#ifndef GEMS_PSG_H
#define GEMS_PSG_H

#include <stdint.h>

typedef struct psg {
    uint16_t period[4];     /* tone 0-2: 10-bit divider; [3]: noise control (3 bits) */
    uint8_t  atten[4];      /* 0 loudest .. 15 off */
    uint16_t counter[4];
    uint8_t  out[4];        /* current output bit of each channel */
    uint16_t lfsr;
    uint8_t  latch;         /* register selected by the last latch byte */
    uint8_t  noise_flip;    /* the noise divider's own output bit */
} psg;

void psg_reset(psg *p);
void psg_write(psg *p, uint8_t v);
/* Advances one step (input clock / 16) and returns the mixed level, 0..~8000. */
int  psg_step(psg *p);

#endif
