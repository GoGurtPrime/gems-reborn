/* engine.c - see engine.h */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <avrt.h>

#include "engine.h"
#include "resample.h"

/* The interface ids, spelled out: the C headers declare them but nothing in the SDK's libraries defines them. */
static const GUID G_IID_IMMDeviceEnumerator = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const GUID G_CLSID_MMDeviceEnumerator = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const GUID G_IID_IAudioClient = { 0x1CB9AD4C, 0xDBFA, 0x4C32, { 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2 } };
static const GUID G_IID_IAudioClient3 = { 0x7ED4EE07, 0x8E67, 0x4CD4, { 0x8C, 0x1A, 0x2B, 0x7A, 0x59, 0x87, 0xAD, 0x42 } };
static const GUID G_IID_IAudioRenderClient = { 0xF294ACFC, 0x3146, 0x4483, { 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2 } };
static const GUID G_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { C_START_SONG, C_STOP_SONG, C_TEMPO, C_PAUSE, C_RESUME, C_STOP_ALL, C_PROG, C_NOTE_ON,
       C_NOTE_OFF, C_BEND, C_SUSTAIN, C_PRIORITY, C_ENV, C_RETRIG, C_BANK };

typedef struct command {
    int type, a, b;
    uint8_t *data;              /* C_BANK: malloc'd copy, freed by the audio thread */
    size_t len;
} command;

#define QSIZE 2048

struct engine {
    gems *g;                    /* audio thread only once started */
    char error[256];

    SRWLOCK qlock;
    command q[QSIZE];
    int qn;
    volatile LONG dropped;
    unsigned long commands, banks;

    resampler *rs;
    volatile float volume;

    /* audio thread */
    HANDLE thread, stop_event, wake_event;
    volatile LONG running;
    IAudioClient *client;
    IAudioRenderClient *render;
    WAVEFORMATEX *fmt;
    int is_float;
    UINT32 buffer_frames, period_frames;
    int fade_in;                /* frames of fade-in left after an underrun */
    int dac_hold;

    /* published */
    engine_meters meters;       /* written by the audio thread */
    volatile LONG peak_l, peak_r;  /* x 1e6 */
    int16_t scope[ENGINE_SCOPE];
    volatile LONG scope_pos;
    engine_stats stats;
    double pad_sum;
    unsigned long pad_n;
    unsigned long last_dac;
    int dac_quiet;
};

/* ---- devices ---- */

static void wide_to_utf8(const wchar_t *w, char *out, int cap)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL))
        out[0] = 0;
}

static int com_init(void)
{
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    return hr == S_OK || hr == S_FALSE || hr == RPC_E_CHANGED_MODE;
}

