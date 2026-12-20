#pragma once
#include <memory>
#include <atomic>
#include <deque>
#include <thread>
#include <chrono>
#include <mutex>
#include <utility>
#include "Config/ConfigTypes.h"
#include <spdlog/spdlog.h>
#include <opencv2/core.hpp>

#include "Frame/Frame.h"
#include "Frame/FrameSlot.h"

namespace capture {

// Enhanced metrics for all capture sources
// Add to your metrics structure
struct CaptureMetrics {
    std::atomic<uint64_t> framesReceived{0};
    std::atomic<uint64_t> framesProcessed{0};
    std::atomic<uint64_t> framesDropped{0};
    std::atomic<uint64_t> errors{0};
    std::atomic<uint64_t> reconnects{0};
    std::atomic<bool> isConnected{false};

    // Rolling window for automatic FPS calculation
    mutable std::deque<std::chrono::steady_clock::time_point> frameTimes;
    mutable std::mutex frameTimesMutex;

    // Recent decode time
    std::atomic<double> lastDecodeTime{0.0};

    // Bytes tracking
    std::atomic<uint64_t> bytesReceived{0};

    void RecordFrame() {
        auto now = std::chrono::steady_clock::now();

        {
            std::lock_guard<std::mutex> lock(frameTimesMutex);
            frameTimes.push_back(now);

            // Keep only last 2 seconds of frames
            auto cutoff = now - std::chrono::seconds(2);
            while (!frameTimes.empty() && frameTimes.front() < cutoff) {
                frameTimes.pop_front();
            }
        }

        framesProcessed++;
    }

    // Automatically calculates current FPS from recent frames
    double GetCurrentFPS() const {
        std::lock_guard<std::mutex> lock(frameTimesMutex);

        if (frameTimes.size() < 2) return 0.0;

        auto now = std::chrono::steady_clock::now();
        auto oneSecondAgo = now - std::chrono::seconds(1);

        // Count frames in last second
        int framesInLastSecond = 0;
        for (const auto& frameTime : frameTimes) {
            if (frameTime >= oneSecondAgo) {
                framesInLastSecond++;
            }
        }

        return static_cast<double>(framesInLastSecond);
    }

    double GetAverageDecodeMs() const {
        return lastDecodeTime.load();
    }

    double GetDropRate() const {
        uint64_t received = framesReceived.load();
        uint64_t dropped = framesDropped.load();
        if (received == 0) return 0.0;
        return (static_cast<double>(dropped) / received) * 100.0;
    }
};

// Main capture source interface
class ICaptureSource {
public:
    virtual ~ICaptureSource() = default;
    virtual bool Initialize(const config::RemoteConfig& config) = 0;
    virtual void Start() = 0;
    virtual void Stop() = 0;
    virtual bool IsRunning() const = 0;
    virtual std::string GetSourceName() const = 0;
    virtual const CaptureMetrics& GetMetrics() const = 0;
    virtual std::shared_ptr<FrameSlot> GetFrameSlot() const = 0;
};

// Base class for synchronous capture sources (DXGI, NDI)
// Uses single-threaded capture loop with blocking receive calls
class CaptureSourceBase : public ICaptureSource {
public:
    CaptureSourceBase(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot);
    virtual ~CaptureSourceBase();

    void Start() override;
    void Stop() override;
    bool IsRunning() const override;
    const CaptureMetrics& GetMetrics() const override;
    std::shared_ptr<FrameSlot> GetFrameSlot() const override;

protected:
    virtual bool Connect() = 0;
    virtual void Disconnect() = 0;
    virtual bool IsConnected() const = 0;
    virtual bool ReceiveFrame() = 0;  // Zero-allocation: decode directly to reusable buffer

    // Get the reusable Mat that sources decode into (for preview/ObjectDetection)
    virtual const cv::Mat& GetReusableMat() const { return reusableMat_; }

    virtual size_t EstimateFrameBytes() const {
        return bufferSize_ > 0 ? bufferSize_ : config_.capture.size * config_.capture.size * 3;
    }

    void CaptureLoop();

    // ===== Common buffer management (shared by all sources) =====

    // Allocate RGB frame buffer and create reusable Mat wrapper
    void AllocateFrameBuffer(int width, int height);

    // Calculate center crop offset for source larger than target
    std::pair<int, int> CalculateCenterCrop(int srcWidth, int srcHeight) const;

    // Crop RGB data from source to rgbBuffer_ (handles stride)
    // srcChannels: 3 for RGB, 4 for RGBA/BGRA
    void CropRgbToBuffer(const uint8_t* src, int srcWidth, int srcHeight,
                         int srcChannels, int offsetX, int offsetY);

    // Ensure temp buffer is large enough for given size
    void EnsureTempBuffer(size_t requiredSize);

protected:
    spdlog::logger& logger_;
    std::shared_ptr<FrameSlot> frameSlot_;
    CaptureMetrics metrics_;
    config::RemoteConfig config_;

    std::atomic<bool> running_{false};
    std::thread captureThread_;
    std::chrono::steady_clock::time_point startTime_;

    // ===== Common frame buffer (previously duplicated in each source) =====
    std::unique_ptr<uint8_t[]> rgbBuffer_;
    cv::Mat reusableMat_;
    size_t bufferSize_{0};
    int frameWidth_{0};
    int frameHeight_{0};

    // ===== Common crop settings =====
    int cropOffsetX_{0};
    int cropOffsetY_{0};
    std::unique_ptr<uint8_t[]> tempCropBuffer_;
    size_t tempCropBufferSize_{0};
};

// Factory for creating capture sources
class CaptureSourceFactory {
public:
    static std::unique_ptr<ICaptureSource> Create(
        config::CaptureMode mode,
        spdlog::logger& logger,
        std::shared_ptr<FrameSlot> frameSlot
    );
};

} // namespace capture
