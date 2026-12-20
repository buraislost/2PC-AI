#include "FrameSlot.h"

FrameSlot::FrameSlot() {
    // Initialize with an empty frame
    frame_.store(std::make_shared<Frame>(), std::memory_order_release);
}

FrameSlot::~FrameSlot() {
    // Signal shutdown and wake up all waiting threads
    shutdown_.store(true, std::memory_order_release);
    frame_cv_.notify_all();
}

void FrameSlot::UpdateFrameMat(const cv::Mat& mat) {
    if (mat.empty()) {
        return;
    }

    // Create a new Frame object to avoid concurrent access issues
    // This ensures that readers using the old frame won't be affected
    // OpenCV Mat uses reference counting, so this is still efficient
    auto new_frame = std::make_shared<Frame>(mat);

    // Atomically swap the frame pointer
    frame_.store(new_frame, std::memory_order_release);
    frame_version_.fetch_add(1, std::memory_order_release);

    // Notify waiting threads
    frame_cv_.notify_all();
}

void FrameSlot::StoreFrame(std::shared_ptr<Frame> frame) {
    // Legacy interface - still allocates
    if (!frame || !frame->IsValid()) {
        return;
    }

    frame_.store(frame, std::memory_order_release);
    frame_version_.fetch_add(1, std::memory_order_release);

    // Notify waiting threads
    frame_cv_.notify_all();
}

void FrameSlot::UpdateFrameGPU(const GPUFrame& gpuFrame) {
    auto gpu = std::make_shared<GPUFrame>(gpuFrame);
    gpuFrame_.store(gpu, std::memory_order_release);
    frame_version_.fetch_add(1, std::memory_order_release);
    frame_cv_.notify_all();
}

FrameSlot::GPUFrame FrameSlot::GetGPUFrame() const {
    auto gpu = gpuFrame_.load(std::memory_order_acquire);
    if (gpu) {
        return *gpu;
    }
    return GPUFrame{};
}

std::pair<std::shared_ptr<Frame>, uint64_t> FrameSlot::GetFrame(uint64_t lastVersion) const {
    // Load version first, then frame - ensures frame matches or is newer than version
    auto current_version = frame_version_.load(std::memory_order_acquire);
    auto current_frame = frame_.load(std::memory_order_acquire);

    if (lastVersion < current_version && current_frame) {
        return {current_frame, current_version};
    }
    return {nullptr, current_version};
}

std::pair<std::shared_ptr<Frame>, uint64_t> FrameSlot::GetFrameWait(uint64_t lastVersion) const {
    // Fast path: check if new data is already available WITHOUT locking
    auto current_version = frame_version_.load(std::memory_order_acquire);
    if (lastVersion < current_version) {
        auto current_frame = frame_.load(std::memory_order_acquire);
        if (current_frame) {
            return {current_frame, current_version};
        }
    }

    // Slow path: need to wait for new data
    std::unique_lock<std::mutex> lock(cv_mutex_);

    // Wait until we have a new frame version OR shutdown is requested
    frame_cv_.wait(lock, [this, lastVersion]() {
        if (shutdown_.load(std::memory_order_relaxed)) {
            return true;
        }
        return lastVersion < frame_version_.load(std::memory_order_relaxed);
    });

    // Check shutdown
    if (shutdown_.load(std::memory_order_acquire)) {
        return {nullptr, frame_version_.load(std::memory_order_acquire)};
    }

    // Wait succeeded - return new frame
    return {frame_.load(std::memory_order_acquire),
            frame_version_.load(std::memory_order_acquire)};
}