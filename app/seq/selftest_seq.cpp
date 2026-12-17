// selftest_seq.cpp - the Sequence Editor's part of `gems --selftest`.
//
// Runs after the main self-test (selftest.cpp hands over at its last step) and
// works through the same functions the panel calls (app/seq/seqedit.h):
//   - SHIP reopened and saved unedited: byte-identical to the kit's files;
//   - a scratch sequence: notes added, dragged (one undo step), resized, deleted;
//     every non-note opcode inserted and found in the compiled driver bytes;
//     the limits refused (range, loop depth, channel gap);
//   - a timing sequence played by the driver: each FM key-on is seen while the
//     playhead read from the driver's channel blocks is at the note's time;
//     an edit beyond the driver's read window is heard without a restart, one
//     that moves bytes it is reading restarts it;
//   - recording a note through the keyboard path, quantized;
//   - a MIDI file written here, imported, exported and imported again;
//   - screenshots of the piano roll and the event list;
//   - undo of everything gives back SHIP's exact bytes, saved again identically.
#define NOMINMAX
#include "imgui.h"
#include "../selftest.h"
#include "seqedit.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

void sequence_editor_show(int view, int select_notes);     // panels/sequence_editor.cpp

namespace fs = std::filesystem;

namespace {

std::vector<uint8_t> rd(const std::string &path)
{
    size_t n = 0;
    uint8_t *b = gems_read_file(path.c_str(), &n);
    std::vector<uint8_t> v;
    if (b) { v.assign(b, b + n); free(b); }
    return v;
}

const char *kFiles[] = { "SHIP.MOD", "PATCH.BNK", "ENVELOPE.BNK", "SEQUENCE.BNK", "SAMPLE.BNK", "SEQ0", "SEQ1" };

int save_compare(App &a, const std::string &dir, const std::string &music)
{
    fs::remove_all(dir);
    fs::create_directories(dir);
    if (!app_save_as(a, dir)) return -1;
    int same = 0;
    for (auto f : kFiles) {
        auto x = rd(dir + "/" + f), y = rd(music + "/" + f);
        same += !x.empty() && x == y;
    }
    return same;
}

std::vector<uint8_t> packed(const App &a)
{
    std::vector<uint8_t> v;
    const gems_model *m = app_model(const_cast<App &>(a));
    if (!m) return v;
    gems_packed p;
    gems_pack(m, nullptr, &p);
    const uint8_t *b[4] = { p.patches, p.envelopes, p.sequences, p.samples };
    size_t n[4] = { p.patches_len, p.envelopes_len, p.sequences_len, p.samples_len };
    for (int i = 0; i < 4; i++) v.insert(v.end(), b[i], b[i] + n[i]);
    gems_packed_free(&p);
    return v;
}

// ---- a small Standard MIDI File, written here ----
struct Trk {
    std::vector<uint8_t> b;
    uint32_t last = 0;
    void ev(uint32_t t, std::initializer_list<uint8_t> bytes)
    {
        uint32_t d = t - last;
        last = t;
        uint8_t tmp[5]; int n = 0;
        tmp[n++] = d & 0x7F;
        while (d >>= 7) tmp[n++] = 0x80 | (d & 0x7F);
        while (n) b.push_back(tmp[--n]);
        b.insert(b.end(), bytes);
    }
};
void be32(std::vector<uint8_t> &v, uint32_t x) { for (int i = 3; i >= 0; i--) v.push_back((uint8_t)(x >> (8 * i))); }
std::vector<uint8_t> test_midi()
{
    Trk t0, t1, t2;
    t0.ev(0, { 0xFF, 0x51, 3, 0x07, 0xA1, 0x20 });           // 120 bpm
    t0.ev(0, { 0xFF, 0x2F, 0 });
    t1.ev(0, { 0xC0, 5 });
    t1.ev(0, { 0xB0, 7, 100 });
    t1.ev(0, { 0x90, 60, 100 });
    t1.ev(96, { 0x80, 60, 0 });
    t1.ev(96, { 0x90, 64, 90 });
    t1.ev(144, { 64, 0 });                                    // running status, velocity-0 off
    t1.ev(144, { 0xE0, 0x00, 0x50 });                         // bend up
    t1.ev(192, { 0x90, 67, 80 });
    t1.ev(384, { 0x80, 67, 0 });
    t1.ev(384, { 0xFF, 0x2F, 0 });
    t2.ev(0, { 0x99, 36, 110 });
    t2.ev(24, { 0x89, 36, 0 });
    t2.ev(96, { 0x99, 38, 110 });
    t2.ev(120, { 0x89, 38, 0 });
    t2.ev(120, { 0xFF, 0x2F, 0 });
    std::vector<uint8_t> f = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 3, 0, 96 };
    for (Trk *t : { &t0, &t1, &t2 }) {
        f.insert(f.end(), { 'M', 'T', 'r', 'k' });
        be32(f, (uint32_t)t->b.size());
        f.insert(f.end(), t->b.begin(), t->b.end());
    }
    return f;
}

