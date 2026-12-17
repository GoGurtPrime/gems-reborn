// patch_editor.cpp - the FM, PSG and digital patch editors.
//
// Every control reads the model through app_model() and changes it through
// app_edit_patch(), which makes one undo step (merged while a control is held),
// repacks the patch bank and hands it to the running driver.
#include "imgui.h"
#include "../ui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace {

enum Param {
    P_NAME = 1, P_TYPE, P_ALG, P_FB, P_LFO_ON, P_LFO_FREQ, P_AMS, P_PMS, P_LEFT, P_RIGHT, P_CH3, P_CH3_BLOCK, P_CH3_FNUM,
    P_ENABLE, P_AM, P_MUL, P_DT, P_RS, P_TL, P_AR, P_D1R, P_SL, P_D2R, P_RR,
    P_H_PEAK, P_H_DECAY, P_H_SUSTAIN, P_H_RELEASE,
    P_PSG_NOISE_WHITE, P_PSG_DIV, P_PSG_AR, P_PSG_AL, P_PSG_DR, P_PSG_SL, P_PSG_RR
};

uint64_t K(int slot, int param, int op = 0) { return edit_key(slot, param, op, 7); }

void edit_fm(App &a, int slot, const char *label, uint64_t key, const std::function<void(gems_fm &)> &fn)
{
    app_edit_patch(a, slot, label, key, [&](gems_patch &p) {
        gems_fm f;
        gems_fm_get(&p, &f);
        fn(f);
        gems_fm_set(&p, &f);
    });
}

void edit_psg(App &a, int slot, const char *label, uint64_t key, const std::function<void(gems_psg &)> &fn)
{
    app_edit_patch(a, slot, label, key, [&](gems_patch &p) {
        gems_psg s;
        gems_psg_get(&p, &s);
        fn(s);
        gems_psg_set(&p, &s);
    });
}

const int kBlock[4] = { 0, 2, 1, 3 };       // operator -> position of its 6 bytes in the patch (register order 1, 3, 2, 4)

const char *kAlgName[8] = {
    "Serial 4-operator", "Double-modulation serial 3-operator", "Double-modulation 1", "Double-modulation 2",
    "Serial 2-operator, 2-channel", "Common-modulation 3-channel", "Serial 2-operator, 2-sinusoid", "4-channel sinusoidal" };

struct AlgLayout { float x[4], y[4]; int edges[4][2]; int ne; unsigned carriers; int cols; float rows; };
const AlgLayout kAlg[8] = {
    { { 0, 1, 2, 3 }, { 0, 0, 0, 0 }, { { 0, 1 }, { 1, 2 }, { 2, 3 } }, 3, 8, 4, 1 },
    { { 0, 0, 1, 2 }, { 0, 1, .5f, .5f }, { { 0, 2 }, { 1, 2 }, { 2, 3 } }, 3, 8, 3, 2 },
    { { 0, 0, 1, 2 }, { 0, 1, 1, .5f }, { { 0, 3 }, { 1, 2 }, { 2, 3 } }, 3, 8, 3, 2 },
    { { 0, 1, 1, 2 }, { 0, 0, 1, .5f }, { { 0, 1 }, { 1, 3 }, { 2, 3 } }, 3, 8, 3, 2 },
    { { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { { 0, 1 }, { 2, 3 } }, 2, 10, 2, 2 },
    { { 0, 1, 1, 1 }, { .5f, 0, .5f, 1 }, { { 0, 1 }, { 0, 2 }, { 0, 3 } }, 3, 14, 2, 2 },
    { { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { { 0, 1 } }, 1, 14, 2, 2 },
    { { 0, 1, 2, 3 }, { 0, 0, 0, 0 }, { { 0, 0 } }, 0, 15, 4, 1 },
};

void tip(const char *fmt, ...)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) return;
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    ImGui::SetTooltip("%s", b);
}

float hz_of(int block, int fnum) { return (float)(fnum * (double)GEMS_SAMPLE_RATE * std::ldexp(1.0, block - 1) / 1048576.0); }

// ---- algorithm diagram ----

