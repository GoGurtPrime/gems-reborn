// sample_editor.cpp - the sample bank editor: import, waveform, loop and clip settings, audition.
//
// The 12-byte descriptor the driver reads and the way it uses it were measured on the emulated machine
// (tests/test_envsample.c, docs/FORMATS.md 3.4); the notes shown here are what that found:
//   * the DAC runs at 53267 / rate-code Hz;
//   * the driver loads a sample 128 bytes at a time and the load of the last block stops the DAC, so a
//     plain sample loses its last 129-256 bytes (SHIP's explosion: 203 of 6112) and one of 128 bytes or
//     fewer is never heard;
//   * a loop of fewer than 128 bytes does not loop correctly, and the part after the loop end is never played.
//
// Every control reads the model through app_model() and changes it through app_edit() (one undo step,
// merged while a control is held); an edit repacks the sample bank and hands it to the running driver.
#define NOMINMAX
#include "imgui.h"
#include "../ui.h"
#include "../envsmp.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shobjidl.h>

namespace sampedit {

namespace {

int g_selected = 0;

uint64_t K(int slot, int param) { return edit_key(slot, 80 + param, 0, 17); }

std::string lower(std::string s)
{
    for (auto &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

std::string base_of(const std::string &path)
{
    size_t p = path.find_last_of("/\\");
    return p == std::string::npos ? path : path.substr(p + 1);
}

std::string stem_of(const std::string &path)
{
    std::string b = base_of(path);
    size_t d = b.find_last_of('.');
    return d == std::string::npos || d == 0 ? b : b.substr(0, d);
}

// a slot, wholly: its fields and a copy of the file bytes, for undo
struct SlotSnap {
    gems_sample s{};
    std::shared_ptr<std::vector<uint8_t>> d;
};

SlotSnap take(const gems_sample &src)
{
    SlotSnap k;
    k.s = src;
    k.s.data = nullptr;
    if (src.data) k.d = std::make_shared<std::vector<uint8_t>>(src.data, src.data + src.data_len);
    return k;
}

void put(gems_model &g, int slot, const SlotSnap &k)
{
    gems_sample &t = g.sample[slot];
    free(t.data);
    t = k.s;
    t.data = nullptr;
    t.data_len = 0;
    if (k.d) {
        t.data = (uint8_t *)malloc(k.d->empty() ? 1 : k.d->size());
        if (t.data) {
            if (!k.d->empty()) memcpy(t.data, k.d->data(), k.d->size());
            t.data_len = k.d->size();
        }
    }
}

// only the fields: the file bytes are left where they are
void put_fields(gems_sample &t, const gems_sample &src)
{
    uint8_t *d = t.data;
    size_t n = t.data_len;
    t = src;
    t.data = d;
    t.data_len = n;
}

bool same_fields(const gems_sample &x, const gems_sample &y)
{
    gems_sample a = x, b = y;
    a.data = b.data = nullptr;
    a.data_len = b.data_len = 0;
    return !memcmp(&a, &b, sizeof a);
}

std::string unique_file(const gems_model *m, int slot, const std::string &wanted)
{
    std::string base = wanted, ext;
    size_t d = wanted.find_last_of('.');
    if (d != std::string::npos && d > 0) { base = wanted.substr(0, d); ext = wanted.substr(d); }
    if (base.size() > 8 && ext.size() <= 4) base.resize(8);
    for (int tries = 0; tries < 1000; tries++) {
        std::string cand = base + (tries ? std::to_string(tries) : "") + ext;
        bool clash = false;
        for (int i = 0; i < GEMS_SLOTS && !clash; i++) {
            if (i == slot || !gems_sample_used(m, i)) continue;
            const char *f = m->sample[i].file;
            std::string o(f, strnlen(f, sizeof m->sample[i].file));
            while (!o.empty() && o.back() == ' ') o.pop_back();
            clash = lower(o) == lower(cand);
        }
        if (!clash) return cand;
    }
    return wanted;
}

std::string raw_file_name(const gems_model *m, int slot, const char *name)
{
    std::string b;
    for (const char *p = name; *p && b.size() < 8; p++)
        if (isalnum((unsigned char)*p)) b += (char)toupper((unsigned char)*p);
    if (b.empty()) b = "SAMPLE";
    return unique_file(m, slot, b + ".RAW");
}

}  // namespace

int &selected() { return g_selected; }

double rate_hz(int code) { return code > 0 ? GEMS_SAMPLE_RATE / (double)code : 0.0; }

int first_free(const gems_model *m, int from)
{
    for (int k = 0; k < GEMS_SLOTS; k++) {
        int i = (from + k) % GEMS_SLOTS;
        if (!gems_sample_used(m, i)) return i;
    }
    return -1;
}

int midi_note_for(int slot) { return slot < 48 ? 60 + slot : slot - 36; }

uint8_t dac_value(const gems_sample &s, size_t i)
{
    uint8_t v = (s.data && i < s.data_len) ? s.data[i] : ((s.flags & GEMS_SAMPLE_SIGNED) ? 0x00 : 0x80);
    if (s.flags & GEMS_SAMPLE_SIGNED) v = (uint8_t)(v + 0x80);
    if (s.flags & GEMS_SAMPLE_PACKED) v &= 0xF0;
    return v;
}

Layout layout(const gems_sample &s)
{
    Layout L;
    bool packed = s.flags & GEMS_SAMPLE_PACKED, looped = s.flags & GEMS_SAMPLE_LOOPED;
    unsigned size = (uint16_t)(s.file_len - s.trailer - s.header);
    if (packed) size >>= 1;
    L.bytes = size;
    if (looped) {
        L.first = (uint16_t)(s.loop_end + 1);
        L.loop_len = (uint16_t)(s.loop_end - s.loop_start + 1);
        L.after = (uint16_t)(s.file_len - s.trailer - (uint16_t)(s.header + s.loop_end) - 1);
        L.loop_ok = L.loop_len >= kMinLoop;
        L.played = L.bytes;
        L.cut = 0;
        L.audible = L.first > 0;
    } else {
        long J = ((long)size + 127) / 128 - 1;
        long floor_ = J >= 1 ? (J - 1) * 128 : 0;
        L.first = size;
        L.played = std::min<long>(size, floor_ + 25);        // the driver's polling adds 6-65 bytes: 25 is typical
        L.cut = size - L.played;
        L.audible = size > 256;
    }
    return L;
}

long total_bank_bytes(const gems_model *m)
{
    long n = 0;
    for (int i = 0; i < GEMS_SLOTS; i++)
        if (gems_sample_used(m, i)) n += layout(m->sample[i]).bytes;
    return n;
}

// ======================================================================
// Reading and converting audio files

namespace {

uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
uint16_t be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }

struct FileBytes {
    uint8_t *p = nullptr;
    size_t n = 0;
    ~FileBytes() { free(p); }
};

bool load_wav(const uint8_t *d, size_t len, Source &out, std::string &err)
{
    size_t pos = 12;
    int tag = 0, ch = 0, bits = 0;
    uint32_t rate = 0;
    const uint8_t *data = nullptr;
    size_t dlen = 0;
    while (pos + 8 <= len) {
        uint32_t cl = le32(d + pos + 4);
        const uint8_t *c = d + pos + 8;
        size_t avail = len - pos - 8;
        if (!memcmp(d + pos, "fmt ", 4) && avail >= 16) {
            tag = le16(c); ch = le16(c + 2); rate = le32(c + 4); bits = le16(c + 14);
            if (tag == 0xFFFE && cl >= 26 && avail >= 26) tag = le16(c + 24);
        } else if (!memcmp(d + pos, "data", 4)) {
            data = c;
            dlen = std::min<size_t>(cl, avail);
            break;
        }
        pos += 8 + (size_t)cl + (cl & 1);
    }
    if (!data || ch < 1 || rate == 0) { err = "not a usable WAVE file (no fmt or data chunk)"; return false; }
    if (!((tag == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (tag == 3 && (bits == 32 || bits == 64)))) {
        err = "unsupported WAVE encoding (format " + std::to_string(tag) + ", " + std::to_string(bits) + " bits)";
        return false;
    }
    size_t bps = bits / 8, frames = dlen / (bps * ch);
    out.mono.assign(frames, 0.0f);
    for (size_t f = 0; f < frames; f++) {
        double acc = 0;
        for (int c = 0; c < ch; c++) {
            const uint8_t *q = data + (f * ch + c) * bps;
            double v;
            if (tag == 3) {
                if (bits == 32) { float x; memcpy(&x, q, 4); v = x; }
                else { double x; memcpy(&x, q, 8); v = x; }
            } else if (bits == 8) v = (q[0] - 128) / 128.0;
            else if (bits == 16) v = (int16_t)le16(q) / 32768.0;
            else if (bits == 24) v = (int32_t)((q[0] << 8) | (q[1] << 16) | ((uint32_t)q[2] << 24)) / 2147483648.0;
            else v = (int32_t)le32(q) / 2147483648.0;
            acc += v;
        }
        out.mono[f] = (float)(acc / ch);
    }
    out.rate = rate;
    out.channels = ch;
    out.bits = bits;
    char b[96];
    snprintf(b, sizeof b, "WAV %s%d-bit %s, %u Hz, %zu frames", tag == 3 ? "float " : "", bits, ch == 1 ? "mono" : ch == 2 ? "stereo" : (std::to_string(ch) + " channels").c_str(), rate, frames);
    out.format = b;
    return true;
}

bool load_8svx(const uint8_t *d, size_t len, Source &out, std::string &err)
{
    size_t pos = 12;
    uint32_t one = 0, rep = 0;
    int rate = 0, comp = 0, chan = 2;
    const uint8_t *body = nullptr;
    size_t blen = 0;
    while (pos + 8 <= len) {
        uint32_t cl = be32(d + pos + 4);
        const uint8_t *c = d + pos + 8;
        size_t avail = len - pos - 8;
        if (!memcmp(d + pos, "VHDR", 4) && avail >= 20) { one = be32(c); rep = be32(c + 4); rate = be16(c + 12); comp = c[15]; }
        else if (!memcmp(d + pos, "CHAN", 4) && avail >= 4) chan = (int)be32(c);
        else if (!memcmp(d + pos, "BODY", 4)) { body = c; blen = std::min<size_t>(cl, avail); break; }
        pos += 8 + (size_t)cl + (cl & 1);
    }
    if (!body || rate <= 0) { err = "not a usable 8SVX file (no VHDR or BODY chunk)"; return false; }
    std::vector<int> pcm;
    if (comp == 0) {
        for (size_t i = 0; i < blen; i++) pcm.push_back((int8_t)body[i]);
    } else if (comp == 1) {                                  // Fibonacci delta
        static const int tbl[16] = { -34, -21, -13, -8, -5, -3, -2, -1, 0, 1, 2, 3, 5, 8, 13, 21 };
        if (blen >= 2) {
            int v = (int8_t)body[1];
            pcm.push_back(v);
            for (size_t i = 2; i < blen; i++)
                for (int h = 0; h < 2; h++) {
                    v = std::clamp(v + tbl[h == 0 ? body[i] >> 4 : body[i] & 15], -128, 127);
                    pcm.push_back(v);
                }
        }
    } else {
        err = "unsupported 8SVX compression";
        return false;
    }
    size_t frames = pcm.size();
    int ch = 1;
    if (chan == 6 && frames >= 2) { ch = 2; frames /= 2; }          // stereo: the left block, then the right
    out.mono.assign(frames, 0.0f);
    for (size_t f = 0; f < frames; f++)
        out.mono[f] = ch == 2 ? (float)((pcm[f] + pcm[f + frames]) / 256.0) : (float)(pcm[f] / 128.0);
    out.rate = rate;
    out.channels = ch;
    out.bits = 8;
    if (rep > 0) { out.loop_start = one; out.loop_end = (long)one + rep - 1; }
    char b[96];
    snprintf(b, sizeof b, "IFF 8SVX 8-bit %s, %d Hz, %zu frames%s", ch == 1 ? "mono" : "stereo", rate, frames, rep ? ", with a loop" : "");
    out.format = b;
    return true;
}

}  // namespace

bool load_source(const std::string &path, const RawOptions &raw, Source &out, std::string &err)
{
    out = Source();
    FileBytes f;
    f.p = gems_read_file(path.c_str(), &f.n);
    if (!f.p) { err = "cannot read " + path; return false; }
    if (f.n > 64u * 1024 * 1024) { err = "file too large"; return false; }
    out.name = stem_of(path);
    bool ok;
    if (f.n >= 12 && !memcmp(f.p, "RIFF", 4) && !memcmp(f.p + 8, "WAVE", 4)) ok = load_wav(f.p, f.n, out, err);
    else if (f.n >= 12 && !memcmp(f.p, "FORM", 4) && !memcmp(f.p + 8, "8SVX", 4)) ok = load_8svx(f.p, f.n, out, err);
    else {
        out.mono.resize(f.n);
        for (size_t i = 0; i < f.n; i++)
            out.mono[i] = raw.is_signed ? (int8_t)f.p[i] / 128.0f : ((int)f.p[i] - 128) / 128.0f;
        out.rate = raw.rate;
        char b[96];
        snprintf(b, sizeof b, "raw 8-bit %s, %.0f Hz, %zu bytes", raw.is_signed ? "signed" : "unsigned", raw.rate, f.n);
        out.format = b;
        ok = f.n > 0;
        if (!ok) err = "the file is empty";
    }
    if (ok && out.mono.empty()) { err = "no audio in the file"; return false; }
    return ok;
}

Converted convert(const Source &s, const ConvertOptions &o)
{
    Converted c;
    double Rt = rate_hz(o.rate_code), R = s.rate > 0 ? s.rate : Rt;
    long N = (long)s.mono.size();
    long maxout = kMaxFile - (o.pad ? kPad : 0);
    long M = std::max(1L, (long)std::floor((double)N * Rt / R));
    if (std::fabs(R / Rt - 1.0) < 1e-4) M = N;      // already at the target rate (WAV headers round it to whole Hz)
    if (M > maxout) { M = maxout; c.truncated = true; }
    std::vector<float> y((size_t)M);
    double ratio = R / Rt;                           // source frames per output frame
    if (std::fabs(ratio - 1.0) < 1e-4) {
        for (long j = 0; j < M; j++) y[(size_t)j] = j < N ? s.mono[(size_t)j] : 0.0f;
    } else {
        double fc = std::min(1.0, 1.0 / ratio);      // cut off at the lower of the two Nyquist rates
        const int zc = 10;                           // sinc zero crossings each side
        double half = zc / fc;
        const double pi = 3.14159265358979323846;
        for (long j = 0; j < M; j++) {
            double centre = j * ratio;
            long k0 = (long)std::ceil(centre - half), k1 = (long)std::floor(centre + half);
            double acc = 0, wsum = 0;
            for (long k = k0; k <= k1; k++) {
                double x = k - centre, u = x / half;
                if (std::fabs(u) >= 1) continue;
                double a = pi * fc * x;
                double sinc = std::fabs(a) < 1e-9 ? 1.0 : std::sin(a) / a;
                double w = 0.42 + 0.5 * std::cos(pi * u) + 0.08 * std::cos(2 * pi * u);     // Blackman
                double h = fc * sinc * w;
                wsum += h;
                if (k >= 0 && k < N) acc += h * s.mono[(size_t)k];
            }
            y[(size_t)j] = (float)(wsum != 0 ? acc / wsum : 0.0);                            // unity gain at DC, also at the edges
        }
    }
    double peak = 0;
    for (float v : y) peak = std::max(peak, (double)std::fabs(v));
    c.peak = peak;
    double gain = o.normalise && peak > 1e-6 ? 0.99 / peak : 1.0;
    uint32_t rng = 12345;
    auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return (rng >> 8) / 16777216.0; };
    c.data.resize((size_t)M);
    for (long j = 0; j < M; j++) {
        double v = y[(size_t)j] * gain * 128.0;               // 8-bit sources come back unchanged
        if (o.dither) v += rnd() - rnd();
        long q = std::lround(v) + 128;
        if (q > 255 || q < 1) c.clipped++;
        c.data[(size_t)j] = (uint8_t)std::clamp(q, 1L, 255L);
    }
    c.frames = M;
    if (s.loop_start >= 0 && s.loop_end >= s.loop_start) {
        long ls = std::lround(s.loop_start / ratio), le = std::lround((s.loop_end + 1) / ratio) - 1;
        if (le < M && le > ls) { c.loop_start = ls; c.loop_end = le; }
    }
    if (o.pad) c.data.insert(c.data.end(), (size_t)kPad, (uint8_t)128);
    return c;
}

// ======================================================================
// Edits

bool import_converted(App &a, int slot, const Source &src, const ConvertOptions &o, const char *name)
{
    gems_model *m = app_model(a);
    if (!m || slot < 0 || slot >= GEMS_SLOTS) return false;
    Converted c = convert(src, o);
    SlotSnap before = take(m->sample[slot]), after;
    gems_sample &s = after.s;
    memset(&s, 0, sizeof s);
    std::string nm = name && *name ? name : src.name;
    gems_set_name(s.name, sizeof s.name, nm.c_str());
    gems_set_name(s.file, sizeof s.file, raw_file_name(m, slot, nm.c_str()).c_str());
    s.file_len = (uint16_t)c.data.size();
    s.data_len = c.data.size();
    s.rate = (uint16_t)o.rate_code;
    if (c.loop_start >= 0 && c.loop_end - c.loop_start + 1 >= kMinLoop) {
        s.flags |= GEMS_SAMPLE_LOOPED;
        s.loop_start = (uint16_t)c.loop_start;
        s.loop_end = (uint16_t)c.loop_end;
    }
    after.d = std::make_shared<std::vector<uint8_t>>(std::move(c.data));
    app_edit(a, "import sample", BANK_SAMPLES, 0,
             [slot, after](gems_model &g) { put(g, slot, after); },
             [slot, before](gems_model &g) { put(g, slot, before); });
    return true;
}

bool import_as_is(App &a, int slot, const std::string &path)
{
    gems_model *m = app_model(a);
    if (!m || slot < 0 || slot >= GEMS_SLOTS) return false;
    gems_model *t = gems_model_new();
    if (!t) return false;
    if (gems_import_sample(t, 0, path.c_str()) != GEMS_FILE_OK) { gems_model_free(t); a.message = "cannot import " + path; return false; }
    SlotSnap before = take(m->sample[slot]), after = take(t->sample[0]);
    gems_model_free(t);
    std::string nm = stem_of(path);
    gems_set_name(after.s.name, sizeof after.s.name, nm.c_str());
    gems_set_name(after.s.file, sizeof after.s.file, unique_file(m, slot, base_of(path)).c_str());
    app_edit(a, "import sample as is", BANK_SAMPLES, 0,
             [slot, after](gems_model &g) { put(g, slot, after); },
             [slot, before](gems_model &g) { put(g, slot, before); });
    return true;
}

bool export_wav(const gems_sample &s, const std::string &path)
{
    if (!s.data) return false;
    size_t from = s.header, to = (size_t)s.file_len - std::min<size_t>(s.trailer, s.file_len);
    if (to > s.data_len) to = s.data_len;
    if (to <= from) return false;
    size_t n = to - from;
    uint32_t rate = (uint32_t)std::lround(rate_hz(s.rate ? s.rate : 5));
    std::vector<uint8_t> w(44 + n);
    auto p32 = [&](size_t o, uint32_t v) { for (int i = 0; i < 4; i++) w[o + i] = (uint8_t)(v >> (8 * i)); };
    auto p16 = [&](size_t o, uint16_t v) { w[o] = (uint8_t)v; w[o + 1] = (uint8_t)(v >> 8); };
    memcpy(&w[0], "RIFF", 4); p32(4, (uint32_t)(36 + n)); memcpy(&w[8], "WAVEfmt ", 8);
    p32(16, 16); p16(20, 1); p16(22, 1); p32(24, rate); p32(28, rate); p16(32, 1); p16(34, 8);
    memcpy(&w[36], "data", 4); p32(40, (uint32_t)n);
    for (size_t i = 0; i < n; i++) w[44 + i] = dac_value(s, from + i);
    return gems_write_file(path.c_str(), w.data(), w.size()) == 0;
}

void set_fields(App &a, int slot, const char *label, uint64_t key, const std::function<void(gems_sample &)> &fn)
{
    gems_model *m = app_model(a);
    if (!m || slot < 0 || slot >= GEMS_SLOTS) return;
    gems_sample before = m->sample[slot], after = before;
    fn(after);
    after.data = before.data;
    after.data_len = before.data_len;
    if (same_fields(before, after)) return;
    app_edit(a, label, BANK_SAMPLES, key,
             [slot, after](gems_model &g) { put_fields(g.sample[slot], after); },
             [slot, before](gems_model &g) { put_fields(g.sample[slot], before); });
}

void rename(App &a, int slot, const char *name, uint64_t key)
{
    std::string n = name;
    set_fields(a, slot, "rename sample", key, [&](gems_sample &s) { gems_set_name(s.name, sizeof s.name, n.c_str()); });
}

void duplicate_to(App &a, int src, int dst)
{
    gems_model *m = app_model(a);
    if (!m || !gems_sample_used(m, src) || dst < 0 || dst >= GEMS_SLOTS || dst == src) return;
    SlotSnap before = take(m->sample[dst]), after = take(m->sample[src]);
    char n[64];
    snprintf(n, sizeof n, "%.18s copy", after.s.name);
    gems_set_name(after.s.name, sizeof after.s.name, n);
    std::string f(after.s.file, strnlen(after.s.file, sizeof after.s.file));
    while (!f.empty() && f.back() == ' ') f.pop_back();
    gems_set_name(after.s.file, sizeof after.s.file, unique_file(m, dst, f.empty() ? "COPY.RAW" : f).c_str());
    app_edit(a, "duplicate sample", BANK_SAMPLES, 0,
             [dst, after](gems_model &g) { put(g, dst, after); },
             [dst, before](gems_model &g) { put(g, dst, before); });
}

void remove(App &a, int slot)
{
    gems_model *m = app_model(a);
    if (!m || !gems_sample_used(m, slot)) return;
    SlotSnap before = take(m->sample[slot]);
    app_edit(a, "delete sample", BANK_SAMPLES, 0,
             [slot](gems_model &g) { gems_sample_clear(&g, slot); },
             [slot, before](gems_model &g) { put(g, slot, before); });
}

void swap_slots(App &a, int i, int j)
{
    if (i < 0 || j < 0 || i >= GEMS_SLOTS || j >= GEMS_SLOTS || i == j) return;
    app_edit(a, "move sample", BANK_SAMPLES, 0,
             [i, j](gems_model &g) { std::swap(g.sample[i], g.sample[j]); },
             [i, j](gems_model &g) { std::swap(g.sample[i], g.sample[j]); });
}

void pad_end(App &a, int slot)
{
    gems_model *m = app_model(a);
    if (!m || !gems_sample_used(m, slot)) return;
    const gems_sample &s = m->sample[slot];
    size_t pad = (size_t)kPad * ((s.flags & GEMS_SAMPLE_PACKED) ? 2 : 1);
    if (!s.data || (size_t)s.file_len + pad > (size_t)kMaxFile) { a.message = "no room: a sample file is at most 65,535 bytes"; return; }
    SlotSnap before = take(s), after = before;
    size_t at = std::min<size_t>(s.data_len, (size_t)s.file_len - std::min<size_t>(s.trailer, s.file_len));
    after.d = std::make_shared<std::vector<uint8_t>>(*before.d);
    after.d->insert(after.d->begin() + at, pad, (uint8_t)((s.flags & GEMS_SAMPLE_SIGNED) ? 0x00 : 0x80));
    after.s.file_len = (uint16_t)(s.file_len + pad);
    after.s.data_len = after.d->size();
    app_edit(a, "pad sample end", BANK_SAMPLES, 0,
             [slot, after](gems_model &g) { put(g, slot, after); },
             [slot, before](gems_model &g) { put(g, slot, before); });
}

// ======================================================================
// Playing a sample whatever patch is selected

namespace {

struct PlayState {
    bool active = false, down = false;
    int ch = 0, midi = 60, patch = 0;
    unsigned long dac0 = 0;
    double idle_since = 0, start = 0;
} g_play;

}  // namespace

bool playing() { return g_play.active; }

void ui_open_import(const std::string &path, int slot);
void ui_close_import();

bool play_press(App &a, int slot)
{
    gems_model *m = app_model(a);
    if (!m || !a.eng || !gems_sample_used(m, slot) || !m->sample[slot].data) return false;
    if (g_play.active) return false;
    int ps = -1;
    for (int i = GEMS_SLOTS - 1; i >= 0; i--)
        if (!gems_patch_used(m, i)) { ps = i; break; }
    if (ps < 0) { a.message = "no free patch slot to play the sample with"; return false; }
    gems_patch saved = m->patch[ps];
    gems_patch_new(&m->patch[ps], GEMS_PATCH_DIGITAL, "(sample test)");
    gems_packed p;
    if (gems_pack(m, nullptr, &p) == 0) engine_set_bank(a.eng, GEMS_BANK_PATCHES, p.patches, p.patches_len);
    gems_packed_free(&p);
    m->patch[ps] = saved;                              // the model never keeps the temporary patch
    g_play.active = true;
    g_play.down = true;
    g_play.ch = a.channel;
    g_play.patch = ps;
    g_play.midi = midi_note_for(slot);
    g_play.dac0 = a.meters.dac_writes;
    g_play.idle_since = 0;
    g_play.start = ImGui::GetTime();
    engine_prog_change(a.eng, g_play.ch, ps);
    app_note_on(a, g_play.midi);
    return true;
}

void play_release(App &a)
{
    if (!g_play.active || !g_play.down) return;
    g_play.down = false;
    app_note_off(a, g_play.midi);
}

// Called every frame: once the sample has stopped, the driver gets its real patch bank back.
void play_poll(App &a)
{
    if (!g_play.active) return;
    double now = ImGui::GetTime();
    if (a.meters.dac_writes != g_play.dac0 || g_play.down) {
        g_play.dac0 = a.meters.dac_writes;
        g_play.idle_since = now;
        if (now - g_play.start < 30) return;
    }
    if (now - g_play.idle_since < 0.25 && now - g_play.start < 30) return;
    if (g_play.down) { g_play.down = false; app_note_off(a, g_play.midi); }
    g_play.active = false;
    a.pushed[0].clear();                               // force the real patch bank back into the driver
    app_push_banks(a, BANK_PATCHES);
    if (a.eng) engine_prog_change(a.eng, a.channel, a.sel_patch);
}

namespace {

// ======================================================================
// the panel

bool file_dialog(bool save, const wchar_t *title, const COMDLG_FILTERSPEC *filters, UINT nf, const wchar_t *defext, const std::string &defname, std::string &out)
{
    bool ok = false;
    IFileDialog *dlg = nullptr;
    HRESULT hr = save ? CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS((IFileSaveDialog **)&dlg))
                      : CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_PPV_ARGS((IFileOpenDialog **)&dlg));
    if (FAILED(hr)) return false;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM);
    dlg->SetTitle(title);
    dlg->SetFileTypes(nf, filters);
    if (defext) dlg->SetDefaultExtension(defext);
    if (!defname.empty()) {
        wchar_t w[260];
        MultiByteToWideChar(CP_UTF8, 0, defname.c_str(), -1, w, 260);
        dlg->SetFileName(w);
    }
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

void tip(const char *fmt, ...)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) return;
    char b[800];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    ImGui::SetTooltip("%s", b);
}

