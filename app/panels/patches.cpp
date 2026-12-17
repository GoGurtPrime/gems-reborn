#include "imgui.h"
#include "../ui.h"

#include <cstdio>
#include <cstring>

static int free_slot_from(gems_model *m, int from)
{
    for (int k = 0; k < GEMS_SLOTS; k++) {
        int i = (from + k) % GEMS_SLOTS;
        if (!gems_patch_used(m, i)) return i;
    }
    return -1;
}

static void make_new(App &a, int type, const char *name)
{
    gems_model *m = app_model(a);
    int slot = !gems_patch_used(m, a.sel_patch) ? a.sel_patch : free_slot_from(m, a.sel_patch);
    if (slot < 0) { a.message = "all 128 patch slots are in use"; return; }
    app_edit_patches(a, "new patch", [&](gems_model &g) { app_init_patch(g.patch[slot], type, name); });
    app_select_patch(a, slot);
}

static void set_copy_name(gems_patch &p)
{
    char n[64];
    snprintf(n, sizeof n, "%.20s copy", p.name);
    gems_set_name(p.name, sizeof p.name, n);
}

void panel_patches(App &a)
{
    ImGui::Begin("Patches");
    gems_model *m = app_model(a);
    if (!m) {
        ImGui::TextDisabled("No project open.");
        ImGui::End();
        return;
    }
    bool used = gems_patch_used(m, a.sel_patch);
    static bool show_empty = false;

    if (ImGui::Button("New...")) ImGui::OpenPopup("newpatch");
    if (ImGui::BeginPopup("newpatch")) {
        if (ImGui::MenuItem("FM patch")) make_new(a, GEMS_PATCH_FM, "New FM");
        if (ImGui::MenuItem("PSG tone patch")) make_new(a, GEMS_PATCH_PSG_TONE, "New PSG");
        if (ImGui::MenuItem("PSG noise patch")) make_new(a, GEMS_PATCH_PSG_NOISE, "New noise");
        if (ImGui::MenuItem("Digital (sample) patch")) make_new(a, GEMS_PATCH_DIGITAL, "New sample");
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Duplicate") && used) {
        int src = a.sel_patch, dst = free_slot_from(m, src + 1);
        if (dst < 0) a.message = "all 128 patch slots are in use";
        else {
            app_edit_patches(a, "duplicate patch", [&](gems_model &g) { g.patch[dst] = g.patch[src]; set_copy_name(g.patch[dst]); });
            app_select_patch(a, dst);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Copy") && used) { a.clipboard = m->patch[a.sel_patch]; a.has_clipboard = true; }
    if (ImGui::Button("Paste") && a.has_clipboard) {
        int dst = a.sel_patch;
        app_edit_patches(a, "paste patch", [&](gems_model &g) { g.patch[dst] = a.clipboard; });
        app_select_patch(a, dst);
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear") && used) {
        int s = a.sel_patch;
        app_edit_patches(a, "clear patch", [&](gems_model &g) { gems_patch_clear(&g, s); });
        app_select_patch(a, s);
    }
    ImGui::SameLine();
    bool up = ImGui::Button("Up");
    ImGui::SameLine();
    bool dn = ImGui::Button("Down");
    if ((up || dn) && used) {
        int s = a.sel_patch, d = s + (up ? -1 : 1);
        if (d >= 0 && d < GEMS_SLOTS) {
            app_edit_patches(a, "move patch", [&](gems_model &g) {
                gems_patch t = g.patch[s]; g.patch[s] = g.patch[d]; g.patch[d] = t;
            });
            app_select_patch(a, d);
        }
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Patch numbers are what sequences refer to: moving a patch changes its number.");
    ImGui::Checkbox("Show empty slots", &show_empty);

    if (ImGui::BeginTable("patches", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 32);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 74);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (int i = 0; i < GEMS_SLOTS; i++) {
            bool u = gems_patch_used(m, i);
            if (!u && !show_empty && i != a.sel_patch) continue;
            const gems_patch &p = m->patch[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char num[16];
            snprintf(num, sizeof num, "%d", i);
            if (!u) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(num, a.sel_patch == i, ImGuiSelectableFlags_SpanAllColumns))
                app_select_patch(a, i);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(patch_type_name(p.type));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(u ? p.name : "-");
            if (!u) ImGui::PopStyleColor();
        }
        ImGui::EndTable();
    }
    ImGui::End();
}
