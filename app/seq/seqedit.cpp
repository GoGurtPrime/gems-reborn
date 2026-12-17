// seqedit.cpp - see seqedit.h.
#define NOMINMAX
#include "seqedit.h"

extern "C" {
#include "../../core/gemssmf.h"
}

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <chrono>
#include <map>

std::string g_seq_refusal;
unsigned long g_seq_restarts = 0;

// ---------------------------------------------------------------------------
// SeqData

SeqData seq_get(const gems_model &m, int slot)
{
    SeqData d;
    const gems_sequence &s = m.seq[slot];
    memcpy(d.name, s.name, sizeof d.name);
    if (s.count) d.ev.assign(s.ev, s.ev + s.count);
    d.end = s.end;
    if (s.extra_len) d.extra.assign(s.extra, s.extra + s.extra_len);
    d.raw_channels = s.raw_channels;
    for (int c = 0; c < GEMS_MAX_CHANNELS; c++)
        if (s.raw_len[c]) d.raw[c].assign(s.raw[c], s.raw[c] + s.raw_len[c]);
    return d;
}

void seq_put(gems_model &m, int slot, const SeqData &d)
{
    gems_sequence &s = m.seq[slot];
    gems_seq_clear(&s);
    memcpy(s.name, d.name, sizeof s.name);
    if (!d.ev.empty()) {
        s.ev = (gems_event *)malloc(d.ev.size() * sizeof(gems_event));
        if (s.ev) {
            memcpy(s.ev, d.ev.data(), d.ev.size() * sizeof(gems_event));
            s.count = s.cap = d.ev.size();
        }
    }
    s.end = d.end;
    if (!d.extra.empty() && (s.extra = (uint8_t *)malloc(d.extra.size()))) {
        memcpy(s.extra, d.extra.data(), d.extra.size());
        s.extra_len = d.extra.size();
    }
    s.raw_channels = d.raw_channels;
    for (int c = 0; c < GEMS_MAX_CHANNELS; c++)
        if (!d.raw[c].empty() && (s.raw[c] = (uint8_t *)malloc(d.raw[c].size()))) {
            memcpy(s.raw[c], d.raw[c].data(), d.raw[c].size());
            s.raw_len[c] = d.raw[c].size();
        }
}

bool ev_same(const gems_event &x, const gems_event &y)
{
    return x.time == y.time && x.channel == y.channel && x.status == y.status && x.d1 == y.d1 && x.d2 == y.d2 && x.dur == y.dur;
}

bool seq_same(const SeqData &x, const SeqData &y)
{
    if (memcmp(x.name, y.name, sizeof x.name) || x.ev.size() != y.ev.size() || !ev_same(x.end, y.end) ||
        x.extra != y.extra || x.raw_channels != y.raw_channels)
        return false;
    for (size_t i = 0; i < x.ev.size(); i++)
        if (!ev_same(x.ev[i], y.ev[i])) return false;
    for (int c = 0; c < GEMS_MAX_CHANNELS; c++)
        if (x.raw[c] != y.raw[c]) return false;
    return true;
}

static gems_sequence view(const SeqData &d)
{
    gems_sequence s;
    memset(&s, 0, sizeof s);
    s.ev = const_cast<gems_event *>(d.ev.data());
    s.count = s.cap = d.ev.size();
    s.end = d.end;
    s.raw_channels = d.raw_channels;
    for (int c = 0; c < GEMS_MAX_CHANNELS; c++) {
        s.raw[c] = const_cast<uint8_t *>(d.raw[c].data());
        s.raw_len[c] = d.raw[c].size();
    }
    return s;
}

std::vector<uint8_t> seq_compile(const SeqData &d, int ch)
{
    gems_sequence s = view(d);
    size_t n = gems_compile_channel(&s, ch, nullptr, 0);
    std::vector<uint8_t> out(n);
    if (n) gems_compile_channel(&s, ch, out.data(), n);
    return out;
}

int seq_driver_channels(const SeqData &d)
{
    gems_sequence s = view(d);
    return gems_seq_channels(&s);
}

unsigned seq_used_channels(const SeqData &d)
{
    unsigned m = 0;
    for (auto &e : d.ev) if (e.channel < 32) m |= 1u << e.channel;
    return m;
}

// ---------------------------------------------------------------------------
// Opcodes

const char *const kLaneName[LANE_COUNT] = { "Tempo", "Patch", "Mix", "Flow" };

static const OpInfo kOps[] = {
    { GEMS_OP_IGNORED, "(ignored)", "?", -1, 0, {}, "any", "A record the compiler skips: a velocity-0 note or a controller GEMS gives no meaning to. Kept as found." },
    { GEMS_OP_NOTE, "Note", "", -1, 2, { { "Pitch", 12, 107, "MIDI note number, 60 = C4. The chips cover C0 (12) to B7 (107)." },
                                         { "Velocity", 1, 127, "Kept in the file; the GEMS driver plays every note at the patch's level." } },
      "note on", "Plays for its length, then the channel waits for the next event." },
    { GEMS_OP_PROGRAM, "Program Change", "P", LANE_PATCH, 1, { { "Patch", 0, 127, "Patch slot the channel plays from now on." } }, "program change",
      "Selects the patch for the following notes on this channel." },
    { GEMS_OP_PITCH_BEND, "Pitch Bend", "B", LANE_MIX, 1, { { "Bend", -1024, 1023, "In 1/256 semitone: -1024..1023 is -4..+4 semitones (the MIDI bend bytes as GEMS compiles them)." } },
      "pitch bend", "Bends the channel's pitch until the next bend." },
    { GEMS_OP_VOLUME, "Volume", "V", LANE_MIX, 1, { { "Volume", 0, 127, "127 loudest. Compiled as channel attenuation 127 - volume (Special code 5)." } }, "controller 7",
      "Channel volume." },
    { GEMS_OP_TEMPO, "Tempo", "T", LANE_TEMPO, 1, { { "BPM", 40, 167, "Beats per minute. GEMS stores bpm - 40 in a 7-bit controller, so 40-167." } }, "controller 16 = bpm - 40",
      "Sets the music tempo for every sequence playing (not effects channels)." },
    { GEMS_OP_MUTE, "Mute", "M", LANE_MIX, 2, { { "Channel", 0, 15, "Channel of this sequence to mute or unmute." }, { "Mute", 0, 1, "1 mute, 0 unmute." } },
      "controller 18", "A muted channel keeps running but plays no notes." },
    { GEMS_OP_PRIORITY, "Priority", "Pr", LANE_MIX, 1, { { "Priority", 0, 127, "0 lowest, 127 highest: who keeps a voice when they run out." } }, "controller 19",
      "Voice allocation priority of the channel." },
    { GEMS_OP_SUSTAIN, "Sustain", "Su", LANE_MIX, 1, { { "On", 0, 1, "1 on, 0 off." } }, "controller 64", "Sustain pedal: notes hold past their length until it is released." },
    { GEMS_OP_ENV_RETRIGGER, "Modulator Trigger", "MT", LANE_PATCH, 1, { { "On", 0, 1, "1: the modulator restarts at each note on; 0: it runs freely." } },
      "controller 68", "Whether the channel's modulator (pitch envelope) restarts with each note." },
    { GEMS_OP_SFX_TEMPO, "SFX Tempo", "SFX", LANE_TEMPO, 0, {}, "controller 70",
      "This channel runs at 150 bpm whatever the music tempo is (for sound effects)." },
    { GEMS_OP_SAMPLE_RATE, "Sample Rate", "SR", LANE_PATCH, 1, { { "Rate", 4, 10, "4 = the sample's own rate; 5 = 10.4 kHz ... 10 = 5.2 kHz." } }, "controller 71",
      "Overrides the playback rate of a digital patch on this channel." },
    { GEMS_OP_LABEL, "Label", "L", LANE_FLOW, 1, { { "Label", 0, 127, "A place a Goto on this channel can jump to." } }, "controller 72", "Marks a jump target." },
    { GEMS_OP_GOTO, "Goto", "G", LANE_FLOW, 1, { { "Label", 0, 127, "The label on this channel to jump to." } }, "controller 73",
      "Jumps to a label at once. Jumping out of a loop leaves the loop stack behind (the manual: unpredictable)." },
    { GEMS_OP_IF, "If", "If", LANE_FLOW, 3, { { "Mailbox", 0, 29, "One of the 30 mailboxes shared with the game." },
                                             { "Relation", 0, 5, "0 =, 1 <>, 2 >, 3 >=, 4 <, 5 <=" },
                                             { "Value", 0, 127, "Compared with the mailbox." } },
      "controller 75 (value in the duration field)", "Runs the next event on this channel only if the test holds. That event must be at the same time and not a Loop, If or Label." },
    { GEMS_OP_STORE, "Store", "St", LANE_FLOW, 2, { { "Mailbox", 0, 29, "One of the 30 mailboxes shared with the game." }, { "Value", 0, 127, "Value stored." } },
      "controller 76 (value in the duration field)", "Puts a value in a mailbox." },
    { GEMS_OP_MODULATOR, "Modulator", "Mod", LANE_PATCH, 1, { { "Modulator", 0, 127, "Modulator (pitch envelope) slot." } }, "controller 80",
      "Selects the channel's modulator." },
    { GEMS_OP_LOOP_START, "Loop Start", "Loop", LANE_FLOW, 1, { { "Count", 1, 127, "Times the loop runs; 127 = endless." } }, "controller 81 = count",
      "Starts a loop. Up to four can be open (nested) on a channel." },
    { GEMS_OP_LOOP_END, "Loop End", "End", LANE_FLOW, 0, {}, "controller 81 = 0", "Jumps back to the matching Loop Start until its count is used up." },
    { GEMS_OP_START_SEQ, "Start Sequence", "Seq", LANE_FLOW, 1, { { "Sequence", 0, 127, "Sequence number to start." } }, "controller 82",
      "Starts another sequence (or this one again)." },
    { GEMS_OP_SPECIAL, "Special", "Sp", LANE_FLOW, 2, { { "Code", 0, 5, "0 stop sequence, 1 pause sequence, 2 resume all, 3 pause music, 4 master attenuation, 5 channel attenuation" },
                                                       { "Value", 0, 127, "Sequence number for 0 and 1, attenuation for 4 and 5." } },
      "controller 84 (value in the duration field)", "The driver's extra functions." },
    { GEMS_OP_END, "End", "", -1, 0, {}, "", "End of the event list." },
};

