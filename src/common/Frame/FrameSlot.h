#ifndef FRAME_SLOT_H
#define FRAME_SLOT_H

#include <memory>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <cstdint>
#include "Frame.h"

class FrameSlot {
public:
    struct GPUFrame {
        const uint8_t* devicePtr = nullptr;
        int width = 0;
        int height = 0;
        int pitch = 0;  // row pitch in bytes
    };

    FrameSlot();
    ~FrameSlot();

    // Thread-safe frame update - creates new Frame to avoid races
    void UpdateFrameMat(const cv::Mat& mat);

    // Phase 2: GPU frame support for zero-copy WGC capture
    void UpdateFrameGPU(const GPUFrame& gpuFrame);
    GPUFrame GetGPUFrame() const;

    // Legacy interface for compatibility
    void StoreFrame(std::shared_ptr<Frame> frame);
    std::pair<std::shared_ptr<Frame>, uint64_t> GetFrame(uint64_t lastVersion) const;

    // Blocking wait for new frame (returns immediately if new data available)
    std::pair<std::shared_ptr<Frame>, uint64_t> GetFrameWait(uint64_t lastVersion) const;

private:
    // We'll create new Frame objects to avoid concurrent access issues
    // The atomic pointer ensures thread-safe swapping
    std::atomic<std::shared_ptr<Frame>> frame_{nullptr};
    std::atomic<uint64_t> frame_version_{0};

    // Phase 2: GPU frame for zero-copy path
    std::atomic<std::shared_ptr<GPUFrame>> gpuFrame_{nullptr};

    // Mutex to protect frame creation (only during update)
    mutable std::mutex update_mutex_;

    // Condition variable for blocking waits
    mutable std::condition_variable frame_cv_;
    mutable std::mutex cv_mutex_;
    mutable std::atomic<bool> shutdown_{false};
};

#endif // FRAME_SLOT_H
