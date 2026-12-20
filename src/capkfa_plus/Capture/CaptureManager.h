#pragma once
#include "CaptureInterface.h"
#include "Config/ConfigTypes.h"
#include "DXGICaptureSource.h"
#ifdef HAS_NDI
#include "NDICaptureSource.h"
#endif
#include "NetworkCaptureSource.h"
#include "CaptureCardSource.h"
#include "TeleportCaptureSource.h"
#include "WGCCaptureSource.h"
#include <mutex>

namespace capture {

    class CaptureManager {
    public:
        CaptureManager(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot);
        ~CaptureManager();

        void SetConfig(const config::RemoteConfig& config);
        void Start();
        void Stop();
        bool IsRunning() const;
        std::shared_ptr<FrameSlot> GetFrameSlot() const;

        // Access to capture metrics
        const CaptureMetrics* GetMetrics() const;

    private:
        void MetricsLoop();
        void LogMetrics();
        void StartWithTimeout();
        void StopInternal();  // Internal stop that doesn't lock (for use within locked methods)

        spdlog::logger& logger_;
        std::shared_ptr<FrameSlot> frameSlot_;
        config::SharedConfig sharedConfig_;
        std::unique_ptr<ICaptureSource> activeSource_;

        // Track running state independently
        std::atomic<bool> isRunning_{false};

        std::thread metricsThread_;
        std::atomic<bool> stopMetrics_{false};
        std::chrono::steady_clock::time_point startTime_{std::chrono::steady_clock::now()};
        
        // Mutex to protect SetConfig from concurrent calls
        mutable std::mutex configMutex_;
    };

} // namespace capture