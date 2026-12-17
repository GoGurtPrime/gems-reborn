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
    ImGui::DockBuilderSplitNode(root, ImGuiDir_Left, 0.19f, &left, &rest);
    ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, 0.21f / 0.81f, &right, &centre);
    ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, 0.24f, &bottom, &top);
    ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.62f, &lower_left, &left);
    ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.28f, &lower_right, &upper_right);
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
            if (a.pack_count) ImGui::Text("repack %.2f ms", a.pack_ms_last);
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
    if (ImGui::GetActiveID() == 0) app_end_gesture(a);      // no control held: the next edit is a new undo step

    bool do_new = false, do_open = false, do_openmod = false, do_save = false, do_saveas = false, do_export = false;
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            do_new = ImGui::MenuItem("New project", "Ctrl+N");
            do_openmod = ImGui::MenuItem("Open project (.MOD)...", "Ctrl+O");
            do_open = ImGui::MenuItem("Open folder (project or exported banks)...");
            ImGui::Separator();
            do_save = ImGui::MenuItem("Save", "Ctrl+S", false, a.proj.open);
            do_saveas = ImGui::MenuItem("Save As...", "Ctrl+Shift+S", false, a.proj.open);
            do_export = ImGui::MenuItem("Export banks (.ASM)...", nullptr, false, a.proj.open);
            ImGui::Separator();
            if (ImGui::MenuItem("Quit", "Alt+F4")) app_request_quit(a);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Edit")) {
            std::string u = a.undo_stack.empty() ? "Undo" : "Undo " + a.undo_stack.back().label;
            std::string r = a.redo_stack.empty() ? "Redo" : "Redo " + a.redo_stack.back().label;
            if (ImGui::MenuItem(u.c_str(), "Ctrl+Z", false, !a.undo_stack.empty())) app_undo(a);
            if (ImGui::MenuItem(r.c_str(), "Ctrl+Y", false, !a.redo_stack.empty())) app_redo(a);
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
    ImGuiIO &io = ImGui::GetIO();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_N)) do_new = true;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O)) do_openmod = true;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) do_save = true;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S)) do_saveas = true;
    if (!io.WantTextInput) {
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z, ImGuiInputFlags_Repeat)) app_undo(a);
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiInputFlags_Repeat) ||
            ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, ImGuiInputFlags_Repeat)) app_redo(a);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !io.WantTextInput)
        app_stop_all(a);

    {
        std::string p;
        if (do_new) app_request_new(a);
        if (do_openmod && pick_mod_file(p)) app_request_open(a, p);
        if (do_open && pick_folder(p, L"Open a project folder or a folder of exported banks")) app_request_open(a, p);
        if (do_saveas) a.want_save_as = true;
        else if (do_save) app_save(a);
        if (do_export && pick_folder(p, L"Export the banks (PBANK.ASM, MBANK.ASM, SBANK.ASM, DBANK.ASM) to")) app_export(a, p);
        if (a.want_save_as) {
            a.want_save_as = false;
            if (pick_folder(p, L"Save the project into this folder") && app_save_as(a, p) && a.pending != Pending::None)
                app_pending_proceed(a);
        }
    }

    // unsaved edits: ask before they are thrown away
    if (a.pending != Pending::None) ImGui::OpenPopup("Unsaved changes");
    if (ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("%s has unsaved changes.", a.proj.name.c_str());
        if (ImGui::Button("Save", ImVec2(110, 0))) {
            ImGui::CloseCurrentPopup();
            if (app_save(a)) app_pending_proceed(a);          // else the Save As dialog opens, and proceeds on success
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard", ImVec2(110, 0))) { ImGui::CloseCurrentPopup(); app_pending_proceed(a); }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(110, 0))) { ImGui::CloseCurrentPopup(); app_pending_cancel(a); }
        ImGui::EndPopup();
    }

    status_bar(a);
    ImGui::DockSpaceOverViewport(kDockId, vp, ImGuiDockNodeFlags_None);
    static int focus_in = 0;
    if (build_layout) { build_default_layout(vp); focus_in = 3; }
    if (focus_in > 0 && --focus_in == 0) ImGui::SetWindowFocus("Patch Editor");   // once the windows exist

    panel_transport(a);
    panel_patches(a);
    panel_keyboard(a);
    panel_patch_editor(a);
    panel_envelope_editor(a);
    panel_sample_editor(a);
    panel_sequence_editor(a);
    panel_meters(a);
    panel_devices(a);
    panel_editor_placeholders(a);
}