const ImVec4 kWarn(0.94f, 0.55f, 0.30f, 1.0f);

void wrapped(const ImVec4 &col, const char *fmt, ...)
{
    char b[900];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(b);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

bool g_force_close = false;

struct ImportDialog {
    bool want_open = false;
    std::string path;
    Source src;
    bool loaded = false;
    std::string err;
    RawOptions raw;
    ConvertOptions opt;
    int mode = 0;                   // 0 convert, 1 as is
    char name[GEMS_SAMPLE_NAME_LEN] = "";
    int slot = 0;
    Converted cv;
    bool cv_valid = false;
    int raw_rate_i = 10653;
} g_imp;

void import_reconvert()
{
    if (g_imp.loaded) { g_imp.cv = convert(g_imp.src, g_imp.opt); g_imp.cv_valid = true; }
}

void import_load(const std::string &path)
{
    g_imp.path = path;
    g_imp.err.clear();
    g_imp.loaded = load_source(path, g_imp.raw, g_imp.src, g_imp.err);
    if (g_imp.loaded) {
        snprintf(g_imp.name, sizeof g_imp.name, "%s", g_imp.src.name.c_str());
        // the rate code nearest the file's own rate
        int best = 5;
        for (int c = 5; c <= 10; c++)
            if (std::fabs(rate_hz(c) - g_imp.src.rate) < std::fabs(rate_hz(best) - g_imp.src.rate)) best = c;
        g_imp.opt.rate_code = best;
        import_reconvert();
    }
}

void draw_wave_preview(const std::vector<uint8_t> &d, ImVec2 size)
{
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), ImGui::GetColorU32(ImGuiCol_ChildBg), 3);
    float mid = p.y + size.y / 2;
    dl->AddLine(ImVec2(p.x, mid), ImVec2(p.x + size.x, mid), IM_COL32(128, 128, 128, 60));
    if (!d.empty()) {
        int W = (int)size.x;
        for (int c = 0; c < W; c++) {
            size_t i0 = d.size() * c / W, i1 = std::max(i0 + 1, d.size() * (c + 1) / W);
            int lo = 255, hi = 0;
            for (size_t i = i0; i < i1 && i < d.size(); i++) { lo = std::min<int>(lo, d[i]); hi = std::max<int>(hi, d[i]); }
            dl->AddLine(ImVec2(p.x + c, mid - (hi - 128) / 128.0f * size.y * 0.48f), ImVec2(p.x + c, mid - (lo - 128) / 128.0f * size.y * 0.48f - 1),
                        ImGui::GetColorU32(ImGuiCol_SliderGrab));
        }
    }
    ImGui::Dummy(size);
}

