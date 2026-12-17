// envelope_editor.cpp - the modulator (pitch envelope) editor.
//
// A GEMS modulator is a list of straight segments: an initial pitch offset applied when the modulator is
// triggered on a channel, then segments of {length in ticks, slope per tick}, then the end, where the
// offset is taken off again.  The driver's behaviour was measured, not assumed (tests/test_envsample.c,
// docs/FORMATS.md 3.2): one tick is 1/24 beat, depth is 1/256 semitone, at most 9 segments fit the
// driver's 32-byte buffer, and a length is one byte.
//
// Every control reads the model through app_model() and changes it through app_edit() (one undo step,
// merged while a control is held); the edit repacks the modulator bank and hands it to the running driver.
#include "imgui.h"
#include "../ui.h"
#include "../envsmp.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace envedit {

namespace {

int g_selected = 0;
bool g_held = false;
bool g_panel_hold = false;                          // the held note was started by the panel's own button
int g_held_ch = 0, g_held_note = 60, g_held_env = 0;
double g_press_time = 0;
unsigned long g_keyons0[6] = {};
int g_fm_ch = -1;
struct TraceSample { float ms; float st; };
std::vector<TraceSample> g_trace;
float g_trace_base = 0;
bool g_trace_base_set = false;

uint64_t K(int slot, int param, int idx = 0) { return edit_key(slot, 40 + param, idx, 13); }

double st_of_freq(int freq)
{
    int block = (freq >> 11) & 7, fnum = freq & 0x7FF;
    if (fnum == 0) return 0;
    return 12.0 * std::log2(fnum * std::pow(2.0, block));
}

void edit_env(App &a, int slot, const char *label, uint64_t key, const std::function<void(gems_envelope &)> &fn)
{
    gems_model *m = app_model(a);
    if (!m || slot < 0 || slot >= GEMS_SLOTS) return;
    gems_envelope before = m->env[slot], after = before;
    fn(after);
    if (!memcmp(&before, &after, sizeof before)) return;
    app_edit(a, label, BANK_ENVELOPES, key,
             [slot, after](gems_model &g) { g.env[slot] = after; },
             [slot, before](gems_model &g) { g.env[slot] = before; });
}

}  // namespace

int segments(const gems_envelope &e)
{
    int n = 0;
    while (n < GEMS_ENV_SEGMENTS && (e.seg[n].len & 0xFF) != 0) n++;
    return n;
}

int seg_len(const gems_envelope &e, int i) { return e.seg[i].len & 0xFF; }

int total_ticks(const gems_envelope &e)
{
    int n = 0;
    for (int i = 0; i < segments(e); i++) n += seg_len(e, i);
    return n;
}

double tick_ms(int bpm)
{
    int sbpt = (bpm * 218 * 2) >> 8;            // SETTEMPO: sub-beats per 60 Hz tick, 8 fractional bits
    if (sbpt < 1) sbpt = 1;
    return 256000.0 / (60.0 * sbpt);
}

double sfx_tick_ms() { return 1000.0 / 60.0; }

double offset_after(const gems_envelope &e, int ticks)
{
    long v = e.initial;
    int left = ticks;
    for (int k = 0; k < segments(e); k++)
        for (int j = 0; j < seg_len(e, k); j++) {
            if (left == 0) return v / 256.0;
            v += e.seg[k].slope;
            left--;
        }
    return left == 0 ? v / 256.0 : 0.0;        // the tick after the last segment ends the modulator
}

std::vector<Point> curve(const gems_envelope &e)
{
    std::vector<Point> p;
    long v = e.initial;
    int t = 0;
    p.push_back({ 0, v / 256.0 });
    for (int k = 0; k < segments(e); k++) {
        t += seg_len(e, k);
        v += (long)seg_len(e, k) * e.seg[k].slope;
        p.push_back({ t, v / 256.0 });
    }
    return p;
}

int &selected() { return g_selected; }

int first_free(const gems_model *m, int from)
{
    for (int k = 0; k < GEMS_SLOTS; k++) {
        int i = (from + k) % GEMS_SLOTS;
        if (!gems_env_used(m, i)) return i;
    }
    return -1;
}

bool create(App &a, int slot, const char *name)
{
    gems_model *m = app_model(a);
    if (!m || slot < 0 || slot >= GEMS_SLOTS) return false;
    gems_envelope before = m->env[slot], after;
    gems_envelope_new(&after, name);
    after.initial = -512;                       // a scoop from two semitones flat up to the note
    after.seg[0].len = 12;
    after.seg[0].slope = 43;
    app_edit(a, "new modulator", BANK_ENVELOPES, 0,
             [slot, after](gems_model &g) { g.env[slot] = after; },
             [slot, before](gems_model &g) { g.env[slot] = before; });
    return true;
}