void draw_algorithm(const gems_fm &f, ImVec2 size)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), ImGui::GetColorU32(ImGuiCol_ChildBg), 4);
    const AlgLayout &L = kAlg[f.alg & 7];
    const float bw = 34, bh = 24, pad = 14, outw = 26;
    float gw = size.x - 2 * pad - bw - outw, gh = size.y - 2 * pad - bh - 8;
    ImU32 line = ImGui::GetColorU32(ImGuiCol_Text, 0.7f), accent = ImGui::GetColorU32(ImGuiCol_SliderGrab);
    ImVec2 c[4];
    for (int i = 0; i < 4; i++)
        c[i] = ImVec2(p.x + pad + (L.cols > 1 ? L.x[i] * gw / (L.cols - 1) : 0), p.y + pad + 8 + (L.rows > 1 ? L.y[i] * gh / (L.rows - 1) : gh / 2));
    for (int e = 0; e < L.ne; e++) {
        int s = L.edges[e][0], d = L.edges[e][1];
        ImVec2 a0(c[s].x + bw, c[s].y + bh / 2), b0(c[d].x, c[d].y + bh / 2);
        dl->AddLine(a0, b0, line, 1.5f);
        dl->AddTriangleFilled(b0, ImVec2(b0.x - 6, b0.y - 3.5f), ImVec2(b0.x - 6, b0.y + 3.5f), line);
    }
    for (int i = 0; i < 4; i++) {
        bool carrier = (L.carriers >> i) & 1;
        ImVec2 r1 = c[i], r2(c[i].x + bw, c[i].y + bh);
        bool on = f.op[i].enabled;
        dl->AddRectFilled(r1, r2, ImGui::GetColorU32(ImGuiCol_FrameBg), 3);
        dl->AddRect(r1, r2, carrier ? accent : line, 3, 0, carrier ? 2.5f : 1.2f);
        char t[4];
        snprintf(t, sizeof t, "%d", i + 1);
        ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(r1.x + (bw - ts.x) / 2, r1.y + (bh - ts.y) / 2), ImGui::GetColorU32(ImGuiCol_Text, on ? 1.0f : 0.35f), t);
        if (carrier) {
            ImVec2 a0(r2.x, r2.y - bh / 2), b0(p.x + size.x - 8, a0.y);
            dl->AddLine(a0, b0, accent, 2.0f);
            dl->AddTriangleFilled(b0, ImVec2(b0.x - 6, b0.y - 3.5f), ImVec2(b0.x - 6, b0.y + 3.5f), accent);
        }
    }
    if (f.fb) {                                            // operator 1 feeds back on itself
        ImVec2 a0(c[0].x + bw * 0.7f, c[0].y), b0(c[0].x + bw * 0.3f, c[0].y);
        dl->AddBezierCubic(a0, ImVec2(a0.x + 8, a0.y - 16), ImVec2(b0.x - 8, b0.y - 16), b0, line, 1.2f);
        char t[16];
        snprintf(t, sizeof t, "fb %d", f.fb);
        dl->AddText(ImVec2(c[0].x - 2, c[0].y - 20), ImGui::GetColorU32(ImGuiCol_TextDisabled), t);
    }
    dl->AddText(ImVec2(p.x + 6, p.y + size.y - 18), ImGui::GetColorU32(ImGuiCol_TextDisabled), "carriers outlined");
    ImGui::Dummy(size);
}

// ---- FM operator envelope: drawn, and draggable ----

float rate_w(int rate)      // fraction of a segment's width that a rate (0..31) takes; slower rate = longer
{
    if (rate <= 0) return 1.0f;
    return std::max(0.03f, std::pow((31.0f - rate) / 31.0f, 1.2f));
}
int rate_from_w(float w)    // inverse of rate_w
{
    w = std::clamp(w, 0.0f, 1.0f);
    return std::clamp((int)std::lround(31.0f * (1.0f - std::pow(w, 1.0f / 1.2f))), 0, 31);
}

// A small round handle you can drag; returns true while it is being dragged, with the mouse position.
bool handle(const char *id, ImVec2 pos, ImVec2 *mouse, ImU32 col)
{
    ImVec2 save = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(pos.x - 7, pos.y - 7));
    ImGui::InvisibleButton(id, ImVec2(14, 14));
    bool active = ImGui::IsItemActive(), hov = ImGui::IsItemHovered();
    ImGui::SetCursorScreenPos(save);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    dl->AddCircleFilled(pos, active || hov ? 6.0f : 4.5f, col);
    dl->AddCircle(pos, active || hov ? 6.0f : 4.5f, IM_COL32(0, 0, 0, 120));
    if (active) *mouse = ImGui::GetIO().MousePos;
    return active;
}

