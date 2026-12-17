// kit.h - finding the GEMS driver and reading exported (dc.b) banks.
#pragma once
#include "app.h"

bool file_exists(const std::string &p);
bool dir_exists(const std::string &p);
// Looks for GEMS/Z80.ASM near `start` (and up to three folders above it), then in `hint`.
bool find_driver(Kit &kit, const std::string &start, const std::string &hint, std::string &err);

struct ExportedBanks {
    std::string dir;
    std::vector<uint8_t> patches, envelopes, sequences, samples;
};
// `folder` holds PBANK.ASM, MBANK.ASM, SBANK.ASM and DBANK.ASM.
bool load_exported_banks(ExportedBanks &out, const std::string &folder, std::string &err);
// Names the banks do not carry: from the "* Patch N "name"" comments of PBANK.ASM and
// the sequence names of SBANK.INC (or "* Sequence N" comments), if those files are there.
void apply_exported_names(gems_model &m, const std::string &folder);
