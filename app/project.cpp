// project.cpp - the project (gems_model), files, undo and the live push of edits to the driver.
#define NOMINMAX
#include "app.h"
#include "kit.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

// ---- small helpers ----

static double now_ms()
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return c.QuadPart * 1000.0 / f.QuadPart;
}

static std::string base_name(const std::string &p)
{
    size_t c = p.find_last_of("/\\");
    return c == std::string::npos ? p : p.substr(c + 1);
}

static bool ends_with_nocase(const std::string &s, const char *suffix)
{
    size_t n = strlen(suffix);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)s[s.size() - n + i]) != tolower((unsigned char)suffix[i])) return false;
    return true;
}

static std::string first_mod_in(const std::string &dir)
{
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "/*.MOD").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "";
    std::string name = fd.cFileName;
    FindClose(h);
    return dir + "/" + name;
}

unsigned long long edit_key(int a, int b, int c, int d)
{
    unsigned long long h = 1469598103934665603ULL;
    for (int v : { a, b, c, d }) { h ^= (unsigned long long)(unsigned)v + 0x9e3779b97f4a7c15ULL; h *= 1099511628211ULL; }
    return h ? h : 1;
}

gems_model *app_model(App &a) { return a.proj.open ? a.proj.model : nullptr; }

bool app_dirty(const App &a)
{
    return a.proj.open && (!a.save_valid || a.undo_stack.size() != a.save_point);
}

std::string app_title(const App &a)
{
    std::string t = "GEMS Reborn";
    if (a.proj.open) t += " - " + a.proj.name + (app_dirty(a) ? " *" : "");
    return t;
}

// ---- pushing edits to the driver ----

void app_push_banks(App &a, unsigned banks)
{
    gems_model *m = app_model(a);
    if (!m || !a.eng) return;
    gems_packed p;
    double t0 = now_ms();
    if (gems_pack(m, nullptr, &p) < 0) return;
    double ms = now_ms() - t0;
    a.pack_ms_last = ms;
    a.pack_ms_max = std::max(a.pack_ms_max, ms);
    a.pack_ms_total += ms;
    a.pack_count++;
    struct { const uint8_t *d; size_t n; gems_bank_id id; unsigned bit; } b[4] = {
        { p.patches, p.patches_len, GEMS_BANK_PATCHES, BANK_PATCHES },
        { p.envelopes, p.envelopes_len, GEMS_BANK_ENVELOPES, BANK_ENVELOPES },
        { p.sequences, p.sequences_len, GEMS_BANK_SEQUENCES, BANK_SEQUENCES },
        { p.samples, p.samples_len, GEMS_BANK_SAMPLES, BANK_SAMPLES } };
    for (int i = 0; i < 4; i++) {
        if (!(banks & b[i].bit)) continue;
        if (a.pushed[i].size() == b[i].n && (b[i].n == 0 || !memcmp(a.pushed[i].data(), b[i].d, b[i].n))) continue;
        a.pushed[i].assign(b[i].d, b[i].d + b[i].n);
        engine_set_bank(a.eng, b[i].id, b[i].d, b[i].n);
        a.push_count++;
    }
    gems_packed_free(&p);
}

// ---- undo ----

void app_edit(App &a, const char *label, unsigned banks, uint64_t key,
              std::function<void(gems_model &)> redo, std::function<void(gems_model &)> undo)
{
    gems_model *m = app_model(a);
    if (!m) return;
    app_ab_release(a);
    if (!a.redo_stack.empty()) {
        a.redo_stack.clear();
        if (a.save_point > a.undo_stack.size()) a.save_valid = false;     // the saved state was in the discarded branch
    }
    if (key && a.gesture_open && !a.undo_stack.empty() && a.undo_stack.back().key == key) {
        a.undo_stack.back().redo = redo;                 // same drag: keep the first undo, take the latest redo
        a.undo_stack.back().banks |= banks;
        redo(*m);
    } else {
        redo(*m);
        a.undo_stack.push_back({ label, banks, key, undo, redo });
        if (a.undo_stack.size() > 400) {
            a.undo_stack.erase(a.undo_stack.begin());
            if (a.save_point == 0) a.save_valid = false; else a.save_point--;
        }
    }
    a.gesture_open = key != 0;
    app_push_banks(a, banks);
}