void import_popup(App &a, gems_model *m)
{
    if (g_imp.want_open) { ImGui::OpenPopup("Import sample"); g_imp.want_open = false; }
    ImGui::SetNextWindowSize(ImVec2(640, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Import sample", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (g_force_close) { g_force_close = false; ImGui::CloseCurrentPopup(); ImGui::EndPopup(); return; }
    static const COMDLG_FILTERSPEC filt[] = { { L"Audio (*.wav;*.iff;*.8svx;*.raw;*.snd;*.bin)", L"*.wav;*.iff;*.8svx;*.raw;*.snd;*.bin" }, { L"All files", L"*.*" } };
    char pbuf[512];
    snprintf(pbuf, sizeof pbuf, "%s", g_imp.path.c_str());
    ImGui::SetNextItemWidth(470);
    if (ImGui::InputText("##path", pbuf, sizeof pbuf, ImGuiInputTextFlags_EnterReturnsTrue)) import_load(pbuf);
    ImGui::SameLine();
    if (ImGui::Button("Browse...")) {
        std::string p;
        if (file_dialog(false, L"Import a sample", filt, 2, nullptr, "", p)) import_load(p);
    }
    if (!g_imp.err.empty()) ImGui::TextColored(kWarn, "%s", g_imp.err.c_str());
    if (g_imp.loaded) {
        ImGui::TextDisabled("%s", g_imp.src.format.c_str());
        bool is_raw = g_imp.src.format.rfind("raw", 0) == 0;
        if (is_raw) {
            bool ch = false;
            ImGui::SetNextItemWidth(120);
            ch |= ImGui::InputInt("Source rate (Hz)", &g_imp.raw_rate_i, 0, 0);
            ImGui::SameLine();
            ch |= ImGui::Checkbox("Signed", &g_imp.raw.is_signed);
            if (ch) {
                g_imp.raw.rate = std::max(1000, g_imp.raw_rate_i);
                std::string pth = g_imp.path;
                int rc = g_imp.opt.rate_code;
                import_load(pth);
                g_imp.opt.rate_code = rc;
                import_reconvert();
            }
        }
        int dest = g_imp.slot;
        ImGui::SetNextItemWidth(70);
        ImGui::InputInt("Into sample", &dest, 0, 0);
        g_imp.slot = std::clamp(dest, 0, GEMS_SLOTS - 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(220);
        ImGui::InputText("Name", g_imp.name, sizeof g_imp.name);
        if (gems_sample_used(m, g_imp.slot)) {
            wrapped(kWarn, "Sample %d (%s) is in use: importing replaces it (undoable).", g_imp.slot, m->sample[g_imp.slot].name);
        }
        ImGui::RadioButton("Convert to 8-bit mono at a GEMS rate", &g_imp.mode, 0);
        ImGui::SameLine();
        ImGui::RadioButton("Use the file's bytes as they are", &g_imp.mode, 1);
        tip("As is: the way the DOS editor loads a file. A WAV or 8SVX is kept whole, with its header and trailer skipped by the\nheader/trailer lengths; the file must already be 8-bit mono at a rate you choose afterwards.");
        if (g_imp.mode == 0) {
            bool ch = false;
            ImGui::SetNextItemWidth(250);
            char cur[64];
            snprintf(cur, sizeof cur, "%d: %.0f Hz", g_imp.opt.rate_code, rate_hz(g_imp.opt.rate_code));
            if (ImGui::BeginCombo("Playback rate", cur)) {
                for (int c = 5; c <= 10; c++) {
                    char it[96];
                    snprintf(it, sizeof it, "%d: %.0f Hz (the manual says %.1f kHz)", c, rate_hz(c), gems_rate_hz(c) / 1000.0);
                    if (ImGui::Selectable(it, g_imp.opt.rate_code == c)) { g_imp.opt.rate_code = c; ch = true; }
                }
                ImGui::EndCombo();
            }
            tip("The DAC is fed by the YM2612's timer: 53267 / code Hz. Lower rates take less room and sound duller.");
            ch |= ImGui::Checkbox("Normalise", &g_imp.opt.normalise);
            ImGui::SameLine();
            ch |= ImGui::Checkbox("Dither", &g_imp.opt.dither);
            ImGui::SameLine();
            ch |= ImGui::Checkbox("Pad the end with 256 bytes of silence", &g_imp.opt.pad);
            tip("The driver stops the DAC when it loads the last block of a sample, which cuts off the last 129-256 bytes.\nThe silence takes that cut instead of your sound.");
            if (ch) import_reconvert();
            if (g_imp.cv_valid) {
                long n = (long)g_imp.cv.data.size();
                ImGui::Text("Result: %ld bytes (%.2f s at %.0f Hz)%s", n, g_imp.cv.frames / rate_hz(g_imp.opt.rate_code), rate_hz(g_imp.opt.rate_code),
                            g_imp.cv.truncated ? ", cut to the 65,535 bytes a sample file can hold" : "");
                ImGui::TextDisabled("Source peak %.2f%s%s. Sample bank: %ld of %u bytes used, %ld left (this sample replaces %ld).",
                                    g_imp.cv.peak, g_imp.cv.clipped ? "" : "", g_imp.cv.clipped ? ", some samples clip" : "",
                                    total_bank_bytes(m), GEMS_SAMPLE_MAX, (long)GEMS_SAMPLE_MAX - total_bank_bytes(m),
                                    gems_sample_used(m, g_imp.slot) ? layout(m->sample[g_imp.slot]).bytes : 0L);
                if (g_imp.cv.truncated) ImGui::TextColored(kWarn, "The source is longer than fits; the first %.2f s are used.", g_imp.cv.frames / rate_hz(g_imp.opt.rate_code));
                if (g_imp.src.loop_start >= 0)
                    ImGui::TextDisabled("The 8SVX file has a loop; it becomes the sample's loop if it is %d bytes or longer.", kMinLoop);
                draw_wave_preview(g_imp.cv.data, ImVec2(620, 90));
            }
        }
    }
    ImGui::Separator();
    bool can = g_imp.loaded && (g_imp.mode == 1 || g_imp.cv_valid);
    ImGui::BeginDisabled(!can);
    if (ImGui::Button("Import", ImVec2(110, 0))) {
        bool ok = g_imp.mode == 0 ? import_converted(a, g_imp.slot, g_imp.src, g_imp.opt, g_imp.name) : import_as_is(a, g_imp.slot, g_imp.path);
        if (ok) { g_selected = g_imp.slot; ImGui::CloseCurrentPopup(); }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(110, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void open_import(App &a, int slot)
{
    (void)a;
    g_imp.want_open = true;
    g_imp.slot = slot;
}

// ---- waveform with markers ----

struct WaveView {
    double start = 0, span = 0;
    int slot = -1;
} g_view;

void waveform(App &a, int slot, ImVec2 size)
{
    gems_model *m = app_model(a);
    const gems_sample &s = m->sample[slot];
    ImDrawList *dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    const double fl = std::max<double>(1, s.file_len);
    const int unit = (s.flags & GEMS_SAMPLE_PACKED) ? 2 : 1;
    bool looped = s.flags & GEMS_SAMPLE_LOOPED;
    if (g_view.slot != slot || g_view.span <= 0 || g_view.span > fl) { g_view.slot = slot; g_view.start = 0; g_view.span = fl; }
    g_view.start = std::clamp(g_view.start, 0.0, fl - g_view.span);

    const float padt = 16, padb = 18;
    ImVec2 q0(p.x, p.y + padt), q1(p.x + size.x, p.y + size.y - padb);
    float W = q1.x - q0.x, H = q1.y - q0.y;
    auto X = [&](double pos) { return (float)(q0.x + (pos - g_view.start) / g_view.span * W); };
    auto pos_at = [&](float mx) { return g_view.start + (mx - q0.x) / W * g_view.span; };

    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), ImGui::GetColorU32(ImGuiCol_ChildBg), 3);
    float mid = (q0.y + q1.y) / 2;
    dl->PushClipRect(ImVec2(q0.x, p.y), ImVec2(q1.x, p.y + size.y), true);
    // regions: skipped header, loop, the part the driver never sends, skipped trailer
    Layout L = layout(s);
    double hdr = s.header, trl_at = fl - s.trailer;
    dl->AddRectFilled(ImVec2(X(0), q0.y), ImVec2(X(hdr), q1.y), IM_COL32(0, 0, 0, 90));
    dl->AddRectFilled(ImVec2(X(trl_at), q0.y), ImVec2(X(fl), q1.y), IM_COL32(0, 0, 0, 90));
    if (looped) {
        double ls = hdr + (double)s.loop_start * unit, le = hdr + ((double)s.loop_end + 1) * unit;
        dl->AddRectFilled(ImVec2(X(ls), q0.y), ImVec2(X(le), q1.y), L.loop_ok ? IM_COL32(90, 160, 255, 34) : IM_COL32(240, 120, 70, 44));
        dl->AddRectFilled(ImVec2(X(le), q0.y), ImVec2(X(trl_at), q1.y), IM_COL32(0, 0, 0, 70));
    } else if (L.cut > 0 && s.data) {
        double cut_at = hdr + (double)L.played * unit;
        dl->AddRectFilled(ImVec2(X(cut_at), q0.y), ImVec2(X(trl_at), q1.y), IM_COL32(240, 90, 60, 36));
    }
    dl->AddLine(ImVec2(q0.x, mid), ImVec2(q1.x, mid), IM_COL32(128, 128, 128, 80));

    // the samples
    ImU32 col = ImGui::GetColorU32(ImGuiCol_SliderGrab);
    if (s.data && s.data_len) {
        double spp = g_view.span / W;
        if (spp >= 1.0) {
            int Wi = (int)W;
            for (int c = 0; c < Wi; c++) {
                size_t i0 = (size_t)(g_view.start + c * spp), i1 = (size_t)std::max<double>(i0 + 1, g_view.start + (c + 1) * spp);
                if (i0 >= s.data_len) break;
                int lo = 255, hi = 0;
                for (size_t i = i0; i < i1 && i < s.data_len; i++) { int v = dac_value(s, i); lo = std::min(lo, v); hi = std::max(hi, v); }
                dl->AddLine(ImVec2(q0.x + c + 0.5f, mid - (hi - 128) / 128.0f * H * 0.5f), ImVec2(q0.x + c + 0.5f, mid - (lo - 128) / 128.0f * H * 0.5f - 1.0f), col);
            }
        } else {
            size_t i0 = (size_t)std::max(0.0, std::floor(g_view.start)), i1 = (size_t)std::ceil(g_view.start + g_view.span) + 1;
            ImVec2 prev(0, 0);
            for (size_t i = i0; i < i1 && i < s.data_len; i++) {
                ImVec2 pt(X((double)i + 0.5), mid - (dac_value(s, i) - 128) / 128.0f * H * 0.5f);
                if (i > i0) dl->AddLine(prev, pt, col, 1.5f);
                if (spp < 0.25) dl->AddCircleFilled(pt, 2.5f, col);
                prev = pt;
            }
        }
    } else {
        dl->AddText(ImVec2(q0.x + 10, mid - 8), ImGui::GetColorU32(ImGuiCol_TextDisabled), s.data ? "(empty file)" : "no sample file found for this slot");
    }
    dl->PopClipRect();

    // ruler: time in ms at the playback rate
    {
        double hz = rate_hz(s.rate ? s.rate : 5) * (unit == 2 ? 1.0 : 1.0);
        double span_ms = g_view.span / hz * 1000.0;
        static const double steps[] = { 1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000 };
        double st = 5000;
        for (double c : steps) if (c / span_ms * W >= 70) { st = c; break; }
        double t0 = std::ceil(g_view.start / hz * 1000.0 / st) * st;
        for (double t = t0; t / 1000.0 * hz <= g_view.start + g_view.span; t += st) {
            float x = X(t / 1000.0 * hz);
            dl->AddLine(ImVec2(x, q1.y), ImVec2(x, q1.y + 4), IM_COL32(128, 128, 128, 140));
            char b[24];
            snprintf(b, sizeof b, st >= 1000 ? "%.1f s" : "%.0f ms", st >= 1000 ? t / 1000.0 : t);
            dl->AddText(ImVec2(x + 3, q1.y + 2), ImGui::GetColorU32(ImGuiCol_TextDisabled), b);
        }
    }

    // zoom and scroll with the wheel
    ImGui::SetCursorScreenPos(p);
    ImGui::PushID("wave");
    ImGui::InvisibleButton("##area", size);
    bool hov = ImGui::IsItemHovered();
    if (hov && ImGui::GetIO().MouseWheel != 0) {
        ImVec2 mp = ImGui::GetIO().MousePos;
        double anchor = pos_at(mp.x), f = std::pow(1.25, -ImGui::GetIO().MouseWheel);
        double ns = std::clamp(g_view.span * f, std::min(32.0, fl), fl);
        double frac = W > 0 ? (mp.x - q0.x) / W : 0.5;
        g_view.span = ns;
        g_view.start = std::clamp(anchor - frac * ns, 0.0, fl - ns);
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f) && g_view.span < fl) {
        g_view.start = std::clamp(g_view.start - ImGui::GetIO().MouseDelta.x / W * g_view.span, 0.0, fl - g_view.span);
    }

    // markers
    struct Marker { const char *id; const char *label; double at; ImU32 colr; int kind; bool enabled; };
    Marker mk[4] = {
        { "start", "start", hdr, IM_COL32(120, 220, 120, 255), 0, true },
        { "end", "end", trl_at, IM_COL32(120, 220, 120, 255), 1, true },
        { "ls", "loop start", hdr + (double)s.loop_start * unit, IM_COL32(110, 170, 255, 255), 2, looped },
        { "le", "loop end", hdr + ((double)s.loop_end + 1) * unit, IM_COL32(110, 170, 255, 255), 3, looped } };
    int active_marker = -1;
    for (int i = 0; i < 4; i++) {
        if (!mk[i].enabled) continue;
        float x = X(mk[i].at);
        if (x < q0.x - 8 || x > q1.x + 8) continue;
        ImGui::SetCursorScreenPos(ImVec2(x - 5, p.y));
        ImGui::PushID(mk[i].id);
        ImGui::InvisibleButton("##m", ImVec2(10, size.y));
        bool act = ImGui::IsItemActive(), mh = ImGui::IsItemHovered();
        if (mh || act) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        dl->AddLine(ImVec2(x, p.y + 12), ImVec2(x, q1.y), mk[i].colr, act || mh ? 2.5f : 1.5f);
        dl->AddTriangleFilled(ImVec2(x - 5, p.y + 2), ImVec2(x + 5, p.y + 2), ImVec2(x, p.y + 12), mk[i].colr);
        if (mh && !act)
            ImGui::SetTooltip("%s: file byte %.0f", mk[i].label, mk[i].at);
        if (act) {
            active_marker = i;
            double pos = std::round(pos_at(ImGui::GetIO().MousePos.x));
            double lo_unit = unit;
            switch (mk[i].kind) {
            case 0:
                set_fields(a, slot, "move sample start", K(slot, 20), [&](gems_sample &t) {
                    t.header = (uint16_t)std::clamp(pos, 0.0, std::max(0.0, (double)t.file_len - t.trailer - 1)); });
                break;
            case 1:
                set_fields(a, slot, "move sample end", K(slot, 21), [&](gems_sample &t) {
                    t.trailer = (uint16_t)std::clamp((double)t.file_len - pos, 0.0, std::max(0.0, (double)t.file_len - t.header - 1)); });
                break;
            case 2:
                set_fields(a, slot, "move loop start", K(slot, 22), [&](gems_sample &t) {
                    t.loop_start = (uint16_t)std::clamp(std::round((pos - t.header) / lo_unit), 0.0, (double)t.loop_end); });
                break;
            case 3:
                set_fields(a, slot, "move loop end", K(slot, 23), [&](gems_sample &t) {
                    double total = ((double)t.file_len - t.trailer - t.header) / lo_unit;
                    t.loop_end = (uint16_t)std::clamp(std::round((pos - t.header) / lo_unit) - 1, (double)t.loop_start, std::max(0.0, total - 1)); });
                break;
            }
        }
        ImGui::PopID();
    }
    ImGui::PopID();
    (void)active_marker;
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + size.y + 2));
}

void list_panel(App &a, gems_model *m)
{
    static bool show_empty = false;
    int &sel = g_selected;
    sel = std::clamp(sel, 0, GEMS_SLOTS - 1);
    bool used = gems_sample_used(m, sel);
    if (ImGui::Button("Import")) open_import(a, used ? first_free(m, sel) < 0 ? sel : first_free(m, sel) : sel);
    tip("Import a WAV, IFF 8SVX or raw 8-bit file into the selected slot (or the next free one).");
    ImGui::SameLine();
    if (ImGui::Button("Copy") && used) {
        int d = first_free(m, sel + 1);
        if (d < 0) a.message = "all 128 sample slots are in use";
        else { duplicate_to(a, sel, d); sel = d; }
    }
    ImGui::SameLine();
    if (ImGui::Button("Del") && used) remove(a, sel);
    ImGui::SameLine();
    bool up = ImGui::Button("Up");
    ImGui::SameLine();
    bool dn = ImGui::Button("Dn");
    if ((up || dn) && used) {
        int d = sel + (up ? -1 : 1);
        if (d >= 0 && d < GEMS_SLOTS) { swap_slots(a, sel, d); sel = d; }
    }
    tip("The sample number is the key that plays it on a digital patch: moving a sample changes its key.\nSamples 0-47 are C4-B7, 48-95 are C0-B3.");
    ImGui::Checkbox("Show empty slots", &show_empty);
    if (ImGui::BeginTable("samples", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 30);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthFixed, 38);
        ImGui::TableSetupColumn("Bytes", ImGuiTableColumnFlags_WidthFixed, 48);
        ImGui::TableSetupColumn("Fl", ImGuiTableColumnFlags_WidthFixed, 38);
        ImGui::TableHeadersRow();
        for (int i = 0; i < GEMS_SLOTS; i++) {
            bool u = gems_sample_used(m, i);
            if (!u && !show_empty && i != sel) continue;
            const gems_sample &s = m->sample[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char num[16];
            snprintf(num, sizeof num, "%d", i);
            if (!u) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(num, sel == i, ImGuiSelectableFlags_SpanAllColumns)) sel = i;
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(u ? s.name : "-");
            ImGui::TableNextColumn();
            if (u) ImGui::TextUnformatted(note_name(midi_note_for(i)).c_str());
            ImGui::TableNextColumn();
            if (u) ImGui::Text("%ld", layout(s).bytes);
            ImGui::TableNextColumn();
            if (u) ImGui::Text("%c%c%c%c", s.flags & GEMS_SAMPLE_LOOPED ? 'L' : '-', s.flags & GEMS_SAMPLE_CLIP ? 'C' : '-',
                               s.flags & GEMS_SAMPLE_SIGNED ? 'S' : '-', s.flags & GEMS_SAMPLE_PACKED ? 'P' : '-');
            if (!u) ImGui::PopStyleColor();
        }
        ImGui::EndTable();
    }
}

