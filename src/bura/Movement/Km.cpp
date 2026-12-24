#include "Km.h"

#include <chrono>
#include <thread>
#include <utility>

// Minimum time between logged network command failures
constexpr int64_t kNetErrorLogIntervalMs = 2000;
// Consecutive failed commands that count as an outage rather than a lost packet
constexpr int kNetOutageFailures = 5;
constexpr std::chrono::milliseconds kNetResyncInterval{250};
constexpr short kNetMonitorPort = 9000;

Km::Km(spdlog::logger& logger) : logger_(logger) {
    netRecoveryThread_ = std::thread(&Km::NetRecoveryLoop, this);
}

Km::~Km() { Shutdown(); }

void Km::Shutdown() {
    std::lock_guard<std::mutex> init(initMutex_);
    {
        std::lock_guard<std::mutex> lock(netMutex_);
        stopNetRecovery_ = true;
    }
    netRecoveryCv_.notify_all();
    if (netRecoveryThread_.joinable()) netRecoveryThread_.join();
    DisconnectDevice();
}

void Km::DisconnectDevice() {
    // Destroy the device outside the lock: its callbacks may still be calling into Km
    std::unique_ptr<Kmbox> oldSerial;
    std::unique_ptr<KmBoxDevice> oldNet;
    std::unique_ptr<MediusDevice> oldMedius;
    {
        std::unique_lock<std::shared_mutex> lock(deviceMutex_);
        oldSerial = std::move(serial_);
        oldNet = std::move(net_);
        oldMedius = std::move(medius_);
    }
    if (oldSerial || oldNet || oldMedius) logger_.info("Km: disconnecting device");

    NetState held;
    {
        std::lock_guard<std::mutex> lock(netMutex_);
        std::swap(held, netState_);
        netResyncPending_ = false;
        netFailures_ = 0;
    }
    if (oldNet) {
        try {
            if (held.leftDown) oldNet->releaseMouseButton(KmBoxDevice::MouseButton::Left);
            if (held.rightDown) oldNet->releaseMouseButton(KmBoxDevice::MouseButton::Right);
        } catch (const KmBoxException& e) {
            logger_.warn("Km: releasing buttons on disconnect failed: {}", e.what());
        }
    }
}

void Km::Initialize(config::Commander commanderConfig) {
    std::lock_guard<std::mutex> init(initMutex_);

    // 1. Detach the current device
    DisconnectDevice();

    // 2. Connect the new device
    config_ = commanderConfig;
    std::unique_ptr<Kmbox> newSerial;
    std::unique_ptr<KmBoxDevice> newNet;
    std::unique_ptr<MediusDevice> newMedius;
    bool netResync = false;

    switch (commanderConfig.mode) {
    case config::CommanderMode::COM:
        logger_.info("Km: connecting serial device");
        newSerial = std::make_unique<Kmbox>(logger_);
        newSerial->Initialize();
        break;
    case config::CommanderMode::NET:
        logger_.info("Km: connecting network device");
        newNet = createKmBoxDevice(commanderConfig.ip, std::to_string(commanderConfig.port), commanderConfig.uuid);
        newNet->connect();
        try {
            newNet->unmaskAll();  // the box keeps masks left behind by a previous session
        } catch (const KmBoxException& e) {
            logger_.warn("Km: clearing old masks failed, will retry: {}", e.what());
            netResync = true;
        }
        try {
            newNet->startMonitoringThread(kNetMonitorPort);
        } catch (const KmBoxException& e) {
            logger_.warn("Km: input monitoring on UDP port {} unavailable, continuing without it: {}",
                         kNetMonitorPort, e.what());
        }
        break;
    case config::CommanderMode::Medius:
        logger_.info("Km: connecting Medius device");
        newMedius = std::make_unique<MediusDevice>(logger_);
        try {
            newMedius->Connect(commanderConfig.ip);  // ip field doubles as port name for Medius (e.g. "COM3")
            if (!newMedius->IsConnected()) {
                logger_.error("Km: Medius Connect() returned but IsConnected() is false");
                newMedius.reset();
            } else {
                logger_.info("Km: Medius device connected, version: {}", newMedius->QueryVersion());
            }
        } catch (const std::exception& e) {
            logger_.error("Km: Medius connect FAILED: {}", e.what());
            newMedius.reset();
        }
        break;
    }

    // 3. Publish and attach callbacks
    std::unique_lock<std::shared_mutex> lock(deviceMutex_);
    activeMode_ = commanderConfig.mode;
    serial_ = std::move(newSerial);
    net_ = std::move(newNet);
    medius_ = std::move(newMedius);
    if (netResync) {
        std::lock_guard<std::mutex> netLock(netMutex_);
        netResyncPending_ = true;
        netRecoveryCv_.notify_all();
    }
    AttachCallbacks();
    logger_.info("Km initialized");
}

