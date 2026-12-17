#define NOMINMAX
#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>

// ---- settings ----

std::string Settings::path()
{
    char buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableA("APPDATA", buf, sizeof buf);
    if (!n || n >= sizeof buf) return "";
    std::string dir = std::string(buf) + "\\gems-reborn";
    CreateDirectoryA(dir.c_str(), nullptr);
    return dir + "\\settings.ini";
}

void Settings::load()
{
    std::ifstream f(path());
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "last_folder") last_folder = v;
        else if (k == "driver_dir") driver_dir = v;
        else if (k == "audio_device") audio_device = v;
        else if (k == "midi_device") midi_device = v;
        else if (k == "theme") theme = atoi(v.c_str()) ? 1 : 0;
        else if (k == "volume") volume = std::clamp((float)atof(v.c_str()), 0.0f, 2.0f);
        else if (k == "channel") channel = std::clamp(atoi(v.c_str()), 0, 15);
        else if (k == "octave") octave = std::clamp(atoi(v.c_str()), 1, 7);
    }
}

void Settings::save() const
{
    if (!persist) return;
    std::string p = path();
    if (p.empty()) return;
    std::ofstream f(p);
    f << "last_folder=" << last_folder << "\ndriver_dir=" << driver_dir << "\naudio_device=" << audio_device
      << "\nmidi_device=" << midi_device << "\ntheme=" << theme << "\nvolume=" << volume
      << "\nchannel=" << channel << "\noctave=" << octave << "\n";
}

// ---- helpers ----

std::string note_name(int n)
{
    static const char *names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    if (n < 0 || n > 127) return "";
    char b[8];
    snprintf(b, sizeof b, "%s%d", names[n % 12], n / 12 - 1);
    return b;
}

// ---- lifecycle ----

bool app_init(App &a, bool test_mode)
{
    a.settings.load();
    if (test_mode) {
        a.settings.persist = false;
        a.settings.audio_device.clear();
        a.settings.midi_device.clear();
        a.settings.volume = 0.15f;        // quiet: the self-test is heard by whoever is in the room
    }
    a.channel = a.settings.channel;
    a.octave = a.settings.octave;
    midi_router_init(&a.router, nullptr);
    app_refresh_devices(a);
    return true;
}

void app_shutdown(App &a)
{
    if (a.midi) { midi_close(a.midi); a.midi = nullptr; }
    if (a.eng) {
        app_all_notes_off(a);
        engine_destroy(a.eng);
        a.eng = nullptr;
    }
}

void app_refresh_devices(App &a)
{
    engine_device d[32];
    int n = engine_list_devices(d, 32);
    a.devices.assign(d, d + n);
    a.audio_index = -1;
    for (int i = 0; i < n; i++)
        if (a.settings.audio_device.empty() ? d[i].is_default : a.settings.audio_device == d[i].id)
            a.audio_index = i;
    char names[16][64];
    int m = midi_list_devices(names, 16);
    a.midi_names.clear();
    for (int i = 0; i < m; i++) a.midi_names.push_back(names[i]);
}

bool app_open_kit(App &a, const std::string &folder)
{
    Kit k;
    std::string err;
    if (!kit_load(k, folder, a.settings.driver_dir, err)) {
        a.message = err;
        return false;
    }
    app_all_notes_off(a);
    if (a.midi) { midi_close(a.midi); a.midi = nullptr; }
    if (a.eng) { engine_destroy(a.eng); a.eng = nullptr; }
    a.kit = std::move(k);
    a.playing_seq = -1;
    a.paused = false;
    a.sel_seq = 0;
    a.sel_patch = 0;

    gems_banks b = {};
    b.z80 = a.kit.z80.data();             b.z80_len = a.kit.z80.size();
    b.patches = a.kit.patches.data();     b.patches_len = a.kit.patches.size();
    b.envelopes = a.kit.envelopes.data(); b.envelopes_len = a.kit.envelopes.size();
    b.sequences = a.kit.sequences.data(); b.sequences_len = a.kit.sequences.size();
    b.samples = a.kit.samples.data();     b.samples_len = a.kit.samples.size();
    a.eng = engine_create(&b);
    if (!a.eng) {
        a.message = "could not set up the machine (driver image too large?)";
        a.kit.loaded = false;
        return false;
    }
    a.router.e = a.eng;
    a.router.channel_override = a.midi_channel;
    engine_set_volume(a.eng, a.settings.volume);

    a.settings.last_folder = folder;
    // a kit root (the place with GEMS/Z80.ASM) is worth remembering for banks opened later
    if (a.kit.driver_path.size() > 13) {
        std::string d = a.kit.driver_path;
        size_t pos = d.rfind("/GEMS/Z80.ASM");
        if (pos != std::string::npos) a.settings.driver_dir = d.substr(0, pos);
    }
    a.settings.save();
    a.message = "opened " + a.kit.bank_dir;
    app_start_audio(a);
    if (a.eng && !a.kit.patch.empty())
        app_select_patch(a, 0);
    if (!a.settings.midi_device.empty())
        for (size_t i = 0; i < a.midi_names.size(); i++)
            if (a.midi_names[i] == a.settings.midi_device) { app_open_midi(a, (int)i); break; }
    return true;
}

bool app_start_audio(App &a)
{
    if (!a.eng) return false;
    engine_stop(a.eng);
    std::string id = a.audio_index >= 0 && a.audio_index < (int)a.devices.size() ? a.devices[a.audio_index].id : "";
    if (engine_start(a.eng, id.c_str()) != 0) {
        a.message = std::string("audio: ") + engine_error(a.eng);
        return false;
    }
    return true;
}

