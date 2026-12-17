#include "imgui.h"
#include "../ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

// Tracker-style layout: lower row Z S X D C V G B H N J M , L . ; /  is C upward,
// upper row Q 2 W 3 E R 5 T 6 Y 7 U I 9 O 0 P starts one octave higher.
struct KeyMap { ImGuiKey key; int semitone; };
const KeyMap kKeys[] = {
    { ImGuiKey_Z, 0 }, { ImGuiKey_S, 1 }, { ImGuiKey_X, 2 }, { ImGuiKey_D, 3 }, { ImGuiKey_C, 4 }, { ImGuiKey_V, 5 },
    { ImGuiKey_G, 6 }, { ImGuiKey_B, 7 }, { ImGuiKey_H, 8 }, { ImGuiKey_N, 9 }, { ImGuiKey_J, 10 }, { ImGuiKey_M, 11 },
    { ImGuiKey_Comma, 12 }, { ImGuiKey_L, 13 }, { ImGuiKey_Period, 14 }, { ImGuiKey_Semicolon, 15 }, { ImGuiKey_Slash, 16 },
    { ImGuiKey_Q, 12 }, { ImGuiKey_2, 13 }, { ImGuiKey_W, 14 }, { ImGuiKey_3, 15 }, { ImGuiKey_E, 16 }, { ImGuiKey_R, 17 },
    { ImGuiKey_5, 18 }, { ImGuiKey_T, 19 }, { ImGuiKey_6, 20 }, { ImGuiKey_Y, 21 }, { ImGuiKey_7, 22 }, { ImGuiKey_U, 23 },
    { ImGuiKey_I, 24 }, { ImGuiKey_9, 25 }, { ImGuiKey_O, 26 }, { ImGuiKey_0, 27 }, { ImGuiKey_P, 28 },
};
constexpr int kNumKeys = (int)(sizeof kKeys / sizeof kKeys[0]);
int g_key_note[kNumKeys];        // note each computer key started, -1 when up
bool g_init = false;
int g_mouse_note = -1;

bool is_black(int n) { int m = n % 12; return m == 1 || m == 3 || m == 6 || m == 8 || m == 10; }

void computer_keys(App &a)
{
    if (!g_init) { std::fill(g_key_note, g_key_note + kNumKeys, -1); g_init = true; }
    ImGuiIO &io = ImGui::GetIO();
    bool typing = io.WantTextInput || io.KeyCtrl || io.KeyAlt;
    for (int i = 0; i < kNumKeys; i++) {
        if (g_key_note[i] >= 0 && (!ImGui::IsKeyDown(kKeys[i].key) || typing)) {
            app_note_off(a, g_key_note[i]);
            g_key_note[i] = -1;
        } else if (g_key_note[i] < 0 && !typing && ImGui::IsKeyPressed(kKeys[i].key, false)) {
            int n = a.octave * 12 + 12 + kKeys[i].semitone;        // note 60 = C4
            if (n <= 127) { g_key_note[i] = n; app_note_on(a, n); }
        }
    }
}

}  // namespace