void app_edit_patch(App &a, int slot, const char *label, uint64_t key, const std::function<void(gems_patch &)> &fn)
{
    gems_model *m = app_model(a);
    if (!m || slot < 0 || slot >= GEMS_SLOTS) return;
    gems_patch before = m->patch[slot], after = before;
    fn(after);
    if (!memcmp(&before, &after, sizeof before)) return;
    app_edit(a, label, BANK_PATCHES, key,
             [slot, after](gems_model &g) { g.patch[slot] = after; },
             [slot, before](gems_model &g) { g.patch[slot] = before; });
}

void app_edit_patches(App &a, const char *label, const std::function<void(gems_model &)> &fn)
{
    gems_model *m = app_model(a);
    if (!m) return;
    std::vector<gems_patch> before(m->patch, m->patch + GEMS_SLOTS), after;
    fn(*m);                                              // run on the live model to learn the result ...
    after.assign(m->patch, m->patch + GEMS_SLOTS);
    std::copy(before.begin(), before.end(), m->patch);   // ... then replay it through the undo machinery
    if (!memcmp(before.data(), after.data(), sizeof(gems_patch) * GEMS_SLOTS)) return;
    app_edit(a, label, BANK_PATCHES, 0,
             [after](gems_model &g) { std::copy(after.begin(), after.end(), g.patch); },
             [before](gems_model &g) { std::copy(before.begin(), before.end(), g.patch); });
}

void app_undo(App &a)
{
    gems_model *m = app_model(a);
    if (!m || a.undo_stack.empty()) return;
    app_ab_release(a);
    UndoEntry e = std::move(a.undo_stack.back());
    a.undo_stack.pop_back();
    e.undo(*m);
    app_push_banks(a, e.banks);
    a.message = "undo: " + e.label;
    a.redo_stack.push_back(std::move(e));
    a.gesture_open = false;
}

void app_redo(App &a)
{
    gems_model *m = app_model(a);
    if (!m || a.redo_stack.empty()) return;
    app_ab_release(a);
    UndoEntry e = std::move(a.redo_stack.back());
    a.redo_stack.pop_back();
    e.redo(*m);
    app_push_banks(a, e.banks);
    a.message = "redo: " + e.label;
    a.undo_stack.push_back(std::move(e));
    a.gesture_open = false;
}

void app_end_gesture(App &a) { a.gesture_open = false; }

void app_ab_toggle(App &a)
{
    gems_model *m = app_model(a);
    if (!m || a.ab_slot < 0) return;
    if (!a.ab_hearing_original) {
        a.ab_edited = m->patch[a.ab_slot];
        m->patch[a.ab_slot] = a.ab_original;
        a.ab_hearing_original = true;
    } else {
        m->patch[a.ab_slot] = a.ab_edited;
        a.ab_hearing_original = false;
    }
    app_push_banks(a, BANK_PATCHES);
}

void app_ab_release(App &a)
{
    if (a.ab_hearing_original) app_ab_toggle(a);
}

// ---- opening ----

