// seqedit.h - the sequence editor's model layer: every edit the Sequence Editor
// panel makes (and the sequence self-test repeats) goes through the functions
// here.  They copy a sequence slot out as plain values (SeqData), change the
// copy, check it against the driver's limits, and commit it with app_edit (one
// undo step, merged while a drag continues), which repacks SBANK and hands it
// to the running driver.  The driver side (playhead, live edits while a
// sequence plays, channel mutes) is at the end.
#pragma once
#include "../app.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

// ---- a sequence slot as values -------------------------------------------

struct SeqData {
    char name[GEMS_SEQ_NAME_LEN] = {};
    std::vector<gems_event> ev;
    gems_event end{};
    std::vector<uint8_t> extra;
    std::vector<uint8_t> raw[GEMS_MAX_CHANNELS];
    int raw_channels = 0;
};

SeqData seq_get(const gems_model &m, int slot);
void    seq_put(gems_model &m, int slot, const SeqData &d);     // replaces the slot (frees what it held)
bool    seq_same(const SeqData &x, const SeqData &y);           // same bytes in every field
bool    ev_same(const gems_event &x, const gems_event &y);

// ---- what each opcode is ---------------------------------------------------

enum SeqLane { LANE_TEMPO, LANE_PATCH, LANE_MIX, LANE_FLOW, LANE_COUNT };
extern const char *const kLaneName[LANE_COUNT];

struct OpField { const char *label; int lo, hi; const char *tip; };
struct OpInfo {
    gems_op_kind kind;
    const char *name;       // as the manual calls it
    const char *abbr;       // marker text prefix
    int lane;               // SeqLane, -1 = not on a lane (notes, ignored records)
    int nfields;            // a, b, c in that order
    OpField f[3];
    const char *midi;       // the MIDI form the event list keeps
    const char *help;
};
const OpInfo &op_info(gems_op_kind k);
extern const gems_op_kind kInsertable[];     // every kind a user can insert, notes first
extern const int kNumInsertable;
gems_op     op_default(gems_op_kind k, uint32_t t, int ch);
std::string op_values(const gems_op &op);      // "132 bpm", "mailbox 3 <= 9"
std::string op_marker(const gems_op &op);      // short text for a lane marker
const char *if_relation(int r);                // "=", "<>", ">", ">=", "<", "<="

// ---- pure edits on SeqData ---------------------------------------------------

// Inserts `e` where the compiler wants it among events at the same time: notes
// after everything else at that time, other opcodes before the notes (a program
// change applies to a note at the same time; a loop end comes before a loop
// start).  Returns its index.
size_t seq_place(SeqData &d, const gems_event &e);
// Removes `sel` and puts each back moved by dt sub-beats and dp semitones (notes only),
// in their original order; returns their new indices (same order as `sel`).
std::vector<size_t> seq_moved(SeqData &d, const std::vector<size_t> &sel, int dt, int dp);
void seq_erase(SeqData &d, std::vector<size_t> sel);
uint32_t seq_length(const SeqData &d);         // last event or note end, sub-beats
int  seq_note_patch(const SeqData &d, size_t i); // program in force for event i on its channel (-1 none)

// ---- checks against the driver's limits ----------------------------------------

enum SeqProblemCode {
    E_LOOP_DEPTH = 1, E_LOOP_END, E_CHANNEL, E_GAP, E_PITCH, E_DELAY, E_RAW,
    W_LOOP_OPEN = 100, W_IF, W_GOTO_LABEL, W_GOTO_LOOP, W_IGNORED
};
struct SeqProblem { bool error; int code; int channel; long event; std::string text; };
std::vector<SeqProblem> seq_check(const SeqData &d);
int seq_driver_channels(const SeqData &d);     // channels the bank will hold (0.. first empty)
unsigned seq_used_channels(const SeqData &d);  // bit mask: channels with any event
// The compiled byte code of one channel (what the driver will read).
std::vector<uint8_t> seq_compile(const SeqData &d, int ch);

// ---- committing ------------------------------------------------------------

// Makes `after` slot `slot` as one undo step (merged with the previous step when
// `key` matches during a drag).  Refused, with a.message saying why, if it adds
// an error seq_check finds (deeper loops than the driver has, a loop end with
// no start, an empty channel below a used one, a note out of the chips' range,
// a gap the delay counter cannot hold), or if the sequence bank would pass
// 64 KB.  While a sequence plays, the new bank goes to the driver at once; when
// the edit moves bytes the playing channels have not read yet, playback
// continues, otherwise it restarts from the top (see SeqLive).
bool seq_commit(App &a, int slot, const char *label, uint64_t key, const SeqData &after);
bool seq_commit_many(App &a, const char *label, const std::vector<std::pair<int, SeqData>> &after);
extern std::string g_seq_refusal;              // why the last commit was refused ("" if it was not)

// ---- operations (the panel and the self-test call these) ----------------------

int  seq_first_free(const gems_model &m, int from = 0);
int  seq_new(App &a, int slot, const char *name);         // slot -1: first free; returns slot or -1
bool seq_rename(App &a, int slot, const char *name, uint64_t key);
int  seq_duplicate(App &a, int slot);                     // into the first free slot after it
bool seq_clear_slot(App &a, int slot);
int  seq_refs(const gems_model &m, int slot);             // Start Sequence / Special stop-pause events naming it
bool seq_swap(App &a, int x, int y, bool update_refs);    // renumber: the two slots trade places

