#include "CaptureInterface.h"
#include <cstring>

namespace capture {

// SyncCaptureSourceBase implementation
CaptureSourceBase::CaptureSourceBase(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot)
    : logger_(logger), frameSlot_(frameSlot) {}

CaptureSourceBase::~CaptureSourceBase() {
    Stop();
}

void CaptureSourceBase::Start() {
    if (running_) return;

    startTime_ = std::chrono::steady_clock::now();

    running_ = true;
    captureThread_ = std::thread(&CaptureSourceBase::CaptureLoop, this);
}

void CaptureSourceBase::Stop() {
    if (!running_) return;

    running_ = false;
    // Don't block on capture thread - let it finish naturally
    if (captureThread_.joinable()) {
        captureThread_.join();
    }

    Disconnect();
}

bool CaptureSourceBase::IsRunning() const {
    return running_;
}

const CaptureMetrics& CaptureSourceBase::GetMetrics() const {
    return metrics_;
}

std::shared_ptr<FrameSlot> CaptureSourceBase::GetFrameSlot() const {
    return frameSlot_;
}

void CaptureSourceBase::CaptureLoop() {
    // Immediate first connection attempt
    bool initialConnection = true;
    auto lastReconnectAttempt = std::chrono::steady_clock::now();

    // Adaptive reconnect intervals
    auto reconnectInterval = std::chrono::milliseconds(1000); // Start with 1 second
    const auto maxReconnectInterval = std::chrono::milliseconds(5000);

    while (running_) {
        if (!IsConnected()) {
            auto now = std::chrono::steady_clock::now();

            // Allow immediate first attempt or respect interval for retries
            if (initialConnection || (now - lastReconnectAttempt >= reconnectInterval)) {
                logger_.debug("Attempting connection to: {}", GetSourceName());

                if (Connect()) {
                    metrics_.reconnects++;
                    metrics_.isConnected = true;
                    logger_.info("Connected to: {}", GetSourceName());
                    reconnectInterval = std::chrono::milliseconds(1000); // Reset on success
                } else {
                    // Exponential backoff for failed reconnects
                    if (!initialConnection) {
                        reconnectInterval = std::min(reconnectInterval * 2, maxReconnectInterval);
                        logger_.debug("Connection failed, next attempt in {}ms", reconnectInterval.count());
                    }
                }

                lastReconnectAttempt = now;
                initialConnection = false;
            }

            // Shorter sleep when not connected
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        // Reset retry interval when connected
        reconnectInterval = std::chrono::milliseconds(1000);

        // Zero-allocation frame capture
        if (ReceiveFrame()) {  // Decodes directly into reusable buffer
            metrics_.framesReceived++;

            // Update FrameSlot with the reusable Mat (zero allocation)
            frameSlot_->UpdateFrameMat(GetReusableMat());

            // Fast metrics - only atomic operations
            metrics_.RecordFrame();
        } else {
            metrics_.errors++;
            if (!IsConnected()) {
                metrics_.isConnected = false;
            }

            // No sleep - spin as fast as possible for minimum latency
            // The blocking av_read_frame() provides natural throttling
        }
    }

    metrics_.isConnected = false;
}

void CaptureSourceBase::AllocateFrameBuffer(int width, int height) {
    frameWidth_ = width;
    frameHeight_ = height;
    bufferSize_ = width * height * 3;  // RGB
    rgbBuffer_ = std::make_unique<uint8_t[]>(bufferSize_ + 32);  // +32 for alignment
    reusableMat_ = cv::Mat(height, width, CV_8UC3, rgbBuffer_.get());
}

std::pair<int, int> CaptureSourceBase::CalculateCenterCrop(int srcWidth, int srcHeight) const {
    int offsetX = cropOffsetX_;
    int offsetY = cropOffsetY_;

    // Auto-center if offsets are zero and source is larger
    if (offsetX == 0 && offsetY == 0) {
        if (srcWidth > frameWidth_) {
            offsetX = (srcWidth - frameWidth_) / 2;
        }
        if (srcHeight > frameHeight_) {
            offsetY = (srcHeight - frameHeight_) / 2;
        }
    }

    return {offsetX, offsetY};
}

void CaptureSourceBase::CropRgbToBuffer(const uint8_t* src, int srcWidth, int srcHeight,
                                        int srcChannels, int offsetX, int offsetY) {
    const int dstBytesPerRow = frameWidth_ * 3;
    const int srcBytesPerPixel = srcChannels;
    const int srcStride = srcWidth * srcBytesPerPixel;

    uint8_t* dst = rgbBuffer_.get();

    if (srcChannels == 3) {
        // RGB source: direct memcpy per row
        for (int y = 0; y < frameHeight_; ++y) {
            const uint8_t* srcRow = src + (offsetY + y) * srcStride + offsetX * 3;
            std::memcpy(dst + y * dstBytesPerRow, srcRow, dstBytesPerRow);
        }
    } else {
        // RGBA/BGRA source: need to strip alpha channel
        for (int y = 0; y < frameHeight_; ++y) {
            const uint8_t* srcRow = src + (offsetY + y) * srcStride + offsetX * srcChannels;
            uint8_t* dstRow = dst + y * dstBytesPerRow;
            for (int x = 0; x < frameWidth_; ++x) {
                dstRow[x * 3 + 0] = srcRow[x * srcChannels + 0];
                dstRow[x * 3 + 1] = srcRow[x * srcChannels + 1];
                dstRow[x * 3 + 2] = srcRow[x * srcChannels + 2];
            }
        }
    }
}

void CaptureSourceBase::EnsureTempBuffer(size_t requiredSize) {
    if (tempCropBufferSize_ < requiredSize) {
        tempCropBuffer_ = std::make_unique<uint8_t[]>(requiredSize + 32);
        tempCropBufferSize_ = requiredSize;
    }
}

} // namespace capture