const OpInfo &op_info(gems_op_kind k)
{
    for (auto &o : kOps) if (o.kind == k) return o;
    return kOps[0];
}

const gems_op_kind kInsertable[] = {
    GEMS_OP_NOTE, GEMS_OP_PROGRAM, GEMS_OP_TEMPO, GEMS_OP_VOLUME, GEMS_OP_PITCH_BEND, GEMS_OP_LOOP_START, GEMS_OP_LOOP_END,
    GEMS_OP_LABEL, GEMS_OP_GOTO, GEMS_OP_IF, GEMS_OP_STORE, GEMS_OP_MODULATOR, GEMS_OP_ENV_RETRIGGER, GEMS_OP_SUSTAIN,
    GEMS_OP_PRIORITY, GEMS_OP_MUTE, GEMS_OP_SAMPLE_RATE, GEMS_OP_SFX_TEMPO, GEMS_OP_START_SEQ, GEMS_OP_SPECIAL };
const int kNumInsertable = (int)(sizeof kInsertable / sizeof kInsertable[0]);

gems_op op_default(gems_op_kind k, uint32_t t, int ch)
{
    gems_op o;
    memset(&o, 0, sizeof o);
    o.kind = k; o.time = t; o.channel = ch;
    switch (k) {
    case GEMS_OP_NOTE: o.a = 60; o.b = 64; o.dur = 6; break;
    case GEMS_OP_VOLUME: o.a = 127; break;
    case GEMS_OP_TEMPO: o.a = 120; break;
    case GEMS_OP_MUTE: o.a = 0; o.b = 1; break;
    case GEMS_OP_PRIORITY: o.a = 64; break;
    case GEMS_OP_SUSTAIN: case GEMS_OP_ENV_RETRIGGER: o.a = 1; break;
    case GEMS_OP_SAMPLE_RATE: o.a = 4; break;
    case GEMS_OP_LOOP_START: o.a = 2; break;
    case GEMS_OP_SPECIAL: o.a = 4; o.b = 0; break;
    default: break;
    }
    return o;
}

const char *if_relation(int r)
{
    static const char *n[] = { "=", "<>", ">", ">=", "<", "<=" };
    return r >= 0 && r < 6 ? n[r] : "?";
}

static const char *special_name(int c)
{
    static const char *n[] = { "stop sequence", "pause sequence", "resume all", "pause music", "master attenuation", "channel attenuation" };
    return c >= 0 && c < 6 ? n[c] : "unknown code";
}

std::string op_values(const gems_op &o)
{
    char b[96];
    switch (o.kind) {
    case GEMS_OP_NOTE: snprintf(b, sizeof b, "%s  vel %d  len %u", note_name(o.a).c_str(), o.b, o.dur); break;
    case GEMS_OP_PROGRAM: snprintf(b, sizeof b, "patch %d", o.a); break;
    case GEMS_OP_PITCH_BEND: snprintf(b, sizeof b, "%+.2f semitones (%d)", o.a / 256.0, o.a); break;
    case GEMS_OP_VOLUME: snprintf(b, sizeof b, "%d", o.a); break;
    case GEMS_OP_TEMPO: snprintf(b, sizeof b, "%d bpm", o.a); break;
    case GEMS_OP_MUTE: snprintf(b, sizeof b, "%s channel %d", o.b ? "mute" : "unmute", o.a); break;
    case GEMS_OP_PRIORITY: snprintf(b, sizeof b, "%d", o.a); break;
    case GEMS_OP_SUSTAIN: snprintf(b, sizeof b, "%s", o.a ? "on" : "off"); break;
    case GEMS_OP_ENV_RETRIGGER: snprintf(b, sizeof b, "%s", o.a ? "retrigger at note on" : "free running"); break;
    case GEMS_OP_SFX_TEMPO: snprintf(b, sizeof b, "150 bpm"); break;
    case GEMS_OP_SAMPLE_RATE: if (o.a == 4) snprintf(b, sizeof b, "sample's own rate"); else snprintf(b, sizeof b, "%.1f kHz (%d)", gems_rate_hz(o.a) / 1000.0, o.a); break;
    case GEMS_OP_LABEL: snprintf(b, sizeof b, "%d", o.a); break;
    case GEMS_OP_GOTO: snprintf(b, sizeof b, "label %d", o.a); break;
    case GEMS_OP_IF: snprintf(b, sizeof b, "mailbox %d %s %d", o.a, if_relation(o.b), o.c); break;
    case GEMS_OP_STORE: snprintf(b, sizeof b, "mailbox %d = %d", o.a, o.b); break;
    case GEMS_OP_MODULATOR: snprintf(b, sizeof b, "%d", o.a); break;
    case GEMS_OP_LOOP_START: if (o.a >= 127) snprintf(b, sizeof b, "endless"); else snprintf(b, sizeof b, "%d times", o.a); break;
    case GEMS_OP_START_SEQ: snprintf(b, sizeof b, "%d", o.a); break;
    case GEMS_OP_SPECIAL: snprintf(b, sizeof b, "%s %d", special_name(o.a), o.b); break;
    default: b[0] = 0; break;
    }
    return b;
}

