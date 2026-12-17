#include "imgui.h"
#include "../ui.h"

void panel_devices(App &a)
{
    ImGui::Begin("Audio and MIDI");
    ImGui::SeparatorText("Audio output");
    const char *cur = a.audio_index >= 0 && a.audio_index < (int)a.devices.size() ? a.devices[a.audio_index].name : "Default device";
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##audio", cur)) {
        for (size_t i = 0; i < a.devices.size(); i++) {
            char l[200];
            snprintf(l, sizeof l, "%s%s", a.devices[i].name, a.devices[i].is_default ? "  (default)" : "");
            if (ImGui::Selectable(l, a.audio_index == (int)i)) {
                a.audio_index = (int)i;
                a.settings.audio_device = a.devices[i].is_default ? "" : a.devices[i].id;
                a.settings.save();
                app_start_audio(a);
            }
        }
        ImGui::EndCombo();
    }
    if (a.eng) {
        engine_stats st;
        engine_get_stats(a.eng, &st);
        ImGui::TextDisabled("%d Hz, %d ch, period %.1f ms, buffer %d frames", st.device_rate, st.device_channels, st.period_ms, st.buffer_frames);
        ImGui::TextDisabled("Machine runs at %d Hz and is resampled.", GEMS_SAMPLE_RATE);
    }
    if (ImGui::Button("Restart audio")) app_start_audio(a);
    ImGui::SameLine();
    if (ImGui::Button("Rescan")) app_refresh_devices(a);

    ImGui::SeparatorText("MIDI input");
    const char *mcur = a.midi_index >= 0 ? a.midi_names[a.midi_index].c_str() : "None";
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##midi", mcur)) {
        if (ImGui::Selectable("None", a.midi_index < 0)) app_open_midi(a, -1);
        for (size_t i = 0; i < a.midi_names.size(); i++)
            if (ImGui::Selectable(a.midi_names[i].c_str(), a.midi_index == (int)i)) app_open_midi(a, (int)i);
        ImGui::EndCombo();
    }
    if (a.midi_names.empty()) ImGui::TextDisabled("No MIDI input devices found.");
    if (!a.midi_error.empty()) ImGui::TextColored(ImVec4(0.95f, 0.5f, 0.3f, 1), "%s", a.midi_error.c_str());
    int ch = a.midi_channel + 1;      // 0 = follow the message
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderInt("##midich", &ch, 0, 16, ch == 0 ? "Channel: as sent" : "Everything to channel %d")) {
        a.midi_channel = ch - 1;
        a.router.channel_override = a.midi_channel;
    }
    ImGui::TextDisabled("%lu messages  last %02X %02X %02X", a.router.messages, a.router.last[0], a.router.last[1], a.router.last[2]);
    ImGui::End();
}
