#include "MediusDevice.h"
#include <spdlog/spdlog.h>

MediusDevice::MediusDevice(spdlog::logger& logger) : logger_(logger) {
    for (int i = 0; i < 5; ++i) buttonStates_[i] = false;
}

MediusDevice::~MediusDevice() {
    Disconnect();
}

#if MEDIUS_AVAILABLE

std::string MediusDevice::GetLastError() {
    char buf[512];
    medius_last_error_message(buf, sizeof(buf));
    return std::string(buf);
}

void MediusDevice::Connect(const std::string& port) {
    if (connected_) Disconnect();

    // Log ABI version on every connect attempt
    uint32_t abi = medius_abi_version();
    logger_.info("Medius: DLL ABI version={}, header ABI version={}", abi, (uint32_t)MEDIUS_ABI_VERSION);
    if (abi != MEDIUS_ABI_VERSION) {
        logger_.error("Medius: ABI MISMATCH! DLL={} vs header={}. Refusing to proceed.", abi, (uint32_t)MEDIUS_ABI_VERSION);
        throw std::runtime_error("Medius ABI version mismatch");
    }

    const char* versionStr = medius_version_string();
    logger_.info("Medius: library version string: {}", versionStr ? versionStr : "(null)");

    MediusStatus st;

    if (!port.empty()) {
        // User specified a port — open directly
        logger_.info("Medius: opening specific port '{}'", port);
        st = medius_device_open(port.c_str(), &device_);
        if (st != MEDIUS_STATUS_OK || !device_) {
            logger_.error("Medius: medius_device_open('{}') failed: status={}, error: {}", port, (int)st, GetLastError());
            device_ = nullptr;
            throw std::runtime_error("Medius: failed to open port " + port);
        }
        logger_.info("Medius: opened device on port '{}'", port);
    } else {
        // Auto-discovery: try multiple strategies

        // Strategy 1: medius_device_find_mouse_box
        logger_.info("Medius: trying medius_device_find_mouse_box()...");
        st = medius_device_find_mouse_box(&device_);
        if (st == MEDIUS_STATUS_OK && device_) {
            logger_.info("Medius: medius_device_find_mouse_box() succeeded");
        } else {
            logger_.warn("Medius: medius_device_find_mouse_box() failed: status={}, error: {}", (int)st, GetLastError());
            device_ = nullptr;

            // Strategy 2: medius_device_find (any box)
            logger_.info("Medius: trying medius_device_find()...");
            st = medius_device_find(&device_);
            if (st == MEDIUS_STATUS_OK && device_) {
                logger_.info("Medius: medius_device_find() succeeded");
            } else {
                logger_.warn("Medius: medius_device_find() failed: status={}, error: {}", (int)st, GetLastError());
                device_ = nullptr;

                // Strategy 3: enumerate with medius_list and open the first one
                logger_.info("Medius: enumerating with medius_list()...");
                MediusBoxInfo boxes[8];
                uintptr_t total = 0;
                uintptr_t found = medius_list(boxes, 8, &total);
                logger_.info("Medius: medius_list() returned {} boxes (total={})", found, total);

                for (uintptr_t i = 0; i < found; ++i) {
                    logger_.info("Medius:   box[{}]: port='{}', fw={}.{}.{}, proto={}, has_device={}",
                                 i, boxes[i].port.path,
                                 boxes[i].version.fw_major, boxes[i].version.fw_minor, boxes[i].version.fw_patch,
                                 boxes[i].version.proto_ver, (int)boxes[i].has_device);
                }

                // Also enumerate raw ports
                MediusPortInfo ports[8];
                uintptr_t portTotal = 0;
                uintptr_t portFound = medius_find_ports(ports, 8, &portTotal);
                logger_.info("Medius: medius_find_ports() returned {} ports (total={})", portFound, portTotal);
                for (uintptr_t i = 0; i < portFound; ++i) {
                    logger_.info("Medius:   port[{}]: path='{}', vid=0x{:04X}, pid=0x{:04X}, serial='{}'",
                                 i, ports[i].path, ports[i].vid, ports[i].pid,
                                 ports[i].has_serial ? ports[i].serial : "");
                }

                // Try opening the first box that has a device
                bool opened = false;
                for (uintptr_t i = 0; i < found && !opened; ++i) {
                    if (boxes[i].has_device && boxes[i].port.path[0] != '\0') {
                        logger_.info("Medius: trying medius_device_open('{}')...", boxes[i].port.path);
                        st = medius_device_open(boxes[i].port.path, &device_);
                        if (st == MEDIUS_STATUS_OK && device_) {
                            logger_.info("Medius: opened box via medius_device_open('{}')", boxes[i].port.path);
                            opened = true;
                        } else {
                            logger_.warn("Medius: medius_device_open('{}') failed: status={}, error: {}",
                                         boxes[i].port.path, (int)st, GetLastError());
                            device_ = nullptr;
                        }
                    }
                }

                // If no box with has_device, try raw ports
                if (!opened) {
                    for (uintptr_t i = 0; i < portFound && !opened; ++i) {
                        if (ports[i].path[0] != '\0') {
                            logger_.info("Medius: trying medius_device_open('{}') from raw port...", ports[i].path);
                            st = medius_device_open(ports[i].path, &device_);
                            if (st == MEDIUS_STATUS_OK && device_) {
                                logger_.info("Medius: opened via raw port '{}'", ports[i].path);
                                opened = true;
                            } else {
                                logger_.warn("Medius: medius_device_open('{}') failed: status={}, error: {}",
                                             ports[i].path, (int)st, GetLastError());
                                device_ = nullptr;
                            }
                        }
                    }
                }

                if (!opened) {
                    logger_.error("Medius: all discovery strategies failed. No device found.");
                    throw std::runtime_error("Medius device not found (tried find_mouse_box, find, list, ports)");
                }
            }
        }
    }

    // Query firmware version
    MediusVersion ver{};
    st = medius_device_query_version(device_, &ver);
    if (st == MEDIUS_STATUS_OK) {
        logger_.info("Medius: firmware {}.{}.{}, proto {}, name={}",
                     ver.fw_major, ver.fw_minor, ver.fw_patch, ver.proto_ver, ver.name);
    } else {
        logger_.warn("Medius: could not query version: status={}, error: {}", (int)st, GetLastError());
    }

    connected_ = true;
    logger_.info("Medius: device connected successfully");

    // Start the CATCH event stream for button/key state monitoring
    StartEventStream();
}