int duplicate(App &a, int src)
{
    gems_model *m = app_model(a);
    if (!m || !gems_env_used(m, src)) return -1;
    int dst = first_free(m, src + 1);
    if (dst < 0) { a.message = "all 128 modulator slots are in use"; return -1; }
    gems_envelope before = m->env[dst], after = m->env[src];
    char n[64];
    snprintf(n, sizeof n, "%.20s copy", after.name);
    gems_set_name(after.name, sizeof after.name, n);
    app_edit(a, "duplicate modulator", BANK_ENVELOPES, 0,
             [dst, after](gems_model &g) { g.env[dst] = after; },
             [dst, before](gems_model &g) { g.env[dst] = before; });
    return dst;
}

void remove(App &a, int slot)
{
    gems_model *m = app_model(a);
    if (!m || !gems_env_used(m, slot)) return;
    gems_envelope before = m->env[slot];
    app_edit(a, "delete modulator", BANK_ENVELOPES, 0,
             [slot](gems_model &g) { gems_env_clear(&g, slot); },
             [slot, before](gems_model &g) { g.env[slot] = before; });
}

void swap_slots(App &a, int i, int j)
{
    if (i < 0 || j < 0 || i >= GEMS_SLOTS || j >= GEMS_SLOTS || i == j) return;
    app_edit(a, "move modulator", BANK_ENVELOPES, 0,
             [i, j](gems_model &g) { std::swap(g.env[i], g.env[j]); },
             [i, j](gems_model &g) { std::swap(g.env[i], g.env[j]); });
}

void rename(App &a, int slot, const char *name, uint64_t key)
{
    std::string n = name;
    edit_env(a, slot, "rename modulator", key, [&](gems_envelope &e) { gems_set_name(e.name, sizeof e.name, n.c_str()); });
}

void set_initial(App &a, int slot, int value, uint64_t key)
{
    value = std::clamp(value, -kMaxInitial, kMaxInitial);
    edit_env(a, slot, "modulator initial level", key, [&](gems_envelope &e) { e.initial = (int16_t)value; });
}

void set_segment(App &a, int slot, int idx, int len, int slope, uint64_t key)
{
    len = std::clamp(len, 1, kMaxLen);
    slope = std::clamp(slope, -32768, 32767);
    edit_env(a, slot, "modulator segment", key, [&](gems_envelope &e) {
        int n = segments(e);
        if (idx < 0 || idx > n || idx >= GEMS_ENV_SEGMENTS) return;
        if (idx == n && n >= kMaxSegments) return;
        e.seg[idx].len = (uint16_t)len;
        e.seg[idx].slope = (int16_t)slope;
    });
}

bool insert_segment(App &a, int slot, int at, int len, int slope)
{
    gems_model *m = app_model(a);
    if (!m) return false;
    if (segments(m->env[slot]) >= kMaxSegments) {
        a.message = "a modulator holds at most 9 segments (the driver's 32-byte buffer)";
        return false;
    }
    len = std::clamp(len, 1, kMaxLen);
    slope = std::clamp(slope, -32768, 32767);
    edit_env(a, slot, "insert segment", 0, [&](gems_envelope &e) {
        int n = segments(e);
        at = std::clamp(at, 0, n);
        for (int i = n; i > at; i--) e.seg[i] = e.seg[i - 1];
        e.seg[at].len = (uint16_t)len;
        e.seg[at].slope = (int16_t)slope;
    });
    return true;
}

void split_at(App &a, int slot, int tick)
{
    gems_model *m = app_model(a);
    if (!m || tick <= 0) return;
    const gems_envelope &e = m->env[slot];
    int n = segments(e);
    if (n >= kMaxSegments) { a.message = "a modulator holds at most 9 segments (the driver's 32-byte buffer)"; return; }
    int start = 0;
    for (int k = 0; k < n; k++) {
        int L = seg_len(e, k);
        if (tick > start && tick < start + L) {
            int l1 = tick - start, l2 = L - l1, sl = e.seg[k].slope;
            edit_env(a, slot, "add point", 0, [&](gems_envelope &x) {
                for (int i = n; i > k + 1; i--) x.seg[i] = x.seg[i - 1];
                x.seg[k].len = (uint16_t)l1;
                x.seg[k + 1].len = (uint16_t)l2;
                x.seg[k + 1].slope = (int16_t)sl;
            });
            return;
        }
        start += L;
    }
    if (tick > start)                                  // beyond the end: a flat segment out to the click
        set_segment(a, slot, n, std::min(tick - start, kMaxLen), 0, 0);
}

