#ifndef LOGICMANAGER_H
#define LOGICMANAGER_H


#include <atomic>
#include <boost/asio.hpp>
#include <chrono>
#include <iostream>
#include <memory>
#include <mutex>
#include <opencv2/opencv.hpp>
#include <random>
#include <thread>
#include <deque>
#include <unordered_map>

#include "Config/ConfigTypes.h"
#include "Frame/DetectionSlot.h"
#include "Frame/Frame.h"
#include "Frame/FrameSlot.h"
#include "Frame/OverlaySlot.h"
#include "Movement/ABCurves/ABCurvesRenderer.h"
#include "Movement/KeyWatcher.h"
#include "Movement/Km.h"
#include "ObjectDetection/Detection.h"
#include "WindowsHeaders.h"

struct MovePoint {
    int x, y;
    bool instant = false;  // If true, move instantly without smoothing
};

enum MovingState {
    Unlocked,
    Locked,
};

enum FlickState {
    Empty,      // nothing yet
    Preparing,  // just started. only start when near lock
    Prepared,   // move locked. only lock when have enemy
    Firing,     // can be cooldown, duration. can be reset in here if there is no target to lock
    Sleeping,   // sleep and can't reset in here
};

struct FlickManager {
private:
    FlickState flickState_{Empty};
    MovingState movingState_{Unlocked};
    std::chrono::steady_clock::time_point flickStartedAt_{};
    std::optional<std::chrono::steady_clock::time_point> lastStateUpdatedAt_;
    std::optional<std::chrono::steady_clock::time_point> lastMovingUpdatedAt_;
    mutable std::mutex mutex_;

    // ========== Internal unlocked helpers (must hold mutex_) ==========
    bool isFlickEmptyUnlocked() const {
        return flickState_ == Empty;
    }
    bool isFlickActiveUnlocked() const {
        return flickState_ != Empty;
    }
    bool isFlickPreparingUnlocked() const {
        return flickState_ == Preparing;
    }
    bool isFlickPreparedUnlocked() const {
        return flickState_ == Prepared;
    }
    bool isFlickFiringUnlocked() const {
        return flickState_ == Firing;
    }
    bool isFlickSleepingUnlocked() const {
        return flickState_ == Sleeping;
    }
    bool isLockMoveUnlocked() const {
        return movingState_ == Locked;
    }

public:
    // ========== Read (locked) ==========
    FlickState GetFlickState() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return flickState_;
    }

    bool IsFlickEmpty() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return isFlickEmptyUnlocked();
    }

    bool IsFlickActive() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return isFlickActiveUnlocked();
    }

    bool IsFlickPreparing() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return isFlickPreparingUnlocked();
    }

    bool IsFlickPrepared() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return isFlickPreparedUnlocked();
    }

    bool IsFlickFiring() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return isFlickFiringUnlocked();
    }

    bool IsFlickSleeping() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return isFlickSleepingUnlocked();
    }

    bool IsLockMove() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return isLockMoveUnlocked();
    }

    // ========== Write (locked) ==========
    void SetFlickState(FlickState value) {
        std::lock_guard<std::mutex> lock(mutex_);
        flickState_ = value;
        lastStateUpdatedAt_ = std::chrono::steady_clock::now();
    }

    void SetLockMove(MovingState value) {
        std::lock_guard<std::mutex> lock(mutex_);
        movingState_ = value;
        lastMovingUpdatedAt_ = std::chrono::steady_clock::now();
    }

    // ========== Compound operations (locked) ==========
    bool TrySetFlickState(FlickState expected, FlickState desired) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (flickState_ == expected) {
            flickState_ = desired;
            lastStateUpdatedAt_ = std::chrono::steady_clock::now();
            return true;
        }
        return false;
    }

    void StartFlick(FlickState initialState = Preparing) {
        std::lock_guard<std::mutex> lock(mutex_);
        flickState_ = initialState;
        flickStartedAt_ = std::chrono::steady_clock::now();
        lastStateUpdatedAt_ = flickStartedAt_;
    }

    uint64_t TimeSinceStart() const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!isFlickActiveUnlocked()) return 0;
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::milliseconds>(now - flickStartedAt_).count();
    }

    uint64_t TimeSinceLastUpdatedAt() const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!lastStateUpdatedAt_.has_value()) return 0;
        auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::milliseconds>(now - lastStateUpdatedAt_.value()).count();
    }

    void Reset() {
        std::lock_guard<std::mutex> lock(mutex_);
        flickState_ = Empty;
        movingState_ = Unlocked;
        flickStartedAt_ = {};
        lastStateUpdatedAt_ = std::nullopt;
        lastMovingUpdatedAt_ = std::nullopt;
    }
};

class LogicManager {
public:
    LogicManager(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot, std::shared_ptr<OverlaySlot> overlaySlot,
                 std::shared_ptr<DetectionSlot> detectionSlot, std::shared_ptr<KeyWatcher> keyWatcher, std::shared_ptr<Km> km);
    ~LogicManager();

    void Start();
    void Stop();
    void SetConfig(const config::RemoteConfig& config);