void fm_envelope(App &a, int slot, int opi, const gems_fm_op &o, ImVec2 size)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (size.x < 40) size.x = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(opi);
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), ImGui::GetColorU32(ImGuiCol_ChildBg), 3);
    const float pad = 8;
    float x0 = p.x + pad, base = p.y + size.y - pad, top = p.y + pad, Q = (size.x - 2 * pad) / 4.0f;
    float peakY = base - (1.0f - o.tl / 127.0f) * (base - top);
    float sustRel = 1.0f - o.sl / 15.0f;
    float decEndY = base - (base - peakY) * sustRel;
    float wA = Q * rate_w(o.ar);
    ImVec2 P0(x0, base), P1(x0 + wA, peakY);
    float wD = o.d1r == 0 ? Q : Q * rate_w(o.d1r);
    ImVec2 P2(P1.x + wD, o.d1r == 0 ? peakY : decEndY);
    ImVec2 P3(P2.x + Q, P2.y + (base - P2.y) * (o.d2r / 31.0f));
    float wR = Q * rate_w(o.rr * 2 + 1);
    ImVec2 P4(P3.x + wR, base);
    ImU32 col = o.enabled ? ImGui::GetColorU32(ImGuiCol_SliderGrab) : ImGui::GetColorU32(ImGuiCol_TextDisabled);
    ImVec2 pts[4] = { P0, P1, P2, P3 };
    dl->AddPolyline(pts, 4, col, 0, 2.0f);
    for (int i = 0; i < 8; i += 2) {                       // release: dashed, after the key goes up
        float t0 = i / 8.0f, t1 = (i + 1) / 8.0f;
        dl->AddLine(ImVec2(P3.x + (P4.x - P3.x) * t0, P3.y + (P4.y - P3.y) * t0), ImVec2(P3.x + (P4.x - P3.x) * t1, P3.y + (P4.y - P3.y) * t1), col, 1.5f);
    }
    dl->AddLine(ImVec2(x0, base), ImVec2(p.x + size.x - pad, base), IM_COL32(128, 128, 128, 60));

    ImVec2 m;
    ImU32 hc = ImGui::GetColorU32(ImGuiCol_Text);
    if (handle("peak", P1, &m, hc)) {
        int ar = rate_from_w((m.x - x0) / Q);
        int tl = std::clamp((int)std::lround((1.0f - (base - m.y) / (base - top)) * 127.0f), 0, 127);
        edit_fm(a, slot, "envelope peak", K(slot, P_H_PEAK, opi), [&](gems_fm &f) { f.op[opi].ar = ar; f.op[opi].tl = tl; });
    }
    if (handle("decay", P2, &m, hc)) {
        int d1r = rate_from_w((m.x - P1.x) / Q);
        float rel = (base - peakY) > 1 ? std::clamp((base - m.y) / (base - peakY), 0.0f, 1.0f) : 1.0f;
        int sl = std::clamp((int)std::lround((1.0f - rel) * 15.0f), 0, 15);
        edit_fm(a, slot, "envelope decay", K(slot, P_H_DECAY, opi), [&](gems_fm &f) { f.op[opi].d1r = d1r; f.op[opi].sl = sl; });
    }
    if (handle("sustain", P3, &m, hc)) {
        float g = (base - P2.y) > 1 ? std::clamp((m.y - P2.y) / (base - P2.y), 0.0f, 1.0f) : 0.0f;
        int d2r = std::clamp((int)std::lround(g * 31.0f), 0, 31);
        edit_fm(a, slot, "envelope sustain", K(slot, P_H_SUSTAIN, opi), [&](gems_fm &f) { f.op[opi].d2r = d2r; });
    }
    if (handle("release", P4, &m, ImGui::GetColorU32(ImGuiCol_TextDisabled))) {
        int r2 = rate_from_w((m.x - P3.x) / Q);
        int rr = std::clamp(r2 / 2, 0, 15);
        edit_fm(a, slot, "envelope release", K(slot, P_H_RELEASE, opi), [&](gems_fm &f) { f.op[opi].rr = rr; });
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(size);
    ImGui::PopID();
    tip("Drag the points: peak = Attack rate + Total level, second = Decay rate + Sustain level,\nthird = Sustain rate, last (dashed, after key off) = Release rate.\nThe curve is stylised: the horizontal scale is not linear in time.");
}

// ---- PSG envelope ----

void psg_envelope(App &a, int slot, const gems_psg &s, ImVec2 size)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID("psgenv");
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), ImGui::GetColorU32(ImGuiCol_ChildBg), 3);
    const float pad = 10, T = 120.0f;                   // the axis shows 120 ticks, two seconds at 60 Hz
    float x0 = p.x + pad, W = size.x - 2 * pad, base = p.y + size.y - pad, top = p.y + pad;
    auto X = [&](float t) { return x0 + std::min(t, T) / T * W; };
    auto Y = [&](float lvl) { return base - (1.0f - lvl / 255.0f) * (base - top); };       // lvl: 0 loudest .. 255 silent
    float al = s.attack_level * 16.0f, sl = s.sustain_level * 16.0f;
    float ta = s.attack_rate ? (255.0f - al) / s.attack_rate : T;
    float td = std::abs(sl - al) < 1 ? 0.0f : (s.decay_rate ? std::abs(sl - al) / s.decay_rate : T);
    float hold = 24.0f;
    float tr = s.release_rate ? (255.0f - sl) / s.release_rate : T;
    float t1 = ta, t2 = t1 + td, t3 = t2 + hold, t4 = t3 + tr;
    ImVec2 P0(X(0), Y(255)), P1(X(t1), Y(al)), P2(X(t2), Y(sl)), P3(X(t3), Y(sl)), P4(X(t4), Y(255));
    ImU32 col = ImGui::GetColorU32(ImGuiCol_SliderGrab);
    ImVec2 pts[4] = { P0, P1, P2, P3 };
    dl->AddPolyline(pts, 4, col, 0, 2.0f);
    for (int i = 0; i < 8; i += 2) {
        float u0 = i / 8.0f, u1 = (i + 1) / 8.0f;
        dl->AddLine(ImVec2(P3.x + (P4.x - P3.x) * u0, P3.y + (P4.y - P3.y) * u0), ImVec2(P3.x + (P4.x - P3.x) * u1, P3.y + (P4.y - P3.y) * u1), col, 1.5f);
    }
    dl->AddLine(ImVec2(x0, base), ImVec2(x0 + W, base), IM_COL32(128, 128, 128, 60));
    for (int t = 0; t < 120; t += 30) {
        dl->AddLine(ImVec2(X((float)t), base), ImVec2(X((float)t), base + 4), IM_COL32(128, 128, 128, 120));
        char b[8];
        snprintf(b, sizeof b, "%d", t);
        dl->AddText(ImVec2(X((float)t) + 2, base - 15), ImGui::GetColorU32(ImGuiCol_TextDisabled), b);
    }
    ImVec2 m;
    ImU32 hc = ImGui::GetColorU32(ImGuiCol_Text);
    auto tick_at = [&](float mx) { return (mx - x0) / W * T; };
    auto lvl_at = [&](float my) { return std::clamp(255.0f * (1.0f - (base - my) / (base - top)), 0.0f, 255.0f); };
    if (handle("peak", P1, &m, hc)) {
        float t = std::max(1.0f, tick_at(m.x)), lvl = lvl_at(m.y);
        int al2 = std::clamp((int)std::lround(lvl / 16.0f), 0, 15);
        int ar = std::clamp((int)std::lround((255.0f - al2 * 16.0f) / t), 0, 255);
        edit_psg(a, slot, "envelope peak", K(slot, P_H_PEAK), [&](gems_psg &g) { g.attack_level = al2; g.attack_rate = ar; });
    }
    if (handle("decay", P2, &m, hc)) {
        float t = std::max(1.0f, tick_at(m.x) - t1), lvl = lvl_at(m.y);
        int sl2 = std::clamp((int)std::lround(lvl / 16.0f), 0, 15);
        int dr = std::clamp((int)std::lround(std::abs(sl2 * 16.0f - al) / t), 0, 255);
        edit_psg(a, slot, "envelope decay", K(slot, P_H_DECAY), [&](gems_psg &g) { g.sustain_level = sl2; g.decay_rate = dr; });
    }
    if (handle("release", P4, &m, ImGui::GetColorU32(ImGuiCol_TextDisabled))) {
        float t = std::max(1.0f, tick_at(m.x) - t3);
        int rr = std::clamp((int)std::lround((255.0f - sl) / t), 0, 255);
        edit_psg(a, slot, "envelope release", K(slot, P_H_RELEASE), [&](gems_psg &g) { g.release_rate = rr; });
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(size);
    ImGui::PopID();
    tip("Level against time in 60 Hz ticks, loudest at the top (the sustain hold is drawn 24 ticks long).\nDrag: first point = Attack rate + Attack level, second = Decay rate + Sustain level, last = Release rate.\nA rate of 0 never gets there.");
}

