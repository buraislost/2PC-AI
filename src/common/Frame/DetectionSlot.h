#pragma once

#include "ObjectDetection/Detection.h"

#include <atomic>
#include <memory>
#include <optional>
#include <mutex>
#include <condition_variable>
#include <chrono>

struct DetectionData
{
    std::vector<Detection> detections;
    std::optional<cv::Mat> mask;
    std::optional<cv::Mat> frame;
    mutable std::atomic<bool> is_empty_cached_{false};
    mutable std::atomic<bool> cache_valid_{false};

    void Clear() {
        detections.clear();
        mask.reset();
        frame.reset();
        InvalidateCache();
    }

    bool IsEmpty() const {
        // Check cache first
        if (cache_valid_.load(std::memory_order_acquire)) {
            return is_empty_cached_.load(std::memory_order_relaxed);
        }

        // Compute and cache result
        bool empty = detections.empty() && !mask.has_value();
        is_empty_cached_.store(empty, std::memory_order_relaxed);
        cache_valid_.store(true, std::memory_order_release);
        return empty;
    }

private:
    void InvalidateCache() {
        cache_valid_.store(false, std::memory_order_release);
    }
};

class DetectionSlot {
public:
    DetectionSlot() = default;
    ~DetectionSlot() {
        // Signal shutdown and wake up all waiting threads
        shutdown_.store(true, std::memory_order_release);
        detection_cv_.notify_all();
    }

    // Store detections with optional frame
    void StoreDetections(std::vector<Detection>&& detections, std::optional<cv::Mat>&& frame = std::nullopt) {
        auto data = std::make_shared<DetectionData>();
        data->detections = std::move(detections);
        data->frame = std::move(frame);
        // data->mask remains nullopt

        data_.store(data, std::memory_order_release);
        data_version_.fetch_add(1, std::memory_order_release);

        // Notify waiting threads
        detection_cv_.notify_all();
    }

    // Store only mask
    void StoreMask(cv::Mat&& mask) {
        auto data = std::make_shared<DetectionData>();
        data->mask = std::move(mask);
        // data->detections remains empty

        data_.store(data, std::memory_order_release);
        data_version_.fetch_add(1, std::memory_order_release);

        // Notify waiting threads
        detection_cv_.notify_all();
    }

    // Store both detections and mask
    void StoreDetectionData(std::vector<Detection>&& detections, std::optional<cv::Mat>&& mask) {
        auto data = std::make_shared<DetectionData>();
        data->detections = std::move(detections);
        data->mask = std::move(mask);

        data_.store(data, std::memory_order_release);
        data_version_.fetch_add(1, std::memory_order_release);

        // Notify waiting threads
        detection_cv_.notify_all();
    }

    std::pair<std::shared_ptr<DetectionData>, uint64_t> GetDetectionData(uint64_t lastVersion) const {
        // Load version first, then data - ensures data matches or is newer than version
        auto current_version = data_version_.load(std::memory_order_acquire);
        auto current_data = data_.load(std::memory_order_acquire);

        // Cache-optimized IsEmpty() check on consumer side
        if (lastVersion < current_version && current_data && !current_data->IsEmpty()) {
            return {current_data, current_version};
        }
        return {nullptr, current_version};
    }

    // Blocking wait for new detection data (returns immediately if new data available)
    // Returns: {detectionData, version}
    std::pair<std::shared_ptr<DetectionData>, uint64_t> GetDetectionDataWait(uint64_t lastVersion) const {
        // Fast path: check if new data is already available WITHOUT locking
        auto current_version = data_version_.load(std::memory_order_acquire);
        if (lastVersion < current_version) {
            auto current_data = data_.load(std::memory_order_acquire);
            if (current_data && !current_data->IsEmpty()) {
                return {current_data, current_version};
            }
        }

        // Slow path: need to wait for new data
        std::unique_lock<std::mutex> lock(cv_mutex_);

        // Wait until we have a new detection data version OR shutdown is requested
        detection_cv_.wait(lock, [this, lastVersion]() {
            if (shutdown_.load(std::memory_order_relaxed)) {
                return true;
            }
            return lastVersion < data_version_.load(std::memory_order_relaxed);
        });

        // Check shutdown
        if (shutdown_.load(std::memory_order_acquire)) {
            return {nullptr, data_version_.load(std::memory_order_acquire)};
        }

        // Wait succeeded - return detection data
        auto current_data = data_.load(std::memory_order_acquire);
        return {current_data, data_version_.load(std::memory_order_acquire)};
    }

private:
    std::atomic<std::shared_ptr<DetectionData>> data_{nullptr};
    std::atomic<uint64_t> data_version_{0};

    // Condition variable for blocking waits
    mutable std::condition_variable detection_cv_;
    mutable std::mutex cv_mutex_;
    mutable std::atomic<bool> shutdown_{false};
};