void remove_segment(App &a, int slot, int idx)
{
    edit_env(a, slot, "delete segment", 0, [&](gems_envelope &e) {
        int n = segments(e);
        if (idx < 0 || idx >= n) return;
        for (int i = idx; i < GEMS_ENV_SEGMENTS - 1; i++) e.seg[i] = e.seg[i + 1];
        e.seg[GEMS_ENV_SEGMENTS - 1] = gems_env_segment{ 0, 0 };
    });
}

void move_segment(App &a, int slot, int idx, int delta)
{
    edit_env(a, slot, "move segment", 0, [&](gems_envelope &e) {
        int n = segments(e), j = idx + delta;
        if (idx < 0 || idx >= n || j < 0 || j >= n) return;
        std::swap(e.seg[idx], e.seg[j]);
    });
}

void trim_to_driver(App &a, int slot)
{
    edit_env(a, slot, "trim modulator to 9 segments", 0, [&](gems_envelope &e) {
        for (int i = kMaxSegments; i < GEMS_ENV_SEGMENTS; i++) e.seg[i] = gems_env_segment{ 0, 0 };
        for (int i = 0; i < kMaxSegments; i++)
            if ((e.seg[i].len & 0xFF) == 0) e.seg[i] = gems_env_segment{ 0, 0 };
    });
}

// ---- audition ----

bool audition_held() { return g_held; }

void audition_press(App &a, int slot)
{
    if (g_held || !a.eng) return;
    g_held = true;
    g_held_ch = a.channel;
    g_held_note = a.test_note;
    g_held_env = slot;
    g_press_time = ImGui::GetTime();
    for (int i = 0; i < 6; i++) g_keyons0[i] = a.meters.fm_keyons[i];
    g_fm_ch = -1;
    g_trace.clear();
    g_trace_base_set = false;
    engine_retrig_env(a.eng, g_held_ch, 1);         // retrigger on, then the modulator: it starts with the note on
    engine_set_env(a.eng, g_held_ch, slot);
    app_note_on(a, g_held_note);
}

void audition_release(App &a)
{
    if (!g_held) return;
    g_held = false;
    app_note_off(a, g_held_note);
    if (a.eng) engine_retrig_env(a.eng, g_held_ch, 0);     // leave the channel as it was
}

namespace {

// ---- the graph ----

struct Axes {
    double tmax = 48, ymin = -1, ymax = 1;
};
Axes g_axes;
bool g_dragging = false;

const char *kDepthName[3] = { "semitones", "cents", "1/256 semitone" };

double depth_to_unit(double raw, int unit) { return unit == 0 ? raw / 256.0 : unit == 1 ? raw * 100.0 / 256.0 : raw; }
double depth_from_unit(double v, int unit) { return unit == 0 ? v * 256.0 : unit == 1 ? v * 256.0 / 100.0 : v; }

bool handle(const char *id, ImVec2 pos, ImVec2 *mouse, ImU32 col, bool hollow = false)
{
    ImVec2 save = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(pos.x - 8, pos.y - 8));
    ImGui::InvisibleButton(id, ImVec2(16, 16));
    bool active = ImGui::IsItemActive(), hov = ImGui::IsItemHovered();
    ImGui::SetCursorScreenPos(save);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    float r = active || hov ? 6.5f : 5.0f;
    if (hollow) dl->AddCircle(pos, r, col, 0, 2.0f);
    else dl->AddCircleFilled(pos, r, col);
    dl->AddCircle(pos, r, IM_COL32(0, 0, 0, 140));
    if (active) *mouse = ImGui::GetIO().MousePos;
    return active;
}

void tip(const char *fmt, ...)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) return;
    char b[640];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    ImGui::SetTooltip("%s", b);
}

struct View {
    bool snap = false;
    int time_unit = 0;          // 0 ticks, 1 ms
    int depth_unit = 0;
    bool sfx = false;
};
View g_view;

double tick_len_ms(const App &a, const View &v) { return v.sfx ? sfx_tick_ms() : tick_ms(a.tempo); }

