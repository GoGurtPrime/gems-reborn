#include "imgui.h"
#include "imgui_internal.h"
#include "ui.h"

#include <cstdio>

static const ImGuiID kDockId = 0x6a3e5001;

static void build_default_layout(const ImGuiViewport *vp)
{
    ImGuiID root = kDockId;
    ImGui::DockBuilderRemoveNode(root);
    ImGui::DockBuilderAddNode(root, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(root, vp->WorkSize);
    ImGuiID left, rest, right, centre, bottom, top, lower_left, upper_right, lower_right;
    ImGui::DockBuilderSplitNode(root, ImGuiDir_Left, 0.22f, &left, &rest);
    ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, 0.30f / 0.78f, &right, &centre);
    ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, 0.34f, &bottom, &top);
    ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.55f, &lower_left, &left);
    ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.30f, &lower_right, &upper_right);
    ImGui::DockBuilderDockWindow("Transport", left);
    ImGui::DockBuilderDockWindow("Patches", lower_left);
    ImGui::DockBuilderDockWindow("Meters", upper_right);
    ImGui::DockBuilderDockWindow("Audio and MIDI", lower_right);
    ImGui::DockBuilderDockWindow("Keyboard", bottom);
    ImGui::DockBuilderDockWindow("Patch Editor", top);
    ImGui::DockBuilderDockWindow("Envelope Editor", top);
    ImGui::DockBuilderDockWindow("Sample Editor", top);
    ImGui::DockBuilderDockWindow("Sequence Editor", top);
    ImGui::DockBuilderFinish(root);
}

static void status_bar(App &a)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGuiWindowFlags f = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
    if (ImGui::BeginViewportSideBar("##status", vp, ImGuiDir_Down, ImGui::GetFrameHeight(), f)) {
        if (ImGui::BeginMenuBar()) {
            engine_stats st = {};
            if (a.eng) engine_get_stats(a.eng, &st);
            if (a.eng && engine_running(a.eng)) {
                ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1), "Audio on");
                ImGui::SameLine();
                ImGui::Text("%s  %d Hz  buffer %.1f ms (period %.1f ms%s)  underruns %lu  callbacks %lu",
                            st.device_name, st.device_rate, st.buffer_ms, st.period_ms,
                            st.low_latency ? ", low-latency path" : "", st.underruns, st.callbacks);
            } else {
                ImGui::TextColored(ImVec4(0.9f, 0.5f, 0.3f, 1), "Audio off");
            }
            ImGui::Separator();
            ImGui::Text("MIDI: %s", a.midi ? a.midi_names[a.midi_index].c_str() : "none");
            if (!a.message.empty()) {
                ImGui::Separator();
                ImGui::TextUnformatted(a.message.c_str());
            }
            ImGui::EndMenuBar();
        }
        ImGui::End();
    }
}

void ui_main(App &a, bool build_layout)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();

    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Open kit or bank folder...", "Ctrl+O")) {
                std::string p;
                if (pick_folder(p)) app_open_kit(a, p);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Quit", "Alt+F4")) a.quit = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("View")) {
            if (ImGui::MenuItem("Dark theme", nullptr, a.settings.theme == 0)) { a.settings.theme = 0; a.dark_changed = true; a.settings.save(); }
            if (ImGui::MenuItem("Light theme", nullptr, a.settings.theme == 1)) { a.settings.theme = 1; a.dark_changed = true; a.settings.save(); }
            ImGui::Separator();
            if (ImGui::MenuItem("Reset layout")) build_layout = true;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Transport")) {
            if (ImGui::MenuItem("Play selected sequence")) app_play_seq(a, a.sel_seq);
            if (ImGui::MenuItem("Pause / resume")) app_pause_toggle(a);
            if (ImGui::MenuItem("Stop all", "Esc")) app_stop_all(a);
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)) {
        std::string p;
        if (pick_folder(p)) app_open_kit(a, p);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput)
        app_stop_all(a);

    status_bar(a);
    ImGui::DockSpaceOverViewport(kDockId, vp, ImGuiDockNodeFlags_None);
    static int focus_in = 0;
    if (build_layout) { build_default_layout(vp); focus_in = 3; }
    if (focus_in > 0 && --focus_in == 0) ImGui::SetWindowFocus("Patch Editor");   // once the windows exist

    panel_transport(a);
    panel_patches(a);
    panel_keyboard(a);
    panel_meters(a);
    panel_devices(a);
    panel_editor_placeholders(a);
}
