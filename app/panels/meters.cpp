#include "imgui.h"
#include "../ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

static ImU32 lerp_col(float t, ImU32 a, ImU32 b)
{
    ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, 1));
}

static void level_bar(const char *label, float v, float hold, float w)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = 14;
    float s = std::sqrt(std::clamp(v, 0.0f, 1.0f)), sh = std::sqrt(std::clamp(hold, 0.0f, 1.0f));
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(ImGuiCol_FrameBg), 2);
    dl->AddRectFilled(p, ImVec2(p.x + w * s, p.y + h), lerp_col(std::max(0.0f, s - 0.6f) / 0.4f, IM_COL32(60, 200, 120, 255), IM_COL32(240, 90, 60, 255)), 2);
    dl->AddRectFilled(ImVec2(p.x + w * sh - 2, p.y), ImVec2(p.x + w * sh, p.y + h), IM_COL32(255, 255, 255, 200));
    ImGui::Dummy(ImVec2(w, h));
    ImGui::SameLine();
    ImGui::TextUnformatted(label);
}

static void voice_cell(const char *name, const char *detail, float glow, ImU32 colour, ImVec2 size)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImVec4 bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(colour);
    ImU32 fill = ImGui::GetColorU32(ImVec4(bg.x + (c.x - bg.x) * glow, bg.y + (c.y - bg.y) * glow, bg.z + (c.z - bg.z) * glow, 1));
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), fill, 4);
    dl->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), ImGui::GetColorU32(ImGuiCol_Border), 4);
    ImU32 tc = glow > 0.5f ? IM_COL32(20, 20, 24, 255) : ImGui::GetColorU32(ImGuiCol_Text);
    dl->AddText(ImVec2(p.x + 6, p.y + 3), tc, name);
    dl->AddText(ImVec2(p.x + 6, p.y + 3 + ImGui::GetTextLineHeight()), tc, detail);
    ImGui::Dummy(size);
}

static int fm_note(int freq)
{
    // f = fnum * 53267 * 2^(block-1) / 2^20
    int fnum = freq & 0x7FF, block = (freq >> 11) & 7;
    if (!fnum) return -1;
    double f = fnum * (double)GEMS_SAMPLE_RATE * std::ldexp(1.0, block - 1) / 1048576.0;
    return (int)std::lround(69 + 12 * std::log2(f / 440.0));
}

void panel_meters(App &a)
{
    ImGui::Begin("Meters");
    if (!a.eng) {
        ImGui::TextDisabled("Nothing running.");
        ImGui::End();
        return;
    }
    const engine_meters &m = a.meters;

    ImGui::SeparatorText("Output");
    float w = ImGui::GetContentRegionAvail().x - 24;
    level_bar("L", a.level_l, a.hold_l, w);
    level_bar("R", a.level_r, a.hold_r, w);

    ImGui::SeparatorText("Oscilloscope");
    {
        ImVec2 p = ImGui::GetCursorScreenPos();
        float W = ImGui::GetContentRegionAvail().x, H = 90;
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + W, p.y + H), ImGui::GetColorU32(ImGuiCol_ChildBg), 3);
        dl->AddLine(ImVec2(p.x, p.y + H / 2), ImVec2(p.x + W, p.y + H / 2), IM_COL32(128, 128, 128, 60));
        const int N = 1024;                     // ~19 ms at 53 kHz
        int start = 0;
        for (int i = ENGINE_SCOPE - 2 * N; i < ENGINE_SCOPE - N; i++)      // rising zero crossing for a steady trace
            if (a.scope[i] <= 0 && a.scope[i + 1] > 0) { start = i; break; }
        if (!start) start = ENGINE_SCOPE - N;
        static ImVec2 pts[N / 2];
        for (int i = 0; i < N / 2; i++) {
            float v = a.scope[start + i * 2] / 32768.0f;
            pts[i] = ImVec2(p.x + W * i / (N / 2 - 1), p.y + H / 2 - std::clamp(v * 2.2f, -1.0f, 1.0f) * (H / 2 - 3));
        }
        dl->AddPolyline(pts, N / 2, IM_COL32(60, 210, 180, 255), 0, 1.5f);
        ImGui::Dummy(ImVec2(W, H));
    }

    ImGui::SeparatorText("Voices");
    float cw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2) / 3;
    ImVec2 cs(cw, ImGui::GetTextLineHeight() * 2 + 8);
    for (int i = 0; i < 6; i++) {
        char name[16], det[32];
        snprintf(name, sizeof name, "FM %d", i + 1);
        int n = fm_note(m.fm_freq[i]);
        snprintf(det, sizeof det, "%s", a.fm_glow[i] > 0.05f && n >= 0 ? note_name(n).c_str() : "-");
        voice_cell(name, det, a.fm_glow[i], IM_COL32(232, 160, 40, 255), cs);
        if (i % 3 != 2) ImGui::SameLine();
    }
    float w5 = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 4) / 5;
    for (int i = 0; i < 4; i++) {
        char name[16], det[32];
        if (i < 3) {
            snprintf(name, sizeof name, "PSG %d", i + 1);
            int per = m.psg_period[i];
            if (per > 0 && a.psg_glow[i] > 0.05f) {
                double f = 3579545.0 / (32.0 * per);
                snprintf(det, sizeof det, "%s", note_name((int)std::lround(69 + 12 * std::log2(f / 440.0))).c_str());
            } else snprintf(det, sizeof det, "-");
        } else {
            snprintf(name, sizeof name, "Noise");
            snprintf(det, sizeof det, "%s", a.psg_glow[3] > 0.05f ? "on" : "-");
        }
        voice_cell(name, det, a.psg_glow[i], IM_COL32(90, 190, 240, 255), ImVec2(w5, cs.y));
        ImGui::SameLine();
    }
    voice_cell("DAC", m.dac_active ? "sample" : "-", a.dac_glow, IM_COL32(230, 90, 130, 255), ImVec2(w5, cs.y));

    ImGui::TextDisabled("chip writes: FM %lu  PSG %lu  DAC %lu", m.fm_writes, m.psg_writes, m.dac_writes);
    ImGui::End();
}
