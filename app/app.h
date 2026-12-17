// app.h - the one application state object.  Panels (panels/*.cpp) read and
// change it through the functions below; see app/README.md for the rules a
// panel follows (read the model, make an undoable edit, push banks, audition).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../core/gemsfile.h"
#include "../core/gemsmodel.h"
#include "../platform/win/engine.h"
#include "../platform/win/midi.h"

// Banks, as a bit mask (same bits as gems_unpack's result).
enum { BANK_PATCHES = 1, BANK_ENVELOPES = 2, BANK_SEQUENCES = 4, BANK_SAMPLES = 8, BANK_ALL = 15 };

// The GEMS Z80 driver, read from the user's own copy of the kit.
struct Kit {
    bool loaded = false;
    std::string driver_path;
    std::vector<uint8_t> z80;
};

struct Settings {
    std::string last_folder;    // last project or bank folder (or .MOD) opened
    std::string driver_dir;     // remembered kit root, for projects that lack a driver beside them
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

struct Project {
    gems_model *model = nullptr;
    bool open = false;
    std::string dir;            // folder Save writes to ("" until Save As, or for exported banks)
    std::string name;           // shown in the title bar
    bool from_banks = false;    // opened from PBANK.ASM etc.: there is no editor file to save over
};

// One step of undo.  `redo` applies the edit, `undo` reverses it; both act on
// the model only (they run again for redo).  Edits with the same non-zero
// `key` made while the user is still holding one control are merged.
struct UndoEntry {
    std::string label;
    unsigned banks = 0;                          // banks the edit changes
    uint64_t key = 0;
    std::function<void(gems_model &)> undo, redo;
};

enum class Pending { None, New, Open, Quit };

struct App {
    Kit kit;
    Settings settings;
    Project proj;

    engine *eng = nullptr;
    midi_router router;
    midi_in *midi = nullptr;

    // undo
    std::vector<UndoEntry> undo_stack, redo_stack;
    bool gesture_open = false;          // an edit with a key may still merge into the top entry
    size_t save_point = 0;              // undo_stack.size() at the last save
    bool save_valid = true;             // false when the saved state is no longer on the stack

    // what has been handed to the engine, and what that cost
    std::vector<uint8_t> pushed[4];
    double pack_ms_last = 0, pack_ms_max = 0, pack_ms_total = 0;
    unsigned long pack_count = 0, push_count = 0;

    // confirm-before-discarding
    Pending pending = Pending::None;
    std::string pending_path;
    bool pending_banks = false;
    bool want_save_as = false;          // set by Save when the project has no folder yet

    // transport
    int  sel_seq = 0;
    int  playing_seq = -1;
    bool paused = false;
    int  tempo = 120;

    // keyboard and patch selection
    int   sel_patch = 0;
    int   channel = 0;          // GEMS channel 0-15 the keyboard plays
    int   octave = 4;           // computer keyboard: Z = C of this octave (MIDI note 60 = C4)
    bool  sustain = false;
    float bend = 0.0f;          // -1..1, +-2 semitones
    bool  note_down[128] = {};  // MIDI note numbers

    // patch editor / list
    gems_patch clipboard{};
    bool has_clipboard = false;
    gems_patch ab_original{};   // the patch as it was when selected, for A/B
    int  ab_slot = -1;
    bool ab_hearing_original = false;
    gems_patch ab_edited{};
    int  test_note = 60;        // MIDI note the "test note" button plays
    bool test_down = false;

    // devices
    std::vector<engine_device> devices;
    int  audio_index = 0;
    std::vector<std::string> midi_names;
    int  midi_index = -1;
    int  midi_channel = -1;
    std::string midi_error;

    // meters, smoothed by the UI
    engine_meters meters{};
    float fm_glow[6] = {};
    float psg_glow[4] = {};
    float dac_glow = 0;
    float level_l = 0, level_r = 0, hold_l = 0, hold_r = 0;
    int16_t scope[ENGINE_SCOPE] = {};

    std::string message;
    bool dark_changed = true;
    bool quit = false;
};

// ---- lifecycle and files (project.cpp) ----
bool app_init(App &a, bool low_volume_for_test);
void app_shutdown(App &a);
bool app_dirty(const App &a);
std::string app_title(const App &a);
gems_model *app_model(App &a);                         // nullptr when no project is open

bool app_new_project(App &a);
// A .MOD file, a project folder, a folder of exported banks, or a kit root.
bool app_open_path(App &a, const std::string &path);
bool app_save(App &a);                                 // to proj.dir; false (want_save_as set) if there is none
bool app_save_as(App &a, const std::string &folder);
bool app_export(App &a, const std::string &folder);    // PBANK/MBANK/SBANK/SBANK.INC/DBANK.ASM
// The same, but asking first when there are unsaved edits (UI uses these).
void app_request_new(App &a);
void app_request_open(App &a, const std::string &path);
void app_request_quit(App &a);
void app_pending_proceed(App &a);                      // do the held action, discarding unsaved edits
void app_pending_cancel(App &a);

// ---- editing (project.cpp); see app/README.md ----
// Applies `redo` now, records the step, repacks the banks in `banks` and gives
// them to the running driver.
void app_edit(App &a, const char *label, unsigned banks, uint64_t key,
              std::function<void(gems_model &)> redo, std::function<void(gems_model &)> undo);
// Convenience: edit one patch slot with `fn` (undo restores the whole slot).
void app_edit_patch(App &a, int slot, const char *label, uint64_t key, const std::function<void(gems_patch &)> &fn);
// Convenience: edit several patch slots at once (list operations).
void app_edit_patches(App &a, const char *label, const std::function<void(gems_model &)> &fn);
void app_init_patch(gems_patch &p, int type, const char *name);   // a new patch with usable defaults
void app_ab_toggle(App &a);                            // A/B: hear the patch as it was when selected
void app_ab_release(App &a);                           // back to the edited version (before any edit/save)
void app_undo(App &a);
void app_redo(App &a);
void app_end_gesture(App &a);                          // the UI calls this when no control is active
void app_push_banks(App &a, unsigned banks);           // repack + live replacement (done by app_edit)
unsigned long long edit_key(int a, int b = 0, int c = 0, int d = 0);   // a stable key for merging drags

// ---- devices, transport, keyboard (app.cpp) ----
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
void app_note_on(App &a, int midi_note);               // MIDI numbering; the driver gets note - 12
void app_note_off(App &a, int midi_note);
void app_all_notes_off(App &a);
void app_set_bend(App &a, float bend);
void app_set_sustain(App &a, bool on);
void app_set_volume(App &a, float v);
void app_update_meters(App &a, float dt);
std::string note_name(int midi_note);
const char *patch_type_name(int type);
std::string patch_display_name(const gems_patch &p);
