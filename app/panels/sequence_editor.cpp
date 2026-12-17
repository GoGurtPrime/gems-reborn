// sequence_editor.cpp - the Sequence Editor: the sequence list, a piano roll with
// opcode lanes above it, an event list of the same data, recording, and MIDI
// file import/export.
//
// Every edit goes through app/seq/seqedit.h (one undo step each, drags merged,
// refused with a message when it would break a driver limit); playback is the
// real driver, and the playhead is read back from its channel control blocks.
#define NOMINMAX
#include "imgui.h"
#include "../ui.h"
#include "../seq/filedlg.h"
#include "../seq/seqedit.h"

#include <algorithm>
#include <cfloat>
#include <cstdarg>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

constexpr int kLow = 12, kHigh = 107;      // C0 .. B7, what the chips play

struct GridChoice { const char *name; int ticks; };
const GridChoice kGrids[] = {
    { "1/24 beat (none)", 1 }, { "1/32 triplet", 2 }, { "1/32", 3 }, { "1/16 triplet", 4 }, { "1/16", 6 },
    { "1/8 triplet", 8 }, { "1/8", 12 }, { "1/4 triplet", 16 }, { "1/4 (beat)", 24 }, { "1/2", 48 }, { "Bar", -1 } };
constexpr int kNumGrids = (int)(sizeof kGrids / sizeof kGrids[0]);

enum Drag { D_NONE, D_MOVE, D_RESIZE, D_BOX, D_MARKER, D_RULER, D_PAN };

struct UI {
    int slot = -1;
    int view = 0;                           // 0 piano roll, 1 event list
    std::vector<size_t> sel;                // event indices, sorted
    unsigned hidden = 0, muted = 0;
    int solo = -1;
    int target = 0;                         // channel new notes and opcodes go to
    int grid_i = 4, len_i = 4;              // kGrids indices: snap, new note length
    int velocity = 64;
    int bpb = 4;                            // beats per bar (display only: GEMS has no time signature)
    float ppt = 2.0f;                       // pixels per sub-beat
    bool fit = true;                        // fit the view to the sequence on the next draw
    float row = 11.0f;                      // pixels per semitone
    double scroll_t = 0;                    // sub-beat at the left edge
    double top = 84;                        // pitch at the top edge
    bool follow = true;
    uint32_t cursor = 0;                    // edit cursor (paste goes here)
    bool show_empty = false, show_ignored = true, list_sel_channel = false;

    // dragging
    Drag drag = D_NONE;
    SeqData orig;
    std::vector<size_t> orig_sel;
    ImVec2 from;
    size_t anchor = 0;
    uint64_t key = 0;
    int last_dt = 0, last_dp = 0, last_dd = 0;
    unsigned key_n = 0;

    // audition
    int aud_note = -1;
    double aud_until = 0;

    std::vector<gems_event> clip;

    // recording (the recorder itself is g_rec in seqedit.cpp)
    int count_in = 1;                       // bars
    bool rec_quant = true;

    // dialogs, text
    bool compact = true;
    std::string report;
    bool open_report = false;
    char name[GEMS_SEQ_NAME_LEN] = {};
    int name_slot = -1;
    int renum_to = 0;
    bool renum_refs = true;
    bool open_renum = false, open_clear = false;
    size_t last_redo = 0;
    int edit_frame = -1;
    int frame = 0;
    int pending_select = 0;                 // self-test: select this many notes from the first
};
UI u;

double now_s() { return seq_now(); }

ImU32 chan_col(int ch, float alpha = 1.0f, float v = 0.95f)
{
    float r, g, b;
    ImGui::ColorConvertHSVtoRGB(std::fmod(ch * 0.61803f + 0.03f, 1.0f), 0.58f, v, r, g, b);
    return ImGui::GetColorU32(ImVec4(r, g, b, alpha));
}

void tip(const char *fmt, ...)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) return;
    char b[700];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    ImGui::SetTooltip("%s", b);
}

int grid_ticks(int i) { return kGrids[i].ticks < 0 ? 24 * u.bpb : kGrids[i].ticks; }
int snapv(double t, int g) { return g <= 1 ? (int)std::lround(t) : (int)std::lround(t / g) * g; }

std::string bbt(uint32_t t)
{
    char b[32];
    unsigned beat = t / 24;
    snprintf(b, sizeof b, "%u.%u.%02u", beat / u.bpb + 1, beat % u.bpb + 1, t % 24);
    return b;
}

bool is_sel(size_t i) { return std::binary_search(u.sel.begin(), u.sel.end(), i); }
void set_sel(std::vector<size_t> s)
{
    std::sort(s.begin(), s.end());
    s.erase(std::unique(s.begin(), s.end()), s.end());
    u.sel = s;
}
bool visible(int ch) { return ch >= 16 || !((u.hidden >> ch) & 1); }
bool is_note(const gems_event &e) { return e.status == 0x90 && e.d2; }
bool kind_of_ignored(const gems_event &e) { gems_op o; gems_event_decode(&e, &o); return o.kind == GEMS_OP_IGNORED; }

void edited() { u.edit_frame = u.frame; }

// ---- audition: a note with the channel's patch, on the keyboard's GEMS channel ----

void audition(App &a, int note, int patch)
{
    if (!a.eng || note < kLow || note > kHigh) return;
    if (u.aud_note >= 0) engine_note_off(a.eng, a.channel, u.aud_note - 12);
    engine_prog_change(a.eng, a.channel, patch >= 0 ? patch : a.sel_patch);
    engine_note_on(a.eng, a.channel, note - 12);
    u.aud_note = note;
    u.aud_until = now_s() + 0.35;
}

void audition_frame(App &a)
{
    if (u.aud_note >= 0 && now_s() > u.aud_until && !ImGui::IsMouseDown(0)) {
        if (a.eng) {
            engine_note_off(a.eng, a.channel, u.aud_note - 12);
            engine_prog_change(a.eng, a.channel, a.sel_patch);      // the keyboard's own patch back
        }
        u.aud_note = -1;
    }
}

// ---- sequence list ----

