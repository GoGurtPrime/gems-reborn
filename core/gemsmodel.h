/*
 * gemsmodel.h - an editable, in-memory GEMS sound module.
 *
 * A GEMS project ("sound module") is four banks of 128 slots each:
 *
 *   patches     FM, PSG tone, PSG noise and digital instruments
 *   modulators  pitch envelopes ("envelopes" in the driver and file names)
 *   sequences   multi-channel songs and sound effects, as event lists
 *   samples     8-bit sounds for the DAC, each read from its own file
 *
 * The model keeps every slot in the same form the DOS editor kept it (its
 * .BNK records and SEQn event records), byte for byte, so nothing is lost
 * between loading and saving the editor's files.  Decoded views (gems_fm,
 * gems_psg, gems_op) are provided for a user interface; their setters only
 * touch the bits they describe.
 *
 * gems_pack() turns the model into the four banks the Z80 driver reads (the
 * bytes of PBANK/MBANK/SBANK/DBANK.ASM), exactly as the DOS editor's
 * "compile" did; gems_unpack() goes the other way.  gems_export_asm() makes
 * the text of those .ASM files.  docs/FORMATS.md describes every byte.
 *
 * Plain C99, no I/O: see gemsfile.h for reading and writing files.
 */
#ifndef GEMS_MODEL_H
#define GEMS_MODEL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GEMS_SLOTS          128
#define GEMS_MAX_CHANNELS   16

/* ------------------------------------------------------------------ */
/* Patches                                                             */

enum {
    GEMS_PATCH_FM        = 0,
    GEMS_PATCH_DIGITAL   = 1,
    GEMS_PATCH_PSG_TONE  = 2,
    GEMS_PATCH_PSG_NOISE = 3,
    GEMS_PATCH_UNUSED    = 99
};

#define GEMS_PATCH_NAME_LEN 28      /* bytes in the field, NUL included */
#define GEMS_PATCH_DATA_LEN 50      /* editor's data area per patch */
#define GEMS_FM_BYTES       38      /* exported bytes after the type byte */
#define GEMS_PSG_BYTES       6

typedef struct gems_patch {
    int16_t type;                       /* GEMS_PATCH_* */
    char    name[GEMS_PATCH_NAME_LEN];  /* C string; bytes after the NUL kept */
    uint8_t data[GEMS_PATCH_DATA_LEN];  /* FM: 38 bytes, PSG: 6, digital: none */
} gems_patch;

/* One FM operator.  Operators are numbered as in Yamaha's documentation
 * (op[0] = operator 1 ... op[3] = operator 4); in the patch bytes they sit in
 * register order 1, 3, 2, 4. */
typedef struct gems_fm_op {
    int dt;         /* detune, 0-7 as the chip takes it: 1-3 sharp, 5-7 flat */
    int mul;        /* frequency multiple 0-15 (0 = 1/2) */
    int tl;         /* total level 0-127, attenuation (0 = loudest) */
    int rs;         /* rate (key) scaling 0-3 */
    int ar;         /* attack rate 0-31 */
    int am;         /* amplitude modulation enable 0/1 */
    int d1r;        /* decay rate 0-31 */
    int d2r;        /* sustain (second decay) rate 0-31 */
    int sl;         /* sustain level 0-15, attenuation */
    int rr;         /* release rate 0-15 */
    int enabled;    /* operator keyed on at note on, 0/1 */
} gems_fm_op;

typedef struct gems_fm {
    int alg;        /* algorithm 0-7 */
    int fb;         /* operator 1 feedback 0-7 */
    int lfo_on;     /* LFO enable 0/1 (patch writes register 22 only if on) */
    int lfo_freq;   /* LFO frequency 0-7 */
    int ch3_mode;   /* 1 = channel 3 special mode (fixed per-operator pitch) */
    int left;       /* output to left 0/1 */
    int right;      /* output to right 0/1 */
    int ams;        /* amplitude modulation sensitivity 0-3 */
    int pms;        /* pitch (frequency) modulation sensitivity 0-7 */
    gems_fm_op op[4];
    /* Channel 3 mode frequencies, per operator, as block (0-7) and F-number
     * (0-2047).  The operator each pair belongs to follows Yamaha's register
     * map (A9/AD = op 1, AA/AE = op 2, A8/AC = op 3, A2/A6 = op 4); GEMS
     * itself only says it writes them to those registers. */
    int ch3_block[4];
    int ch3_fnum[4];
} gems_fm;

