#include "kit.h"

extern "C" {
#include "../core/dcb.h"
}

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

bool file_exists(const std::string &p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0 && (st.st_mode & S_IFREG);
}

bool dir_exists(const std::string &p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0 && (st.st_mode & S_IFDIR);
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

bool find_driver(Kit &kit, const std::string &start, const std::string &hint, std::string &err)
{
    std::vector<std::string> cands;
    std::string d = start;
    for (int up = 0; up < 4 && !d.empty(); up++) {
        while (!d.empty() && (d.back() == '/' || d.back() == '\\')) d.pop_back();
        if (d.empty()) break;
        cands.push_back(d + "/Z80.ASM");
        cands.push_back(d + "/GEMS/Z80.ASM");
        size_t cut = d.find_last_of("/\\");
        if (cut == std::string::npos) break;
        d = d.substr(0, cut);
    }
    if (!hint.empty()) {
        cands.push_back(hint + "/GEMS/Z80.ASM");
        cands.push_back(hint + "/Z80.ASM");
    }
    for (const auto &c : cands) {
        if (!file_exists(c)) continue;
        std::vector<uint8_t> z;
        if (!load_dcb(c, z, err)) return false;
        kit.driver_path = c;
        kit.z80 = std::move(z);
        kit.loaded = true;
        return true;
    }
    err = "Z80.ASM (the GEMS driver) not found near " + start + ": open the GEMS kit folder once so it can be remembered";
    return false;
}

bool load_exported_banks(ExportedBanks &out, const std::string &folder, std::string &err)
{
    out.dir = folder;
    return load_dcb(folder + "/PBANK.ASM", out.patches, err) && load_dcb(folder + "/MBANK.ASM", out.envelopes, err) &&
           load_dcb(folder + "/SBANK.ASM", out.sequences, err) && load_dcb(folder + "/DBANK.ASM", out.samples, err);
}

void apply_exported_names(gems_model &m, const std::string &folder)
{
    {
        std::istringstream in(slurp(folder + "/PBANK.ASM"));
        std::string line;
        while (std::getline(in, line)) {
            int n; char name[128];
            if (sscanf(line.c_str(), "* Patch %d \"%127[^\"]\"", &n, name) == 2 && n >= 0 && n < GEMS_SLOTS && gems_patch_used(&m, n))
                gems_set_name(m.patch[n].name, sizeof m.patch[n].name, name);
        }
    }
    {
        std::istringstream in(slurp(folder + "/SBANK.INC"));
        std::string line;
        int idx = 0;
        // used sequences in slot order take the names in order
        while (std::getline(in, line)) {
            size_t q1 = line.find('\''), q2 = line.rfind('\'');
            if (line.find("dc.b") != std::string::npos && q1 != std::string::npos && q2 > q1) {
                while (idx < GEMS_SLOTS && !gems_seq_used(&m, idx)) idx++;
                if (idx < GEMS_SLOTS) gems_set_name(m.seq[idx++].name, sizeof m.seq[0].name, line.substr(q1 + 1, q2 - q1 - 1).c_str());
            }
        }
    }
}