void graph(App &a, int slot, ImVec2 size)
{
    gems_model *m = app_model(a);
    const gems_envelope &e = m->env[slot];
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float padl = 46, padr = 14, padt = 10, padb = 24;
    std::vector<Point> pts = curve(e);
    int total = total_ticks(e);
    double T = tick_len_ms(a, g_view);

    // axes: frozen while a point is dragged, so the picture does not slide under the mouse
    if (!g_dragging) {
        double ymin = 0, ymax = 0;
        for (auto &q : pts) { ymin = std::min(ymin, q.st); ymax = std::max(ymax, q.st); }
        double pad = std::max(0.5, (ymax - ymin) * 0.12);
        g_axes.ymin = std::floor((ymin - pad) * 2) / 2;
        g_axes.ymax = std::ceil((ymax + pad) * 2) / 2;
        if (g_axes.ymax - g_axes.ymin < 3) { g_axes.ymin -= 1.5; g_axes.ymax += 1.5; }
        g_axes.tmax = std::max(24.0, std::ceil((total + 6) / 12.0) * 12.0);
        if (g_held) g_axes.tmax = std::max(g_axes.tmax, 24.0);
    }
    float x0 = p.x + padl, x1 = p.x + size.x - padr, ytop = p.y + padt, ybot = p.y + size.y - padb;
    auto X = [&](double t) { return (float)(x0 + t / g_axes.tmax * (x1 - x0)); };
    auto Y = [&](double st) { return (float)(ybot - (st - g_axes.ymin) / (g_axes.ymax - g_axes.ymin) * (ybot - ytop)); };
    auto tick_at = [&](float mx) { return (mx - x0) / (x1 - x0) * g_axes.tmax; };
    auto st_at = [&](float my) { return g_axes.ymin + (ybot - my) / (ybot - ytop) * (g_axes.ymax - g_axes.ymin); };

    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), ImGui::GetColorU32(ImGuiCol_ChildBg), 3);
    ImU32 grid = IM_COL32(128, 128, 128, 40), axis = IM_COL32(128, 128, 128, 120), txt = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    // pitch grid: whole semitones, labelled where there is room
    {
        double span = g_axes.ymax - g_axes.ymin;
        int step = span > 48 ? 12 : span > 24 ? 4 : span > 12 ? 2 : 1;
        for (int s = (int)std::ceil(g_axes.ymin / step) * step; s <= g_axes.ymax; s += step) {
            dl->AddLine(ImVec2(x0, Y(s)), ImVec2(x1, Y(s)), s == 0 ? axis : grid, s == 0 ? 1.5f : 1.0f);
            char b[16];
            snprintf(b, sizeof b, "%+d", s);
            dl->AddText(ImVec2(p.x + 6, Y(s) - 7), txt, b);
        }
        dl->AddText(ImVec2(p.x + 6, ytop - 9), txt, "st");
    }
    // time grid
    {
        static const double steps[] = { 1, 2, 4, 6, 12, 24, 48, 96 };
        double st = 96;
        for (double c : steps)
            if (c / g_axes.tmax * (x1 - x0) >= 46) { st = c; break; }
        for (double t = 0; t <= g_axes.tmax + 0.001; t += st) {
            dl->AddLine(ImVec2(X(t), ytop), ImVec2(X(t), ybot), grid);
            char b[24];
            if (g_view.time_unit == 0) snprintf(b, sizeof b, "%g", t);
            else snprintf(b, sizeof b, "%.0f ms", t * T);
            dl->AddText(ImVec2(X(t) + 3, ybot + 4), txt, b);
        }
    }
    // the curve: the initial jump, the segments, and the drop back to the note's own pitch
    ImU32 col = ImGui::GetColorU32(ImGuiCol_SliderGrab);
    ImU32 txtc = ImGui::GetColorU32(ImGuiCol_Text);
    dl->AddLine(ImVec2(X(0), Y(0)), ImVec2(X(0), Y(pts[0].st)), col, 1.5f);
    for (size_t i = 1; i < pts.size(); i++)
        dl->AddLine(ImVec2(X(pts[i - 1].tick), Y(pts[i - 1].st)), ImVec2(X(pts[i].tick), Y(pts[i].st)), col, 2.5f);
    {
        ImVec2 last(X(pts.back().tick), Y(pts.back().st));
        float xe = X(pts.back().tick + 1);
        for (int i = 0; i < 6; i += 2) {
            float u0 = i / 6.0f, u1 = (i + 1) / 6.0f;
            dl->AddLine(ImVec2(last.x + (xe - last.x) * u0, last.y + (Y(0) - last.y) * u0),
                        ImVec2(last.x + (xe - last.x) * u1, last.y + (Y(0) - last.y) * u1), col, 1.5f);
        }
        dl->AddLine(ImVec2(xe, Y(0)), ImVec2(x1, Y(0)), IM_COL32(160, 160, 160, 160), 2.0f);
        dl->AddText(ImVec2(std::min(xe + 4, x1 - 150), Y(0) + 3), txt, "then the note's own pitch");
    }

    // what the chip actually did while the test note was held
    if (g_held || !g_trace.empty()) {
        ImU32 mc = IM_COL32(90, 200, 255, 220);
        for (size_t i = 1; i < g_trace.size(); i++) {
            float ta = g_trace[i - 1].ms / (float)T, tb = g_trace[i].ms / (float)T;
            if (tb > g_axes.tmax) break;
            dl->AddLine(ImVec2(X(ta), Y(g_trace[i - 1].st)), ImVec2(X(tb), Y(g_trace[i].st)), mc, 1.5f);
        }
        if (g_held) {
            double now = (ImGui::GetTime() - g_press_time) * 1000.0 / T;
            if (now <= g_axes.tmax) dl->AddLine(ImVec2(X(now), ytop), ImVec2(X(now), ybot), IM_COL32(255, 255, 255, 110));
        }
    }

    // handles
    ImGui::PushID("graph");
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton("##plot", size, ImGuiButtonFlags_MouseButtonLeft);
    bool plot_hov = ImGui::IsItemHovered();
    bool plot_dbl = plot_hov && ImGui::IsMouseDoubleClicked(0);
    ImVec2 mp = ImGui::GetIO().MousePos;
    bool any_active = false, any_hov = false;
    ImVec2 m2;
    // point 0: the initial level
    ImGui::PushID(slot);
    for (size_t i = 0; i < pts.size(); i++) {
        char id[16];
        snprintf(id, sizeof id, "p%d", (int)i);
        ImVec2 pos(X(pts[i].tick), Y(pts[i].st));
        ImGui::PushID(id);
        if (handle("h", pos, &m2, i == 0 ? txtc : col, i == 0)) {
            any_active = true;
            double st = st_at(m2.y);
            if (g_view.snap) st = std::round(st);
            if (i == 0) {
                set_initial(a, slot, (int)std::lround(st * 256.0), K(slot, 1));
            } else {
                int k = (int)i - 1;
                int start = pts[i - 1].tick;
                int len = std::clamp((int)std::lround(tick_at(m2.x)) - start, 1, kMaxLen);
                int slope = (int)std::lround((st - pts[i - 1].st) * 256.0 / len);
                set_segment(a, slot, k, len, slope, K(slot, 2, k));
            }
        }
        if (ImGui::IsItemHovered()) {
            any_hov = true;
            if (i == 0)
                ImGui::SetTooltip("Initial level: %+.2f st (%d)\nDrag up or down. Applied the instant the modulator triggers.", pts[0].st, e.initial);
            else
                ImGui::SetTooltip("End of segment %d: tick %d, %+.2f st\nDrag: left/right sets the length, up/down the slope.\nRight-click for more.",
                                  (int)i, pts[i].tick, pts[i].st);
        }
        if (i > 0 && ImGui::BeginPopupContextItem("ctx")) {
            if (ImGui::MenuItem("Insert a point after")) insert_segment(a, slot, (int)i, 12, 0);
            if (ImGui::MenuItem("Delete this segment")) remove_segment(a, slot, (int)i - 1);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    ImGui::PopID();
    g_dragging = any_active;
    if (plot_dbl && !any_hov) {
        int t = (int)std::lround(tick_at(mp.x));
        if (mp.x > x0 && t > 0) split_at(a, slot, t);
    }
    if (plot_hov && !any_hov && !any_active && mp.x > x0 && mp.x < x1 && mp.y > ytop && mp.y < ybot)
        ImGui::SetTooltip("tick %.0f  (%.0f ms)   %+.2f st\nDouble-click to add a point.", tick_at(mp.x), tick_at(mp.x) * T, st_at(mp.y));
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + size.y + 2));
}

