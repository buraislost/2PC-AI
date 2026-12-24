// ========== Primary Include ==========
#include "LogicManager.h"

// ========== Standard Library Includes ==========
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <random>
#define _USE_MATH_DEFINES
#include <cuda_runtime.h>
#include <fmt/core.h>

#include <cmath>
#include <opencv2/core/ocl.hpp>

// ========== Constructor & Destructor ==========

LogicManager::LogicManager(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot, std::shared_ptr<OverlaySlot> overlaySlot,
                           std::shared_ptr<DetectionSlot> detectionSlot, std::shared_ptr<KeyWatcher> keyWatcher, std::shared_ptr<Km> km)
    : logger_(logger),
      frameSlot_(frameSlot),
      overlaySlot_(overlaySlot),
      detectionSlot_(detectionSlot),
      keyWatcher_(keyWatcher),
      km_(km),
      isRunning_(false),
      recoil_active_(false) {
    if (cv::ocl::haveOpenCL()) { cv::ocl::setUseOpenCL(true); }

    // Initialize recoil tracking
    lastRecoilTime_ = std::chrono::steady_clock::now();

    // Initialize detection cache
    lastDetectionVersion_ = 0;

    logger_.info("LogicManager initialized");

    km_->AddButtonStateChangeCallback([this](const std::map<int, bool>& states) {
        if (!isRunning_ && IsFlickKeyDown()) { return; }

        auto it = states.find(static_cast<int>(0));
        bool state = (it != states.end()) ? it->second : false;
        if (state != lastLeftState_) {
            if (state) {
                lastLeftDownTime_ = std::chrono::steady_clock::now();
            } else {
                // Button released - automatic reset will handle recoil after 300ms delay
                lastLeftDownTime_ = std::chrono::steady_clock::time_point();
            }

            lastLeftState_ = state;
        }
    });

    // Start Asio timer thread
    ioThread_ = std::thread([this]() { ioContext_.run(); });
}

LogicManager::~LogicManager() {
    Stop();

    // Stop Asio timer thread
    workGuard_.reset();  // Release work guard to allow io_context to finish
    ioContext_.stop();   // Stop the io_context
    if (ioThread_.joinable()) {
        ioThread_.join();  // Wait for timer thread to finish
    }
}

// ========== Core Processing ==========

void LogicManager::Start() {
    std::lock_guard<std::mutex> lock(configMutex_);
    StartInternal();
}

void LogicManager::StartInternal() {
    if (!isRunning_) {
        // A crashed loop clears isRunning_ but leaves the thread joinable: join before reassigning
        if (handlerThread_.joinable()) { handlerThread_.join(); }
        isRunning_ = true;
        handlerThread_ = std::thread(&LogicManager::ProcessLoop, this);
    }
}

void LogicManager::Stop() {
    std::lock_guard<std::mutex> lock(configMutex_);
    StopInternal();
}

void LogicManager::StopInternal() {
    isRunning_ = false;
    // Always join if joinable (the loop may have exited on its own after a crash)
    if (handlerThread_.joinable()) {
        handlerThread_.join();
    }
    recoil_active_ = false;
}

// ========== Configuration & Initialization ==========

void LogicManager::SetConfig(const config::RemoteConfig& config) {
    // First stop the thread without holding the lock to prevent deadlock
    {
        std::lock_guard<std::mutex> lock(configMutex_);
        isRunning_ = false;  // Signal thread to stop
    }

    // Handle thread termination
    if (handlerThread_.joinable()) { handlerThread_.join(); }

    // Now safely reconfigure with lock
    {
        std::lock_guard<std::mutex> lock(configMutex_);

        selectedProfileIndex_ = 0;  // Reset to default profile on config change

        // Store config
        sharedConfig_.Store(config);

        logger_.info("SetConfig called with mode type: {}", static_cast<int>(config.mode.type));

        // Reload renderers when the blob path changed
        if (loadedBlobPath_ != config.abcurves.blob_path) {
            aimRenderer_.Unload();
            dodgeRenderer_.Unload();
            loadedBlobPath_ = config.abcurves.blob_path;
        }

        if (config.abcurves.enabled && config.abcurves.dodge_humanize && !dodgeRenderer_.IsReady()) {
            if (dodgeRenderer_.Init(config.abcurves.blob_path)) {
                logger_.info("Dodge ABCurves renderer initialized from {}", config.abcurves.blob_path);
            } else {
                logger_.warn("Failed to init dodge ABCurves renderer from {}", config.abcurves.blob_path);
            }
        }

        // Initialize aim renderer when AB Curves is enabled (separate from dodge)
        if (config.abcurves.enabled && !aimRenderer_.IsReady()) {
            if (aimRenderer_.Init(config.abcurves.blob_path)) {
                logger_.info("Aim ABCurves renderer initialized from {}", config.abcurves.blob_path);
            } else {
                logger_.warn("Failed to init aim ABCurves renderer from {}", config.abcurves.blob_path);
            }
        }
        aimEventActive_ = false;

        // Set class IDs for aim point calculation
        SetClassIds(config.mode.model.name);

        // Clean up
        recoil_active_ = false;
        StartInternal();
    }

    km_->LockAllMovingKeys(false);

    if (axisCallbackInstalled_) { return; }
    axisCallbackInstalled_ = true;
    km_->AddAxisStateChangeCallback([this](const Kmbox::AxisState& axis_state) {
        // Feed raw mouse observations to AB Curves aim renderer for warm-up
        if (aimRenderer_.IsReady()) {
            aimRenderer_.ObserveRaw(axis_state.x, axis_state.y);
        }

        std::lock_guard<std::mutex> lock(axisHistoryMutex_);

        axisHistory_.push_back(axis_state);

        // Prune entries older than 1 second
        auto cutoff = axis_state.time - std::chrono::seconds(1);
        while (!axisHistory_.empty() && axisHistory_.front().time < cutoff) {
            axisHistory_.pop_front();
        }
    });
}

void LogicManager::SetClassIds(config::ModelName /*modelName*/) {
    // Every model is a custom model; its class roles come from the config.
    auto cfg = sharedConfig_.Access();
    const config::CustomModel& custom = cfg->mode.model.custom;
    headClassIds_ = custom.head_ids;
    bodyClassIds_ = custom.body_ids;
    abilityClassIds_ = custom.ability_ids;
    flashClassIds_ = custom.flash_ids;
    if (headClassIds_.empty() && bodyClassIds_.empty()) {
        headClassIds_ = {custom.head.id};
        bodyClassIds_ = {custom.body.id};
    }
}
void LogicManager::ProcessLoop() {
    try {
        while (isRunning_) {
            // Execute pending timer tasks on main thread (thread-safe)
            {
                std::lock_guard<std::mutex> lock(taskMutex_);
                for (auto& task : pendingTasks_) {
                    task();  // Execute on main thread - safe to access all state
                }
                pendingTasks_.clear();
            }

            // Refresh cached config once per frame (one lock instead of one per access)
            RefreshFrameCache();

            auto now = std::chrono::steady_clock::now();

            if (lockPhysicalTime_ && now >= lockPhysicalTime_.value()) { UnlockPhysicalMovement(); }

            // Handle recoil reset
            if (!IsLeftDown() && !IsFlickKeyDown() && recoil_active_) {
                ResetRecoil();

                UnlockPhysicalMovement();
            }

            if (!IsFlickKeyDown() && flickManager_.IsFlickActive()) {
                ResetRecoil();
                HandleTrigger();

                UnlockPhysicalMovement();
            }

            // Detect target using the cloned frame
            auto [targetPoint, skip] = DetectTarget();
            if (targetPoint.has_value()) { lastTargetSeenTime_ = now; }
            // Only a fresh detection result with no target counts as "lost", and only after
            // kTargetLostGrace of continuous misses (a single missed frame must not re-roll the reaction delay)
            const bool targetLost = !targetPoint.has_value() && !skip &&
                                    (now - lastTargetSeenTime_) > kTargetLostGrace;
            if (!targetPoint.has_value() && !skip) {
                ResetRecoil();
                HandleTrigger();

                UnlockPhysicalMovement();
                if (targetLost) { aimEventActive_ = false; }
            }

            // Check if handler key is down
            if (!keyWatcher_->IsHandlerKeyDown()) {
                aimEventActive_ = false;
                std::this_thread::sleep_for(std::chrono::microseconds(500));  // prevents CPU spinning
                continue;
            }

            if (!targetPoint.has_value()) {
                if (targetLost) { aimEventActive_ = false; }
                // Short wait so the loop does not spin a full core between detection frames
                std::this_thread::sleep_for(std::chrono::microseconds(skip ? 500 : 100));
                continue;
            }

            // Fast exit check before processing
            if (!isRunning_) break;

            ProcessTarget(targetPoint.value());
            if (IsFlickKeyDown()) { lastFoundTargetTime_ = std::chrono::steady_clock::now(); }
        }
    } catch (const std::exception& e) {
        logger_.error("LogicManager crashed: {}", e.what());
        isRunning_ = false;
    } catch (...) {
        logger_.error("LogicManager crashed with unknown error");
        isRunning_ = false;
    }
}