// Makes `m` the open project.  `banks` (optional) are the exact bytes to start the driver with.
static bool attach(App &a, gems_model *m, const std::string &dir, const std::string &name, bool from_banks,
                   const ExportedBanks *banks)
{
    app_all_notes_off(a);
    if (a.midi) { midi_close(a.midi); a.midi = nullptr; }
    if (a.eng) { engine_destroy(a.eng); a.eng = nullptr; }
    if (a.proj.model) gems_model_free(a.proj.model);
    a.proj.model = m;
    a.proj.open = true;
    a.proj.dir = dir;
    a.proj.name = name;
    a.proj.from_banks = from_banks;
    a.undo_stack.clear(); a.redo_stack.clear();
    a.gesture_open = false; a.save_point = 0; a.save_valid = true;
    a.playing_seq = -1; a.paused = false; a.sel_seq = 0; a.sel_patch = 0;
    a.ab_slot = -1; a.ab_hearing_original = false;
    for (auto &v : a.pushed) v.clear();

    gems_packed p;
    if (gems_pack(m, nullptr, &p) < 0) { a.message = "out of memory"; return false; }
    gems_banks b = {};
    b.z80 = a.kit.z80.data();  b.z80_len = a.kit.z80.size();
    if (banks) {
        b.patches = banks->patches.data();     b.patches_len = banks->patches.size();
        b.envelopes = banks->envelopes.data(); b.envelopes_len = banks->envelopes.size();
        b.sequences = banks->sequences.data(); b.sequences_len = banks->sequences.size();
        b.samples = banks->samples.data();     b.samples_len = banks->samples.size();
    } else {
        b.patches = p.patches;     b.patches_len = p.patches_len;
        b.envelopes = p.envelopes; b.envelopes_len = p.envelopes_len;
        b.sequences = p.sequences; b.sequences_len = p.sequences_len;
        b.samples = p.samples;     b.samples_len = p.samples_len;
    }
    a.eng = engine_create(&b);
    const uint8_t *src[4] = { b.patches, b.envelopes, b.sequences, b.samples };
    const size_t len[4] = { b.patches_len, b.envelopes_len, b.sequences_len, b.samples_len };
    for (int i = 0; i < 4; i++) a.pushed[i].assign(src[i], src[i] + len[i]);
    gems_packed_free(&p);
    if (!a.eng) { a.message = "could not set up the machine (driver image too large?)"; return false; }
    a.router.e = a.eng;
    a.router.channel_override = a.midi_channel;
    engine_set_volume(a.eng, a.settings.volume);
    app_start_audio(a);
    for (int i = 0; i < GEMS_SLOTS; i++)
        if (gems_patch_used(m, i)) { a.sel_patch = i; break; }
    for (int i = 0; i < GEMS_SLOTS; i++)
        if (gems_seq_used(m, i)) { a.sel_seq = i; break; }
    app_select_patch(a, a.sel_patch);
    if (!a.settings.midi_device.empty())
        for (size_t i = 0; i < a.midi_names.size(); i++)
            if (a.midi_names[i] == a.settings.midi_device) { app_open_midi(a, (int)i); break; }
    return true;
}

static void remember_driver(App &a)
{
    const std::string &d = a.kit.driver_path;
    size_t pos = d.rfind("/GEMS/Z80.ASM");
    if (pos == std::string::npos) pos = d.rfind("\\GEMS\\Z80.ASM");
    if (pos != std::string::npos) a.settings.driver_dir = d.substr(0, pos);
}

void app_init_patch(gems_patch &p, int type, const char *name)
{
    gems_patch_new(&p, type, name);
    if (type == GEMS_PATCH_FM) {                         // a plain additive tone that makes sound at once
        gems_fm f;
        gems_fm_get(&p, &f);
        f.alg = 7; f.fb = 0; f.left = f.right = 1;
        for (auto &o : f.op) { o.mul = 1; o.tl = 24; o.ar = 31; o.d1r = 8; o.sl = 5; o.d2r = 0; o.rr = 8; o.enabled = 1; }
        f.op[1].mul = 2; f.op[2].mul = 3; f.op[3].mul = 4;
        f.op[1].tl = 40; f.op[2].tl = 50; f.op[3].tl = 60;
        gems_fm_set(&p, &f);
    } else if (type == GEMS_PATCH_PSG_TONE || type == GEMS_PATCH_PSG_NOISE) {
        gems_psg s;
        gems_psg_get(&p, &s);
        s.noise = type == GEMS_PATCH_PSG_NOISE ? 4 : 0;
        s.attack_rate = 32; s.attack_level = 0; s.decay_rate = 8; s.sustain_level = 6; s.release_rate = 16;
        gems_psg_set(&p, &s);
    }
}