// ---- value controls ----

bool slider(const char *id, int *v, int lo, int hi, const char *fmt = "%d")
{
    ImGui::SetNextItemWidth(-FLT_MIN);
    return ImGui::SliderInt(id, v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
}

void fm_op_tip(const char *name, const char *range, int reg, int bytev, int hi, int lo, int val, int opi)
{
    tip("%s  (%s)\nregister $%02X, operator slot +$%02X: byte 0x%02X, bits %d-%d = %d", name, range, reg, kBlock[opi] * 4, bytev, hi, lo, val);
}

// ---- patch types ----

void fm_editor(App &a, gems_model *m, int slot)
{
    const gems_patch &pt = m->patch[slot];
    gems_fm f;
    gems_fm_get(&pt, &f);
    const uint8_t *d = pt.data;

    // left: diagram; right: channel settings
    ImGui::BeginGroup();
    ImGui::TextDisabled("Algorithm %d: %s", f.alg, kAlgName[f.alg & 7]);
    draw_algorithm(f, ImVec2(250, 128));
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::BeginGroup();
    if (ImGui::BeginTable("chan", 4, ImGuiTableFlags_SizingStretchProp, ImVec2(std::max(300.0f, ImGui::GetContentRegionAvail().x), 0))) {
        ImGui::TableSetupColumn("a", ImGuiTableColumnFlags_WidthFixed, 66);
        ImGui::TableSetupColumn("b", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("c", ImGuiTableColumnFlags_WidthFixed, 66);
        ImGui::TableSetupColumn("d", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted("Alg #");
        ImGui::TableNextColumn();
        { int v = f.alg; if (slider("##alg", &v, 0, 7)) edit_fm(a, slot, "algorithm", K(slot, P_ALG), [&](gems_fm &g) { g.alg = v; });
          tip("Algorithm 0-7 (Yamaha chart)\nregister $B0: byte 0x%02X, bits 2-0 = %d", d[2], f.alg); }
        ImGui::TableNextColumn(); ImGui::TextUnformatted("Feedbck");
        ImGui::TableNextColumn();
        { int v = f.fb; if (slider("##fb", &v, 0, 7)) edit_fm(a, slot, "feedback", K(slot, P_FB), [&](gems_fm &g) { g.fb = v; });
          tip("Operator 1 feedback on itself, 0-7\nregister $B0: byte 0x%02X, bits 5-3 = %d", d[2], f.fb); }
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted("LFO");
        ImGui::TableNextColumn();
        { bool v = f.lfo_on; if (ImGui::Checkbox("on##lfo", &v)) edit_fm(a, slot, "LFO on/off", K(slot, P_LFO_ON), [&](gems_fm &g) { g.lfo_on = v; });
          tip("One LFO serves all six FM voices.\nregister $22: byte 0x%02X, bit 3 = %d", d[0], f.lfo_on); }
        ImGui::TableNextColumn(); ImGui::TextUnformatted("LFO frq");
        ImGui::TableNextColumn();
        { int v = f.lfo_freq; if (slider("##lfof", &v, 0, 7)) edit_fm(a, slot, "LFO frequency", K(slot, P_LFO_FREQ), [&](gems_fm &g) { g.lfo_freq = v; });
          tip("LFO frequency 0 (slow) to 7 (fast)\nregister $22: byte 0x%02X, bits 2-0 = %d", d[0], f.lfo_freq); }
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted("AMS");
        ImGui::TableNextColumn();
        { int v = f.ams; if (slider("##ams", &v, 0, 3)) edit_fm(a, slot, "AM sensitivity", K(slot, P_AMS), [&](gems_fm &g) { g.ams = v; });
          tip("How far the LFO moves amplitude, 0-3 (operators opt in with AM)\nregister $B4: byte 0x%02X, bits 5-4 = %d", d[3], f.ams); }
        ImGui::TableNextColumn(); ImGui::TextUnformatted("PMS");
        ImGui::TableNextColumn();
        { int v = f.pms; if (slider("##pms", &v, 0, 7)) edit_fm(a, slot, "FM sensitivity", K(slot, P_PMS), [&](gems_fm &g) { g.pms = v; });
          tip("How far the LFO moves pitch, 0-7\nregister $B4: byte 0x%02X, bits 2-0 = %d", d[3], f.pms); }
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted("Output");
        ImGui::TableNextColumn();
        { bool l = f.left, r = f.right;
          if (ImGui::Checkbox("Left", &l)) edit_fm(a, slot, "left output", K(slot, P_LEFT), [&](gems_fm &g) { g.left = l; });
          tip("Plays out of the left channel\nregister $B4: byte 0x%02X, bit 7 = %d", d[3], f.left);
          ImGui::SameLine();
          if (ImGui::Checkbox("Right", &r)) edit_fm(a, slot, "right output", K(slot, P_RIGHT), [&](gems_fm &g) { g.right = r; });
          tip("Plays out of the right channel (both = centre)\nregister $B4: byte 0x%02X, bit 6 = %d", d[3], f.right); }
        ImGui::TableNextColumn(); ImGui::TextUnformatted("CH3");
        ImGui::TableNextColumn();
        { bool v = f.ch3_mode; if (ImGui::Checkbox("special mode", &v)) edit_fm(a, slot, "channel 3 mode", K(slot, P_CH3), [&](gems_fm &g) { g.ch3_mode = v; });
          tip("Channel 3 special mode: each operator has its own fixed frequency (below).\nOnly one voice can run it, so no polyphony, and the pitch ignores the note.\nregister $27: byte 0x%02X, bit 6 = %d", d[1], f.ch3_mode); }
        ImGui::EndTable();
    }
    ImGui::EndGroup();

    // the operators, one column each
    static const char *rowname[] = { "", "Enable", "AM", "Mult", "Detune", "KScale", "Tlevel", "Attack", "Decay", "Slevel", "Sustain", "Release" };
    if (ImGui::BeginTable("ops", 5, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 66);
        for (int i = 0; i < 4; i++) {
            char h[32];
            snprintf(h, sizeof h, "Operator %d%s", i + 1, (kAlg[f.alg & 7].carriers >> i) & 1 ? " (carrier)" : "");
            ImGui::TableSetupColumn(h, ImGuiTableColumnFlags_WidthStretch);
        }
        ImGui::TableHeadersRow();
        for (int r = 0; r < 12; r++) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (r == 0) ImGui::TextDisabled("Envelope");
            else ImGui::TextUnformatted(rowname[r]);
            for (int i = 0; i < 4; i++) {
                ImGui::TableNextColumn();
                ImGui::PushID(i * 100 + r);
                const gems_fm_op &o = f.op[i];
                const uint8_t *ob = d + 4 + 6 * kBlock[i];
                switch (r) {
                case 0: fm_envelope(a, slot, i, o, ImVec2(0, 84)); break;
                case 1: { bool v = o.enabled; if (ImGui::Checkbox("on", &v)) edit_fm(a, slot, "operator enable", K(slot, P_ENABLE, i), [&](gems_fm &g) { g.op[i].enabled = v; });
                          tip("Operator keyed on at note on\npatch byte 36 = 0x%02X, bit %d = %d (shifted into the key-on byte)", d[36], i, o.enabled); } break;
                case 2: { bool v = o.am; if (ImGui::Checkbox("on", &v)) edit_fm(a, slot, "operator AM", K(slot, P_AM, i), [&](gems_fm &g) { g.op[i].am = v; });
                          fm_op_tip("AM enable: follow the LFO's amplitude modulation", "0/1", 0x60, ob[3], 7, 7, o.am, i); } break;
                case 3: { int v = o.mul; if (slider("##v", &v, 0, 15)) edit_fm(a, slot, "multiple", K(slot, P_MUL, i), [&](gems_fm &g) { g.op[i].mul = v; });
                          fm_op_tip("Frequency multiple (0 = half, 1 = the note, 2 = an octave up ...)", "0-15", 0x30, ob[0], 3, 0, o.mul, i); } break;
                case 4: { int raw = o.dt, v = (raw & 3) * ((raw & 4) ? -1 : 1);
                          if (slider("##v", &v, -3, 3, "%+d")) edit_fm(a, slot, "detune", K(slot, P_DT, i), [&](gems_fm &g) { g.op[i].dt = v < 0 ? 4 + (-v) : v; });
                          fm_op_tip("Detune: + sharp, - flat", "-3 to +3; raw 0-7, 1-3 sharp, 5-7 flat", 0x30, ob[0], 6, 4, raw, i); } break;
                case 5: { int v = o.rs; if (slider("##v", &v, 0, 3)) edit_fm(a, slot, "key scale", K(slot, P_RS, i), [&](gems_fm &g) { g.op[i].rs = v; });
                          fm_op_tip("Keyboard (rate) scaling: higher notes run the envelope faster", "0-3", 0x50, ob[2], 7, 6, o.rs, i); } break;
                case 6: { int v = o.tl; if (slider("##v", &v, 0, 127)) edit_fm(a, slot, "total level", K(slot, P_TL, i), [&](gems_fm &g) { g.op[i].tl = v; });
                          fm_op_tip("Total level: attenuation, 0 = loudest", "0-127", 0x40, ob[1], 6, 0, o.tl, i); } break;
                case 7: { int v = o.ar; if (slider("##v", &v, 0, 31)) edit_fm(a, slot, "attack rate", K(slot, P_AR, i), [&](gems_fm &g) { g.op[i].ar = v; });
                          fm_op_tip("Attack rate (0 never starts)", "0-31", 0x50, ob[2], 4, 0, o.ar, i); } break;
                case 8: { int v = o.d1r; if (slider("##v", &v, 0, 31)) edit_fm(a, slot, "decay rate", K(slot, P_D1R, i), [&](gems_fm &g) { g.op[i].d1r = v; });
                          fm_op_tip("Decay rate (first decay, down to the sustain level)", "0-31", 0x60, ob[3], 4, 0, o.d1r, i); } break;
                case 9: { int v = o.sl; if (slider("##v", &v, 0, 15)) edit_fm(a, slot, "sustain level", K(slot, P_SL, i), [&](gems_fm &g) { g.op[i].sl = v; });
                          fm_op_tip("Sustain level: attenuation the decay stops at, 0 = loudest", "0-15", 0x80, ob[5], 7, 4, o.sl, i); } break;
                case 10: { int v = o.d2r; if (slider("##v", &v, 0, 31)) edit_fm(a, slot, "sustain rate", K(slot, P_D2R, i), [&](gems_fm &g) { g.op[i].d2r = v; });
                          fm_op_tip("Sustain rate (second decay while the key is held)", "0-31", 0x70, ob[4], 4, 0, o.d2r, i); } break;
                case 11: { int v = o.rr; if (slider("##v", &v, 0, 15)) edit_fm(a, slot, "release rate", K(slot, P_RR, i), [&](gems_fm &g) { g.op[i].rr = v; });
                          fm_op_tip("Release rate (after key off)", "0-15", 0x80, ob[5], 3, 0, o.rr, i); } break;
                }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }

    if (ImGui::CollapsingHeader("Channel 3 special mode frequencies", f.ch3_mode ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
        ImGui::TextDisabled("Used only when channel 3 mode is on: each operator sounds at its own fixed pitch.");
        for (int i = 0; i < 4; i++) {
            ImGui::PushID(1000 + i);
            ImGui::Text("Op %d", i + 1);
            ImGui::SameLine(60);
            int b = f.ch3_block[i], fn = f.ch3_fnum[i];
            ImGui::SetNextItemWidth(120);
            if (ImGui::SliderInt("block", &b, 0, 7)) edit_fm(a, slot, "ch3 block", K(slot, P_CH3_BLOCK, i), [&](gems_fm &g) { g.ch3_block[i] = b; });
            ImGui::SameLine();
            ImGui::SetNextItemWidth(220);
            if (ImGui::SliderInt("f-number", &fn, 0, 2047)) edit_fm(a, slot, "ch3 f-number", K(slot, P_CH3_FNUM, i), [&](gems_fm &g) { g.ch3_fnum[i] = fn; });
            ImGui::SameLine();
            float hz = hz_of(b, fn);
            int n = hz > 8 ? (int)std::lround(69 + 12 * std::log2(hz / 440.0)) : -1;
            ImGui::TextDisabled("%.1f Hz %s", hz, n >= 0 ? note_name(n).c_str() : "");
            ImGui::PopID();
        }
    }
}

const char *kDivName[4] = { "highest fixed pitch", "middle", "lowest fixed pitch", "special: follows the note and pitch modulator" };

void psg_editor(App &a, gems_model *m, int slot, bool noise)
{
    const gems_patch &pt = m->patch[slot];
    gems_psg s;
    gems_psg_get(&pt, &s);
    const uint8_t *d = pt.data;
    psg_envelope(a, slot, s, ImVec2(std::max(300.0f, ImGui::GetContentRegionAvail().x * 0.55f), 150));
    ImGui::SameLine();
    ImGui::BeginGroup();
    if (noise) {
        bool white = s.noise & 4;
        if (ImGui::RadioButton("White", white)) edit_psg(a, slot, "noise type", K(slot, P_PSG_NOISE_WHITE), [&](gems_psg &g) { g.noise |= 4; });
        tip("White noise\npatch byte 0 = 0x%02X, bit 2 = %d", d[0], (s.noise >> 2) & 1);
        ImGui::SameLine();
        if (ImGui::RadioButton("Sync", !white)) edit_psg(a, slot, "noise type", K(slot, P_PSG_NOISE_WHITE), [&](gems_psg &g) { g.noise &= ~4; });
        tip("Periodic (pulse wave) noise, good for tones lower than the PSG normally reaches");
        int dv = s.noise & 3;
        ImGui::SetNextItemWidth(220);
        if (ImGui::SliderInt("Divide", &dv, 0, 3)) edit_psg(a, slot, "noise divide", K(slot, P_PSG_DIV), [&](gems_psg &g) { g.noise = (g.noise & 4) | dv; });
        tip("Fixed noise pitches 0 (highest) to 2 (lowest), 3 = special pitch mode that follows the note.\npatch byte 0 = 0x%02X, bits 1-0 = %d", d[0], s.noise & 3);
        ImGui::TextDisabled("%s", kDivName[s.noise & 3]);
    }
    int v;
    ImGui::SetNextItemWidth(220);
    v = s.attack_rate; if (ImGui::SliderInt("Attack", &v, 0, 255)) edit_psg(a, slot, "attack rate", K(slot, P_PSG_AR), [&](gems_psg &g) { g.attack_rate = v; });
    tip("Attack rate: level moves this far per 60 Hz tick (0 never attacks)\npatch byte 1 = 0x%02X", d[1]);
    ImGui::SetNextItemWidth(220);
    v = s.attack_level; if (ImGui::SliderInt("Tlevel", &v, 0, 15)) edit_psg(a, slot, "attack level", K(slot, P_PSG_AL), [&](gems_psg &g) { g.attack_level = v; });
    tip("Peak level the attack stops at: attenuation, 0 = loudest\npatch byte 3 = 0x%02X (driver shifts it left 4)", d[3]);
    ImGui::SetNextItemWidth(220);
    v = s.decay_rate; if (ImGui::SliderInt("Decay", &v, 0, 255)) edit_psg(a, slot, "decay rate", K(slot, P_PSG_DR), [&](gems_psg &g) { g.decay_rate = v; });
    tip("Decay rate per tick, from the peak down to the sustain level\npatch byte 4 = 0x%02X", d[4]);
    ImGui::SetNextItemWidth(220);
    v = s.sustain_level; if (ImGui::SliderInt("Slevel", &v, 0, 15)) edit_psg(a, slot, "sustain level", K(slot, P_PSG_SL), [&](gems_psg &g) { g.sustain_level = v; });
    tip("Sustain level: attenuation held while the key is down, 0 = loudest\npatch byte 2 = 0x%02X (driver shifts it left 4)", d[2]);
    ImGui::SetNextItemWidth(220);
    v = s.release_rate; if (ImGui::SliderInt("Release", &v, 0, 255)) edit_psg(a, slot, "release rate", K(slot, P_PSG_RR), [&](gems_psg &g) { g.release_rate = v; });
    tip("Release rate per tick after key off (0 never fades out)\npatch byte 5 = 0x%02X", d[5]);
    ImGui::EndGroup();
}

void digital_editor(App &a, gems_model *m, int slot)
{
    (void)slot;
    ImGui::TextWrapped("A digital patch plays a sample from the sample bank. Which sample is chosen by the note, not by the patch: "
                       "samples 0-47 answer notes C4 to B7 (MIDI 60-107) and samples 48-95 answer C0 to B3 (MIDI 12-59).");
    ImGui::TextWrapped("The patch itself holds only a rate code, which GEMS always writes as 4, meaning \"use the sample's own rate\". "
                       "A sequence can override the rate with its Sample Rate event.");
    ImGui::Separator();
    int n = a.test_note, idx = n >= 60 ? n - 60 : n >= 12 ? n - 12 + 48 : -1;
    ImGui::Text("Test note %s plays sample %d", note_name(n).c_str(), idx);
    if (idx >= 0 && idx < GEMS_SLOTS && gems_sample_used(m, idx)) {
        const gems_sample &s = m->sample[idx];
        ImGui::Text("  \"%s\"  %.1f kHz  %s", s.name, gems_rate_hz(s.rate) / 1000.0, s.data ? "data loaded" : "no data file found");
    } else {
        ImGui::TextDisabled("  that sample slot is empty");
    }
    ImGui::TextDisabled("Samples in use:");
    for (int i = 0; i < GEMS_SLOTS; i++)
        if (gems_sample_used(m, i))
            ImGui::BulletText("%d  %s  (note %s)", i, m->sample[i].name, note_name(i < 48 ? 60 + i : 12 + i - 48).c_str());
}

void raw_bytes(const gems_patch &p)
{
    if (!ImGui::CollapsingHeader("Raw bytes (advanced)")) return;
    if (p.type == GEMS_PATCH_FM) {
        static const char *names[] = { "LFO $22", "CH3 mode $27", "Alg/FB $B0", "L/R/AMS/PMS $B4" };
        for (int i = 0; i < 4; i++) ImGui::Text("%-16s 0x%02X", names[i], p.data[i]);
        static const char *opn[] = { "op1 ($30..$80)", "op3 ($34..$84)", "op2 ($38..$88)", "op4 ($3C..$8C)" };
        for (int b = 0; b < 4; b++)
            ImGui::Text("%-16s DT/MUL TL RS/AR AM/D1R D2R SL/RR: %02X %02X %02X %02X %02X %02X", opn[b],
                        p.data[4 + b * 6], p.data[5 + b * 6], p.data[6 + b * 6], p.data[7 + b * 6], p.data[8 + b * 6], p.data[9 + b * 6]);
        ImGui::Text("%-16s %02X %02X  %02X %02X  %02X %02X  %02X %02X", "CH3 freqs", p.data[28], p.data[29], p.data[30], p.data[31], p.data[32], p.data[33], p.data[34], p.data[35]);
        ImGui::Text("%-16s 0x%02X", "operator enable", p.data[36]);
    } else if (p.type == GEMS_PATCH_PSG_TONE || p.type == GEMS_PATCH_PSG_NOISE) {
        ImGui::Text("noise %02X  attack rate %02X  sustain level %02X  attack level %02X  decay rate %02X  release rate %02X",
                    p.data[0], p.data[1], p.data[2], p.data[3], p.data[4], p.data[5]);
    }
}

}  // namespace

void panel_patch_editor(App &a)
{
    ImGui::Begin("Patch Editor");
    gems_model *m = app_model(a);
    if (!m) {
        ImGui::TextDisabled("No project open.");
        ImGui::End();
        return;
    }
    int slot = a.sel_patch;
    if (slot < 0 || slot >= GEMS_SLOTS) { ImGui::End(); return; }
    const gems_patch &pt = m->patch[slot];

    if (!gems_patch_used(m, slot)) {
        ImGui::Text("Patch %d is empty.", slot);
        ImGui::TextDisabled("Create one in this slot:");
        const struct { int type; const char *label, *name; } kinds[] = {
            { GEMS_PATCH_FM, "FM", "New FM" }, { GEMS_PATCH_PSG_TONE, "PSG tone", "New PSG" },
            { GEMS_PATCH_PSG_NOISE, "PSG noise", "New noise" }, { GEMS_PATCH_DIGITAL, "Sample", "New sample" } };
        for (auto &k : kinds) {
            if (ImGui::Button(k.label)) {
                app_edit_patches(a, "new patch", [&](gems_model &g) { app_init_patch(g.patch[slot], k.type, k.name); });
                app_select_patch(a, slot);
            }
            ImGui::SameLine();
        }
        ImGui::NewLine();
        ImGui::End();
        return;
    }

    // title row: number, name, type, audition, A/B
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Patch %d", slot);
    ImGui::SameLine();
    char name[GEMS_PATCH_NAME_LEN];
    snprintf(name, sizeof name, "%s", pt.name);
    ImGui::SetNextItemWidth(200);
    if (ImGui::InputText("##name", name, sizeof name))
        app_edit_patch(a, slot, "rename patch", K(slot, P_NAME), [&](gems_patch &p) { gems_set_name(p.name, sizeof p.name, name); });
    tip("Names are for your convenience: the driver and the game use only the patch number.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100);
    if (ImGui::BeginCombo("##type", patch_type_name(pt.type))) {
        const int types[] = { GEMS_PATCH_FM, GEMS_PATCH_PSG_TONE, GEMS_PATCH_PSG_NOISE, GEMS_PATCH_DIGITAL };
        for (int t : types)
            if (ImGui::Selectable(patch_type_name(t), pt.type == t) && pt.type != t)
                app_edit_patch(a, slot, "change patch type", 0, [&](gems_patch &p) {
                    char keep[GEMS_PATCH_NAME_LEN];
                    memcpy(keep, p.name, sizeof keep);
                    app_init_patch(p, t, keep);
                });
        ImGui::EndCombo();
    }
    tip("Changing the type starts the patch afresh (undo brings it back).");
    ImGui::SameLine();
    // the test note: hold the button (or the backslash key) to play the patch being edited
    ImGui::Button("Test note");
    bool want = ImGui::IsItemActive();
    tip("Hold to play the note at right on channel %d with this patch.\nThe backslash key does the same.", a.channel + 1);
    if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyDown(ImGuiKey_Backslash)) want = true;
    if (want && !a.test_down) { a.test_down = true; app_note_on(a, a.test_note); }
    if (!want && a.test_down) { a.test_down = false; app_note_off(a, a.test_note); }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90);
    int tn = a.test_note;
    if (ImGui::InputInt("##tn", &tn, 1, 12)) {
        if (a.test_down) { a.test_down = false; app_note_off(a, a.test_note); }
        a.test_note = std::clamp(tn, 12, 107);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", note_name(a.test_note).c_str());
    ImGui::SameLine();
    bool changed = a.ab_slot == slot && memcmp(&a.ab_original, a.ab_hearing_original ? &a.ab_edited : &pt, sizeof pt) != 0;
    ImGui::BeginDisabled(!changed);
    if (ImGui::Button(a.ab_hearing_original ? "Hearing: B (original)" : "A/B")) app_ab_toggle(a);
    tip("Switch between your edits (A) and the patch as it was when you selected it (B).\nEditing is locked while B is playing.");
    ImGui::SameLine();
    if (ImGui::Button("Revert")) {
        app_ab_release(a);
        gems_patch orig = a.ab_original;
        app_edit_patch(a, slot, "revert patch", 0, [&](gems_patch &p) { p = orig; });
    }
    tip("Put the patch back as it was when you selected it (undoable).");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (changed && !a.ab_hearing_original) ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_SliderGrab), "edited");

    ImGui::Separator();
    ImGui::BeginDisabled(a.ab_hearing_original);
    switch (pt.type) {
    case GEMS_PATCH_FM: fm_editor(a, m, slot); break;
    case GEMS_PATCH_PSG_TONE: psg_editor(a, m, slot, false); break;
    case GEMS_PATCH_PSG_NOISE: psg_editor(a, m, slot, true); break;
    case GEMS_PATCH_DIGITAL: digital_editor(a, m, slot); break;
    }
    ImGui::EndDisabled();
    raw_bytes(m->patch[slot]);
    ImGui::End();
}
