#include "Application.h"
#include "ObjectDetection/ModelLoader.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>

#include <imgui.h>

#include "Config/ConfigFile.h"

extern HWND g_hWnd;
extern std::atomic<bool> g_shutdownRequested;

HHOOK Application::keyboardHook_ = NULL;
Application* Application::instance_ = nullptr;
std::atomic<bool> Application::textInputActive_{false};


Application::Application(spdlog::logger& logger,
                         std::shared_ptr<FrameSlot> frameSlot,
                         std::shared_ptr<OverlaySlot> overlaySlot,
                         std::shared_ptr<DetectionSlot> detectionSlot,
                         std::shared_ptr<BackgroundManager> backgroundManager)
    : logger_(&logger),
      frameSlot_(std::move(frameSlot)),
      overlaySlot_(std::move(overlaySlot)),
      detectionSlot_(std::move(detectionSlot)),
      backgroundManager_(std::move(backgroundManager)),
      preview_(std::make_unique<Preview>()) {}

Application::~Application() {
    // Unhook first: this thread stops pumping messages while it joins, which would stall system-wide input
    CleanupKeyboardHook();
    Stop();
    if (applyThread_.joinable()) applyThread_.join();
    if (!backgroundManager_) return;
    // Device callbacks point into this object, LogicManager and KeyWatcher: stop them while all are alive
    if (auto logic = backgroundManager_->GetLogicManager()) logic->Stop();
    if (auto km = backgroundManager_->GetKm()) km->Shutdown();
}

bool Application::Start() {
    if (!logger_ || !backgroundManager_) {
        if (logger_) logger_->error("Application not properly initialized");
        return false;
    }
    InitializeKeyboardHook();
    ObjectDetection::ModelLoader::AppModelsDir();  // make sure <exe>\models exists
    LoadConfigAtStartup();
    return true;
}

void Application::Stop() {
    if (logger_) logger_->info("Application stop requested");
    // Request a graceful shutdown: the main loop exits on this flag and
    // destructors release GPU resources and KmBox masks normally.
    g_shutdownRequested.store(true);
}

// ============================================================================
// Config lifecycle (live)
// ============================================================================

void Application::LoadConfigAtStartup() {
    const auto path = config::DefaultConfigPath();
    std::error_code ec;
    draft_ = config::DefaultConfig();
    if (std::filesystem::exists(path, ec)) {
        std::string error;
        config::RemoteConfig loaded;
        if (config::LoadConfigFile(path, loaded, error)) {
            draft_ = loaded;
            logger_->info("Loaded config from {}", path.string());
        } else {
            logger_->error("Failed to load {}: {}", path.string(), error);
            SetStatus("config.json could not be read (" + error + "); using defaults. Edits will overwrite it.", true);
        }
    } else {
        logger_->info("No config.json yet - using defaults");
    }
    ApplyConfig(draft_);
}

void Application::CommitPendingEdits() {
    if (!editPending_ || applying_.load()) return;
    if (std::chrono::steady_clock::now() - lastEdit_ < kApplyDebounce) return;

    editPending_ = false;
    std::string error;
    if (!config::SaveConfigFile(config::DefaultConfigPath(), draft_, error)) {
        logger_->error("Saving config failed: {}", error);
        SetStatus("Could not save config.json: " + error, true);
    }
    ApplyConfig(draft_);
}

void Application::ApplyConfig(const config::RemoteConfig& config) {
    if (config.profiles.empty()) {
        SetStatus("Config has no profiles.", true);
        return;
    }
    if (applying_.exchange(true)) {
        // A pass is running; the UI re-commits the latest edits afterwards.
        editPending_ = true;
        return;
    }
    if (applyThread_.joinable()) applyThread_.join();
    applyThread_ = std::thread([this, config] {
        ApplyConfigNow(config);
        applying_.store(false);
    });
}