void app_open_midi(App &a, int index)
{
    if (a.midi) { midi_close(a.midi); a.midi = nullptr; }
    a.midi_index = -1;
    a.midi_error.clear();
    if (index < 0 || index >= (int)a.midi_names.size() || !a.eng) {
        a.settings.midi_device.clear();
        a.settings.save();
        return;
    }
    a.router.e = a.eng;
    a.router.channel_override = a.midi_channel;
    a.midi = midi_open(index, &a.router);
    if (!a.midi) {
        a.midi_error = "cannot open " + a.midi_names[index] + " (in use by another program?)";
        return;
    }
    a.midi_index = index;
    a.settings.midi_device = a.midi_names[index];
    a.settings.save();
}

// ---- transport ----

void app_play_seq(App &a, int seq)
{
    if (!a.eng) return;
    if (a.paused) { engine_resume_all(a.eng); a.paused = false; }
    if (a.playing_seq >= 0) engine_stop_song(a.eng, a.playing_seq);
    engine_start_song(a.eng, seq);
    a.playing_seq = seq;
}

void app_stop_seq(App &a)
{
    if (!a.eng) return;
    if (a.playing_seq >= 0) engine_stop_song(a.eng, a.playing_seq);
    if (a.paused) { engine_resume_all(a.eng); a.paused = false; }
    a.playing_seq = -1;
}

void app_pause_toggle(App &a)
{
    if (!a.eng) return;
    if (a.paused) engine_resume_all(a.eng); else engine_pause_all(a.eng);
    a.paused = !a.paused;
}

void app_stop_all(App &a)
{
    if (!a.eng) return;
    engine_stop_all(a.eng);
    a.playing_seq = -1;
    a.paused = false;
    memset(a.note_down, 0, sizeof a.note_down);
}

void app_set_tempo(App &a, int bpm)
{
    a.tempo = std::clamp(bpm, 40, 167);
    if (a.eng) engine_set_tempo(a.eng, a.tempo);
}

void app_set_volume(App &a, float v)
{
    a.settings.volume = std::clamp(v, 0.0f, 2.0f);
    if (a.eng) engine_set_volume(a.eng, a.settings.volume);
}

// ---- keyboard ----

void app_select_patch(App &a, int patch)
{
    a.sel_patch = patch;
    if (a.eng) engine_prog_change(a.eng, a.channel, patch);
}

void app_select_channel(App &a, int channel)
{
    a.channel = std::clamp(channel, 0, 15);
    a.settings.channel = a.channel;
    if (a.eng) engine_prog_change(a.eng, a.channel, a.sel_patch);
}

void app_note_on(App &a, int note)
{
    if (!a.eng || note < 0 || note > 127) return;
    a.note_down[note] = true;
    engine_note_on(a.eng, a.channel, note);
}

void app_note_off(App &a, int note)
{
    if (!a.eng || note < 0 || note > 127) return;
    a.note_down[note] = false;
    engine_note_off(a.eng, a.channel, note);
}

void app_all_notes_off(App &a)
{
    for (int n = 0; n < 128; n++)
        if (a.note_down[n]) app_note_off(a, n);
}

void app_set_bend(App &a, float bend)
{
    a.bend = std::clamp(bend, -1.0f, 1.0f);
    if (a.eng) engine_pitch_bend(a.eng, a.channel, (int)lroundf(a.bend * 512.0f));
}

void app_set_sustain(App &a, bool on)
{
    a.sustain = on;
    if (a.eng) engine_sustain(a.eng, a.channel, on);
}

// ---- meters ----

void app_update_meters(App &a, float dt)
{
    if (!a.eng) return;
    engine_get_meters(a.eng, &a.meters);
    engine_get_scope(a.eng, a.scope, ENGINE_SCOPE);
    const engine_meters &m = a.meters;
    float fall = std::exp(-dt * 6.0f);
    for (int i = 0; i < 6; i++)
        a.fm_glow[i] = m.fm_key[i] ? 1.0f : a.fm_glow[i] * fall;
    for (int i = 0; i < 4; i++) {
        float lvl = m.psg_atten[i] >= 15 ? 0.0f : 1.0f - m.psg_atten[i] / 15.0f;
        a.psg_glow[i] = std::max(lvl, a.psg_glow[i] * fall);
    }
    a.dac_glow = m.dac_active ? 1.0f : a.dac_glow * fall;
    a.level_l = std::max(m.peak_l, a.level_l * std::exp(-dt * 8.0f));
    a.level_r = std::max(m.peak_r, a.level_r * std::exp(-dt * 8.0f));
    a.hold_l = std::max(a.level_l, a.hold_l - dt * 0.3f);
    a.hold_r = std::max(a.level_r, a.hold_r - dt * 0.3f);
}

// ---- native folder dialog ----

#include "ui.h"
bool pick_folder(std::string &out)
{
    IFileOpenDialog *dlg = nullptr;
    bool ok = false;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dlg))))
        return false;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(L"Open a GEMS kit or bank folder");
    if (SUCCEEDED(dlg->Show(nullptr))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR w = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &w))) {
                char buf[1024];
                if (WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof buf, nullptr, nullptr)) {
                    out = buf;
                    for (auto &c : out) if (c == '\\') c = '/';
                    ok = true;
                }
                CoTaskMemFree(w);
            }
            item->Release();
        }
    }
    dlg->Release();
    return ok;
}
