#pragma once

#include "Frame/Frame.h"
#include "Frame/FrameSlot.h"
#include "Frame/DetectionSlot.h"
#include "ObjectDetection/Detection.h"
#include "ObjectDetection/ObjectDetectionManager.h"
#include "ObjectDetection/DetectionConfig.h"

#include <opencv2/opencv.hpp>
#include <spdlog/logger.h>
#include "Config/ConfigTypes.h"
#include <memory>
#include <optional>
#include <atomic>
#include <thread>
#include <vector>
#include <chrono>

namespace detection {

enum class DetectionMode {
    PixelSeek,
    ObjectDetection
};

// Color profile HSV ranges
struct ColorRange {
    int h_min, s_min, v_min;
    int h_max, s_max, v_max;

    cv::Scalar getLower() const { return cv::Scalar(h_min, s_min, v_min); }
    cv::Scalar getUpper() const { return cv::Scalar(h_max, s_max, v_max); }
};

struct DetectionMetrics {
    double averageLatencyMs = 0.0;
    bool isActive = false;
};

class DetectionEngine {
public:
    DetectionEngine(
        spdlog::logger& logger,
        std::shared_ptr<FrameSlot> frameSlot,
        std::shared_ptr<DetectionSlot> detectionSlot);
    ~DetectionEngine();

    // Initialize based on config (auto-switches between pixel seek and object detection)
    void Initialize(const config::RemoteConfig& config);

    // Start/Stop detection loop
    void Start();
    void Stop();
    bool IsRunning() const { return isRunning_.load(); }

    // Get current mode
    DetectionMode GetMode() const { return mode_; }

    // Get metrics
    const DetectionMetrics& GetMetrics() const { return metrics_; }

    // Predefined color ranges
    static constexpr ColorRange PURPLE_RANGE = {140, 60, 240, 160, 255, 255};
    static constexpr ColorRange RED_RANGE = {0, 50, 180, 10, 255, 255};
    static constexpr ColorRange YELLOW_RANGE = {20, 157, 252, 40, 255, 255};

private:
    // Main detection loop
    void DetectionLoop();

    // Detection methods
    void DetectPixel(const cv::Mat& frame);
    void DetectObject(const cv::Mat& frame);

    // Initialization methods
    void InitializePixelSeek(const config::RemoteConfig& config);
    void InitializeObjectDetection(const config::RemoteConfig& config);

    // Configuration helpers (from LogicManager)
    std::string GetModelName(config::ModelName modelName);
    std::string GetModelSuffix(config::Compute computeMode);
    ObjectDetection::InferenceProvider GetInferenceProvider(config::Backend backend);
    ObjectDetection::DeviceMode GetDeviceMode(config::Device device);
    void ConfigureDetectionSettings(ObjectDetection::DetectionConfig& config, const config::RemoteConfig& remoteConfig);

    // Metrics
    void UpdateMetrics(double detectionLatencyMs);

private:
    spdlog::logger& logger_;
    std::shared_ptr<FrameSlot> frameSlot_;
    std::shared_ptr<DetectionSlot> detectionSlot_;
    DetectionMode mode_;

    // Thread control
    std::atomic<bool> isRunning_;
    std::thread detectionThread_;
    uint64_t lastFrameVersion_;

    // Pixel Seek resources
    cv::Mat hsvFrame_;
    cv::Mat mask_;
    ColorRange colorRange_;

    // Object Detection resources
    std::unique_ptr<ObjectDetection::ObjectDetectionManager> objectDetectionManager_;

    // Metrics
    DetectionMetrics metrics_;
    std::vector<double> latencyTimes_;
    std::chrono::steady_clock::time_point lastMetricsUpdate_;
    static constexpr size_t MAX_LATENCY_SAMPLES = 30;
};

} // namespace detection