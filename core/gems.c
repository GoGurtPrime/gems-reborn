/*
 * gems.c - the machine around the GEMS Z80 driver.  See gems.h.
 *
 * Timing is kept in Genesis master clocks (53.693175 MHz NTSC):
 *   Z80 T-state        15 master clocks
 *   YM2612 inner clock 42 master clocks (24 of them make one output sample)
 *   PSG step          240 master clocks (3.58 MHz / 16)
 *   vertical blank    896040 master clocks (262 lines of 3420)
 * The driver times its sample playback off the YM2612's timers and its
 * sequencer off the vertical interrupt, so those are the clocks that matter.
 */
#include "gems.h"
#include "psg.h"
#include "../third_party/z80/z80.h"
#include "../third_party/nuked-opn2/ym3438.h"

#include <stdlib.h>
#include <string.h>

#define MCLK_Z80      15
#define MCLK_YM       42
#define MCLK_PSG      240
#define MCLK_FRAME    896040L
#define MCLK_INT_HELD 3420      /* the interrupt line is held for one scan line */

#define Z80_RAM_SIZE  0x2000
/* Where each bank sits in "68000 space".  The regions are fixed and larger
 * than any bank a Genesis cartridge would carry, so a bank can be replaced by
 * a bigger one while the driver runs without the pointers it was given at
 * start-up (gemsinit) going stale. */
static const uint32_t bank_base[GEMS_NBANKS] = { 0x010000, 0x050000, 0x090000, 0x200000 };
static const uint32_t bank_cap[GEMS_NBANKS]  = { GEMS_PATCH_MAX, GEMS_ENV_MAX, GEMS_SEQ_MAX, GEMS_SAMPLE_MAX };

#define CMD_WPTR      0x0036    /* driver's command queue: write index */
#define CMD_RPTR      0x0037    /*                         read index  */
#define CMD_FIFO      0x1B40
#define CMD_FIFO_SIZE 64

#define HOSTQ_SIZE    4096      /* commands waiting for room in the driver's queue */

/* Output scaling.  The YM2612 sum over 24 clocks peaks near +-6000 with all
 * six channels loud; the PSG is mixed well under it, as on the console. */
#define FM_GAIN_NUM   4
#define FM_GAIN_DEN   1
#define PSG_GAIN      1

struct gems {
    z80       cpu;
    ym3438_t  ym;
    psg       sn;

    uint8_t   ram[Z80_RAM_SIZE];
    uint8_t  *bank_data[GEMS_NBANKS];   /* each bank_cap bytes, zero padded */
    size_t    bank_len[GEMS_NBANKS];
    uint32_t  bank;             /* 9-bit bank register: 68k address bits 15..23 */
    uint8_t   ym_addr0;         /* last address written to YM part 1 */
    uint8_t   ym_addr1;         /* ... and part 2 */
    uint8_t   ym_reg[2][256];   /* last value written to each YM register */
    uint8_t   fm_keyops[6];     /* operators keyed on, per FM channel 0-5 */
    unsigned long fm_keyons[6]; /* key-on events so far */

    long      ym_debt;          /* master clocks owed to each device */
    long      psg_debt;
    long      frame_clock;      /* master clocks into the current video frame */
    int       int_line;         /* vertical interrupt line still held */

    int       ym_phase;         /* inner clocks into the current sample */
    long      acc_l, acc_r;     /* YM output summed over the sample */
    long      psg_acc;          /* PSG output summed over the sample */
    int       psg_n;
    int       psg_last;
    long      dc_l, dc_r;       /* running mean of each output, 16.8 fixed point */

    uint8_t   hostq[HOSTQ_SIZE];
    size_t    hostq_head, hostq_len;

    unsigned long fm_writes, psg_writes, dac_writes;

    /* debug capture of DAC data writes (gems_dac_capture_start) */
    uint8_t       *dacl_byte;
    unsigned long *dacl_cyc;
    size_t         dacl_len, dacl_max;
};

/* ---- what the Z80 sees ---- */

static uint8_t mem_read(void *ud, uint16_t a)
{
    gems *g = (gems *)ud;
    if (a < 0x4000)
        return g->ram[a & (Z80_RAM_SIZE - 1)];
    if (a < 0x6000)
        return OPN2_Read(&g->ym, a & 3);
    if (a >= 0x8000) {
        uint32_t addr = (g->bank << 15) | (a & 0x7FFF);
        int i;
        for (i = 0; i < GEMS_NBANKS; i++)
            if (addr >= bank_base[i] && addr - bank_base[i] < bank_cap[i])
                return g->bank_data[i][addr - bank_base[i]];
    }
    return 0xFF;
}

