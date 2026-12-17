/* dcb.h - reads the bytes out of an assembler file made of dc.b lines, the
 * form GEMS exports its banks and its Z80 driver in. */
#ifndef GEMS_DCB_H
#define GEMS_DCB_H

#include <stddef.h>
#include <stdint.h>

/* Parses `text` (length `len`).  Returns a malloc'd buffer and sets *out_len,
 * or NULL on a line it cannot read (then *err_line is the 1-based line). */
uint8_t *dcb_parse(const char *text, size_t len, size_t *out_len, int *err_line);

/* Reads a whole file and parses it.  NULL if it cannot be opened or parsed;
 * *err_line is 0 for "cannot open". */
uint8_t *dcb_load(const char *path, size_t *out_len, int *err_line);

#endif
