#ifndef BACKGROUNDMANAGER_H
#define BACKGROUNDMANAGER_H

#include <memory>
#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include <spdlog/logger.h>

#include "Capture/CaptureManager.h"
#include "DetectionEngine/DetectionEngine.h"
#include "Frame/DetectionSlot.h"
#include "Frame/Frame.h"
#include "Frame/FrameSlot.h"
#include "Frame/OverlaySlot.h"
#include "Logic/LogicManager.h"
#include "Movement/KeyWatcher.h"
#include "Movement/Km.h"

enum class KmboxStatus {
    Disconnected,
    Connecting,
    Connected,
    Error
};

class BackgroundManager {
public:
    BackgroundManager(spdlog::logger& logger,
        std::shared_ptr<FrameSlot> frameSlot,
        std::shared_ptr<OverlaySlot> overlaySlot,
        std::shared_ptr<DetectionSlot> detectionSlot,
        std::shared_ptr<detection::DetectionEngine> detectionEngine,
        std::shared_ptr<capture::CaptureManager> captureManager,
        std::shared_ptr<KeyWatcher> keyWatcher,
        std::shared_ptr<LogicManager> logicManager,
        std::shared_ptr<Km> km);
    ~BackgroundManager() = default;

    // Starts capture + detection. Returns false (see LastError) on failure.
    bool Start(const config::RemoteConfig& config);
    // While running: re-creates the capture source and/or reloads detection
    // (model, backend, ...) with new settings.
    bool RestartPipeline(const config::RemoteConfig& config, bool capture, bool detection);
    void Stop();
    bool IsRunning() const { return isRunning_.load(); }
    std::string LastError() const;

    // Kmbox connection management
    bool ConnectKmbox(const config::RemoteConfig& config);
    // void DisconnectKmbox();
    KmboxStatus GetKmboxStatus() const { return kmboxStatus_; }
    std::string GetKmboxStatusString() const;

    // Configuration management (called from Application)
    void ApplyConfig(const config::RemoteConfig& config, int profileIndex = 0);
    void ApplyProfileIndex(const config::RemoteConfig& config, int profileIndex, bool mask);
    
    // Access to components for UI integration
    std::shared_ptr<Km> GetKm() const { return km_; }
    std::shared_ptr<capture::CaptureManager> GetCaptureManager() const { return captureManager_; }
    std::shared_ptr<LogicManager> GetLogicManager() const { return logicManager_; }
    std::shared_ptr<KeyWatcher> GetKeyWatcher() const { return keyWatcher_; }
    std::shared_ptr<detection::DetectionEngine> GetDetectionEngine() const { return detectionEngine_; }
    std::shared_ptr<DetectionSlot> GetDetectionSlot() const { return detectionSlot_; }

private:
    spdlog::logger& logger_;
    std::shared_ptr<FrameSlot> frameSlot_;
    std::shared_ptr<OverlaySlot> overlaySlot_;
    std::shared_ptr<DetectionSlot> detectionSlot_;
    std::shared_ptr<detection::DetectionEngine> detectionEngine_;
    std::shared_ptr<capture::CaptureManager> captureManager_;
    std::shared_ptr<KeyWatcher> keyWatcher_;
    std::shared_ptr<LogicManager> logicManager_;
    std::shared_ptr<Km> km_;

    // Kmbox connection status
    std::atomic<KmboxStatus> kmboxStatus_{KmboxStatus::Disconnected };

    // Running state
    std::atomic<bool> isRunning_{false};

    mutable std::mutex errorMutex_;
    std::string lastError_;
    void SetError(const std::string& error);
};

#endif // BACKGROUNDMANAGER_H