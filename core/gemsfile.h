/*
 * gemsfile.h - the DOS GEMS editor's files.
 *
 * A project folder holds a .MOD file, four banks (PATCH.BNK, ENVELOPE.BNK,
 * SEQUENCE.BNK, SAMPLE.BNK; the .MOD can name others for patches and
 * sequences), one SEQn file per used sequence, and the sample files the
 * sample bank names.  Loading then saving gives back the same bytes.
 * docs/FORMATS.md describes each file.
 *
 * Functions return 0 on success and a negative GEMS_FILE_* code on failure.
 */
#ifndef GEMS_FILE_H
#define GEMS_FILE_H

#include "gemsmodel.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    GEMS_FILE_OK      =  0,
    GEMS_FILE_OPEN    = -1,     /* could not open or create */
    GEMS_FILE_READ    = -2,     /* read or write failed */
    GEMS_FILE_FORMAT  = -3,     /* wrong size or contents */
    GEMS_FILE_MEMORY  = -4
};

#define GEMS_PATCH_BNK_SIZE  (100 + 128 * 80 + 512)     /* 10852 */
#define GEMS_ENV_BNK_SIZE    (100 + 128 * 112)          /* 14436 */
#define GEMS_SEQ_BNK_SIZE    (100 + 128 * 24 + 512)     /* 3684 */
#define GEMS_SAMPLE_BNK_SIZE (100 + 128 * 58 + 512)     /* 8036 */
#define GEMS_MOD_SIZE        300

/* Whole project.  `path` is a .MOD file or a folder holding one (the first
 * *.MOD found is not searched for: a folder means "<folder>/<name>.MOD" is
 * not needed, the standard bank names are used).  Missing SEQn or sample
 * files are not errors: those slots load empty / without data. */
int gems_load_project(gems_model *m, const char *path);
/* Writes the .MOD, the four banks and the SEQn files for used sequences
 * into `dir` (sample files are not written unless their data changed:
 * see gems_save_sample). */
int gems_save_project(const gems_model *m, const char *dir);

/* The banks, from and to memory. */
int gems_read_patch_bank(gems_model *m, const uint8_t *buf, size_t len);
int gems_read_env_bank(gems_model *m, const uint8_t *buf, size_t len);
int gems_read_seq_bank(gems_model *m, const uint8_t *buf, size_t len);
int gems_read_sample_bank(gems_model *m, const uint8_t *buf, size_t len);
/* Fill a buffer of exactly the GEMS_*_BNK_SIZE above. */
void gems_write_patch_bank(const gems_model *m, uint8_t *buf);
void gems_write_env_bank(const gems_model *m, uint8_t *buf);
void gems_write_seq_bank(const gems_model *m, uint8_t *buf);
void gems_write_sample_bank(const gems_model *m, uint8_t *buf);

/* A SEQn file: 10-byte event records up to one with status 0. */
int gems_read_seq_events(gems_sequence *s, const uint8_t *buf, size_t len);
/* Returns a malloc'd buffer, or NULL. */
uint8_t *gems_write_seq_events(const gems_sequence *s, size_t *len);

/* Bank file names the .MOD names (folder-relative). */
void gems_mod_bank_names(const gems_model *m, char *patch, char *env,
                         char *seq, char *sample, size_t each);

/* Reads a sample file into slot `i`, filling in the record the way the
 * editor's "Load" does where it is known: a raw file gets header 0;
 * an IFF 8SVX file has its BODY located (header/trailer set, signed); a
 * RIFF WAVE file with 8-bit mono PCM likewise (unsigned).  The name,
 * rate and flags are left as they are unless the slot was unused. */
int gems_import_sample(gems_model *m, int i, const char *path);
/* Writes slot i's data to `path` as it is held (whole file). */
int gems_save_sample(const gems_model *m, int i, const char *path);

/* The DOS editor's export: PBANK.ASM, MBANK.ASM, SBANK.ASM, SBANK.INC and
 * DBANK.ASM into `dir`. */
int gems_write_exports(const gems_model *m, const gems_pack_opts *opts, const char *dir);

/* Utility: whole file into memory (malloc'd).  NULL if it cannot be read. */
uint8_t *gems_read_file(const char *path, size_t *len);
int      gems_write_file(const char *path, const void *data, size_t len);

#ifdef __cplusplus
}
#endif
#endif
