#ifndef GPU_CLOCK_MANAGER_H
#define GPU_CLOCK_MANAGER_H

#include <spdlog/logger.h>

namespace ObjectDetection {

enum class GpuVendor {
    Unknown,
    NVIDIA,
    AMD,
    Intel
};

// Manages GPU clock locking for consistent inference latency
// Supports both NVIDIA (NVML) and AMD (ADL) GPUs
class GpuClockManager {
public:
    static GpuClockManager& Instance();

    // Initialize with logger (call once at startup)
    void Initialize(spdlog::logger* logger);

    // Lock GPU clocks to maximum (requires admin privileges)
    // Returns true if successful
    bool LockClocksToMax();

    // Unlock GPU clocks (restore default behavior)
    void UnlockClocks();

    // Check if clocks are currently locked
    bool IsLocked() const { return clocksLocked_; }

    // Get detected GPU vendor
    GpuVendor GetVendor() const { return vendor_; }

private:
    GpuClockManager() = default;
    ~GpuClockManager();

    GpuClockManager(const GpuClockManager&) = delete;
    GpuClockManager& operator=(const GpuClockManager&) = delete;

    // Detect GPU vendor
    GpuVendor DetectGpuVendor();

    // NVIDIA support
    bool LoadNvml();
    bool LockNvidiaClocksToMax();
    void UnlockNvidiaClocks();

    // AMD support
    bool LoadAdl();
    bool LockAmdClocksToMax();
    void UnlockAmdClocks();

    spdlog::logger* logger_ = nullptr;
    GpuVendor vendor_ = GpuVendor::Unknown;
    bool nvmlLoaded_ = false;
    bool adlLoaded_ = false;
    bool clocksLocked_ = false;

    // AMD ADL context
    void* adlContext_ = nullptr;
    int adlAdapterIndex_ = -1;
};

} // namespace ObjectDetection

#endif // GPU_CLOCK_MANAGER_H