std::pair<std::optional<cv::Point>, bool> LogicManager::DetectTarget() {
    // Block until new detection data is available (written by DetectionEngine)
    auto [detectionData, detectionVersion] = detectionSlot_->GetDetectionData(lastDetectionVersion_);
    if (!detectionData) {
        if (detectionVersion > lastDetectionVersion_) {
            cachedDetections_.clear();
            lastDetectionVersion_ = detectionVersion;
            return {std::nullopt, false};
        }

        return {std::nullopt, true};
    }

    lastDetectionVersion_ = detectionVersion;

    bool dodge = FlashCheck(detectionData);
    if (dodge) { return {std::nullopt, false}; }

    std::optional<cv::Point2f> targetPoint;

    const config::DetectionMode detectionMode = frameConfig_.mode.type;

    if (detectionMode == config::DetectionMode::PixelSeek) {
        // Pixel seek mode - read mask from DetectionSlot
        // Always update cache with current frame's mask (even if empty)
        if (detectionData->mask.has_value()) {
            const cv::Mat& mask = detectionData->mask.value();
            cachedMask_ = mask.clone();
            targetPoint = GetHighestMaskPoint(mask);
        } else {
            cachedMask_ = cv::Mat();  // Clear mask when new data has no mask
        }
    } else {
        // Object detection mode - read detections from DetectionSlot
        if (!detectionData->detections.empty()) {
            targetPoint = GetObjectDetectionAimPoint(detectionData->detections);

            // Cache detections for trigger
            cachedDetections_ = detectionData->detections;
        }
    }

    // Store aim point in overlay for visualization
    std::optional<cv::Point> aimPointOpt;
    if (targetPoint.has_value()) { aimPointOpt = cv::Point(static_cast<int>(targetPoint->x), static_cast<int>(targetPoint->y)); }
    overlaySlot_->StoreAimPoint(std::move(aimPointOpt));

    if (targetPoint.has_value()) { return {cv::Point(static_cast<int>(targetPoint->x), static_cast<int>(targetPoint->y)), false}; }
    return {std::nullopt, false};
}

void LogicManager::ProcessTarget(const cv::Point& targetPoint) {
    auto aimBase = (IsFlickKeyDown() && IsFlickEnabled()) ? GetSelectedProfile().flick.base : GetSelectedProfile().aim.base;

    // --- Reaction delay: when acquiring a NEW target, add human-like reaction time ---
    if (!aimEventActive_) {
        // New target detected — set reaction delay and randomize engagement parameters
        auto now = std::chrono::steady_clock::now();
        std::uniform_int_distribution<int> delayDist(80, 180);
        reactionDelayUntil_ = now + std::chrono::milliseconds(delayDist(aimRng_));
        std::uniform_real_distribution<float> biasDist(-3.0f, 3.0f);
        curveBias_ = biasDist(aimRng_);
        engagementTicks_ = 0;
        abEventStarted_ = false;
        aimEventActive_ = true;  // target engaged: don't re-roll reaction delay every frame
    }

    // Skip aim this frame if still within reaction delay
    if (reactionDelayUntil_.has_value()) {
        auto now = std::chrono::steady_clock::now();
        if (now < reactionDelayUntil_.value()) {
            return;  // Human reaction time — skip this frame
        }
        reactionDelayUntil_ = std::nullopt;  // Delay elapsed, clear it
    }

    // Calculate recoil-adjusted coordinates
    int recoilOffset = CalculateRecoilOffset();

    if (IsFlickKeyDown()) { HandleTrigger(); }

    std::optional<MovePoint> aimPoint = CalculateCoordinates(targetPoint, aimBase, recoilOffset);

    if (aimPoint.has_value()) {
        MovePoint aimPointValue = aimPoint.value();
        aimPointValue.y += recoilOffset;

        if (IsFlickKeyDown() && aimPointValue.instant) {
            HandleSilent(aimPointValue);
            return;
        }

        // Apply AB Curves humanization to aim movement when enabled
        const bool useAimCurves = frameConfig_.abcurves.enabled &&
                                  frameConfig_.abcurves.strength > 0.0f &&
                                  aimRenderer_.IsReady() &&
                                  aimRenderer_.ObservationCount() >= frameConfig_.abcurves.observe_ticks;

        if (useAimCurves) {
            if (!abEventStarted_) {
                aimRenderer_.BeginEvent();
                abEventStarted_ = true;
            }

            const int32_t dxQ16 = abcurves::ABCurvesRenderer::ToQ16(static_cast<float>(aimPointValue.x));
            const int32_t dyQ16 = abcurves::ABCurvesRenderer::ToQ16(static_cast<float>(aimPointValue.y));
            auto report = aimRenderer_.Step(dxQ16, dyQ16);

            // Blend between raw and humanized based on strength
            const float s = frameConfig_.abcurves.strength;
            if (s >= 1.0f) {
                aimPointValue.x = report.dx;
                aimPointValue.y = report.dy;
            } else {
                aimPointValue.x = static_cast<int>(std::round(aimPointValue.x * (1.0f - s) + report.dx * s));
                aimPointValue.y = static_cast<int>(std::round(aimPointValue.y * (1.0f - s) + report.dy * s));
            }

            logger_.trace("ABCurves aim: raw=({},{}) -> humanized=({},{}), strength={:.0f}%",
                          dxQ16 >> 16, dyQ16 >> 16, aimPointValue.x, aimPointValue.y, s * 100.0f);
        }

        Move(aimPointValue);

        // Timing jitter: add micro-delay when far from target for anti-ban
        {
            const float dx = static_cast<float>(targetPoint.x) - static_cast<float>(frameConfig_.capture.size) / 2.0f;
            const float dy = static_cast<float>(targetPoint.y) - static_cast<float>(frameConfig_.capture.size) / 2.0f;
            const float dist = std::sqrt(dx * dx + dy * dy);
            if (dist > 10.0f) {
                std::uniform_int_distribution<int> jitterDist(0, 2000);
                std::this_thread::sleep_for(std::chrono::microseconds(jitterDist(aimRng_)));
            }
        }
    }
}

void LogicManager::UnlockPhysicalMovement() {
    if (lockPhysicalTime_) {
        km_->LockMx(false);
        km_->LockMy(false);
        lockPhysicalTime_ = std::nullopt;
    }
}

void LogicManager::HandleNoTarget() {
    ResetRecoil();
    HandleTrigger();

    UnlockPhysicalMovement();

    // End AB Curves aim event when target is lost
    if (aimEventActive_) {
        aimEventActive_ = false;
    }

    // Reset sticky aim & anti-ban state when target is lost
    reactionDelayUntil_ = std::nullopt;
    engagementTicks_ = 0;

    // No need to yield - next loop iteration will block efficiently in GetDetectionDataWait()
}

