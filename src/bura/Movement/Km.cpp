#include "Km.h"

#include <chrono>
#include <thread>

// Minimum time between logged network command failures
constexpr int64_t kNetErrorLogIntervalMs = 2000;

Km::Km(spdlog::logger& logger) : logger_(logger) {}

void Km::Initialize(config::Commander commanderConfig) {
    std::lock_guard<std::mutex> init(initMutex_);

    // 1. Detach the current device outside the lock
    std::unique_ptr<Kmbox> oldSerial;
    std::unique_ptr<KmBoxDevice> oldNet;
    std::unique_ptr<MediusDevice> oldMedius;
    {
        std::unique_lock<std::shared_mutex> lock(deviceMutex_);
        oldSerial = std::move(serial_);
        oldNet = std::move(net_);
        oldMedius = std::move(medius_);
    }
    if (oldSerial || oldNet || oldMedius) logger_.info("Km: disconnecting previous device");
    oldSerial.reset();
    oldNet.reset();
    oldMedius.reset();

    // 2. Connect the new device
    config_ = commanderConfig;
    std::unique_ptr<Kmbox> newSerial;
    std::unique_ptr<KmBoxDevice> newNet;
    std::unique_ptr<MediusDevice> newMedius;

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
        newNet->startMonitoringThread(9000);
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
    netReleaseAttempted_ = false;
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

void Km::RunNet(const char* operation, const std::function<void(KmBoxDevice&)>& command) {
    try {
        command(*net_);
        netReleaseAttempted_ = false;
        return;
    } catch (const KmBoxException& e) {
        const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        int64_t last = lastNetErrorMs_.load();
        if (now - last >= kNetErrorLogIntervalMs && lastNetErrorMs_.compare_exchange_strong(last, now)) {
            logger_.warn("Km: network {} failed: {}", operation, e.what());
        }
    }

    // The reply is lost, not necessarily the command: don't leave a button held
    if (netReleaseAttempted_.exchange(true)) return;
    for (auto button : {KmBoxDevice::MouseButton::Left, KmBoxDevice::MouseButton::Right}) {
        try {
            net_->releaseMouseButton(button);
        } catch (const KmBoxException&) {
            // Still unreachable
        }
    }
}

void Km::Move(cv::Point point) {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->MoveAsync(point.x, point.y);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        RunNet("move", [&](KmBoxDevice& net) { net.moveMouseRelative(point.x, point.y); });
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        medius_->MoveRelative(point.x, point.y);
    }
}

void Km::LockMx(bool state) {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->LockMxAsync(state);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        RunNet("mask X", [&](KmBoxDevice& net) { net.maskMouseX(state); });
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        medius_->MaskMouseX(state);
    }
}

void Km::LockMy(bool state) {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->LockMyAsync(state);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        RunNet("mask Y", [&](KmBoxDevice& net) { net.maskMouseY(state); });
    } else if (activeMode_ == config::CommanderMode::Medius && medius_) {
        medius_->MaskMouseY(state);
    }
}

void Km::LockButton(const std::string& button, bool state) {
    std::shared_lock<std::shared_mutex> lock(deviceMutex_);
    if (activeMode_ == config::CommanderMode::COM && serial_) {
        serial_->LockButtonAsync(button, state);
    } else if (activeMode_ == config::CommanderMode::NET && net_) {
        RunNet("mask button", [&](KmBoxDevice& net) {
            if (button == "ms1") {
                net.maskMouseButton(KmBoxDevice::MouseButton::Side1, state);
            } else if (button == "ms2") {
                net.maskMouseButton(KmBoxDevice::MouseButton::Side2, state);
            } else if (button == "ml") {
                net.maskMouseButton(KmBoxDevice::MouseButton::Left, state);
            } else if (button == "mr") {
                net.maskMouseButton(KmBoxDevice::MouseButton::Right, state);
            }
        });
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
        RunNet("mask key", [&](KmBoxDevice& net) {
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
        RunNet("left button", [&](KmBoxDevice& net) {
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
        RunNet("right button", [&](KmBoxDevice& net) {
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
