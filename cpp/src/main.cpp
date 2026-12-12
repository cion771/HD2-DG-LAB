#include "engine.hpp"
#include "safety.hpp"
#include "ui.hpp"
#include "version.hpp"
#include "waves.hpp"

#include <d3d11.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <tchar.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

ID3D11Device* g_pd3dDevice = nullptr;
ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
IDXGISwapChain* g_pSwapChain = nullptr;
ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;
UINT g_resizeWidth = 0;
UINT g_resizeHeight = 0;
float g_dpiScale = 1.0f;

float get_system_dpi_scale() {
    HDC hdc = GetDC(nullptr);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(nullptr, hdc);
    return std::max(1.0f, (float)dpi / 96.0f);
}

float get_window_dpi_scale(HWND hwnd) {
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using GetDpiWinFn = UINT(WINAPI*)(HWND);
        if (auto fn = reinterpret_cast<GetDpiWinFn>(reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForWindow")))) {
            UINT dpi = fn(hwnd);
            if (dpi >= 96) return (float)dpi / 96.0f;
        }
    }
    return get_system_dpi_scale();
}

void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer = nullptr;
    if (SUCCEEDED(g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer))) && pBackBuffer) {
        g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
        pBackBuffer->Release();
    }
}

void CleanupRenderTarget() {
    if (g_mainRenderTargetView) {
        g_mainRenderTargetView->Release();
        g_mainRenderTargetView = nullptr;
    }
}

bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createDeviceFlags = 0;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    HRESULT res = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags,
        featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain,
        &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res == DXGI_ERROR_UNSUPPORTED) {
        res = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createDeviceFlags,
            featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain,
            &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    }
    if (FAILED(res)) return false;
    CreateRenderTarget();
    return true;
}

void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