    void SetProfileIndex(int index) {
        std::lock_guard<std::mutex> lock(configMutex_);
        selectedProfileIndex_ = index;
    }

    // ========== Timer Methods ==========
    using TimerId = uint64_t;

    TimerId setTimeout(std::function<void()> func, int delayMs) {
        auto timer = std::make_shared<boost::asio::steady_timer>(ioContext_, std::chrono::milliseconds(delayMs));
        TimerId id = nextTimerId_++;

        {
            std::lock_guard<std::mutex> lock(timerMutex_);
            activeTimers_[id] = timer;
        }

        timer->async_wait([timer, func, id, this](const boost::system::error_code& ec) {
            // Remove from active timers
            {
                std::lock_guard<std::mutex> lock(timerMutex_);
                activeTimers_.erase(id);
            }

            if (!ec && isRunning_) {
                // Post task to main thread queue instead of executing here
                std::lock_guard<std::mutex> lock(taskMutex_);
                pendingTasks_.push_back(func);
            }
        });

        return id;
    }

    void clearTimeout(TimerId id) {
        std::lock_guard<std::mutex> lock(timerMutex_);
        auto it = activeTimers_.find(id);
        if (it != activeTimers_.end()) {
            it->second->cancel();
            activeTimers_.erase(it);
        }
    }

private:
    // ========== Core Processing ==========
    void ProcessLoop();
    void StartInternal();
    void StopInternal();

    // ========== Configuration & Initialization ==========
    void SetClassIds(config::ModelName modelName);

    // ========== Frame Processing ==========
    std::pair<std::optional<cv::Point>, bool> DetectTarget();
    void ProcessTarget(const cv::Point& targetPoint);
    void HandleNoTarget();
    void UnlockPhysicalMovement();

    // ========== Trigger Methods ==========
    bool IsTargetCenteredForTrigger();
    bool isTrackingAbility(std::vector<const Detection*> abilityDetections);
    void HandleSilent(MovePoint point);
    void HandleTrigger(bool didFire = false);
    void HandleInTarget();
    void HandleOutOfTarget();
    void StopFiring();
    bool IsLocking();
    void ResetFlash();

    config::MagnetMode GetFlickMode() const {
        const config::MagnetMode flickMode = GetSelectedProfile().flick.mode;
        return flickMode;
    }

    config::MagnetMode GetFlickFusedMode() const {
        const config::MagnetMode flickMode = GetSelectedProfile().flick.mode;

        if (flickMode == config::MagnetMode::AssaultRifleXTrueSilent) {
            auto now = std::chrono::steady_clock::now();
            auto timeSinceLastSilent = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastSilentTime_).count();
            if (timeSinceLastSilent > 500 && !flickManager_.IsFlickActive() && !recoil_active_) {
                return config::MagnetMode::TrueSilent;
            } else {
                return config::MagnetMode::AssaultRifle;
            }
        } else if (flickMode == config::MagnetMode::RifleXTrueSilent) {
            auto now = std::chrono::steady_clock::now();
            auto timeSinceLastSilent = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastSilentTime_).count();
            auto flickDelay = GetSelectedProfile().flick.delay;

