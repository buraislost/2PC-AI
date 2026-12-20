#include "WindowsHeaders.h"
#include <spdlog/spdlog.h>
#include <chrono>
#include <thread>
#include <atomic>
#include <memory>
#include <windows.h>
#include <windowsx.h>
#include <timeapi.h>
#include <dwmapi.h>
#include <shellapi.h>

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dwmapi.lib")

// Now include project headers
#include <cuda_runtime_api.h>
#include <d3d11.h>
#include <driver_types.h>
#include <dxgi1_4.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include "Application.h"
#include "BackgroundManager.h"
#include "Capture/CaptureManager.h"
#include "DetectionEngine/DetectionEngine.h"
#include "Frame/DetectionSlot.h"
#include "Frame/Frame.h"
#include "Frame/FrameSlot.h"
#include "Frame/OverlaySlot.h"
#include "Logic/LogicManager.h"
#include "Movement/KeyWatcher.h"
#include "Movement/Km.h"
#include "ObjectDetection/DetectionConfig.h"
#include "ObjectDetection/ObjectDetectionManager.h"
#include "SerialCommander/Kmbox.h"
#include "ui/theme.h"

// DirectX 11 resources
HWND g_hWnd = nullptr;
ID3D11Device* g_pd3dDevice = nullptr;
ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
IDXGISwapChain* g_pSwapChain = nullptr;
ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

// Global shutdown flag for signal handler
constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT ID_TRAY_SHOW = 1001;
constexpr UINT ID_TRAY_EXIT = 1002;
std::atomic<bool> g_shutdownRequested(false);  // Remove static to make it accessible
static spdlog::logger* g_logger = nullptr;
static Application* g_app = nullptr;  // window chrome hit-testing


// Borderless, per-pixel transparent main window: the app draws a rounded
// shell with a soft shadow inside a transparent margin (theme::SHADOW).
constexpr DWORD kWindowStyle = WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU;
constexpr int kShellWidth = 860;
constexpr int kShellHeight = 662;
constexpr int kWindowWidth = kShellWidth + 2 * static_cast<int>(theme::SHADOW);
constexpr int kWindowHeight = kShellHeight + 2 * static_cast<int>(theme::SHADOW);

// Transparent window: DWM composes the swap chain's alpha channel.
static void MakeTransparentWindow(HWND hwnd) {
    ::SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    const MARGINS margins{-1, -1, -1, -1};
    ::DwmExtendFrameIntoClientArea(hwnd, &margins);
    const DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_DONOTROUND;
    ::DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    const COLORREF noBorder = DWMWA_COLOR_NONE;
    ::DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &noBorder, sizeof(noBorder));
}

// Forward declarations
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
bool CreateDeviceD3D(HWND hWnd);
void CleanupDeviceD3D();
void CreateRenderTarget();
void CleanupRenderTarget();

// Signal handler function (must be a regular function, not lambda)
BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType) {
    if (g_logger) {
        g_logger->info("Received shutdown signal: {}", ctrlType);
    }
    g_shutdownRequested.store(true);
    return TRUE;
}

// Check if running as administrator
bool IsRunningAsAdmin() {
    BOOL isAdmin = FALSE;
    PSID adminGroup = NULL;

    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    if (AllocateAndInitializeSid(&ntAuthority, 2,
            SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
            0, 0, 0, 0, 0, 0, &adminGroup)) {
        CheckTokenMembership(NULL, adminGroup, &isAdmin);
        FreeSid(adminGroup);
    }

    return isAdmin == TRUE;
}

