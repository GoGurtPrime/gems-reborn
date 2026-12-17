// selftest.h - scripted run of the application for `gems --selftest`.
#pragma once
#include "app.h"

struct SelfTest {
    double t = 0;                 // seconds since the kit finished loading
    bool shot_taken = false, shot_due = false, done = false;
    // observations
    long frames = 0;
    float peak = 0;
    int key_ui = 0, key_midi = 0, key_song = 0;   // FM channels seen keyed on in each phase
    int step = 0;
    unsigned long fm_before_song = 0, fm_after_song = 0, dac_before = 0, dac_after = 0;
    unsigned long cmd_before_bank = 0, cmd_after_bank = 0;
    bool dac_seen = false, noise_seen = false;
};

// Called once per frame after the UI is built.  Plays notes through the same
// functions the UI and the MIDI thread use.
void selftest_tick(SelfTest &s, App &a, double dt);
// Prints the measurements; returns the process exit code (0 = all checks passed).
int  selftest_report(SelfTest &s, App &a, int shot_w, int shot_h, double shot_variance, bool shot_ok);