// ---- table of segments ----

bool input_double(const char *id, double *v, const char *fmt, double step = 0)
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    return ImGui::InputDouble(id, v, step, 0, fmt, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll) ||
           (ImGui::IsItemDeactivatedAfterEdit());
}

void segment_table(App &a, int slot)
{
    gems_model *m = app_model(a);
    const gems_envelope &e = m->env[slot];
    int n = segments(e);
    double T = tick_len_ms(a, g_view);
    const char *dunit = g_view.depth_unit == 0 ? "st" : g_view.depth_unit == 1 ? "cents" : "1/256";
    if (ImGui::BeginTable("segs", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY,
                          ImVec2(0, std::max(80.0f, ImGui::GetContentRegionAvail().y)))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 26);
        ImGui::TableSetupColumn(g_view.time_unit == 0 ? "Length (ticks)" : "Length (ms)", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Slope per tick (1/256 st)", ImGuiTableColumnFlags_WidthStretch, 1.1f);
        char hdr[48];
        snprintf(hdr, sizeof hdr, "Change over segment (%s)", dunit);
        ImGui::TableSetupColumn(hdr, ImGuiTableColumnFlags_WidthStretch, 1.1f);
        snprintf(hdr, sizeof hdr, "Ends at (%s)", dunit);
        ImGui::TableSetupColumn(hdr, ImGuiTableColumnFlags_WidthStretch, 0.9f);
        ImGui::TableSetupColumn("From (ms)", ImGuiTableColumnFlags_WidthFixed, 66);
        ImGui::TableSetupColumn("##tools", ImGuiTableColumnFlags_WidthFixed, 120);
        ImGui::TableHeadersRow();

        // row for the initial level
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted("0");
        ImGui::TableNextColumn(); ImGui::TextDisabled("initial level");
        ImGui::TableNextColumn();
        {
            int v = e.initial;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputInt("##init", &v, 0, 0)) set_initial(a, slot, v, K(slot, 3));
            tip("Pitch offset applied the moment the modulator triggers, in 1/256 semitone (+-%d, eight octaves).", kMaxInitial);
        }
        ImGui::TableNextColumn(); ImGui::TextDisabled("-");
        ImGui::TableNextColumn();
        {
            double v = depth_to_unit(e.initial, g_view.depth_unit);
            if (input_double("##initu", &v, g_view.depth_unit == 0 ? "%.3f" : "%.1f"))
                set_initial(a, slot, (int)std::lround(depth_from_unit(v, g_view.depth_unit)), K(slot, 3));
        }
        ImGui::TableNextColumn(); ImGui::TextUnformatted("0");
        ImGui::TableNextColumn();

        long level = e.initial;
        int tick = 0;
        for (int i = 0; i < GEMS_ENV_SEGMENTS && (e.seg[i].len & 0xFF) != 0; i++) {
            int L = seg_len(e, i);
            ImGui::TableNextRow();
            ImGui::PushID(i);
            ImGui::TableNextColumn();
            bool over = i >= kMaxSegments;
            if (over) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 120, 80, 255));
            ImGui::Text("%d", i + 1);
            if (over) { ImGui::PopStyleColor(); tip("Beyond the driver's buffer: it never reads this far. Trim to 9."); }
            ImGui::TableNextColumn();
            {
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (g_view.time_unit == 0) {
                    int v = L;
                    if (ImGui::InputInt("##len", &v, 0, 0)) set_segment(a, slot, i, v, e.seg[i].slope, K(slot, 4, i));
                } else {
                    double v = L * T;
                    if (input_double("##lenms", &v, "%.1f")) set_segment(a, slot, i, (int)std::lround(v / T), e.seg[i].slope, K(slot, 4, i));
                }
                tip("Segment length: 1-255 ticks of 1/24 beat (%.1f ms each at %d bpm).\nThe driver's length is one byte.", T, a.tempo);
            }
            ImGui::TableNextColumn();
            {
                int v = e.seg[i].slope;
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputInt("##slope", &v, 0, 0)) set_segment(a, slot, i, L, v, K(slot, 5, i));
                tip("Pitch added every tick, in 1/256 semitone (%.3f st = %.1f cents per tick).", e.seg[i].slope / 256.0, e.seg[i].slope * 100.0 / 256.0);
            }
            ImGui::TableNextColumn();
            {
                double v = depth_to_unit((double)L * e.seg[i].slope, g_view.depth_unit);
                if (input_double("##chg", &v, g_view.depth_unit == 0 ? "%+.3f" : "%+.1f")) {
                    double raw = depth_from_unit(v, g_view.depth_unit);
                    set_segment(a, slot, i, L, (int)std::lround(raw / L), K(slot, 5, i));
                }
                tip("Total pitch change over the segment: length x slope. Typing a value sets the slope to the nearest whole step per tick.");
            }
            level += (long)L * e.seg[i].slope;
            ImGui::TableNextColumn();
            ImGui::TextDisabled(g_view.depth_unit == 0 ? "%+.2f" : "%+.0f", depth_to_unit((double)level, g_view.depth_unit));
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%.0f", tick * T);
            tick += L;
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("Up")) move_segment(a, slot, i, -1);
            ImGui::SameLine();
            if (ImGui::SmallButton("Dn")) move_segment(a, slot, i, 1);
            ImGui::SameLine();
            if (ImGui::SmallButton("Ins")) insert_segment(a, slot, i + 1, 12, 0);
            tip("Insert a flat 12-tick segment after this one.");
            ImGui::SameLine();
            if (ImGui::SmallButton("Del")) remove_segment(a, slot, i);
            ImGui::PopID();
            if (level > kMaxInitial * 2 || level < -kMaxInitial * 2) { /* shown in red by the graph's range */ }
        }
        ImGui::EndTable();
    }
    (void)n;
}