/* PSG tone and noise patches.  Levels are attenuations on the driver's
 * 8-bit scale (0 loudest, the chip gets the top 4 bits); rates are how far
 * the level moves per 60 Hz tick. */
typedef struct gems_psg {
    int noise;          /* noise patches: bit 2 = white (1) / periodic "sync"
                           (0); bits 0-1 = divide 0-2, 3 = clocked by tone 3 */
    int attack_rate;    /* 0-255 */
    int sustain_level;  /* 0-15, the level decay moves to */
    int attack_level;   /* 0-15, the peak the attack stops at */
    int decay_rate;     /* 0-255 */
    int release_rate;   /* 0-255 */
} gems_psg;

void gems_fm_get(const gems_patch *p, gems_fm *out);
void gems_fm_set(gems_patch *p, const gems_fm *in);    /* touches only these bits */
void gems_psg_get(const gems_patch *p, gems_psg *out);
void gems_psg_set(gems_patch *p, const gems_psg *in);

/* Makes slot `p` a fresh patch of `type` named `name`, with the editor's
 * defaults where known (all zero otherwise). */
void gems_patch_new(gems_patch *p, int type, const char *name);

/* ------------------------------------------------------------------ */
/* Modulators (pitch envelopes)                                        */

enum { GEMS_ENV_PITCH = 0, GEMS_ENV_UNUSED = 99 };
#define GEMS_ENV_NAME_LEN 28
#define GEMS_ENV_SEGMENTS 20

typedef struct gems_env_segment {
    uint16_t len;       /* 1/24 beats; 0 ends the list; the driver takes 1-255 */
    int16_t  slope;     /* 1/256 semitone per 1/24 beat */
} gems_env_segment;

typedef struct gems_envelope {
    int16_t type;                       /* GEMS_ENV_* */
    char    name[GEMS_ENV_NAME_LEN];
    int16_t initial;                    /* 1/256 semitone, applied at trigger */
    gems_env_segment seg[GEMS_ENV_SEGMENTS];
} gems_envelope;

void gems_envelope_new(gems_envelope *e, const char *name);

/* ------------------------------------------------------------------ */
/* Samples                                                             */

#define GEMS_SAMPLE_NAME_LEN 24
#define GEMS_SAMPLE_FILE_LEN 20

enum {
    GEMS_SAMPLE_LOOPED = 1,     /* Looped: Yes */
    GEMS_SAMPLE_CLIP   = 2,     /* Clip @ Note Off: Yes */
    GEMS_SAMPLE_SIGNED = 4,     /* File Data: Signed (compiler adds $80) */
    GEMS_SAMPLE_PACKED = 8      /* two samples per byte, 4 bits each */
};

typedef struct gems_sample {
    char     name[GEMS_SAMPLE_NAME_LEN];
    char     file[GEMS_SAMPLE_FILE_LEN];   /* file in the module's folder */
    uint16_t file_len;      /* File Length as recorded */
    uint16_t header;        /* Header Length: bytes skipped at the start */
    uint16_t loop_start;    /* Loop Start (sample index, after the header) */
    uint16_t loop_end;      /* Loop End */
    uint16_t trailer;       /* Trailer Length: bytes ignored at the end */
    uint16_t rate;          /* Playback Freq: driver rate code, 5 = 10.4 kHz
                               ... 10 = 5.2 kHz (see gems_rate_hz) */
    uint16_t flags;         /* GEMS_SAMPLE_* */
    uint8_t *data;          /* the whole sample file (NULL if not loaded) */
    size_t   data_len;
} gems_sample;

double gems_rate_hz(int rate);         /* rate code 5-10 -> the manual's Hz, else 0 */

/* ------------------------------------------------------------------ */
/* Sequences                                                           */

/* One event as the DOS editor stores it (10 bytes in a SEQn file).  Times
 * are in 1/24 beat from the start of the sequence; channels are numbered
 * within the sequence.  GEMS keeps the MIDI form and translates it when
 * compiling; gems_op is the decoded view of an event. */
typedef struct gems_event {
    uint32_t time;
    uint8_t  channel;
    uint8_t  status;    /* 0x90 note on, 0xB0 controller, 0xC0 program,
                           0xE0 pitch bend; 0 ends the list */
    uint8_t  d1, d2;    /* MIDI data bytes */
    uint16_t dur;       /* notes: duration in 1/24 beat; some GEMS opcodes
                           keep a value here; otherwise leftover */
} gems_event;

