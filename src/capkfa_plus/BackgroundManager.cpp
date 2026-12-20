#include <iostream>
#include "BackgroundManager.h"

#include <opencv2/core/ocl.hpp>

#include <chrono>
#include <thread>
#include "Logic/LogicManager.h"
#include "SerialCommander/Kmbox.h"

BackgroundManager::BackgroundManager(spdlog::logger& logger,
        std::shared_ptr<FrameSlot> frameSlot,
        std::shared_ptr<OverlaySlot> overlaySlot,
        std::shared_ptr<DetectionSlot> detectionSlot,
        std::shared_ptr<detection::DetectionEngine> detectionEngine,
        std::shared_ptr<capture::CaptureManager> captureManager,
        std::shared_ptr<KeyWatcher> keyWatcher,
        std::shared_ptr<LogicManager> logicManager,
        std::shared_ptr<Km> km)
    : logger_(logger),
      frameSlot_(frameSlot),
      overlaySlot_(overlaySlot),
      detectionSlot_(detectionSlot),
      detectionEngine_(detectionEngine),
      captureManager_(std::move(captureManager)),
      keyWatcher_(keyWatcher),
      logicManager_(logicManager),
      km_(km) {}

bool BackgroundManager::Start(const config::RemoteConfig& config) {
    try {
        if (isRunning_.load()) {
            logger_.warn("Background services already running - ignoring Start() call");
            return true;
        }
        if (!captureManager_ || !detectionEngine_) {
            SetError("capture or detection engine missing");
            return false;
        }

        logger_.info("Starting background services...");

        captureManager_->SetConfig(config);
        logger_.info("CaptureManager started");

        detectionEngine_->Initialize(config);
        detectionEngine_->Start();
        logger_.info("DetectionEngine started");

        isRunning_.store(true);
        SetError({});
        logger_.info("Background services started successfully");
        return true;
    } catch (const std::exception& e) {
        logger_.error("Start failed: {}", e.what());
        SetError(e.what());
        isRunning_.store(false);
        return false;
    }
}

bool BackgroundManager::RestartPipeline(const config::RemoteConfig& config, bool capture, bool detection) {
    try {
        if (capture) {
            logger_.info("Restarting capture with new settings");
            captureManager_->SetConfig(config);
        }
        if (detection) {
            logger_.info("Reloading detection with new settings");
            detectionEngine_->Initialize(config);
            detectionEngine_->Start();
        }
        SetError({});
        return true;
    } catch (const std::exception& e) {
        logger_.error("Pipeline restart failed: {}", e.what());
        SetError(e.what());
        return false;
    }
}

void BackgroundManager::SetError(const std::string& error) {
    std::lock_guard<std::mutex> lock(errorMutex_);
    lastError_ = error;
}

std::string BackgroundManager::LastError() const {
    std::lock_guard<std::mutex> lock(errorMutex_);
    return lastError_;
}
void BackgroundManager::Stop() {
    try {
        // Check if already stopped
        if (!isRunning_.load()) {
            logger_.warn("Background services already stopped - ignoring Stop() call");
            return;
        }

        // Signal managers to stop but don't wait for them to complete
        // This allows for immediate shutdown while threads clean up in background
        logger_.info("Signaling background services to stop for rapid shutdown");

        captureManager_->Stop();
        detectionEngine_->Stop();
        logicManager_->Stop();
        // DisconnectKmbox();

        // Mark as stopped
        isRunning_.store(false);

        logger_.info("Background services stop signals sent");
    } catch (const std::exception& e) {
        logger_.error("Stop failed {}", e.what());
        isRunning_.store(false);
    }
}

void BackgroundManager::ApplyConfig(const config::RemoteConfig& config, int profileIndex) {
    try {
        // Validate required components
        if (!logicManager_) {
            logger_.error("LogicManager is null - cannot apply config");
            return;
        }

        // Validate config has profiles before proceeding
        if (config.profiles.empty()) {
            logger_.error("Config has no profiles - cannot apply configuration");
            return;
        }

        logicManager_->SetConfig(config);
        if (profileIndex < 0 || profileIndex >= static_cast<int>(config.profiles.size())) profileIndex = 0;
        ApplyProfileIndex(config, profileIndex, true);

        logger_.info("Configuration applied successfully");
    } catch (const std::exception& e) {
        logger_.error("ApplyConfig failed: {}", e.what());
    }
}

void BackgroundManager::ApplyProfileIndex(const config::RemoteConfig& config, int profileIndex, bool mask) {
    try {
        config::Profile selectedProfile = config.profiles.at(profileIndex);

        keyWatcher_->SetConfigProfile(selectedProfile);
        logicManager_->SetProfileIndex(profileIndex);

        // Handle button locking logic
        const auto& gameConfig = selectedProfile;
        auto isKeyUsed = [&](const std::string& key) {
            const auto& aim = gameConfig.aim.base;
            const auto& flick = gameConfig.flick.base;
            return (aim.enabled && aim.key == key) ||
                   (flick.enabled && flick.key == key);
        };

        // Apply button locking through Km component
        if (mask && !config.commander.no_mask) {
            km_->LockButton("ms1", isKeyUsed("x1"));
            km_->LockButton("ms2", isKeyUsed("x2"));
        }

        logger_.info("Profile index set to {}", profileIndex);
    } catch (const std::exception& e) {
        logger_.error("ApplyProfileIndex failed: {}", e.what());
    }
}

bool BackgroundManager::ConnectKmbox(const config::RemoteConfig& config) {
    try {
        kmboxStatus_.store(KmboxStatus::Connecting);
        logger_.info("Connecting to Kmbox device...");
        
        if (!km_) {
            logger_.error("Kmbox instance not available");
            kmboxStatus_.store(KmboxStatus::Error);
            return false;
        }
        
        km_->Initialize(config.commander);
        kmboxStatus_.store(KmboxStatus::Connected);
        logger_.info("Kmbox connected successfully");
        return true;
        
    } catch (const std::exception& e) {
        logger_.error("Kmbox connection failed: {}", e.what());
        kmboxStatus_.store(KmboxStatus::Error);
        return false;
    }
}

// void BackgroundManager::DisconnectKmbox() {
//     // Set status immediately to prevent reconnection attempts
//     kmboxStatus_.store(KmboxStatus::Disconnected);
//
//     try {
//         // Direct synchronous disconnect for rapid shutdown
//         if (static_cast<bool>(km_)) {
//             km_->Disconnect();
//             logger_.info("Kmbox disconnected for rapid shutdown");
//         }
//     } catch (const std::exception& e) {
//         logger_.debug("Exception during Kmbox disconnect: {}", e.what());
//     }
// }

std::string BackgroundManager::GetKmboxStatusString() const {
    switch (static_cast<int>(kmboxStatus_.load())) {
    case static_cast<int>(KmboxStatus::Disconnected): return "Disconnected";
    case static_cast<int>(KmboxStatus::Connecting): return "Connecting...";
    case static_cast<int>(KmboxStatus::Connected): return "Connected";
    case static_cast<int>(KmboxStatus::Error): return "Error";
    default: return "Unknown";
    }
}
