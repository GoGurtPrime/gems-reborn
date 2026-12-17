#include "selftest.h"

#include <algorithm>
#include <cstdio>

static int popcount_keys(const engine_meters &m)
{
    int n = 0;
    for (int i = 0; i < 6; i++) n += m.fm_key[i] != 0;
    return n;
}

void selftest_tick(SelfTest &s, App &a, double dt)
{
    s.t += dt;
    s.frames++;
    const engine_meters &m = a.meters;
    s.peak = std::max(s.peak, std::max(m.peak_l, m.peak_r));
    int keys = popcount_keys(m);
    if (m.dac_active) s.dac_seen = true;

    auto at = [&](int step, double t) { if (s.step == step && s.t >= t) { s.step++; return true; } return false; };

    // phase A: the on-screen keyboard path, nothing else playing
    if (at(0, 0.5)) { app_select_channel(a, 8); app_select_patch(a, 1); app_note_on(a, 60); }
    if (s.step >= 1 && s.step < 2) s.key_ui = std::max(s.key_ui, keys);
    if (at(1, 0.8)) { app_note_off(a, 60); s.key_ui = std::max(s.key_ui, keys); }
    // phase B: the same thing as MIDI bytes, as the winmm callback would feed them
    if (at(2, 1.0)) {
        midi_router_feed(&a.router, 0xC9, 3, 0);          // program change, channel 10
        midi_router_feed(&a.router, 0x99, 67, 100);       // note on
        midi_router_feed(&a.router, 0xE9, 0, 96);         // pitch bend up
    }
    if (s.step == 3) s.key_midi = std::max(s.key_midi, keys);
    if (at(3, 1.3)) {
        s.key_midi = std::max(s.key_midi, keys);
        midi_router_feed(&a.router, 0xB9, 64, 127);       // sustain on
        midi_router_feed(&a.router, 0x89, 67, 0);         // note off (held by sustain)
        midi_router_feed(&a.router, 0xB9, 64, 0);         // sustain off
        midi_router_feed(&a.router, 0xE9, 0, 64);         // bend centre
    }
    // phase C: a sequence
    if (at(4, 1.6)) {
        s.fm_before_song = a.meters.fm_writes;
        app_play_seq(a, 0);
    }
    if (s.step == 5) s.key_song = std::max(s.key_song, keys);
    if (at(5, 2.1)) s.fm_after_song = a.meters.fm_writes;
    // phase D: a digital sample on channel 16, by MIDI
    if (at(6, 2.2)) {
        s.dac_before = a.meters.dac_writes;
        midi_router_feed(&a.router, 0xCF, 18, 0);
        midi_router_feed(&a.router, 0x9F, 48, 100);
    }
    if (at(7, 2.7)) s.dac_after = a.meters.dac_writes;
    // phase E: replace the patch bank while the driver runs, then play a chord for the screenshot
    if (at(8, 2.8)) {
        engine_stats st;
        engine_get_stats(a.eng, &st);
        s.cmd_before_bank = st.banks;
        std::vector<uint8_t> p = a.kit.patches;
        size_t off = p[2] | (p[3] << 8);                  // patch 1
        if (off + 2 < p.size()) p[off + 2] ^= 0x07;       // change a byte of it
        engine_set_bank(a.eng, GEMS_BANK_PATCHES, p.data(), p.size());
        app_select_channel(a, 8);
        app_select_patch(a, 1);
        app_note_on(a, 60); app_note_on(a, 64); app_note_on(a, 67);
    }
    if (at(9, 3.0)) {
        engine_stats st;
        engine_get_stats(a.eng, &st);
        s.cmd_after_bank = st.banks;
        s.shot_due = true;
    }
    if (s.step == 10 && s.shot_taken) {
        app_all_notes_off(a);
        s.step++;
    }
    if (s.step == 11 && s.t >= 3.4) s.done = true;
}

int selftest_report(SelfTest &s, App &a, int w, int h, double variance, bool shot_ok)
{
    engine_stats st = {};
    engine_get_stats(a.eng, &st);
    int fails = 0;
    auto check = [&](bool ok, const char *what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; };

    printf("frames rendered       %ld\n", s.frames);
    printf("audio device          %s, %d Hz, %d ch (%s)\n", st.device_name, st.device_rate, st.device_channels,
           st.low_latency ? "low-latency shared stream" : "standard shared stream");
    printf("audio callbacks       %lu\n", st.callbacks);
    printf("underruns             %lu\n", st.underruns);
    printf("buffer latency        %.1f ms queued (period %.1f ms, buffer %d frames, WASAPI stream latency %.1f ms)\n",
           st.buffer_ms, st.period_ms, st.buffer_frames, st.stream_latency_ms);
    printf("peak level (source)   %.3f\n", s.peak);
    printf("FM writes             %lu  (song 0 added %lu in 0.5 s)\n", a.meters.fm_writes, s.fm_after_song - s.fm_before_song);
    printf("PSG writes            %lu\n", a.meters.psg_writes);
    printf("DAC writes            %lu  (sample note added %lu)\n", a.meters.dac_writes, s.dac_after - s.dac_before);
    printf("FM channels keyed     keyboard %d, MIDI %d, song %d (most at once)\n", s.key_ui, s.key_midi, s.key_song);
    printf("commands applied      %lu (dropped %lu); bank replacements applied: %lu\n", st.commands, st.dropped, s.cmd_after_bank - s.cmd_before_bank);
    printf("screenshot            %dx%d, variance %.0f\n", w, h, variance);

    check(s.frames >= 60, "frames rendered >= 60");
    check(st.callbacks > 20, "audio callbacks > 20");
    check(st.underruns <= 2, "underruns <= 2");
    check(s.peak > 0.02f, "audio level above silence");
    check(s.key_ui > 0, "keyboard notes reach the FM chip");
    check(s.key_midi > 0, "MIDI notes reach the FM chip");
    check(s.fm_after_song - s.fm_before_song > 100, "sequence 0 drives the FM chip");
    check(s.dac_after - s.dac_before > 500, "digital sample plays");
    check(s.cmd_after_bank > s.cmd_before_bank, "live bank replacement applied");
    check(shot_ok && variance > 200, "screenshot written and not blank");
    printf(fails ? "\nself-test FAILED (%d)\n" : "\nself-test passed\n", fails);
    return fails ? 1 : 0;
}
