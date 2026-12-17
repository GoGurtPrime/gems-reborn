// app.h - the one application state object.  Panels (panels/*.cpp) read and
// change it through the functions below; phase 2's editors will hang their
// own state off `App` the same way and add a panel file each.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../platform/win/engine.h"
#include "../platform/win/midi.h"

struct PatchInfo {
    int type = -1;              // byte 0 of the patch: 0 FM, 1 sample, 2 PSG tone, 3 PSG noise
    std::string name;           // from the "* Patch N "name"" comments of PBANK.ASM, if present
    size_t size = 0;
};

struct Kit {
    bool loaded = false;
    std::string dir;            // what the user opened
    std::string bank_dir;       // where PBANK/MBANK/SBANK/DBANK.ASM were found
    std::string driver_path;    // Z80.ASM
    std::vector<uint8_t> z80, patches, envelopes, sequences, samples;
    std::vector<PatchInfo> patch;
    std::vector<std::string> seq;      // sequence names ("" when unknown)
};

// Looks in `folder` for the banks (the folder itself, or SHIP/MUSIC under a
// kit root) and for Z80.ASM (folder, GEMS/ under it, or `driver_hint`).
bool kit_load(Kit &kit, const std::string &folder, const std::string &driver_hint, std::string &err);
const char *patch_type_name(int type);

struct Settings {
    std::string last_folder;
    std::string driver_dir;     // remembered kit root, for banks that lack a driver beside them
    std::string audio_device;   // endpoint id, "" = default
    std::string midi_device;    // name, "" = none
    int   theme = 0;            // 0 dark, 1 light
    float volume = 0.5f;
    int   channel = 0;
    int   octave = 4;
    bool  persist = true;       // false in the self-test, which must not touch the user's settings
    void load();
    void save() const;
    static std::string path();  // %APPDATA%\gems-reborn\settings.ini
};

struct App {
    Kit kit;
    Settings settings;

    engine *eng = nullptr;
    midi_router router;
    midi_in *midi = nullptr;

    // transport
    int  sel_seq = 0;
    int  playing_seq = -1;
    bool paused = false;
    int  tempo = 120;

    // keyboard
    int   sel_patch = 0;
    int   channel = 0;          // GEMS channel 0-15 the keyboard plays
    int   octave = 4;           // computer keyboard: Z = C of this octave (note 60 = C4)
    bool  sustain = false;
    float bend = 0.0f;          // -1..1, +-2 semitones
    bool  note_down[128] = {};

    // devices
    std::vector<engine_device> devices;
    int  audio_index = 0;       // into devices, -1 = default
    std::vector<std::string> midi_names;
    int  midi_index = -1;
    int  midi_channel = -1;     // -1 follow the message, else 0-15
    std::string midi_error;

    // meters, smoothed by the UI
    engine_meters meters{};
    float fm_glow[6] = {};
    float psg_glow[4] = {};
    float dac_glow = 0;
    float level_l = 0, level_r = 0, hold_l = 0, hold_r = 0;
    int16_t scope[ENGINE_SCOPE] = {};

    std::string message;        // last thing worth telling the user
    bool dark_changed = true;
    bool quit = false;
};

// Application actions (app.cpp).  The UI, the computer keyboard and MIDI all
// go through these or through the engine directly; nothing else talks to it.
bool app_init(App &a, bool low_volume_for_test);
void app_shutdown(App &a);
bool app_open_kit(App &a, const std::string &folder);
bool app_start_audio(App &a);
void app_refresh_devices(App &a);
void app_open_midi(App &a, int index);
void app_play_seq(App &a, int seq);
void app_stop_seq(App &a);
void app_pause_toggle(App &a);
void app_stop_all(App &a);
void app_set_tempo(App &a, int bpm);
void app_select_patch(App &a, int patch);
void app_select_channel(App &a, int channel);
void app_note_on(App &a, int note);
void app_note_off(App &a, int note);
void app_all_notes_off(App &a);
void app_set_bend(App &a, float bend);
void app_set_sustain(App &a, bool on);
void app_set_volume(App &a, float v);
void app_update_meters(App &a, float dt);
std::string note_name(int midi_note);