std::string op_marker(const gems_op &o)
{
    char b[48];
    const OpInfo &i = op_info(o.kind);
    switch (o.kind) {
    case GEMS_OP_TEMPO: snprintf(b, sizeof b, "%d", o.a); break;
    case GEMS_OP_PITCH_BEND: snprintf(b, sizeof b, "B%+.1f", o.a / 256.0); break;
    case GEMS_OP_LOOP_START: if (o.a >= 127) snprintf(b, sizeof b, "Loop inf"); else snprintf(b, sizeof b, "Loop x%d", o.a); break;
    case GEMS_OP_LOOP_END: snprintf(b, sizeof b, "End"); break;
    case GEMS_OP_IF: snprintf(b, sizeof b, "If %d%s%d", o.a, if_relation(o.b), o.c); break;
    case GEMS_OP_STORE: snprintf(b, sizeof b, "St %d=%d", o.a, o.b); break;
    case GEMS_OP_MUTE: snprintf(b, sizeof b, "%s%d", o.b ? "M" : "U", o.a); break;
    case GEMS_OP_SUSTAIN: snprintf(b, sizeof b, "Su%s", o.a ? "+" : "-"); break;
    case GEMS_OP_ENV_RETRIGGER: snprintf(b, sizeof b, "MT%s", o.a ? "+" : "-"); break;
    case GEMS_OP_SFX_TEMPO: snprintf(b, sizeof b, "SFX"); break;
    case GEMS_OP_SPECIAL: snprintf(b, sizeof b, "Sp%d:%d", o.a, o.b); break;
    default: snprintf(b, sizeof b, "%s%d", i.abbr, o.a); break;
    }
    return b;
}

// ---------------------------------------------------------------------------
// Pure edits

static gems_op_kind kind_of(const gems_event &e)
{
    gems_op o;
    gems_event_decode(&e, &o);
    return o.kind;
}

size_t seq_place(SeqData &d, const gems_event &e)
{
    size_t i = std::lower_bound(d.ev.begin(), d.ev.end(), e.time, [](const gems_event &x, uint32_t t) { return x.time < t; }) - d.ev.begin();
    bool note = e.status == 0x90;
    bool loop_end = kind_of(e) == GEMS_OP_LOOP_END;
    while (i < d.ev.size() && d.ev[i].time == e.time) {
        const gems_event &x = d.ev[i];
        if (!note) {
            if (x.status == 0x90) break;
            if (loop_end && x.channel == e.channel && kind_of(x) == GEMS_OP_LOOP_START) break;
        }
        i++;
    }
    d.ev.insert(d.ev.begin() + (ptrdiff_t)i, e);
    return i;
}

// Takes the events at `sel` out and puts `repl` (one per sel, same order) in their places by time.
static std::vector<size_t> replace_events(SeqData &d, const std::vector<size_t> &sel, const std::vector<gems_event> &repl)
{
    std::vector<size_t> order(sel.size());
    for (size_t k = 0; k < sel.size(); k++) order[k] = k;
    std::sort(order.begin(), order.end(), [&](size_t x, size_t y) { return sel[x] < sel[y]; });
    std::vector<size_t> desc(sel);
    std::sort(desc.begin(), desc.end());
    desc.erase(std::unique(desc.begin(), desc.end()), desc.end());
    for (size_t k = desc.size(); k-- > 0;)
        if (desc[k] < d.ev.size()) d.ev.erase(d.ev.begin() + (ptrdiff_t)desc[k]);
    std::vector<size_t> out(sel.size(), 0);
    std::vector<size_t> placed;
    for (size_t k : order) {
        size_t at = seq_place(d, repl[k]);
        for (size_t p = 0; p < placed.size(); p++)
            if (out[placed[p]] >= at) out[placed[p]]++;
        out[k] = at;
        placed.push_back(k);
    }
    return out;
}

std::vector<size_t> seq_moved(SeqData &d, const std::vector<size_t> &sel, int dt, int dp)
{
    std::vector<gems_event> repl;
    for (size_t i : sel) {
        gems_event e = d.ev[i];
        long t = (long)e.time + dt;
        e.time = (uint32_t)std::max(0L, t);
        if (e.status == 0x90) e.d1 = (uint8_t)std::clamp((int)e.d1 + dp, 12, 107);
        repl.push_back(e);
    }
    return replace_events(d, sel, repl);
}

void seq_erase(SeqData &d, std::vector<size_t> sel)
{
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());
    for (size_t k = sel.size(); k-- > 0;)
        if (sel[k] < d.ev.size()) d.ev.erase(d.ev.begin() + (ptrdiff_t)sel[k]);
}

uint32_t seq_length(const SeqData &d)
{
    uint32_t n = 0;
    for (auto &e : d.ev) {
        uint32_t end = e.time + (e.status == 0x90 && e.d2 ? e.dur : 0);
        n = std::max(n, end);
    }
    return n;
}

int seq_note_patch(const SeqData &d, size_t i)
{
    if (i >= d.ev.size()) return -1;
    int ch = d.ev[i].channel;
    for (size_t j = i + 1; j-- > 0;)
        if (d.ev[j].channel == ch && d.ev[j].status == 0xC0) return d.ev[j].d1;
    return -1;
}

// ---------------------------------------------------------------------------
// Checks

static bool compiled_ev(const gems_event &e)
{
    static const uint8_t ccs[] = { 7, 16, 18, 19, 64, 68, 70, 71, 72, 73, 75, 76, 80, 81, 82, 83, 84 };
    switch (e.status) {
    case 0x90: return e.d2 != 0;
    case 0xC0: case 0xE0: return true;
    case 0xB0: for (uint8_t c : ccs) if (c == e.d1) return true; return false;
    default: return false;
    }
}