// Main application logic with DirectX 11 + ImGui
int RunApplication() {
#ifdef ENABLE_CONSOLE
    // Keep the console allocated (for SetConsoleCtrlHandler) but invisible
    ::ShowWindow(::GetConsoleWindow(), SW_HIDE);
#endif
    // Admin check disabled for development — GPU clock locking will be unavailable
    // if (!IsRunningAsAdmin()) { ... }

    auto logger = spdlog::default_logger();
    logger->set_level(spdlog::level::trace);

    g_logger = logger.get();

    logger->info("CapkfaPlus starting...");

    // Set Windows timer resolution to 1ms for accurate sleep_for() timing
    MMRESULT timerResult = timeBeginPeriod(1);
    if (timerResult == TIMERR_NOERROR) {
        logger->info("High-resolution timer enabled (1ms precision)");
    } else {
        logger->warn("Failed to set high-resolution timer");
    }

    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, WndProc, 0L, 0L, GetModuleHandle(nullptr), nullptr, ::LoadCursor(nullptr, IDC_ARROW), nullptr, nullptr, L"CapkfaPlus", nullptr };
    ::RegisterClassExW(&wc);

    // Centre on the primary work area
    RECT work{0, 0, 1920, 1080};
    ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int winX = work.left + std::max(0, static_cast<int>((work.right - work.left) - kWindowWidth) / 2);
    const int winY = work.top + std::max(0, static_cast<int>((work.bottom - work.top) - kWindowHeight) / 2);
    g_hWnd = ::CreateWindowExW(WS_EX_LAYERED, wc.lpszClassName, L"CapkfaPlus", kWindowStyle, winX, winY, kWindowWidth, kWindowHeight, nullptr, nullptr, wc.hInstance, nullptr);
    MakeTransparentWindow(g_hWnd);

    // Hide window from screen capture / streaming / screenshots (stealth mode)
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif
    ::SetWindowDisplayAffinity(g_hWnd, WDA_EXCLUDEFROMCAPTURE);

    // Initialize DirectX 11
    if (!CreateDeviceD3D(g_hWnd)) {
        CleanupDeviceD3D();
        ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
        logger->error("Failed to create DirectX 11 device");
        return 1;
    }

    // Show the window and set always on top
    ::ShowWindow(g_hWnd, SW_SHOWDEFAULT);
    ::UpdateWindow(g_hWnd);
    
    // Make window always on top
    ::SetWindowPos(g_hWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);

    // System tray icon
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hWnd;
    nid.uID = 1;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = ::LoadIcon(NULL, IDI_APPLICATION);
    wcscpy_s(nid.szTip, L"CapkfaPlus");
    ::Shell_NotifyIconW(NIM_ADD, &nid);

    // Setup Dear ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;  // layout is fixed; nothing to persist

    // Fonts + style
    theme::Apply();

    // Setup Platform/Renderer backends
    ImGui_ImplWin32_Init(g_hWnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    try {
        // Initialize capkfa-plus backend systems
        std::shared_ptr<FrameSlot> frameSlot = std::make_shared<FrameSlot>();
        std::shared_ptr<OverlaySlot> overlaySlot = std::make_shared<OverlaySlot>();
        std::shared_ptr<DetectionSlot> detectionSlot = std::make_shared<DetectionSlot>();
        std::shared_ptr<capture::CaptureManager> captureManager = std::make_shared<capture::CaptureManager>(*logger, frameSlot);
        std::shared_ptr<Km> km = std::make_shared<Km>(*logger);
        std::shared_ptr<KeyWatcher> keyWatcher = std::make_shared<KeyWatcher>(km);

        // Create DetectionEngine
        std::shared_ptr<detection::DetectionEngine> detectionEngine = std::make_shared<detection::DetectionEngine>(*logger, frameSlot, detectionSlot);

        // Create LogicManager
        std::shared_ptr<LogicManager> logicManager = std::make_shared<LogicManager>(*logger, frameSlot, overlaySlot, detectionSlot, keyWatcher, km);

        auto backgroundManager = std::make_unique<BackgroundManager>(*logger, frameSlot, overlaySlot, detectionSlot, detectionEngine, std::move(captureManager), keyWatcher, logicManager, km);
        
        // Create main application (parent coordinator) with background manager
        Application app(*logger, frameSlot, overlaySlot, detectionSlot, std::move(backgroundManager));

        g_app = &app;

        if (!app.Start()) {
            logger->error("Application failed to start");
            return 1;
        }

        // Setup signal handlers for graceful shutdown
        SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

        // Main loop with 300 FPS frame rate limiting
        bool done = false;
        const std::chrono::microseconds targetFrameTime(3333); // 300 FPS = ~3.33ms per frame
        auto lastFrameTime = std::chrono::high_resolution_clock::now();
        bool wasFuserMode = false;
        RECT windowedRect{};

        while (!done && !g_shutdownRequested.load()) {
            MSG msg;
            while (::PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
                ::TranslateMessage(&msg);
                ::DispatchMessage(&msg);
                if (msg.message == WM_QUIT) {
                    done = true;
                }
            }

            if (done || app.ShouldShutdown()) break;

            // Check FuserMode state changes
            bool isFuserMode = app.IsFuserModeActive();
            if (isFuserMode != wasFuserMode) {
                if (isFuserMode) {
                    // Enter fullscreen (remember where the window was)
                    ::GetWindowRect(g_hWnd, &windowedRect);
                    int screenWidth = GetSystemMetrics(SM_CXSCREEN);
                    int screenHeight = GetSystemMetrics(SM_CYSCREEN);
                    ::SetWindowLongPtr(g_hWnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
                    ::SetWindowPos(g_hWnd, HWND_TOPMOST, 0, 0, screenWidth, screenHeight, SWP_FRAMECHANGED);
                } else {
                    // Back to the borderless window at its previous place
                    ::SetWindowLongPtr(g_hWnd, GWL_STYLE, kWindowStyle | WS_VISIBLE);
                    ::SetWindowPos(g_hWnd, app.IsTopmost() ? HWND_TOPMOST : HWND_NOTOPMOST, windowedRect.left, windowedRect.top,
                                   windowedRect.right - windowedRect.left, windowedRect.bottom - windowedRect.top, SWP_FRAMECHANGED);
                }
                wasFuserMode = isFuserMode;
            }

            // Calculate time since last frame
            auto currentTime = std::chrono::high_resolution_clock::now();
            auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(currentTime - lastFrameTime);

            // Only render if enough time has passed for 60 FPS
            if (elapsed >= targetFrameTime) {
                lastFrameTime = currentTime;

                if (isFuserMode) {
                    // FuserMode: Clear to black and render detections
                    ImGui_ImplDX11_NewFrame();
                    ImGui_ImplWin32_NewFrame();
                    ImGui::NewFrame();

                    // Render detection overlays
                    app.RenderFuserMode();

                    ImGui::Render();
                    const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
                    g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
                    g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, black);
                    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                    g_pSwapChain->Present(1, 0);
                } else {
                    // Normal mode: Render ImGui
                    ImGui_ImplDX11_NewFrame();
                    ImGui_ImplWin32_NewFrame();
                    ImGui::NewFrame();

                    // Render application UI
                    app.Render();

                    // Rendering
                    ImGui::Render();
                    const float clear_color[4] = { 0.0f, 0.0f, 0.0f, 0.0f };  // transparent outside the shell
                    g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
                    g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear_color);
                    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

                    g_pSwapChain->Present(1, 0); // Present with vsync
                }

            } else {
                // Sleep for a short time to avoid busy waiting
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }

        logger->info("Main loop exited, shutting down...");
        
        // Shutdown
        g_app = nullptr;
        app.Stop();

        // Cleanup
        SetConsoleCtrlHandler(ConsoleCtrlHandler, FALSE);
        
    } catch (const std::exception& e) {
        logger->error("Exception in main: {}", e.what());
        return 1;
    }

    // Cleanup
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D();
    ::Shell_NotifyIconW(NIM_DELETE, &nid);
    ::DestroyWindow(g_hWnd);
    ::UnregisterClassW(wc.lpszClassName, wc.hInstance);

    // Restore Windows timer resolution
    timeEndPeriod(1);

    return 0;
}