std::optional<cv::Point2f> LogicManager::GetHighestMaskPoint(const cv::Mat& mask) {
    if (mask.empty()) return std::nullopt;

    const int captureSize = frameConfig_.capture.size;
    const int cx = captureSize / 2;  // Use int for center to avoid float conversions
    const int cy = captureSize / 2;

    // Pre-calculate FOV bounds
    const int xRadius = std::max(1, Fov() / 2);  // Ensure minimum 1 pixel radius
    int yRadius = xRadius;                       // Use int arithmetic

    if (recoil_active_) {
        // When recoil is active, maximize y radius to allow full vertical range
        yRadius = cy;  // Maximum y radius to cover full screen height
    }

    // Pre-calculate bounds with tighter limits
    const int yMin = std::max(0, cy - yRadius);
    const int yMax = std::min(captureSize, cy + yRadius + 1);
    const int xMin = std::max(0, cx - xRadius);
    const int xMax = std::min(captureSize, cx + xRadius + 1);

    // Pre-calculate squared radius for distance checks
    const int xRadiusSq = xRadius * xRadius;

    // Direct pointer access
    const uint8_t* maskData = mask.ptr<uint8_t>();
    const int step = mask.step[0];

    // Scan from TOP to BOTTOM (find highest/topmost targets first)
    std::optional<cv::Point2f> fastResult;
    for (int y = yMin; y < yMax; ++y) {
        const uint8_t* row = maskData + y * step;
        const int dy = y - cy;

        // Skip this row if it's outside Y bounds (early exit)
        const int dyAbs = (dy < 0) ? -dy : dy;  // Avoid std::abs call
        if (dyAbs > yRadius) continue;

        // For this Y level, find the closest X to center
        int bestXDistSq = INT_MAX;
        int bestX = -1;

        // Process 4 pixels at a time for better cache usage and potential vectorization
        int x = xMin;
        const int xMaxAligned = xMax - (xMax - xMin) % 4;

        // Main vectorizable loop - process 4 pixels at once
        for (; x < xMaxAligned; x += 4) {
            // Load 4 pixels at once
            uint32_t pixels;
            std::memcpy(&pixels, &row[x], sizeof(pixels));

            if (pixels) {  // At least one non-zero pixel
                // Check each of the 4 pixels individually
                for (int i = 0; i < 4; ++i) {
                    if (row[x + i]) {
                        const int dx = (x + i) - cx;
                        const int dxSq = dx * dx;

                        // Check if within circular FOV and closer than current best
                        if (dxSq <= xRadiusSq && dxSq < bestXDistSq) {
                            bestXDistSq = dxSq;
                            bestX = x + i;
                        }
                    }
                }
            }
        }

        // Handle remaining pixels (less than 4)
        for (; x < xMax; ++x) {
            if (row[x]) {
                const int dx = x - cx;
                const int dxSq = dx * dx;

                if (dxSq <= xRadiusSq && dxSq < bestXDistSq) {
                    bestXDistSq = dxSq;
                    bestX = x;
                }
            }
        }

        // If we found a valid point at this Y level, save it
        if (bestX >= 0) {
            fastResult = cv::Point2f(static_cast<float>(bestX), static_cast<float>(y));
            break;  // Found first valid point
        }
    }

    // If fast logic found a point BELOW center, use blob-based fallback for better accuracy
    if (fastResult.has_value() && fastResult->y > cy) {
        auto blobResult = GetHighestBlobCentroid(mask, xRadius, yRadius);
        if (blobResult.has_value()) {
            return blobResult;  // Use blob centroid if available
        }
    }

    return fastResult;
}

std::optional<cv::Point2f> LogicManager::GetHighestBlobCentroid(const cv::Mat& mask, int xRadius, int yRadius) {
    // Blob-based logic: find connected components and select topmost centroid
    cv::Mat labels, stats, centroids;
    int numComponents = cv::connectedComponentsWithStats(mask, labels, stats, centroids);
    if (numComponents <= 1) return std::nullopt;  // No blobs (skip background)

    const int captureSize = frameConfig_.capture.size;
    const float fovRadiusX = static_cast<float>(xRadius);
    const float fovRadiusY = static_cast<float>(yRadius);
    const float cx = captureSize / 2.0f;
    const float cy = captureSize / 2.0f;

    int bestIdx = -1;
    double bestY = std::numeric_limits<double>::max();

    for (int i = 1; i < numComponents; ++i) {  // Skip background (label 0)
        const cv::Point2d center(centroids.at<double>(i, 0), centroids.at<double>(i, 1));
        const double dx = (center.x - cx) / fovRadiusX;
        const double dy = (center.y - cy) / fovRadiusY;
        const double dist = std::sqrt(dx * dx + dy * dy);

        // Discard if outside elliptical FOV
        if (dist > 1.0) continue;

        // Choose the top-most (smallest y)
        if (center.y < bestY) {
            bestY = center.y;
            bestIdx = i;
        }
    }

    if (bestIdx == -1) return std::nullopt;

    return cv::Point2f(static_cast<float>(centroids.at<double>(bestIdx, 0)), static_cast<float>(centroids.at<double>(bestIdx, 1)));
}

std::optional<cv::Point2f> LogicManager::GetObjectDetectionAimPoint(const std::vector<Detection>& detections) {
    if (detections.empty()) { return std::nullopt; }

    // Configuration
    const int captureSize = frameConfig_.capture.size;

    const int fov = Fov();
    const int cx = captureSize / 2;
    const int cy = captureSize / 2;
    const int xRadius = std::max(1, fov / 2);
    int yRadius = xRadius;

    // Helper lambdas for class identification
    auto isBodyClass = [this](int classId) {
        return std::find(bodyClassIds_.begin(), bodyClassIds_.end(), classId) != bodyClassIds_.end();
    };

    auto isHeadClass = [this](int classId) {
        return std::find(headClassIds_.begin(), headClassIds_.end(), classId) != headClassIds_.end();
    };

    auto isAbilityClass = [this](int classId) {
        return std::find(abilityClassIds_.begin(), abilityClassIds_.end(), classId) != abilityClassIds_.end();
    };

    auto getConfidenceThreshold = [this, &isAbilityClass](int classId) {
        return isAbilityClass(classId) ? minAbilityConfidence() : minConfidence();
    };

    // Check if point is within FOV ellipse
    auto isWithinFov = [&](float dx, float dy) {
        float dxNorm = dx / xRadius;
        float dyNorm = dy / yRadius;
        return dxNorm * dxNorm + dyNorm * dyNorm <= 1.0f;
    };

    // Get closest point on bbox to center
    auto getClosestPointToCenter = [&](const cv::Rect2f& bbox) -> std::pair<float, float> {
        float closestX = std::clamp(static_cast<float>(cx), bbox.x, bbox.x + bbox.width);
        float closestY = std::clamp(static_cast<float>(cy), bbox.y, bbox.y + bbox.height);
        return {closestX - cx, closestY - cy};
    };

    // Adjust yRadius during active recoil
    if (recoil_active_) {
        const auto& recoilConfig = GetSelectedProfile().recoil;
        const auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - recoil_start_time_).count();

        if (elapsed >= recoilConfig.delay) {
            int nearestYDist = INT_MAX;

            for (const auto& det : detections) {
                if (!isBodyClass(det.class_id) && !isHeadClass(det.class_id) && !isAbilityClass(det.class_id)) { continue; }
                if (det.confidence < getConfidenceThreshold(det.class_id)) { continue; }

                int yDist = std::abs(static_cast<int>(det.bbox.y) - cy);
                nearestYDist = std::min(nearestYDist, yDist);
            }

            if (nearestYDist != INT_MAX) { yRadius = nearestYDist; }
        }
    }

    // Categorize detections
    std::vector<const Detection*> headDetections;
    std::vector<const Detection*> bodyDetections;
    std::vector<const Detection*> abilityDetections;

    for (const auto& det : detections) {
        // Skip oversized detections
        if (det.bbox.width > 100.0f) { continue; }

        const bool isBody = isBodyClass(det.class_id);
        const bool isHead = isHeadClass(det.class_id);
        const bool isAbility = isAbilityClass(det.class_id);

        if (!isBody && !isHead && !isAbility) { continue; }

        if (det.confidence < getConfidenceThreshold(det.class_id)) { continue; }

        // Check FOV intersection
        auto [dx, dy] = getClosestPointToCenter(det.bbox);
        if (!isWithinFov(dx, dy)) { continue; }

        if (isHead) {
            headDetections.push_back(&det);
        } else if (isBody) {
            bodyDetections.push_back(&det);
        } else {
            abilityDetections.push_back(&det);
        }
    }

    // Target selection
    const auto now = std::chrono::steady_clock::now();
    auto timeSinceLastTarget = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastTargetTime_).count();

    std::vector<const Detection*> candidates;

    // Priority: 2+ bodies > heads > single body > abilities (after 160ms)
    if (bodyDetections.size() >= 2) {
        candidates = bodyDetections;
    } else if (!headDetections.empty()) {
        candidates = headDetections;
    } else if (!bodyDetections.empty()) {
        candidates = bodyDetections;
    } else if (timeSinceLastTarget >= 160 && !abilityDetections.empty()) {
        candidates = abilityDetections;
    }

    if (candidates.empty()) { return std::nullopt; }

    // Find best target with persistence logic
    auto getDistanceSquared = [&](const Detection* det) {
        float centerX = det->bbox.x + det->bbox.width * 0.5f;
        float centerY = det->bbox.y + det->bbox.height * 0.5f;
        float dx = centerX - cx;
        float dy = centerY - cy;
        return dx * dx + dy * dy;
    };

    const Detection* bestTarget = nullptr;
    const Detection* lastTrackedTarget = nullptr;
    float bestDistSq = FLT_MAX;
    float lastTargetDistSq = FLT_MAX;

    const bool hasRecentTarget =
        lastTargetBbox_.has_value() && std::chrono::duration_cast<std::chrono::milliseconds>(now - lastTargetTime_).count() < 1000;

    for (const auto* det : candidates) {
        float distSq = getDistanceSquared(det);

        // Check for previously tracked target (30% overlap threshold for stickier tracking)
        if (hasRecentTarget) {
            float overlap = (det->bbox & lastTargetBbox_.value()).area() / static_cast<float>(det->bbox.area());
            if (overlap > 0.3f) {
                lastTrackedTarget = det;
                lastTargetDistSq = distSq;
            }
        }

        if (distSq < bestDistSq) {
            bestDistSq = distSq;
            bestTarget = det;
        }
    }

    // Strong target persistence: only switch if new target is 5x closer
    if (lastTrackedTarget && bestTarget && lastTrackedTarget != bestTarget) {
        if (bestDistSq >= lastTargetDistSq * 0.2f) { bestTarget = lastTrackedTarget; }
    }

    if (!bestTarget) { return std::nullopt; }

    // Update tracking state
    lastTargetBbox_ = bestTarget->bbox;

    if (isBodyClass(bestTarget->class_id) || isHeadClass(bestTarget->class_id)) { lastTargetTime_ = now; }
    if (isAbilityClass(bestTarget->class_id)) { lastAbilityTime_ = now; }

    // Calculate aim point
    float aimX = bestTarget->bbox.x + bestTarget->bbox.width * 0.5f;
    float aimY = isBodyClass(bestTarget->class_id) ? bestTarget->bbox.y + bestTarget->bbox.height * 0.05f  // Upper portion for body
                                                   : bestTarget->bbox.y + bestTarget->bbox.height * 0.5f;  // Center for head/ability

    return cv::Point2f(aimX, aimY);
}

