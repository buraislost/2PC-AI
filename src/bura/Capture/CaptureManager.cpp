#include "CaptureManager.h"

namespace capture {

// CaptureSourceFactory implementation
std::unique_ptr<ICaptureSource> CaptureSourceFactory::Create(
    config::CaptureMode mode,
    spdlog::logger& logger,
    std::shared_ptr<FrameSlot> frameSlot
) {
    switch (mode) {
    case config::CaptureMode::DXGI:
        return std::make_unique<DXGICaptureSource>(logger, frameSlot);

    case config::CaptureMode::NDI:
        return std::make_unique<NDICaptureSource>(logger, frameSlot);

    case config::CaptureMode::UDP:
        return std::make_unique<NetworkCaptureSource>(logger, frameSlot);

    case config::CaptureMode::CaptureCard:
        return std::make_unique<CaptureCardSource>(logger, frameSlot);

    case config::CaptureMode::WGC:
        return std::make_unique<WGCCaptureSource>(logger, frameSlot);

    case config::CaptureMode::Teleport:
        return std::make_unique<TeleportCaptureSource>(logger, frameSlot);

    default:
        throw std::invalid_argument("Unknown capture mode");
    }
}

// CaptureManager implementation
CaptureManager::CaptureManager(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot)
    : logger_(logger), frameSlot_(frameSlot) {}

CaptureManager::~CaptureManager() {
    Stop();
}

    void CaptureManager::SetConfig(const config::RemoteConfig& config) {
    std::lock_guard<std::mutex> lock(configMutex_);

    // Stop current capture (internal helper that doesn't lock)
    StopInternal();

    sharedConfig_.Store(config);

    config::CaptureMode captureMode;
    {
        auto cfg = sharedConfig_.Access();
        captureMode = cfg->capture.mode;
    }

    // Create new source
    std::shared_ptr<ICaptureSource> newSource = CaptureSourceFactory::Create(captureMode, logger_, frameSlot_);
    if (!newSource) {
        throw std::runtime_error("Failed to create capture source for specified mode");
    }
    {
        std::lock_guard<std::mutex> srcLock(sourceMutex_);
        retiredSource_ = std::move(activeSource_);
        activeSource_ = newSource;
    }

    // Add timeout for initialization (pass full config)
    if (!newSource->Initialize(config)) {
        throw std::runtime_error("Failed to initialize capture source");
    }

    // Start with immediate connection attempt
    std::thread([this]() { StartWithTimeout(); }).join();
}

    void CaptureManager::StartWithTimeout() {
    auto source = GetSource();
    if (!source || isRunning_) return;

    // Start the capture thread
    source->Start();
    isRunning_ = true;

    // Wait for initial connection with timeout
    auto start = std::chrono::steady_clock::now();
    const auto timeout = std::chrono::seconds(10);

    while (std::chrono::steady_clock::now() - start < timeout) {
        if (source->GetMetrics().isConnected) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (!source->GetMetrics().isConnected) {
        logger_.warn("Connection not established within timeout, continuing in background");
    }

    // Start metrics logging
    if (!metricsThread_.joinable()) {
        stopMetrics_ = false;
        metricsThread_ = std::thread(&CaptureManager::MetricsLoop, this);
    }
}

void CaptureManager::Start() {
    if (auto source = GetSource(); source && !isRunning_) {
        source->Start();
        isRunning_ = true;

        // Start metrics logging
        if (!metricsThread_.joinable()) {
            stopMetrics_ = false;
            metricsThread_ = std::thread(&CaptureManager::MetricsLoop, this);
        }
    }
}

void CaptureManager::Stop() {
    std::lock_guard<std::mutex> lock(configMutex_);
    StopInternal();
}

void CaptureManager::StopInternal() {
    if (isRunning_) {
        isRunning_ = false;

        if (auto source = GetSource()) {
            source->Stop();
        }

        stopMetrics_ = true;
        // Don't block on metrics thread - let it finish naturally
        if (metricsThread_.joinable()) {
            metricsThread_.join();
        }
    }
}

bool CaptureManager::IsRunning() const {
    return isRunning_.load();
}

std::shared_ptr<FrameSlot> CaptureManager::GetFrameSlot() const {
    return frameSlot_;
}

const CaptureMetrics* CaptureManager::GetMetrics() const {
    if (auto source = GetSource()) {
        return &source->GetMetrics();
    }
    return nullptr;
}

std::shared_ptr<ICaptureSource> CaptureManager::GetSource() const {
    std::lock_guard<std::mutex> lock(sourceMutex_);
    return activeSource_;
}

void CaptureManager::MetricsLoop() {
    while (!stopMetrics_) {
        std::this_thread::sleep_for(std::chrono::seconds(2));

        LogMetrics();
    }
}

void CaptureManager::LogMetrics() {
    auto source = GetSource();
    if (!source) return;

    const auto& metrics = source->GetMetrics();

    // Get current metrics
    double currentFPS = metrics.GetCurrentFPS();
    double frameLoss = metrics.GetDropRate();

    // Status indicators using text
    const char* fpsStatus = (currentFPS >= 30) ? "GOOD" : (currentFPS >= 20) ? "WARN" : "POOR";
    const char* lossStatus = (frameLoss <= 1) ? "GOOD" : (frameLoss <= 5) ? "WARN" : "POOR";
    const char* connStatus = metrics.isConnected ? "ONLINE" : "OFFLINE";

    // Simplified logging - FPS and connection status only
    logger_.trace("CAPTURE [{}] | FPS: {:.0f} [{}] | Loss: {:.1f}% [{}] | Status: {}",
                source->GetSourceName(),
                currentFPS, fpsStatus,
                frameLoss, lossStatus,
                connStatus);

    // Performance warnings
    if (currentFPS < 20 && metrics.isConnected) {
        logger_.warn("LOW FPS WARNING: {:.0f} fps (target: 30+ fps)", currentFPS);
    }

    if (frameLoss > 5.0) {
        logger_.warn("HIGH FRAME LOSS: {:.1f}% (target: <1%)", frameLoss);
    }

    if (!metrics.isConnected) {
        logger_.error("CONNECTION LOST - attempting to reconnect...");
    }
}

} // namespace capture