void sequence_list(App &a, gems_model *m)
{
    ImGui::BeginChild("##seqside", ImVec2(168, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    ImGui::SeparatorText("Sequences");
    ImGui::Checkbox("Show empty slots", &u.show_empty);
    float h = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 3 - 4;
    if (ImGui::BeginChild("##slots", ImVec2(0, std::max(80.0f, h)))) {
        for (int i = 0; i < GEMS_SLOTS; i++) {
            bool used = gems_seq_used(m, i);
            if (!used && !u.show_empty) continue;
            char label[96];
            snprintf(label, sizeof label, "%3d  %s##s%d", i, used ? m->seq[i].name : "(empty)", i);
            bool playing = a.playing_seq == i;
            if (playing) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_SliderGrab));
            else if (!used) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(label, a.sel_seq == i, ImGuiSelectableFlags_AllowDoubleClick)) {
                a.sel_seq = i;
                if (used && ImGui::IsMouseDoubleClicked(0)) app_play_seq(a, i);
            }
            if (playing || !used) ImGui::PopStyleColor();
        }
    }
    ImGui::EndChild();
    int s = a.sel_seq;
    bool used = s >= 0 && s < GEMS_SLOTS && gems_seq_used(m, s);
    if (ImGui::Button("New")) {
        int n = seq_new(a, used ? -1 : s, "New sequence");
        if (n >= 0) { a.sel_seq = n; edited(); }
    }
    tip("A new, empty sequence in the selected slot if it is empty, else in the first free slot.");
    ImGui::SameLine();
    ImGui::BeginDisabled(!used);
    if (ImGui::Button("Duplicate")) { int n = seq_duplicate(a, s); if (n >= 0) { a.sel_seq = n; edited(); } }
    tip("A copy in the next free slot.");
    if (ImGui::Button("Clear")) u.open_clear = true;
    tip("Empties the slot (undoable). Games call sequences by number, so the others keep theirs.");
    ImGui::SameLine();
    if (ImGui::Button("Renumber...")) { u.open_renum = true; u.renum_to = s; }
    tip("Move this sequence to another number (the two slots trade places).\nGames call sequences by number: this changes what each number plays.");
    ImGui::EndDisabled();
    ImGui::EndChild();

    if (u.open_clear) { ImGui::OpenPopup("Clear sequence?"); u.open_clear = false; }
    if (ImGui::BeginPopupModal("Clear sequence?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Empty slot %d (\"%s\")? Undo brings it back.", s, used ? m->seq[s].name : "");
        int refs = used ? seq_refs(*m, s) : 0;
        if (refs) ImGui::TextColored(ImVec4(1, 0.7f, 0.3f, 1), "%d Start Sequence / Special events still name number %d.", refs, s);
        if (ImGui::Button("Clear", ImVec2(100, 0))) { if (seq_clear_slot(a, s)) { u.sel.clear(); edited(); } ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (u.open_renum) { ImGui::OpenPopup("Renumber sequence"); u.open_renum = false; }
    if (ImGui::BeginPopupModal("Renumber sequence", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Sequence %d \"%s\"", s, used ? m->seq[s].name : "");
        ImGui::SetNextItemWidth(120);
        ImGui::InputInt("New number", &u.renum_to);
        u.renum_to = std::clamp(u.renum_to, 0, GEMS_SLOTS - 1);
        bool other = gems_seq_used(m, u.renum_to) && u.renum_to != s;
        if (other) ImGui::TextWrapped("Slot %d holds \"%s\": the two trade numbers.", u.renum_to, m->seq[u.renum_to].name);
        else if (u.renum_to != s) ImGui::TextDisabled("Slot %d is empty: the sequence moves there.", u.renum_to);
        int refs = (used ? seq_refs(*m, s) : 0) + (other ? seq_refs(*m, u.renum_to) : 0);
        ImGui::Checkbox("Update references", &u.renum_refs);
        ImGui::SameLine();
        ImGui::TextDisabled("(%d Start Sequence / Special stop-pause events name these numbers)", refs);
        ImGui::TextColored(ImVec4(1, 0.7f, 0.3f, 1), "Game code that calls these numbers must change too.");
        if (ImGui::Button("Renumber", ImVec2(110, 0)) && u.renum_to != s) {
            if (seq_swap(a, s, u.renum_to, u.renum_refs)) { a.sel_seq = u.renum_to; edited(); }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// ---- one event's fields (inspector and list rows) ----

// Value controls for event i; commits on change.  Returns true if anything was drawn.
void value_fields(App &a, int slot, const SeqData &d, size_t i, float w)
{
    gems_op o;
    gems_event_decode(&d.ev[i], &o);
    const OpInfo &info = op_info(o.kind);
    if (o.kind == GEMS_OP_NOTE) {
        int p = o.a, v = o.b, len = (int)o.dur;
        ImGui::SetNextItemWidth(w);
        if (ImGui::DragInt("##pitch", &p, 0.2f, kLow, kHigh, "%d", ImGuiSliderFlags_AlwaysClamp)) {
            gems_op n = o; n.a = p;
            if (seq_set_event(a, slot, i, n, edit_key(slot, 701)) >= 0) { edited(); audition(a, p, seq_note_patch(d, i)); }
        }
        tip("Pitch %s (MIDI %d). %s", note_name(o.a).c_str(), o.a, info.f[0].tip);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(w);
        if (ImGui::DragInt("##vel", &v, 0.3f, 1, 127, "vel %d", ImGuiSliderFlags_AlwaysClamp)) {
            gems_op n = o; n.b = v;
            if (seq_set_event(a, slot, i, n, edit_key(slot, 702)) >= 0) edited();
        }
        tip("%s", info.f[1].tip);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(w);
        if (ImGui::DragInt("##len", &len, 0.3f, 0, 65535, "len %d", ImGuiSliderFlags_AlwaysClamp)) {
            gems_op n = o; n.dur = (unsigned)len;
            if (seq_set_event(a, slot, i, n, edit_key(slot, 703)) >= 0) edited();
        }
        tip("Length in 1/24 beats (%.2f beats).", len / 24.0);
        return;
    }
    if (o.kind == GEMS_OP_IGNORED || o.kind == GEMS_OP_END) {
        ImGui::TextDisabled("status $%02X  %d  %d  (dur field %u)", d.ev[i].status, d.ev[i].d1, d.ev[i].d2, d.ev[i].dur);
        return;
    }
    int *vals[3] = { &o.a, &o.b, &o.c };
    for (int f = 0; f < info.nfields; f++) {
        if (f) ImGui::SameLine();
        ImGui::PushID(f);
        int v = *vals[f];
        const OpField &fd = info.f[f];
        ImGui::SetNextItemWidth(w);
        bool ch;
        char fmt[48];
        if (o.kind == GEMS_OP_IF && f == 1) {
            ch = ImGui::SliderInt("##v", &v, fd.lo, fd.hi, if_relation(v), ImGuiSliderFlags_AlwaysClamp);
        } else if (fd.hi - fd.lo == 1) {
            bool b = v != 0;
            ch = ImGui::Checkbox(fd.label, &b);
            v = b;
        } else {
            snprintf(fmt, sizeof fmt, "%s %%d", fd.label);
            ch = ImGui::DragInt("##v", &v, std::max(0.05f, (fd.hi - fd.lo) / 300.0f), fd.lo, fd.hi, fmt, ImGuiSliderFlags_AlwaysClamp);
        }
        tip("%s (%d-%d)\n%s", fd.label, fd.lo, fd.hi, fd.tip);
        if (ch) {
            gems_op n = o;
            if (f == 0) n.a = v; else if (f == 1) n.b = v; else n.c = v;
            if (seq_set_event(a, slot, i, n, edit_key(slot, 710 + f)) >= 0) edited();
        }
        ImGui::PopID();
    }
    if (info.nfields == 0) ImGui::TextDisabled("(no values)");
}

// Kind combo: changing the kind makes a fresh event of the new kind at the same time and channel.
void kind_combo(App &a, int slot, const SeqData &d, size_t i, float w)
{
    gems_op o;
    gems_event_decode(&d.ev[i], &o);
    ImGui::SetNextItemWidth(w);
    if (ImGui::BeginCombo("##kind", op_info(o.kind).name)) {
        for (int k = 0; k < kNumInsertable; k++) {
            gems_op_kind kk = kInsertable[k];
            if (ImGui::Selectable(op_info(kk).name, kk == o.kind) && kk != o.kind) {
                gems_op n = op_default(kk, o.time, o.channel);
                if (kk == GEMS_OP_NOTE) { n.a = 60; n.b = u.velocity; n.dur = (unsigned)grid_ticks(u.len_i); }
                long at = seq_set_event(a, slot, i, n, 0);
                if (at >= 0) { set_sel({ (size_t)at }); edited(); }
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s\nMIDI form: %s", op_info(kk).help, op_info(kk).midi);
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s\nStored as: %s", op_info(o.kind).help, op_info(o.kind).midi);
}

// Time and channel: time is typed (Enter), because changing it can move the event in the list.
void time_channel(App &a, int slot, const SeqData &d, size_t i, float wt, float wc, int nch)
{
    gems_op o;
    gems_event_decode(&d.ev[i], &o);
    int t = (int)o.time;
    ImGui::SetNextItemWidth(wt);
    if (ImGui::InputInt("##t", &t, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue) && t >= 0 && (uint32_t)t != o.time) {
        gems_op n = o; n.time = (uint32_t)t;
        long at = seq_set_event(a, slot, i, n, 0);
        if (at >= 0) { set_sel({ (size_t)at }); edited(); }
    }
    tip("Time in 1/24 beats from the start (bar.beat.tick %s). Type a value and press Enter.", bbt(o.time).c_str());
    ImGui::SameLine();
    int c = o.channel;
    ImGui::SetNextItemWidth(wc);
    if (ImGui::InputInt("##c", &c, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue) && c != o.channel) {
        c = std::clamp(c, 0, std::min(15, nch));
        gems_op n = o; n.channel = c;
        long at = seq_set_event(a, slot, i, n, 0);
        if (at >= 0) edited();
    }
    tip("Channel within the sequence (0-%d here: a sequence's channels run from 0 with no gaps).", std::min(15, nch));
}

void inspector(App &a, int slot, const SeqData &d, int nch)
{
    if (u.sel.size() != 1 || u.sel[0] >= d.ev.size()) {
        if (u.sel.size() > 1) ImGui::TextDisabled("%d events selected. Arrows move/transpose, Delete removes, Ctrl+C/X/V copy, cut, paste at the cursor.", (int)u.sel.size());
        else ImGui::TextDisabled("Click a note or an opcode marker to edit it here. Right-click a lane to insert an opcode.");
        return;
    }
    size_t i = u.sel[0];
    ImGui::PushID("insp");
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(chan_col(d.ev[i].channel)), "#%d", (int)i);
    ImGui::SameLine();
    kind_combo(a, slot, d, i, 150);
    ImGui::SameLine();
    time_channel(a, slot, d, i, 70, 40, nch);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", bbt(d.ev[i].time).c_str());
    ImGui::SameLine();
    value_fields(a, slot, d, i, 110);
    ImGui::SameLine();
    size_t j = i;
    if (ImGui::ArrowButton("##up", ImGuiDir_Up) && seq_reorder(a, slot, j, -1)) { set_sel({ j }); edited(); }
    tip("Earlier in the list among events at the same time (order matters: an If guards the event after it).");
    ImGui::SameLine();
    if (ImGui::ArrowButton("##dn", ImGuiDir_Down) && seq_reorder(a, slot, j, +1)) { set_sel({ j }); edited(); }
    tip("Later in the list among events at the same time.");
    ImGui::SameLine();
    if (ImGui::Button("Delete")) { if (seq_delete(a, slot, u.sel)) { u.sel.clear(); edited(); } }
    ImGui::PopID();
}

// ---- edit commands shared by the roll and the list ----

void cmd_delete(App &a, int slot) { if (!u.sel.empty() && seq_delete(a, slot, u.sel)) { u.sel.clear(); edited(); } }
void cmd_copy(const SeqData &d)
{
    u.clip.clear();
    for (size_t i : u.sel) if (i < d.ev.size()) u.clip.push_back(d.ev[i]);
}
void cmd_paste(App &a, int slot)
{
    std::vector<size_t> ns;
    if (seq_paste(a, slot, u.clip, u.cursor, ns)) { set_sel(ns); edited(); }
}
void cmd_transpose(App &a, int slot, int semis) { if (seq_transpose(a, slot, u.sel, semis)) edited(); }
void cmd_nudge(App &a, int slot, const SeqData &d, int dt)
{
    std::vector<size_t> ns;
    if (seq_drag_move(a, slot, d, u.sel, ns, dt, 0, 0)) { set_sel(ns); edited(); }
}
void cmd_quantize(App &a, int slot, bool lengths)
{
    std::vector<size_t> s = u.sel;
    if (seq_quantize(a, slot, s, grid_ticks(u.grid_i), lengths)) { set_sel(s); edited(); }
}

void edit_keys(App &a, int slot, const SeqData &d)
{
    ImGuiIO &io = ImGui::GetIO();
    if (io.WantTextInput) return;
    bool ctrl = io.KeyCtrl, shift = io.KeyShift;
    if (ImGui::IsKeyPressed(ImGuiKey_Delete) || ImGui::IsKeyPressed(ImGuiKey_Backspace)) cmd_delete(a, slot);
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
        std::vector<size_t> s;
        for (size_t i = 0; i < d.ev.size(); i++) if (visible(d.ev[i].channel)) s.push_back(i);
        set_sel(s);
    }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_C, false)) cmd_copy(d);
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_X, false)) { cmd_copy(d); cmd_delete(a, slot); }
    if (ctrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) cmd_paste(a, slot);
    if (!u.sel.empty()) {
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) cmd_transpose(a, slot, shift ? 12 : 1);
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) cmd_transpose(a, slot, shift ? -12 : -1);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) cmd_nudge(a, slot, d, -grid_ticks(u.grid_i));
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) cmd_nudge(a, slot, d, grid_ticks(u.grid_i));
        if (!ctrl && ImGui::IsKeyPressed(ImGuiKey_Q, false)) cmd_quantize(a, slot, shift);
    }
}

