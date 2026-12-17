#define NOMINMAX
#include "selftest.h"
#include "kit.h"

extern "C" {
#include "../core/dcb.h"
}

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace fs = std::filesystem;
void selftest_seq_tick(SelfTest &s, App &a, double dt);   // seq/selftest_seq.cpp

namespace {

std::vector<uint8_t> rd(const std::string &path)
{
    size_t n = 0;
    uint8_t *b = gems_read_file(path.c_str(), &n);
    std::vector<uint8_t> v;
    if (b) { v.assign(b, b + n); free(b); }
    return v;
}

bool same_file(const std::string &x, const std::string &y)
{
    if (!file_exists(x) || !file_exists(y)) return false;
    return rd(x) == rd(y);
}

int popcount_keys(const engine_meters &m)
{
    int n = 0;
    for (int i = 0; i < 6; i++) n += m.fm_key[i] != 0;
    return n;
}

// the TL register of the operator in slot $0C (operator 4) on the FM channel that is keyed on now
int keyed_tl(const App &a, int *chan = nullptr)
{
    for (int i = 0; i < 6; i++)
        if (a.meters.fm_key[i]) {
            if (chan) *chan = i;
            return a.meters.fm_reg[i / 3][0x4C + i % 3];
        }
    return -1;
}

const char *kProjectFiles[] = { "SHIP.MOD", "PATCH.BNK", "ENVELOPE.BNK", "SEQUENCE.BNK", "SAMPLE.BNK", "SEQ0", "SEQ1" };

// Everything that needs no audio: the model against the kit's exports, saving and reloading.
void file_checks(SelfTest &s, App &a)
{
    std::string music = s.kit + "/SHIP/MUSIC";
    std::string out = s.out_dir;
    a.settings.driver_dir = s.kit;
    gems_model *m = app_model(a);
    s.check(m != nullptr && a.proj.open && !a.proj.from_banks, "SHIP opened as a project from its .MOD");
    if (!m) return;
    s.check(!app_dirty(a), "freshly opened project is not dirty");

    // the packed banks equal the kit's exports byte for byte
    {
        gems_packed p;
        gems_pack(m, nullptr, &p);
        struct { const char *file; const uint8_t *d; size_t n; } banks[] = {
            { "PBANK.ASM", p.patches, p.patches_len }, { "MBANK.ASM", p.envelopes, p.envelopes_len },
            { "SBANK.ASM", p.sequences, p.sequences_len }, { "DBANK.ASM", p.samples, p.samples_len } };
        for (auto &b : banks) {
            size_t len = 0; int line = 0;
            uint8_t *k = dcb_load((music + "/" + b.file).c_str(), &len, &line);
            bool ok = k && len == b.n && !memcmp(k, b.d, len);
            s.check(ok, std::string("model-packed bank equals the kit's ") + b.file + " (" + std::to_string(b.n) + " bytes)");
            free(k);
        }
        gems_packed_free(&p);
    }

    // saving an unedited project writes the original bytes
    {
        std::string dir = out + "/st_unedited";
        fs::remove_all(dir);
        fs::create_directories(dir);
        bool saved = app_save_as(a, dir);
        int same = 0;
        for (auto f : kProjectFiles) same += same_file(dir + "/" + f, music + "/" + f);
        s.check(saved && same == 7, "unedited save is byte-identical to SHIP's .MOD, 4 banks and SEQ0/SEQ1 (" + std::to_string(same) + " of 7)");
        s.check(!app_dirty(a), "not dirty after Save As");
    }

    // overwrite a copy of the project: .bak of the originals, undo/redo and dirty flag, reload
    {
        std::string dir = out + "/st_bak";
        fs::remove_all(dir);
        fs::create_directories(dir);
        for (auto f : kProjectFiles) CopyFileA((music + "/" + f).c_str(), (dir + "/" + f).c_str(), FALSE);
        CopyFileA((music + "/EXPLODE.IFF").c_str(), (dir + "/EXPLODE.IFF").c_str(), FALSE);
        bool ok = app_open_path(a, dir + "/SHIP.MOD");
        s.check(ok && app_model(a) != nullptr, "opened a copy of the project from the output folder");
        m = app_model(a);
        if (!m) return;
        gems_patch before = m->patch[1];
        app_edit_patch(a, 1, "test edit", 0, [](gems_patch &p) { gems_fm f; gems_fm_get(&p, &f); f.op[3].tl = 77; f.alg = 5; gems_fm_set(&p, &f); });
        app_end_gesture(a);
        s.check(app_dirty(a), "an edit makes the project dirty");
        s.check(app_save(a), "Save over the project's own folder");
        s.check(!app_dirty(a), "Save clears the dirty flag");
        int baks = 0, orig = 0;
        for (auto f : kProjectFiles) {
            baks += file_exists(dir + "/" + f + ".bak");
            orig += same_file(dir + "/" + f + ".bak", music + "/" + f);
        }
        s.check(baks == 7 && orig == 7, "first overwrite keeps each original as .bak (" + std::to_string(orig) + " of 7 identical)");
        s.check(!same_file(dir + "/PATCH.BNK", music + "/PATCH.BNK"), "PATCH.BNK on disk now differs from the original");
        app_undo(a);
        s.check(app_dirty(a), "undo after a save is dirty again");
        s.check(!memcmp(&m->patch[1], &before, sizeof before), "undo restores the patch bytes exactly");
        app_redo(a);
        s.check(!app_dirty(a), "redo back to the saved state is clean");
        app_undo(a);
        app_save(a);
        int still = 0;
        for (auto f : kProjectFiles) still += same_file(dir + "/" + f + ".bak", music + "/" + f);
        s.check(still == 7, "second save leaves the .bak files alone");
        s.check(same_file(dir + "/PATCH.BNK", music + "/PATCH.BNK") && same_file(dir + "/SHIP.MOD", music + "/SHIP.MOD"),
                "after undo + save the files are the originals again");

        // an edit, save to a new folder, reload: same model bytes
        app_edit_patch(a, 1, "test edit 2", 0, [](gems_patch &p) { gems_fm f; gems_fm_get(&p, &f); f.op[0].ar = 12; f.fb = 3; f.op[2].dt = 6; gems_fm_set(&p, &f); });
        app_edit_patch(a, 20, "test edit 3", 0, [](gems_patch &p) { gems_psg g; gems_psg_get(&p, &g); g.attack_rate = 99; g.release_rate = 7; gems_psg_set(&p, &g); });
        std::string dir2 = out + "/st_reload";
        fs::remove_all(dir2);
        fs::create_directories(dir2);
        for (auto f : { "EXPLODE.IFF" }) CopyFileA((music + "/" + f).c_str(), (dir2 + "/" + f).c_str(), FALSE);
        bool sv = app_save_as(a, dir2);
        gems_model *m2 = gems_model_new();
        int r = gems_load_project(m2, (dir2 + "/SHIP.MOD").c_str());
        bool eq = sv && r == 0;
        static uint8_t b1[GEMS_ENV_BNK_SIZE], b2[GEMS_ENV_BNK_SIZE];
        if (eq) {
            gems_write_patch_bank(m, b1); gems_write_patch_bank(m2, b2);
            eq = !memcmp(b1, b2, GEMS_PATCH_BNK_SIZE);
            gems_write_env_bank(m, b1); gems_write_env_bank(m2, b2);
            eq = eq && !memcmp(b1, b2, GEMS_ENV_BNK_SIZE);
            gems_write_seq_bank(m, b1); gems_write_seq_bank(m2, b2);
            eq = eq && !memcmp(b1, b2, GEMS_SEQ_BNK_SIZE);
            gems_write_sample_bank(m, b1); gems_write_sample_bank(m2, b2);
            eq = eq && !memcmp(b1, b2, GEMS_SAMPLE_BNK_SIZE);
            for (int i = 0; i < GEMS_SLOTS && eq; i++) {
                if (!gems_seq_used(m, i)) continue;
                size_t l1, l2;
                uint8_t *e1 = gems_write_seq_events(&m->seq[i], &l1), *e2 = gems_write_seq_events(&m2->seq[i], &l2);
                eq = e1 && e2 && l1 == l2 && !memcmp(e1, e2, l1);
                free(e1); free(e2);
            }
        }
        s.check(eq, "edited project saved to a new folder and reloaded has the same model bytes");
        gems_model_free(m2);
    }

    // exported banks only (no editor files): opens through gems_unpack with names
    {
        std::string dir = out + "/st_banks";
        fs::remove_all(dir);
        fs::create_directories(dir);
        for (auto f : { "PBANK.ASM", "MBANK.ASM", "SBANK.ASM", "DBANK.ASM", "SBANK.INC" })
            CopyFileA((music + "/" + f).c_str(), (dir + "/" + f).c_str(), FALSE);
        bool ok = app_open_path(a, dir);
        m = app_model(a);
        s.check(ok && m && a.proj.from_banks && !strcmp(m->patch[1].name, "NEGFEED1.FM"),
                "exported banks open through gems_unpack, names taken from the comments");
        s.check(m && !a.proj.dir.empty() == false, "an exported-banks project has no folder to save over");
    }

    // back to the real thing for the live tests
    a.settings.persist = false;
    app_open_path(a, music + "/SHIP.MOD");
    s.check(app_model(a) && !app_dirty(a), "reopened SHIP for the live tests");
}

}  // namespace