void panel_keyboard(App &a)
{
    ImGui::Begin("Keyboard");
    if (!a.kit.loaded) {
        ImGui::TextDisabled("Open a kit to play.");
        ImGui::End();
        return;
    }
    computer_keys(a);

    // controls
    int ch = a.channel + 1;
    ImGui::SetNextItemWidth(130);
    if (ImGui::SliderInt("Channel", &ch, 1, 16)) app_select_channel(a, ch - 1);
    ImGui::SameLine();
    const PatchInfo *pi = a.sel_patch >= 0 && a.sel_patch < (int)a.kit.patch.size() ? &a.kit.patch[a.sel_patch] : nullptr;
    ImGui::Text("Patch %d  %s  %s", a.sel_patch, pi ? patch_type_name(pi->type) : "", pi ? pi->name.c_str() : "");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100);
    int oct = a.octave;
    if (ImGui::InputInt("Octave", &oct, 1, 1)) { a.octave = std::clamp(oct, 1, 7); a.settings.octave = a.octave; }
    bool sus = a.sustain;
    if (ImGui::Checkbox("Sustain", &sus)) app_set_sustain(a, sus);
    ImGui::SameLine();
    float b = a.bend;
    ImGui::SetNextItemWidth(160);
    if (ImGui::SliderFloat("Bend", &b, -1.0f, 1.0f, "%+.2f (2 st)")) app_set_bend(a, b);
    if (ImGui::IsItemDeactivated() && a.bend != 0) app_set_bend(a, 0);      // springs back like a wheel
    ImGui::SameLine();
    if (ImGui::Button("Notes off")) app_all_notes_off(a);

    // piano: C(octave-1) .. C(octave+3)
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 avail = ImGui::GetContentRegionAvail();
    int first = (a.octave - 1) * 12 + 12, last = first + 48;
    int whites = 0;
    for (int n = first; n <= last; n++) if (!is_black(n)) whites++;
    float kw = avail.x / whites, kh = std::max(60.0f, avail.y - 4);
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImGui::InvisibleButton("##piano", ImVec2(avail.x, kh), ImGuiButtonFlags_MouseButtonLeft);
    bool dark = a.settings.theme == 0;

    // key rectangles
    struct Rect { ImVec2 a, b; int note; bool black; };
    Rect rects[64];
    int nr = 0, wi = 0;
    for (int n = first; n <= last; n++) {
        if (!is_black(n)) {
            rects[nr++] = { ImVec2(p0.x + wi * kw, p0.y), ImVec2(p0.x + (wi + 1) * kw, p0.y + kh), n, false };
            wi++;
        }
    }
    wi = 0;
    for (int n = first; n <= last; n++) {
        if (is_black(n)) {
            float x = p0.x + wi * kw;
            rects[nr++] = { ImVec2(x - kw * 0.3f, p0.y), ImVec2(x + kw * 0.3f, p0.y + kh * 0.62f), n, true };
        } else wi++;
    }
    // mouse: black keys win over the white key beneath them
    ImVec2 m = ImGui::GetIO().MousePos;
    int hover = -1;
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        for (int pass = 1; pass >= 0 && hover < 0; pass--)
            for (int i = 0; i < nr; i++)
                if ((rects[i].black ? 1 : 0) == pass && m.x >= rects[i].a.x && m.x < rects[i].b.x && m.y >= rects[i].a.y && m.y < rects[i].b.y)
                { hover = rects[i].note; break; }
    }
    if (ImGui::IsItemActive()) {
        if (hover != g_mouse_note) {
            if (g_mouse_note >= 0) app_note_off(a, g_mouse_note);
            g_mouse_note = hover;
            if (hover >= 0) app_note_on(a, hover);
        }
    } else if (g_mouse_note >= 0) {
        app_note_off(a, g_mouse_note);
        g_mouse_note = -1;
    }

    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < nr; i++) {
            const Rect &r = rects[i];
            if ((r.black ? 1 : 0) != pass) continue;
            bool down = a.note_down[r.note];
            ImU32 col;
            if (down) col = IM_COL32(232, 160, 40, 255);
            else if (r.black) col = dark ? IM_COL32(18, 18, 22, 255) : IM_COL32(40, 40, 46, 255);
            else col = dark ? IM_COL32(226, 228, 232, 255) : IM_COL32(252, 252, 252, 255);
            dl->AddRectFilled(r.a, r.b, col, 3, ImDrawFlags_RoundCornersBottom);
            dl->AddRect(r.a, r.b, IM_COL32(60, 64, 74, 255), 3, 1.0f, ImDrawFlags_RoundCornersBottom);
            if (r.note % 12 == 0 && !r.black) {
                char t[8];
                snprintf(t, sizeof t, "%s", note_name(r.note).c_str());
                dl->AddText(ImVec2(r.a.x + 3, r.b.y - 17), IM_COL32(90, 94, 104, 255), t);
            }
        }
    ImGui::End();
}
