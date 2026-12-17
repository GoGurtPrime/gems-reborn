#include "app.h"

extern "C" {
#include "../core/dcb.h"
}

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

static bool exists(const std::string &p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}

static bool load_dcb(const std::string &path, std::vector<uint8_t> &out, std::string &err)
{
    size_t len = 0;
    int line = 0;
    uint8_t *p = dcb_load(path.c_str(), &len, &line);
    if (!p) {
        err = line ? path + ": line " + std::to_string(line) + " is not a dc.b line I can read"
                   : "cannot read " + path;
        return false;
    }
    out.assign(p, p + len);
    free(p);
    return true;
}

static std::string slurp(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

const char *patch_type_name(int type)
{
    switch (type) {
    case 0: return "FM";
    case 1: return "Sample";
    case 2: return "PSG tone";
    case 3: return "PSG noise";
    default: return "Unused";
    }
}

static unsigned u16(const std::vector<uint8_t> &b, size_t i) { return i + 1 < b.size() ? b[i] | (b[i + 1] << 8) : 0; }

bool kit_load(Kit &kit, const std::string &folder, const std::string &driver_hint, std::string &err)
{
    Kit k;
    std::string f = folder;
    while (!f.empty() && (f.back() == '\\' || f.back() == '/'))
        f.pop_back();

    if (exists(f + "/PBANK.ASM"))
        k.bank_dir = f;
    else if (exists(f + "/SHIP/MUSIC/PBANK.ASM"))
        k.bank_dir = f + "/SHIP/MUSIC";
    else {
        err = "no PBANK.ASM, MBANK.ASM, SBANK.ASM and DBANK.ASM in " + f + " (or in SHIP/MUSIC under it)";
        return false;
    }
    const std::string cands[] = { f + "/Z80.ASM", f + "/GEMS/Z80.ASM", k.bank_dir + "/Z80.ASM",
                                  k.bank_dir + "/../../GEMS/Z80.ASM",
                                  driver_hint + "/GEMS/Z80.ASM", driver_hint + "/Z80.ASM" };
    for (const auto &c : cands)
        if (!c.empty() && c[0] != '/' && exists(c)) { k.driver_path = c; break; }
    if (k.driver_path.empty()) {
        err = "Z80.ASM (the GEMS driver) not found near " + f + ": open the GEMS kit folder once";
        return false;
    }
    if (!load_dcb(k.driver_path, k.z80, err) || !load_dcb(k.bank_dir + "/PBANK.ASM", k.patches, err) ||
        !load_dcb(k.bank_dir + "/MBANK.ASM", k.envelopes, err) || !load_dcb(k.bank_dir + "/SBANK.ASM", k.sequences, err) ||
        !load_dcb(k.bank_dir + "/DBANK.ASM", k.samples, err))
        return false;

    // patches: the bank starts with a table of 16-bit offsets
    size_t np = u16(k.patches, 0) / 2;
    if (np > 256) np = 256;
    k.patch.resize(np);
    for (size_t i = 0; i < np; i++) {
        size_t off = u16(k.patches, i * 2);
        if (off < k.patches.size()) k.patch[i].type = k.patches[off];
        k.patch[i].size = off < k.patches.size() ? (i + 1 < np ? u16(k.patches, i * 2 + 2) : k.patches.size()) - off : 0;
    }
    {   // names from the assembler comments GEMS writes:  * Patch 3 "BODYSOCW.FM": FM
        std::istringstream in(slurp(k.bank_dir + "/PBANK.ASM"));
        std::string line;
        while (std::getline(in, line)) {
            int n; char name[128];
            if (sscanf(line.c_str(), "* Patch %d \"%127[^\"]\"", &n, name) == 2 && n >= 0 && (size_t)n < np)
                k.patch[n].name = name;
        }
    }
    // sequences: count from the offset table, names from SBANK.INC, else the comments in SBANK.ASM
    size_t ns = u16(k.sequences, 0) / 2;
    if (ns > 256) ns = 256;
    k.seq.assign(ns, "");
    {
        std::istringstream in(slurp(k.bank_dir + "/SBANK.INC"));
        std::string line;
        size_t idx = 0;
        while (std::getline(in, line)) {
            size_t q1 = line.find('\''), q2 = line.rfind('\'');
            if (line.find("dc.b") != std::string::npos && q1 != std::string::npos && q2 > q1) {
                if (idx < ns) k.seq[idx] = line.substr(q1 + 1, q2 - q1 - 1);
                idx++;
            }
        }
    }
    {
        std::istringstream in(slurp(k.bank_dir + "/SBANK.ASM"));
        std::string line;
        while (std::getline(in, line)) {
            int n; char name[128];
            if (sscanf(line.c_str(), "* Sequence %d \"%127[^\"]\"", &n, name) == 2 && n >= 0 && (size_t)n < ns && k.seq[n].empty())
                k.seq[n] = name;
        }
    }
    k.dir = f;
    k.loaded = true;
    kit = std::move(k);
    return true;
}
