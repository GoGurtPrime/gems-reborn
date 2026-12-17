#include "imgui.h"
#include "../ui.h"

#include <cstdio>

void panel_transport(App &a)
{
    ImGui::Begin("Transport");
    gems_model *m = app_model(a);
    if (!m) {
        ImGui::TextWrapped("No project open.");
        ImGui::TextDisabled("File > Open project (.MOD), or a folder of exported banks, or New project.");
        if (ImGui::Button("New project")) app_request_new(a);
        ImGui::SameLine();
        if (ImGui::Button("Open...")) {
            std::string p;
            if (pick_mod_file(p)) app_request_open(a, p);
        }
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("%s", a.proj.dir.empty() ? "(not saved yet)" : a.proj.dir.c_str());

    float h = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 3 - 6;
    if (h < 60) h = 60;
    ImGui::SeparatorText("Sequences");
    if (ImGui::BeginChild("##seqlist", ImVec2(0, h - 20), ImGuiChildFlags_Borders)) {
        for (int i = 0; i < GEMS_SLOTS; i++) {
            if (!gems_seq_used(m, i)) continue;
            char label[160];
            snprintf(label, sizeof label, "%3d  %s##seq%d", i, m->seq[i].name, i);
            bool playing = a.playing_seq == i;
            if (playing) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_SliderGrab));
            if (ImGui::Selectable(label, a.sel_seq == i, ImGuiSelectableFlags_AllowDoubleClick)) {
                a.sel_seq = i;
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