bool Km::IsConnected() const {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    switch (activeMode_) {
    case config::CommanderMode::COM:    return static_cast<bool>(serial_);
    case config::CommanderMode::NET:    return static_cast<bool>(net_);
    case config::CommanderMode::Medius: return medius_ && medius_->IsConnected();
    }
    return false;
}

void Km::AttachCallbacks() {
    std::lock_guard<std::mutex> lock(callbackMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        for (const auto& cb : buttonCallbacks_) serial_->AddButtonStateChangeCallback(cb);
        for (const auto& cb : keyCallbacks_) serial_->AddKeyStateChangeCallback(cb);
        for (const auto& cb : axisCallbacks_) serial_->AddAxisStateChangeCallback(cb);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        for (const auto& cb : buttonCallbacks_) net_->AddButtonStateChangeCallback(cb);
        for (const auto& cb : keyCallbacks_) net_->AddKeyStateChangeCallback(cb);
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        for (const auto& cb : buttonCallbacks_) medius_->AddButtonStateChangeCallback(cb);
        for (const auto& cb : keyCallbacks_) medius_->AddKeyStateChangeCallback(cb);
    }
}

void Km::AddButtonStateChangeCallback(StateChangeCallback callback) {
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        buttonCallbacks_.push_back(callback);
    }
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->AddButtonStateChangeCallback(callback);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        net_->AddButtonStateChangeCallback(callback);
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        medius_->AddButtonStateChangeCallback(callback);
    }
}

void Km::AddKeyStateChangeCallback(StateChangeCallback callback) {
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        keyCallbacks_.push_back(callback);
    }
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->AddKeyStateChangeCallback(callback);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        net_->AddKeyStateChangeCallback(callback);
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        medius_->AddKeyStateChangeCallback(callback);
    }
}

void Km::AddAxisStateChangeCallback(AxisStateChangeCallback callback) {
    {
        std::lock_guard<std::mutex> lock(callbackMutex_);
        axisCallbacks_.push_back(callback);
    }
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->AddAxisStateChangeCallback(std::move(callback));
    }
    // NET and Medius don't support axis callbacks yet
}

std::map<int, bool> Km::GetButtonStates() const {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) return serial_->GetButtonStates();
    if (activeMode_ == config::CommanderMode::NET && net_) return net_->GetButtonStates();
    if (activeMode_ == config::CommanderMode::Medius && medius_) return medius_->GetButtonStates();
    return {};
}

std::map<int, bool> Km::GetKeyStates() const {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) return serial_->GetKeyStates();
    if (activeMode_ == config::CommanderMode::NET && net_) return net_->GetKeyStates();
    if (activeMode_ == config::CommanderMode::Medius && medius_) return medius_->GetKeyStates();
    return {};
}