void list_panel(App &a, gems_model *m)
{
    static bool show_empty = false;
    int &sel = g_selected;
    sel = std::clamp(sel, 0, GEMS_SLOTS - 1);
    bool used = gems_env_used(m, sel);
    if (ImGui::Button("New")) {
        int slot = !used ? sel : first_free(m, sel);
        if (slot < 0) a.message = "all 128 modulator slots are in use";
        else { create(a, slot, "New modulator"); sel = slot; }
    }
    ImGui::SameLine();
    if (ImGui::Button("Copy") && used) {
        int d = duplicate(a, sel);
        if (d >= 0) sel = d;
    }
    ImGui::SameLine();
    if (ImGui::Button("Del") && used) remove(a, sel);
    ImGui::SameLine();
    bool up = ImGui::Button("Up");
    ImGui::SameLine();
    bool dn = ImGui::Button("Dn");
    if ((up || dn) && used) {
        int d = sel + (up ? -1 : 1);
        if (d >= 0 && d < GEMS_SLOTS) { swap_slots(a, sel, d); sel = d; }
    }
    tip("Modulator numbers are what sequences refer to (controller 80): moving one changes its number.");
    ImGui::Checkbox("Show empty slots", &show_empty);
    if (ImGui::BeginTable("envs", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 30);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Seg", ImGuiTableColumnFlags_WidthFixed, 30);
        ImGui::TableSetupColumn("Ticks", ImGuiTableColumnFlags_WidthFixed, 40);
        ImGui::TableHeadersRow();
        for (int i = 0; i < GEMS_SLOTS; i++) {
            bool u = gems_env_used(m, i);
            if (!u && !show_empty && i != sel) continue;
            const gems_envelope &e = m->env[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char num[16];
            snprintf(num, sizeof num, "%d", i);
            if (!u) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(num, sel == i, ImGuiSelectableFlags_SpanAllColumns)) sel = i;
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(u ? e.name : "-");
            ImGui::TableNextColumn();
            if (u) ImGui::Text("%d", segments(e));
            ImGui::TableNextColumn();
            if (u) ImGui::Text("%d", total_ticks(e));
            if (!u) ImGui::PopStyleColor();
        }
        ImGui::EndTable();
    }
}