std::vector<SeqProblem> seq_check(const SeqData &d)
{
    std::vector<SeqProblem> p;
    char b[256];
    if (d.raw_channels) {
        p.push_back({ true, E_RAW, -1, -1, "Held as driver bytes that could not be turned back into events (opened from exported banks): it plays and can be renamed, copied or cleared, not edited." });
        return p;
    }
    bool has[256] = {};
    int ignored = 0;
    for (size_t i = 0; i < d.ev.size(); i++) {
        const gems_event &e = d.ev[i];
        if (!compiled_ev(e)) { ignored++; continue; }
        has[e.channel] = true;
        if (e.channel >= GEMS_MAX_CHANNELS) {
            snprintf(b, sizeof b, "Event %d is on channel %d: a sequence has channels 0-15.", (int)i, e.channel);
            p.push_back({ true, E_CHANNEL, e.channel, (long)i, b });
        }
    }
    int nch = seq_driver_channels(d);
    for (int c = nch; c < 256; c++)
        if (has[c] && c < GEMS_MAX_CHANNELS) {
            snprintf(b, sizeof b, "Channel %d is not in the bank: channel %d is empty and the driver stops at the first empty channel.", c, nch);
            p.push_back({ true, E_GAP, c, -1, b });
        }
    for (int c = 0; c < GEMS_MAX_CHANNELS; c++) {
        if (!has[c]) continue;
        std::vector<size_t> loops, idx;
        std::vector<int> labels(128, 0);
        for (size_t i = 0; i < d.ev.size(); i++)
            if (d.ev[i].channel == c && compiled_ev(d.ev[i])) idx.push_back(i);
        for (size_t i : idx) {
            gems_op o;
            gems_event_decode(&d.ev[i], &o);
            if (o.kind == GEMS_OP_LABEL) labels[o.a & 127] = 1;
        }
        uint32_t maxend = 0;
        for (size_t k = 0; k < idx.size(); k++) {
            size_t i = idx[k];
            const gems_event &e = d.ev[i];
            gems_op o;
            gems_event_decode(&e, &o);
            switch (o.kind) {
            case GEMS_OP_NOTE:
                if (e.d1 < 12 || e.d1 > 107) {
                    snprintf(b, sizeof b, "Channel %d: note %d at %u is outside C0-B7 (12-107); the compiler would play it as B7.", c, e.d1, e.time);
                    p.push_back({ true, E_PITCH, c, (long)i, b });
                }
                maxend = std::max(maxend, e.time + e.dur);
                break;
            case GEMS_OP_LOOP_START:
                loops.push_back(i);
                if (loops.size() > 4) {
                    snprintf(b, sizeof b, "Channel %d: loop at %u is nested %d deep; the driver keeps 4 loops per channel (a fifth overwrites the channel's priority).", c, e.time, (int)loops.size());
                    p.push_back({ true, E_LOOP_DEPTH, c, (long)i, b });
                }
                break;
            case GEMS_OP_LOOP_END:
                if (loops.empty()) {
                    snprintf(b, sizeof b, "Channel %d: Loop End at %u has no Loop Start; the driver would search past its loop stack.", c, e.time);
                    p.push_back({ true, E_LOOP_END, c, (long)i, b });
                } else loops.pop_back();
                break;
            case GEMS_OP_GOTO:
                if (!labels[o.a & 127]) {
                    snprintf(b, sizeof b, "Channel %d: Goto at %u names label %d, which this channel does not have (the goto does nothing).", c, e.time, o.a);
                    p.push_back({ false, W_GOTO_LABEL, c, (long)i, b });
                }
                if (!loops.empty()) {
                    snprintf(b, sizeof b, "Channel %d: Goto at %u is inside a loop; jumping out leaves the loop stack behind (the manual: unpredictable).", c, e.time);
                    p.push_back({ false, W_GOTO_LOOP, c, (long)i, b });
                }
                break;
            case GEMS_OP_IF: {
                bool ok = k + 1 < idx.size();
                if (ok) {
                    gems_op n;
                    gems_event_decode(&d.ev[idx[k + 1]], &n);
                    ok = d.ev[idx[k + 1]].time == e.time && n.kind != GEMS_OP_IF && n.kind != GEMS_OP_LOOP_START &&
                         n.kind != GEMS_OP_LOOP_END && n.kind != GEMS_OP_LABEL;
                }
                if (!ok) {
                    snprintf(b, sizeof b, "Channel %d: If at %u is not followed by an event at the same time it can guard (not a Loop, If or Label): it does nothing.", c, e.time);
                    p.push_back({ false, W_IF, c, (long)i, b });
                }
                break;
            }
            default: break;
            }
            uint32_t next = k + 1 < idx.size() ? d.ev[idx[k + 1]].time : std::max(maxend, e.time);
            if (next - e.time > 0xFFFF) {
                snprintf(b, sizeof b, "Channel %d: %u sub-beats pass after the event at %u; the driver's delay counter holds 65535.", c, next - e.time, e.time);
                p.push_back({ true, E_DELAY, c, (long)i, b });
            }
        }
        for (size_t i : loops) {
            snprintf(b, sizeof b, "Channel %d: Loop Start at %u has no Loop End (it never repeats).", c, d.ev[i].time);
            p.push_back({ false, W_LOOP_OPEN, c, (long)i, b });
        }
    }
    if (ignored) {
        snprintf(b, sizeof b, "%d record%s the compiler skips (velocity-0 notes or controllers with no GEMS meaning); kept as found.", ignored, ignored == 1 ? "" : "s");
        p.push_back({ false, W_IGNORED, -1, -1, b });
    }
    return p;
}

// ---------------------------------------------------------------------------
// The driver's sequence bank

static size_t w16(const std::vector<uint8_t> &b, size_t at) { return at + 1 < b.size() ? (size_t)(b[at] | (b[at + 1] << 8)) : (size_t)-1; }

int seq_bank_channels(const std::vector<uint8_t> &bank, int seq)
{
    size_t w0 = w16(bank, 0);
    if (w0 == (size_t)-1 || seq < 0 || (size_t)seq >= w0 / 2) return 0;
    size_t desc = w16(bank, 2 * (size_t)seq);
    return desc < bank.size() ? bank[desc] : 0;
}

bool seq_bank_channel(const std::vector<uint8_t> &bank, int seq, int ch, ChanCode &c)
{
    c = ChanCode();
    if (ch < 0 || ch >= seq_bank_channels(bank, seq)) return false;
    size_t desc = w16(bank, 2 * (size_t)seq);
    size_t start = w16(bank, desc + 1 + 2 * (size_t)ch);
    if (start == (size_t)-1 || start >= bank.size()) return false;
    const uint8_t *p = bank.data() + start;
    size_t avail = bank.size() - start, i = 0;
    uint32_t t = 0, del = 0;
    c.start = start;
    c.time_at.assign(avail + 1, UINT32_MAX);
    c.note_at.assign(avail + 1, 0);
    while (i < avail) {
        uint8_t b = p[i];
        c.time_at[i] = t;
        if (b >= 0x80) {                                   // a run of duration ($80) or delay ($C0) bytes
            uint8_t cls = b & 0xC0;
            unsigned v = 0;
            while (i < avail && (p[i] & 0xC0) == cls) { v = (v << 6) | (p[i] & 63); i++; }
            if (cls == 0xC0) del = v & 0xFFFF;
            continue;
        }
        if (b < 0x60) { c.note_at[i] = 1; i++; t += del; continue; }
        switch (b) {
        case 0x60: c.len = i + 1; c.time_at.resize(c.len + 1); c.note_at.resize(c.len + 1); c.time_at[c.len] = t; return true;
        case 0x61: case 0x62: case 0x66: case 0x67: case 0x68: case 0x69: case 0x6A: case 0x6B: case 0x6E: i += 2; t += del; break;
        case 0x63: case 0x6D: i += 1; t += del; break;
        case 0x64: i += 2; break;                          // loop start: no wait
        case 0x65: i += 1; break;                          // loop end
        case 0x6C: case 0x70: case 0x72: i += 3; t += del; break;
        case 0x6F: i += 3; break;                          // goto
        case 0x71: i += 5; break;                          // if: the guarded opcode follows
        default: i += 1; break;                            // unknown: the driver reads the next command
        }
    }
    c.len = avail;
    return false;
}

static std::vector<uint8_t> with_mutes(std::vector<uint8_t> bank, int seq, unsigned mask)
{
    if (seq < 0 || !mask) return bank;
    for (int ch = 0; ch < 16; ch++) {
        if (!(mask & (1u << ch))) continue;
        ChanCode c;
        if (!seq_bank_channel(bank, seq, ch, c)) continue;
        for (size_t i = 0; i < c.len; i++)
            if (c.note_at[i]) bank[c.start + i] = 0x63;    // "wait the current delay", as a note does
    }
    return bank;
}

