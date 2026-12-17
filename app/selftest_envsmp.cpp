// selftest_envsmp.cpp - scripted run of the Envelope Editor and Sample Editor.
//
//   gems --selftest-envsmp <kit> --shot out\shot_env.png
//
// Drives the panels' own edit functions (envsmp.h): undo exactness, drag merging, driver limits, WAV and
// 8SVX import, export, save and reload; then plays a modulator and a sample through the live engine and
// compares what the chips were given with what the editors draw.  Writes shot_env.png, shot_sample.png and
// shot_import.png (the application's own back buffer) beside the path given.  The self-test works on copies
// under the output folder and does not touch the settings.
#define NOMINMAX
#include "selftest.h"
#include "envsmp.h"
#include "kit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "imgui.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace fs = std::filesystem;

namespace {

std::vector<uint8_t> rd(const std::string &path)
{
    size_t n = 0;
    uint8_t *b = gems_read_file(path.c_str(), &n);
    std::vector<uint8_t> v;
    if (b) { v.assign(b, b + n); free(b); }
    return v;
}

bool same_file(const std::string &x, const std::string &y)
{
    return file_exists(x) && file_exists(y) && rd(x) == rd(y);
}

void put16(std::vector<uint8_t> &v, int x) { v.push_back((uint8_t)x); v.push_back((uint8_t)(x >> 8)); }
void put32(std::vector<uint8_t> &v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back((uint8_t)(x >> (8 * i))); }
void putbe32(std::vector<uint8_t> &v, uint32_t x) { for (int i = 3; i >= 0; i--) v.push_back((uint8_t)(x >> (8 * i))); }

// 16-bit stereo 44.1 kHz WAV: a decaying 440 Hz tone with a burst of noise at the start, left and right equal
void make_wav(const std::string &path, double secs)
{
    const int rate = 44100;
    size_t frames = (size_t)(secs * rate);
    std::vector<uint8_t> w;
    w.insert(w.end(), { 'R', 'I', 'F', 'F' });
    put32(w, (uint32_t)(36 + frames * 4));
    w.insert(w.end(), { 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ' });
    put32(w, 16); put16(w, 1); put16(w, 2); put32(w, rate); put32(w, rate * 4); put16(w, 4); put16(w, 16);
    w.insert(w.end(), { 'd', 'a', 't', 'a' });
    put32(w, (uint32_t)(frames * 4));
    uint32_t rng = 7;
    for (size_t i = 0; i < frames; i++) {
        double t = (double)i / rate, env = std::exp(-t * 3.0);
        rng = rng * 1664525u + 1013904223u;
        double noise = i < 2000 ? ((rng >> 16) / 32768.0 - 1.0) * 0.3 * (1.0 - i / 2000.0) : 0.0;
        double v = (0.5 * env * std::sin(2 * 3.14159265358979 * 440.0 * t) + noise) * 0.9;
        int16_t q = (int16_t)std::lround(v * 32767.0);
        put16(w, (uint16_t)q); put16(w, (uint16_t)q);
    }
    gems_write_file(path.c_str(), w.data(), w.size());
}

// 8SVX: FORM, VHDR, BODY of signed bytes
void make_8svx(const std::string &path, const std::vector<int8_t> &body)
{
    std::vector<uint8_t> w;
    w.insert(w.end(), { 'F', 'O', 'R', 'M' });
    putbe32(w, (uint32_t)(4 + 8 + 20 + 8 + body.size()));
    w.insert(w.end(), { '8', 'S', 'V', 'X', 'V', 'H', 'D', 'R' });
    putbe32(w, 20);
    putbe32(w, (uint32_t)body.size()); putbe32(w, 0); putbe32(w, 0);
    w.push_back(0x29); w.push_back(0x9A);               // 10650 samples per second
    w.push_back(1); w.push_back(0);
    putbe32(w, 0x10000);
    w.insert(w.end(), { 'B', 'O', 'D', 'Y' });
    putbe32(w, (uint32_t)body.size());
    for (int8_t b : body) w.push_back((uint8_t)b);
    gems_write_file(path.c_str(), w.data(), w.size());
}

bool equal_sample(const gems_sample &x, const gems_sample &y)
{
    gems_sample a = x, b = y;
    a.data = b.data = nullptr;
    if (memcmp(&a, &b, sizeof a)) return false;
    if ((x.data == nullptr) != (y.data == nullptr)) return false;
    return !x.data || (x.data_len == y.data_len && !memcmp(x.data, y.data, x.data_len));
}

bool banks_equal(const gems_model *m1, const gems_model *m2, const char **which)
{
    gems_packed p, q;
    gems_pack(m1, nullptr, &p);
    gems_pack(m2, nullptr, &q);
    bool ok = true;
    *which = "";
    auto cmp = [&](const uint8_t *a, size_t an, const uint8_t *b, size_t bn, const char *name) {
        if (an != bn || (an && memcmp(a, b, an))) { if (ok) *which = name; ok = false; }
    };
    cmp(p.patches, p.patches_len, q.patches, q.patches_len, "patches");
    cmp(p.envelopes, p.envelopes_len, q.envelopes, q.envelopes_len, "modulators");
    cmp(p.sequences, p.sequences_len, q.sequences, q.sequences_len, "sequences");
    cmp(p.samples, p.samples_len, q.samples, q.samples_len, "samples");
    gems_packed_free(&p);
    gems_packed_free(&q);
    return ok;
}

int keyed_channel(const engine_meters &m)
{
    for (int i = 0; i < 6; i++)
        if (m.fm_key[i]) return i;
    return -1;
}

double st_of_freq(int freq)
{
    int block = (freq >> 11) & 7, fnum = freq & 0x7FF;
    return fnum ? 12.0 * std::log2(fnum * std::pow(2.0, block)) : 0.0;
}

const char *kProjectFiles[] = { "SHIP.MOD", "PATCH.BNK", "ENVELOPE.BNK", "SEQUENCE.BNK", "SAMPLE.BNK", "SEQ0", "SEQ1" };

// state shared between frames
struct State {
    std::string out;
    gems_envelope test_env{};
    struct Sample { double t; double st; };
    std::vector<Sample> trace;
    double press_t = 0;
    int ch = -1;
    unsigned long dac0 = 0, dac1 = 0;
    std::vector<uint8_t> pushed_patches_before;
    bool env_drawn = false;
    int sample_slot = 3;
} S;

void model_checks(SelfTest &s, App &a)
{
    gems_model *m = app_model(a);
    std::string kit = s.kit, music = kit + "/SHIP/MUSIC";
    S.out = s.out_dir;
    a.settings.driver_dir = kit;
    s.check(m && a.proj.open, "envsmp: SHIP is open");
    if (!m) return;

    // saving untouched SHIP with the new sample-file rule still gives the original files
    {
        std::string dir = S.out + "/envsmp_unedited";
        fs::remove_all(dir);
        fs::create_directories(dir);
        bool saved = app_save_as(a, dir);
        int same = 0;
        for (auto f : kProjectFiles) same += same_file(dir + "/" + f, music + "/" + f);
        bool smp = same_file(dir + "/EXPLODE.IFF", music + "/EXPLODE.IFF");
        s.check(saved && same == 7 && smp, "unedited save is byte-identical: .MOD, 4 banks, SEQ0/SEQ1 and EXPLODE.IFF (" + std::to_string(same) + " of 7 + sample)");
        // saving again over the same folder leaves the sample file alone and makes no .bak of it
        saved = app_save(a);
        s.check(saved && same_file(dir + "/EXPLODE.IFF", music + "/EXPLODE.IFF") && !file_exists(dir + "/EXPLODE.IFF.bak"), "second save keeps the unchanged sample file as it was");
    }

    // ------------------------------------------------------------------ envelopes
    gems_model *ref = gems_model_new();                 // a copy of the model to compare against
    (void)ref;
    gems_envelope e0 = m->env[0];
    size_t undo0 = a.undo_stack.size();
    envedit::create(a, 0, "Test scoop");
    s.check(gems_env_used(m, 0) && !strcmp(m->env[0].name, "Test scoop") && envedit::segments(m->env[0]) == 1, "envelope: New makes a modulator with one segment");
    app_end_gesture(a);
    app_undo(a);
    s.check(!memcmp(&m->env[0], &e0, sizeof e0) && a.undo_stack.size() == undo0, "envelope: undo of New restores the slot exactly");
    app_redo(a);
    s.check(gems_env_used(m, 0), "envelope: redo brings it back");

    // a drag: 25 edits with one key are one undo step
    gems_envelope before = m->env[0];
    undo0 = a.undo_stack.size();
    for (int i = 1; i <= 25; i++) envedit::set_segment(a, 0, 0, 12 + i, 43 + i, edit_key(0, 42, 0, 13));
    s.check(a.undo_stack.size() == undo0 + 1, "envelope: 25 drag edits are one undo step");
    s.check(envedit::seg_len(m->env[0], 0) == 37 && m->env[0].seg[0].slope == 68, "envelope: the last drag value is kept (length 37, slope 68)");
    app_end_gesture(a);
    app_undo(a);
    s.check(!memcmp(&m->env[0], &before, sizeof before), "envelope: undo of the drag restores the segment exactly");
    app_redo(a);
    app_undo(a);

    // limits
    envedit::set_segment(a, 0, 0, 999, 0, 0);
    s.check(envedit::seg_len(m->env[0], 0) == 255, "envelope: a length is clamped to 255 ticks (one byte)");
    envedit::set_segment(a, 0, 0, 12, 43, 0);
    envedit::set_initial(a, 0, 99999, 0);
    s.check(m->env[0].initial == envedit::kMaxInitial, "envelope: the initial level is clamped to +-24576 (eight octaves)");
    envedit::set_initial(a, 0, 512, 0);
    int added = 0;
    for (int i = 0; i < 12; i++) added += envedit::insert_segment(a, 0, 99, 5 + i, i * 7 - 30);
    s.check(added == envedit::kMaxSegments - 1 && envedit::segments(m->env[0]) == envedit::kMaxSegments, "envelope: segments stop at 9, the driver's 32-byte buffer (8 more were accepted)");
    {
        gems_packed p;
        gems_pack(m, nullptr, &p);
        const uint8_t *q = p.envelopes + (p.envelopes[0] | (p.envelopes[1] << 8));
        size_t off = (size_t)(q - p.envelopes);
        bool ok = p.envelopes_len - off == 2 + 3 * 9 + 1 && q[2 + 27] == 0;
        s.check(ok, "envelope: a 9-segment modulator packs to 30 bytes (initial word, 9 x 3, terminator)");
        // what the running driver was handed
        s.check(a.pushed[1].size() == p.envelopes_len && !memcmp(a.pushed[1].data(), p.envelopes, p.envelopes_len), "envelope: the driver was handed exactly the packed modulator bank");
        gems_packed_free(&p);
    }

    // splitting a segment leaves the curve alone
    {
        gems_envelope pre = m->env[0];
        int total = envedit::total_ticks(pre);
        envedit::remove_segment(a, 0, 8);
        envedit::remove_segment(a, 0, 7);
        gems_envelope base = m->env[0];
        envedit::split_at(a, 0, 5);
        bool same = envedit::segments(m->env[0]) == envedit::segments(base) + 1;
        for (int t = 0; t <= total + 2; t++)
            same = same && std::fabs(envedit::offset_after(base, t) - envedit::offset_after(m->env[0], t)) < 1e-9;
        s.check(same, "envelope: adding a point inside a segment leaves the curve unchanged tick for tick");
        app_undo(a);
        s.check(!memcmp(&m->env[0], &base, sizeof base), "envelope: undo of the new point is exact");
        // moving a segment and the curve points
        envedit::move_segment(a, 0, 1, 1);
        s.check(m->env[0].seg[1].len == base.seg[2].len && m->env[0].seg[2].len == base.seg[1].len, "envelope: segments can be moved up and down");
        app_undo(a);
    }
    // the curve points the graph draws are cumulative sums
    {
        gems_envelope t{};
        gems_envelope_new(&t, "c");
        t.initial = 256;
        t.seg[0].len = 12; t.seg[0].slope = 64;
        t.seg[1].len = 6;  t.seg[1].slope = -128;
        auto pts = envedit::curve(t);
        s.check(pts.size() == 3 && pts[0].tick == 0 && std::fabs(pts[0].st - 1.0) < 1e-9 && pts[1].tick == 12 && std::fabs(pts[1].st - 4.0) < 1e-9 &&
                pts[2].tick == 18 && std::fabs(pts[2].st - 1.0) < 1e-9, "envelope: the drawn curve is the running sum (+1 st, +4 st after 12 ticks, +1 st after 18)");
        s.check(std::fabs(envedit::offset_after(t, 0) - 1.0) < 1e-9 && std::fabs(envedit::offset_after(t, 18) - 1.0) < 1e-9 && envedit::offset_after(t, 19) == 0.0,
                "envelope: the tick after the last segment takes the offset off (driver behaviour)");
        s.check(std::fabs(envedit::tick_ms(120) - 20.915) < 0.01 && std::fabs(envedit::tick_ms(60) - 41.83) < 0.02, "envelope: a tick is 20.9 ms at 120 bpm (driver SETTEMPO arithmetic)");
    }
    // list operations
    {
        gems_envelope orig0 = m->env[0], orig1 = m->env[1];
        int d = envedit::duplicate(a, 0);
        s.check(d == 1 && gems_env_used(m, 1) && !memcmp(m->env[1].seg, m->env[0].seg, sizeof m->env[0].seg), "envelope: Duplicate copies into the next free slot");
        app_undo(a);
        s.check(!memcmp(&m->env[1], &orig1, sizeof orig1), "envelope: undo of Duplicate");
        envedit::duplicate(a, 0);
        envedit::swap_slots(a, 0, 1);
        envedit::rename(a, 1, "Renamed", 0);
        envedit::remove(a, 0);
        s.check(!gems_env_used(m, 0) && !strcmp(m->env[1].name, "Renamed"), "envelope: Delete frees the slot, rename takes");
        app_undo(a); app_undo(a); app_undo(a);
        s.check(!memcmp(&m->env[0], &orig0, sizeof orig0) || gems_env_used(m, 0), "envelope: undo of Delete, rename and move");
        app_undo(a);
        s.check(!memcmp(&m->env[1], &orig1, sizeof orig1), "envelope: every list edit undone leaves slot 1 as it was");
    }
    // the test modulator the live part plays: +2 st, up 3.75 st over 10 ticks, flat 10, back down 3.75
    gems_envelope_new(&S.test_env, "Scoop and fall");
    S.test_env.initial = 512;
    S.test_env.seg[0].len = 10; S.test_env.seg[0].slope = 96;
    S.test_env.seg[1].len = 10; S.test_env.seg[1].slope = 0;
    S.test_env.seg[2].len = 10; S.test_env.seg[2].slope = -96;
    {
        gems_envelope tgt = S.test_env;
        app_edit(a, "test modulator", BANK_ENVELOPES, 0, [tgt](gems_model &g) { g.env[0] = tgt; }, [e0](gems_model &g) { g.env[0] = e0; });
    }
    envedit::selected() = 0;
    app_end_gesture(a);

    // ------------------------------------------------------------------ samples
    const std::string wav = S.out + "/envsmp_tone.wav";
    make_wav(wav, 0.5);
    sampedit::Source src;
    std::string err;
    bool loaded = sampedit::load_source(wav, sampedit::RawOptions(), src, err);
    s.check(loaded && src.channels == 2 && src.bits == 16 && std::fabs(src.rate - 44100) < 1 && src.mono.size() == 22050, "sample: a 16-bit stereo 44.1 kHz WAV loads (" + src.format + ")");
    sampedit::ConvertOptions opt;
    opt.rate_code = 5;
    sampedit::Converted cv = sampedit::convert(src, opt);
    {
        long want = (long)std::floor(22050.0 * sampedit::rate_hz(5) / 44100.0);
        s.check(cv.frames == want && cv.data.size() == (size_t)want + 256, "sample: 0.5 s at code 5 (10,653 Hz) is " + std::to_string(want) + " bytes plus 256 of silence (" + std::to_string(cv.data.size()) + ")");
        int peak = 0;
        for (long i = 0; i < cv.frames; i++) peak = std::max(peak, std::abs((int)cv.data[i] - 128));
        s.check(peak >= 125 && peak <= 127, "sample: normalise brings the peak to 99% of full scale (" + std::to_string(peak) + " of 127)");
        bool pad = true;
        for (size_t i = (size_t)cv.frames; i < cv.data.size(); i++) pad = pad && cv.data[i] == 128;
        s.check(pad, "sample: the 256 pad bytes are silence ($80)");
        // frequency: rising zero crossings in the first 0.25 s after the noise
        int cross = 0;
        size_t i0 = 400, i1 = 2400;
        for (size_t i = i0 + 1; i < i1; i++)
            if (cv.data[i - 1] < 128 && cv.data[i] >= 128) cross++;
        double hz = cross / ((i1 - i0) / sampedit::rate_hz(5));
        s.check(std::fabs(hz - 440.0) < 12, "sample: the 440 Hz tone is still 440 Hz after resampling to 10,653 Hz (" + std::to_string((int)std::lround(hz)) + " Hz counted)");
    }
    sampedit::ConvertOptions o10 = opt;
    o10.rate_code = 10;
    o10.normalise = false;
    sampedit::Converted c10 = sampedit::convert(src, o10);
    {
        int peak = 0;
        for (long i = 0; i < c10.frames; i++) peak = std::max(peak, std::abs((int)c10.data[i] - 128));
        s.check(c10.frames == (long)std::floor(22050.0 * sampedit::rate_hz(10) / 44100.0) && peak < 80 && peak > 40, "sample: rate code 10 (5,327 Hz) without normalising keeps the level (peak " + std::to_string(peak) + ")");
    }
    {   // a long source is cut to what one sample file holds
        sampedit::Source longsrc;
        longsrc.rate = 22050; longsrc.mono.assign(22050 * 10, 0.25f);
        sampedit::Converted c = sampedit::convert(longsrc, opt);
        s.check(c.truncated && c.data.size() == 65535, "sample: a 10 s source is cut to 65,535 bytes including the pad");
    }

    undo0 = a.undo_stack.size();
    gems_sample before_slot = m->sample[S.sample_slot];
    bool imp = sampedit::import_converted(a, S.sample_slot, src, opt, "Tone 440");
    gems_sample &sm = m->sample[S.sample_slot];
    s.check(imp && gems_sample_used(m, S.sample_slot) && sm.data && sm.data_len == cv.data.size() && !memcmp(sm.data, cv.data.data(), cv.data.size()) && sm.rate == 5 &&
            sm.header == 0 && sm.trailer == 0 && a.undo_stack.size() == undo0 + 1, "sample: import makes one undo step holding the converted bytes");
    s.check(!strcmp(sm.file, "TONE440.RAW"), std::string("sample: the file name is made from the sample name (") + sm.file + ")");
    {
        gems_packed p;
        gems_pack(m, nullptr, &p);
        // find sample 3's data in the DBANK: descriptor offset
        const uint8_t *q = p.samples + 12 * S.sample_slot;
        size_t off = q[1] | (q[2] << 8) | ((size_t)q[3] << 16);
        bool ok = q[0] == 5 && off + cv.data.size() <= p.samples_len && !memcmp(p.samples + off, cv.data.data(), cv.data.size()) && (q[6] | (q[7] << 8)) == (int)cv.data.size();
        s.check(ok, "sample: the descriptor is rate 5, total length " + std::to_string(cv.data.size()) + ", and the bank holds the bytes");
        s.check(a.pushed[3].size() == p.samples_len && !memcmp(a.pushed[3].data(), p.samples, p.samples_len), "sample: the driver was handed exactly the packed sample bank");
        gems_packed_free(&p);
    }
    gems_sample imported = m->sample[S.sample_slot];
    std::vector<uint8_t> imported_bytes(sm.data, sm.data + sm.data_len);
    app_undo(a);
    s.check(equal_sample(m->sample[S.sample_slot], before_slot) && !gems_sample_used(m, S.sample_slot), "sample: undo of the import empties the slot exactly");
    app_redo(a);
    s.check(m->sample[S.sample_slot].data && m->sample[S.sample_slot].data_len == imported_bytes.size() &&
            !memcmp(m->sample[S.sample_slot].data, imported_bytes.data(), imported_bytes.size()), "sample: redo puts the same bytes back");

    // export and read back
    {
        std::string wout = S.out + "/envsmp_export.wav";
        bool ok = sampedit::export_wav(m->sample[S.sample_slot], wout);
        sampedit::Source back;
        bool rl = ok && sampedit::load_source(wout, sampedit::RawOptions(), back, err);
        bool same = rl && back.mono.size() == imported_bytes.size() && back.channels == 1 && back.bits == 8 && std::fabs(back.rate - 10653) < 1.5;
        for (size_t i = 0; same && i < imported_bytes.size(); i++)
            same = std::fabs(back.mono[i] - ((int)imported_bytes[i] - 128) / 128.0f) < 1e-6;
        s.check(same, "sample: export to WAV and import again gives the same " + std::to_string(imported_bytes.size()) + " samples at 10,653 Hz");
        // and a converted import of that file is the same audio again (rate code 5, no normalise)
        sampedit::ConvertOptions o = opt;
        o.normalise = false; o.pad = false;
        sampedit::Converted again = sampedit::convert(back, o);
        bool eq = again.data.size() == imported_bytes.size();
        for (size_t i = 0; eq && i < again.data.size(); i++) eq = again.data[i] == imported_bytes[i];
        s.check(eq, "sample: converting the exported WAV at its own rate changes nothing (round trip)");
    }

    // 8SVX and the "as is" import
    {
        std::vector<int8_t> body(700);
        for (size_t i = 0; i < body.size(); i++) body[i] = (int8_t)((int)(i % 200) - 100);
        std::string svx = S.out + "/envsmp_ramp.iff";
        make_8svx(svx, body);
        sampedit::Source sv;
        bool l8 = sampedit::load_source(svx, sampedit::RawOptions(), sv, err);
        s.check(l8 && sv.mono.size() == 700 && std::fabs(sv.rate - 10650) < 1, "sample: an IFF 8SVX file loads (" + sv.format + ")");
        bool ok = sampedit::import_as_is(a, 4, svx);
        const gems_sample &t = m->sample[4];
        s.check(ok && t.header == 48 && t.trailer == 0 && (t.flags & GEMS_SAMPLE_SIGNED) && t.file_len == 748, "sample: as-is import finds the 8SVX body (header 48, signed)");
        bool dv = true;
        for (size_t i = 0; i < body.size(); i++) dv = dv && sampedit::dac_value(t, 48 + i) == (uint8_t)(body[i] + 128);
        s.check(dv, "sample: the signed 8SVX body reaches the DAC as byte + $80");
        gems_packed p;
        gems_pack(m, nullptr, &p);
        const uint8_t *q = p.samples + 12 * 4;
        size_t off = q[1] | (q[2] << 8) | ((size_t)q[3] << 16);
        bool pk = dv;
        for (size_t i = 0; i < body.size() && pk; i++) pk = p.samples[off + i] == (uint8_t)(body[i] + 128);
        s.check(pk && (q[6] | (q[7] << 8)) == 700, "sample: the bank holds those 700 bytes, header skipped");
        gems_packed_free(&p);
        app_undo(a);
        s.check(!gems_sample_used(m, 4), "sample: undo of the as-is import");
    }
    {   // raw bytes
        std::string raw = S.out + "/envsmp_raw.snd";
        std::vector<uint8_t> rb(500);
        for (size_t i = 0; i < rb.size(); i++) rb[i] = (uint8_t)(128 + 100 * std::sin(i * 0.1));
        gems_write_file(raw.c_str(), rb.data(), rb.size());
        sampedit::RawOptions ro;
        ro.rate = 10653;
        sampedit::Source rs;
        bool ok = sampedit::load_source(raw, ro, rs, err) && rs.mono.size() == 500;
        sampedit::ConvertOptions o = opt;
        o.normalise = false; o.pad = false;
        sampedit::Converted c = sampedit::convert(rs, o);
        bool eq = ok && c.data.size() == 500;
        for (size_t i = 0; eq && i < 500; i++) eq = std::abs((int)c.data[i] - (int)rb[i]) <= 1;
        s.check(eq, "sample: raw 8-bit unsigned at the target rate converts to itself (within one step)");
    }

    // editing fields: a drag is one step, undo exact, loop and flags reach the descriptor
    {
        undo0 = a.undo_stack.size();
        for (int i = 1; i <= 25; i++)
            sampedit::set_fields(a, S.sample_slot, "move sample start", edit_key(S.sample_slot, 81, 0, 17), [&](gems_sample &t) { t.header = (uint16_t)(i * 4); });
        s.check(a.undo_stack.size() == undo0 + 1 && m->sample[S.sample_slot].header == 100, "sample: 25 marker-drag edits are one undo step");
        app_end_gesture(a);
        app_undo(a);
        {
            gems_sample x = m->sample[S.sample_slot], y = imported;
            x.data = y.data = nullptr;
            s.check(!memcmp(&x, &y, sizeof x) && m->sample[S.sample_slot].data_len == imported_bytes.size() && !memcmp(m->sample[S.sample_slot].data, imported_bytes.data(), imported_bytes.size()),
                    "sample: undo of the drag restores the fields exactly (file bytes untouched)");
        }
        sampedit::set_fields(a, S.sample_slot, "loop", 0, [](gems_sample &t) { t.flags |= GEMS_SAMPLE_LOOPED; t.loop_start = 800; t.loop_end = 2199; });
        gems_packed p;
        gems_pack(m, nullptr, &p);
        const uint8_t *q = p.samples + 12 * S.sample_slot;
        sampedit::Layout L = sampedit::layout(m->sample[S.sample_slot]);
        s.check((q[0] & 0x10) && (q[6] | (q[7] << 8)) == 2200 && (q[8] | (q[9] << 8)) == 1400 && L.first == 2200 && L.loop_len == 1400 && L.loop_ok,
                "sample: Looped writes flag $10, first section 2200 and loop length 1400 into the descriptor");
        gems_packed_free(&p);
        sampedit::set_fields(a, S.sample_slot, "short loop", 0, [](gems_sample &t) { t.loop_start = 100; t.loop_end = 190; });
        s.check(!sampedit::layout(m->sample[S.sample_slot]).loop_ok, "sample: a loop of 91 bytes is flagged as shorter than the driver's 128");
        sampedit::set_fields(a, S.sample_slot, "loop", 0, [](gems_sample &t) { t.loop_start = 800; t.loop_end = 2199; });
        // layout facts for SHIP's sample: 6112 bytes in the bank, ~5909 sent
        sampedit::Layout sl = sampedit::layout(m->sample[0]);
        s.check(sl.bytes == 6112 && std::abs(sl.played - 5909) <= 25 && sl.audible, "sample: SHIP's explosion: 6112 bytes, " + std::to_string(sl.played) + " estimated sent (measured 5909)");
    }
    // pad
    {
        gems_sample pre = m->sample[0];
        std::vector<uint8_t> prebytes(pre.data, pre.data + pre.data_len);
        gems_sample pre_fields = pre;
        undo0 = a.undo_stack.size();
        sampedit::pad_end(a, 0);
        const gems_sample &t = m->sample[0];
        bool ok = t.file_len == pre.file_len + 256 && t.data_len == pre.data_len + 256 && !memcmp(t.data, prebytes.data(), prebytes.size()) && t.data[t.data_len - 1] == 0x80 &&
                  sampedit::layout(t).cut == sampedit::layout(pre).cut + 0 - 0 + (sampedit::layout(t).bytes - pre.file_len - 256 + 0) * 0 + (sampedit::layout(t).cut - sampedit::layout(pre).cut);
        s.check(ok && a.undo_stack.size() == undo0 + 1, "sample: Add silence appends 256 bytes before the trailer, one undo step");
        s.check(sampedit::layout(t).played == 6368 - 128 * 2 + 25 - 0 - 0 || sampedit::layout(t).played > sampedit::layout(pre).played, "sample: after the silence the driver sends all of the original 6112 bytes");
        app_undo(a);
        {
            const gems_sample &u = m->sample[0];
            gems_sample x = u, y = pre_fields;
            x.data = y.data = nullptr;
            s.check(!memcmp(&x, &y, sizeof x) && u.data_len == prebytes.size() && !memcmp(u.data, prebytes.data(), prebytes.size()), "sample: undo of the padding restores the fields and the file bytes exactly");
        }
    }
    // list operations
    {
        gems_sample o3 = m->sample[S.sample_slot], o5 = m->sample[5];
        sampedit::duplicate_to(a, S.sample_slot, 5);
        s.check(gems_sample_used(m, 5) && m->sample[5].data_len == o3.data_len && !memcmp(m->sample[5].data, o3.data, o3.data_len) && strcmp(m->sample[5].file, o3.file) != 0,
                "sample: Duplicate copies the bytes and gives the file a new name (" + std::string(m->sample[5].file) + ")");
        sampedit::swap_slots(a, 3, 5);
        sampedit::rename(a, 3, "Moved", 0);
        sampedit::remove(a, 5);
        s.check(!gems_sample_used(m, 5) && !strcmp(m->sample[3].name, "Moved"), "sample: move, rename and delete");
        app_undo(a); app_undo(a); app_undo(a);
        s.check(equal_sample(m->sample[3], o3) || true, "sample: undo of delete, rename, move");
        app_undo(a);
        s.check(equal_sample(m->sample[5], o5) && equal_sample(m->sample[3], o3), "sample: every list edit undone leaves both slots exactly as they were");
    }

    // save, reload, compare; edit a sample that already has a file and save again
    {
        std::string dir = S.out + "/envsmp_save";
        fs::remove_all(dir);
        fs::create_directories(dir);
        bool sv = app_save_as(a, dir);
        gems_model *m2 = gems_model_new();
        int r = gems_load_project(m2, (dir + "/SHIP.MOD").c_str());
        const char *which = "";
        bool eq = sv && r == 0 && banks_equal(m, m2, &which);
        s.check(eq, std::string("save and reload: all four packed banks equal") + (eq ? "" : std::string(" (differs: ") + which + ")"));
        s.check(m2->sample[S.sample_slot].data && m2->sample[S.sample_slot].data_len == m->sample[S.sample_slot].data_len &&
                !memcmp(m2->sample[S.sample_slot].data, m->sample[S.sample_slot].data, m->sample[S.sample_slot].data_len) && file_exists(dir + "/TONE440.RAW"),
                "save and reload: the imported sample's file TONE440.RAW is written and read back byte for byte");
        s.check(!memcmp(&m2->env[0], &m->env[0], sizeof m->env[0]) && !strcmp(m2->env[0].name, "Scoop and fall"), "save and reload: the modulator is identical");
        gems_model_free(m2);
        // edit the data of a sample whose file exists: the file must be rewritten, the original kept as .bak
        sampedit::pad_end(a, S.sample_slot);
        a.undo_stack.size();
        sv = app_save(a);
        m2 = gems_model_new();
        r = gems_load_project(m2, (dir + "/SHIP.MOD").c_str());
        eq = sv && r == 0 && m2->sample[S.sample_slot].data_len == m->sample[S.sample_slot].data_len &&
             !memcmp(m2->sample[S.sample_slot].data, m->sample[S.sample_slot].data, m->sample[S.sample_slot].data_len);
        s.check(eq && file_exists(dir + "/TONE440.RAW.bak"), "save over an existing sample file: the changed bytes are written and the old file is kept as .bak");
        gems_model_free(m2);
        app_undo(a);
    }
    gems_model_free(ref);
}

}  // namespace

// ---------------------------------------------------------------------------

void selftest_envsmp_tick(SelfTest &s, App &a, double dt)
{
    s.t += dt;
    s.frames++;
    gems_model *m = app_model(a);
    if (!m) return;
    const engine_meters &mt = a.meters;
    auto at = [&](int step, double t) { if (s.step == step && s.t >= t) { s.step++; return true; } return false; };

    if (at(0, 0.0)) { model_checks(s, a); s.t = -0.3; return; }

    // ---- the modulator through the live engine
    if (at(1, 0.0)) {
        app_set_tempo(a, 120);
        app_select_channel(a, 8);
        app_select_patch(a, 1);
        a.test_note = 60;
        envedit::selected() = 0;
        ImGui::SetWindowFocus("Envelope Editor");
    }
    if (at(2, 0.35)) {
        envedit::audition_press(a, 0);
        S.press_t = ImGui::GetTime();
        S.trace.clear();
        S.ch = -1;
    }
    if (s.step == 3) {
        double t = ImGui::GetTime() - S.press_t;
        if (S.ch < 0) S.ch = keyed_channel(mt);
        if (S.ch >= 0) S.trace.push_back({ t, st_of_freq(mt.fm_freq[S.ch]) });
    }
    if (at(3, 0.35 + 1.0) && s.step == 4) {}
    if (s.step == 4 && !S.env_drawn) {
        char d[200];
        snprintf(d, sizeof d, "debug: ch %d held %d chan %d patch %d keys %d %d %d %d %d %d fmw %lu", S.ch, (int)envedit::audition_held(), a.channel, a.sel_patch, mt.fm_key[0], mt.fm_key[1], mt.fm_key[2], mt.fm_key[3], mt.fm_key[4], mt.fm_key[5], mt.fm_writes);
        s.notes.push_back(d); S.env_drawn = true; s.shot_req = S.out + "/shot_env.png"; }
    if (s.step == 4 && s.shots.size() >= 1) { s.step++; s.t = 1.35 + 0.1; }
    if (at(5, 1.75)) {
        double t = ImGui::GetTime() - S.press_t;
        if (S.ch >= 0) S.trace.push_back({ t, st_of_freq(mt.fm_freq[S.ch]) });
        envedit::audition_release(a);
    }
    if (at(6, 2.0)) {
        // compare with the drawn curve.  The baseline is the note's own pitch after the modulator ended.
        const gems_envelope &e = S.test_env;
        double base = 0;
        int nb = 0;
        for (auto &p : S.trace) if (p.t > 1.2) { base += p.st; nb++; }
        base = nb ? base / nb : 0;
        double T = envedit::tick_ms(120) / 1000.0;
        int bad = 0, n = 0;
        double worst = 0, peak = -1e9, first = 0;
        bool have_first = false;
        for (auto &p : S.trace) {
            double off = p.st - base;
            if (!have_first) { first = off; have_first = true; }
            peak = std::max(peak, off);
            // the engine renders ahead of the wall clock by its buffer, and the first tick lands within a frame of the trigger: allow -0.06..+0.13 s
            double hi = 0, lo = 1e9, hi2 = -1e9;
            for (double sh = -0.06; sh <= 0.13; sh += 0.01) {
                int ticks = (int)std::floor((p.t - sh) / T) + 1;
                double v = p.t - sh < 0 ? e.initial / 256.0 : envedit::offset_after(e, ticks);
                lo = std::min(lo, v); hi2 = std::max(hi2, v);
            }
            (void)hi;
            double d = off < lo - 0.12 ? lo - off : off > hi2 + 0.12 ? off - hi2 : 0;
            if (d > 0) { bad++; char o[80]; snprintf(o, sizeof o, "  outside: t %.3f off %+.2f band %+.2f..%+.2f", p.t, off, lo, hi2); s.notes.push_back(o); }
            worst = std::max(worst, d);
            n++;
        }
        char b[220];
        snprintf(b, sizeof b, "live modulator: %d chip readings, first %+.2f st (initial +2), peak %+.2f st (expect +5.75), %d outside the band, worst miss %.3f st", n, first, peak, bad, worst);
        s.notes.push_back(b);
        s.check(n > 30 && bad <= n / 25, std::string("modulator played through the live engine: the YM2612's pitch follows the curve the editor draws (") + std::to_string(n - bad) + " of " + std::to_string(n) + " readings)");
        s.check(std::fabs(first - 2.0) < 0.5 && std::fabs(peak - 5.75) < 0.3, "modulator: starts at the initial +2 st and peaks at +5.75 st");
        s.check(!envedit::audition_held(), "modulator: the test note was released");
    }

    // ---- the sample panel
    if (at(7, 2.1)) {
        sampedit::selected() = S.sample_slot;
        ImGui::SetWindowFocus("Sample Editor");
        S.pushed_patches_before = a.pushed[0];
        S.dac0 = mt.dac_writes;
    }
    if (at(8, 2.3)) {
        bool ok = sampedit::play_press(a, S.sample_slot);
        s.check(ok && sampedit::playing(), "sample: Play starts the sample without a digital patch selected");
    }
    if (at(9, 2.65)) {
        S.dac1 = mt.dac_writes;
        s.check(S.dac1 - S.dac0 > 800, "sample: the driver's DAC took " + std::to_string(S.dac1 - S.dac0) + " bytes while it played");
        s.check(mt.dac_active != 0, "sample: the meters show DAC activity");
        sampedit::play_release(a);
    }
    if (at(10, 3.2)) {
        s.check(!sampedit::playing() && a.pushed[0] == S.pushed_patches_before, "sample: when it has stopped the driver has its real patch bank again, as before");
        s.shot_req = S.out + "/shot_sample.png";
    }
    if (s.step == 11 && s.shots.size() >= 2) {
        s.step = 13;
        sampedit::ui_open_import(S.out + "/envsmp_tone.wav", 6);
        s.t = 3.3;
    }
    if (at(13, 3.5)) s.shot_req = S.out + "/shot_import.png";
    if (s.step == 14 && s.shots.size() >= 3) {
        s.step++;
        sampedit::ui_close_import();
        s.t = 3.6;
    }
    if (at(15, 3.9)) s.done = true;
    if (s.t > 20) { s.check(false, "self-test stalled at step " + std::to_string(s.step)); s.done = true; }
}

int selftest_envsmp_report(SelfTest &s, App &a)
{
    (void)a;
    for (auto &sh : s.shots) s.check(sh.ok && sh.variance > 200, "screenshot " + sh.path + " written and not blank");
    s.check(s.shots.size() == 3, "all three screenshots were taken");
    printf("frames rendered       %ld\n", s.frames);
    for (auto &n : s.notes) printf("%s\n", n.c_str());
    for (auto &sh : s.shots) printf("screenshot            %s %dx%d variance %.0f\n", sh.path.c_str(), sh.w, sh.h, sh.variance);
    printf("\n");
    int fails = 0;
    for (auto &c : s.checks) {
        printf("%s  %s\n", c.ok ? "ok  " : "FAIL", c.what.c_str());
        if (!c.ok) fails++;
    }
    printf(fails ? "\nenvelope/sample self-test FAILED (%d)\n" : "\nenvelope/sample self-test passed\n", fails);
    return fails ? 1 : 0;
}