typedef enum gems_op_kind {
    GEMS_OP_IGNORED = 0,    /* not compiled (e.g. velocity-0 note, other CCs) */
    GEMS_OP_NOTE,           /* a = MIDI note (60 = C4), b = velocity, dur */
    GEMS_OP_PROGRAM,        /* a = patch */
    GEMS_OP_PITCH_BEND,     /* a = bend in 1/256 semitone, -1024..1023 */
    GEMS_OP_VOLUME,         /* a = 0-127 (CC 7): channel attenuation 127-a */
    GEMS_OP_TEMPO,          /* a = beats per minute, 40-167 (CC 16) */
    GEMS_OP_MUTE,           /* a = channel 0-15, b = 1 mute / 0 unmute (CC 18) */
    GEMS_OP_PRIORITY,       /* a = 0-127 (CC 19) */
    GEMS_OP_SUSTAIN,        /* a = 0/1 (CC 64) */
    GEMS_OP_ENV_RETRIGGER,  /* a = 1: modulator triggers at note on (CC 68) */
    GEMS_OP_SFX_TEMPO,      /* channel runs at 150 bpm (CC 70) */
    GEMS_OP_SAMPLE_RATE,    /* a = 4 default, 5-10 (CC 71) */
    GEMS_OP_LABEL,          /* a = label 0-127 (CC 72) */
    GEMS_OP_GOTO,           /* a = label 0-127 (CC 73) */
    GEMS_OP_IF,             /* a = mailbox 0-31, b = relation, c = value (CC 75) */
    GEMS_OP_STORE,          /* a = mailbox, b = value (CC 76) */
    GEMS_OP_MODULATOR,      /* a = modulator (envelope) number (CC 80) */
    GEMS_OP_LOOP_START,     /* a = 1-126 times, 127 endless (CC 81 != 0) */
    GEMS_OP_LOOP_END,       /* (CC 81 = 0) */
    GEMS_OP_START_SEQ,      /* a = sequence 0-255 (CC 82, or CC 83 for 128+) */
    GEMS_OP_SPECIAL,        /* a = code, b = value (CC 84); codes 0 stop seq,
                               1 pause seq, 2 resume, 3 pause music,
                               4 master attenuation, 5 channel attenuation */
    GEMS_OP_END             /* the end-of-list record */
} gems_op_kind;

/* Relations for GEMS_OP_IF, as the driver tests "mailbox <rel> value". */
enum { GEMS_IF_EQ = 0, GEMS_IF_NE = 1, GEMS_IF_GT = 2, GEMS_IF_GE = 3,
       GEMS_IF_LT = 4, GEMS_IF_LE = 5 };

typedef struct gems_op {
    gems_op_kind kind;
    uint32_t time;
    int      channel;
    int      a, b, c;
    unsigned dur;       /* notes: duration.  Other kinds carry the record's
                           dur field through unchanged (the editor leaves
                           values there; If/Store/Special keep their value
                           in its low byte, which a/b/c replace). */
} gems_op;

void gems_event_decode(const gems_event *ev, gems_op *op);
/* Builds the event for `op` (canonical bytes).  Returns 0 if a field is out
 * of range for the file format. */
int  gems_event_encode(const gems_op *op, gems_event *ev);
const char *gems_op_name(gems_op_kind k);

#define GEMS_SEQ_NAME_LEN 24

typedef struct gems_sequence {
    char        name[GEMS_SEQ_NAME_LEN];
    gems_event *ev;             /* in file order: sorted by time, and the
                                   order of equal times matters */
    size_t      count, cap;
    gems_event  end;            /* the end record as stored (time kept) */
    uint8_t    *extra;          /* bytes after the end record, kept */
    size_t      extra_len;
    /* Set by gems_unpack when a channel's driver bytes cannot be expressed
     * as events: pack then emits these bytes as they are. */
    uint8_t    *raw[GEMS_MAX_CHANNELS];
    size_t      raw_len[GEMS_MAX_CHANNELS];
    int         raw_channels;
} gems_sequence;

int  gems_seq_insert(gems_sequence *s, size_t at, const gems_event *ev);
void gems_seq_remove(gems_sequence *s, size_t at);
void gems_seq_sort(gems_sequence *s);           /* stable, by time */
void gems_seq_clear(gems_sequence *s);          /* frees events and extras */
int  gems_seq_channels(const gems_sequence *s); /* channels the compiler sees */