void LogicManager::HandleSilent(MovePoint aimPoint) {
    const int cooldown = GetSelectedProfile().flick.cooldown;
    const int delay = GetSelectedProfile().flick.delay;
    const bool magic = GetSelectedProfile().flick.gay;
    const double sensitivity = GetSelectedProfile().flick.sensitivity;
    const double factor = 1.07437623 * pow(sensitivity, -0.9936827126);

    const double monitorWidth = static_cast<double>(frameConfig_.monitor.width);
    const double monitorHeight = static_cast<double>(frameConfig_.monitor.height);

    const double distance_x = factor * (1920.0 / monitorWidth);
    const double distance_y = factor * (1080.0 / monitorHeight);

    cv::Point silentAimPoint = {};
    silentAimPoint.x = std::lround(static_cast<double>(aimPoint.x) * distance_x);
    silentAimPoint.y = std::lround(static_cast<double>(aimPoint.y) * distance_y);

    km_->SilentClick(silentAimPoint, cooldown, delay, magic);
    lastSilentTime_ = std::chrono::steady_clock::now();

    auto flickMode = GetFlickMode();
    if (flickMode == config::MagnetMode::AssaultRifleXTrueSilent) { HandleTrigger(true); }
}

void LogicManager::HandleTrigger(bool didFire) {
    const auto& flickConfig = GetSelectedProfile().flick;
    const config::MagnetMode flickMode = GetFlickFusedMode();
    const uint64_t flickCooldown = std::max(flickConfig.cooldown, 90);

    bool isIdle = flickManager_.GetFlickState() == FlickState::Empty;
    bool inTarget = isIdle ? IsTargetCenteredForTrigger() : IsLocking();

    inTarget ? HandleInTarget() : HandleOutOfTarget();

    // Rifle mode: additional cooldown check for firing -> sleeping
    if (flickMode == config::MagnetMode::Rifle && flickManager_.TimeSinceLastUpdatedAt() > flickCooldown &&
        flickManager_.TrySetFlickState(FlickState::Firing, FlickState::Sleeping)) {
        StopFiring();
    }

    // Reset after sleep duration
    if (flickManager_.IsFlickSleeping() && flickManager_.TimeSinceLastUpdatedAt() > flickConfig.sleep) { flickManager_.Reset(); }
}

void LogicManager::HandleInTarget() {
    const auto& flickConfig = GetSelectedProfile().flick;
    const config::MagnetMode flickMode = GetFlickFusedMode();

    // Initialize flick if idle
    if (flickManager_.GetFlickState() == FlickState::Empty) {
        flickManager_.StartFlick();
        flickManager_.TrySetFlickState(FlickState::Preparing, FlickState::Prepared);

        if (flickConfig.always_mode) { km_->LockAllMovingKeys(true); }
    }

    // Start firing after delay
    if (flickManager_.TimeSinceStart() > flickConfig.delay && flickManager_.TrySetFlickState(FlickState::Prepared, FlickState::Firing)) {
        km_->Left(true);
    }

    // AssaultRifle: auto-stop after duration
    if (flickConfig.always_mode && flickMode == config::MagnetMode::AssaultRifle && flickConfig.duration > 0 &&
        flickManager_.TimeSinceLastUpdatedAt() > flickConfig.duration &&
        flickManager_.TrySetFlickState(FlickState::Firing, FlickState::Sleeping)) {
        StopFiring();
    }
}

void LogicManager::HandleOutOfTarget() {
    const auto& flickConfig = GetSelectedProfile().flick;
    const config::MagnetMode flickMode = GetFlickFusedMode();

    // Cancel preparation
    flickManager_.TrySetFlickState(FlickState::Preparing, FlickState::Empty);

    if (flickManager_.GetFlickState() == FlickState::Prepared) {
        flickManager_.SetFlickState(FlickState::Empty);

        if (flickConfig.always_mode) { km_->LockAllMovingKeys(false); }
    }

    // Stop firing based on mode
    const bool shouldStopFiring = (flickMode == config::MagnetMode::AssaultRifle) ? flickManager_.TimeSinceLastUpdatedAt() > flickConfig.cooldown : true;

    if (shouldStopFiring && flickManager_.TrySetFlickState(FlickState::Firing, FlickState::Sleeping)) {
        StopFiring();
    }
}

void LogicManager::StopFiring() {
    const auto& flickConfig = GetSelectedProfile().flick;

    km_->Left(false);
    ResetRecoil(true);

    if (flickConfig.always_mode) { km_->LockAllMovingKeys(false); }
}

bool LogicManager::IsLocking() {
    const int captureSize = frameConfig_.capture.size;
    const bool recoilEnabled = GetSelectedProfile().recoil.enabled;

    const int cx = captureSize / 2;
    const int cy = captureSize / 2;

    // Collect head, body, and ability detections separately
    std::vector<const Detection*> allowDetections;

    for (const auto& detection : cachedDetections_) {
        if (detection.confidence < minConfidence()) continue;

        bool isHeadClass = std::find(headClassIds_.begin(), headClassIds_.end(), detection.class_id) != headClassIds_.end();
        bool isBodyClass = std::find(bodyClassIds_.begin(), bodyClassIds_.end(), detection.class_id) != bodyClassIds_.end();
        bool isAbilityClass = std::find(abilityClassIds_.begin(), abilityClassIds_.end(), detection.class_id) != abilityClassIds_.end();

        if (isHeadClass) {
            allowDetections.push_back(&detection);
        } else if (isBodyClass) {
            allowDetections.push_back(&detection);
        } else if (isAbilityClass) {
            allowDetections.push_back(&detection);
        }
    }

    for (const auto* detection : allowDetections) {
        int objectLeft = static_cast<int>(detection->bbox.x);
        int objectRight = static_cast<int>(detection->bbox.x + detection->bbox.width);
        int objectTop = static_cast<int>(detection->bbox.y);
        int objectBottom = static_cast<int>(detection->bbox.y + detection->bbox.height);

        // Wider lock for models that tell both teams apart (several head classes, e.g. CS2)
        int spread = headClassIds_.size() > 1 ? 20 : 10;

        // Check X: crosshair within spread px of left/right edge, or inside object
        bool xMatch =
            (std::abs(objectLeft - cx) <= spread) || (std::abs(objectRight - cx) <= spread) || (cx >= objectLeft && cx <= objectRight);

        if (!xMatch) continue;

        // Check Y: if recoil enabled, allow all Y; otherwise 10px spread
        if (recoilEnabled) {
            // Allow all Y
            return true;
        } else {
            // 10px spread Y check
            bool yMatch = (std::abs(objectTop - cy) <= 10) || (std::abs(objectBottom - cy) <= 10) || (cy >= objectTop && cy <= objectBottom);
            if (yMatch) { return true; }
        }
    }

    return false;
}

void LogicManager::ResetFlash() {
    firstFlashTime_.reset();
    lastFlashDetection_.reset();
}