void Km::RunNet(const char* operation, const std::function<void(NetState&)>& update,
                const std::function<void(KmBoxDevice&)>& command) {
    std::lock_guard<std::mutex> lock(netMutex_);
    if (update) update(netState_);
    try {
        command(*net_);
        netFailures_ = 0;
    } catch (const KmBoxException& e) {
        if (update) netResyncPending_ = true;
        OnNetFailure(operation, e);
    }
}

void Km::OnNetFailure(const char* operation, const KmBoxException& e) {
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now - lastNetErrorMs_ >= kNetErrorLogIntervalMs) {
        lastNetErrorMs_ = now;
        logger_.warn("Km: network {} failed: {}", operation, e.what());
    }

    if (++netFailures_ >= kNetOutageFailures) {
        // A press this old must not come back when the device does. The device may
        // also have restarted and lost its masks, so resend everything.
        netState_.leftDown = false;
        netState_.rightDown = false;
        netResyncPending_ = true;
    }
    if (netResyncPending_) netRecoveryCv_.notify_all();
}

void Km::ResyncNet() {
    using Button = KmBoxDevice::MouseButton;
    try {
        for (auto [button, down] : {std::pair{Button::Left, netState_.leftDown}, std::pair{Button::Right, netState_.rightDown}}) {
            if (down) net_->pressMouseButton(button);
            else net_->releaseMouseButton(button);
        }
        net_->unmaskAll();
        if (netState_.maskX) net_->maskMouseX(true);
        if (netState_.maskY) net_->maskMouseY(true);
        for (auto button : netState_.maskedButtons) net_->maskMouseButton(button, true);
        for (int key : netState_.maskedKeys) net_->maskKey(key);
        netResyncPending_ = false;
        netFailures_ = 0;
        logger_.info("Km: network mask and button state resent");
    } catch (const KmBoxException& e) {
        OnNetFailure("state resync", e);
    }
}

void Km::NetRecoveryLoop() {
    std::unique_lock<std::mutex> lock(netMutex_);
    while (true) {
        netRecoveryCv_.wait(lock, [this] { return stopNetRecovery_ || netResyncPending_; });
        if (netRecoveryCv_.wait_for(lock, kNetResyncInterval, [this] { return stopNetRecovery_; })) return;
        lock.unlock();
        {
            std::shared_lock<std::shared_mutex> device(deviceMutex_);
            std::lock_guard<std::mutex> net(netMutex_);
            if (!net_) netResyncPending_ = false;
            else if (netResyncPending_) ResyncNet();
        }
        lock.lock();
    }
}

void Km::Move(cv::Point point) {
    bool feedAxisObservation = false;
    {
        std::shared_lock<std::shared_mutex> lock(deviceMutex_);
        if (activeMode_ == config::CommanderMode::COM && serial_) {
            serial_->MoveAsync(point.x, point.y);
        } else if (activeMode_ == config::CommanderMode::NET && net_) {
            RunNet("move", nullptr, [&](KmBoxDevice& net) { net.moveMouseRelative(point.x, point.y); });
            feedAxisObservation = true;
        } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
            medius_->MoveRelative(point.x, point.y);
            feedAxisObservation = true;
        }
    }

    // NET and Medius have no axis stream from the device, so AB Curves would never see any
    // observation. Feed the issued movement instead so its warm-up can complete.
    if (feedAxisObservation && (point.x != 0 || point.y != 0)) {
        std::vector<AxisStateChangeCallback> callbacks;
        {
            std::lock_guard<std::mutex> lock(callbackMutex_);
            callbacks = axisCallbacks_;
        }
        Kmbox::AxisState state;
        state.time = std::chrono::steady_clock::now();
        state.x = point.x;
        state.y = point.y;
        for (const auto& cb : callbacks) {
            if (cb) cb(state);
        }
    }
}

void Km::LockMx(bool state) {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->LockMxAsync(state);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        RunNet("mask X", [&](NetState& s) { s.maskX = state; },
               [&](KmBoxDevice& net) { net.maskMouseX(state); });
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        medius_->MaskMouseX(state);
    }
}