// ---- piano roll ----

struct Loop { int ch; uint32_t t0, t1; int count; bool open; };

std::vector<Loop> loops_of(const SeqData &d)
{
    std::vector<Loop> out;
    std::vector<std::pair<size_t, int>> stack[16];
    for (size_t i = 0; i < d.ev.size(); i++) {
        gems_op o;
        gems_event_decode(&d.ev[i], &o);
        if (o.channel >= 16) continue;
        if (o.kind == GEMS_OP_LOOP_START) stack[o.channel].push_back({ i, o.a });
        else if (o.kind == GEMS_OP_LOOP_END && !stack[o.channel].empty()) {
            auto s = stack[o.channel].back();
            stack[o.channel].pop_back();
            out.push_back({ o.channel, d.ev[s.first].time, o.time, s.second, false });
        }
    }
    uint32_t len = seq_length(d);
    for (int c = 0; c < 16; c++)
        for (auto &s : stack[c]) out.push_back({ c, d.ev[s.first].time, std::max(len, d.ev[s.first].time + 24), s.second, true });
    return out;
}

void piano_roll(App &a, gems_model *m, int slot, const SeqData &d, const SeqPlayhead &ph, int nch)
{
    ImGuiIO &io = ImGui::GetIO();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    float insp_h = ImGui::GetFrameHeightWithSpacing() + 6;
    ImVec2 size(avail.x, std::max(160.0f, avail.y - insp_h));
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float keys_w = 46, ruler_h = 20, lane_h = 19, sb_h = 12;
    const float lanes_y = p0.y + ruler_h, grid_y = lanes_y + LANE_COUNT * lane_h, grid_x = p0.x + keys_w;
    const float grid_h = size.y - (grid_y - p0.y) - sb_h, grid_w = size.x - keys_w;
    ImDrawList *dl = ImGui::GetWindowDrawList();
    bool dark = a.settings.theme == 0;

    ImGui::InvisibleButton("##roll", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    ImVec2 mp = io.MousePos;

    // zoom and scroll
    float visible_rows = grid_h / u.row;
    if (u.fit && grid_w > 50) {
        // up to 16 bars across, and the middle of the notes' range in the middle
        uint32_t span = std::clamp(seq_length(d), (uint32_t)(24 * u.bpb * 2), (uint32_t)(24 * u.bpb * 16));
        u.ppt = std::clamp((float)(grid_w / (span * 1.04)), 0.3f, 40.0f);
        int lo = 127, hi = 0;
        for (auto &e : d.ev) if (is_note(e) && visible(e.channel)) { lo = std::min(lo, (int)e.d1); hi = std::max(hi, (int)e.d1); }
        if (lo <= hi) {
            if (hi - lo + 4 > visible_rows) u.row = std::clamp(grid_h / (hi - lo + 4), 5.0f, u.row);
            visible_rows = grid_h / u.row;
            u.top = (lo + hi) / 2.0 + visible_rows / 2;
        }
        u.fit = false;
    }
    if (hovered) {
        if (io.KeyCtrl && io.MouseWheel != 0) {
            double tm = u.scroll_t + (mp.x - grid_x) / u.ppt;
            u.ppt = std::clamp(u.ppt * (io.MouseWheel > 0 ? 1.2f : 1 / 1.2f), 0.3f, 40.0f);
            u.scroll_t = tm - (mp.x - grid_x) / u.ppt;
        } else if (io.KeyShift && io.MouseWheel != 0) {
            u.scroll_t -= io.MouseWheel * 60 / u.ppt;
        } else if (io.MouseWheel != 0) {
            u.top += io.MouseWheel * 3;
        }
        if (io.MouseWheelH != 0) u.scroll_t -= io.MouseWheelH * 60 / u.ppt;
    }
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
        u.scroll_t -= io.MouseDelta.x / u.ppt;
        u.top += io.MouseDelta.y / u.row;
    }
    uint32_t len = std::max(seq_length(d), (uint32_t)(24 * u.bpb * 4));
    double vis_t = grid_w / u.ppt;
    if (u.follow && ph.active && a.playing_seq == slot && u.drag == D_NONE) {
        if (ph.time < u.scroll_t || ph.time > u.scroll_t + vis_t * 0.92) u.scroll_t = ph.time - vis_t * 0.08;
    }
    u.scroll_t = std::clamp(u.scroll_t, 0.0, std::max(0.0, (double)len + 24 * u.bpb - vis_t));
    u.top = std::clamp(u.top, (double)kLow - 1 + visible_rows, (double)kHigh + 1);

    auto X = [&](double t) { return (float)(grid_x + (t - u.scroll_t) * u.ppt); };
    auto T = [&](float x) { return u.scroll_t + (x - grid_x) / u.ppt; };
    auto Y = [&](double p) { return (float)(grid_y + (u.top - p) * u.row); };   // top edge of row p
    auto P = [&](float y) { return (int)std::floor(u.top - (y - grid_y) / u.row) + 1; };

    // backgrounds
    ImU32 bg = ImGui::GetColorU32(ImGuiCol_FrameBg), bg2 = ImGui::GetColorU32(ImGuiCol_ChildBg);
    dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + size.y), bg2);
    dl->PushClipRect(ImVec2(grid_x, grid_y), ImVec2(grid_x + grid_w, grid_y + grid_h), true);
    for (int p = kLow; p <= kHigh; p++) {
        float y = Y(p);
        if (y > grid_y + grid_h || y + u.row < grid_y) continue;
        int pc = p % 12;
        bool black = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
        dl->AddRectFilled(ImVec2(grid_x, y), ImVec2(grid_x + grid_w, y + u.row), black ? (dark ? IM_COL32(0, 0, 0, 40) : IM_COL32(0, 0, 0, 18)) : bg);
        if (pc == 0) dl->AddLine(ImVec2(grid_x, y + u.row), ImVec2(grid_x + grid_w, y + u.row), IM_COL32(128, 128, 128, 70));
    }
    // loop regions behind the notes
    std::vector<Loop> loops = loops_of(d);
    for (auto &l : loops) {
        if (!visible(l.ch)) continue;
        dl->AddRectFilled(ImVec2(X(l.t0), grid_y), ImVec2(X(l.t1), grid_y + grid_h), chan_col(l.ch, l.open ? 0.04f : 0.07f));
    }
    int g = grid_ticks(u.grid_i);
    for (double t = std::floor(u.scroll_t / 24) * 24; t <= u.scroll_t + vis_t; t += 24) {
        bool bar = ((long)t / 24) % u.bpb == 0;
        dl->AddLine(ImVec2(X(t), grid_y), ImVec2(X(t), grid_y + grid_h), bar ? IM_COL32(128, 128, 128, 120) : IM_COL32(128, 128, 128, 55));
        if (g < 24 && g * u.ppt >= 6)
            for (int k = g; k < 24; k += g) dl->AddLine(ImVec2(X(t + k), grid_y), ImVec2(X(t + k), grid_y + grid_h), IM_COL32(128, 128, 128, 22));
    }

    // notes
    int hover_note = -1;
    bool hover_edge = false;
    for (size_t i = 0; i < d.ev.size(); i++) {
        const gems_event &e = d.ev[i];
        if (!is_note(e) || !visible(e.channel)) continue;
        float x0 = X(e.time), x1 = std::max(X(e.time + e.dur), x0 + 3), y0 = Y(e.d1) + 1, y1 = y0 + u.row - 1;
        if (x1 < grid_x || x0 > grid_x + grid_w || y1 < grid_y || y0 > grid_y + grid_h) continue;
        bool s = is_sel(i);
        bool dim = u.solo >= 0 ? e.channel != u.solo : ((u.muted >> e.channel) & 1);
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), chan_col(e.channel, dim ? 0.35f : 1.0f, s ? 1.0f : 0.82f), 2);
        dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), s ? (dark ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 255)) : IM_COL32(0, 0, 0, 90), 2, 0, s ? 2.0f : 1.0f);
        if (u.row >= 10 && x1 - x0 > 26) dl->AddText(ImVec2(x0 + 3, y0 - 2), IM_COL32(0, 0, 0, 200), note_name(e.d1).c_str());
        if (hovered && mp.x >= x0 && mp.x <= x1 + 2 && mp.y >= y0 && mp.y <= y1 && mp.y > grid_y) {
            hover_note = (int)i;
            hover_edge = mp.x >= x1 - std::min(6.0f, (x1 - x0) / 3);
        }
    }
    // notes being recorded
    for (auto &e : g_rec.notes)
        dl->AddRect(ImVec2(X(e.time), Y(e.d1) + 1), ImVec2(std::max(X(e.time + e.dur), X(e.time) + 3), Y(e.d1) + u.row), chan_col(e.channel), 2.0f, ImDrawFlags_None, 2.0f);
    if (g_rec.state == 2 && g_rec.slot == slot)
        for (int n = 0; n < 128; n++)
            if (g_rec.down[n]) dl->AddRectFilled(ImVec2(X(g_rec.held[n]), Y(n) + 1), ImVec2(std::max(X(g_rec.last_t), X(g_rec.held[n]) + 2), Y(n) + u.row), chan_col(g_rec.ch, 0.5f), 2);
    // box
    if (u.drag == D_BOX) {
        ImVec2 q0(std::min(u.from.x, mp.x), std::min(u.from.y, mp.y)), q1(std::max(u.from.x, mp.x), std::max(u.from.y, mp.y));
        dl->AddRectFilled(q0, q1, ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
        dl->AddRect(q0, q1, ImGui::GetColorU32(ImGuiCol_SliderGrab));
    }
    dl->PopClipRect();

    // piano keys
    dl->PushClipRect(ImVec2(p0.x, grid_y), ImVec2(grid_x, grid_y + grid_h), true);
    for (int p = kLow; p <= kHigh; p++) {
        float y = Y(p);
        int pc = p % 12;
        bool black = pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
        bool down = a.note_down[p] || u.aud_note == p;
        ImU32 c = down ? IM_COL32(232, 160, 40, 255) : black ? IM_COL32(30, 30, 36, 255) : IM_COL32(228, 230, 234, 255);
        dl->AddRectFilled(ImVec2(p0.x, y), ImVec2(black ? p0.x + keys_w * 0.62f : grid_x - 1, y + u.row), c);
        dl->AddLine(ImVec2(p0.x, y + u.row), ImVec2(grid_x - 1, y + u.row), IM_COL32(120, 120, 130, 120));
        if (pc == 0 && u.row >= 8) dl->AddText(ImVec2(p0.x + keys_w - 24, y + u.row / 2 - 8), IM_COL32(60, 60, 70, 255), note_name(p).c_str());
    }
    dl->PopClipRect();

    // ruler
    dl->PushClipRect(ImVec2(grid_x, p0.y), ImVec2(grid_x + grid_w, lanes_y), true);
    dl->AddRectFilled(ImVec2(grid_x, p0.y), ImVec2(grid_x + grid_w, lanes_y), ImGui::GetColorU32(ImGuiCol_TitleBg));
    for (double t = std::floor(u.scroll_t / 24) * 24; t <= u.scroll_t + vis_t; t += 24) {
        long beat = (long)t / 24;
        bool bar = beat % u.bpb == 0;
        dl->AddLine(ImVec2(X(t), bar ? p0.y + 2 : lanes_y - 6), ImVec2(X(t), lanes_y), IM_COL32(150, 150, 150, 160));
        if (bar && (u.ppt * 24 * u.bpb > 28 || (beat / u.bpb) % 4 == 0)) {
            char b[16];
            snprintf(b, sizeof b, "%ld", beat / u.bpb + 1);
            dl->AddText(ImVec2(X(t) + 3, p0.y + 2), ImGui::GetColorU32(ImGuiCol_Text), b);
        }
    }
    dl->AddTriangleFilled(ImVec2(X(u.cursor) - 5, p0.y + 2), ImVec2(X(u.cursor) + 5, p0.y + 2), ImVec2(X(u.cursor), p0.y + 10), IM_COL32(80, 170, 255, 255));
    dl->PopClipRect();
    dl->AddText(ImVec2(p0.x + 3, p0.y + 2), ImGui::GetColorU32(ImGuiCol_TextDisabled), "bar");

    // lanes
    struct Marker { size_t i; float x0, x1, y0, y1; };
    std::vector<Marker> marks;
    for (int l = 0; l < LANE_COUNT; l++) {
        float y = lanes_y + l * lane_h;
        dl->AddRectFilled(ImVec2(p0.x, y), ImVec2(p0.x + size.x, y + lane_h), l % 2 ? bg : bg2);
        dl->AddText(ImVec2(p0.x + 3, y + 2), ImGui::GetColorU32(ImGuiCol_TextDisabled), kLaneName[l]);
    }
    dl->PushClipRect(ImVec2(grid_x, lanes_y), ImVec2(grid_x + grid_w, grid_y), true);
    for (auto &l : loops) {
        if (!visible(l.ch)) continue;
        float y = lanes_y + LANE_FLOW * lane_h;
        dl->AddRectFilled(ImVec2(X(l.t0), y + 2), ImVec2(X(l.t1), y + lane_h - 2), chan_col(l.ch, 0.22f), 3);
        if (l.open) dl->AddLine(ImVec2(X(l.t1), y + 2), ImVec2(X(l.t1), y + lane_h - 2), IM_COL32(255, 90, 60, 200), 2);
    }
    float lane_next[LANE_COUNT];
    for (auto &v : lane_next) v = -1e9f;
    for (size_t i = 0; i < d.ev.size(); i++) {
        const gems_event &e = d.ev[i];
        if (!visible(e.channel)) continue;
        gems_op o;
        gems_event_decode(&e, &o);
        int lane = op_info(o.kind).lane;
        if (o.kind == GEMS_OP_IGNORED) lane = LANE_FLOW;
        if (lane < 0) continue;
        std::string txt = o.kind == GEMS_OP_IGNORED ? "?" : op_marker(o);
        float x = X(e.time), tw = ImGui::CalcTextSize(txt.c_str()).x;
        float y = lanes_y + lane * lane_h;
        // markers at the same place step right so each stays clickable
        if (x < lane_next[lane]) x = lane_next[lane];
        lane_next[lane] = x + tw + 8;
        if (x > grid_x + grid_w || x + tw + 6 < grid_x) continue;
        bool s = is_sel(i);
        ImU32 c = chan_col(e.channel, o.kind == GEMS_OP_IGNORED ? 0.4f : 0.9f);
        dl->AddRectFilled(ImVec2(x, y + 2), ImVec2(x + tw + 6, y + lane_h - 2), c, 3);
        if (s) dl->AddRect(ImVec2(x, y + 2), ImVec2(x + tw + 6, y + lane_h - 2), dark ? IM_COL32(255, 255, 255, 255) : IM_COL32(0, 0, 0, 255), 3.0f, ImDrawFlags_None, 2.0f);
        dl->AddText(ImVec2(x + 3, y + 2), IM_COL32(0, 0, 0, 230), txt.c_str());
        marks.push_back({ i, x, x + tw + 6, y + 2, y + lane_h - 2 });
    }
    dl->PopClipRect();

    // playhead: the main line, and short ticks where a channel runs elsewhere (loops of other lengths)
    if (ph.active) {
        float x = X(ph.time);
        if (x >= grid_x && x <= grid_x + grid_w) {
            dl->AddLine(ImVec2(x, p0.y), ImVec2(x, grid_y + grid_h), IM_COL32(255, 80, 60, 230), 2);
        }
        for (int c = 0; c < 16; c++) {
            if (!ph.chan_on[c]) continue;
            double t = ph.chan_time[c] - (ph.raw - ph.time);
            if (std::fabs(t - ph.time) < 2) continue;
            float xc = X(t);
            if (xc >= grid_x && xc <= grid_x + grid_w) dl->AddLine(ImVec2(xc, lanes_y), ImVec2(xc, lanes_y + LANE_COUNT * lane_h), chan_col(c), 2);
        }
    }

    // scrollbar
    {
        float y0 = grid_y + grid_h + 2, x0 = grid_x, w = grid_w;
        double total = std::max((double)len + 24 * u.bpb, vis_t);
        float k0 = (float)(u.scroll_t / total), k1 = (float)std::min(1.0, (u.scroll_t + vis_t) / total);
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + w, y0 + sb_h - 3), ImGui::GetColorU32(ImGuiCol_ScrollbarBg), 4);
        dl->AddRectFilled(ImVec2(x0 + k0 * w, y0), ImVec2(x0 + k1 * w, y0 + sb_h - 3), ImGui::GetColorU32(ImGuiCol_ScrollbarGrab), 4);
        if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left) && u.drag == D_PAN) {
            if (u.from.y >= y0 - 1) u.scroll_t += io.MouseDelta.x / w * total;
            else if (u.from.x < grid_x) u.top += io.MouseDelta.y / u.row;
        }
    }

    // ---- mouse ----
    int hover_mark = -1;
    for (auto &mk : marks)
        if (mp.x >= mk.x0 && mp.x <= mk.x1 && mp.y >= mk.y0 && mp.y <= mk.y1) hover_mark = (int)mk.i;
    if (hovered && u.drag == D_NONE) {
        if (hover_note >= 0) ImGui::SetMouseCursor(hover_edge ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_Hand);
        if (hover_mark >= 0) {
            gems_op o;
            gems_event_decode(&d.ev[hover_mark], &o);
            ImGui::SetTooltip("%s  %s\nchannel %d at %s (%u)\n%s", op_info(o.kind).name, op_values(o).c_str(), o.channel, bbt(o.time).c_str(), o.time, op_info(o.kind).help);
        } else if (hover_note >= 0) {
            const gems_event &e = d.ev[hover_note];
            int pt = seq_note_patch(d, (size_t)hover_note);
            ImGui::SetTooltip("%s  channel %d  at %s  length %u\npatch %d %s", note_name(e.d1).c_str(), e.channel, bbt(e.time).c_str(), e.dur,
                              pt, pt >= 0 ? m->patch[pt].name : "(none set: the channel keeps what it had)");
        }
    }
    bool in_grid = mp.y >= grid_y && mp.y < grid_y + grid_h && mp.x >= grid_x;
    bool in_lanes = mp.y >= lanes_y && mp.y < grid_y && mp.x >= grid_x;
    bool in_ruler = mp.y >= p0.y && mp.y < lanes_y && mp.x >= grid_x;
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        u.from = mp;
        u.last_dt = u.last_dp = u.last_dd = 0;
        u.key = edit_key(slot, 900, (int)++u.key_n);
        if (in_ruler) {
            u.drag = D_RULER;
        } else if (hover_mark >= 0 || hover_note >= 0) {
            size_t i = (size_t)(hover_mark >= 0 ? hover_mark : hover_note);
            if (io.KeyCtrl) {
                std::vector<size_t> s = u.sel;
                if (is_sel(i)) s.erase(std::find(s.begin(), s.end(), i)); else s.push_back(i);
                set_sel(s);
            } else if (!is_sel(i)) set_sel({ i });
            if (is_sel(i)) {
                u.orig = d;
                u.orig_sel = u.sel;
                u.anchor = i;
                u.drag = hover_mark >= 0 ? D_MARKER : hover_edge ? D_RESIZE : D_MOVE;
                if (hover_note >= 0) audition(a, d.ev[i].d1, seq_note_patch(d, i));
            }
        } else if (in_grid || in_lanes) {
            if (!io.KeyCtrl) u.sel.clear();
            u.drag = D_BOX;
        } else {
            u.drag = D_PAN;
        }
    }
    if (u.drag != D_NONE && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        float dx = mp.x - u.from.x, dy = mp.y - u.from.y;
        if (u.drag == D_RULER) u.cursor = (uint32_t)std::max(0, snapv(T(mp.x), g));
        if ((u.drag == D_MOVE || u.drag == D_MARKER) && u.anchor < u.orig.ev.size()) {
            const gems_event &an = u.orig.ev[u.anchor];
            int dt = snapv(an.time + dx / u.ppt, g) - (int)an.time;
            if (std::fabs(dx) < 3) dt = 0;
            int dp = u.drag == D_MOVE ? (int)std::lround(-dy / u.row) : 0;
            if (dt != u.last_dt || dp != u.last_dp) {
                std::vector<size_t> ns;
                if (seq_drag_move(a, slot, u.orig, u.orig_sel, ns, dt, dp, u.key)) {
                    set_sel(ns);
                    edited();
                    if (dp != u.last_dp && is_note(an)) audition(a, std::clamp((int)an.d1 + dp, kLow, kHigh), seq_note_patch(u.orig, u.anchor));
                }
                u.last_dt = dt; u.last_dp = dp;
            }
        }
        if (u.drag == D_RESIZE && u.anchor < u.orig.ev.size()) {
            const gems_event &an = u.orig.ev[u.anchor];
            int end = snapv(an.time + an.dur + dx / u.ppt, g);
            int dd = end - (int)(an.time + an.dur);
            if (dd != u.last_dd) {
                if (seq_drag_resize(a, slot, u.orig, u.orig_sel, dd, g, u.key)) edited();
                u.last_dd = dd;
            }
        }
    }
    if (u.drag != D_NONE && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        float dist = std::fabs(mp.x - u.from.x) + std::fabs(mp.y - u.from.y);
        if (u.drag == D_BOX) {
            bool in_g = u.from.y >= grid_y;
            if (dist < 4 && in_g && u.from.x >= grid_x) {
                // a click on empty grid: a new note on the target channel
                int p = P(u.from.y);
                double tt = T(u.from.x);
                uint32_t t = (uint32_t)std::max(0, g > 1 ? (int)std::floor(tt / g) * g : (int)std::floor(tt));
                if (p >= kLow && p <= kHigh) {
                    long i = seq_add_note(a, slot, t, u.target, p, u.velocity, grid_ticks(u.len_i));
                    if (i >= 0) {
                        set_sel({ (size_t)i });
                        edited();
                        gems_model *mm = app_model(a);
                        SeqData nd = seq_get(*mm, slot);
                        audition(a, p, seq_note_patch(nd, (size_t)i));
                    }
                }
            } else if (dist >= 4) {
                double t0 = T(std::min(u.from.x, mp.x)), t1 = T(std::max(u.from.x, mp.x));
                std::vector<size_t> s = io.KeyCtrl ? u.sel : std::vector<size_t>();
                if (in_g) {
                    int pa = P(std::max(u.from.y, mp.y)), pb = P(std::min(u.from.y, mp.y));
                    for (size_t i = 0; i < d.ev.size(); i++) {
                        const gems_event &e = d.ev[i];
                        if (is_note(e) && visible(e.channel) && e.d1 >= pa && e.d1 <= pb && e.time + e.dur >= t0 && e.time <= t1) s.push_back(i);
                    }
                } else {
                    float y0 = std::min(u.from.y, mp.y), y1 = std::max(u.from.y, mp.y);
                    for (auto &mk : marks) if (mk.x1 >= std::min(u.from.x, mp.x) && mk.x0 <= std::max(u.from.x, mp.x) && mk.y1 >= y0 && mk.y0 <= y1) s.push_back(mk.i);
                }
                set_sel(s);
            }
        }
        if (u.drag == D_RULER) u.cursor = (uint32_t)std::max(0, snapv(T(mp.x), g));
        u.drag = D_NONE;
    }

    // right click: insert an opcode on a lane, or a menu for a note
    static uint32_t ctx_t = 0;
    static int ctx_lane = -1;
    static long ctx_ev = -1;
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        ctx_t = (uint32_t)std::max(0, snapv(T(mp.x), g));
        ctx_lane = in_lanes ? (int)((mp.y - lanes_y) / lane_h) : -1;
        ctx_ev = hover_mark >= 0 ? hover_mark : hover_note;
        if (ctx_ev >= 0 && !is_sel((size_t)ctx_ev)) set_sel({ (size_t)ctx_ev });
        ImGui::OpenPopup("##rollctx");
    }
    if (ImGui::BeginPopup("##rollctx")) {
        ImGui::TextDisabled("at %s, channel %d", bbt(ctx_t).c_str(), u.target);
        ImGui::Separator();
        if (!u.sel.empty()) {
            if (ImGui::MenuItem("Delete", "Del")) cmd_delete(a, slot);
            if (ImGui::MenuItem("Copy", "Ctrl+C")) cmd_copy(d);
            if (ImGui::MenuItem("Transpose up an octave", "Shift+Up")) cmd_transpose(a, slot, 12);
            if (ImGui::MenuItem("Transpose down an octave", "Shift+Down")) cmd_transpose(a, slot, -12);
            if (ImGui::MenuItem("Quantize start", "Q")) cmd_quantize(a, slot, false);
            if (ImGui::MenuItem("Quantize start and length", "Shift+Q")) cmd_quantize(a, slot, true);
            ImGui::Separator();
        }
        if (ImGui::MenuItem("Paste here", "Ctrl+V", false, !u.clip.empty())) { u.cursor = ctx_t; cmd_paste(a, slot); }
        if (ImGui::BeginMenu("Insert opcode here")) {
            for (int k = 1; k < kNumInsertable; k++) {
                gems_op_kind kk = kInsertable[k];
                const OpInfo &oi = op_info(kk);
                if (ctx_lane >= 0 && oi.lane != ctx_lane) continue;
                if (ImGui::MenuItem(oi.name)) {
                    gems_op op = op_default(kk, ctx_t, u.target);
                    long i = seq_insert_op(a, slot, op);
                    if (i >= 0) { set_sel({ (size_t)i }); edited(); }
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", oi.help);
            }
            if (ctx_lane >= 0) {
                ImGui::Separator();
                if (ImGui::BeginMenu("Other lanes")) {
                    for (int k = 1; k < kNumInsertable; k++) {
                        const OpInfo &oi = op_info(kInsertable[k]);
                        if (oi.lane == ctx_lane) continue;
                        if (ImGui::MenuItem(oi.name)) {
                            long i = seq_insert_op(a, slot, op_default(kInsertable[k], ctx_t, u.target));
                            if (i >= 0) { set_sel({ (size_t)i }); edited(); }
                        }
                    }
                    ImGui::EndMenu();
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Set the edit cursor here")) u.cursor = ctx_t;
        ImGui::EndPopup();
    }
    if (focused) edit_keys(a, slot, d);
    (void)nch;
}

// ---- event list ----

void event_list(App &a, int slot, const SeqData &d, int nch)
{
    ImGui::Checkbox("Show skipped records", &u.show_ignored);
    tip("Records the compiler skips (velocity-0 notes, controllers with no GEMS meaning). They are kept in the file.");
    ImGui::SameLine();
    ImGui::Checkbox("Only the target channel", &u.list_sel_channel);
    ImGui::SameLine();
    ImGui::TextDisabled("(right-click the header for the raw record column)");
    std::vector<size_t> rows;
    for (size_t i = 0; i < d.ev.size(); i++) {
        const gems_event &e = d.ev[i];
        if (!visible(e.channel)) continue;
        if (u.list_sel_channel && e.channel != u.target) continue;
        if (!u.show_ignored && kind_of_ignored(e)) continue;
        rows.push_back(i);
    }
    float h = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - 6;
    ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Resizable | ImGuiTableFlags_Hideable;
    if (ImGui::BeginTable("##events", 7, tf, ImVec2(0, std::max(100.0f, h)))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 34);
        ImGui::TableSetupColumn("Bar.beat", ImGuiTableColumnFlags_WidthFixed, 60);
        ImGui::TableSetupColumn("Time / Ch", ImGuiTableColumnFlags_WidthFixed, 98);
        ImGui::TableSetupColumn("Event", ImGuiTableColumnFlags_WidthFixed, 118);
        ImGui::TableSetupColumn("Values", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Record", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultHide, 96);   // right-click the header to show
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 24);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin((int)rows.size());
        static size_t scroll_to = (size_t)-1;
        if (u.sel.size() == 1 && scroll_to != u.sel[0]) {
            auto it = std::find(rows.begin(), rows.end(), u.sel[0]);
            if (it != rows.end()) clip.IncludeItemByIndex((int)(it - rows.begin()));
        }
        while (clip.Step()) {
            for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
                size_t i = rows[(size_t)r];
                const gems_event &e = d.ev[i];
                ImGui::TableNextRow();
                ImGui::PushID((int)i);
                ImGui::TableNextColumn();
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(chan_col(e.channel)));
                char lbl[16];
                snprintf(lbl, sizeof lbl, "%d", (int)i);
                if (ImGui::Selectable(lbl, is_sel(i), ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
                    if (ImGui::GetIO().KeyCtrl) { std::vector<size_t> s = u.sel; if (is_sel(i)) s.erase(std::find(s.begin(), s.end(), i)); else s.push_back(i); set_sel(s); }
                    else set_sel({ i });
                    if (is_note(e)) audition(a, e.d1, seq_note_patch(d, i));
                }
                ImGui::PopStyleColor();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(bbt(e.time).c_str());
                ImGui::TableNextColumn();
                time_channel(a, slot, d, i, 56, 30, nch);
                ImGui::TableNextColumn();
                kind_combo(a, slot, d, i, -FLT_MIN);
                ImGui::TableNextColumn();
                value_fields(a, slot, d, i, 84);
                ImGui::TableNextColumn();
                gems_op o;
                gems_event_decode(&e, &o);
                ImGui::TextDisabled("%02X %d %d  %u", e.status, e.d1, e.d2, e.dur);
                tip("The SEQn record: status, data 1, data 2, duration field.\n%s", op_info(o.kind).midi);
                ImGui::TableNextColumn();
                if (ImGui::SmallButton("x")) { if (seq_delete(a, slot, { i })) { u.sel.clear(); edited(); } }
                tip("Delete this event");
                ImGui::PopID();
            }
        }
        if (u.sel.size() == 1) scroll_to = u.sel[0];
        ImGui::EndTable();
    }
    // add an event
    static int add_kind = 0;
    ImGui::SetNextItemWidth(160);
    if (ImGui::BeginCombo("##addkind", op_info(kInsertable[add_kind]).name)) {
        for (int k = 0; k < kNumInsertable; k++)
            if (ImGui::Selectable(op_info(kInsertable[k]).name, k == add_kind)) add_kind = k;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Add at the cursor")) {
        gems_op op = op_default(kInsertable[add_kind], u.cursor, u.target);
        if (op.kind == GEMS_OP_NOTE) { op.b = u.velocity; op.dur = (unsigned)grid_ticks(u.len_i); }
        long i = seq_insert_op(a, slot, op);
        if (i >= 0) { set_sel({ (size_t)i }); edited(); }
    }
    tip("Inserts at the edit cursor (%s) on channel %d. Set the cursor by clicking the ruler in the piano roll.", bbt(u.cursor).c_str(), u.target);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80);
    int c = (int)u.cursor;
    if (ImGui::InputInt("cursor", &c, 0, 0)) u.cursor = (uint32_t)std::max(0, c);
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) edit_keys(a, slot, d);
}