static void mem_write(void *ud, uint16_t a, uint8_t v)
{
    gems *g = (gems *)ud;
    if (a < 0x4000) {
        g->ram[a & (Z80_RAM_SIZE - 1)] = v;
    } else if (a < 0x6000) {
        OPN2_Write(&g->ym, a & 3, v);
        switch (a & 3) {
        case 0: g->ym_addr0 = v; break;
        case 2: g->ym_addr1 = v; break;
        case 1:
            g->fm_writes++;
            g->ym_reg[0][g->ym_addr0] = v;
            if (g->ym_addr0 == 0x2A) {
                g->dac_writes++;
                if (g->dacl_len < g->dacl_max) {
                    g->dacl_byte[g->dacl_len] = v;
                    g->dacl_cyc[g->dacl_len++] = g->cpu.cyc;
                }
            } else if (g->ym_addr0 == 0x28) {         /* key on/off */
                int c = v & 7;
                if (c != 3 && c != 7) {
                    c = c > 3 ? c - 1 : c;
                    if ((v >> 4) && !g->fm_keyops[c])
                        g->fm_keyons[c]++;
                    g->fm_keyops[c] = (uint8_t)(v >> 4);
                }
            }
            break;
        case 3:
            g->fm_writes++;
            g->ym_reg[1][g->ym_addr1] = v;
            break;
        }
    } else if (a < 0x6100) {
        /* serial bank register: nine writes, least significant bit first */
        g->bank = ((g->bank >> 1) | ((uint32_t)(v & 1) << 8)) & 0x1FF;
    } else if (a == 0x7F11) {
        psg_write(&g->sn, v);
        g->psg_writes++;
    }
}

static uint8_t port_in(z80 *z, uint8_t p) { (void)z; (void)p; return 0xFF; }
static void port_out(z80 *z, uint8_t p, uint8_t v) { (void)z; (void)p; (void)v; }

/* ---- the 68000's side: the command queue ---- */

static void hostq_put(gems *g, int b)
{
    if (g->hostq_len == HOSTQ_SIZE)
        return;                             /* flood: drop, as a game would overrun */
    g->hostq[(g->hostq_head + g->hostq_len) % HOSTQ_SIZE] = (uint8_t)b;
    g->hostq_len++;
}

static void cmd(gems *g, int c)            { hostq_put(g, 0xFF); hostq_put(g, c); }
static void cmd1(gems *g, int c, int a)    { cmd(g, c); hostq_put(g, a); }
static void cmd2(gems *g, int c, int a, int b) { cmd1(g, c, a); hostq_put(g, b); }

static void put_ptr(gems *g, uint32_t p)
{
    hostq_put(g, p & 0xFF);
    hostq_put(g, (p >> 8) & 0xFF);
    hostq_put(g, (p >> 16) & 0xFF);
}

/* Moves waiting bytes into the driver's queue while it has room.  Done
 * between instructions, which is what holding the Z80 bus amounts to. */
static void feed_fifo(gems *g)
{
    while (g->hostq_len) {
        uint8_t w = g->ram[CMD_WPTR] & (CMD_FIFO_SIZE - 1);
        uint8_t next = (uint8_t)((w + 1) & (CMD_FIFO_SIZE - 1));
        if (next == (g->ram[CMD_RPTR] & (CMD_FIFO_SIZE - 1)))
            break;                          /* full */
        g->ram[CMD_FIFO + w] = g->hostq[g->hostq_head];
        g->ram[CMD_WPTR] = next;
        g->hostq_head = (g->hostq_head + 1) % HOSTQ_SIZE;
        g->hostq_len--;
    }
}