void Km::LockMy(bool state) {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->LockMyAsync(state);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        RunNet("mask Y", [&](NetState& s) { s.maskY = state; },
               [&](KmBoxDevice& net) { net.maskMouseY(state); });
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        medius_->MaskMouseY(state);
    }
}

void Km::LockButton(const std::string& button, bool state) {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->LockButtonAsync(button, state);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        KmBoxDevice::MouseButton id;
        if (button == "ms1") id = KmBoxDevice::MouseButton::Side1;
        else if (button == "ms2") id = KmBoxDevice::MouseButton::Side2;
        else if (button == "ml") id = KmBoxDevice::MouseButton::Left;
        else if (button == "mr") id = KmBoxDevice::MouseButton::Right;
        else return;
        RunNet("mask button",
               [&](NetState& s) {
                   if (state) s.maskedButtons.insert(id);
                   else s.maskedButtons.erase(id);
               },
               [&](KmBoxDevice& net) { net.maskMouseButton(id, state); });
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        int id = -1;
        if (button == "ml") id = 0;
        else if (button == "mr") id = 1;
        else if (button == "ms1") id = 3;
        else if (button == "ms2") id = 4;
        if (id >= 0) medius_->MaskButton(id, state);
    }
}

void Km::LockKey(const int& key, bool state) {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->LockKeyAsync(key, state);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        RunNet("mask key", [&](NetState& s) {
            if (state) s.maskedKeys.insert(key);
            else s.maskedKeys.erase(key);
        }, [&](KmBoxDevice& net) {
            if (state) {
                net.maskKey(key);
            } else {
                net.unmaskKey(key);
            }
        });
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        medius_->MaskKey(key, state);
    }
}

void Km::LockAllMovingKeys(bool state) {
    {
        std::shared_lock<std::shared_mutex> lock(deviceMutex_);
        if (activeMode_ == config::CommanderMode::COM) {
            if (serial_) serial_->BatchLockMovingKeysAsync(state);
            return;
        }
    }
    // NET and Medius: individual masks
    for (int key : {4, 7, 22, 26, 44}) {
        LockKey(key, state);
    }
    LockMx(state);
    LockMy(state);
}

void Km::Click(int cooldownMs) {
    Left(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(cooldownMs));
    Left(false);
}

void Km::SilentClick(cv::Point point, int cooldownMs, int sleepMs, bool magic) {
    Move(point);
    Left(true);
    if (cooldownMs > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(cooldownMs));
    } else {
        std::this_thread::sleep_for(std::chrono::microseconds(1));
    }
    Left(false);
    if (magic) {
        Move({-point.x, -point.y});
    }
    if (sleepMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(sleepMs));
}

void Km::Left(bool state) {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->LeftAsync(state);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        RunNet("left button", [&](NetState& s) { s.leftDown = state; }, [&](KmBoxDevice& net) {
            if (state) {
                net.pressMouseButton(KmBoxDevice::MouseButton::Left);
            } else {
                net.releaseMouseButton(KmBoxDevice::MouseButton::Left);
            }
        });
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        if (state) medius_->PressButton(0);
        else medius_->ReleaseButton(0);
    }
}

void Km::Right(bool state) {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->RightAsync(state);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        RunNet("right button", [&](NetState& s) { s.rightDown = state; }, [&](KmBoxDevice& net) {
            if (state) {
                net.pressMouseButton(KmBoxDevice::MouseButton::Right);
            } else {
                net.releaseMouseButton(KmBoxDevice::MouseButton::Right);
            }
        });
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        if (state) medius_->PressButton(1);
        else medius_->ReleaseButton(1);
    }
}

std::string Km::Version() {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) return serial_->Version();
    if (activeMode_ == config::CommanderMode::NET && net_) return "NET Version";
    if (activeMode_ == config::CommanderMode::Medius && medius_) return medius_->QueryVersion();
    return "Not Connected";
}