            if (timeSinceLastSilent > flickDelay * 2) {
                return config::MagnetMode::Rifle;
            } else {
                return config::MagnetMode::TrueSilent;
            }
        }

        return flickMode;
    }

    // ========== Detection Methods ==========
    // Object Detection (reads from DetectionSlot)
    std::optional<cv::Point2f> GetObjectDetectionAimPoint(const std::vector<Detection>& detections);

    // Pixel Seek (reads from DetectionSlot)
    std::optional<cv::Point2f> GetHighestMaskPoint(const cv::Mat& mask);
    std::optional<cv::Point2f> GetHighestBlobCentroid(const cv::Mat& mask, int xRadius, int yRadius);

    // ========== Movement & Aiming ==========
    std::optional<MovePoint> CalculateCoordinates(cv::Point2f target, const config::Base& aimBase, int recoilOffset = 0);
    bool IsDisabledMouseMove() const;
    void Move(MovePoint point);

    // ========== Recoil Management ==========
    int CalculateRecoilOffset();
    void ResetRecoil(bool force = false);

    // ========== Metrics & Monitoring ==========
    void UpdateMetrics(double detectionLatencyMs);

    // ========== Utility Methods ==========
    int Fov() const;
    bool IsV4l() const;
    bool IsLeftDown() const;
    bool IsAimKeyDown() const {
        return keyWatcher_->IsAimKeyDown();
    }
    bool IsFlickEnabled() const {
        return GetSelectedProfile().flick.base.enabled;
    }
    bool IsFlickKeyDown() const {
        return keyWatcher_->IsFlickKeyDown() && IsFlickEnabled();
    }
    // Refreshes per-frame config cache (call once at top of ProcessLoop)
    void RefreshFrameCache() {
        auto cfg = sharedConfig_.Access();
        frameConfig_ = *cfg;
        frameProfile_ = frameConfig_.profiles.at(selectedProfileIndex_);
    }

    const config::Profile& GetSelectedProfile() const {
        return frameProfile_;
    }
    bool HasNvidiaGPU();

    double minConfidence() const {
        return frameConfig_.mode.model.min_confidence;
    }

    double minAbilityConfidence() const {
        return frameConfig_.mode.model.ability_min_confidence;
    }

    double minFlashConfidence() const {
        return frameConfig_.mode.model.flash_min_confidence;
    }

    // ========== Dependencies ==========
    spdlog::logger& logger_;
    std::shared_ptr<FrameSlot> frameSlot_;
    std::shared_ptr<OverlaySlot> overlaySlot_;
    std::shared_ptr<DetectionSlot> detectionSlot_;
    std::shared_ptr<KeyWatcher> keyWatcher_;
    std::shared_ptr<Km> km_;

    // ========== Flip Management =========

    // ========== Configuration ==========
    config::SharedConfig sharedConfig_;
    std::vector<int> bodyClassIds_{0};
    std::vector<int> headClassIds_{1};
    std::vector<int> abilityClassIds_{};
    std::vector<int> flashClassIds_{};
    int selectedProfileIndex_{0};

    // Per-frame config cache (refreshed once per ProcessLoop iteration via RefreshFrameCache)
    // One lock per frame instead of one per config access
    mutable config::RemoteConfig frameConfig_;
    mutable config::Profile frameProfile_;

    // ========== Threading & State ==========
    std::thread handlerThread_;
    std::atomic<bool> isRunning_;
    mutable std::mutex configMutex_;

    // ========== Asio Timer Infrastructure ==========
    boost::asio::io_context ioContext_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> workGuard_{boost::asio::make_work_guard(ioContext_)};
    std::thread ioThread_;
    std::atomic<TimerId> nextTimerId_{1};
    std::mutex timerMutex_;
    std::unordered_map<TimerId, std::shared_ptr<boost::asio::steady_timer>> activeTimers_;

    // ========== Timer Task Queue (Thread-Safe) ==========
    std::mutex taskMutex_;
    std::vector<std::function<void()>> pendingTasks_;

    // ========== Detection Cache ==========
    std::vector<Detection> cachedDetections_;
    cv::Mat cachedMask_;
    uint64_t lastDetectionVersion_;
    std::chrono::steady_clock::time_point lastFoundTargetTime_;

    // ========== Target Persistence ==========
    std::optional<std::chrono::steady_clock::time_point> lockPhysicalTime_;

    // ========== Aim Smoothing State ==========
    float accX_ = 0.0f;
    float accY_ = 0.0f;
    std::chrono::steady_clock::time_point lastAccResetTime_ = std::chrono::steady_clock::now();
    bool axisCallbackInstalled_ = false;
    std::optional<cv::Rect> lastTargetBbox_;
    std::chrono::steady_clock::time_point lastTargetTime_;

    // ========== Flick Manager ===============
    FlickManager flickManager_;

    // ========== Ability Tracking ==========
    std::chrono::steady_clock::time_point lastAbilityTime_;

    // ========== Left Button State ==========
    std::chrono::steady_clock::time_point lastLeftDownTime_;
    bool lastLeftState_ = false;

    // ========== Recoil State ==========
    bool recoil_active_;
    std::chrono::steady_clock::time_point recoil_start_time_;
    std::chrono::steady_clock::time_point lastRecoilTime_;
    static constexpr int NO_RECOIL_RESET_MS = 300;

    // ========== Fused Silent State =========
    std::chrono::steady_clock::time_point lastSilentTime_;

    // ========== Flash Tracking State (V_3 mode) =========
    std::optional<cv::Point2f> firstFlashLocation_;
    std::optional<std::chrono::steady_clock::time_point> firstFlashTime_;
    std::optional<Detection> lastFlashDetection_;
    std::chrono::steady_clock::time_point lastFlashDodgeTime_;
    std::deque<cv::Rect> flashDetectionHistory_;

    bool FlashCheck(std::shared_ptr<DetectionData> detectionData);

    // ========== ABCurves Humanization =========
    abcurves::ABCurvesRenderer dodgeRenderer_;
    abcurves::ABCurvesRenderer aimRenderer_;
    bool abEventStarted_ = false;  // AB Curves event begun for current engagement
    bool aimEventActive_ = false;  // true while tracking a target with AB Curves
    std::chrono::steady_clock::time_point lastTargetSeenTime_{};
    static constexpr std::chrono::milliseconds kTargetLostGrace{150};
    std::string loadedBlobPath_;

    // ========== Sticky Aim & Anti-ban State =========
    std::optional<std::chrono::steady_clock::time_point> reactionDelayUntil_;  // reaction delay timestamp
    int engagementTicks_ = 0;       // overshoot tick counter
    float curveBias_ = 0.0f;        // AB Curves trajectory bias per engagement
    std::mt19937 aimRng_{std::random_device{}()};  // RNG for aim humanization

    // ========== Axis History (1-second rolling window) =========
    std::deque<Kmbox::AxisState> axisHistory_;
    mutable std::mutex axisHistoryMutex_;

};

#endif