void gems_start_song(gems *g, int n)              { cmd1(g, 16, n); }
void gems_stop_song(gems *g, int n)               { cmd1(g, 18, n); }
void gems_set_tempo(gems *g, int t)               { cmd1(g, 5, t); }
void gems_pause_all(gems *g)                      { cmd(g, 12); }
void gems_resume_all(gems *g)                     { cmd(g, 13); }
void gems_stop_all(gems *g)                       { cmd(g, 22); }
void gems_lock_channel(gems *g, int ch)           { cmd1(g, 28, ch); }
void gems_unlock_channel(gems *g, int ch)         { cmd1(g, 29, ch); }
void gems_prog_change(gems *g, int ch, int p)     { cmd2(g, 2, ch, p); }
void gems_note_on(gems *g, int ch, int n)         { cmd2(g, 0, ch, n); }
void gems_note_off(gems *g, int ch, int n)        { cmd2(g, 1, ch, n); }
void gems_set_priority(gems *g, int ch, int p)    { cmd2(g, 20, ch, p); }
void gems_set_env(gems *g, int ch, int e)         { cmd2(g, 6, ch, e); }
void gems_retrig_env(gems *g, int ch, int on)     { cmd2(g, 7, ch, on ? 0x80 : 0); }
void gems_sustain(gems *g, int ch, int on)        { cmd2(g, 14, ch, on ? 0x80 : 0); }

void gems_pitch_bend(gems *g, int ch, int bend)
{
    /* GEMS.A sends command 5 here, the same number as set tempo; the
     * driver's own table has pitch bend at 4.  Follow the driver. */
    cmd(g, 4);
    hostq_put(g, ch);
    hostq_put(g, bend & 0xFF);
    hostq_put(g, (bend >> 8) & 0xFF);
}

/* ---- construction ---- */

gems *gems_create(const gems_banks *b)
{
    gems *g;
    const uint8_t *src[GEMS_NBANKS];
    size_t len[GEMS_NBANKS];
    int i;

    if (!b || !b->z80 || b->z80_len == 0 || b->z80_len > Z80_RAM_SIZE)
        return NULL;

    src[0] = b->patches;   len[0] = b->patches_len;
    src[1] = b->envelopes; len[1] = b->envelopes_len;
    src[2] = b->sequences; len[2] = b->sequences_len;
    src[3] = b->samples;   len[3] = b->samples_len;
    for (i = 0; i < GEMS_NBANKS; i++)
        if (src[i] && len[i] > bank_cap[i])
            return NULL;

    g = (gems *)calloc(1, sizeof *g);
    if (!g)
        return NULL;
    for (i = 0; i < GEMS_NBANKS; i++) {
        g->bank_data[i] = (uint8_t *)calloc(1, bank_cap[i]);
        if (!g->bank_data[i]) {
            gems_destroy(g);
            return NULL;
        }
        if (src[i] && len[i]) {
            memcpy(g->bank_data[i], src[i], len[i]);
            g->bank_len[i] = len[i];
        }
    }

    memcpy(g->ram, b->z80, b->z80_len);             /* gemsloadz80 */

    OPN2_SetChipType(ym3438_mode_ym2612);
    OPN2_Reset(&g->ym);
    psg_reset(&g->sn);

    z80_init(&g->cpu);                              /* gemsstartz80 */
    g->cpu.userdata = g;
    g->cpu.read_byte = mem_read;
    g->cpu.write_byte = mem_write;
    g->cpu.port_in = port_in;
    g->cpu.port_out = port_out;

    cmd(g, 11);                                     /* gemsinit: the four bank pointers */
    for (i = 0; i < GEMS_NBANKS; i++)
        put_ptr(g, bank_base[i]);
    return g;
}

void gems_destroy(gems *g)
{
    int i;
    if (!g)
        return;
    for (i = 0; i < GEMS_NBANKS; i++)
        free(g->bank_data[i]);
    free(g->dacl_byte);
    free(g->dacl_cyc);
    free(g);
}

/* Patch n of a patch bank: its bytes, or NULL if the bank has no such patch.
 * The bank starts with a table of 16-bit offsets, one per patch; the first
 * offset is also the size of the table. */
static const uint8_t *patch_at(const uint8_t *bank, size_t len, int n, size_t *plen)
{
    size_t off, count;
    if (len < 2)
        return NULL;
    count = (size_t)(bank[0] | (bank[1] << 8)) / 2;
    if ((size_t)n >= count || (size_t)n * 2 + 1 >= len)
        return NULL;
    off = (size_t)(bank[n * 2] | (bank[n * 2 + 1] << 8));
    if (off >= len)
        return NULL;
    *plen = len - off < 39 ? len - off : 39;
    return bank + off;
}