void selftest_tick(SelfTest &s, App &a, double dt)
{
    s.t += dt;
    s.frames++;
    const engine_meters &m = a.meters;
    s.peak = std::max(s.peak, std::max(m.peak_l, m.peak_r));
    int keys = popcount_keys(m);
    if (!app_model(a)) return;

    auto at = [&](int step, double t) { if (s.step == step && s.t >= t) { s.step++; return true; } return false; };

    // (s.t = -0.35: let the freshly started driver boot before the first note)
    if (at(0, 0.0)) { file_checks(s, a); s.t = -0.35; return; }

    // (a) a note through the keyboard path; edit a parameter as a slider drag would; the driver's registers follow
    if (at(1, 0.4)) { app_select_channel(a, 8); app_select_patch(a, 1); app_note_on(a, 60); }
    if (at(2, 0.55)) {
        s.tl_before = keyed_tl(a);
        s.key_ui = std::max(s.key_ui, keys);
        app_note_off(a, 60);
    }
    if (at(3, 0.65)) {
        // twenty edits in one frame, all with the same key, as a drag makes them
        const gems_model *mm = app_model(a);
        gems_fm f;
        gems_fm_get(&mm->patch[1], &f);
        int base = f.op[3].tl;
        s.tl_target = base + 25;
        size_t undo0 = a.undo_stack.size();
        unsigned long n0 = a.pack_count;
        double ms0 = a.pack_ms_total;
        for (int i = 1; i <= 25; i++)
            app_edit_patch(a, 1, "total level", edit_key(1, 24, 3, 7), [&](gems_patch &p) { gems_fm g; gems_fm_get(&p, &g); g.op[3].tl = base + i; gems_fm_set(&p, &g); });
        s.check(a.undo_stack.size() == undo0 + 1, "25 edits of one slider drag make one undo step");
        char buf[160];
        snprintf(buf, sizeof buf, "repack + live push per edit: %.3f ms average over %lu edits, %.3f ms worst", (a.pack_ms_total - ms0) / (a.pack_count - n0), a.pack_count - n0, a.pack_ms_max);
        s.notes.push_back(buf);
        s.saved_patch = mm->patch[1];
        app_end_gesture(a);
    }
    if (at(4, 0.75)) app_note_on(a, 60);
    if (at(5, 0.9)) {
        s.tl_after = keyed_tl(a);
        app_note_off(a, 60);
        s.check(s.tl_before >= 0 && s.tl_after == s.tl_before + 25, "driver's TL register for the test note moved by exactly the edit (" + std::to_string(s.tl_before) + " -> " + std::to_string(s.tl_after) + ")");
        app_undo(a);                                  // (b)
        gems_patch orig = app_model(a)->patch[1];
        s.check(memcmp(&orig, &s.saved_patch, sizeof orig) != 0, "undo changed the patch");
    }
    if (at(6, 1.0)) app_note_on(a, 60);
    if (at(7, 1.15)) {
        s.tl_undone = keyed_tl(a);
        app_note_off(a, 60);
        s.check(s.tl_undone == s.tl_before, "after undo the driver plays the original register value again (" + std::to_string(s.tl_undone) + ")");
    }
    // the same note as MIDI bytes, as the winmm callback would feed them
    if (at(8, 1.25)) {
        midi_router_feed(&a.router, 0xC9, 3, 0);
        midi_router_feed(&a.router, 0x99, 67, 100);
        midi_router_feed(&a.router, 0xE9, 0, 96);
    }
    if (s.step == 9) s.key_midi = std::max(s.key_midi, keys);
    if (at(9, 1.45)) {
        s.key_midi = std::max(s.key_midi, keys);
        midi_router_feed(&a.router, 0xB9, 64, 127);
        midi_router_feed(&a.router, 0x89, 67, 0);
        midi_router_feed(&a.router, 0xB9, 64, 0);
        midi_router_feed(&a.router, 0xE9, 0, 64);
    }
    if (at(10, 1.55)) { s.fm_before_song = m.fm_writes; app_play_seq(a, 0); }
    if (s.step == 11) s.key_song = std::max(s.key_song, keys);
    if (at(11, 2.0)) s.fm_after_song = m.fm_writes;
    if (at(12, 2.05)) {
        s.dac_before = m.dac_writes;
        midi_router_feed(&a.router, 0xCF, 18, 0);
        midi_router_feed(&a.router, 0x9F, 60, 100);        // MIDI C4: the driver's note 48, sample 0
    }
    if (at(13, 2.5)) s.dac_after = m.dac_writes;

    // screenshots of the patch editor: an FM patch with a chord, then PSG patches
    if (at(14, 2.55)) {
        app_stop_all(a);
        app_select_channel(a, 8);
        app_select_patch(a, 1);
        app_note_on(a, 60); app_note_on(a, 64); app_note_on(a, 67);
    }
    if (at(15, 2.75)) s.shot_req = s.out_dir + "/shot_fm.png";
    if (s.step == 16 && s.shots.size() >= 1) {
        s.step++;
        app_all_notes_off(a);
        app_select_patch(a, 20);
        app_edit_patch(a, 20, "psg demo", 0, [](gems_patch &p) { gems_psg g; gems_psg_get(&p, &g); g.attack_rate = 40; g.attack_level = 1; g.decay_rate = 6; g.sustain_level = 7; g.release_rate = 10; gems_psg_set(&p, &g); });
        s.t = 2.8;
    }
    if (at(17, 3.0)) s.shot_req = s.out_dir + "/shot_psg.png";
    if (s.step == 18 && s.shots.size() >= 2) {
        s.step++;
        app_select_patch(a, 17);
        s.t = 3.0;
    }
    if (at(19, 3.2)) s.shot_req = s.out_dir + "/shot_noise.png";
    if (s.step == 20 && s.shots.size() >= 3) { s.step++; s.shot_req = s.out_dir + "/shot.png"; app_select_patch(a, 1); s.t = 3.2; }
    if (s.step == 21 && s.shots.size() >= 4) s.step++;           // then the sequence editor's tests, which set s.done
    if (s.step >= 22) selftest_seq_tick(s, a, dt);
}