void MediusDevice::Disconnect() {
    StopEventStream();
    if (device_) {
        medius_device_free(device_);
        device_ = nullptr;
    }
    connected_ = false;
}

void MediusDevice::StartEventStream() {
    // Subscribe to all buttons, keys, and axes
    MediusCatchFilter filters[4];
    medius_catch_filter_all_input(filters);

    MediusStatus st = medius_device_catch_events(device_, filters, 4, &eventStream_);
    if (st != MEDIUS_STATUS_OK) {
        logger_.warn("Medius: failed to start CATCH event stream: {}", GetLastError());
        eventStream_ = nullptr;
        return;
    }

    eventThreadRunning_ = true;
    eventThread_ = std::thread(&MediusDevice::EventThreadFunc, this);
}

void MediusDevice::StopEventStream() {
    eventThreadRunning_ = false;
    if (eventStream_) {
        // Close the stream to unblock recv
        medius_event_stream_close(eventStream_);
    }
    if (eventThread_.joinable()) {
        eventThread_.join();
    }
    if (eventStream_) {
        medius_event_stream_free(eventStream_);
        eventStream_ = nullptr;
    }
}

void MediusDevice::EventThreadFunc() {
    MediusCatchEvent ev{};
    while (eventThreadRunning_) {
        // recv_timeout with 100ms so we can check the running flag
        bool got = medius_event_stream_recv_timeout(eventStream_, 100, &ev);
        if (!got) {
            if (!medius_event_stream_is_connected(eventStream_)) {
                logger_.warn("Medius: event stream disconnected");
                break;
            }
            continue;
        }

        // Process usage events (button/key press/release snapshots)
        if (ev.kind == MEDIUS_CATCH_EVENT_KIND_USAGES) {
            const auto& ue = ev.data.usages;
            uint8_t cls = ue.class_;

            if (cls == MEDIUS_CLASS_BUTTON) {
                // Build button state map from the held usages
                std::map<int, bool> newStates;
                for (int i = 0; i < 5; ++i) newStates[i] = false;
                for (uintptr_t i = 0; i < ue.n; ++i) {
                    int id = ue.usages[i].id;
                    if (id >= 0 && id < 5) newStates[id] = true;
                }
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    buttonStates_ = newStates;
                }
                NotifyButtonCallbacks();
            } else if (cls == MEDIUS_CLASS_KEY) {
                // Build key state map from held keys
                std::map<int, bool> newStates;
                for (uintptr_t i = 0; i < ue.n; ++i) {
                    newStates[ue.usages[i].id] = true;
                }
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    // Clear keys not in the new snapshot
                    for (auto& kv : keyStates_) kv.second = false;
                    for (auto& kv : newStates) keyStates_[kv.first] = kv.second;
                }
                NotifyKeyCallbacks();
            }
        }
    }
}

#else // !MEDIUS_AVAILABLE

void MediusDevice::Connect(const std::string& port) {
    (void)port;
    logger_.error("Medius: library not available (medius.h not found)");
    throw std::runtime_error("Medius library not linked");
}

void MediusDevice::Disconnect() {
    connected_ = false;
}

#endif // MEDIUS_AVAILABLE

bool MediusDevice::IsConnected() const {
    return connected_.load();
}

void MediusDevice::MoveRelative(int dx, int dy) {
#if MEDIUS_AVAILABLE
    if (!device_) {
        logger_.warn("Medius: MoveRelative called but device is null");
        return;
    }
    MediusStatus st = medius_device_move_rel_now(device_, static_cast<int16_t>(dx), static_cast<int16_t>(dy));
    if (st != MEDIUS_STATUS_OK) {
        logger_.warn("Medius: move_rel_now({},{}) failed: status={}, error: {}", dx, dy, (int)st, GetLastError());
    }
#endif
}

