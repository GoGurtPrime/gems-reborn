#include "imgui.h"
#include "../ui.h"

#include <cstdio>

void panel_patches(App &a)
{
    ImGui::Begin("Patches");
    if (!a.kit.loaded) {
        ImGui::TextDisabled("No kit open.");
        ImGui::End();
        return;
    }
    ImGui::Text("Channel %d plays the selected patch", a.channel + 1);
    if (ImGui::BeginTable("patches", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 32);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 74);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < a.kit.patch.size(); i++) {
            const PatchInfo &p = a.kit.patch[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char num[16];
            snprintf(num, sizeof num, "%zu", i);
            bool sel = a.sel_patch == (int)i;
            if (ImGui::Selectable(num, sel, ImGuiSelectableFlags_SpanAllColumns))
                app_select_patch(a, (int)i);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(patch_type_name(p.type));
            ImGui::TableNextColumn();
            if (p.name.empty()) ImGui::TextDisabled("-"); else ImGui::TextUnformatted(p.name.c_str());
        }
        ImGui::EndTable();
    }
    ImGui::End();
}
