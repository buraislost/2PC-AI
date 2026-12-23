#ifndef KM_H
#define KM_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <vector>

#include <opencv2/core.hpp>

#include "ConfigTypes.h"
#include "MediusCommander/MediusDevice.h"
#include "NetCommander/KmBoxDevice.h"
#include "SerialCommander/Kmbox.h"

// Kmbox front end (serial or network). Initialize() may be called again at any
// time to reconnect with new settings: callers on other threads keep working
// (commands are dropped while no device is connected) and registered
// callbacks move over to the new device.
class Km {
public:
    explicit Km(spdlog::logger& logger);

    // Connects (or reconnects) the device. Throws when the device can't be opened.
    void Initialize(config::Commander commanderConfig);
    bool IsConnected() const;

    void Move(cv::Point point);
    void LockButton(const std::string& button, bool state);
    void LockKey(const int& key, bool state);
    void LockAllMovingKeys(bool state);
    void Click(int cooldownMs);
    void SilentClick(cv::Point point, int cooldownMs, int sleepMs, bool magic);
    void LockMx(bool state);
    void LockMy(bool state);
    void Left(bool state);
    void Right(bool state);
    std::string Version();
    std::map<int, bool> GetButtonStates() const;
    std::map<int, bool> GetKeyStates() const;

    using StateChangeCallback = std::function<void(const std::map<int, bool>&)>;
    void AddButtonStateChangeCallback(StateChangeCallback callback);
    void AddKeyStateChangeCallback(StateChangeCallback callback);

    using AxisStateChangeCallback = Kmbox::AxisStateChangeCallback;
    void AddAxisStateChangeCallback(AxisStateChangeCallback callback);

private:
    void AttachCallbacks();  // requires deviceMutex_ held exclusively

    // Runs a command on net_ (requires deviceMutex_ held). A failed command is
    // logged and dropped so a timeout can't take down the calling thread.
    void RunNet(const char* operation, const std::function<void(KmBoxDevice&)>& command);

    spdlog::logger& logger_;
    config::Commander config_;

    std::mutex initMutex_;                   // serializes Initialize()
    mutable std::shared_mutex deviceMutex_;  // guards the device pointers
    config::CommanderMode activeMode_ = config::CommanderMode::COM;
    std::unique_ptr<Kmbox> serial_;         // COM / serial mode
    std::unique_ptr<KmBoxDevice> net_;      // network mode
    std::unique_ptr<MediusDevice> medius_;  // Medius firmware mode

    std::atomic<int64_t> lastNetErrorMs_{0};       // rate limits the network error log
    std::atomic<bool> netReleaseAttempted_{false};  // one button release per outage

    std::mutex callbackMutex_;
    std::vector<StateChangeCallback> buttonCallbacks_;
    std::vector<StateChangeCallback> keyCallbacks_;
    std::vector<AxisStateChangeCallback> axisCallbacks_;
};

#endif
