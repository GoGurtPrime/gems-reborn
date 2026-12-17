// ui.h - the panels.  One function per panel, one file per panel.
#pragma once
#include "app.h"

void ui_theme_apply(int theme);                 // theme.cpp
void ui_main(App &a, bool build_default_layout);  // ui.cpp: menu, dock space, status bar, all panels

void panel_transport(App &a);                   // panels/transport.cpp
void panel_patches(App &a);                     // panels/patches.cpp
void panel_keyboard(App &a);                    // panels/keyboard.cpp
void panel_meters(App &a);                      // panels/meters.cpp
void panel_devices(App &a);                     // panels/devices.cpp
void panel_editor_placeholders(App &a);         // panels/placeholders.cpp: the four phase-2 editors

bool pick_folder(std::string &out);             // native folder dialog