bool LogicManager::FlashCheck(std::shared_ptr<DetectionData> detectionData) {
    const double flashMinConfidence = minFlashConfidence();

    const double inGameSensivity = frameConfig_.mode.model.in_game_sensitivity;
    const float captureSize = static_cast<float>(frameConfig_.capture.size);
    const float centerX = captureSize / 2.0f;

    const auto now = std::chrono::steady_clock::now();

    if (flashClassIds_.empty()) { return false; }

    int flashObjectsCount = 0;
    const Detection* flashDetection = nullptr;
    for (const auto& detection : detectionData->detections) {
        bool isFlashClass = std::find(flashClassIds_.begin(), flashClassIds_.end(), detection.class_id) != flashClassIds_.end();
        if (isFlashClass) {
            flashObjectsCount++;
            if (flashObjectsCount == 1) { flashDetection = &detection; }
        }
    }

    // reset when found 2 or more flash objects in the same frame or no flash detected
    if (flashObjectsCount != 1) {
        ResetFlash();
        return false;
    }

    // Check confidence AFTER confirming exactly 1 flash
    if (flashDetection->confidence < flashMinConfidence) {
        ResetFlash();
        return false;
    }

    // Check if flash is in any of the 4 corners
    {
        bool inTopLeftEdge = flashDetection->bbox.x == 0 && flashDetection->bbox.y == 0;
        bool inTopRightEdge = (flashDetection->bbox.x + flashDetection->bbox.width >= captureSize) && flashDetection->bbox.y == 0;
        bool inBottomLeftEdge = flashDetection->bbox.x == 0 && (flashDetection->bbox.y + flashDetection->bbox.height >= captureSize);
        bool inBottomRightEdge = (flashDetection->bbox.x + flashDetection->bbox.width >= captureSize) &&
                                 (flashDetection->bbox.y + flashDetection->bbox.height >= captureSize);

        bool isInCorners = inTopLeftEdge || inTopRightEdge || inBottomLeftEdge || inBottomRightEdge;
        if (isInCorners) {
            ResetFlash();
            return false;
        }
    }

    {
        float flashArea = flashDetection->bbox.width * flashDetection->bbox.height;

        bool touchesEdge = (flashDetection->bbox.x == 0) || (flashDetection->bbox.x + flashDetection->bbox.width >= captureSize) ||
                           (flashDetection->bbox.y == 0) || (flashDetection->bbox.y + flashDetection->bbox.height >= captureSize);

        if (flashArea < 150 && touchesEdge) {
            ResetFlash();
            return false;
        }
    }

    if (!firstFlashTime_.has_value()) { firstFlashTime_ = now; }

    if (!lastFlashDetection_.has_value()) {
        lastFlashDetection_ = *flashDetection;
        return false;
    }

    {
        cv::Point2f currentCenter(flashDetection->bbox.x + flashDetection->bbox.width * 0.5f,
                                  flashDetection->bbox.y + flashDetection->bbox.height * 0.5f);

        cv::Point2f lastCenter(lastFlashDetection_.value().bbox.x + lastFlashDetection_.value().bbox.width * 0.5f,
                               lastFlashDetection_.value().bbox.y + lastFlashDetection_.value().bbox.height * 0.5f);

        float positionDelta = std::sqrt((currentCenter.x - lastCenter.x) * (currentCenter.x - lastCenter.x) +
                                        (currentCenter.y - lastCenter.y) * (currentCenter.y - lastCenter.y));

        if (positionDelta > 80.0f) {
            logger_.info("Flash position delta too high: {:.2f}", positionDelta);
            ResetFlash();
            return false;
        }

        float currentArea = flashDetection->bbox.width * flashDetection->bbox.height;
        float lastArea = lastFlashDetection_.value().bbox.width * lastFlashDetection_.value().bbox.height;
        float sizeRatio = std::max(currentArea, lastArea) / std::min(currentArea, lastArea);

        if (sizeRatio > 1.5f) {
            logger_.info("Flash size ratio too high: {:.2f}", sizeRatio);
            ResetFlash();
            return false;
        }
    }

    auto timeSinceFirstFlash = std::chrono::duration_cast<std::chrono::milliseconds>(now - firstFlashTime_.value()).count();

    lastFlashDetection_ = *flashDetection;
    if (timeSinceFirstFlash < 50) { return false; }

    logger_.info("Flash detected with confidence {:.2f}, since first flash: {} ms", flashDetection->confidence, timeSinceFirstFlash);

    auto timeSinceLastAbility = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastAbilityTime_).count();
    if (timeSinceLastAbility < 500) {
        ResetFlash();
        return false;
    }

    auto timeSinceLastDodge = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFlashDodgeTime_).count();
    if (timeSinceLastDodge < 2500) {
        ResetFlash();
        return false;
    }

    // Calculate flash center
    cv::Point2f flashCenter(flashDetection->bbox.x + flashDetection->bbox.width * 0.5f,
                            flashDetection->bbox.y + flashDetection->bbox.height * 0.5f);

    // Calculate screen center
    const double factor = 1.07437623 * pow(inGameSensivity, -0.9936827126);

    const double monitorWidth = static_cast<double>(frameConfig_.monitor.width);
    const double monitorHeight = static_cast<double>(frameConfig_.monitor.height);

    const double distance_x = factor * (1920.0 / monitorWidth);
    const double distance_y = factor * (1080.0 / monitorHeight);

    // If flash is right of center, move left; if left of center, move right
    int totalMoveX = (flashCenter.x > centerX) ? distance_x * -(monitorWidth / 1.6) : distance_x * (monitorWidth / 1.6);
    // Always move down (positive Y)
    int totalMoveY = distance_y * (monitorHeight / 5.0);

    // Lock mouse axes before flash dodge
    HandleTrigger();
    km_->LockMx(true);
    km_->LockMy(true);
    km_->Left(false);
    km_->Right(false);
    km_->LockButton("ml", true);
    km_->LockButton("mr", true);

    static std::random_device rd;
    static std::mt19937 gen(rd());

    const bool useABCurves = frameConfig_.abcurves.enabled &&
                             frameConfig_.abcurves.dodge_humanize &&
                             dodgeRenderer_.IsReady();

    // --- Move OUT phase ---
    constexpr int kOutTicks = 32;
    constexpr int kOutTickDelayUs = 1500;

    if (useABCurves) {
        dodgeRenderer_.BeginEvent(gen());
        const float perTickDxF = static_cast<float>(totalMoveX) / kOutTicks;
        const float perTickDyF = static_cast<float>(totalMoveY) / kOutTicks;
        const int32_t perTickDxQ16 = abcurves::ABCurvesRenderer::ToQ16(perTickDxF);
        const int32_t perTickDyQ16 = abcurves::ABCurvesRenderer::ToQ16(perTickDyF);

        for (int i = 0; i < kOutTicks; ++i) {
            auto report = dodgeRenderer_.Step(perTickDxQ16, perTickDyQ16);
            if (report.dx != 0 || report.dy != 0) {
                Move({report.dx, report.dy});
            }
            std::this_thread::sleep_for(std::chrono::microseconds(kOutTickDelayUs));
        }
    } else {
        std::uniform_int_distribution<int> sleepDistOut(1, 3);
        std::uniform_real_distribution<float> varianceDist(0.5f, 2.0f);

        std::vector<int> moveOutPartsX, moveOutPartsY;
        int remainingX = std::abs(totalMoveX);
        int remainingY = std::abs(totalMoveY);

        for (int i = 0; i < kOutTicks - 1; ++i) {
            int baseX = std::max(1, remainingX / (kOutTicks - i));
            int partX = std::clamp(static_cast<int>(baseX * varianceDist(gen)), 1, remainingX);
            moveOutPartsX.push_back(partX);
            remainingX -= partX;
            int baseY = std::max(1, remainingY / (kOutTicks - i));
            int partY = std::clamp(static_cast<int>(baseY * varianceDist(gen)), 1, remainingY);
            moveOutPartsY.push_back(partY);
            remainingY -= partY;
        }
        moveOutPartsX.push_back(remainingX);
        moveOutPartsY.push_back(remainingY);

        for (size_t i = 0; i < moveOutPartsX.size(); ++i) {
            int mx = (totalMoveX > 0) ? moveOutPartsX[i] : -moveOutPartsX[i];
            int my = moveOutPartsY[i];
            Move({mx, my});
            float progress = static_cast<float>(i) / static_cast<float>(moveOutPartsX.size());
            int delay = static_cast<int>(sleepDistOut.a() + (sleepDistOut.b() - sleepDistOut.a()) * progress);
            std::uniform_int_distribution<int> d(delay, sleepDistOut.b());
            std::this_thread::sleep_for(std::chrono::milliseconds(d(gen)));
        }
    }

    // Random wait while dodged
    std::uniform_int_distribution<int> waitDist(350, 400);
    std::this_thread::sleep_for(std::chrono::milliseconds(waitDist(gen)));

    // --- Move BACK phase ---
    std::uniform_real_distribution<float> returnDistX(0.95f, 1.05f);
    float returnPercentX = returnDistX(gen);
    int totalBackX = static_cast<int>(std::abs(totalMoveX) * returnPercentX);
    int totalBackY = std::abs(totalMoveY);

    constexpr int kBackTicks = 25;
    constexpr int kBackTickDelayUs = 2000;

    if (useABCurves) {
        dodgeRenderer_.BeginEvent(gen());
        int backMoveX = (totalMoveX > 0) ? -totalBackX : totalBackX;
        int backMoveY = -totalBackY;
        const float perTickDxF = static_cast<float>(backMoveX) / kBackTicks;
        const float perTickDyF = static_cast<float>(backMoveY) / kBackTicks;
        const int32_t perTickDxQ16 = abcurves::ABCurvesRenderer::ToQ16(perTickDxF);
        const int32_t perTickDyQ16 = abcurves::ABCurvesRenderer::ToQ16(perTickDyF);

        for (int i = 0; i < kBackTicks; ++i) {
            auto report = dodgeRenderer_.Step(perTickDxQ16, perTickDyQ16);
            if (report.dx != 0 || report.dy != 0) {
                Move({report.dx, report.dy});
            }
            std::this_thread::sleep_for(std::chrono::microseconds(kBackTickDelayUs));
        }
    } else {
        std::uniform_int_distribution<int> sleepDistBack(1, 5);
        std::uniform_real_distribution<float> varianceDist(0.5f, 2.0f);

        int minParts = std::max(1, static_cast<int>(returnPercentX * 20));
        int maxParts = std::max(minParts + 1, static_cast<int>(returnPercentX * 40));
        std::uniform_int_distribution<int> partsDistBack(minParts, maxParts);
        const int numParts = partsDistBack(gen);

        std::vector<int> backPartsX, backPartsY;
        int remX = totalBackX, remY = totalBackY;
        for (int i = 0; i < numParts - 1; ++i) {
            int bx = std::clamp(static_cast<int>(std::max(1, remX / (numParts - i)) * varianceDist(gen)), 1, remX);
            backPartsX.push_back(bx); remX -= bx;
            int by = std::clamp(static_cast<int>(std::max(1, remY / (numParts - i)) * varianceDist(gen)), 1, remY);
            backPartsY.push_back(by); remY -= by;
        }
        backPartsX.push_back(remX);
        backPartsY.push_back(remY);

        for (size_t i = 0; i < backPartsX.size(); ++i) {
            int mx = (totalMoveX > 0) ? -backPartsX[i] : backPartsX[i];
            int my = -backPartsY[i];
            Move({mx, my});
            std::this_thread::sleep_for(std::chrono::milliseconds(sleepDistBack(gen)));
        }
    }

    // Unlock mouse axes after flash dodge
    km_->LockMx(false);
    km_->LockMy(false);
    km_->Left(false);
    km_->Right(false);
    km_->LockButton("ml", false);
    km_->LockButton("mr", false);

    // Get latest detection version to skip all buffered detections during dodge
    auto [_, latestVersion] = detectionSlot_->GetDetectionData(0);
    lastDetectionVersion_ = latestVersion;  // Skip all detections during sleep

    lastFlashDodgeTime_ = now;
    ResetFlash();
    return true;
}