// ---- channels ----

void channel_strip(App &a, gems_model *m, const SeqData &d, int nch)
{
    unsigned used = seq_used_channels(d);
    ImGui::BeginChild("##chans", ImVec2(158, 0), ImGuiChildFlags_Borders);
    ImGui::TextDisabled("Channels");
    tip("Eye: show/hide in the editor.  S: solo, M: mute (playback only; the bank the driver gets has the notes\nof muted channels turned into waits, so muting works while playing and never changes the song).\nClick the name to make it the channel new notes and opcodes go to.");
    int hi = -1;
    for (int c = 0; c < 16; c++) if ((used >> c) & 1) hi = c;
    int last = std::min(15, std::max(nch, hi));
    for (int c = 0; c <= last; c++) {
        ImGui::PushID(c);
        bool has = (used >> c) & 1;
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + 6, p.y + ImGui::GetFrameHeight()), chan_col(c, has ? 1.0f : 0.3f), 2);
        ImGui::Dummy(ImVec2(8, ImGui::GetFrameHeight()));
        ImGui::SameLine();
        bool vis = visible(c);
        if (ImGui::SmallButton(vis ? "o" : "-")) u.hidden ^= 1u << c;
        tip(vis ? "Shown: click to hide" : "Hidden: click to show");
        ImGui::SameLine();
        bool solo = u.solo == c, mute = (u.muted >> c) & 1;
        if (solo) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.7f, 0.1f, 1));
        if (ImGui::SmallButton("S")) u.solo = solo ? -1 : c;
        if (solo) ImGui::PopStyleColor();
        ImGui::SameLine();
        if (mute) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.25f, 0.2f, 1));
        if (ImGui::SmallButton("M")) u.muted ^= 1u << c;
        if (mute) ImGui::PopStyleColor();
        ImGui::SameLine();
        char lbl[64];
        int patch = -1;
        for (auto &e : d.ev) if (e.channel == c && e.status == 0xC0) { patch = e.d1; break; }
        snprintf(lbl, sizeof lbl, "%d %s", c, has ? (patch >= 0 ? m->patch[patch].name : "") : (c == nch ? "(new)" : "(empty)"));
        bool can_target = c <= nch;
        ImGui::BeginDisabled(!can_target);
        if (ImGui::Selectable(lbl, u.target == c, 0, ImVec2(0, ImGui::GetFrameHeight()))) u.target = c;
        ImGui::EndDisabled();
        if (c == nch && !has) tip("The next channel: new notes here make the sequence one channel bigger.");
        else if (!can_target) tip("Beyond the first empty channel: the driver would never see it.");
        else if (patch >= 0) tip("First program change: patch %d", patch);
        if (has && ImGui::BeginPopupContextItem("##chctx")) {
            if (ImGui::MenuItem("Select all its events")) {
                std::vector<size_t> s;
                for (size_t i = 0; i < d.ev.size(); i++) if (d.ev[i].channel == c) s.push_back(i);
                set_sel(s);
            }
            if (ImGui::MenuItem("Remove channel (renumber the ones above)")) {
                if (seq_remove_channel(a, u.slot, c)) { u.sel.clear(); edited(); }
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

}  // namespace

// the panel's entry point (ui.cpp)
void panel_sequence_editor(App &a)
{
    u.frame++;
    double now = now_s();
    // these run even when the panel is hidden: live edits and a recording go on
    if (app_model(a)) seq_live_frame(a);
    bool was_rec = g_rec.state != 0;
    seq_rec_frame(a, now);
    if (!ImGui::Begin("Sequence Editor")) { ImGui::End(); return; }
    gems_model *m = app_model(a);
    if (!m) {
        ImGui::TextDisabled("No project open.");
        ImGui::End();
        return;
    }
    audition_frame(a);

    // undo/redo by someone else: the indices no longer mean the same events
    if (a.redo_stack.size() != u.last_redo && u.edit_frame != u.frame) u.sel.clear();
    u.last_redo = a.redo_stack.size();

    sequence_list(a, m);
    ImGui::SameLine();

    int slot = std::clamp(a.sel_seq, 0, GEMS_SLOTS - 1);
    if (slot != u.slot) {
        if (g_rec.state) seq_rec_end(a, nullptr);
        u.slot = slot;
        u.sel.clear();
        u.scroll_t = 0;
        u.fit = true;
        u.cursor = 0;
        u.target = 0;
        u.muted = 0; u.solo = -1; u.hidden = 0;
        u.name_slot = -1;
    }
    ImGui::BeginGroup();
    if (!gems_seq_used(m, slot)) {
        ImGui::Text("Slot %d is empty.", slot);
        if (ImGui::Button("New sequence here")) { if (seq_new(a, slot, "New sequence") >= 0) edited(); }
        ImGui::SameLine();
        if (ImGui::Button("Import a MIDI file here...")) {
            std::string path, err;
            MidiImport mi;
            if (pick_midi_open(path)) {
                if (seq_import_midi(a, path, slot, u.compact, mi, err)) { u.report = mi.report; u.open_report = true; edited(); }
                else { u.report = "Import failed: " + err; u.open_report = true; }
            }
        }
        ImGui::SameLine();
        ImGui::Checkbox("Number channels from 0", &u.compact);
        ImGui::EndGroup();
        ImGui::End();
        return;
    }
    SeqData d = seq_get(*m, slot);
    for (auto it = u.sel.begin(); it != u.sel.end();)
        if (*it >= d.ev.size()) it = u.sel.erase(it); else ++it;
    if (u.pending_select > 0) {
        std::vector<size_t> s;
        for (size_t i = 0; i < d.ev.size() && (int)s.size() < u.pending_select; i++) if (is_note(d.ev[i])) s.push_back(i);
        set_sel(s);
        u.pending_select = 0;
    }
    int nch = seq_driver_channels(d);
    u.target = std::clamp(u.target, 0, std::min(15, nch));
    SeqPlayhead ph = seq_playhead(a, slot, now);
    if (was_rec && !g_rec.state) { u.sel.clear(); edited(); }
    unsigned mutes = u.solo >= 0 ? (0xFFFFu & ~(1u << u.solo)) : u.muted;
    seq_set_mutes(a, slot, mutes);

    // ---- header ----
    if (u.name_slot != slot || !ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) || !ImGui::GetIO().WantTextInput) {
        memcpy(u.name, d.name, sizeof u.name);
        u.name[sizeof u.name - 1] = 0;
        u.name_slot = slot;
    }
    // the toolbar wraps to the panel's width
    const float right_edge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    auto flow = [&](float w) {
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + w <= right_edge) ImGui::SameLine();
    };
    auto bw = [](const char *t) { return ImGui::CalcTextSize(t).x + ImGui::GetStyle().FramePadding.x * 2; };
    const float cw = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;     // checkbox / radio box
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Sequence %d", slot);
    flow(190);
    ImGui::SetNextItemWidth(190);
    if (ImGui::InputText("##seqname", u.name, sizeof u.name)) { if (seq_rename(a, slot, u.name, edit_key(slot, 600))) edited(); }
    tip("The name is for you and for SBANK.INC; games start a sequence by its number (%d).", slot);
    flow(bw("Restart"));
    bool playing = a.playing_seq == slot;
    if (ImGui::Button(playing ? "Restart" : "Play")) app_play_seq(a, slot);
    tip("Plays this sequence from the top through the GEMS driver.\n(The driver cannot start part-way; the edit cursor is for pasting and inserting.)");
    flow(bw("Stop"));
    if (ImGui::Button("Stop")) {
        std::vector<size_t> ns;
        if (g_rec.state && seq_rec_end(a, &ns)) { set_sel(ns); edited(); }
        app_stop_seq(a);
    }
    flow(bw("Stop recording"));
    if (g_rec.state == 0) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.6f, 0.15f, 0.15f, 1));
        if (ImGui::Button("Record")) seq_rec_begin(a, slot, u.target, u.count_in, u.bpb, u.rec_quant, grid_ticks(u.grid_i), u.velocity, now);
        ImGui::PopStyleColor();
        tip("Records notes from the computer keyboard, the on-screen piano or MIDI into channel %d while the\nsequence plays (overdub). You hear the Keyboard panel's channel and patch while playing.\nStop ends it; the notes become one undo step. Notes are timed by the driver's playhead, so a\nloop's later passes land in the loop again.", u.target);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.9f, 0.2f, 0.2f, 1));
        if (ImGui::Button(g_rec.state == 1 ? "Counting in..." : "Stop recording")) {
            std::vector<size_t> ns;
            if (seq_rec_end(a, &ns)) { set_sel(ns); edited(); }
        }
        ImGui::PopStyleColor();
    }
    flow(80);
    ImGui::SetNextItemWidth(80);
    const char *counts[] = { "no count-in", "1 bar in", "2 bars in" };
    ImGui::Combo("##countin", &u.count_in, counts, 3);
    flow(cw + bw("Quantize"));
    ImGui::Checkbox("Quantize", &u.rec_quant);
    tip("Recorded note starts (and lengths) snap to the grid.");
    flow(70);
    if (g_rec.state == 1) {
        double bpm = seq_rec_tempo(d, a.tempo), beats = (now - g_rec.t0) * bpm / 60.0;
        ImGui::TextColored(ImVec4(1, 0.4f, 0.3f, 1), "count-in %d", (int)(g_rec.count_in * g_rec.bpb - beats) + 1);
    } else if (g_rec.state == 2) {
        ImGui::TextColored(ImVec4(1, 0.4f, 0.3f, 1), "REC %d notes", (int)g_rec.notes.size());
    } else if (ph.active) {
        ImGui::TextDisabled("%s", bbt((uint32_t)ph.time).c_str());
    }
    flow(8);
    ImGui::TextDisabled("|");
    flow(bw("Import MIDI..."));
    if (ImGui::Button("Import MIDI...")) {
        std::string path, err;
        MidiImport mi;
        if (pick_midi_open(path)) {
            if (seq_import_midi(a, path, -1, u.compact, mi, err)) { a.sel_seq = mi.slot; u.report = mi.report; u.open_report = true; edited(); }
            else { u.report = "Import failed: " + err; u.open_report = true; }
        }
    }
    tip("Reads a Standard MIDI File (format 0 or 1) into the first free sequence slot.");
    flow(cw + bw("Ch from 0"));
    ImGui::Checkbox("Ch from 0", &u.compact);
    tip("Number the MIDI channels in use 0, 1, 2... (a GEMS sequence stops at its first empty channel).\nOff: MIDI channel n becomes channel n-1.");
    flow(bw("Export MIDI..."));
    if (ImGui::Button("Export MIDI...")) {
        std::string path, err, nm(d.name, strnlen(d.name, sizeof d.name));
        if (pick_midi_save(path, nm + ".mid")) {
            if (seq_export_midi(a, slot, path, err)) a.message = "exported " + path;
            else a.message = "export failed: " + err;
        }
    }
    tip("Writes the sequence as a format 1 MIDI file (96 ticks per beat, one track per channel). Values MIDI\ncannot carry ride in sequencer-specific events, so importing it here gives back the same events.");

    // ---- tools ----
    if (ImGui::RadioButton("Piano roll", u.view == 0)) u.view = 0;
    ImGui::SameLine();
    if (ImGui::RadioButton("Event list", u.view == 1)) u.view = 1;
    flow(118 + bw("Grid"));
    ImGui::SetNextItemWidth(118);
    if (ImGui::BeginCombo("Grid", kGrids[u.grid_i].name)) {
        for (int k = 0; k < kNumGrids; k++) if (ImGui::Selectable(kGrids[k].name, k == u.grid_i)) u.grid_i = k;
        ImGui::EndCombo();
    }
    tip("Snap for clicks, drags, arrows and quantize. A beat is 24 sub-beats (GEMS's resolution).");
    flow(118 + bw("Length"));
    ImGui::SetNextItemWidth(118);
    if (ImGui::BeginCombo("Length", kGrids[u.len_i].name)) {
        for (int k = 0; k < kNumGrids; k++) if (ImGui::Selectable(kGrids[k].name, k == u.len_i)) u.len_i = k;
        ImGui::EndCombo();
    }
    tip("Length of notes added by clicking.");
    flow(80 + bw("Vel"));
    ImGui::SetNextItemWidth(80);
    ImGui::SliderInt("Vel", &u.velocity, 1, 127);
    flow(60 + bw("Ch"));
    ImGui::SetNextItemWidth(60);
    int ch1 = u.target;
    if (ImGui::SliderInt("Ch", &ch1, 0, std::min(15, nch), "%d", ImGuiSliderFlags_AlwaysClamp)) u.target = ch1;
    tip("Channel new notes and opcodes go to: 0-%d (the existing channels, or the next one).", std::min(15, nch));
    flow(bw("Quantize"));
    ImGui::BeginDisabled(u.sel.empty());
    if (ImGui::Button("Quantize")) cmd_quantize(a, slot, ImGui::GetIO().KeyShift);
    tip("Snap the selected events' times to the grid (Shift: lengths too). Key: Q / Shift+Q.");
    flow(bw("-12"));
    if (ImGui::Button("-12")) cmd_transpose(a, slot, -12);
    flow(bw("-1"));
    if (ImGui::Button("-1")) cmd_transpose(a, slot, -1);
    flow(bw("+1"));
    if (ImGui::Button("+1")) cmd_transpose(a, slot, 1);
    flow(bw("+12"));
    if (ImGui::Button("+12")) cmd_transpose(a, slot, 12);
    tip("Transpose the selected notes (Up/Down arrows, Shift for octaves).");
    ImGui::EndDisabled();
    flow(70);
    ImGui::SetNextItemWidth(70);
    ImGui::SliderFloat("##zoom", &u.ppt, 0.3f, 40.0f, "x %.1f", ImGuiSliderFlags_Logarithmic);
    tip("Horizontal zoom (Ctrl+wheel over the roll). Wheel scrolls pitch, Shift+wheel or middle-drag scrolls time.");
    flow(60);
    ImGui::SetNextItemWidth(60);
    ImGui::SliderFloat("##rowh", &u.row, 5.0f, 22.0f, "h %.0f");
    flow(cw + bw("Follow"));
    ImGui::Checkbox("Follow", &u.follow);
    flow(60 + bw("beats/bar"));
    ImGui::SetNextItemWidth(60);
    ImGui::InputInt("beats/bar", &u.bpb, 0, 0);
    u.bpb = std::clamp(u.bpb, 1, 16);
    tip("For the ruler only: GEMS counts beats, not bars.");


    // ---- problems ----
    // (checked and compiled again only when the model changed)
    static std::vector<SeqProblem> probs;
    static size_t bytes = 0;
    static struct { const void *m; int slot; unsigned long packs; size_t undo, redo; } ck = { nullptr, -1, 0, 0, 0 };
    if (ck.m != m || ck.slot != slot || ck.packs != a.pack_count || ck.undo != a.undo_stack.size() || ck.redo != a.redo_stack.size()) {
        ck = { m, slot, a.pack_count, a.undo_stack.size(), a.redo_stack.size() };
        probs = seq_check(d);
        bytes = 0;
        for (int c = 0; c < nch; c++) bytes += seq_compile(d, c).size();
    }
    {
        int ne = 0, nw = 0;
        for (auto &p : probs) (p.error ? ne : nw)++;
        ImGui::TextDisabled("%d events, %d channel%s in the bank, %zu bytes compiled, %.1f beats.", (int)d.ev.size(), nch, nch == 1 ? "" : "s", bytes, seq_length(d) / 24.0);
        if (ne || nw) {
            ImGui::SameLine();
            ImVec4 col = ne ? ImVec4(1, 0.35f, 0.3f, 1) : ImVec4(1, 0.75f, 0.3f, 1);
            ImGui::PushStyleColor(ImGuiCol_Text, col);
            bool open = ImGui::TreeNodeEx("##probs", ImGuiTreeNodeFlags_NoTreePushOnOpen, "%d error%s, %d warning%s", ne, ne == 1 ? "" : "s", nw, nw == 1 ? "" : "s");
            ImGui::PopStyleColor();
            if (open) {
                for (auto &p : probs) {
                    ImGui::PushStyleColor(ImGuiCol_Text, p.error ? ImVec4(1, 0.45f, 0.4f, 1) : ImVec4(1, 0.8f, 0.4f, 1));
                    ImGui::PushID(&p);
                    if (ImGui::Selectable(p.text.c_str()) && p.event >= 0) set_sel({ (size_t)p.event });
                    ImGui::PopID();
                    ImGui::PopStyleColor();
                }
            }
        }
    }
    if (!g_seq_refusal.empty() && a.message == g_seq_refusal) ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "%s", g_seq_refusal.c_str());

    // ---- body ----
    if (u.view == 0) {
        channel_strip(a, m, d, nch);
        ImGui::SameLine();
        ImGui::BeginGroup();
        piano_roll(a, m, slot, d, ph, nch);
        SeqData d2 = seq_get(*m, slot);          // after this frame's edits
        for (auto it = u.sel.begin(); it != u.sel.end();)
            if (*it >= d2.ev.size()) it = u.sel.erase(it); else ++it;
        inspector(a, slot, d2, seq_driver_channels(d2));
        ImGui::EndGroup();
    } else {
        channel_strip(a, m, d, nch);
        ImGui::SameLine();
        ImGui::BeginGroup();
        event_list(a, slot, d, nch);
        ImGui::EndGroup();
    }
    ImGui::EndGroup();

    if (u.open_report) { ImGui::OpenPopup("MIDI import"); u.open_report = false; }
    if (ImGui::BeginPopupModal("MIDI import", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(560);
        ImGui::TextUnformatted(u.report.c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::Button("OK", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::End();
}

// For the self-test's screenshots (app/seq/selftest_seq.cpp): pick the view and select some notes.
void sequence_editor_show(int view, int select_notes)
{
    u.view = view;
    u.sel.clear();
    u.edit_frame = u.frame + 1;     // not an undo/redo: keep the selection
    if (select_notes > 0) u.pending_select = select_notes;
}
