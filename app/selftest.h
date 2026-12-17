// selftest.h - scripted run of the application for `gems --selftest`.
#pragma once
#include <string>
#include <vector>

#include "app.h"

struct ShotResult { std::string path; int w = 0, h = 0; double variance = 0; bool ok = false; };

struct SelfTest {
    std::string kit;                  // the GEMS kit folder (read only)
    std::string out_dir = "out";      // scratch folder for save tests and screenshots
    double t = 0;                     // seconds since the first frame
    int step = 0;
    bool done = false;
    long frames = 0;
    float peak = 0;

    // screenshots: the loop captures `shot_req` after the next render, then clears it
    std::string shot_req;
    std::vector<ShotResult> shots;

    struct Check { bool ok; std::string what; };
    std::vector<Check> checks;
    std::vector<std::string> notes;   // measurements, printed before the checks

    // observations
    int key_ui = 0, key_midi = 0, key_song = 0;
    unsigned long fm_before_song = 0, fm_after_song = 0, dac_before = 0, dac_after = 0;
    int tl_before = -1, tl_after = -1, tl_undone = -1, tl_target = 0;
    gems_patch saved_patch{};

    void check(bool ok, const std::string &what) { checks.push_back({ ok, what }); }
};

// Called once per frame after the UI is built.  Plays notes and makes edits
// through the same functions the UI and the MIDI thread use.
void selftest_tick(SelfTest &s, App &a, double dt);
// Prints the measurements; returns the process exit code (0 = all checks passed).
int  selftest_report(SelfTest &s, App &a);