std::optional<MovePoint> LogicManager::CalculateCoordinates(cv::Point2f target, const config::Base& aimBase, int recoilOffset) {
    const auto flickMode = GetFlickFusedMode();

    const int captureSize = frameConfig_.capture.size;

    const auto fov = static_cast<float>(Fov());
    const float cx = static_cast<float>(captureSize) / 2.0f;
    const float cy = static_cast<float>(captureSize) / 2.0f;

    const auto offsetX = static_cast<float>(aimBase.offset.x);
    const auto offsetY = static_cast<float>(aimBase.offset.y);

    const float dx = target.x - cx + offsetX;
    const float dy = target.y - cy + offsetY;

    if (IsFlickEnabled() && IsFlickKeyDown() && !keyWatcher_->IsMoving()) {
        const bool isTrueSilentMode = flickMode == config::MagnetMode::TrueSilent;

        const bool isSilentWithSmallMovement = flickMode == config::MagnetMode::Silent && std::abs(dx) < 5.0f && std::abs(dy) < 5.0f;

        if (isTrueSilentMode || isSilentWithSmallMovement) { return MovePoint{std::lround(dx), std::lround(dy), true}; }
    }

    // Adaptive deadzone: expand when actively tracking a close target
    {
        const float deadzoneRadius = (aimEventActive_ && (dx * dx + dy * dy) < 15.0f * 15.0f) ? 5.0f : 2.0f;
        if (std::abs(dx) <= deadzoneRadius && std::abs(dy) <= deadzoneRadius) {
            // Decay accumulators instead of keeping them (reduces drift)
            accX_ *= 0.5f;
            accY_ *= 0.5f;
            return MovePoint{0, 0};  // No movement in deadzone
        }
    }

    auto now = std::chrono::steady_clock::now();

    /* ---------- Fast Non-Shaky Movement with Adaptive Damping ---------- */
    const float distSq = dx * dx + dy * dy;
    const float distance = std::sqrt(distSq);
    const float maxDistance = fov / 2.0f;
    const float weight = std::clamp(distance / maxDistance, 0.1f, 1.0f);

    // Disable move in case of no smoothing
    if (aimBase.smooth.x.min == -1 && aimBase.smooth.x.max == -1 && aimBase.smooth.y.min == -1 && aimBase.smooth.y.max == -1) {
        return MovePoint{0, 0};
    }

    // Calculate base smooth values
    const float predSmoothX = aimBase.smooth.x.min + (aimBase.smooth.x.max - aimBase.smooth.x.min) * weight;
    const float predSmoothY = aimBase.smooth.y.min + (aimBase.smooth.y.max - aimBase.smooth.y.min) * weight;

    float smoothX = predSmoothX;
    float smoothY = predSmoothY + (recoilOffset > 0 ? 5.5f : 0.0f);

    // Exponential smoothing near target: increase smoothing when very close
    if (distance < 10.0f) {
        const float t = 1.0f - distance / 10.0f;
        const float proximityFactor = 1.0f + 3.0f * t * t;
        smoothX *= proximityFactor;
        smoothY *= proximityFactor;
    }

    // Smooth below 1 (0 is selectable for flick) means no smoothing; also guards the divisions below
    smoothX = std::max(smoothX, 1.0f);
    smoothY = std::max(smoothY, 1.0f);

    /* ---------- AB Curves Trajectory Shaping ---------- */
    // Apply perpendicular curve bias for more natural approach paths
    float shapedDx = dx;
    float shapedDy = dy;
    if (aimEventActive_ && distance > 8.0f) {
        const float perpX = -dy / distance;
        const float perpY = dx / distance;
        const float engageMaxDist = std::max(distance, 50.0f);
        const float progress = 1.0f - (distance / engageMaxDist);
        shapedDx += perpX * curveBias_ * (1.0f - progress);
        shapedDy += perpY * curveBias_ * (1.0f - progress);
    }

    // Overshoot at start of engagement (first 5 ticks)
    if (engagementTicks_ < 5) {
        const float overshootFactor = std::lerp(1.25f, 1.0f, static_cast<float>(engagementTicks_) / 5.0f);
        shapedDx *= overshootFactor;
        shapedDy *= overshootFactor;
        engagementTicks_++;
    }

    /* ---------- Subpixel Accumulator (Shake-Free) ---------- */

    // Reset accumulators if inactive for too long (prevents drift)
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastAccResetTime_).count() > 1000) { accX_ = accY_ = 0.0f; }
    lastAccResetTime_ = now;

    // Use shaped dx/dy for accumulator input
    float accDeltaX = shapedDx;
    float accDeltaY = shapedDy;

    // Velocity dampening when very close to target
    if (distance < 8.0f) {
        const float dampFactor = std::max(0.3f, distance / 8.0f);
        accDeltaX *= dampFactor;
        accDeltaY *= dampFactor;
    }

    // Clamp before smooth for accumulator (keeps distance/weight/booster calculations accurate)
    if (!recoilOffset) {
        accX_ += std::clamp(accDeltaX, -40.0f, 40.0f) / smoothX;
        accY_ += std::clamp(accDeltaY, -40.0f, 40.0f) / smoothY;
    } else {
        accX_ += accDeltaX / smoothX;
        accY_ += accDeltaY / smoothY;
    }

    // Smoothing noise: add gaussian noise when far from target for anti-ban
    if (distance > 10.0f) {
        std::normal_distribution<float> noiseDist(0.0f, 0.3f);
        accX_ += noiseDist(aimRng_);
        accY_ += noiseDist(aimRng_);
    }

    short moveX = 0, moveY = 0;

    // Hysteresis threshold to suppress micro-jitter
    // Increase threshold when tracking close target to reduce micro-corrections
    const float moveThreshold = (aimEventActive_ && distance < 10.0f) ? 1.2f : 0.75f;

    if (std::abs(accX_) >= moveThreshold || std::abs(accY_) >= moveThreshold) {
        moveX = static_cast<short>(std::round(accX_));
        moveY = static_cast<short>(std::round(accY_));
        accX_ -= moveX;
        accY_ -= moveY;
    }

    // Check if left mouse is down and recoil is disabled
    const config::Recoil recoilConfig = GetSelectedProfile().recoil;
    if (IsFlickEnabled() && IsFlickKeyDown() && !recoilConfig.enabled) {
        bool allowMoveDown = false;
        if (IsAimKeyDown()) { allowMoveDown = IsLeftDown(); }

        if (IsFlickKeyDown()) { allowMoveDown = (flickMode != config::MagnetMode::AssaultRifle); }

        if (allowMoveDown && dy < 0) {
            moveY = 0;
            accY_ = 0.0f;  // Also reset Y accumulator to prevent drift
        }
    }

    if (std::abs(moveX) > 0 && aimBase.smooth.booster.enabled) {
        const auto booster = aimBase.smooth.booster;

        const float shortFactor = booster.short_range;
        const float mediumFactor = booster.medium;
        const float longFactor = booster.long_range;

        // Continuous interpolation between factors (anchors at 4px / 10px / 16px)
        // avoids the discontinuous jumps of hard 7px / 13px thresholds.
        const float absDx = std::abs(dx);
        float factor;
        if (absDx <= 4.0f) {
            factor = shortFactor;
        } else if (absDx <= 10.0f) {
            factor = std::lerp(shortFactor, mediumFactor, (absDx - 4.0f) / 6.0f);
        } else if (absDx <= 16.0f) {
            factor = std::lerp(mediumFactor, longFactor, (absDx - 10.0f) / 6.0f);
        } else {
            factor = longFactor;
        }
        moveX = static_cast<short>(std::round(moveX * factor));
    }

    return MovePoint{moveX, moveY};
}