int gems_set_bank(gems *g, gems_bank_id which, const uint8_t *data, size_t len)
{
    uint8_t *old = NULL;
    size_t oldlen;
    int n;

    if (!g || (int)which < 0 || (int)which >= GEMS_NBANKS || len > bank_cap[which] || (len && !data))
        return -1;

    oldlen = g->bank_len[which];
    if (which == GEMS_BANK_PATCHES && oldlen) {
        old = (uint8_t *)malloc(oldlen);
        if (old)
            memcpy(old, g->bank_data[which], oldlen);
    }
    memset(g->bank_data[which], 0, bank_cap[which]);
    if (len)
        memcpy(g->bank_data[which], data, len);
    g->bank_len[which] = len;

    if (which == GEMS_BANK_PATCHES) {
        /* The driver keeps a private copy of a patch for every channel that
         * has selected it (program change copies it from the bank).  Command
         * 3, "patch update" (cmdpupdate -> PATCHLOAD in Z80.ASM), makes it
         * copy the patch again for every channel using patch N.  Ask for it
         * for each patch whose bytes changed; notes already sounding keep
         * the old registers until they are struck again. */
        for (n = 0; n < 256; n++) {
            size_t la = 0, lb = 0;
            const uint8_t *a = old ? patch_at(old, oldlen, n, &la) : NULL;
            const uint8_t *b = patch_at(g->bank_data[which], len, n, &lb);
            if (!a && !b)
                continue;
            if (!a || !b || la != lb || memcmp(a, b, la))
                cmd1(g, 3, n);
        }
    }
    free(old);
    return 0;
}

const uint8_t *gems_bank(const gems *g, gems_bank_id which, size_t *len)
{
    if (!g || (int)which < 0 || (int)which >= GEMS_NBANKS)
        return NULL;
    if (len)
        *len = g->bank_len[which];
    return g->bank_data[which];
}

/* ---- running ---- */

static int clamp16(long v)
{
    return v > 32767 ? 32767 : v < -32768 ? -32768 : (int)v;
}

void gems_render(gems *g, int16_t *out, size_t frames)
{
    size_t done = 0;

    while (done < frames) {
        unsigned long before = g->cpu.cyc;
        long mclk;

        feed_fifo(g);
        z80_step(&g->cpu);
        mclk = (long)(g->cpu.cyc - before) * MCLK_Z80;

        /* vertical interrupt: raised once a frame, dropped a line later
         * whether or not the Z80 took it */
        g->frame_clock += mclk;
        if (g->frame_clock >= MCLK_FRAME) {
            g->frame_clock -= MCLK_FRAME;
            g->int_line = 1;
            z80_gen_int(&g->cpu, 0xFF);
        } else if (g->int_line && g->frame_clock >= MCLK_INT_HELD) {
            g->int_line = 0;
            g->cpu.int_pending = 0;
        }

        g->psg_debt += mclk;
        while (g->psg_debt >= MCLK_PSG) {
            g->psg_debt -= MCLK_PSG;
            g->psg_last = psg_step(&g->sn);
            g->psg_acc += g->psg_last;
            g->psg_n++;
        }

        g->ym_debt += mclk;
        while (g->ym_debt >= MCLK_YM) {
            Bit16s s[2];
            g->ym_debt -= MCLK_YM;
            OPN2_Clock(&g->ym, s);
            g->acc_l += s[0];
            g->acc_r += s[1];
            if (++g->ym_phase == 24) {
                long p = g->psg_n ? g->psg_acc / g->psg_n : g->psg_last;
                if (done < frames) {
                    long l = g->acc_l * FM_GAIN_NUM / FM_GAIN_DEN + p * PSG_GAIN;
                    long r = g->acc_r * FM_GAIN_NUM / FM_GAIN_DEN + p * PSG_GAIN;
                    /* the console's output is AC coupled: take out the slow
                     * average (the chips idle at a constant offset) */
                    g->dc_l += ((l << 8) - g->dc_l) >> 10;
                    g->dc_r += ((r << 8) - g->dc_r) >> 10;
                    out[done * 2]     = (int16_t)clamp16(l - (g->dc_l >> 8));
                    out[done * 2 + 1] = (int16_t)clamp16(r - (g->dc_r >> 8));
                    done++;
                }
                g->ym_phase = 0;
                g->acc_l = g->acc_r = 0;
                g->psg_acc = 0;
                g->psg_n = 0;
            }
        }
    }
}

