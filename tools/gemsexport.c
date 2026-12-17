/*
 * gemsexport - the DOS GEMS editor's "compile": reads a project and writes
 * PBANK.ASM, MBANK.ASM, SBANK.ASM, SBANK.INC and DBANK.ASM.
 *
 *   gemsexport [-c CHAR] [-a] <project folder or .MOD> <output folder>
 *
 *   -c CHAR   comment character in the .ASM files (default ';')
 *   -a        write all 128 sequences, not just up to the last used
 */
#include "../core/gemsfile.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    gems_pack_opts o;
    gems_model *m;
    gems_packed pk;
    int i = 1, r;

    o.comment = ';';
    o.all_sequences = 0;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-a"))
            o.all_sequences = 1;
        else if (!strcmp(argv[i], "-c") && i + 1 < argc)
            o.comment = argv[++i][0];
        else
            break;
    }
    if (argc - i != 2) {
        fprintf(stderr, "usage: gemsexport [-c CHAR] [-a] <project folder or .MOD> <output folder>\n");
        return 2;
    }
    m = gems_model_new();
    if (!m) {
        fprintf(stderr, "gemsexport: out of memory\n");
        return 1;
    }
    r = gems_load_project(m, argv[i]);
    if (r != 0) {
        fprintf(stderr, "gemsexport: cannot load %s (error %d)\n", argv[i], r);
        gems_model_free(m);
        return 1;
    }
    for (r = 0; r < GEMS_SLOTS; r++)
        if (gems_sample_used(m, r) && !m->sample[r].data)
            fprintf(stderr, "gemsexport: warning: sample %d has no file; compiled as silence\n", r);
    r = gems_pack(m, &o, &pk);
    if (r == 1)
        fprintf(stderr, "gemsexport: warning: sequence bank is over 64 KB; offsets wrap\n");
    if (r >= 0) {
        printf("patches %lu, modulators %lu, sequences %lu, samples %lu bytes\n",
               (unsigned long)pk.patches_len, (unsigned long)pk.envelopes_len,
               (unsigned long)pk.sequences_len, (unsigned long)pk.samples_len);
        gems_packed_free(&pk);
    }
    r = gems_write_exports(m, &o, argv[i + 1]);
    gems_model_free(m);
    if (r != 0) {
        fprintf(stderr, "gemsexport: cannot write to %s (error %d)\n", argv[i + 1], r);
        return 1;
    }
    return 0;
}