bool LogicManager::isTrackingAbility(std::vector<const Detection*> abilityDetections) {
    const int captureSize = frameConfig_.capture.size;
    const float cx = captureSize / 2.0f;
    const float cy = captureSize / 2.0f;

    for (const auto* detection : abilityDetections) {
        bool inBox = (cx >= detection->bbox.x && cx <= (detection->bbox.x + detection->bbox.width) && cy >= detection->bbox.y &&
                      cy <= (detection->bbox.y + detection->bbox.height));
        if (inBox) { return true; }
    }

    return false;
}

bool LogicManager::IsTargetCenteredForTrigger() {
    // Check if we have cached data
    if (lastDetectionVersion_ == 0) {
        // No cached data
        return false;
    }

    const int captureSize = frameConfig_.capture.size;
    const config::DetectionMode detectionMode = frameConfig_.mode.type;

    const float cx = captureSize / 2.0f;
    const float cy = captureSize / 2.0f;

    if (detectionMode == config::DetectionMode::PixelSeek) {
        // For pixel seek: check if any mask pixels are within 3 pixels of center
        if (cachedMask_.empty()) return false;

        const uint8_t* maskData = cachedMask_.ptr<uint8_t>();
        const int step = cachedMask_.step[0];
        const int radius = 3;  // Check within 3 pixels

        // Check a 7x7 area around center
        int startY = std::max(0, static_cast<int>(cy) - radius);
        int endY = std::min(captureSize, static_cast<int>(cy) + radius + 1);
        int startX = std::max(0, static_cast<int>(cx) - radius);
        int endX = std::min(captureSize, static_cast<int>(cx) + radius + 1);

        for (int y = startY; y < endY; ++y) {
            const uint8_t* row = maskData + y * step;
            for (int x = startX; x < endX; ++x) {
                if (row[x] > 0) {
                    // Found a mask pixel within 3 pixels of center
                    return true;
                }
            }
        }
        return false;
    } else {
        // For object detection: check if crosshair is inside detection boxes
        if (cachedDetections_.empty()) return false;

        const config::MagnetZone zoneSelect = GetSelectedProfile().flick.zone;

        // Collect head, body, and ability detections separately
        std::vector<const Detection*> headDetections;
        std::vector<const Detection*> bodyDetections;
        std::vector<const Detection*> abilityDetections;

        for (const auto& detection : cachedDetections_) {
            if (detection.confidence < minConfidence()) continue;

            bool isHeadClass = std::find(headClassIds_.begin(), headClassIds_.end(), detection.class_id) != headClassIds_.end();
            bool isBodyClass = std::find(bodyClassIds_.begin(), bodyClassIds_.end(), detection.class_id) != bodyClassIds_.end();
            bool isAbilityClass = std::find(abilityClassIds_.begin(), abilityClassIds_.end(), detection.class_id) != abilityClassIds_.end();

            if (isHeadClass) {
                headDetections.push_back(&detection);
            } else if (isBodyClass) {
                bodyDetections.push_back(&detection);
            } else if (isAbilityClass) {
                abilityDetections.push_back(&detection);
            }
        }

        // Helper lambda: Check if crosshair is inside a head detection
        auto checkHeadBox = [&](const Detection* detection) -> bool {
            if (detection->bbox.width > 10 || detection->bbox.height > 10) {
                // Large heads: avoid edges with 10% margin
                float leftMargin = detection->bbox.width * 0.1f;
                float topMargin = detection->bbox.height * 0.1f;
                float innerLeft = detection->bbox.x + leftMargin;
                float innerRight = detection->bbox.x + detection->bbox.width - leftMargin;
                float innerTop = detection->bbox.y + topMargin;
                float innerBottom = detection->bbox.y + detection->bbox.height - topMargin;
                return (cx >= innerLeft && cx <= innerRight && cy >= innerTop && cy <= innerBottom);
            } else if (detection->bbox.width > 7 || detection->bbox.height > 7) {
                // Medium heads: avoid bbox edges
                return (cx > detection->bbox.x && cx < (detection->bbox.x + detection->bbox.width) && cy > detection->bbox.y &&
                        cy < (detection->bbox.y + detection->bbox.height));
            } else {
                // Small heads: check if within 1 pixel of center
                float headCenterX = detection->bbox.x + detection->bbox.width * 0.5f;
                float headCenterY = detection->bbox.y + detection->bbox.height * 0.5f;
                return (std::abs(cx - headCenterX) <= 1.0f && std::abs(cy - headCenterY) <= 1.0f);
            }
        };

        // Helper lambda: Check if crosshair is in body box (avoiding head Y-range)
        auto checkBodyBox = [&](const std::vector<const Detection*>& bodies, const std::vector<const Detection*>& heads) -> bool {
            for (const auto* bodyDetection : bodies) {
                // Check if crosshair is in this body's box
                bool inBox = (cx >= bodyDetection->bbox.x && cx <= (bodyDetection->bbox.x + bodyDetection->bbox.width) &&
                              cy >= bodyDetection->bbox.y && cy <= (bodyDetection->bbox.y + bodyDetection->bbox.height));

                if (!inBox) continue;

                // Check if crosshair Y overlaps with a head that's associated with THIS body (X overlap)
                bool overlapsWithAssociatedHead = false;
                for (const auto* headDetection : heads) {
                    // Check if head overlaps with this body in X direction
                    bool xOverlap = !(headDetection->bbox.x + headDetection->bbox.width < bodyDetection->bbox.x ||
                                      headDetection->bbox.x > bodyDetection->bbox.x + bodyDetection->bbox.width);

                    // Check if crosshair Y is in this head's Y range
                    bool yInHead = (cy >= headDetection->bbox.y && cy <= (headDetection->bbox.y + headDetection->bbox.height));

                    if (xOverlap && yInHead) {
                        overlapsWithAssociatedHead = true;
                        break;
                    }
                }

                // Skip this body only if crosshair is in an associated head's Y range
                if (overlapsWithAssociatedHead) { continue; }

                // Crosshair is in body and not in associated head Y range
                return true;
            }
            return false;
        };

        // Helper lambda: Check if crosshair is in top-center area of body (virtual head)
        auto checkBodyHeadArea = [&](const std::vector<const Detection*>& bodies, bool requireNoHeads) -> bool {
            if (bodies.empty()) return false;
            if (requireNoHeads && !headDetections.empty()) return false;

            for (const auto* bodyDetection : bodies) {
                float bodyLeft = bodyDetection->bbox.x;
                float bodyTop = bodyDetection->bbox.y;
                float bodyWidth = bodyDetection->bbox.width;
                float bodyHeight = bodyDetection->bbox.height;

                bool inBody = (cx >= bodyLeft && cx <= (bodyLeft + bodyWidth) && cy >= bodyTop && cy <= (bodyTop + bodyHeight));

                if (!inBody) continue;

                // Check top-center area (center 60% width, top 25% height)
                float centerXMin = bodyLeft + bodyWidth * 0.2f;
                float centerXMax = bodyLeft + bodyWidth * 0.8f;
                float topYMin = bodyTop;
                float topYMax = bodyTop + bodyHeight * 0.25f;

                bool inTopCenter = (cx >= centerXMin && cx <= centerXMax && cy >= topYMin && cy <= topYMax);

                if (inTopCenter) return true;
            }
            return false;
        };

        // Zone Head: Head only
        if (zoneSelect == config::MagnetZone::Head) {
            bool foundHead = false;

            // Check actual head detections
            for (const auto* detection : headDetections) {
                if (checkHeadBox(detection)) {
                    foundHead = true;
                    break;
                }
            }

            // Fallback: check virtual head area in bodies
            if (!foundHead) { foundHead = checkBodyHeadArea(bodyDetections, false); }

            if (!foundHead) { return isTrackingAbility(abilityDetections); }

            return true;
        } else if (zoneSelect == config::MagnetZone::Body) {
            // Check body boxes (avoiding head Y-range)
            bool foundBody = checkBodyBox(bodyDetections, headDetections);

            // Fallback: check virtual head area ONLY if no real heads exist
            if (!foundBody) { foundBody = checkBodyHeadArea(bodyDetections, true); }

            if (!foundBody) { return isTrackingAbility(abilityDetections); }

            return true;
        } else if (zoneSelect == config::MagnetZone::Full) {
            bool foundTarget = false;

            // Check heads first using the lambda
            for (const auto* detection : headDetections) {
                if (checkHeadBox(detection)) {
                    foundTarget = true;
                    break;
                }
            }

            // Then check bodies (avoid head y-axis) using the lambda
            if (!foundTarget) { foundTarget = checkBodyBox(bodyDetections, headDetections); }

            // Fallback: check virtual head area (allow even if real heads exist, same as Head zone)
            if (!foundTarget) { foundTarget = checkBodyHeadArea(bodyDetections, false); }

            if (foundTarget) { return true; }
        }

        return isTrackingAbility(abilityDetections);
    }

    return false;
}