void Application::ApplyConfigNow(const config::RemoteConfig& config) {
    const bool hadConfig = config_.IsLoaded();
    config::RemoteConfig previous;
    if (hadConfig) previous = *config_.Access();

    config_.Store(config);
    int index = profileIndex_.load();
    if (index < 0 || index >= static_cast<int>(config.profiles.size())) index = 0;
    profileIndex_.store(index);
    captureSize_.store(config.capture.size);

    std::string problem;

    // ---- Kmbox: (re)connect on first use, when its settings change, or on request
    bool commanderChanged;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        commanderChanged = !connectedCommander_.has_value() || !(*connectedCommander_ == config.commander);
    }
    const bool reconnect = reconnectRequested_.exchange(false);
    if (commanderChanged || reconnect) {
        if (hadConfig) SetStatus("Connecting Kmbox\xe2\x80\xa6");
        const bool ok = backgroundManager_->ConnectKmbox(config);
        std::string version;
        if (ok) {
            if (auto km = backgroundManager_->GetKm()) version = km->Version();
            if (!callbacksInstalled_.exchange(true)) SetupKmboxCallbacks();
        } else {
            problem = "Kmbox connection failed (check the Device page)";
        }
        std::lock_guard<std::mutex> lock(stateMutex_);
        connectedCommander_ = config.commander;
        kmboxVersion_ = version;
    }

    // ---- Capture + detection: start, or hot-reload only what changed
    if (!backgroundManager_->IsRunning()) {
        if (hadConfig) SetStatus("Starting capture and detection\xe2\x80\xa6");
        if (!backgroundManager_->Start(config)) {
            problem = "Capture/detection failed: " + backgroundManager_->LastError();
        }
    } else {
        const bool captureChanged = !(config.capture == previous.capture) || !(config.monitor == previous.monitor);
        // Only what the detector itself uses reloads the model; class roles, ability / flash
        // confidence and sensitivity are read by the logic and apply without a reload.
        const config::Model& m = config.mode.model;
        const config::Model& pm = previous.mode.model;
        const bool detectionChanged = config.mode.type != previous.mode.type ||
                                      config.mode.color_profile != previous.mode.color_profile ||
                                      m.custom.path != pm.custom.path || m.backend != pm.backend || m.device != pm.device ||
                                      m.min_confidence != pm.min_confidence || config.capture.size != previous.capture.size;
        if (captureChanged || detectionChanged) {
            SetStatus(detectionChanged ? "Reloading model\xe2\x80\xa6" : "Restarting capture\xe2\x80\xa6");
            if (!backgroundManager_->RestartPipeline(config, captureChanged, detectionChanged)) {
                problem = "Reload failed: " + backgroundManager_->LastError();
            }
        }
    }

    // ---- Logic + active profile (cheap, always live)
    backgroundManager_->ApplyConfig(config, index);

    if (!problem.empty()) {
        SetStatus(problem, true);
    } else {
        SetStatus(hadConfig ? "Saved" : "Ready");
    }
}

void Application::SetStatus(std::string text, bool error) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    statusText_ = std::move(text);
    statusError_ = error;
    statusTime_ = std::chrono::steady_clock::now();
}

// ============================================================================
// Profiles
// ============================================================================

std::optional<config::Profile> Application::GetCurrentProfile() const {
    auto cfg = config_.Access();
    const int index = profileIndex_.load();
    if (index < 0 || index >= static_cast<int>(cfg->profiles.size())) return std::nullopt;
    return cfg->profiles[index];
}

void Application::SelectProfile(int index, bool relative) {
    if (!config_.IsLoaded()) return;
    config::RemoteConfig cfg = *config_.Access();
    const int count = static_cast<int>(cfg.profiles.size());
    if (count == 0) return;
    int next = relative ? profileIndex_.load() + index : index;
    next = ((next % count) + count) % count;
    profileIndex_.store(next);
    if (backgroundManager_) backgroundManager_->ApplyProfileIndex(cfg, next, false);
}

void Application::PreviousProfile() { SelectProfile(-1, true); }
void Application::NextProfile() { SelectProfile(1, true); }
void Application::SetActiveProfile(int index) { SelectProfile(index, false); }

// ============================================================================
// Kmbox input
// ============================================================================

void Application::UpdateButtonStates(const std::map<int, bool>& states) {
    std::lock_guard<std::mutex> lock(buttonStatesMutex_);
    buttonStates_ = states;
}

std::map<int, bool> Application::GetButtonStates() const {
    std::lock_guard<std::mutex> lock(buttonStatesMutex_);
    return buttonStates_;
}

void Application::UpdateKeyStates(const std::map<int, bool>& states) {
    std::lock_guard<std::mutex> lock(keyStatesMutex_);
    keyStates_ = states;
}

std::map<int, bool> Application::GetKeyStates() const {
    std::lock_guard<std::mutex> lock(keyStatesMutex_);
    return keyStates_;
}

// Km keeps these across reconnects, so they are registered once.
void Application::SetupKmboxCallbacks() {
    auto km = backgroundManager_ ? backgroundManager_->GetKm() : nullptr;
    if (!km) return;
    km->AddButtonStateChangeCallback([this, middleWasDown = false](const std::map<int, bool>& states) mutable {
        const auto it = states.find(2);
        const bool middleDown = it != states.end() && it->second;
        if (middleDown && !middleWasDown) NextProfile();  // middle mouse: act on the press edge only
        middleWasDown = middleDown;
        UpdateButtonStates(states);
    });
    km->AddKeyStateChangeCallback([this](const std::map<int, bool>& states) { UpdateKeyStates(states); });
    logger_->info("Kmbox button state callbacks configured");
}

// ============================================================================
// Keyboard hook
// ============================================================================