// Opcode bytes at the token starts of one compiled channel.
std::vector<uint8_t> opcodes(const std::vector<uint8_t> &bank, int seq, int ch)
{
    std::vector<uint8_t> out;
    ChanCode c;
    if (!seq_bank_channel(bank, seq, ch, c)) return out;
    for (size_t k = 0; k < c.len; k++)
        if (c.time_at[k] != UINT32_MAX) out.push_back(bank[c.start + k]);
    return out;
}

struct KeyOn { double raw_prev, raw; int block, fnum; };

struct St {
    int step = 0;
    double t = 0, t_step = 0;
    std::string music, out;
    size_t undo0 = 0;
    std::vector<uint8_t> bytes0;
    int scratch = -1, timing = -1;
    // timing
    std::vector<uint32_t> note_t;
    std::vector<KeyOn> keyons;
    bool key_prev[6] = {};
    double raw_prev = 0;
    bool live_done = false;
    unsigned long restarts0 = 0;
    size_t last_note = 0;
    int sbpt = -1;
    double max_err = 0, max_gap = 0;
    // recording
    int rec_phase = 0;
    size_t shots0 = 0;
} T;

void note(SelfTest &s, const char *fmt, ...)
{
    char b[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    s.notes.push_back(std::string("seq: ") + b);
}

// ---------------------------------------------------------------------------

void edits(SelfTest &s, App &a)
{
    gems_model *m = app_model(a);
    int slot = seq_new(a, -1, "Scratch");
    T.scratch = slot;
    s.check(slot >= 0 && gems_seq_used(app_model(a), slot), "seq: New makes a sequence in a free slot (" + std::to_string(slot) + ")");
    if (slot < 0) return;
    m = app_model(a);
    // notes
    long i0 = seq_add_note(a, slot, 0, 0, 60, 100, 12);
    long i1 = seq_add_note(a, slot, 24, 0, 64, 100, 12);
    long i2 = seq_add_note(a, slot, 48, 0, 67, 100, 12);
    SeqData d = seq_get(*m, slot);
    s.check(i0 >= 0 && i1 >= 0 && i2 >= 0 && d.ev.size() == 3 && d.ev[2].d1 == 67 && d.ev[2].time == 48 && d.ev[2].dur == 12,
            "seq: three notes added where clicked");
    // a drag: many moves with one key make one undo step; moved relative to the original
    size_t u0 = a.undo_stack.size();
    uint64_t key = edit_key(slot, 900, 1);
    std::vector<size_t> sel;
    for (int k = 1; k <= 6; k++) seq_drag_move(a, slot, d, { 1 }, sel, k * 2, k == 6 ? 2 : 1, key);
    app_end_gesture(a);
    SeqData d2 = seq_get(*m, slot);
    s.check(a.undo_stack.size() == u0 + 1, "seq: a six-step drag of a note is one undo step");
    s.check(sel.size() == 1 && d2.ev[sel[0]].time == 36 && d2.ev[sel[0]].d1 == 66, "seq: the dragged note ends 12 later and 2 semitones up (time " +
            (sel.empty() ? std::string("?") : std::to_string(d2.ev[sel[0]].time)) + ")");
    // resize
    u0 = a.undo_stack.size();
    key = edit_key(slot, 900, 2);
    for (int k = 1; k <= 4; k++) seq_drag_resize(a, slot, d2, sel, k * 3, 1, key);
    app_end_gesture(a);
    SeqData d3 = seq_get(*m, slot);
    s.check(a.undo_stack.size() == u0 + 1 && d3.ev[sel[0]].dur == 24, "seq: resizing by drag: length 12 -> 24 in one undo step");
    // delete
    s.check(seq_delete(a, slot, { 0 }) && seq_get(*m, slot).ev.size() == 2, "seq: delete removes the note");

    // every non-note opcode
    int n_ok = 0, n_ins = 0;
    std::string missing;
    for (int k = 1; k < kNumInsertable; k++) {
        gems_op op = op_default(kInsertable[k], (uint32_t)(12 * k), 0);
        if (op.kind == GEMS_OP_START_SEQ) op.a = slot;
        if (op.kind == GEMS_OP_SPECIAL) { op.a = 5; op.b = 10; }
        long at = seq_insert_op(a, slot, op);
        n_ins++;
        if (op.kind == GEMS_OP_IF && at >= 0) {        // an If guards the next event at its time
            gems_op g = op_default(GEMS_OP_STORE, op.time, 0);
            g.a = 3; g.b = 9;
            seq_insert_op(a, slot, g);
        }
        SeqData dd = seq_get(*app_model(a), slot);
        gems_op back;
        if (at >= 0) gems_event_decode(&dd.ev[(size_t)at], &back);
        if (at >= 0 && back.kind == op.kind && back.a == op.a && back.time == op.time) n_ok++;
        else missing += std::string(" ") + op_info(op.kind).name + (at < 0 ? (" (" + g_seq_refusal + ")") : "");
    }
    s.check(n_ok == n_ins, "seq: each of the " + std::to_string(n_ins) + " non-note opcodes inserted and decodes back" + missing);
    SeqData dd = seq_get(*app_model(a), slot);
    int errors = 0;
    for (auto &p : seq_check(dd)) errors += p.error;
    s.check(errors == 0, "seq: the scratch sequence has no errors by the checker");
    gems_packed p;
    int pr = gems_pack(app_model(a), nullptr, &p);
    std::vector<uint8_t> bank(p.sequences, p.sequences + p.sequences_len);
    gems_packed_free(&p);
    s.check(pr == 0, "seq: the model with the scratch sequence packs");
    std::vector<uint8_t> ops = opcodes(bank, slot, 0);
    const uint8_t want[] = { 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F, 0x70, 0x71, 0x72 };
    std::string lacking;
    for (uint8_t w : want)
        if (std::find(ops.begin(), ops.end(), w) == ops.end()) { char b[8]; snprintf(b, sizeof b, " $%02X", w); lacking += b; }
    s.check(lacking.empty(), "seq: the compiled channel holds every opcode $61-$72 (" + std::to_string(ops.size()) + " tokens)" + lacking);

    // the limits
    size_t ue = a.undo_stack.size();
    gems_op bad = op_default(GEMS_OP_TEMPO, 0, 0);
    bad.a = 200;
    bool refused = seq_insert_op(a, slot, bad) < 0;
    s.check(refused && g_seq_refusal.find("40-167") != std::string::npos, "seq: tempo 200 refused: \"" + g_seq_refusal + "\"");
    bad = op_default(GEMS_OP_NOTE, 0, 0);
    bad.a = 5;
    s.check(seq_insert_op(a, slot, bad) < 0, "seq: pitch below C0 refused");
    refused = seq_add_note(a, slot, 0, 3, 60, 100, 6) < 0;
    s.check(refused, "seq: a note on channel 3 of a 1-channel sequence refused: \"" + g_seq_refusal + "\"");
    int depth = 0;
    for (int k = 0; k < 5; k++) {
        const gems_op l = op_default(GEMS_OP_LOOP_START, 300 + k, 0);
        if (seq_insert_op(a, slot, l) >= 0) depth++;
    }
    s.check(depth == 4, "seq: nested loops stop at the driver's 4 (" + std::to_string(depth) + " accepted): \"" + g_seq_refusal + "\"");
    s.check(a.undo_stack.size() == ue + 4, "seq: refused edits leave no undo step");
}

void build_timing(SelfTest &s, App &a)
{
    int slot = seq_new(a, -1, "Timing");
    T.timing = slot;
    if (slot < 0) { s.check(false, "seq: timing sequence created"); return; }
    seq_insert_op(a, slot, [] { gems_op o = op_default(GEMS_OP_PROGRAM, 0, 0); o.a = 1; return o; }());
    seq_insert_op(a, slot, op_default(GEMS_OP_TEMPO, 0, 0));
    T.note_t.clear();
    for (int k = 0; k < 5; k++) { seq_add_note(a, slot, 12 * k, 0, 60, 100, 6); T.note_t.push_back(12 * k); }
    // forty bends of 0 at time 60: bytes between the driver and the last note
    for (int k = 0; k < 40; k++) seq_insert_op(a, slot, op_default(GEMS_OP_PITCH_BEND, 60, 0));
    long last = seq_add_note(a, slot, 72, 0, 60, 100, 6);
    T.note_t.push_back(72);
    T.last_note = (size_t)last;
    SeqData d = seq_get(*app_model(a), slot);
    int errors = 0;
    for (auto &p : seq_check(d)) errors += p.error;
    s.check(last >= 0 && errors == 0 && d.ev.size() == 48, "seq: timing sequence built (" + std::to_string(d.ev.size()) + " events)");
}

void midi_roundtrip(SelfTest &s, App &a)
{
    std::string path = T.out + "/test.mid";
    std::vector<uint8_t> f = test_midi();
    FILE *fp = fopen(path.c_str(), "wb");
    if (fp) { fwrite(f.data(), 1, f.size(), fp); fclose(fp); }
    MidiImport mi;
    std::string err;
    bool ok = seq_import_midi(a, path, -1, true, mi, err);
    s.check(ok, "seq: MIDI file (format 1, 3 tracks) imported" + (ok ? "" : ": " + err));
    if (!ok) return;
    SeqData d = seq_get(*app_model(a), mi.slot);
    int notes = 0, prog = 0, tempo = 0, vol = 0, bend = 0;
    bool times = true;
    for (auto &e : d.ev) {
        gems_op o;
        gems_event_decode(&e, &o);
        notes += o.kind == GEMS_OP_NOTE;
        prog += o.kind == GEMS_OP_PROGRAM && o.a == 5;
        tempo += o.kind == GEMS_OP_TEMPO && o.a == 120;
        vol += o.kind == GEMS_OP_VOLUME && o.a == 100;
        bend += o.kind == GEMS_OP_PITCH_BEND;
        if (o.kind == GEMS_OP_NOTE && o.a == 64) times &= o.time == 24 && o.dur == 12 && o.channel == 0;
        if (o.kind == GEMS_OP_NOTE && o.a == 67) times &= o.time == 48 && o.dur == 48;
        if (o.kind == GEMS_OP_NOTE && o.a == 38) times &= o.time == 24 && o.dur == 6 && o.channel == 1;
    }
    char b[200];
    snprintf(b, sizeof b, "seq: import maps notes %d/5, program 5, tempo 120, volume 100, a bend, drums to channel 1, times in 1/24 beat", notes);
    s.check(notes == 5 && prog == 1 && tempo == 1 && vol == 1 && bend == 1 && times && seq_driver_channels(d) == 2, b);
    std::string out = T.out + "/roundtrip.mid";
    ok = seq_export_midi(a, mi.slot, out, err);
    MidiImport mi2;
    ok = ok && seq_import_midi(a, out, -1, true, mi2, err);
    SeqData d2 = ok ? seq_get(*app_model(a), mi2.slot) : SeqData();
    bool same = ok && d2.ev.size() == d.ev.size();
    for (size_t i = 0; same && i < d.ev.size(); i++) same = ev_same(d.ev[i], d2.ev[i]);
    bool code = same;
    for (int c = 0; code && c < 2; c++) code = seq_compile(d, c) == seq_compile(d2, c);
    s.check(same && code, "seq: exported to MIDI and imported again: the same " + std::to_string(d.ev.size()) + " events and driver bytes" + (ok ? "" : ": " + err));
    note(s, "MIDI import report: %s", mi.report.c_str());
}

}  // namespace