void set_dark_titlebar(HWND hwnd, bool dark) {
    BOOL val = dark ? TRUE : FALSE;
    // DWMWA_USE_IMMERSIVE_DARK_MODE = 20 (Win10 20H1+ / Win11)
    DwmSetWindowAttribute(hwnd, 20, &val, sizeof(val));
}

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;
    switch (msg) {
        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) return 0;
            g_resizeWidth = (UINT)LOWORD(lParam);
            g_resizeHeight = (UINT)HIWORD(lParam);
            return 0;
        case WM_DPICHANGED: {
            UINT dpi = HIWORD(wParam);
            if (dpi >= 96) g_dpiScale = (float)dpi / 96.0f;
            if (auto* rect = reinterpret_cast<const RECT*>(lParam)) {
                SetWindowPos(hWnd, nullptr, rect->left, rect->top,
                             rect->right - rect->left, rect->bottom - rect->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = (LONG)(860.0f * g_dpiScale);
            mmi->ptMinTrackSize.y = (LONG)(620.0f * g_dpiScale);
            return 0;
        }
        case WM_SYSCOMMAND:
            if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

struct LoadedFonts {
    ImFont* regular = nullptr;
    ImFont* hero = nullptr;
};

LoadedFonts load_chinese_fonts(ImGuiIO& io, float base_px) {
    LoadedFonts out;
    wchar_t win_dir[MAX_PATH]{};
    GetWindowsDirectoryW(win_dir, MAX_PATH);
    std::filesystem::path fonts_dir = std::filesystem::path(win_dir) / L"Fonts";
    const wchar_t* candidates[] = {L"msyh.ttc", L"msyh.ttf", L"simhei.ttf", L"simsun.ttc"};

    // Keep glyph ranges static so pointers remain valid until ImGui_ImplDX11_CreateFontsTexture() builds the atlas.
    static ImVector<ImWchar> zh_ranges;
    if (zh_ranges.empty()) {
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
        builder.AddText(
            "—–·•…✓✗●○▲▼■□→←↑↓±×÷°"
            "绝地潜兵郊狼脉冲波形通道强度上限基准陡峭衰减冷却持续时长"
            "流血着火腐蚀毒气触电辐射躯干左臂右臂左腿右腿头部阵亡复活"
            "解除锁定急停暂停恢复热键模拟离线在线桥接部署卸载校验扫描"
            "二维码连接状态总览设备规则数据来源系统设置高级参数日志简洁"
            "基于撤销移除跟随不限待机运行已武装静音试打全开关失焦框选采样诊断仓库发布页"
        );
        builder.BuildRanges(&zh_ranges);
    }
    static const ImWchar kAsciiNumRanges[] = { 0x0020, 0x007E, 0 };

    ImFontConfig cfg_regular;
    cfg_regular.OversampleH = 2;
    cfg_regular.OversampleV = 1;
    cfg_regular.PixelSnapH = true;

    ImFontConfig cfg_hero;
    cfg_hero.OversampleH = 1;
    cfg_hero.OversampleV = 1;
    cfg_hero.PixelSnapH = true;

    for (const wchar_t* name : candidates) {
        auto p = fonts_dir / name;
        std::error_code ec;
        if (std::filesystem::exists(p, ec)) {
            std::string utf8_path = hd2::wide_to_utf8(p.wstring());
            out.regular = io.Fonts->AddFontFromFileTTF(utf8_path.c_str(), base_px, &cfg_regular,
                                                       zh_ranges.Data);
            if (out.regular) {
                out.hero = io.Fonts->AddFontFromFileTTF(utf8_path.c_str(), std::round(base_px * 2.15f), &cfg_hero,
                                                        kAsciiNumRanges);
                return out;
            }
        }
    }
    out.regular = io.Fonts->AddFontDefault();
    return out;
}

int run_smoke_test(const std::filesystem::path& data_dir, const std::filesystem::path& bridge_dir) {
    auto cfg_path = data_dir / L"smoke_config.json";
    hd2::AppConfig cfg;
    cfg.device.kind = "mock";
    cfg.detect.dead_hold_s = 0.25;
    cfg.safety.max_session_seconds = 1.0;
    cfg.save(cfg_path);

    // Verify waves hex freq bounds (10..240) and intensity bounds (0..100)
    if (hd2::waves::is_valid_hex_unit("0909090932323232")) return 30;
    if (hd2::waves::is_valid_hex_unit("F5F5F5F532323232")) return 31;
    if (!hd2::waves::is_valid_hex_unit("0A0A0A0A32323232")) return 32;
    if (!hd2::waves::is_valid_hex_unit("F0F0F0F064646464")) return 33;

    // Verify SafetyGuard NaN defense & session budget auto-reset on re-arm
    {
        hd2::SafetyConfig sc;
        sc.max_pct = 30.0;
        sc.max_absolute = 40;
        sc.max_session_seconds = 0.5;
        hd2::SafetyGuard sg(sc);
        sg.arm();
        if (sg.effective_pct(std::nan(""), 1.0) != 0.0) return 34;
        if (sg.strength_for(std::nan(""), 100, "A") != 0) return 35;
        if (sg.record_output_time(0.6)) return 36; // Must trip
        if (sg.armed()) return 37;
        sg.arm(); // Must auto-reset session_seconds_ so it doesn't re-trip in 50ms
        if (!sg.armed() || sg.session_seconds() != 0.0) return 38;
    }

    // Verify PunishmentRamp::bonus_for respects apply_to (including status_effect.<label>)
    {
        hd2::RampConfig rc;
        rc.enabled = true;
        rc.per_event = 5.0;
        rc.ceiling_pct = 20.0;
        rc.apply_to = {"damage", "limb_injury", "status_effect"};
        hd2::PunishmentRamp ramp(rc);
        hd2::Event ev;
        ev.kind = hd2::EventKind::Damage;
        ev.t = 10.0;
        ramp.on_event(ev, 10.0);
        if (ramp.bonus_for("damage") < 4.9) return 39;
        if (ramp.bonus_for("death") != 0.0) return 40;
        if (ramp.bonus_for("status_effect.fire") < 4.9) return 43;
    }

    // Verify per-status rules (toxic_gas / fire / electric) + fallback + explicit disable
    {
        hd2::AppConfig scfg;
        scfg.rules["status_effect.toxic_gas"].base_pct = 15.0;
        scfg.rules["status_effect.toxic_gas"].wave = "breath";
        scfg.rules["status_effect.fire"].base_pct = 28.0;
        scfg.rules["status_effect.fire"].wave = "sting";
        scfg.rules["status_effect.electric"].enabled = false;
        hd2::RuleEngine re(scfg);

        hd2::Event gas_ev;
        gas_ev.kind = hd2::EventKind::StatusEffect;
        gas_ev.effect_label = "toxic_gas";
        auto gas_acts = re.actions(gas_ev, 10.0);
        if (gas_acts.size() != 1 || gas_acts[0].name != "status_effect.toxic_gas" ||
            std::abs(gas_acts[0].pct - 15.0) > 0.01) return 44;

        hd2::Event fire_ev;
        fire_ev.kind = hd2::EventKind::StatusEffect;
        fire_ev.effect_label = "fire";
        auto fire_acts = re.actions(fire_ev, 10.0);
        if (fire_acts.size() != 1 || fire_acts[0].name != "status_effect.fire" ||
            std::abs(fire_acts[0].pct - 28.0) > 0.01) return 45;

        // Explicitly disabled sub-rule must NOT fall back to generic status_effect
        hd2::Event elec_ev;
        elec_ev.kind = hd2::EventKind::StatusEffect;
        elec_ev.effect_label = "electric";
        if (!re.actions(elec_ev, 10.0).empty()) return 46;

        // Unconfigured label must fall back to generic status_effect
        hd2::Event thorn_ev;
        thorn_ev.kind = hd2::EventKind::StatusEffect;
        thorn_ev.effect_label = "thornbush";
        auto thorn_acts = re.actions(thorn_ev, 10.0);
        if (thorn_acts.size() != 1 || thorn_acts[0].name != "status_effect") return 47;
    }

    // Verify bridge_config parsing (comments + double quotes) and NaN rejection
    {
        auto parsed = hd2::parse_bridge_config("-- mode = 'safe'\nmode = \"live\"\ninterval = 0.05\n");
        if (parsed.mode != "live" || std::abs(parsed.interval - 0.05) > 0.001) return 41;
        hd2::BridgeConfig bad;
        bad.interval = std::nan("");
        std::string berr;
        if (hd2::write_bridge_config(bridge_dir, bad, berr)) return 42;
    }

    hd2::ControllerEngine engine(cfg_path, data_dir, bridge_dir);
    auto snap0 = engine.snapshot();
    if (snap0.armed || snap0.detecting || snap0.device_running) return 10;

    std::string err;
    if (!engine.start_detection(err)) return 11;
    // Still disarmed after start_detection!
    if (engine.snapshot().armed) return 12;

    // Test pulse must be rejected while disarmed
    if (engine.test_pulse(10.0, 400.0, "pinch", err)) return 13;

    engine.arm();
    if (!engine.snapshot().armed) return 14;
    if (!engine.test_pulse(10.0, 400.0, "pinch", err)) return 15;
    if (!engine.inject_event("damage", 25.0, err)) return 16;

    // Wave builder check
    auto u = hd2::waves::build_preset("death", 1000.0);
    if (u.size() != 10) return 17;

    // Verify MDL3 bridge_state.json protocol (heartbeat must NOT renew state; malformed JSON must NOT crash)
    std::error_code ec;
    std::filesystem::create_directories(bridge_dir, ec);
    auto bstate = bridge_dir / L"bridge_state.json";
    {
        std::ofstream ofs(bstate, std::ios::binary | std::ios::trunc);
        ofs << "{\"v\":1,\"ev\":\"heartbeat\",\"build\":\"HD2Data\",\"mode\":\"live\",\"transport\":\"file\"}\n";
    }
    Sleep(120);
    if (engine.snapshot().data_fresh) return 19;

    {
        std::ofstream ofs(bstate, std::ios::binary | std::ios::trunc);
        ofs << "{\"ev\":null,\"hp\":\"bad\",\"effects\":123}\n";
    }
    Sleep(100);

    {
        std::ofstream ofs(bstate, std::ios::binary | std::ios::trunc);
        ofs << "{\"v\":1,\"ev\":\"state\",\"hp\":80,\"hp_max\":100,\"limbs\":[0,0,0,0,0,0],\"bleeding\":1,\"dead\":0,\"life\":\"downed\",\"effects\":[\"bleed\",\"fire\"],\"build\":\"HD2Data\"}\n";
    }
    Sleep(120);
    auto snap_mdl3 = engine.snapshot();
    if (!snap_mdl3.data_fresh || !snap_mdl3.hp.has_value() || std::abs(*snap_mdl3.hp - 0.8) > 0.02) return 20;
    if (snap_mdl3.life != "downed" || snap_mdl3.effects.size() != 2 || snap_mdl3.build_tag != "HD2Data") return 21;

    // Manual state sample (without effects) must NOT wipe active HD2Data effects
    if (!engine.inject_event("state", 75.0, err)) return 22;
    if (engine.snapshot().effects.size() != 2) return 23;

    // Verify DeathTracker survives 50ms tick_loop without resetting hold timer!
    {
        std::ofstream ofs(bstate, std::ios::binary | std::ios::trunc);
        ofs << "{\"v\":1,\"ev\":\"state\",\"hp\":0,\"hp_max\":100,\"limbs\":[0,0,0,0,0,0],\"bleeding\":0,\"dead\":1,\"life\":\"dead\",\"build\":\"HD2Data\"}\n";
    }
    Sleep(120);
    {
        // Send second dead sample after dead_hold_s (0.25s) — tick_loop ran multiple times in between!
        Sleep(220);
        std::ofstream ofs(bstate, std::ios::binary | std::ios::trunc);
        ofs << "{\"v\":1,\"ev\":\"state\",\"seq\":2,\"hp\":0,\"hp_max\":100,\"limbs\":[0,0,0,0,0,0],\"bleeding\":0,\"dead\":1,\"life\":\"dead\",\"build\":\"HD2Data\"}\n";
    }
    Sleep(120);
    auto snap_dead = engine.snapshot();
    bool saw_death = false;
    bool saw_false_revive = false;
    for (const auto& line : snap_dead.recent_events) {
        if (line.find("阵亡") != std::string::npos) saw_death = true;
        if (line.find("复活") != std::string::npos) saw_false_revive = true;
    }
    if (!saw_death || saw_false_revive) return 24;

    // Verify F11 pause stops detection but keeps device_running online (no phone disconnect!)
    engine.toggle_detection_hotkey("F11");
    auto snap_paused = engine.snapshot();
    if (snap_paused.detecting || !snap_paused.device_running) return 25;
    engine.toggle_detection_hotkey("F11");
    if (!engine.snapshot().detecting) return 26;

    // Verify save_config(..., true) and stop_all() do not deadlock
    engine.save_config(cfg, true);
    if (engine.snapshot().armed || engine.snapshot().detecting) return 27;

    engine.trip("smoke_test");
    if (engine.snapshot().armed) return 18;
    engine.close("smoke_done");
    std::filesystem::remove(cfg_path, ec);
    std::filesystem::remove(bstate, ec);
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    // Enable Per-Monitor DPI awareness v2 if available
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using SetDpiFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        if (auto fn = reinterpret_cast<SetDpiFn>(reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")))) {
            fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        }
    }
    g_dpiScale = get_system_dpi_scale();

    std::filesystem::path data_dir = hd2::default_data_dir();
    std::filesystem::path bridge_dir = hd2::default_bridge_dir();
    std::filesystem::path config_path;
    bool smoke_test = false;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring a = argv[i];
            if (a == L"--config" && i + 1 < argc) config_path = argv[++i];
            else if (a == L"--data-dir" && i + 1 < argc) data_dir = argv[++i];
            else if (a == L"--bridge-dir" && i + 1 < argc) bridge_dir = argv[++i];
            else if (a == L"--smoke-test") smoke_test = true;
        }
        LocalFree(argv);
    }

    if (smoke_test) {
        std::error_code ec;
        std::filesystem::create_directories(data_dir, ec);
        return run_smoke_test(data_dir, bridge_dir);
    }

    hd2::SingleInstance single;
    if (!single.acquire()) {
        MessageBoxW(nullptr, L"HD2-DG-LAB 桌面程序已在运行，请切换到已有窗口。", L"HD2-DG-LAB", MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    std::error_code ec;
    std::filesystem::create_directories(data_dir, ec);
    if (config_path.empty()) config_path = data_dir / L"config.json";
    hd2::FileLogger::instance().init(data_dir / L"desktop.log");
    hd2::log_info("HD2-DG-LAB 原生 C++ 桌面端启动 v" + std::string(hd2::APP_VERSION));

    hd2::ControllerEngine engine(config_path, data_dir, bridge_dir);
    hd2::DesktopUI ui(engine);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"HD2DGLABNativeWindow";
    RegisterClassExW(&wc);

    int init_w = (int)(1180.0f * g_dpiScale);
    int init_h = (int)(820.0f * g_dpiScale);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"HD2-DG-LAB",
                              WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                              init_w, init_h, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd || !CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        engine.close("图形初始化失败");
        MessageBoxW(nullptr, L"无法初始化 DirectX 11 图形界面。", L"HD2-DG-LAB", MB_OK | MB_ICONERROR);
        return 1;
    }

    g_dpiScale = get_window_dpi_scale(hwnd);
    ui.set_dpi_scale(g_dpiScale);

    bool dark_mode = hd2::system_prefers_dark();
    set_dark_titlebar(hwnd, dark_mode);

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigDebugHighlightIdConflicts = false;
    io.IniFilename = nullptr; // Don't litter imgui.ini in working directory
    auto fonts = load_chinese_fonts(io, std::round(16.0f * g_dpiScale));
    ui.set_fonts(fonts.regular, fonts.hero);

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    bool running = true;
    bool prev_dark = dark_mode;
    bool swap_chain_occluded = false;
    while (running) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) running = false;
        }
        if (!running) break;

        // Avoid 100% CPU busy-spin when minimized or swap chain is occluded
        if (IsIconic(hwnd)) {
            Sleep(30);
            continue;
        }
        if (swap_chain_occluded && g_pSwapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) {
            Sleep(30);
            continue;
        }
        swap_chain_occluded = false;

        if (g_resizeWidth != 0 && g_resizeHeight != 0) {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, g_resizeWidth, g_resizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeWidth = g_resizeHeight = 0;
            CreateRenderTarget();
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        ui.set_dpi_scale(g_dpiScale);
        ui.render(dark_mode);
        if (dark_mode != prev_dark) {
            prev_dark = dark_mode;
            set_dark_titlebar(hwnd, dark_mode);
        }

        ImGui::Render();
        const float clear_col[4] = {
            dark_mode ? 0.031f : 0.976f,
            dark_mode ? 0.035f : 0.976f,
            dark_mode ? 0.039f : 0.973f,
            1.0f
        };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear_col);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        HRESULT hr = g_pSwapChain->Present(1, 0);
        swap_chain_occluded = (hr == DXGI_STATUS_OCCLUDED);
    }

    // Safe shutdown: trip & stop device BEFORE tearing down window
    engine.close("桌面窗口关闭");

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}