// ========== Recoil Management ==========

int LogicManager::CalculateRecoilOffset() {
    const config::Recoil recoilConfig = GetSelectedProfile().recoil;
    const std::vector<int32_t>& recoilPattern = recoilConfig.pattern;

    if (keyWatcher_->IsHandlerKeyDown() && GetSelectedProfile().recoil.enabled && IsLeftDown() && !recoilPattern.empty()) {
        const int duration = std::max(1, recoilConfig.duration);  // ms (guard: 0 from a hand-edited config would divide by zero)
        const int factor = recoilConfig.factor;      // %
        const int delay = recoilConfig.delay;        // ms

        const auto now = std::chrono::steady_clock::now();

        // Mark recoil as active and reset pattern timer if starting fresh
        if (!recoil_active_) {
            recoil_active_ = true;
            recoil_start_time_ = now;
        } else if (recoil_start_time_ == std::chrono::steady_clock::time_point()) {
            // Pattern was reset (target swap), restart from beginning
            recoil_start_time_ = now;
        }

        // Calculate elapsed time since left button was pressed
        int elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - recoil_start_time_).count();
        int elapsedSinceLeftDown = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastLeftDownTime_).count();

        if (elapsed >= delay && (elapsedSinceLeftDown >= delay || IsFlickKeyDown())) {
            const float t = static_cast<float>(elapsed - delay) / duration;
            const size_t n = recoilPattern.size();
            const int idx = std::min(static_cast<int>(t), static_cast<int>(n - 1));

            const float baseOffset = static_cast<float>(recoilPattern[idx]);
            const float recoilOffset = baseOffset * (static_cast<float>(factor) / 100.0f);

            // Update last recoil time when we're actively applying recoil
            lastRecoilTime_ = std::chrono::steady_clock::now();

            return static_cast<int>(recoilOffset);
        }
    }

    return 0;
}

void LogicManager::ResetRecoil(bool force) {
    if (force) {
        recoil_active_ = false;
        recoil_start_time_ = std::chrono::steady_clock::time_point();
        return;
    }

    // Automatic reset: only reset if 300ms+ has passed since last recoil shot
    auto now = std::chrono::steady_clock::now();
    auto timeSinceRecoil = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastRecoilTime_).count();

    if (timeSinceRecoil < GetSelectedProfile().recoil.delay + 50) {
        return;  // Don't reset if within delay period
    }

    // Add randomization: +/- 10ms to NO_RECOIL_RESET_MS, with minimum of 200ms
    static std::random_device rd3;
    static std::mt19937 gen3(rd3());
    static std::uniform_int_distribution<int> dist3(-5, 10);
    int randomizedRecoilReset = std::max(200, std::min(NO_RECOIL_RESET_MS, static_cast<int>(timeSinceRecoil / 2)) + dist3(gen3));

    if (timeSinceRecoil >= randomizedRecoilReset && recoil_active_) {
        recoil_active_ = false;
        recoil_start_time_ = std::chrono::steady_clock::time_point();
    }
}

// ========== Utility Methods ==========
bool LogicManager::IsDisabledMouseMove() const {
    config::MagnetMode flickMode = GetFlickFusedMode();

    return flickManager_.IsFlickSleeping() || (flickMode == config::MagnetMode::Rifle && flickManager_.IsFlickFiring());
}

void LogicManager::Move(MovePoint point) {
    auto now = std::chrono::steady_clock::now();

    if (point.x == 0 && point.y == 0) { return; }

    if (IsDisabledMouseMove()) { return; }

    // if (point.x != 0) {
    //     auto cutoff = now - std::chrono::milliseconds(50);
    //     bool hasOpposite = false;
    //
    //     {
    //         std::lock_guard<std::mutex> lock(axisHistoryMutex_);
    //         for (auto it = axisHistory_.rbegin(); it != axisHistory_.rend(); ++it) {
    //             if (it->time < cutoff) break;
    //             if ((point.x > 0 && it->x < 0) || (point.x < 0 && it->x > 0)) {
    //                 hasOpposite = true;
    //                 break;
    //             }
    //         }
    //     }
    //
    //     int leftSum = 0;
    //     int rightSum = 0;
    //     {
    //         auto cutoff = now - std::chrono::milliseconds(50);
    //
    //         {
    //             std::lock_guard<std::mutex> lock(axisHistoryMutex_);
    //             for (auto it = axisHistory_.rbegin(); it != axisHistory_.rend(); ++it) {
    //                 if (it->time < cutoff) break;
    //                 if (it->x < 0) {
    //                     leftSum += std::abs(it->x);
    //                 } else if (it->x > 0) {
    //                     rightSum += it->x;
    //                 }
    //             }
    //         }
    //     }
    //     int oppositeSum = (point.x > 0) ? leftSum : rightSum;
    //
    //     if (!lockPhysicalTime_ && hasOpposite && std::abs(oppositeSum) >= 4) {
    //         lockPhysicalTime_ = now + std::chrono::milliseconds(100);
    //         km_->LockMx(true);
    //         km_->LockMy(true);
    //         return;
    //     }
    // }

    // Kmbox::AxisState moveEvent;
    // moveEvent.time = now;
    // moveEvent.x = point.x;
    // moveEvent.y = point.y;
    // moveEvent.scroll = 0;
    // {
    //     std::lock_guard<std::mutex> lock(axisHistoryMutex_);
    //     axisHistory_.push_back(moveEvent);
    // }

    km_->Move({point.x, point.y});
}

int LogicManager::Fov() const {
    config::Base baseConfig = IsFlickKeyDown() ? GetSelectedProfile().flick.base : GetSelectedProfile().aim.base;

    if (keyWatcher_->IsDynamicFovKeyDown(baseConfig)) { return baseConfig.fov.dynamic.size; }

    return baseConfig.fov.size;
}

bool LogicManager::IsV4l() const {
    const config::ModelName modelName = frameConfig_.mode.model.name;
    const config::DetectionMode detectionMode = frameConfig_.mode.type;

    bool isV4lModel = modelName == config::ModelName::V || modelName == config::ModelName::V_2 || modelName == config::ModelName::V_3;
    bool isV4lColor = detectionMode == config::DetectionMode::PixelSeek;

    return isV4lModel || isV4lColor;
}

bool LogicManager::IsLeftDown() const {
    if (keyWatcher_->IsShotKeyDown()) { return true; }

    if (IsFlickKeyDown() && flickManager_.IsFlickActive()) { return flickManager_.IsFlickFiring(); }

    return false;
}
