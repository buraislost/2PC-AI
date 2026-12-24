#ifndef KM_H
#define KM_H

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <thread>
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
    ~Km();

    // Connects (or reconnects) the device. Throws when the device can't be opened.
    void Initialize(config::Commander commanderConfig);
    // Disconnects the device and joins its monitor thread, so no registered callback
    // runs afterwards. Idempotent. Must not be called from a device callback.
    void Shutdown();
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

    void DisconnectDevice(); // requires initMutex_ held

    // What the network device should currently hold, whether or not it confirmed it
    struct NetState {
        bool maskX = false;
        bool maskY = false;
        std::set<KmBoxDevice::MouseButton> maskedButtons;
        std::set<int> maskedKeys;
        bool leftDown = false;
        bool rightDown = false;
    };

    // Applies update to netState_ and runs command on net_ (requires deviceMutex_ held).
    // A failure is logged, not thrown, so a timeout can't take down the calling thread;
    // the recovery thread resends the state. Pass no update for commands without state.
    void RunNet(const char* operation, const std::function<void(NetState&)>& update,
                const std::function<void(KmBoxDevice&)>& command);
    void OnNetFailure(const char* operation, const KmBoxException& e);  // requires netMutex_ held
    void ResyncNet();                                                   // requires deviceMutex_ and netMutex_ held
    void NetRecoveryLoop();

    spdlog::logger& logger_;
    config::Commander config_;

    std::mutex initMutex_;                   // serializes Initialize()
    mutable std::shared_mutex deviceMutex_;  // guards the device pointers
    config::CommanderMode activeMode_ = config::CommanderMode::COM;
    std::unique_ptr<Kmbox> serial_;         // COM / serial mode
    std::unique_ptr<KmBoxDevice> net_;      // network mode
    std::unique_ptr<MediusDevice> medius_;  // Medius firmware mode

    // Network command state. Lock order: deviceMutex_, then netMutex_.
    std::mutex netMutex_;
    std::condition_variable netRecoveryCv_;
    NetState netState_;
    bool netResyncPending_ = false;
    int netFailures_ = 0;         // consecutive failed commands
    int64_t lastNetErrorMs_ = 0;  // rate limits the network error log
    bool stopNetRecovery_ = false;
    std::thread netRecoveryThread_;

    std::mutex callbackMutex_;
    std::vector<StateChangeCallback> buttonCallbacks_;
    std::vector<StateChangeCallback> keyCallbacks_;
    std::vector<AxisStateChangeCallback> axisCallbacks_;
};

#endif
