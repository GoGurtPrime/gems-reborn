#include "imgui.h"
#include "../ui.h"

#include <cstdio>

void panel_transport(App &a)
{
    ImGui::Begin("Transport");
    if (!a.kit.loaded) {
        ImGui::TextWrapped("No kit open.");
        ImGui::TextDisabled("Open the GEMS kit folder (File > Open) or a folder holding PBANK.ASM, MBANK.ASM, SBANK.ASM and DBANK.ASM.");
        if (ImGui::Button("Open folder...")) {
            std::string p;
            if (pick_folder(p)) app_open_kit(a, p);
        }
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("%s", a.kit.bank_dir.c_str());

    float h = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 3 - 6;
    if (h < 60) h = 60;
    ImGui::SeparatorText("Sequences");
    if (ImGui::BeginChild("##seqlist", ImVec2(0, h - 20), ImGuiChildFlags_Borders)) {
        for (size_t i = 0; i < a.kit.seq.size(); i++) {
            char label[160];
            const std::string &n = a.kit.seq[i];
            snprintf(label, sizeof label, "%3zu  %s##seq%zu", i, n.empty() ? "(unnamed)" : n.c_str(), i);
            bool playing = a.playing_seq == (int)i;
            if (playing) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_SliderGrab));
            if (ImGui::Selectable(label, a.sel_seq == (int)i, ImGuiSelectableFlags_AllowDoubleClick)) {
                a.sel_seq = (int)i;
                if (ImGui::IsMouseDoubleClicked(0)) app_play_seq(a, a.sel_seq);
            }
            if (playing) ImGui::PopStyleColor();
        }
    }
    ImGui::EndChild();

    if (ImGui::Button("Play")) app_play_seq(a, a.sel_seq);
    ImGui::SameLine();
    if (ImGui::Button("Stop")) app_stop_seq(a);
    ImGui::SameLine();
    if (ImGui::Button(a.paused ? "Resume" : "Pause")) app_pause_toggle(a);
    ImGui::SameLine();
    if (ImGui::Button("Stop all")) app_stop_all(a);

    int t = a.tempo;
    ImGui::SetNextItemWidth(-60);
    if (ImGui::SliderInt("Tempo", &t, 40, 167, "%d bpm")) app_set_tempo(a, t);
    float v = a.settings.volume;
    ImGui::SetNextItemWidth(-60);
    if (ImGui::SliderFloat("Volume", &v, 0.0f, 1.5f, "%.2f")) app_set_volume(a, v);
    if (ImGui::IsItemDeactivatedAfterEdit()) a.settings.save();
    ImGui::End();
}