int selftest_report(SelfTest &s, App &a)
{
    engine_stats st = {};
    if (a.eng) engine_get_stats(a.eng, &st);
    int fails = 0;
    s.check(s.frames >= 60, "frames rendered >= 60");
    s.check(st.callbacks > 20, "audio callbacks > 20");
    s.check(st.underruns <= 2, "underruns <= 2");
    s.check(s.peak > 0.02f, "audio level above silence");
    s.check(s.key_ui > 0, "keyboard notes reach the FM chip");
    s.check(s.key_midi > 0, "MIDI notes reach the FM chip");
    s.check(s.fm_after_song - s.fm_before_song > 100, "sequence 0 drives the FM chip");
    s.check(s.dac_after - s.dac_before > 500, "digital sample plays (MIDI note 60 -> sample 0)");
    for (auto &sh : s.shots) s.check(sh.ok && sh.variance > 200, "screenshot " + sh.path + " written and not blank");

    printf("frames rendered       %ld\n", s.frames);
    printf("audio device          %s, %d Hz, %d ch (%s)\n", st.device_name, st.device_rate, st.device_channels,
           st.low_latency ? "low-latency shared stream" : "standard shared stream");
    printf("audio callbacks       %lu\n", st.callbacks);
    printf("underruns             %lu\n", st.underruns);
    printf("buffer latency        %.1f ms queued (period %.1f ms, buffer %d frames)\n", st.buffer_ms, st.period_ms, st.buffer_frames);
    printf("peak level (source)   %.3f\n", s.peak);
    printf("FM writes             %lu  (song 0 added %lu in 0.45 s)\n", a.meters.fm_writes, s.fm_after_song - s.fm_before_song);
    printf("DAC writes            %lu  (sample note added %lu)\n", a.meters.dac_writes, s.dac_after - s.dac_before);
    printf("FM channels keyed     keyboard %d, MIDI %d, song %d (most at once)\n", s.key_ui, s.key_midi, s.key_song);
    printf("bank pushes           %lu (dropped commands %lu)\n", a.push_count, st.dropped);
    printf("repack                last %.3f ms, worst %.3f ms, average %.3f ms over %lu packs\n", a.pack_ms_last, a.pack_ms_max,
           a.pack_count ? a.pack_ms_total / a.pack_count : 0.0, a.pack_count);
    for (auto &n : s.notes) printf("%s\n", n.c_str());
    for (auto &sh : s.shots) printf("screenshot            %s %dx%d variance %.0f\n", sh.path.c_str(), sh.w, sh.h, sh.variance);
    printf("\n");
    for (auto &c : s.checks) {
        if (c.what.empty()) continue;
        printf("%s  %s\n", c.ok ? "ok  " : "FAIL", c.what.c_str());
        if (!c.ok) fails++;
    }
    printf(fails ? "\nself-test FAILED (%d)\n" : "\nself-test passed\n", fails);
    return fails ? 1 : 0;
}