// Called by selftest_tick once the main self-test is through; sets s.done.
void selftest_seq_tick(SelfTest &s, App &a, double dt)
{
    T.t += dt;
    auto next = [&](double wait) { if (T.t - T.t_step >= wait) { T.step++; T.t_step = T.t; return true; } return false; };
    ImGui::SetWindowFocus("Sequence Editor");
    const engine_meters &mt = a.meters;

    switch (T.step) {
    case 0: {
        T.music = s.kit + "/SHIP/MUSIC";
        T.out = s.out_dir + "/seq";
        fs::create_directories(T.out);
        app_stop_all(a);
        app_all_notes_off(a);
        bool ok = app_open_path(a, T.music + "/SHIP.MOD");
        s.check(ok && app_model(a), "seq: reopened SHIP");
        if (!ok) { s.done = true; return; }
        int same = save_compare(a, T.out + "/unedited", T.music);
        s.check(same == 7, "seq: unedited SHIP saved: byte-identical (" + std::to_string(same) + " of 7 files)");
        T.undo0 = a.undo_stack.size();
        T.bytes0 = packed(a);
        T.restarts0 = g_seq_restarts;
        edits(s, a);
        build_timing(s, a);
        T.step = 1; T.t_step = T.t;
        return;
    }
    case 1:     // let the driver settle, then play the timing sequence
        if (next(0.15)) {
            T.restarts0 = g_seq_restarts;
            for (auto &k : T.key_prev) k = false;
            T.keyons.clear();
            T.raw_prev = 0;
            app_play_seq(a, T.timing);
        }
        return;
    case 2: {
        SeqPlayhead ph = seq_playhead(a, T.timing, seq_now());
        if (mt.seq_sbpt > 0) T.sbpt = mt.seq_sbpt;
        for (int c = 0; c < 6; c++) {
            bool on = mt.fm_key[c] != 0;
            if (on && !T.key_prev[c] && ph.active) {
                int part = c / 3, r = c % 3;
                int a4 = mt.fm_reg[part][0xA4 + r], a0 = mt.fm_reg[part][0xA0 + r];
                T.keyons.push_back({ T.raw_prev, ph.raw, (a4 >> 3) & 7, ((a4 & 7) << 8) | a0 });
            }
            T.key_prev[c] = on;
        }
        if (ph.active) T.raw_prev = ph.raw;
        // a live edit beyond the driver's read window: the last note up an octave
        if (!T.live_done && ph.active && ph.raw >= 6) {
            T.live_done = true;
            gems_op o;
            SeqData d = seq_get(*app_model(a), T.timing);
            gems_event_decode(&d.ev[T.last_note], &o);
            o.a = 72;
            long r = seq_set_event(a, T.timing, T.last_note, o, 0);
            s.check(r >= 0 && g_seq_restarts == T.restarts0, "seq: editing a note ahead of the driver while it plays needs no restart");
        }
        if (T.t - T.t_step > 3.0 || (T.t - T.t_step > 0.5 && !ph.active)) { T.step++; T.t_step = T.t; }
        return;
    }
    case 3: {
        size_t n = std::min(T.keyons.size(), T.note_t.size());
        int hits = 0;
        for (size_t i = 0; i < n; i++) {
            double tt = T.note_t[i];
            double err = std::fabs(T.keyons[i].raw - tt);
            T.max_err = std::max(T.max_err, err);
            T.max_gap = std::max(T.max_gap, T.keyons[i].raw - T.keyons[i].raw_prev);
            hits += tt >= T.keyons[i].raw_prev - 1.0 && tt <= T.keyons[i].raw + 1.0;
        }
        {
            std::string dump;
            for (auto &k : T.keyons) { char x[48]; snprintf(x, sizeof x, " [%.2f..%.2f]", k.raw_prev, k.raw); dump += x; }
            note(s, "key-ons seen at playhead windows:%s", dump.c_str());
        }
        char b[300];
        snprintf(b, sizeof b, "seq: %d of %d FM key-ons seen while the driver's playhead was at the note's time (within 1 sub-beat of the frame's window)",
                 hits, (int)T.note_t.size());
        s.check(T.keyons.size() == T.note_t.size() && hits == (int)T.note_t.size(), b);
        note(s, "key-on vs playhead: worst |playhead - note time| %.2f sub-beats when the key-on was first seen; worst frame window %.2f sub-beats (at 48 sub-beats/s)", T.max_err, T.max_gap);
        if (T.keyons.size() == T.note_t.size()) {
            const KeyOn &f = T.keyons.front(), &l = T.keyons.back();
            s.check(l.block == f.block + 1 && l.fnum == f.fnum, "seq: the live-edited note sounded an octave up (block " + std::to_string(f.block) + " -> " + std::to_string(l.block) + ", same F-number)");
        }
        s.check(T.sbpt == 204, "seq: the driver's sub-beats-per-tick reads 204 at 120 bpm (" + std::to_string(T.sbpt) + ")");
        // an edit that moves bytes the driver reads: restart
        app_play_seq(a, T.timing);
        T.step++; T.t_step = T.t;
        return;
    }
    case 4:
        if (next(0.1)) {
            unsigned long r0 = g_seq_restarts;
            long i = seq_add_note(a, T.timing, 2, 0, 62, 100, 3);
            s.check(i >= 0 && g_seq_restarts == r0 + 1 && a.playing_seq == T.timing, "seq: inserting a note where the driver reads restarts the sequence cleanly");
            app_stop_seq(a);
            // recording into channel 1, quantized to 1/8
            seq_rec_begin(a, T.timing, 1, 0, 4, true, 12, 90, seq_now());
            T.rec_phase = 0;
        }
        return;
    case 5: {
        SeqPlayhead ph = seq_playhead(a, T.timing, seq_now());
        seq_rec_frame(a, seq_now());
        if (T.rec_phase == 0 && ph.active && ph.time >= 9) { app_note_on(a, 72); T.rec_phase = 1; }
        if (T.rec_phase == 1 && ph.active && ph.time >= 34) { app_note_off(a, 72); T.rec_phase = 2; }
        if (T.rec_phase == 2 && ph.active && ph.time >= 44) {
            size_t u0 = a.undo_stack.size();
            std::vector<size_t> sel;
            bool ok = seq_rec_end(a, &sel);
            SeqData d = seq_get(*app_model(a), T.timing);
            bool right = ok && sel.size() == 1 && d.ev[sel[0]].d1 == 72 && d.ev[sel[0]].channel == 1 && d.ev[sel[0]].time == 12 && d.ev[sel[0]].dur == 24;
            char b[200];
            snprintf(b, sizeof b, "seq: a note played during recording lands on channel 1 at 12 for 24 (got %u for %u), one undo step",
                     sel.empty() ? 0 : d.ev[sel[0]].time, sel.empty() ? 0 : d.ev[sel[0]].dur);
            s.check(right && a.undo_stack.size() == u0 + 1, b);
            T.step++; T.t_step = T.t;
        }
        if (T.t - T.t_step > 3.0) { note(s, "recording: phase %d, state %d, active %d, time %.1f", T.rec_phase, g_rec.state, (int)ph.active, ph.time); seq_rec_end(a, nullptr); s.check(false, "seq: recording finished in time"); T.step++; T.t_step = T.t; }
        return;
    }
    case 6:
        midi_roundtrip(s, a);
        // screenshots: SHIP's sequence 0 playing, a few notes selected
        a.sel_seq = 0;
        app_play_seq(a, 0);
        T.step++; T.t_step = T.t;
        return;
    case 7:
        if (next(0.1)) sequence_editor_show(0, 3);
        return;
    case 8:
        if (next(0.9)) { T.shots0 = s.shots.size(); s.shot_req = s.out_dir + "/shot_seq_roll.png"; }
        return;
    case 9:
        if (s.shots.size() > T.shots0) { sequence_editor_show(1, 1); T.step++; T.t_step = T.t; }
        return;
    case 10:
        if (next(0.2)) { T.shots0 = s.shots.size(); s.shot_req = s.out_dir + "/shot_seq_list.png"; }
        return;
    case 11:
        if (s.shots.size() > T.shots0) {
            app_stop_all(a);
            sequence_editor_show(0, 0);
            // undo everything: the exact bytes again, and an identical save
            app_end_gesture(a);
            int n = 0;
            while (a.undo_stack.size() > T.undo0 && n < 10000) { app_undo(a); n++; }
            std::vector<uint8_t> b = packed(a);
            s.check(b == T.bytes0, "seq: " + std::to_string(n) + " undos give back SHIP's packed banks byte for byte (" + std::to_string(b.size()) + " bytes)");
            int same = save_compare(a, T.out + "/undone", T.music);
            s.check(same == 7, "seq: and save byte-identical files again (" + std::to_string(same) + " of 7)");
            note(s, "driver restarts made by edits: %lu", g_seq_restarts);
            s.done = true;
        }
        return;
    }
}