void MediusDevice::PressButton(int buttonId) {
#if MEDIUS_AVAILABLE
    if (!device_) return;
    struct MediusUsage usage = medius_usage_button(static_cast<uint8_t>(buttonId));
    medius_device_press(device_, usage);
#endif
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        buttonStates_[buttonId] = true;
    }
    NotifyButtonCallbacks();
}

void MediusDevice::ReleaseButton(int buttonId) {
#if MEDIUS_AVAILABLE
    if (!device_) return;
    struct MediusUsage usage = medius_usage_button(static_cast<uint8_t>(buttonId));
    medius_device_soft_release(device_, usage);
#endif
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        buttonStates_[buttonId] = false;
    }
    NotifyButtonCallbacks();
}

void MediusDevice::PressKey(int hidUsage) {
#if MEDIUS_AVAILABLE
    if (!device_) return;
    struct MediusUsage usage = medius_usage_key(static_cast<MediusKey>(hidUsage));
    medius_device_press(device_, usage);
#endif
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        keyStates_[hidUsage] = true;
    }
    NotifyKeyCallbacks();
}

void MediusDevice::ReleaseKey(int hidUsage) {
#if MEDIUS_AVAILABLE
    if (!device_) return;
    struct MediusUsage usage = medius_usage_key(static_cast<MediusKey>(hidUsage));
    medius_device_soft_release(device_, usage);
#endif
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        keyStates_[hidUsage] = false;
    }
    NotifyKeyCallbacks();
}

void MediusDevice::MaskMouseX(bool enable) {
#if MEDIUS_AVAILABLE
    if (!device_) return;
    struct MediusLockTarget target = medius_lock_target_axis(MEDIUS_LOCK_TARGET_KIND_X);
    if (enable) {
        medius_device_lock(device_, target, MEDIUS_DIRECTION_BOTH);
    } else {
        medius_device_unlock(device_, target, MEDIUS_DIRECTION_BOTH);
    }
#endif
}

void MediusDevice::MaskMouseY(bool enable) {
#if MEDIUS_AVAILABLE
    if (!device_) return;
    struct MediusLockTarget target = medius_lock_target_axis(MEDIUS_LOCK_TARGET_KIND_Y);
    if (enable) {
        medius_device_lock(device_, target, MEDIUS_DIRECTION_BOTH);
    } else {
        medius_device_unlock(device_, target, MEDIUS_DIRECTION_BOTH);
    }
#endif
}

void MediusDevice::MaskButton(int buttonId, bool enable) {
#if MEDIUS_AVAILABLE
    if (!device_) return;
    struct MediusUsage usage = medius_usage_button(static_cast<uint8_t>(buttonId));
    if (enable) {
        medius_device_force_release(device_, usage);
    } else {
        medius_device_soft_release(device_, usage);
    }
#endif
}

void MediusDevice::MaskKey(int hidUsage, bool enable) {
#if MEDIUS_AVAILABLE
    if (!device_) return;
    struct MediusUsage usage = medius_usage_key(static_cast<MediusKey>(hidUsage));
    if (enable) {
        medius_device_force_release(device_, usage);
    } else {
        medius_device_soft_release(device_, usage);
    }
#endif
}

void MediusDevice::ResetAll() {
#if MEDIUS_AVAILABLE
    if (!device_) return;
    medius_device_reset(device_);
#endif
}

std::string MediusDevice::QueryVersion() {
#if MEDIUS_AVAILABLE
    if (!device_) return "Not Connected";
    MediusVersion ver{};
    MediusStatus st = medius_device_query_version(device_, &ver);
    if (st == MEDIUS_STATUS_OK) {
        return std::to_string(ver.fw_major) + "." + std::to_string(ver.fw_minor) + "." + std::to_string(ver.fw_patch);
    }
#endif
    return "Unknown";
}

void MediusDevice::AddButtonStateChangeCallback(StateChangeCallback cb) {
    std::lock_guard<std::mutex> lock(cbMutex_);
    buttonCallbacks_.push_back(std::move(cb));
}

void MediusDevice::AddKeyStateChangeCallback(StateChangeCallback cb) {
    std::lock_guard<std::mutex> lock(cbMutex_);
    keyCallbacks_.push_back(std::move(cb));
}

std::map<int, bool> MediusDevice::GetButtonStates() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return buttonStates_;
}

std::map<int, bool> MediusDevice::GetKeyStates() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return keyStates_;
}

void MediusDevice::NotifyButtonCallbacks() {
    std::map<int, bool> states;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        states = buttonStates_;
    }
    std::lock_guard<std::mutex> lock(cbMutex_);
    for (const auto& cb : buttonCallbacks_) cb(states);
}

void MediusDevice::NotifyKeyCallbacks() {
    std::map<int, bool> states;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        states = keyStates_;
    }
    std::lock_guard<std::mutex> lock(cbMutex_);
    for (const auto& cb : keyCallbacks_) cb(states);
}
