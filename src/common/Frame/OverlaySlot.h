#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <mutex>
#include <condition_variable>
#include <opencv2/opencv.hpp>

struct Overlay
{
    std::optional<cv::Point> aimPoint;

    void Clear() {
        aimPoint.reset();
    }

    bool IsEmpty() const {
        return !aimPoint.has_value();
    }
};

class OverlaySlot {
public:
    OverlaySlot() = default;
    ~OverlaySlot() {
        // Signal shutdown and wake up all waiting threads
        shutdown_.store(true, std::memory_order_release);
        overlay_cv_.notify_all();
    }

    // Store aim point
    void StoreAimPoint(std::optional<cv::Point>&& aimPoint) {
        auto overlay = std::make_shared<Overlay>();
        overlay->aimPoint = std::move(aimPoint);

        overlay_.store(overlay, std::memory_order_release);
        overlay_version_.fetch_add(1, std::memory_order_release);

        // Notify waiting threads
        overlay_cv_.notify_all();
    }

    std::pair<std::shared_ptr<Overlay>, uint64_t> GetOverlay(uint64_t lastVersion) const {
        auto current_overlay = overlay_.load(std::memory_order_acquire);
        auto current_version = overlay_version_.load(std::memory_order_acquire);

        // Return overlay if version is newer
        if (lastVersion < current_version && current_overlay && !current_overlay->IsEmpty()) {
            return {current_overlay, current_version};
        }
        return {nullptr, current_version};
    }

    // Blocking wait for new overlay (returns immediately if new data available)
    std::pair<std::shared_ptr<Overlay>, uint64_t> GetOverlayWait(uint64_t lastVersion) const {
        // Fast path: check if new data is already available WITHOUT locking
        auto current_version = overlay_version_.load(std::memory_order_acquire);
        if (lastVersion < current_version) {
            auto current_overlay = overlay_.load(std::memory_order_acquire);
            if (current_overlay && !current_overlay->IsEmpty()) {
                return {current_overlay, current_version};
            }
        }

        // Slow path: need to wait for new data
        std::unique_lock<std::mutex> lock(cv_mutex_);

        // Wait until we have a new overlay version OR shutdown is requested
        overlay_cv_.wait(lock, [this, lastVersion]() {
            if (shutdown_.load(std::memory_order_relaxed)) {
                return true;
            }
            return lastVersion < overlay_version_.load(std::memory_order_relaxed);
        });

        // Check shutdown
        if (shutdown_.load(std::memory_order_acquire)) {
            return {nullptr, overlay_version_.load(std::memory_order_acquire)};
        }

        // Wait succeeded - return overlay
        return {overlay_.load(std::memory_order_acquire),
                overlay_version_.load(std::memory_order_acquire)};
    }

private:
    std::atomic<std::shared_ptr<Overlay>> overlay_{nullptr};
    std::atomic<uint64_t> overlay_version_{0};

    // Condition variable for blocking waits
    mutable std::condition_variable overlay_cv_;
    mutable std::mutex cv_mutex_;
    mutable std::atomic<bool> shutdown_{false};
};
