#include "imgui.h"
#include "ui.h"

// Accent: a warm amber for "live" things (as a mixing desk's lamps), teal for selection.
void ui_theme_apply(int theme)
{
    ImGuiStyle &s = ImGui::GetStyle();
    s = ImGuiStyle();
    if (theme == 0) ImGui::StyleColorsDark(); else ImGui::StyleColorsLight();
    s.WindowRounding = 4; s.FrameRounding = 3; s.GrabRounding = 3; s.TabRounding = 3;
    s.ChildRounding = 3; s.PopupRounding = 3; s.ScrollbarRounding = 6;
    s.WindowPadding = ImVec2(10, 8); s.FramePadding = ImVec2(8, 4); s.ItemSpacing = ImVec2(8, 6);
    s.WindowBorderSize = 1; s.FrameBorderSize = 0; s.TabBarBorderSize = 1;
    s.DockingSeparatorSize = 2;
    ImVec4 *c = s.Colors;
    auto V = [](int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.f, g / 255.f, b / 255.f, a); };
    if (theme == 0) {
        c[ImGuiCol_WindowBg] = V(24, 26, 31);       c[ImGuiCol_ChildBg] = V(20, 22, 26);
        c[ImGuiCol_PopupBg] = V(30, 33, 39);        c[ImGuiCol_Border] = V(52, 56, 66);
        c[ImGuiCol_FrameBg] = V(36, 39, 47);        c[ImGuiCol_FrameBgHovered] = V(46, 50, 60);
        c[ImGuiCol_FrameBgActive] = V(54, 60, 72);
        c[ImGuiCol_TitleBg] = V(20, 22, 26);        c[ImGuiCol_TitleBgActive] = V(28, 31, 37);
        c[ImGuiCol_MenuBarBg] = V(20, 22, 26);
        c[ImGuiCol_Tab] = V(28, 31, 37);            c[ImGuiCol_TabHovered] = V(0, 140, 140);
        c[ImGuiCol_TabSelected] = V(0, 118, 122);   c[ImGuiCol_TabDimmed] = V(24, 26, 31);
        c[ImGuiCol_TabDimmedSelected] = V(40, 52, 58);
        c[ImGuiCol_Header] = V(0, 100, 106, 0.55f); c[ImGuiCol_HeaderHovered] = V(0, 130, 136, 0.65f);
        c[ImGuiCol_HeaderActive] = V(0, 150, 156);
        c[ImGuiCol_Button] = V(44, 49, 60);         c[ImGuiCol_ButtonHovered] = V(0, 125, 130);
        c[ImGuiCol_ButtonActive] = V(0, 150, 156);
        c[ImGuiCol_SliderGrab] = V(232, 160, 40);   c[ImGuiCol_SliderGrabActive] = V(255, 190, 70);
        c[ImGuiCol_CheckMark] = V(232, 160, 40);
        c[ImGuiCol_DockingPreview] = V(0, 150, 156, 0.5f);
    } else {
        c[ImGuiCol_WindowBg] = V(240, 241, 244);    c[ImGuiCol_ChildBg] = V(250, 250, 252);
        c[ImGuiCol_PopupBg] = V(252, 252, 253);     c[ImGuiCol_Border] = V(200, 203, 210);
        c[ImGuiCol_FrameBg] = V(228, 230, 236);
        c[ImGuiCol_TitleBg] = V(226, 228, 234);     c[ImGuiCol_TitleBgActive] = V(214, 218, 226);
        c[ImGuiCol_MenuBarBg] = V(230, 232, 238);
        c[ImGuiCol_Tab] = V(222, 225, 232);         c[ImGuiCol_TabHovered] = V(70, 170, 175);
        c[ImGuiCol_TabSelected] = V(60, 160, 166);  c[ImGuiCol_TabDimmed] = V(230, 232, 238);
        c[ImGuiCol_TabDimmedSelected] = V(205, 222, 226);
        c[ImGuiCol_Header] = V(60, 160, 166, 0.40f); c[ImGuiCol_HeaderHovered] = V(60, 160, 166, 0.55f);
        c[ImGuiCol_HeaderActive] = V(60, 160, 166, 0.75f);
        c[ImGuiCol_Button] = V(210, 214, 222);      c[ImGuiCol_ButtonHovered] = V(110, 190, 195);
        c[ImGuiCol_ButtonActive] = V(60, 160, 166);
        c[ImGuiCol_SliderGrab] = V(205, 125, 10);   c[ImGuiCol_SliderGrabActive] = V(230, 150, 30);
        c[ImGuiCol_CheckMark] = V(205, 125, 10);
    }
}
