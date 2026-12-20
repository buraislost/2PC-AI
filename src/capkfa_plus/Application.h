#pragma once

#include "WindowsHeaders.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <chrono>
#include <vector>

#include <imgui.h>
#include <spdlog/logger.h>

#include "BackgroundManager.h"
#include "Components/ConfigEditor.h"
#include "Components/Overview.h"
#include "Components/Preview.h"
#include "Config/ConfigTypes.h"
#include "Frame/DetectionSlot.h"
#include "Frame/Frame.h"
#include "Frame/FrameSlot.h"
#include "Frame/OverlaySlot.h"

class Application {
public:
    Application(spdlog::logger& logger,
                std::shared_ptr<FrameSlot> frameSlot,
                std::shared_ptr<OverlaySlot> overlaySlot,
                std::shared_ptr<DetectionSlot> detectionSlot,
                std::shared_ptr<BackgroundManager> backgroundManager);
    ~Application();

    // Installs the keyboard hook, loads config.json (or defaults) and applies it.
    bool Start();
    void Stop();
    bool ShouldShutdown() const {
        extern std::atomic<bool> g_shutdownRequested;
        return g_shutdownRequested.load();
    }

    // UI
    void Render();
    void RenderFuserMode();

    bool IsFuserModeActive() const { return fuserMode_.load(); }

    // Window chrome: true when a client-area point is on the draggable title bar.
    bool IsCaptionHit(POINT clientPoint) const;
    // Draw a 1 px frame when DWM doesn't (Windows 10).
    void SetDrawWindowBorder(bool draw) { drawWindowBorder_ = draw; }
    bool IsTopmost() const { return topmost_; }

    // Configuration is live: every edit in the UI is applied (debounced) and
    // saved to config.json. ApplyConfig runs on a worker thread: it
    // (re)connects Kmbox when its settings changed, starts or hot-reloads
    // capture/detection, and applies logic + the active profile.
    void ApplyConfig(const config::RemoteConfig& config);
    bool HasConfig() const { return config_.IsLoaded(); }

    // Profiles of the applied config
    std::optional<config::Profile> GetCurrentProfile() const;
    void PreviousProfile();
    void NextProfile();
    void SetActiveProfile(int index);

    // Kmbox input state
    void UpdateButtonStates(const std::map<int, bool>& states);
    std::map<int, bool> GetButtonStates() const;
    void UpdateKeyStates(const std::map<int, bool>& states);
    std::map<int, bool> GetKeyStates() const;

private:
    enum class Page { Aim, Flick, Recoil, Detection, Devices, Status, Preview, ABCurves };

    // Layout (ApplicationLayout.cpp)
    void RenderSidebar(ImVec2 pos, ImVec2 size);
    void RenderToolbar(ImVec2 pos, ImVec2 size);
    void RenderContent(ImVec2 pos, ImVec2 size);
    void RenderPreviewPage();
    Overview::Data BuildOverviewData() const;
    void SetPage(Page page);
    void AddNoDragRect(ImVec2 min, ImVec2 max);

    // Edits are applied once the user pauses this long (drags, typing).
    static constexpr std::chrono::milliseconds kApplyDebounce{250};

    // Config lifecycle
    void LoadConfigAtStartup();
    void CommitPendingEdits();  // debounced apply + save of draft_
    void ApplyConfigNow(const config::RemoteConfig& config);
    bool HasPendingEdits() const { return editPending_; }

    void SetupKmboxCallbacks();
    void SelectProfile(int index, bool relative);
    void SetStatus(std::string text, bool error = false);

    // Keyboard hook (profile switching, fuser mode)
    static LRESULT CALLBACK KeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
    void InitializeKeyboardHook();
    void CleanupKeyboardHook();

    // Core dependencies
    spdlog::logger* logger_;
    std::shared_ptr<FrameSlot> frameSlot_;
    std::shared_ptr<OverlaySlot> overlaySlot_;
    std::shared_ptr<DetectionSlot> detectionSlot_;
    std::shared_ptr<BackgroundManager> backgroundManager_;

    // UI components
    std::unique_ptr<Preview> preview_;
    Overview overview_;
    ConfigEditor configEditor_;
    Page page_ = Page::Aim;
    std::chrono::steady_clock::time_point pageChangedAt_{};
    bool topmost_ = true;
    bool stealth_ = true;   // hide window from screen capture / streaming
    bool drawWindowBorder_ = false;
    // Window dragging: inside a caption rect and outside every no-drag rect
    // (x0, y0, x1, y1 in client coordinates, rebuilt every frame).
    std::vector<ImVec4> captionRects_;
    std::vector<ImVec4> noDragRects_;

    // Configuration
    config::RemoteConfig draft_;   // edited by the UI (live)
    config::SharedConfig config_;  // applied (running) config
    bool editPending_ = false;     // draft_ changed, not yet applied
    std::chrono::steady_clock::time_point lastEdit_;
    std::atomic<int> profileIndex_{0};
    std::atomic<int> captureSize_{256};
    std::atomic<bool> applying_{false};
    std::atomic<bool> reconnectRequested_{false};
    std::atomic<bool> callbacksInstalled_{false};
    std::thread applyThread_;

    // State shared with the apply worker
    mutable std::mutex stateMutex_;
    std::optional<config::Commander> connectedCommander_;
    std::string kmboxVersion_;
    std::string statusText_;
    bool statusError_ = false;
    std::chrono::steady_clock::time_point statusTime_;

    // Kmbox input state
    std::map<int, bool> buttonStates_;
    mutable std::mutex buttonStatesMutex_;
    std::map<int, bool> keyStates_;
    mutable std::mutex keyStatesMutex_;

    // Keyboard hook
    static HHOOK keyboardHook_;
    static Application* instance_;
    static std::atomic<bool> textInputActive_;
    std::atomic<bool> leftKeyPressed_{false};
    std::atomic<bool> rightKeyPressed_{false};
    std::atomic<bool> homeKeyPressed_{false};

    // FuserMode: HOME key makes the screen black with detections drawn
    std::atomic<bool> fuserMode_{false};
    uint64_t lastDetectionVersion_{0};
    std::shared_ptr<DetectionData> cachedDetectionData_;
};
