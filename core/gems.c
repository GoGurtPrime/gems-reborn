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
#define ROM_BASE      0x010000L /* where the banks sit in "68000 space" */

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
    uint8_t  *rom;              /* banks, addressed from ROM_BASE */
    size_t    rom_len;
    uint32_t  bank;             /* 9-bit bank register: 68k address bits 15..23 */
    uint8_t   ym_addr0;         /* last address written to YM part 1 */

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
        if (addr >= ROM_BASE && addr - ROM_BASE < g->rom_len)
            return g->rom[addr - ROM_BASE];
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
        if ((a & 3) == 0) {
            g->ym_addr0 = v;
        } else {
            g->fm_writes++;
            if ((a & 3) == 1 && g->ym_addr0 == 0x2A)
                g->dac_writes++;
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
    size_t off[4], len[4], total = 0;
    const uint8_t *src[4];
    int i;

    if (!b || !b->z80 || b->z80_len == 0 || b->z80_len > Z80_RAM_SIZE)
        return NULL;

    src[0] = b->patches;   len[0] = b->patches_len;
    src[1] = b->envelopes; len[1] = b->envelopes_len;
    src[2] = b->sequences; len[2] = b->sequences_len;
    src[3] = b->samples;   len[3] = b->samples_len;
    for (i = 0; i < 4; i++) {
        off[i] = total;
        total += (len[i] + 1) & ~(size_t)1;         /* word aligned, as the assembler would */
    }

    g = (gems *)calloc(1, sizeof *g);
    if (!g)
        return NULL;
    g->rom_len = total ? total : 2;
    g->rom = (uint8_t *)calloc(1, g->rom_len);
    if (!g->rom) {
        free(g);
        return NULL;
    }
    for (i = 0; i < 4; i++)
        if (src[i] && len[i])
            memcpy(g->rom + off[i], src[i], len[i]);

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
    for (i = 0; i < 4; i++)
        put_ptr(g, (uint32_t)(ROM_BASE + off[i]));
    return g;
}

void gems_destroy(gems *g)
{
    if (!g)
        return;
    free(g->rom);
    free(g);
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
