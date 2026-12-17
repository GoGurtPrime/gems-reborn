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
    (void)&coming;      // every editor is real now (the sequence editor is panels/sequence_editor.cpp)
}
