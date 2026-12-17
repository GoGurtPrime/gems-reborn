// filedlg.h - open/save dialogs for Standard MIDI files.
#pragma once
#include <string>

bool pick_midi_open(std::string &out);
bool pick_midi_save(std::string &out, const std::string &suggest);