LRESULT CALLBACK Application::KeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    // Arrow keys belong to text fields while one is being edited in our windows.
    const HWND foreground = GetForegroundWindow();
    const bool typingHere = textInputActive_.load() && foreground == g_hWnd;
    if (nCode >= 0 && instance_ != nullptr && !typingHere) {
        const auto* kbd = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
        if (wParam == WM_KEYDOWN) {
            switch (kbd->vkCode) {
                case VK_LEFT:
                    if (!instance_->leftKeyPressed_.exchange(true)) instance_->PreviousProfile();
                    break;
                case VK_RIGHT:
                    if (!instance_->rightKeyPressed_.exchange(true)) instance_->NextProfile();
                    break;
                case VK_HOME:
                    if (!instance_->homeKeyPressed_.exchange(true)) {
                        const bool mode = !instance_->fuserMode_.load();
                        instance_->fuserMode_.store(mode);
                        if (instance_->logger_) instance_->logger_->info("FuserMode toggled: {}", mode);
                    }
                    break;
            }
        } else if (wParam == WM_KEYUP) {
            switch (kbd->vkCode) {
                case VK_LEFT: instance_->leftKeyPressed_ = false; break;
                case VK_RIGHT: instance_->rightKeyPressed_ = false; break;
                case VK_HOME: instance_->homeKeyPressed_ = false; break;
            }
        }
    }
    return CallNextHookEx(keyboardHook_, nCode, wParam, lParam);
}

void Application::InitializeKeyboardHook() {
    instance_ = this;
    keyboardHook_ = SetWindowsHookEx(WH_KEYBOARD_LL, KeyboardProc, GetModuleHandle(NULL), 0);
    if (keyboardHook_) {
        logger_->info("Keyboard hook initialized successfully");
    } else {
        logger_->error("Failed to initialize keyboard hook");
    }
}

void Application::CleanupKeyboardHook() {
    if (keyboardHook_) {
        UnhookWindowsHookEx(keyboardHook_);
        keyboardHook_ = NULL;
        instance_ = nullptr;
    }
}

// ============================================================================
// Fuser mode (black full-screen overlay with detections)
// ============================================================================

void Application::RenderFuserMode() {
    if (!detectionSlot_) return;

    auto [detectionData, detectionVersion] = detectionSlot_->GetDetectionData(lastDetectionVersion_);
    if (static_cast<bool>(backgroundManager_)) {
        cachedDetectionData_ = detectionData;
        lastDetectionVersion_ = detectionVersion;
    }

    const int screenWidth = GetSystemMetrics(SM_CXSCREEN);
    const int screenHeight = GetSystemMetrics(SM_CYSCREEN);
    ImDrawList* drawList = ImGui::GetForegroundDrawList();
    const int captureSize = captureSize_.load();
    const float offsetX = screenWidth / 2.0f - captureSize / 2.0f;
    const float offsetY = screenHeight / 2.0f - captureSize / 2.0f;
    const float centerX = screenWidth / 2.0f;
    const float centerY = screenHeight / 2.0f;

    auto currentProfile = GetCurrentProfile();
    if (currentProfile.has_value() && static_cast<bool>(backgroundManager_)) {
        auto keyWatcher = backgroundManager_->GetKeyWatcher();
        const config::Base& base =
            (keyWatcher && keyWatcher->IsFlickKeyDown()) ? currentProfile->flick.base : currentProfile->aim.base;
        const bool dynamicFov = base.fov.dynamic.enabled && keyWatcher && keyWatcher->IsDynamicFovKeyDown(base);
        const int fovSize = dynamicFov ? base.fov.dynamic.size : base.fov.size;
        const ImU32 fovColor = dynamicFov ? IM_COL32(255, 255, 0, 220) : IM_COL32(0, 255, 255, 180);
        drawList->AddCircle(ImVec2(centerX, centerY), fovSize / 2.0f, fovColor, 64, 2.0f);
        drawList->AddCircleFilled(ImVec2(centerX, centerY), 1.0f, IM_COL32(255, 255, 255, 150));
    }

    if (cachedDetectionData_ && !cachedDetectionData_->detections.empty()) {
        static const ImU32 kColors[] = {
            IM_COL32(255, 69, 0, 255),   IM_COL32(50, 205, 50, 255),  IM_COL32(30, 144, 255, 255),
            IM_COL32(255, 215, 0, 255),  IM_COL32(255, 20, 147, 255), IM_COL32(0, 206, 209, 255),
            IM_COL32(255, 140, 0, 255),  IM_COL32(138, 43, 226, 255), IM_COL32(255, 105, 180, 255),
            IM_COL32(220, 20, 60, 255),  IM_COL32(127, 255, 0, 255),  IM_COL32(70, 130, 180, 255),
            IM_COL32(255, 99, 71, 255),  IM_COL32(154, 205, 50, 255), IM_COL32(255, 0, 255, 255),
        };
        for (const auto& det : cachedDetectionData_->detections) {
            const float x1 = offsetX + det.bbox.x;
            const float y1 = offsetY + det.bbox.y;
            const float x2 = offsetX + det.bbox.x + det.bbox.width;
            const float y2 = offsetY + det.bbox.y + det.bbox.height;
            const ImU32 color = kColors[static_cast<unsigned>(det.class_id) % std::size(kColors)];
            drawList->AddRect(ImVec2(x1, y1), ImVec2(x2, y2), color, 0.0f, 0, 2.5f);
        }
    }

    if (currentProfile.has_value()) {
        const std::string text = "Current Profile: " + currentProfile->name;
        drawList->AddText(ImGui::GetFont(), 13.0f, ImVec2(12.0f, screenHeight - 18.0f), IM_COL32(255, 255, 255, 255),
                          text.c_str());
    }
}