long seq_add_note(App &a, int slot, uint32_t t, int ch, int note, int vel, int dur);   // index or -1
long seq_insert_op(App &a, int slot, const gems_op &op);                             // index or -1
long seq_set_event(App &a, int slot, size_t i, const gems_op &op, uint64_t key);     // new index or -1
bool seq_delete(App &a, int slot, const std::vector<size_t> &sel);
// Moves/resizes from `orig` (the sequence as it was when the drag began), so a
// drag is one undo step however many frames it lasts.  `sel` becomes the new indices.
bool seq_drag_move(App &a, int slot, const SeqData &orig, const std::vector<size_t> &orig_sel,
                   std::vector<size_t> &sel, int dt, int dp, uint64_t key);
bool seq_drag_resize(App &a, int slot, const SeqData &orig, const std::vector<size_t> &orig_sel, int ddur, int grid, uint64_t key);
bool seq_transpose(App &a, int slot, std::vector<size_t> &sel, int semitones);
bool seq_quantize(App &a, int slot, std::vector<size_t> &sel, int grid, bool lengths);
bool seq_paste(App &a, int slot, const std::vector<gems_event> &clip, uint32_t at, std::vector<size_t> &sel);
bool seq_reorder(App &a, int slot, size_t &i, int dir);   // swap with the neighbour at the same time
bool seq_remove_channel(App &a, int slot, int ch);        // deletes it and renumbers the ones above down

struct MidiImport { int slot = -1; std::string report; };
// Imports a Standard MIDI File into `slot` (-1: first free).  Returns false with `err`.
bool seq_import_midi(App &a, const std::string &path, int slot, bool compact, MidiImport &out, std::string &err);
bool seq_import_midi_bytes(App &a, const uint8_t *buf, size_t len, const std::string &name, int slot, bool compact, MidiImport &out, std::string &err);
bool seq_export_midi(App &a, int slot, const std::string &path, std::string &err);

// ---- the driver ------------------------------------------------------------

// Where the driver is in a sequence, derived from its channel control blocks
// (gems_seq_state, via the engine's meters): for each channel, the byte it reads
// next is mapped back to an event time by walking the compiled channel, minus
// the sub-beats its timer still has to run.  Loops and gotos show as the
// position inside the loop (the time of the bytes being played).
struct SeqPlayhead {
    bool   active = false;      // some channel of the sequence is running
    double time = 0;            // sub-beats; latency-corrected and smoothed for display
    double raw = 0;             // what the driver says right now (no latency correction)
    bool   chan_on[16] = {};
    double chan_time[16] = {};
    int    loop_left[16] = {};  // innermost loop's remaining passes (0 none, 127 endless)
    double rate = 0;            // sub-beats per second (from the driver's tempo)
};
SeqPlayhead seq_playhead(App &a, int slot, double now_seconds);

// Called once per frame (by the panel): notices bank changes made by undo/redo
// while something plays (restarting when the change moved unread bytes), and
// keeps the channel mutes applied to what the driver plays.
void seq_live_frame(App &a);
// Channels of `slot` whose notes the driver should skip (bit mask; solo is done
// by the caller).  Muting rewrites the bank the driver gets (each note byte of
// those channels becomes the driver's "wait" opcode, same length, same timing),
// never the model, so it can change while playing.
void seq_set_mutes(App &a, int slot, unsigned mask);
// For tests: would the driver, as it is now, survive getting `bank` in place of
// the current one without a restart?
bool seq_layout_safe(const App &a, const std::vector<uint8_t> &old_bank, const std::vector<uint8_t> &new_bank);
// Walks one channel of a sequence bank: the time each byte position runs at.
struct ChanCode {
    size_t start = 0, len = 0;
    std::vector<uint32_t> time_at;     // per byte offset in the channel: time of the token starting there, or UINT32_MAX
    std::vector<uint8_t>  note_at;     // 1 where a note opcode starts
};
bool seq_bank_channel(const std::vector<uint8_t> &bank, int seq, int ch, ChanCode &out);
int  seq_bank_channels(const std::vector<uint8_t> &bank, int seq);
extern unsigned long g_seq_restarts;   // restarts made because an edit moved bytes the driver was reading

// ---- recording ---------------------------------------------------------------
// Notes played on the computer keyboard, the on-screen piano (App::note_down) or
// a MIDI input (the router's held-note bitmaps) while the sequence plays are
// timed against the driver's playhead (latency-corrected, i.e. what the player
// hears) and become notes on one channel when recording stops: one undo step.
// Sampled once per UI frame, so a note shorter than a frame (~16 ms) can be missed.
struct SeqRecorder {
    int state = 0;                  // 0 idle, 1 count-in, 2 recording
    int slot = -1, ch = 0, count_in = 0, bpb = 4, grid = 6, vel = 64;
    bool quant = true;
    double t0 = 0, start = 0, last_t = 0;
    bool was_active = false;
    double held[128] = {};
    bool down[128] = {};
    std::vector<gems_event> notes;  // recorded so far (not yet in the model)
};
extern SeqRecorder g_rec;
double seq_now();                              // seconds, steady: the clock every `now` above is on
int  seq_rec_tempo(const SeqData &d, int fallback);      // the sequence's tempo at time 0
void seq_rec_begin(App &a, int slot, int ch, int count_in_bars, int bpb, bool quant, int grid, int vel, double now);
void seq_rec_frame(App &a, double now);       // every UI frame (the panel calls it)
// Stops (and the playback); commits the notes.  `sel` gets their indices.
bool seq_rec_end(App &a, std::vector<size_t> *sel);