#ifdef ENABLE_CONSOLE
// Console entry point for debugging
int main() {
    return RunApplication();
}
#else
// Windows GUI entry point (no console)
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    return RunApplication();
}
#endif

// DirectX 11 Helper Functions
bool CreateDeviceD3D(HWND hWnd) {
    // Setup swap chain
    DXGI_SWAP_CHAIN_DESC sd;
    ZeroMemory(&sd, sizeof(sd));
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
    //createDeviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0, };
    HRESULT res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags, featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res == DXGI_ERROR_UNSUPPORTED) // Try high-performance WARP software driver if hardware is not available.
        res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createDeviceFlags, featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res != S_OK)
        return false;

    CreateRenderTarget();
    return true;
}

void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer;
    g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
    pBackBuffer->Release();
}

void CleanupRenderTarget() {
    if (g_mainRenderTargetView) { g_mainRenderTargetView->Release(); g_mainRenderTargetView = nullptr; }
}

// Win32 message handler
LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
        return true;

    switch (msg) {
    case WM_NCHITTEST: {
        // The app-drawn title bar moves the window like a native caption.
        const LRESULT hit = ::DefWindowProcW(hWnd, msg, wParam, lParam);
        if (hit == HTCLIENT && g_app && !g_app->IsFuserModeActive()) {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ::ScreenToClient(hWnd, &pt);
            if (g_app->IsCaptionHit(pt)) return HTCAPTION;
        }
        return hit;
    }
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED)
            return 0;
        if (g_pd3dDevice != nullptr && wParam != SIZE_MINIMIZED) {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, (UINT)LOWORD(lParam), (UINT)HIWORD(lParam), DXGI_FORMAT_UNKNOWN, 0);
            CreateRenderTarget();
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) // Disable ALT application menu
            return 0;
        // Block maximize and resize commands
        if ((wParam & 0xfff0) == SC_MAXIMIZE || (wParam & 0xfff0) == SC_SIZE)
            return 0;
        break;
    case WM_CLOSE:
        // Minimize to tray instead of exiting
        ::ShowWindow(hWnd, SW_HIDE);
        return 0;
    case WM_TRAYICON:
        if (LOWORD(lParam) == WM_LBUTTONDBLCLK) {
            ::ShowWindow(hWnd, SW_SHOW);
            ::SetForegroundWindow(hWnd);
        } else if (LOWORD(lParam) == WM_RBUTTONUP) {
            HMENU menu = ::CreatePopupMenu();
            ::AppendMenuW(menu, MF_STRING, ID_TRAY_SHOW, L"Show");
            ::AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"Exit");
            POINT pt;
            ::GetCursorPos(&pt);
            ::SetForegroundWindow(hWnd);  // required so the menu dismisses correctly
            ::TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hWnd, nullptr);
            ::PostMessageW(hWnd, WM_NULL, 0, 0);
            ::DestroyMenu(menu);
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(wParam) == ID_TRAY_SHOW) {
            ::ShowWindow(hWnd, SW_SHOW);
            ::SetForegroundWindow(hWnd);
            return 0;
        }
        if (LOWORD(wParam) == ID_TRAY_EXIT) {
            g_shutdownRequested.store(true);
            ::DestroyWindow(hWnd);
            return 0;
        }
        break;
    case WM_DESTROY:
        ::PostQuitMessage(0);
        return 0;
    }
    return ::DefWindowProcW(hWnd, msg, wParam, lParam);
}