/* ------------------------------------------------------------------ */
/* The module                                                          */

#define GEMS_BANK_HEADER   100      /* bank name area at the top of a .BNK */
#define GEMS_BANK_TRAILER  512      /* PATCH/SEQUENCE/SAMPLE.BNK end table */
#define GEMS_MOD_RECORDS     3
#define GEMS_MOD_RECORD    100

typedef struct gems_model {
    gems_patch    patch[GEMS_SLOTS];
    gems_envelope env[GEMS_SLOTS];
    gems_sequence seq[GEMS_SLOTS];
    gems_sample   sample[GEMS_SLOTS];

    /* Kept as found so files save byte-identical; see FORMATS.md. */
    uint8_t patch_header[GEMS_BANK_HEADER], env_header[GEMS_BANK_HEADER];
    uint8_t seq_header[GEMS_BANK_HEADER], sample_header[GEMS_BANK_HEADER];
    uint8_t patch_trailer[GEMS_BANK_TRAILER], seq_trailer[GEMS_BANK_TRAILER];
    uint8_t sample_trailer[GEMS_BANK_TRAILER];
    uint8_t mod[GEMS_MOD_RECORDS * GEMS_MOD_RECORD];
    char    mod_file[64];           /* e.g. "SHIP.MOD" */
} gems_model;

/* A new, empty module as the DOS editor's "New" makes it. */
gems_model *gems_model_new(void);
void        gems_model_free(gems_model *m);

/* "Used" the way the compiler decides it. */
int gems_patch_used(const gems_model *m, int i);      /* type != 99 */
int gems_env_used(const gems_model *m, int i);        /* type != 99 */
int gems_seq_used(const gems_model *m, int i);        /* name not "<Unused #" */
int gems_sample_used(const gems_model *m, int i);     /* name not "<Unused #" */

/* Frees a slot back to "<Unused #n>". */
void gems_patch_clear(gems_model *m, int i);
void gems_env_clear(gems_model *m, int i);
void gems_seq_free_slot(gems_model *m, int i);
void gems_sample_clear(gems_model *m, int i);

/* Copies a C string into a fixed name field, zero-filling the rest. */
void gems_set_name(char *field, size_t field_len, const char *name);

/* ------------------------------------------------------------------ */
/* The driver's banks                                                  */

typedef struct gems_packed {
    uint8_t *patches;   size_t patches_len;     /* PBANK */
    uint8_t *envelopes; size_t envelopes_len;   /* MBANK */
    uint8_t *sequences; size_t sequences_len;   /* SBANK */
    uint8_t *samples;   size_t samples_len;     /* DBANK */
} gems_packed;

typedef struct gems_pack_opts {
    char comment;           /* comment character in .ASM text: ';' (default)
                               or '*' (the editor's other setting) */
    int  all_sequences;     /* compile all 128 sequences (editor option) */
} gems_pack_opts;

/* Compiles the module.  Samples without data compile as silence of their
 * recorded length.  Returns 0 on success, -1 if out of memory, 1 if the
 * sequence bank passed 64 KB (the 16-bit offsets wrap, as in GEMS). */
int  gems_pack(const gems_model *m, const gems_pack_opts *opts, gems_packed *out);
void gems_packed_free(gems_packed *p);

/* Compiles one channel of sequence `s` (the editor's per-channel compiler).
 * Returns the byte count (0 if the channel has no events); `out` may be
 * NULL to measure. */
size_t gems_compile_channel(const gems_sequence *s, int channel, uint8_t *out, size_t cap);

/* The four .ASM texts (CRLF line ends, as the DOS editor wrote them).
 * which: 'P', 'M', 'S', 'D', or 'I' for SBANK.INC.  Returns a malloc'd,
 * NUL-terminated string and its length, or NULL. */
char *gems_export_asm(const gems_model *m, const gems_pack_opts *opts, int which, size_t *len);

/* Builds a model from the four driver banks.  Names, which the banks do not
 * carry, are made up ("Patch #3"...).  Returns 0 if every bank re-packs to
 * the same bytes, otherwise a bitmask of banks that would not (1 P, 2 M,
 * 4 S, 8 D); a negative value if a bank cannot be read at all. */
int gems_unpack(gems_model *m,
                const uint8_t *p, size_t plen, const uint8_t *e, size_t elen,
                const uint8_t *s, size_t slen, const uint8_t *d, size_t dlen);

#ifdef __cplusplus
}
#endif
#endif