bool seq_layout_safe(const App &a, const std::vector<uint8_t> &old_bank, const std::vector<uint8_t> &new_bank)
{
    for (int i = 0; i < 16; i++) {
        const gems_seq_chan &c = a.meters.seq[i];
        if (!c.in_use) continue;
        ChanCode o, n;
        bool ho = seq_bank_channel(old_bank, c.seq, c.vchan, o), hn = seq_bank_channel(new_bank, c.seq, c.vchan, n);
        if (!ho || !hn || o.start != n.start || c.offset < 0) return false;
        // what it has read or buffered, plus a margin for the meter snapshot's age
        long upto = std::max(c.offset, c.tag >= 0 ? c.tag + 16 : c.offset) + 64 - (long)o.start;
        size_t lim = (size_t)std::max(0L, upto);
        size_t k = std::min({ lim, o.len, n.len });
        if (memcmp(old_bank.data() + o.start, new_bank.data() + n.start, k)) return false;
        if (k < lim && o.len != n.len) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Live: what the driver has, mutes

namespace {
struct SeqLive {
    const gems_model *model = nullptr;
    std::vector<uint8_t> real;      // the model's own bank (what app_push_banks last sent)
    std::vector<uint8_t> seen;      // what the driver has now (real, or real with mutes)
    int mute_slot = -1;
    unsigned mute_mask = 0;
};
SeqLive g_live;

bool any_in_use(const App &a)
{
    for (auto &c : a.meters.seq) if (c.in_use) return true;
    return false;
}

void restart(App &a)
{
    int replay = a.playing_seq;
    engine_stop_all(a.eng);
    a.playing_seq = -1;
    a.paused = false;
    g_seq_restarts++;
    if (replay >= 0) app_play_seq(a, replay);
}

// After the real bank was pushed: put the mutes back on it.
void reapply(App &a)
{
    g_live.real = a.pushed[2];
    std::vector<uint8_t> want = with_mutes(g_live.real, g_live.mute_slot, g_live.mute_mask);
    if (want != a.pushed[2] && a.eng) {
        engine_set_bank(a.eng, GEMS_BANK_SEQUENCES, want.data(), want.size());
        a.pushed[2] = want;
    }
    g_live.seen = a.pushed[2];
}
}  // namespace

void seq_live_frame(App &a)
{
    gems_model *m = app_model(a);
    if (m != g_live.model) {                   // another project: forget everything
        g_live = SeqLive();
        g_live.model = m;
        g_live.real = g_live.seen = a.pushed[2];
        return;
    }
    if (!m || !a.eng) return;
    if (a.pushed[2] != g_live.seen) {          // undo/redo (or anything else) pushed a new bank
        std::vector<uint8_t> next = with_mutes(a.pushed[2], g_live.mute_slot, g_live.mute_mask);
        bool unsafe = any_in_use(a) && !seq_layout_safe(a, g_live.seen, next);
        reapply(a);
        if (unsafe) restart(a);
    }
}

void seq_set_mutes(App &a, int slot, unsigned mask)
{
    if (!app_model(a) || !a.eng) return;
    if (slot == g_live.mute_slot && mask == g_live.mute_mask) return;
    if (g_live.model != app_model(a)) seq_live_frame(a);
    if (g_live.real.empty() || a.pushed[2] != g_live.seen) g_live.real = a.pushed[2];
    g_live.mute_slot = mask ? slot : -1;
    g_live.mute_mask = mask;
    std::vector<uint8_t> want = with_mutes(g_live.real, g_live.mute_slot, mask);
    if (want != a.pushed[2]) {
        engine_set_bank(a.eng, GEMS_BANK_SEQUENCES, want.data(), want.size());
        a.pushed[2] = want;
    }
    g_live.seen = a.pushed[2];
}

// ---------------------------------------------------------------------------
// Committing

static bool refuse(App &a, const std::string &why)
{
    g_seq_refusal = why;
    a.message = why;
    return false;
}

static bool commit_impl(App &a, const char *label, uint64_t key, const std::vector<std::pair<int, SeqData>> &after)
{
    gems_model *m = app_model(a);
    g_seq_refusal.clear();
    if (!m) return false;
    std::vector<std::pair<int, SeqData>> before;
    bool changed = false;
    for (auto &pr : after) {
        int slot = pr.first;
        if (slot < 0 || slot >= GEMS_SLOTS) return refuse(a, "no such sequence slot");
        SeqData b = seq_get(*m, slot);
        const SeqData &n = pr.second;
        if (b.raw_channels && n.raw_channels) {
            bool same_events = b.ev.size() == n.ev.size();
            for (size_t i = 0; same_events && i < b.ev.size(); i++) same_events = ev_same(b.ev[i], n.ev[i]);
            if (!same_events)
                return refuse(a, "Sequence " + std::to_string(slot) + " is held as driver bytes (opened from exported banks that do not decompile); it cannot be edited.");
        }
        if (!seq_same(b, n)) changed = true;
        // a limit the edit would break: refuse it (problems already there do not block other edits)
        std::map<std::pair<int, int>, int> had;
        for (auto &q : seq_check(b)) if (q.error) had[{ q.code, q.channel }]++;
        for (auto &q : seq_check(n))
            if (q.error && had[{ q.code, q.channel }]-- <= 0) return refuse(a, "Not done: " + q.text);
        before.push_back({ slot, std::move(b) });
    }
    if (!changed) return true;

    // what the bank will be: size limit, and whether the driver can take it while playing
    for (auto &pr : after) seq_put(*m, pr.first, pr.second);
    gems_packed p;
    int r = gems_pack(m, nullptr, &p);
    for (size_t k = before.size(); k-- > 0;) seq_put(*m, before[k].first, before[k].second);
    if (r < 0) return refuse(a, "out of memory");
    std::vector<uint8_t> nb(p.sequences, p.sequences + p.sequences_len);
    gems_packed_free(&p);
    if (r == 1)
        return refuse(a, "Not done: the sequence bank would pass 64 KB, and its 16-bit offsets would wrap (as they did in GEMS).");

    bool unsafe = false;
    if (a.eng) {
        if (g_live.model != m) seq_live_frame(a);
        std::vector<uint8_t> next = with_mutes(nb, g_live.mute_slot, g_live.mute_mask);
        unsafe = any_in_use(a) && !seq_layout_safe(a, a.pushed[2], next);
        if (unsafe) engine_stop_all(a.eng);          // before the bank changes under the playing channels
    }
    app_edit(a, label, BANK_SEQUENCES, key,
             [after](gems_model &g) { for (auto &pr : after) seq_put(g, pr.first, pr.second); },
             [before](gems_model &g) { for (size_t k = before.size(); k-- > 0;) seq_put(g, before[k].first, before[k].second); });
    if (a.eng) {
        reapply(a);
        if (unsafe) {
            int replay = a.playing_seq;
            a.playing_seq = -1;
            a.paused = false;
            g_seq_restarts++;
            if (replay >= 0) app_play_seq(a, replay);
        }
    }
    return true;
}

bool seq_commit(App &a, int slot, const char *label, uint64_t key, const SeqData &after)
{
    return commit_impl(a, label, key, { { slot, after } });
}

bool seq_commit_many(App &a, const char *label, const std::vector<std::pair<int, SeqData>> &after)
{
    return commit_impl(a, label, 0, after);
}

// ---------------------------------------------------------------------------
// Operations

int seq_first_free(const gems_model &m, int from)
{
    for (int k = 0; k < GEMS_SLOTS; k++) {
        int i = (from + k) % GEMS_SLOTS;
        if (!gems_seq_used(&m, i)) return i;
    }
    return -1;
}

static bool name_ok(const char *n) { return strncmp(n, "<Unused #", 9) != 0; }

int seq_new(App &a, int slot, const char *name)
{
    gems_model *m = app_model(a);
    if (!m) return -1;
    if (slot < 0) slot = seq_first_free(*m);
    if (slot < 0) { refuse(a, "All 128 sequence slots are in use."); return -1; }
    if (gems_seq_used(m, slot)) { refuse(a, "Sequence slot " + std::to_string(slot) + " is in use."); return -1; }
    SeqData d;
    gems_set_name(d.name, sizeof d.name, name && *name && name_ok(name) ? name : "New sequence");
    return seq_commit(a, slot, "new sequence", 0, d) ? slot : -1;
}

bool seq_rename(App &a, int slot, const char *name, uint64_t key)
{
    gems_model *m = app_model(a);
    if (!m || !gems_seq_used(m, slot)) return false;
    if (!name_ok(name)) return refuse(a, "A name starting \"<Unused #\" would mark the slot unused.");
    SeqData d = seq_get(*m, slot);
    gems_set_name(d.name, sizeof d.name, *name ? name : "Untitled");
    return seq_commit(a, slot, "rename sequence", key, d);
}

int seq_duplicate(App &a, int slot)
{
    gems_model *m = app_model(a);
    if (!m || !gems_seq_used(m, slot)) return -1;
    int to = seq_first_free(*m, slot + 1);
    if (to < 0) { refuse(a, "All 128 sequence slots are in use."); return -1; }
    SeqData d = seq_get(*m, slot);
    std::string n(d.name, strnlen(d.name, sizeof d.name));
    n = n.substr(0, GEMS_SEQ_NAME_LEN - 6) + " copy";
    gems_set_name(d.name, sizeof d.name, n.c_str());
    return seq_commit(a, to, "duplicate sequence", 0, d) ? to : -1;
}

static SeqData unused(int slot)
{
    SeqData d;
    char b[32];
    snprintf(b, sizeof b, "<Unused #%d>", slot);
    gems_set_name(d.name, sizeof d.name, b);
    return d;
}

bool seq_clear_slot(App &a, int slot)
{
    gems_model *m = app_model(a);
    if (!m || !gems_seq_used(m, slot)) return false;
    return seq_commit(a, slot, "clear sequence", 0, unused(slot));
}

static bool refers(const gems_op &o, int slot)
{
    return (o.kind == GEMS_OP_START_SEQ && o.a == slot) || (o.kind == GEMS_OP_SPECIAL && (o.a == 0 || o.a == 1) && o.b == slot);
}

int seq_refs(const gems_model &m, int slot)
{
    int n = 0;
    for (int i = 0; i < GEMS_SLOTS; i++)
        for (size_t k = 0; k < m.seq[i].count; k++) {
            gems_op o;
            gems_event_decode(&m.seq[i].ev[k], &o);
            n += refers(o, slot);
        }
    return n;
}

bool seq_swap(App &a, int x, int y, bool update_refs)
{
    gems_model *m = app_model(a);
    if (!m || x == y || x < 0 || y < 0 || x >= GEMS_SLOTS || y >= GEMS_SLOTS) return false;
    std::map<int, SeqData> out;
    SeqData dx = seq_get(*m, x), dy = seq_get(*m, y);
    if (!gems_seq_used(m, x)) dx = unused(y);
    if (!gems_seq_used(m, y)) dy = unused(x);
    out[x] = dy;
    out[y] = dx;
    if (update_refs) {
        for (int i = 0; i < GEMS_SLOTS; i++) {
            SeqData d = out.count(i) ? out[i] : seq_get(*m, i);
            bool ch = false;
            for (auto &e : d.ev) {
                gems_op o;
                gems_event_decode(&e, &o);
                int *ref = o.kind == GEMS_OP_START_SEQ ? &o.a : (o.kind == GEMS_OP_SPECIAL && (o.a == 0 || o.a == 1)) ? &o.b : nullptr;
                if (!ref || (*ref != x && *ref != y)) continue;
                *ref = *ref == x ? y : x;
                gems_event ne;
                if (gems_event_encode(&o, &ne)) { e = ne; ch = true; }
            }
            if (ch) out[i] = d;
        }
    }
    std::vector<std::pair<int, SeqData>> v(out.begin(), out.end());
    return seq_commit_many(a, "renumber sequence", v);
}

static bool encode(App &a, const gems_op &op, gems_event &e)
{
    const OpInfo &oi = op_info(op.kind);
    const int vals[3] = { op.a, op.b, op.c };
    for (int f = 0; f < oi.nfields && f < 3; f++)
        if (vals[f] < oi.f[f].lo || vals[f] > oi.f[f].hi) {
            char b[200];
            snprintf(b, sizeof b, "Not done: %s %s must be %d-%d (was %d).", oi.name, oi.f[f].label, oi.f[f].lo, oi.f[f].hi, vals[f]);
            return refuse(a, b);
        }
    if (op.dur > 65535) return refuse(a, "Not done: a duration is at most 65535 sub-beats.");
    if (!gems_event_encode(&op, &e)) return refuse(a, std::string("Not done: a value of the ") + op_info(op.kind).name + " is out of range.");
    return true;
}

long seq_add_note(App &a, int slot, uint32_t t, int ch, int note, int vel, int dur)
{
    gems_op op = op_default(GEMS_OP_NOTE, t, ch);
    op.a = note; op.b = vel; op.dur = (unsigned)std::max(0, dur);
    return seq_insert_op(a, slot, op);
}

long seq_insert_op(App &a, int slot, const gems_op &op)
{
    gems_model *m = app_model(a);
    if (!m || !gems_seq_used(m, slot)) return -1;
    gems_event e;
    if (!encode(a, op, e)) return -1;
    SeqData d = seq_get(*m, slot);
    size_t at = seq_place(d, e);
    std::string label = std::string("insert ") + op_info(op.kind).name;
    return seq_commit(a, slot, label.c_str(), 0, d) ? (long)at : -1;
}

long seq_set_event(App &a, int slot, size_t i, const gems_op &op, uint64_t key)
{
    gems_model *m = app_model(a);
    if (!m || i >= m->seq[slot].count) return -1;
    gems_event e;
    if (!encode(a, op, e)) return -1;
    SeqData d = seq_get(*m, slot);
    size_t at = i;
    if (e.time == d.ev[i].time) d.ev[i] = e;
    else at = replace_events(d, { i }, { e })[0];
    std::string label = std::string("edit ") + op_info(op.kind).name;
    return seq_commit(a, slot, label.c_str(), key, d) ? (long)at : -1;
}

bool seq_delete(App &a, int slot, const std::vector<size_t> &sel)
{
    gems_model *m = app_model(a);
    if (!m || sel.empty()) return false;
    SeqData d = seq_get(*m, slot);
    seq_erase(d, sel);
    return seq_commit(a, slot, sel.size() == 1 ? "delete event" : "delete events", 0, d);
}

bool seq_drag_move(App &a, int slot, const SeqData &orig, const std::vector<size_t> &orig_sel, std::vector<size_t> &sel, int dt, int dp, uint64_t key)
{
    SeqData d = orig;
    long tmin = LONG_MAX;
    int pmin = 127, pmax = 0;
    for (size_t i : orig_sel) {
        if (i >= d.ev.size()) return false;
        tmin = std::min(tmin, (long)d.ev[i].time);
        if (d.ev[i].status == 0x90) { pmin = std::min(pmin, (int)d.ev[i].d1); pmax = std::max(pmax, (int)d.ev[i].d1); }
    }
    if (orig_sel.empty()) return false;
    dt = (int)std::max((long)dt, -tmin);
    if (pmin <= pmax) dp = std::clamp(dp, 12 - pmin, 107 - pmax);
    std::vector<size_t> ns = seq_moved(d, orig_sel, dt, dp);
    if (!seq_commit(a, slot, "move", key, d)) return false;
    sel = ns;
    return true;
}

bool seq_drag_resize(App &a, int slot, const SeqData &orig, const std::vector<size_t> &orig_sel, int ddur, int grid, uint64_t key)
{
    SeqData d = orig;
    for (size_t i : orig_sel) {
        if (i >= d.ev.size() || d.ev[i].status != 0x90) continue;
        long n = (long)d.ev[i].dur + ddur;
        if (grid > 1) n = std::max(n, (long)grid / 2);
        d.ev[i].dur = (uint16_t)std::clamp(n, 1L, 65535L);
    }
    return seq_commit(a, slot, "resize", key, d);
}

bool seq_transpose(App &a, int slot, std::vector<size_t> &sel, int semis)
{
    gems_model *m = app_model(a);
    if (!m) return false;
    SeqData d = seq_get(*m, slot);
    int pmin = 127, pmax = 0;
    for (size_t i : sel) if (i < d.ev.size() && d.ev[i].status == 0x90) { pmin = std::min(pmin, (int)d.ev[i].d1); pmax = std::max(pmax, (int)d.ev[i].d1); }
    if (pmin > pmax) return false;
    semis = std::clamp(semis, 12 - pmin, 107 - pmax);
    if (!semis) return refuse(a, "Not done: the notes are already at the edge of C0-B7.");
    for (size_t i : sel) if (i < d.ev.size() && d.ev[i].status == 0x90) d.ev[i].d1 = (uint8_t)(d.ev[i].d1 + semis);
    return seq_commit(a, slot, "transpose", 0, d);
}

bool seq_quantize(App &a, int slot, std::vector<size_t> &sel, int grid, bool lengths)
{
    gems_model *m = app_model(a);
    if (!m || grid < 1) return false;
    SeqData d = seq_get(*m, slot);
    std::vector<gems_event> repl;
    std::vector<size_t> ok;
    for (size_t i : sel) {
        if (i >= d.ev.size()) continue;
        gems_event e = d.ev[i];
        e.time = (uint32_t)(((uint64_t)e.time + grid / 2) / grid * grid);
        if (lengths && e.status == 0x90) e.dur = (uint16_t)std::clamp((long)((e.dur + grid / 2) / grid * grid), (long)grid, 65535L);
        repl.push_back(e);
        ok.push_back(i);
    }
    std::vector<size_t> ns = replace_events(d, ok, repl);
    if (!seq_commit(a, slot, "quantize", 0, d)) return false;
    sel = ns;
    return true;
}

bool seq_paste(App &a, int slot, const std::vector<gems_event> &clip, uint32_t at, std::vector<size_t> &sel)
{
    gems_model *m = app_model(a);
    if (!m || clip.empty() || !gems_seq_used(m, slot)) return false;
    SeqData d = seq_get(*m, slot);
    uint32_t t0 = UINT32_MAX;
    for (auto &e : clip) t0 = std::min(t0, e.time);
    std::vector<size_t> ns;
    for (auto e : clip) {
        e.time = e.time - t0 + at;
        size_t i = seq_place(d, e);
        for (auto &x : ns) if (x >= i) x++;
        ns.push_back(i);
    }
    if (!seq_commit(a, slot, "paste", 0, d)) return false;
    sel = ns;
    return true;
}

bool seq_reorder(App &a, int slot, size_t &i, int dir)
{
    gems_model *m = app_model(a);
    if (!m || i >= m->seq[slot].count) return false;
    SeqData d = seq_get(*m, slot);
    long j = (long)i + dir;
    if (j < 0 || (size_t)j >= d.ev.size()) return false;
    if (d.ev[(size_t)j].time != d.ev[i].time) return refuse(a, "Events are kept in time order; only events at the same time can trade places.");
    std::swap(d.ev[i], d.ev[(size_t)j]);
    if (!seq_commit(a, slot, "reorder", 0, d)) return false;
    i = (size_t)j;
    return true;
}

bool seq_remove_channel(App &a, int slot, int ch)
{
    gems_model *m = app_model(a);
    if (!m) return false;
    SeqData d = seq_get(*m, slot);
    std::vector<gems_event> out;
    for (auto e : d.ev) {
        if (e.channel == ch) continue;
        gems_op o;
        gems_event_decode(&e, &o);
        if (o.kind == GEMS_OP_MUTE && o.a == ch) continue;
        if (o.kind == GEMS_OP_MUTE && o.a > ch) { o.a--; gems_event ne; if (gems_event_encode(&o, &ne)) e = ne; }
        if (e.channel > ch) e.channel--;
        out.push_back(e);
    }
    d.ev = out;
    return seq_commit(a, slot, "remove channel", 0, d);
}

// ---------------------------------------------------------------------------
// MIDI files

bool seq_import_midi_bytes(App &a, const uint8_t *buf, size_t len, const std::string &name, int slot, bool compact, MidiImport &out, std::string &err)
{
    gems_model *m = app_model(a);
    if (!m) { err = "no project open"; return false; }
    if (slot < 0) slot = seq_first_free(*m);
    if (slot < 0) { err = "All 128 sequence slots are in use."; return false; }
    if (gems_seq_used(m, slot)) { err = "Sequence slot " + std::to_string(slot) + " is in use."; return false; }
    gems_sequence s;
    memset(&s, 0, sizeof s);
    gems_smf_info info;
    int r = gems_smf_import(buf, len, compact ? GEMS_SMF_COMPACT : 0, &s, &info);
    if (r != GEMS_SMF_OK) { gems_seq_clear(&s); err = gems_smf_error(r); return false; }
    SeqData d;
    if (s.count) d.ev.assign(s.ev, s.ev + s.count);
    d.end = s.end;
    gems_seq_clear(&s);
    // notes outside the chips' range move by octaves into it
    int moved = 0;
    for (auto &e : d.ev)
        if (e.status == 0x90 && e.d2 && (e.d1 < 12 || e.d1 > 107)) {
            int n = e.d1;
            while (n < 12) n += 12;
            while (n > 107) n -= 12;
            e.d1 = (uint8_t)n;
            moved++;
        }
    std::string nm = name.substr(0, GEMS_SEQ_NAME_LEN - 1);
    if (nm.empty() || !name_ok(nm.c_str())) nm = "Imported";
    gems_set_name(d.name, sizeof d.name, nm.c_str());
    if (!seq_commit(a, slot, "import MIDI file", 0, d)) {
        err = g_seq_refusal.empty() ? "the import could not be committed" : g_seq_refusal;
        if (!compact && err.find("empty") != std::string::npos) err += " Try again with \"number channels from 0\".";
        return false;
    }
    char b[1024];
    std::string map;
    for (int c = 0; c < 16; c++)
        if (info.channel_map[c] >= 0) map += (map.empty() ? "" : ", ") + std::to_string(c + 1) + "->" + std::to_string(info.channel_map[c]);
    snprintf(b, sizeof b,
             "Format %d, %d track%s, %d ticks per beat%s.\n"
             "Made %d notes, %d program changes, %d pitch bends, %d controllers (%d tempo).\n"
             "MIDI channel (1-16) -> GEMS channel: %s.\n"
             "Dropped: %d controllers GEMS has no meaning for, %d other events (aftertouch, sysex, meta).\n"
             "%d tempos clamped to 40-167 bpm, %d events rounded to the nearest 1/24 beat, %d notes moved by octaves into C0-B7, "
             "%d note offs with no note, %d notes never released.\nLength %u sub-beats (%.1f beats).",
             info.format, info.tracks, info.tracks == 1 ? "" : "s", info.division, info.gems_file ? " (written by GEMS Reborn: read exactly)" : "",
             info.notes, info.programs, info.bends, info.controllers, info.tempos, map.empty() ? "none" : map.c_str(),
             info.dropped_controllers, info.dropped_other, info.clamped_tempos, info.rounded, moved, info.unmatched_offs, info.open_notes,
             info.length, info.length / 24.0);
    out.slot = slot;
    out.report = b;
    return true;
}

bool seq_import_midi(App &a, const std::string &path, int slot, bool compact, MidiImport &out, std::string &err)
{
    size_t n = 0;
    uint8_t *b = gems_read_file(path.c_str(), &n);
    if (!b) { err = "cannot read " + path; return false; }
    std::string base = path.substr(path.find_last_of("/\\") == std::string::npos ? 0 : path.find_last_of("/\\") + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos && dot > 0) base = base.substr(0, dot);
    bool ok = seq_import_midi_bytes(a, b, n, base, slot, compact, out, err);
    free(b);
    return ok;
}

bool seq_export_midi(App &a, int slot, const std::string &path, std::string &err)
{
    gems_model *m = app_model(a);
    if (!m || !gems_seq_used(m, slot)) { err = "no sequence there"; return false; }
    size_t n = 0;
    uint8_t *b = gems_smf_export(&m->seq[slot], &n);
    if (!b) { err = "out of memory"; return false; }
    int r = gems_write_file(path.c_str(), b, n);
    free(b);
    if (r < 0) { err = "cannot write " + path; return false; }
    return true;
}

// ---------------------------------------------------------------------------
// Playhead

SeqPlayhead seq_playhead(App &a, int slot, double now)
{
    // per slot: the bank the byte-code walk was made from, and the smoothing state
    struct Cache { std::vector<uint8_t> bank; ChanCode code[16]; bool ok[16] = {}; double last_raw = -1, t_change = 0; };
    static std::map<int, Cache> caches;
    SeqPlayhead ph;
    if (!a.eng || slot < 0) return ph;
    Cache &C = caches[slot];
    ChanCode *code = C.code;
    bool *ok = C.ok;
    double &last_raw = C.last_raw, &t_change = C.t_change;
    if (C.bank != a.pushed[2]) {
        C.bank = a.pushed[2];
        for (int c = 0; c < 16; c++) ok[c] = seq_bank_channel(C.bank, slot, c, code[c]);
    }
    int sbpt = a.meters.seq_sbpt;
    ph.rate = sbpt > 0 ? sbpt * 60.0 / 256.0 : a.tempo * 24.0 / 60.0;
    int main_ch = 99;
    for (int i = 0; i < 16; i++) {
        const gems_seq_chan &c = a.meters.seq[i];
        if (!c.in_use || c.seq != slot || c.vchan >= 16 || !ok[c.vchan] || c.offset < 0) continue;
        const ChanCode &cc = code[c.vchan];
        long rel = c.offset - (long)cc.start;
        if (rel < 0 || (size_t)rel > cc.len) continue;
        size_t k = (size_t)rel;
        // timer 0: the driver is part-way through the commands due now (it reads
        // them with the timer at 0, then loads the next delay): the address is
        // already past the command it is running, so the time is that command's
        if (c.remaining == 0 && k > 0) k--;
        while (k > 0 && cc.time_at[k] == UINT32_MAX) k--;
        if (cc.time_at[k] == UINT32_MAX) continue;
        double t = (double)cc.time_at[k] - c.remaining;
        ph.chan_on[c.vchan] = true;
        ph.chan_time[c.vchan] = std::max(0.0, t);
        for (int l = 3; l >= 0; l--) if (c.loops[l]) { ph.loop_left[c.vchan] = c.loops[l]; break; }
        if (c.vchan < main_ch) { main_ch = c.vchan; ph.raw = std::max(0.0, t); }
        ph.active = true;
    }
    if (!ph.active) { last_raw = -1; return ph; }
    if (ph.raw != last_raw) { last_raw = ph.raw; t_change = now; }
    engine_stats st;
    engine_get_stats(a.eng, &st);
    double latency = st.buffer_ms / 1000.0;
    double smooth = std::min((now - t_change) * ph.rate, 1.0);
    ph.time = std::max(0.0, ph.raw + smooth - latency * ph.rate);
    return ph;
}

// ---------------------------------------------------------------------------
// Recording

SeqRecorder g_rec;

double seq_now()
{
    static const auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

int seq_rec_tempo(const SeqData &d, int fallback)
{
    for (auto &e : d.ev)
        if (e.time == 0 && e.status == 0xB0 && e.d1 == 16) return e.d2 + 40;
    return fallback;
}

static void rec_note(int n, double t_end)
{
    SeqRecorder &r = g_rec;
    if (n < 12 || n > 107 || r.held[n] < 0) return;      // (held < 0: down before recording began)
    gems_event e{};
    e.time = (uint32_t)std::max(0.0, r.held[n]);
    e.channel = (uint8_t)r.ch;
    e.status = 0x90;
    e.d1 = (uint8_t)n;
    e.d2 = (uint8_t)r.vel;
    double dur = t_end - r.held[n];
    if (r.quant && r.grid > 1) dur = std::max((double)r.grid, std::round(dur / r.grid) * r.grid);
    e.dur = (uint16_t)std::clamp((long)std::lround(dur), 1L, 65535L);
    r.notes.push_back(e);
}

void seq_rec_begin(App &a, int slot, int ch, int count_in_bars, int bpb, bool quant, int grid, int vel, double now)
{
    SeqRecorder &r = g_rec;
    r = SeqRecorder();
    r.slot = slot; r.ch = ch; r.count_in = count_in_bars; r.bpb = bpb; r.quant = quant; r.grid = grid; r.vel = vel;
    r.t0 = r.start = now;
    r.state = count_in_bars > 0 ? 1 : 2;
    // keys already down are not recorded (until pressed again)
    for (int n = 0; n < 128; n++) {
        bool down = a.note_down[n];
        for (int c = 0; c < 16 && !down; c++) down = (a.router.held[c][n >> 3] >> (n & 7)) & 1;
        r.down[n] = down;
        r.held[n] = down ? -1 : 0;
    }
    if (r.state == 2) app_play_seq(a, slot);
    else app_stop_seq(a);
}

void seq_rec_frame(App &a, double now)
{
    SeqRecorder &r = g_rec;
    if (r.state == 0) return;
    SeqPlayhead ph = seq_playhead(a, r.slot, now);
    gems_model *m = app_model(a);
    if (!m || !gems_seq_used(m, r.slot)) { r = SeqRecorder(); return; }
    if (r.state == 1) {
        SeqData d = seq_get(*m, r.slot);
        double beats = (now - r.t0) * seq_rec_tempo(d, a.tempo) / 60.0;
        if (beats < r.count_in * r.bpb) return;
        r.state = 2;
        r.start = now;
        app_play_seq(a, r.slot);
        return;
    }
    // the time now as the player hears it; before the driver's first report, the wall clock
    double rate = ph.rate > 0 ? ph.rate : a.tempo * 24.0 / 60.0;
    double t = ph.active ? ph.time : std::max(0.0, (now - r.start) * rate);
    // (the first meter reports after a start can still show the previous playback, or none yet)
    if (ph.active && now - r.start > 0.15) r.was_active = true;
    else if (r.was_active) t = r.last_t;            // the sequence ended: hold the clock
    r.last_t = t;
    for (int n = 0; n < 128; n++) {
        bool down = a.note_down[n];
        for (int c = 0; c < 16 && !down; c++) down = (a.router.held[c][n >> 3] >> (n & 7)) & 1;
        if (down && !r.down[n]) r.held[n] = r.quant && r.grid > 1 ? std::round(t / r.grid) * r.grid : t;
        else if (!down && r.down[n]) rec_note(n, t);
        r.down[n] = down;
    }
    if (!ph.active && r.was_active) seq_rec_end(a, nullptr);
}

bool seq_rec_end(App &a, std::vector<size_t> *sel)
{
    SeqRecorder &r = g_rec;
    if (r.state == 0) return false;
    for (int n = 0; n < 128; n++)
        if (r.down[n]) { rec_note(n, r.last_t); r.down[n] = false; }
    bool was_playing = r.state == 2;
    r.state = 0;
    if (was_playing && a.playing_seq == r.slot) app_stop_seq(a);
    gems_model *m = app_model(a);
    if (r.notes.empty() || !m || !gems_seq_used(m, r.slot)) { r.notes.clear(); return false; }
    SeqData d = seq_get(*m, r.slot);
    std::vector<size_t> ns;
    for (auto &e : r.notes) {
        size_t i = seq_place(d, e);
        for (auto &x : ns) if (x >= i) x++;
        ns.push_back(i);
    }
    char lbl[48];
    snprintf(lbl, sizeof lbl, "record %d note%s", (int)r.notes.size(), r.notes.size() == 1 ? "" : "s");
    r.notes.clear();
    if (!seq_commit(a, r.slot, lbl, 0, d)) return false;
    std::sort(ns.begin(), ns.end());
    if (sel) *sel = ns;
    return true;
}