void detail_panel(App &a, gems_model *m, int slot)
{
    if (!gems_env_used(m, slot)) {
        ImGui::Text("Modulator %d is empty.", slot);
        if (ImGui::Button("Create one here")) create(a, slot, "New modulator");
        ImGui::TextDisabled("A modulator bends the pitch of every note on a channel over time.");
        return;
    }
    const gems_envelope &e = m->env[slot];

    // title row: number, name, audition
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Modulator %d", slot);
    ImGui::SameLine();
    char name[GEMS_ENV_NAME_LEN];
    snprintf(name, sizeof name, "%s", e.name);
    ImGui::SetNextItemWidth(200);
    if (ImGui::InputText("##name", name, sizeof name)) rename(a, slot, name, K(slot, 0));
    tip("Names are for your convenience: sequences use only the number.");
    ImGui::SameLine();

    bool can_play = a.eng && gems_patch_used(m, a.sel_patch) && m->patch[a.sel_patch].type != GEMS_PATCH_DIGITAL;
    ImGui::BeginDisabled(!can_play);
    ImGui::Button("Hold to play");
    bool want = ImGui::IsItemActive() && can_play;
    ImGui::EndDisabled();
    tip(can_play ? "Hold: plays the note at right on channel %d with patch %d and this modulator attached (retrigger on, so it\n"
                   "starts with the note). The blue line is the pitch the YM2612 was actually given."
                 : "Select an FM or PSG patch in the Patches panel to hear the modulator on it.",
        a.channel + 1, a.sel_patch);
    if (want && !g_held) { audition_press(a, slot); g_panel_hold = true; }
    if (!want && g_held && g_panel_hold) audition_release(a);
    if (!want) g_panel_hold = false;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(84);
    int tn = a.test_note;
    if (ImGui::InputInt("##tn", &tn, 1, 12)) {
        if (g_held) audition_release(a);
        a.test_note = std::clamp(tn, 12, 107);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s patch %d", note_name(a.test_note).c_str(), a.sel_patch);

    // units
    ImGui::SetNextItemWidth(130);
    ImGui::Combo("Time", &g_view.time_unit, "ticks (1/24 beat)\0milliseconds\0");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130);
    ImGui::Combo("Depth", &g_view.depth_unit, "semitones\0cents\0raw 1/256 st\0");
    ImGui::SameLine();
    ImGui::Checkbox("Snap to semitones", &g_view.snap);
    ImGui::SameLine();
    ImGui::Checkbox("Effects time base", &g_view.sfx);
    tip("A channel on the effects time base ticks at a fixed 150 bpm (60 per second) whatever the music tempo.\nOtherwise a tick lasts 20.9 ms at 120 bpm: set the tempo in Transport.");

    // limits and totals
    int n = segments(e), total = total_ticks(e);
    double T = tick_len_ms(a, g_view);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%d segment%s, %d ticks = %.0f ms (%.1f ms per tick at %s). Buffer: %d of 32 bytes.",
                        n, n == 1 ? "" : "s", total, total * T, T, g_view.sfx ? "150 bpm" : (std::to_string(a.tempo) + " bpm").c_str(), 2 + 3 * n + 1);
    ImGui::PopTextWrapPos();
    if (n > kMaxSegments) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(240, 120, 80, 255));
        ImGui::TextWrapped("This modulator has %d segments; the driver copies 32 bytes, so it holds at most 9 and misreads the rest.", n);
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::SmallButton("Trim to 9")) trim_to_driver(a, slot);
    }
    for (int i = 0; i < GEMS_ENV_SEGMENTS; i++)
        if (e.seg[i].len > 255 && (e.seg[i].len & 0xFF)) {
            ImGui::TextColored(ImVec4(0.94f, 0.47f, 0.31f, 1), "Segment %d is stored as %d ticks; the driver reads only the low byte (%d).", i + 1, e.seg[i].len, e.seg[i].len & 0xFF);
            break;
        }
    {   // the running total leaving the range the chip can follow
        long v = e.initial;
        bool out = std::abs(v) > kMaxInitial;
        for (int i = 0; i < n; i++) { v += (long)seg_len(e, i) * e.seg[i].slope; out = out || std::abs(v) > kMaxInitial; }
        if (out) ImGui::TextColored(ImVec4(0.94f, 0.47f, 0.31f, 1), "The pitch leaves +-8 octaves: the excess is clipped to the chip's range.");
    }

    // live pitch trace while held
    if (g_held) {
        double ms = (ImGui::GetTime() - g_press_time) * 1000.0;
        if (g_fm_ch < 0)
            for (int i = 0; i < 6; i++)
                if (a.meters.fm_keyons[i] != g_keyons0[i] && a.meters.fm_key[i]) { g_fm_ch = i; break; }
        if (g_fm_ch >= 0) {
            double st = st_of_freq(a.meters.fm_freq[g_fm_ch]);
            if (!g_trace_base_set) {
                double T0 = tick_ms(a.tempo);
                g_trace_base = (float)(st - offset_after(e, (int)std::floor(ms / T0) + 1));
                g_trace_base_set = true;
            }
            g_trace.push_back({ (float)ms, (float)(st - g_trace_base) });
        }
    }

    float avail = ImGui::GetContentRegionAvail().y;
    float gh = std::clamp(avail * 0.55f, 120.0f, 380.0f);
    graph(a, slot, ImVec2(ImGui::GetContentRegionAvail().x, gh));
    tip("Click and drag the round points. The open circle is the initial level, the others are segment ends.\nDouble-click empty space to add a point, right-click a point to insert or delete.");
    segment_table(a, slot);
}

}  // namespace

}  // namespace envedit

void panel_envelope_editor(App &a)
{
    ImGui::Begin("Envelope Editor");
    gems_model *m = app_model(a);
    if (!m) {
        ImGui::TextDisabled("No project open.");
        ImGui::End();
        return;
    }
    if (envedit::g_held && envedit::g_panel_hold && !ImGui::IsMouseDown(0) && !ImGui::IsWindowFocused()) envedit::audition_release(a);
    ImGui::BeginChild("##envlist", ImVec2(250, 0), ImGuiChildFlags_Borders);
    envedit::list_panel(a, m);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##envdetail", ImVec2(0, 0), ImGuiChildFlags_None);
    envedit::detail_panel(a, m, envedit::g_selected);
    ImGui::EndChild();
    ImGui::End();
}
