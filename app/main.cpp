// gems - the GEMS Reborn application: Win32 window, Direct3D 11, Dear ImGui.
//
//   gems [path]                         open a .MOD, a project folder, a folder of exported banks, or a kit
//   gems --selftest <kit> [--shot out.png]   scripted run, exits 0 if audio flowed
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <objbase.h>

#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"

#include "app.h"
#include "png.h"
#include "selftest.h"
void selftest_envsmp_tick(SelfTest &s, App &a, double dt);   // selftest_envsmp.cpp
int  selftest_envsmp_report(SelfTest &s, App &a);
#include "ui.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static ID3D11Device *g_dev;
static ID3D11DeviceContext *g_ctx;
static IDXGISwapChain *g_swap;
static ID3D11RenderTargetView *g_rtv;
static UINT g_resize_w, g_resize_h;
static bool g_close_requested;

static void create_rtv()
{
    ID3D11Texture2D *bb = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv);
    bb->Release();
}

static void destroy_rtv() { if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; } }

static bool create_device(HWND hwnd)
{
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    D3D_FEATURE_LEVEL fl;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &fl, &g_ctx);
    if (FAILED(hr))
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &fl, &g_ctx);
    if (FAILED(hr)) return false;
    create_rtv();
    return true;
}

// Reads the swap chain's own back buffer (before Present); nothing on the desktop is touched.
static bool capture_back_buffer(const char *path, int &w, int &h, double &variance)
{
    ID3D11Texture2D *bb = nullptr, *stage = nullptr;
    if (FAILED(g_swap->GetBuffer(0, IID_PPV_ARGS(&bb)))) return false;
    D3D11_TEXTURE2D_DESC d;
    bb->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    d.SampleDesc.Count = 1;
    bool ok = false;
    if (SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &stage))) {
        g_ctx->CopyResource(stage, bb);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(g_ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m))) {
            w = (int)d.Width; h = (int)d.Height;
            std::vector<uint8_t> rgb((size_t)w * h * 3);
            double sum = 0, sum2 = 0;
            for (int y = 0; y < h; y++) {
                const uint8_t *row = (const uint8_t *)m.pData + (size_t)y * m.RowPitch;
                for (int x = 0; x < w; x++) {
                    uint8_t b = row[x * 4], g = row[x * 4 + 1], r = row[x * 4 + 2];
                    rgb[((size_t)y * w + x) * 3] = r; rgb[((size_t)y * w + x) * 3 + 1] = g; rgb[((size_t)y * w + x) * 3 + 2] = b;
                    double l = 0.3 * r + 0.59 * g + 0.11 * b;
                    sum += l; sum2 += l * l;
                }
            }
            double n = (double)w * h;
            variance = sum2 / n - (sum / n) * (sum / n);
            g_ctx->Unmap(stage, 0);
            ok = png_write_rgb(path, rgb.data(), w, h);
        }
        stage->Release();
    }
    bb->Release();
    return ok;
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return true;
    switch (msg) {
    case WM_CLOSE:
        g_close_requested = true;           // the loop asks about unsaved edits first
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) { g_resize_w = LOWORD(lp); g_resize_h = HIWORD(lp); }
        return 0;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int main(int argc, char **argv)
{
    std::string folder, selftest_kit, shot_dir = "out";
    bool selftest = false, light = false, envsmp = false;
    for (int i = 1; i < argc; i++) {
        std::string s = argv[i];
        if (s == "--selftest" && i + 1 < argc) { selftest = true; selftest_kit = argv[++i]; }
        else if (s == "--selftest-envsmp" && i + 1 < argc) { selftest = true; envsmp = true; selftest_kit = argv[++i]; }
        else if (s == "--light") light = true;
        else if (s == "--shot" && i + 1 < argc) { shot_dir = argv[++i]; size_t c = shot_dir.find_last_of("/\\"); shot_dir = c == std::string::npos ? "." : shot_dir.substr(0, c); }
        else if (s[0] != '-') folder = s;
        else { fprintf(stderr, "usage: gems [path] | gems --selftest <kit> [--shot out\\shot.png] [--light]\n"); return 2; }
    }

    // a console program so --selftest can print; started from the desktop it should not leave a console open
    if (!selftest) {
        DWORD pl[2];
        if (GetConsoleProcessList(pl, 2) == 1) FreeConsole();
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetProcessDPIAware();
    WNDCLASSEXW wc = { sizeof wc, CS_CLASSDC, wndproc, 0, 0, GetModuleHandleW(nullptr), nullptr, LoadCursor(nullptr, IDC_ARROW), nullptr, nullptr, L"GemsRebornWindow", nullptr };
    RegisterClassExW(&wc);
    RECT r = { 0, 0, 1500, 940 };
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"GEMS Reborn", WS_OVERLAPPEDWINDOW, 80, 60, r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr);
    if (!create_device(hwnd)) { fprintf(stderr, "gems: cannot create a Direct3D 11 device\n"); return 1; }
    // the self-test must not steal the keyboard focus from whoever is using the machine
    ShowWindow(hwnd, selftest ? SW_SHOWNOACTIVATE : SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    static std::string ini = Settings::path();
    if (!ini.empty()) ini = ini.substr(0, ini.rfind('\\') + 1) + "layout.ini";
    bool have_layout = !selftest && !ini.empty() && GetFileAttributesA(ini.c_str()) != INVALID_FILE_ATTRIBUTES;
    io.IniFilename = selftest || ini.empty() ? nullptr : ini.c_str();
    {
        const char *font = "C:\\Windows\\Fonts\\segoeui.ttf";
        if (GetFileAttributesA(font) != INVALID_FILE_ATTRIBUTES) io.Fonts->AddFontFromFileTTF(font, 17.0f);
    }
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    static App app;
    app_init(app, selftest);
    if (light) app.settings.theme = 1;
    ui_theme_apply(app.settings.theme);
    app.dark_changed = false;
    SelfTest st;
    st.kit = selftest_kit;
    st.out_dir = shot_dir;
    if (selftest) folder = selftest_kit + "/SHIP/MUSIC/SHIP.MOD";
    else if (folder.empty()) folder = app.settings.last_folder;
    if (!folder.empty() && !app_open_path(app, folder))
        fprintf(stderr, "gems: %s\n", app.message.c_str());
    if (selftest && !app_model(app)) return 1;

    bool first_frame = true;
    auto last = std::chrono::steady_clock::now();
    MSG msg;
    bool running = true;
    while (running && !app.quit) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) running = false;
        }
        if (!running) break;
        if (g_close_requested) { g_close_requested = false; if (!selftest) app_request_quit(app); }
        {
            static std::string last_title;
            std::string t = app_title(app);
            if (t != last_title) { SetWindowTextW(hwnd, std::wstring(t.begin(), t.end()).c_str()); last_title = t; }
        }
        if (g_resize_w && g_resize_h) {
            destroy_rtv();
            g_swap->ResizeBuffers(0, g_resize_w, g_resize_h, DXGI_FORMAT_UNKNOWN, 0);
            g_resize_w = g_resize_h = 0;
            create_rtv();
        }
        auto now = std::chrono::steady_clock::now();
        float dt = std::chrono::duration<float>(now - last).count();
        last = now;

        if (app.dark_changed) { ui_theme_apply(app.settings.theme); app.dark_changed = false; }
        app_update_meters(app, dt);

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ui_main(app, first_frame && !have_layout);
        first_frame = false;
        if (selftest) { if (envsmp) selftest_envsmp_tick(st, app, dt); else selftest_tick(st, app, dt); }
        ImGui::Render();

        const float clear[4] = { 0.08f, 0.09f, 0.1f, 1.0f };
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (selftest && !st.shot_req.empty()) {
            ShotResult r;
            r.path = st.shot_req;
            r.ok = capture_back_buffer(r.path.c_str(), r.w, r.h, r.variance);
            st.shots.push_back(r);
            st.shot_req.clear();
        }
        g_swap->Present(1, 0);
        if (selftest && st.done) break;
    }

    int code = 0;
    if (selftest) code = envsmp ? selftest_envsmp_report(st, app) : selftest_report(st, app);
    app.settings.channel = app.channel;
    app.settings.save();
    app_shutdown(app);
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    destroy_rtv();
    if (g_swap) g_swap->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return code;
}