const uint8_t *gems_z80_ram(const gems *g)   { return g->ram; }
unsigned long gems_fm_writes(const gems *g)  { return g->fm_writes; }
unsigned long gems_psg_writes(const gems *g) { return g->psg_writes; }
unsigned long gems_dac_writes(const gems *g) { return g->dac_writes; }

int gems_dac_capture_start(gems *g, size_t max)
{
    free(g->dacl_byte);
    free(g->dacl_cyc);
    g->dacl_len = g->dacl_max = 0;
    g->dacl_byte = (uint8_t *)malloc(max ? max : 1);
    g->dacl_cyc = (unsigned long *)malloc((max ? max : 1) * sizeof(unsigned long));
    if (!g->dacl_byte || !g->dacl_cyc) {
        free(g->dacl_byte); free(g->dacl_cyc);
        g->dacl_byte = NULL; g->dacl_cyc = NULL;
        return -1;
    }
    g->dacl_max = max;
    return 0;
}
const uint8_t *gems_dac_captured(const gems *g, size_t *n, const unsigned long **cycles)
{
    if (n) *n = g->dacl_len;
    if (cycles) *cycles = g->dacl_cyc;
    return g->dacl_byte;
}
unsigned long gems_z80_cycles(const gems *g) { return g->cpu.cyc; }

int gems_fm_key(const gems *g, int ch)        { return ch >= 0 && ch < 6 ? g->fm_keyops[ch] : 0; }
unsigned long gems_fm_keyons(const gems *g, int ch) { return ch >= 0 && ch < 6 ? g->fm_keyons[ch] : 0; }
int gems_fm_reg(const gems *g, int part, int reg)   { return g->ym_reg[part & 1][reg & 255]; }
int gems_fm_freq(const gems *g, int ch)
{
    /* registers A0/A4 of the channel: block (3 bits) and f-number (11 bits) */
    int part = ch >= 3, c = ch % 3;
    if (ch < 0 || ch > 5)
        return 0;
    return ((g->ym_reg[part][0xA4 + c] & 0x3F) << 8) | g->ym_reg[part][0xA0 + c];
}
int gems_dac_enabled(const gems *g)           { return (g->ym_reg[0][0x2B] & 0x80) != 0; }
int gems_psg_period(const gems *g, int ch)    { return ch >= 0 && ch < 4 ? g->sn.period[ch] : 0; }
int gems_psg_attenuation(const gems *g, int ch) { return ch >= 0 && ch < 4 ? g->sn.atten[ch] : 15; }

/* ---- sequencer state (read only; see gems.h) ---- */

#define CCB_BASE 0x1B80

int gems_seq_state(const gems *g, gems_seq_chan out[16], int *sbpt)
{
    int i, k, used = 0;
    const uint32_t base = bank_base[GEMS_BANK_SEQUENCES], cap = bank_cap[GEMS_BANK_SEQUENCES];
    for (i = 0; i < 16; i++) {
        const uint8_t *c = g->ram + CCB_BASE + 32 * i;
        uint32_t addr = c[3] | (c[4] << 8) | ((uint32_t)c[5] << 16);
        uint32_t tag = c[0] | (c[1] << 8) | ((uint32_t)c[2] << 16);
        unsigned timer = c[7] | (c[8] << 8);
        gems_seq_chan *o = &out[i];
        o->in_use = c[6] & 1;
        o->running = (c[6] >> 4) & 1;
        o->muted = (c[6] >> 1) & 1;
        o->sfx_tempo = (c[6] >> 3) & 1;
        o->seq = c[14];
        o->vchan = c[15];
        o->offset = addr >= base && addr - base < cap ? (long)(addr - base) : -1;
        o->tag = tag >= base && tag - base < cap ? (long)(tag - base) : -1;
        o->remaining = timer ? (int)(0x10000u - timer) : 0;
        for (k = 0; k < 4; k++)
            o->loops[k] = c[16 + 3 * k];
        o->patch = c[13];
        used += o->in_use;
    }
    if (sbpt) {
        /* reset vector: di; im 1; ld sp,nn; jp main -> main is at bytes 7-8 */
        unsigned main_at = g->ram[7] | (g->ram[8] << 8);
        *sbpt = g->ram[6] == 0xC3 && main_at >= 5 && main_at < Z80_RAM_SIZE
              ? g->ram[main_at - 5] | (g->ram[main_at - 4] << 8) : -1;
    }
    return used;
}
