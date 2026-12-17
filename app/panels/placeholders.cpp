// The four editors phase 2 will fill in.  Each is its own panel already, docked
// where it will live, so the layout does not move when the real ones arrive.
#include "imgui.h"
#include "../ui.h"

static bool coming(const char *title, const char *what)
{
    if (!ImGui::Begin(title)) { ImGui::End(); return false; }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_SliderGrab));
    ImGui::TextUnformatted("COMING IN PHASE 2");
    ImGui::PopStyleColor();
    ImGui::TextDisabled("%s", what);
    ImGui::Separator();
    return true;
}

void panel_editor_placeholders(App &a)
{
    (void)a;
    if (coming("Patch Editor", "Edit FM patches: algorithm, feedback, four operators, LFO. Reads and writes the original GEMS PATCH.BNK.")) {
        ImGui::BeginDisabled();
        static float v[8] = { 4, 3, 0, 31, 0, 2, 1, 15 };
        static const char *n[] = { "Algorithm", "Feedback", "Detune", "Attack rate", "Decay rate", "Sustain level", "Release rate", "Total level" };
        for (int i = 0; i < 8; i++) { ImGui::SetNextItemWidth(260); ImGui::SliderFloat(n[i], &v[i], 0, 31, "%.0f"); }
        ImGui::EndDisabled();
        ImGui::End();
    }
    if (coming("Envelope Editor", "Draw modulator envelopes (ENVELOPE.BNK) that sweep pitch, volume or other patch parameters.")) {
        ImVec2 p = ImGui::GetCursorScreenPos(), s(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y - 4);
        if (s.y > 20) {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), ImGui::GetColorU32(ImGuiCol_ChildBg), 3);
            dl->AddLine(ImVec2(p.x + 10, p.y + s.y * 0.85f), ImVec2(p.x + s.x * 0.2f, p.y + s.y * 0.2f), IM_COL32(128, 128, 128, 90), 2);
            dl->AddLine(ImVec2(p.x + s.x * 0.2f, p.y + s.y * 0.2f), ImVec2(p.x + s.x * 0.5f, p.y + s.y * 0.45f), IM_COL32(128, 128, 128, 90), 2);
            dl->AddLine(ImVec2(p.x + s.x * 0.5f, p.y + s.y * 0.45f), ImVec2(p.x + s.x - 10, p.y + s.y * 0.85f), IM_COL32(128, 128, 128, 90), 2);
        }
        ImGui::End();
    }
    if (coming("Sample Editor", "Import, trim, loop and set the playback rate of digital samples (SAMPLE.BNK).")) {
        ImVec2 p = ImGui::GetCursorScreenPos(), s(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y - 4);
        if (s.y > 20) {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), ImGui::GetColorU32(ImGuiCol_ChildBg), 3);
            for (int x = 10; x < (int)s.x - 10; x += 4) {
                float h = (0.15f + 0.8f * (float)((x * 37) % 100) / 100.0f) * s.y * 0.4f * (1.0f - (float)x / s.x * 0.7f);
                dl->AddLine(ImVec2(p.x + x, p.y + s.y / 2 - h), ImVec2(p.x + x, p.y + s.y / 2 + h), IM_COL32(128, 128, 128, 80));
            }
        }
        ImGui::End();
    }
    if (coming("Sequence Editor", "Piano-roll and track editing for sequences (SEQUENCE.BNK), with import and export of standard MIDI files.")) {
        ImVec2 p = ImGui::GetCursorScreenPos(), s(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y - 4);
        if (s.y > 20) {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), ImGui::GetColorU32(ImGuiCol_ChildBg), 3);
            for (int y = 0; y < 6; y++)
                dl->AddLine(ImVec2(p.x, p.y + 8 + y * (s.y - 16) / 5), ImVec2(p.x + s.x, p.y + 8 + y * (s.y - 16) / 5), IM_COL32(128, 128, 128, 40));
            for (int i = 0; i < 9; i++)
                dl->AddRectFilled(ImVec2(p.x + 20 + i * s.x / 10, p.y + 12 + ((i * 7) % 5) * (s.y - 30) / 5),
                                  ImVec2(p.x + 20 + i * s.x / 10 + s.x / 14, p.y + 24 + ((i * 7) % 5) * (s.y - 30) / 5), IM_COL32(128, 128, 128, 70), 2);
        }
        ImGui::End();
    }
}
