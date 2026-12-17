// envsmp.h - the edit functions behind the Envelope Editor and the Sample Editor,
// declared here so the self-test (selftest_envsmp.cpp) drives the same code the panels do.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "app.h"

// ---------------------------------------------------------------------------
// Modulators (envelopes).  Units, all confirmed against the driver (docs/FORMATS.md 3.2):
//   * time is in ticks of 1/24 beat; a tick lasts 256000 / (60 * floor(bpm * 436 / 256)) ms,
//     so 20.9 ms at 120 bpm.  Sequences on the effects time base run at 150 bpm.
//   * depth is 1/256 semitone: the initial value is added to the note's pitch at the trigger,
//     each tick of a segment adds its slope, and the tick after the last segment takes the whole
//     modulation off again (the pitch jumps back to the note's own).
namespace envedit {

constexpr int kMaxSegments = 9;         // the driver copies 32 bytes: 2 + 3 * 9 + terminator = 30
constexpr int kMaxLen = 255;            // a length is one byte in the bank
constexpr int kMaxInitial = 24576;      // the manual: eight octaves

int    segments(const gems_envelope &e);                // segments the driver sees (length byte != 0)
int    seg_len(const gems_envelope &e, int i);          // 1-255 ticks (the byte the driver reads)
int    total_ticks(const gems_envelope &e);
double tick_ms(int bpm);                                // music time base
double sfx_tick_ms();                                   // fixed 150 bpm time base
double offset_after(const gems_envelope &e, int ticks); // semitones after that many driver ticks (0 once ended)

struct Point { int tick; double st; };
std::vector<Point> curve(const gems_envelope &e);       // (0, initial), then the end of each segment

int  &selected();                                       // the slot the panel shows
int   first_free(const gems_model *m, int from);        // next unused slot at or after `from`, -1 if none

// Every function below is one undoable edit.  `key` != 0 merges edits made while a control is held.
bool create(App &a, int slot, const char *name);
int  duplicate(App &a, int src);                        // returns the new slot or -1
void remove(App &a, int slot);
void swap_slots(App &a, int i, int j);
void rename(App &a, int slot, const char *name, uint64_t key);
void set_initial(App &a, int slot, int value, uint64_t key);
void set_segment(App &a, int slot, int idx, int len, int slope, uint64_t key);
bool insert_segment(App &a, int slot, int at, int len, int slope);     // false at the segment limit
void split_at(App &a, int slot, int tick);              // a new point inside the curve; the curve is unchanged
void remove_segment(App &a, int slot, int idx);
void move_segment(App &a, int slot, int idx, int delta);
void trim_to_driver(App &a, int slot);

// Auditions the modulator on the keyboard's channel and selected patch.
void audition_press(App &a, int slot);
void audition_release(App &a);
bool audition_held();

}  // namespace envedit

// ---------------------------------------------------------------------------
// Samples.  Confirmed against the driver (docs/FORMATS.md 3.4):
//   * a sample plays at 53267 / rate-code Hz, code 5-10;
//   * the driver loads a sample in 128-byte blocks and the load of the final block stops the DAC,
//     so a plain sample loses its last 129-256 bytes (SHIP's explosion: 203 of 6112) and one of 128
//     bytes or fewer is never heard;
//   * a loop must be 128 bytes or longer, and the section after the loop end is never played.
namespace sampedit {

constexpr int kMaxFile = 65535;         // the file length field is 16 bits
constexpr int kMinLoop = 128;
constexpr int kPad = 256;               // silence that keeps the driver from cutting the tail

double rate_hz(int code);               // 53267 / code, the YM timer's real rate
int    &selected();
int    first_free(const gems_model *m, int from);

// The bytes of the sample the driver gets and what it does with them.
struct Layout {
    long bytes = 0;         // bytes in the bank (halved when packed)
    long played = 0;        // bytes of those the driver sends before it stops (approximate, + up to ~60 more)
    long cut = 0;           // bytes at the end that are never sent
    bool audible = true;    // false for 128 bytes or fewer
    bool loop_ok = true;
    long first = 0;         // descriptor: bytes to the loop end + 1, or the total
    long loop_len = 0;
    long after = 0;         // descriptor: bytes after the loop end (never played)
};
Layout layout(const gems_sample &s);
// The value the DAC receives for file byte `i` (signed adds $80, packed keeps the high nibble), the
// way the compiler and driver treat the sample.
uint8_t dac_value(const gems_sample &s, size_t i);
long total_bank_bytes(const gems_model *m);

// ---- importing ----
struct Source {
    std::vector<float> mono;            // -1..1, all channels averaged
    double rate = 0;                    // sample rate of the file, Hz
    int channels = 1, bits = 8;
    std::string format;                 // "WAV 16-bit stereo 44100 Hz" ...
    std::string name;                   // file name without folder or extension
    long loop_start = -1, loop_end = -1;    // 8SVX one-shot / repeat sections, in source frames
};
struct RawOptions { double rate = 10653; bool is_signed = false; };
bool load_source(const std::string &path, const RawOptions &raw, Source &out, std::string &err);
struct ConvertOptions {
    int rate_code = 5;
    bool normalise = true;
    bool dither = false;
    bool pad = true;                    // append kPad bytes of silence (see Layout)
};
struct Converted {
    std::vector<uint8_t> data;          // unsigned 8-bit mono at rate_hz(rate_code), tail pad included
    long frames = 0;                    // before the pad
    bool truncated = false;             // cut to fit kMaxFile
    int clipped = 0;                    // samples that hit full scale
    double peak = 0;                    // before normalising
    long loop_start = -1, loop_end = -1;
};
Converted convert(const Source &s, const ConvertOptions &o);

// Slot `slot` becomes a new sample (used or not).  Undoable.
bool import_converted(App &a, int slot, const Source &src, const ConvertOptions &o, const char *name);
// The DOS editor's way: the file's bytes unchanged, header and trailer found for WAV/8SVX.
bool import_as_is(App &a, int slot, const std::string &path);
bool export_wav(const gems_sample &s, const std::string &path);

// ---- editing (each one undoable step; `key` merges a drag) ----
void rename(App &a, int slot, const char *name, uint64_t key);
void set_fields(App &a, int slot, const char *label, uint64_t key, const std::function<void(gems_sample &)> &fn);
void duplicate_to(App &a, int src, int dst);
void remove(App &a, int slot);
void swap_slots(App &a, int i, int j);
void pad_end(App &a, int slot);
int  midi_note_for(int slot);           // the key that plays the sample on a digital patch

// Plays the sample whatever patch is selected: puts a digital patch in a free slot of the driver's
// patch bank for the duration and takes it away when stopped.
bool play_press(App &a, int slot);
void play_release(App &a);
bool playing();
void ui_open_import(const std::string &path, int slot);   // self-test: open the import dialog on a file
void ui_close_import();
void play_poll(App &a);                  // every frame: gives the driver its real patch bank back once the sample has ended

}  // namespace sampedit