void detail_panel(App &a, gems_model *m, int slot)
{
    if (!gems_sample_used(m, slot)) {
        ImGui::Text("Sample %d is empty.", slot);
        ImGui::TextDisabled("Plays on %s with a digital patch.", note_name(midi_note_for(slot)).c_str());
        if (ImGui::Button("Import a sound here...")) open_import(a, slot);
        return;
    }
    const gems_sample &s = m->sample[slot];

    // title row
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Sample %d", slot);
    ImGui::SameLine();
    char name[GEMS_SAMPLE_NAME_LEN];
    snprintf(name, sizeof name, "%s", s.name);
    ImGui::SetNextItemWidth(190);
    if (ImGui::InputText("##name", name, sizeof name)) rename(a, slot, name, K(slot, 0));
    tip("Names are for your convenience: the driver uses only the sample number.");
    ImGui::SameLine();
    if (ImGui::Button("Import...")) open_import(a, slot);
    ImGui::SameLine();
    if (ImGui::Button("Export WAV...") && s.data) {
        static const COMDLG_FILTERSPEC f[] = { { L"WAVE (*.wav)", L"*.wav" } };
        std::string out;
        if (file_dialog(true, L"Export the sample as WAV", f, 1, L"wav", std::string(name) + ".wav", out))
            a.message = export_wav(s, out) ? "exported " + out : "could not write " + out;
    }
    tip("Writes what the DAC is sent: the bytes between the start and end markers, signed and 4-bit settings applied, at the playback rate.");
    ImGui::SameLine();
    bool can_play = a.eng && s.data;
    ImGui::BeginDisabled(!can_play);
    ImGui::Button("Hold to play");
    bool want = ImGui::IsItemActive() && can_play;
    ImGui::EndDisabled();
    tip("Plays this sample whatever patch is selected: a digital patch is put in a free patch slot of the driver for the duration and\ntaken out afterwards. Hold for a looped sample.");
    static bool panel_hold = false;                 // only a press made with this button is released by it
    if (want && !playing()) { play_press(a, slot); panel_hold = true; }
    if (!want && playing() && panel_hold) play_release(a);
    if (!want) panel_hold = false;
    bool dig = a.sel_patch >= 0 && a.sel_patch < GEMS_SLOTS && m->patch[a.sel_patch].type == GEMS_PATCH_DIGITAL && gems_patch_used(m, a.sel_patch);
    ImGui::BeginDisabled(!dig || !a.eng);
    ImGui::Button("Hold: play via patch");
    bool want2 = ImGui::IsItemActive() && dig;
    ImGui::EndDisabled();
    tip("Plays note %s on channel %d with the selected digital patch (%d), as the keyboard would.", note_name(midi_note_for(slot)).c_str(), a.channel + 1, a.sel_patch);
    static bool held2 = false;
    if (want2 && !held2) { held2 = true; app_note_on(a, midi_note_for(slot)); }
    if (!want2 && held2) { held2 = false; app_note_off(a, midi_note_for(slot)); }

    // parameters
    ImGui::Separator();
    if (ImGui::BeginTable("params", 4, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("a", ImGuiTableColumnFlags_WidthFixed, 84);
        ImGui::TableSetupColumn("b", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("c", ImGuiTableColumnFlags_WidthFixed, 96);
        ImGui::TableSetupColumn("d", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Rate");
        ImGui::TableNextColumn();
        {
            char cur[64];
            snprintf(cur, sizeof cur, "%d: %.0f Hz", s.rate, rate_hz(s.rate));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##rate", cur)) {
                for (int c = 5; c <= 10; c++) {
                    char it[96];
                    snprintf(it, sizeof it, "%d: %.0f Hz  (manual: %.1f kHz)", c, rate_hz(c), gems_rate_hz(c) / 1000.0);
                    if (ImGui::Selectable(it, s.rate == c)) set_fields(a, slot, "sample rate", 0, [&](gems_sample &t) { t.rate = (uint16_t)c; });
                }
                ImGui::EndCombo();
            }
            tip("Playback rate code, written to byte 0 of the descriptor (low nibble).\nThe DAC is fed by the YM2612 timer: 53267 / code Hz. A sequence's Sample Rate event can override it.");
        }
        ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Key");
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s (MIDI %d)", note_name(midi_note_for(slot)).c_str(), midi_note_for(slot));
        tip("Which key plays this sample on a digital patch: the driver takes sample = note - 48 for notes 48-95 (C4-B7) and note + 48\nbelow that (C0-B3); measured, not just read from the manual.");

        auto flag = [&](const char *label, unsigned bit, const char *help) {
            bool v = s.flags & bit;
            if (ImGui::Checkbox(label, &v))
                set_fields(a, slot, label, 0, [&](gems_sample &t) { t.flags = (uint16_t)(v ? (t.flags | bit) : (t.flags & ~bit)); });
            tip("%s", help);
        };
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted("Flags");
        ImGui::TableNextColumn();
        flag("Looped", GEMS_SAMPLE_LOOPED, "Plays from the start to the loop end, then repeats loop start..loop end until the note is released.\nAfter the release the driver finishes the current pass and stops: the part after the loop end is never played.\nThe loop must be 128 bytes or longer or it does not loop correctly (measured).");
        ImGui::SameLine();
        flag("Clip at note off", GEMS_SAMPLE_CLIP, "Stops the sample at the note off (within 128 bytes). Without it a plain sample plays on to its end\nand a looped one stops after the current pass.");
        ImGui::TableNextColumn(); ImGui::TextUnformatted("Data");
        ImGui::TableNextColumn();
        flag("Signed", GEMS_SAMPLE_SIGNED, "The file holds signed bytes: the compiler adds $80 (confirmed on the DAC). 8SVX files are signed, WAV is not.");
        ImGui::SameLine();
        flag("4-bit", GEMS_SAMPLE_PACKED, "Two samples per byte: the file's byte pairs are folded into one byte of high nibbles, halving the bank space.\nThe DAC gets 16 levels. Loop points then count bank bytes (two samples each). Confirmed on the DAC.");

        auto num = [&](const char *label, const char *id, int value, int lo, int hi, int param, auto setter, const char *help) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(label);
            ImGui::TableNextColumn();
            int v = value;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputInt(id, &v, 1, 128)) set_fields(a, slot, label, K(slot, param), [&](gems_sample &t) { setter(t, std::clamp(v, lo, hi)); });
            tip("%s", help);
        };
        int fl = s.file_len;
        num("Header", "##hdr", s.header, 0, std::max(0, fl - s.trailer - 1), 1, [](gems_sample &t, int v) { t.header = (uint16_t)v; },
            "Bytes skipped at the start of the file (a WAV or IFF header, or a click).");
        ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Trailer");
        ImGui::TableNextColumn();
        {
            int v = s.trailer;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputInt("##trl", &v, 1, 128))
                set_fields(a, slot, "sample trailer", K(slot, 2), [&](gems_sample &t) { t.trailer = (uint16_t)std::clamp(v, 0, std::max(0, (int)t.file_len - t.header - 1)); });
            tip("Bytes ignored at the end of the file.");
        }
        int unit = (s.flags & GEMS_SAMPLE_PACKED) ? 2 : 1, total = std::max(1, (fl - s.trailer - s.header) / unit);
        ImGui::BeginDisabled(!(s.flags & GEMS_SAMPLE_LOOPED));
        num("Loop start", "##ls", s.loop_start, 0, s.loop_end, 3, [](gems_sample &t, int v) { t.loop_start = (uint16_t)v; },
            "First sample of the repeated section, counted from the header (in bank bytes when packed).");
        ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted("Loop end");
        ImGui::TableNextColumn();
        {
            int v = s.loop_end;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputInt("##le", &v, 1, 128))
                set_fields(a, slot, "loop end", K(slot, 4), [&](gems_sample &t) { t.loop_end = (uint16_t)std::clamp(v, (int)t.loop_start, total - 1); });
            tip("Last sample of the repeated section (inclusive).");
        }
        ImGui::EndDisabled();
        ImGui::EndTable();
    }

    // facts and warnings
    Layout L = layout(s);
    const double hz = rate_hz(s.rate ? s.rate : 5);
    long dac_samples = (s.flags & GEMS_SAMPLE_PACKED) ? L.bytes * 2 : L.bytes;
    char fname[GEMS_SAMPLE_FILE_LEN + 1];
    snprintf(fname, sizeof fname, "%.*s", (int)GEMS_SAMPLE_FILE_LEN, s.file);
    wrapped(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "File %s, %u bytes (%s), header %u, trailer %u. Bank: %ld bytes = %ld samples = %.2f s at %.0f Hz. Descriptor byte 0 = $%02X.",
                        fname, s.file_len, s.data ? "loaded" : "not found", s.header, s.trailer, L.bytes, dac_samples, dac_samples / hz, hz,
                        (unsigned)(((s.flags & 0xF) << 4) + s.rate));
    wrapped(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "Sample bank: %ld of %u bytes used (the emulator's limit); one sample file holds at most %d bytes.", total_bank_bytes(m), GEMS_SAMPLE_MAX, kMaxFile);
    if (s.flags & GEMS_SAMPLE_LOOPED) {
        wrapped(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "Descriptor: plays %ld bytes, then loops %ld; the %ld bytes after the loop end are never played.", L.first, L.loop_len, L.after);
        if (!L.loop_ok) wrapped(kWarn, "Loop is %ld bytes: loops shorter than 128 do not loop correctly in the driver (measured). Lengthen it.", L.loop_len);
    } else {
        if (!L.audible)
            wrapped(kWarn, L.bytes <= 128 ? "%ld bytes: the driver switches the DAC off before this sample can be heard (128 bytes or fewer)."
                                                      : "%ld bytes: the driver sends only a few bytes of a sample this short.", L.bytes);
        else if (L.cut > 0) {
            wrapped(kWarn, "The driver sends about %ld of the %ld bytes: loading the last block stops the DAC, so the last ~%ld are never heard.",
                               L.played, L.bytes, L.cut);
            ImGui::SameLine();
            if (ImGui::SmallButton("Add 256 bytes of silence")) pad_end(a, slot);
            tip("Inserts silence before the trailer so the cut falls on it, not on your sound (undoable).");
        }
    }
    if (!s.data) wrapped(kWarn, "No sample file was found beside the project, so this slot compiles as silence.");

    float avail = ImGui::GetContentRegionAvail().y;
    wrapped(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "Wheel zooms, drag pans. Markers: green start/end, blue loop start/end. Dark = skipped, red = never sent by the driver.");
    waveform(a, slot, ImVec2(ImGui::GetContentRegionAvail().x, std::clamp(avail - 70.0f, 110.0f, 340.0f)));
    // scroll bar
    {
        double fl2 = std::max<double>(1, s.file_len);
        float v = (float)g_view.start, hi = (float)std::max(0.0, fl2 - g_view.span);
        ImGui::BeginDisabled(hi <= 0);
        ImGui::SetNextItemWidth(-130);
        if (ImGui::SliderFloat("##scroll", &v, 0, std::max(hi, 0.001f), "view from byte %.0f")) g_view.start = v;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::SmallButton("Fit")) { g_view.start = 0; g_view.span = fl2; }
        ImGui::SameLine();
        if (ImGui::SmallButton("Zoom in")) { g_view.span = std::max(std::min(32.0, fl2), g_view.span * 0.5); g_view.start = std::min(g_view.start, fl2 - g_view.span); }
        ImGui::SameLine();
        if (ImGui::SmallButton("Out")) { g_view.span = std::min(fl2, g_view.span * 2); g_view.start = std::clamp(g_view.start, 0.0, fl2 - g_view.span); }
    }
}

}  // namespace

}  // namespace sampedit

void panel_sample_editor(App &a)
{
    ImGui::Begin("Sample Editor");
    gems_model *m = app_model(a);
    if (!m) {
        ImGui::TextDisabled("No project open.");
        ImGui::End();
        return;
    }
    sampedit::play_poll(a);
    ImGui::BeginChild("##samplelist", ImVec2(300, 0), ImGuiChildFlags_Borders);
    sampedit::list_panel(a, m);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##sampledetail", ImVec2(0, 0), ImGuiChildFlags_None);
    sampedit::detail_panel(a, m, sampedit::g_selected);
    ImGui::EndChild();
    sampedit::import_popup(a, m);
    ImGui::End();
}

namespace sampedit {
void ui_open_import(const std::string &path, int slot)
{
    g_imp.want_open = true;
    g_imp.slot = slot;
    import_load(path);
}
void ui_close_import() { g_force_close = true; }
}  // namespace sampedit