int engine_list_devices(engine_device *out, int max)
{
    IMMDeviceEnumerator *en = NULL;
    IMMDeviceCollection *col = NULL;
    IMMDevice *def = NULL;
    wchar_t *defid = NULL;
    UINT n = 0, i;
    int count = 0;

    com_init();
    if (FAILED(CoCreateInstance(&G_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &G_IID_IMMDeviceEnumerator, (void **)&en)))
        return 0;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &def))) {
        IMMDevice_GetId(def, &defid);
        IMMDevice_Release(def);
    }
    if (SUCCEEDED(IMMDeviceEnumerator_EnumAudioEndpoints(en, eRender, DEVICE_STATE_ACTIVE, &col))) {
        IMMDeviceCollection_GetCount(col, &n);
        for (i = 0; i < n && count < max; i++) {
            IMMDevice *d = NULL;
            IPropertyStore *ps = NULL;
            wchar_t *id = NULL;
            if (FAILED(IMMDeviceCollection_Item(col, i, &d)))
                continue;
            out[count].name[0] = 0;
            if (SUCCEEDED(IMMDevice_GetId(d, &id))) {
                wide_to_utf8(id, out[count].id, sizeof out[count].id);
                out[count].is_default = defid && !wcscmp(id, defid);
                CoTaskMemFree(id);
            }
            if (SUCCEEDED(IMMDevice_OpenPropertyStore(d, STGM_READ, &ps))) {
                PROPVARIANT v;
                PropVariantInit(&v);
                if (SUCCEEDED(IPropertyStore_GetValue(ps, &PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
                    wide_to_utf8(v.pwszVal, out[count].name, sizeof out[count].name);
                PropVariantClear(&v);
                IPropertyStore_Release(ps);
            }
            IMMDevice_Release(d);
            count++;
        }
        IMMDeviceCollection_Release(col);
    }
    if (defid)
        CoTaskMemFree(defid);
    IMMDeviceEnumerator_Release(en);
    return count;
}

/* ---- queue ---- */

static void post(engine *e, int type, int a, int b)
{
    AcquireSRWLockExclusive(&e->qlock);
    if (e->qn < QSIZE) {
        command *c = &e->q[e->qn++];
        c->type = type; c->a = a; c->b = b; c->data = NULL; c->len = 0;
    } else {
        InterlockedIncrement(&e->dropped);
    }
    ReleaseSRWLockExclusive(&e->qlock);
}

void engine_start_song(engine *e, int s)         { post(e, C_START_SONG, s, 0); }
void engine_stop_song(engine *e, int s)          { post(e, C_STOP_SONG, s, 0); }
void engine_set_tempo(engine *e, int t)          { post(e, C_TEMPO, t, 0); }
void engine_pause_all(engine *e)                 { post(e, C_PAUSE, 0, 0); }
void engine_resume_all(engine *e)                { post(e, C_RESUME, 0, 0); }
void engine_stop_all(engine *e)                  { post(e, C_STOP_ALL, 0, 0); }
void engine_prog_change(engine *e, int c, int p) { post(e, C_PROG, c, p); }
void engine_note_on(engine *e, int c, int n)     { post(e, C_NOTE_ON, c, n); }
void engine_note_off(engine *e, int c, int n)    { post(e, C_NOTE_OFF, c, n); }
void engine_pitch_bend(engine *e, int c, int b)  { post(e, C_BEND, c, b); }
void engine_sustain(engine *e, int c, int on)    { post(e, C_SUSTAIN, c, on); }
void engine_set_priority(engine *e, int c, int p){ post(e, C_PRIORITY, c, p); }
void engine_set_env(engine *e, int c, int v)     { post(e, C_ENV, c, v); }
void engine_retrig_env(engine *e, int c, int on) { post(e, C_RETRIG, c, on); }
void engine_set_volume(engine *e, float v)       { e->volume = v < 0 ? 0 : v > 2 ? 2 : v; }

void engine_set_bank(engine *e, gems_bank_id which, const uint8_t *data, size_t len)
{
    uint8_t *copy = NULL;
    if (len) {
        copy = (uint8_t *)malloc(len);
        if (!copy)
            return;
        memcpy(copy, data, len);
    }
    AcquireSRWLockExclusive(&e->qlock);
    if (e->qn < QSIZE) {
        command *c = &e->q[e->qn++];
        c->type = C_BANK; c->a = (int)which; c->b = 0; c->data = copy; c->len = len;
        copy = NULL;
    } else {
        InterlockedIncrement(&e->dropped);
    }
    ReleaseSRWLockExclusive(&e->qlock);
    free(copy);
}

static void apply(engine *e, const command *c)
{
    gems *g = e->g;
    switch (c->type) {
    case C_START_SONG: gems_start_song(g, c->a); break;
    case C_STOP_SONG:  gems_stop_song(g, c->a); break;
    case C_TEMPO:      gems_set_tempo(g, c->a); break;
    case C_PAUSE:      gems_pause_all(g); break;
    case C_RESUME:     gems_resume_all(g); break;
    case C_STOP_ALL:   gems_stop_all(g); break;
    case C_PROG:       gems_prog_change(g, c->a, c->b); break;
    case C_NOTE_ON:    gems_note_on(g, c->a, c->b); break;
    case C_NOTE_OFF:   gems_note_off(g, c->a, c->b); break;
    case C_BEND:       gems_pitch_bend(g, c->a, c->b); break;
    case C_SUSTAIN:    gems_sustain(g, c->a, c->b); break;
    case C_PRIORITY:   gems_set_priority(g, c->a, c->b); break;
    case C_ENV:        gems_set_env(g, c->a, c->b); break;
    case C_RETRIG:     gems_retrig_env(g, c->a, c->b); break;
    case C_BANK:       gems_set_bank(g, (gems_bank_id)c->a, c->data, c->len); free(c->data); e->banks++; break;
    }
    e->commands++;
}

/* Audio thread: takes what is queued and applies it. */
static void drain(engine *e)
{
    command local[QSIZE];
    int n, i;
    AcquireSRWLockExclusive(&e->qlock);
    n = e->qn;
    memcpy(local, e->q, (size_t)n * sizeof(command));
    e->qn = 0;
    ReleaseSRWLockExclusive(&e->qlock);
    for (i = 0; i < n; i++)
        apply(e, &local[i]);
}

/* ---- rendering ---- */

static void update_meters(engine *e, const int16_t *src, size_t frames)
{
    int i;
    long pl = 0, pr = 0;
    LONG pos = e->scope_pos;
    size_t k;
    for (k = 0; k < frames; k++) {
        long l = src[k * 2], r = src[k * 2 + 1];
        if (labs(l) > pl) pl = labs(l);
        if (labs(r) > pr) pr = labs(r);
        e->scope[pos & (ENGINE_SCOPE - 1)] = (int16_t)((l + r) / 2);
        pos++;
    }
    e->scope_pos = pos;
    if (pl * 1000000L / 32768 > e->peak_l) e->peak_l = (LONG)(pl * 1000000L / 32768);
    if (pr * 1000000L / 32768 > e->peak_r) e->peak_r = (LONG)(pr * 1000000L / 32768);

    for (i = 0; i < 6; i++) {
        e->meters.fm_key[i] = gems_fm_key(e->g, i);
        e->meters.fm_keyons[i] = gems_fm_keyons(e->g, i);
        e->meters.fm_freq[i] = gems_fm_freq(e->g, i);
    }
    for (i = 0; i < 4; i++) {
        e->meters.psg_atten[i] = gems_psg_attenuation(e->g, i);
        e->meters.psg_period[i] = gems_psg_period(e->g, i);
    }
    {
        unsigned long d = gems_dac_writes(e->g);
        if (d != e->last_dac) { e->dac_quiet = 0; e->last_dac = d; }
        else if (e->dac_quiet < 1000000) e->dac_quiet += (int)frames;
        e->meters.dac_active = e->dac_quiet < GEMS_SAMPLE_RATE / 20;
    }
    {
        int r;
        for (r = 0; r < 256; r++) {
            e->meters.fm_reg[0][r] = (uint8_t)gems_fm_reg(e->g, 0, r);
            e->meters.fm_reg[1][r] = (uint8_t)gems_fm_reg(e->g, 1, r);
        }
    }
    e->meters.fm_writes = gems_fm_writes(e->g);
    e->meters.psg_writes = gems_psg_writes(e->g);
    e->meters.dac_writes = gems_dac_writes(e->g);
    gems_seq_state(e->g, e->meters.seq, &e->meters.seq_sbpt);
    e->meters.frames += frames;
}

static void pull(void *user, int16_t *dst, size_t frames)
{
    engine *e = (engine *)user;
    gems_render(e->g, dst, frames);
    update_meters(e, dst, frames);
}

/* Fills `frames` device frames. */
static void fill(engine *e, void *dst, UINT32 frames)
{
    float tmp[4096 * 2];
    UINT32 done = 0;
    int ch = e->stats.device_channels;
    float vol = e->volume;

    while (done < frames) {
        UINT32 n = frames - done > 4096 ? 4096 : frames - done, i;
        resampler_process(e->rs, tmp, n, pull, e);
        for (i = 0; i < n; i++) {
            float l = tmp[i * 2] * vol, r = tmp[i * 2 + 1] * vol;
            int c;
            if (e->fade_in > 0) {
                float f = 1.0f - (float)e->fade_in / (e->stats.device_rate / 100 + 1);
                l *= f; r *= f;
                e->fade_in--;
            }
            l = l > 1 ? 1 : l < -1 ? -1 : l;
            r = r > 1 ? 1 : r < -1 ? -1 : r;
            if (e->is_float) {
                float *o = (float *)dst + (size_t)(done + i) * ch;
                o[0] = l; if (ch > 1) o[1] = r;
                for (c = 2; c < ch; c++) o[c] = 0;
            } else {
                short *o = (short *)dst + (size_t)(done + i) * ch;
                o[0] = (short)(l * 32767.0f); if (ch > 1) o[1] = (short)(r * 32767.0f);
                for (c = 2; c < ch; c++) o[c] = 0;
            }
        }
        done += n;
    }
}

static DWORD WINAPI audio_thread(void *arg)
{
    engine *e = (engine *)arg;
    DWORD task = 0;
    HANDLE mm, waits[2];
    int primed = 0;

    com_init();
    mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
    waits[0] = e->stop_event;
    waits[1] = e->wake_event;

    for (;;) {
        UINT32 pad = 0, room, target;
        BYTE *buf = NULL;
        DWORD w = WaitForMultipleObjects(2, waits, FALSE, 500);
        if (w == WAIT_OBJECT_0)
            break;
        if (FAILED(IAudioClient_GetCurrentPadding(e->client, &pad)))
            break;
        if (primed && pad == 0) {
            e->stats.underruns++;
            e->fade_in = e->stats.device_rate / 100;
        }
        primed = 1;
        drain(e);
        /* keep two periods queued: enough slack for a late wake-up, small enough to stay responsive */
        target = e->period_frames * 2;
        if (target > e->buffer_frames) target = e->buffer_frames;
        room = pad < target ? target - pad : 0;
        if (room) {
            if (FAILED(IAudioRenderClient_GetBuffer(e->render, room, &buf)))
                break;
            fill(e, buf, room);
            IAudioRenderClient_ReleaseBuffer(e->render, room, 0);
            e->stats.frames_out += room;
            e->stats.callbacks++;
            e->pad_sum += (double)(pad + room);
            e->pad_n++;
        }
    }
    if (mm)
        AvRevertMmThreadCharacteristics(mm);
    return 0;
}

/* ---- lifecycle ---- */

engine *engine_create(const gems_banks *banks)
{
    engine *e = (engine *)calloc(1, sizeof *e);
    if (!e)
        return NULL;
    InitializeSRWLock(&e->qlock);
    e->g = gems_create(banks);
    e->volume = 1.0f;
    if (!e->g) {
        free(e);
        return NULL;
    }
    return e;
}

void engine_destroy(engine *e)
{
    int i;
    if (!e)
        return;
    engine_stop(e);
    for (i = 0; i < e->qn; i++)
        free(e->q[i].data);
    gems_destroy(e->g);
    free(e);
}

const char *engine_error(const engine *e) { return e->error; }
int engine_running(const engine *e) { return e->thread != NULL; }

static int fail(engine *e, const char *what, HRESULT hr)
{
    snprintf(e->error, sizeof e->error, "%s (0x%08lx)", what, (unsigned long)hr);
    return -1;
}

int engine_start(engine *e, const char *device_id)
{
    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev = NULL;
    IAudioClient3 *c3 = NULL;
    HRESULT hr;
    wchar_t wid[256];
    int ok = 0;

    if (e->thread)
        return 0;
    e->error[0] = 0;
    com_init();
    hr = CoCreateInstance(&G_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &G_IID_IMMDeviceEnumerator, (void **)&en);
    if (FAILED(hr))
        return fail(e, "no audio enumerator", hr);
    if (device_id && device_id[0]) {
        MultiByteToWideChar(CP_UTF8, 0, device_id, -1, wid, 256);
        hr = IMMDeviceEnumerator_GetDevice(en, wid, &dev);
    }
    if (!dev)
        hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &dev);
    if (FAILED(hr)) {
        IMMDeviceEnumerator_Release(en);
        return fail(e, "no audio output device", hr);
    }
    {
        IPropertyStore *ps = NULL;
        e->stats.device_name[0] = 0;
        if (SUCCEEDED(IMMDevice_OpenPropertyStore(dev, STGM_READ, &ps))) {
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(IPropertyStore_GetValue(ps, &PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
                wide_to_utf8(v.pwszVal, e->stats.device_name, sizeof e->stats.device_name);
            PropVariantClear(&v);
            IPropertyStore_Release(ps);
        }
    }
    hr = IMMDevice_Activate(dev, &G_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&e->client);
    IMMDevice_Release(dev);
    IMMDeviceEnumerator_Release(en);
    if (FAILED(hr))
        return fail(e, "cannot open the device", hr);

    hr = IAudioClient_GetMixFormat(e->client, &e->fmt);
    if (FAILED(hr))
        goto bad;
    {
        WAVEFORMATEXTENSIBLE *x = (WAVEFORMATEXTENSIBLE *)e->fmt;
        e->is_float = e->fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
            (e->fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && IsEqualGUID(&x->SubFormat, &G_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT));
        if (!e->is_float && e->fmt->wBitsPerSample != 16) {
            snprintf(e->error, sizeof e->error, "device mix format is not 16-bit or float");
            goto bad2;
        }
    }
    e->stats.device_rate = (int)e->fmt->nSamplesPerSec;
    e->stats.device_channels = e->fmt->nChannels;

    e->wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    e->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);

    /* Small-period shared stream if the driver supports it (Windows 10+) */
    e->stats.low_latency = 0;
    if (SUCCEEDED(IAudioClient_QueryInterface(e->client, &G_IID_IAudioClient3, (void **)&c3))) {
        UINT32 def = 0, fund = 0, mn = 0, mx = 0;
        if (SUCCEEDED(IAudioClient3_GetSharedModeEnginePeriod(c3, e->fmt, &def, &fund, &mn, &mx))) {
            hr = IAudioClient3_InitializeSharedAudioStream(c3, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, mn, e->fmt, NULL);
            if (SUCCEEDED(hr)) {
                e->period_frames = mn;
                e->stats.low_latency = 1;
            }
        }
        IAudioClient3_Release(c3);
    }
    if (!e->stats.low_latency) {
        REFERENCE_TIME def = 0, mn = 0;
        IAudioClient_GetDevicePeriod(e->client, &def, &mn);
        hr = IAudioClient_Initialize(e->client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, def, 0, e->fmt, NULL);
        if (hr == AUDCLNT_E_ALREADY_INITIALIZED || FAILED(hr)) {
            if (FAILED(hr))
                goto bad;
        }
        e->period_frames = (UINT32)((double)def * e->stats.device_rate / 1e7 + 0.5);
    }
    hr = IAudioClient_SetEventHandle(e->client, e->wake_event);
    if (FAILED(hr)) goto bad;
    hr = IAudioClient_GetBufferSize(e->client, &e->buffer_frames);
    if (FAILED(hr)) goto bad;
    hr = IAudioClient_GetService(e->client, &G_IID_IAudioRenderClient, (void **)&e->render);
    if (FAILED(hr)) goto bad;
    {
        REFERENCE_TIME lat = 0;
        IAudioClient_GetStreamLatency(e->client, &lat);
        e->stats.stream_latency_ms = lat / 1e4;
    }
    e->stats.period_frames = (int)e->period_frames;
    e->stats.buffer_frames = (int)e->buffer_frames;
    e->stats.period_ms = e->period_frames * 1000.0 / e->stats.device_rate;

    e->rs = resampler_create(GEMS_SAMPLE_RATE, e->stats.device_rate);
    if (!e->rs) {
        snprintf(e->error, sizeof e->error, "out of memory");
        goto bad2;
    }
    /* start with one period of audio already queued */
    {
        BYTE *buf = NULL;
        UINT32 n = e->period_frames < e->buffer_frames ? e->period_frames : e->buffer_frames;
        if (SUCCEEDED(IAudioRenderClient_GetBuffer(e->render, n, &buf))) {
            drain(e);
            fill(e, buf, n);
            IAudioRenderClient_ReleaseBuffer(e->render, n, 0);
        }
    }
    hr = IAudioClient_Start(e->client);
    if (FAILED(hr)) goto bad;
    e->thread = CreateThread(NULL, 0, audio_thread, e, 0, NULL);
    if (!e->thread) {
        snprintf(e->error, sizeof e->error, "cannot start the audio thread");
        IAudioClient_Stop(e->client);
        goto bad2;
    }
    ok = 1;
    return ok ? 0 : -1;
bad:
    fail(e, "audio setup failed", hr);
bad2:
    engine_stop(e);
    return -1;
}

void engine_stop(engine *e)
{
    if (e->thread) {
        SetEvent(e->stop_event);
        WaitForSingleObject(e->thread, 2000);
        CloseHandle(e->thread);
        e->thread = NULL;
    }
    if (e->client)
        IAudioClient_Stop(e->client);
    if (e->render) { IAudioRenderClient_Release(e->render); e->render = NULL; }
    if (e->client) { IAudioClient_Release(e->client); e->client = NULL; }
    if (e->fmt) { CoTaskMemFree(e->fmt); e->fmt = NULL; }
    if (e->wake_event) { CloseHandle(e->wake_event); e->wake_event = NULL; }
    if (e->stop_event) { CloseHandle(e->stop_event); e->stop_event = NULL; }
    if (e->rs) { resampler_destroy(e->rs); e->rs = NULL; }
}

void engine_get_meters(engine *e, engine_meters *m)
{
    *m = e->meters;
    m->peak_l = InterlockedExchange(&e->peak_l, 0) / 1e6f;
    m->peak_r = InterlockedExchange(&e->peak_r, 0) / 1e6f;
}

void engine_get_scope(engine *e, int16_t *out, int n)
{
    LONG pos = e->scope_pos;
    int i;
    if (n > ENGINE_SCOPE) n = ENGINE_SCOPE;
    for (i = 0; i < n; i++)
        out[i] = e->scope[(pos - n + i) & (ENGINE_SCOPE - 1)];
}

void engine_get_stats(engine *e, engine_stats *s)
{
    *s = e->stats;
    s->buffer_ms = e->pad_n && s->device_rate ? e->pad_sum / e->pad_n * 1000.0 / s->device_rate : 0;
    s->commands = e->commands;
    s->banks = e->banks;
    s->dropped = (unsigned long)e->dropped;
}

void engine_render_offline(engine *e, int16_t *out, size_t frames)
{
    drain(e);
    gems_render(e->g, out, frames);
}