bool app_new_project(App &a)
{
    std::string err;
    if (!a.kit.loaded && !find_driver(a.kit, a.settings.driver_dir, a.settings.driver_dir, err)) {
        a.message = err;
        return false;
    }
    gems_model *m = gems_model_new();
    if (!m) return false;
    app_init_patch(m->patch[0], GEMS_PATCH_FM, "Init FM");
    if (!attach(a, m, "", "Untitled", false, nullptr)) return false;
    a.message = "new project";
    return true;
}

bool app_open_path(App &a, const std::string &path_in)
{
    std::string path = path_in, err;
    for (auto &c : path) if (c == '\\') c = '/';
    while (path.size() > 1 && path.back() == '/') path.pop_back();

    std::string modpath, folder;
    bool banks_only = false;
    if (ends_with_nocase(path, ".mod") && file_exists(path)) {
        modpath = path;
        folder = path.substr(0, path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/'));
        if (folder.empty()) folder = ".";
    } else if (dir_exists(path)) {
        std::string cand[] = { path, path + "/SHIP/MUSIC" };
        for (const auto &d : cand) {
            std::string mod = first_mod_in(d);
            if (!mod.empty()) { modpath = mod; folder = d; break; }
            if (file_exists(d + "/PATCH.BNK")) { modpath = ""; folder = d; break; }
            if (file_exists(d + "/PBANK.ASM")) { folder = d; banks_only = true; break; }
        }
    }
    if (folder.empty()) {
        a.message = "no GEMS project (.MOD or PATCH.BNK) and no exported banks (PBANK.ASM...) in " + path_in;
        return false;
    }
    if (!find_driver(a.kit, folder, a.settings.driver_dir, err)) {
        if (!a.kit.loaded) { a.message = err; return false; }      // keep an earlier driver if we have one
    }
    remember_driver(a);

    gems_model *m = gems_model_new();
    if (!m) return false;
    bool ok;
    if (banks_only) {
        ExportedBanks eb;
        if (!load_exported_banks(eb, folder, err)) { gems_model_free(m); a.message = err; return false; }
        int r = gems_unpack(m, eb.patches.data(), eb.patches.size(), eb.envelopes.data(), eb.envelopes.size(),
                            eb.sequences.data(), eb.sequences.size(), eb.samples.data(), eb.samples.size());
        if (r < 0) { gems_model_free(m); a.message = "cannot read the banks in " + folder; return false; }
        apply_exported_names(*m, folder);
        ok = attach(a, m, "", base_name(folder) + " (exported banks)", true, r ? &eb : nullptr);
        if (ok) a.message = r ? "opened exported banks; some do not repack identically, so edits rewrite them" : "opened exported banks (no editor files: use Save As)";
    } else {
        int r = gems_load_project(m, modpath.empty() ? folder.c_str() : modpath.c_str());
        if (r < 0) {
            gems_model_free(m);
            a.message = "cannot load the project in " + folder + " (code " + std::to_string(r) + ")";
            return false;
        }
        ok = attach(a, m, folder, modpath.empty() ? base_name(folder) : base_name(modpath), false, nullptr);
        if (ok) a.message = "opened " + (modpath.empty() ? folder : modpath);
    }
    if (ok) {
        a.settings.last_folder = path;
        a.settings.save();
    }
    return ok;
}

// ---- saving ----

static void backup_if_first(const std::string &file)
{
    if (file_exists(file) && !file_exists(file + ".bak"))
        CopyFileA(file.c_str(), (file + ".bak").c_str(), TRUE);
}

static std::string trimmed_name(const char *f, size_t n)
{
    std::string s(f, strnlen(f, n));
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
    return s;
}

static bool do_save(App &a, const std::string &folder_in)
{
    gems_model *m = app_model(a);
    if (!m) return false;
    app_ab_release(a);
    std::string folder = folder_in;
    for (auto &c : folder) if (c == '\\') c = '/';
    while (folder.size() > 1 && folder.back() == '/') folder.pop_back();
    if (!dir_exists(folder)) CreateDirectoryA(folder.c_str(), nullptr);
    if (!dir_exists(folder)) { a.message = "cannot create " + folder; return false; }

    // the first time a file is about to be overwritten, keep the original beside it as NAME.bak
    char pn[128], en[128], sn[128], dn[128];
    gems_mod_bank_names(m, pn, en, sn, dn, sizeof pn);
    std::string files[] = { m->mod_file[0] ? m->mod_file : "SOUND.MOD", pn, en, sn, dn };
    for (auto &f : files) backup_if_first(folder + "/" + f);
    for (int i = 0; i < GEMS_SLOTS; i++)
        if (gems_seq_used(m, i)) backup_if_first(folder + "/SEQ" + std::to_string(i));

    int r = gems_save_project(m, folder.c_str());
    if (r < 0) { a.message = "save failed (code " + std::to_string(r) + ") in " + folder; return false; }
    for (int i = 0; i < GEMS_SLOTS; i++) {          // sample files: write any that are missing or that the Sample Editor changed
        const gems_sample &s = m->sample[i];
        if (!gems_sample_used(m, i) || !s.data) continue;
        std::string f = trimmed_name(s.file, sizeof s.file);
        if (f.empty()) continue;
        std::string path = folder + "/" + f;
        bool write = !file_exists(path);
        if (!write) {                               // an existing file is only replaced when its bytes differ (the original goes to .bak first)
            size_t n = 0;
            uint8_t *old = gems_read_file(path.c_str(), &n);
            write = !old || n != s.data_len || (n && memcmp(old, s.data, n));
            free(old);
            if (write) backup_if_first(path);
        }
        if (write) gems_save_sample(m, i, path.c_str());
    }
    a.proj.dir = folder;
    a.proj.from_banks = false;
    a.proj.name = m->mod_file[0] ? m->mod_file : "SOUND.MOD";
    a.save_point = a.undo_stack.size();
    a.save_valid = true;
    a.gesture_open = false;
    a.settings.last_folder = folder;
    a.settings.save();
    a.message = "saved to " + folder;
    return true;
}

bool app_save(App &a)
{
    if (!app_model(a)) return false;
    if (a.proj.dir.empty()) { a.want_save_as = true; return false; }
    return do_save(a, a.proj.dir);
}

bool app_save_as(App &a, const std::string &folder) { return do_save(a, folder); }

bool app_export(App &a, const std::string &folder_in)
{
    gems_model *m = app_model(a);
    if (!m) return false;
    std::string folder = folder_in;
    if (!dir_exists(folder)) CreateDirectoryA(folder.c_str(), nullptr);
    int r = gems_write_exports(m, nullptr, folder.c_str());
    a.message = r < 0 ? "export failed (code " + std::to_string(r) + ")" : "exported banks to " + folder;
    return r >= 0;
}

// ---- confirm before discarding ----

void app_request_new(App &a)
{
    if (app_dirty(a)) { a.pending = Pending::New; return; }
    app_new_project(a);
}

void app_request_open(App &a, const std::string &path)
{
    if (app_dirty(a)) { a.pending = Pending::Open; a.pending_path = path; return; }
    app_open_path(a, path);
}

void app_request_quit(App &a)
{
    if (app_dirty(a)) { a.pending = Pending::Quit; return; }
    a.quit = true;
}

void app_pending_proceed(App &a)
{
    Pending p = a.pending;
    a.pending = Pending::None;
    if (p == Pending::New) app_new_project(a);
    else if (p == Pending::Open) app_open_path(a, a.pending_path);
    else if (p == Pending::Quit) a.quit = true;
}

void app_pending_cancel(App &a) { a.pending = Pending::None; }
