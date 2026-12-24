#include "KmBoxDevice.h"
#include "kmboxNet.h"
#include <thread>
#include <chrono>
#include <unordered_map>

// Internal connection data to hide C interface
struct ConnectionData {
    bool initialized = false;
    bool monitoring = false;
    short monitorPort = 0;
};

KmBoxDevice::KmBoxDevice(const Config& config)
    : connectionData_(std::make_unique<ConnectionData>())
    , connected_(false)
    , config_(config) {
}

KmBoxDevice::~KmBoxDevice() {
    try {
        disconnect();
    } catch (...) {
        // Don't throw in destructor
    }
}

KmBoxDevice::KmBoxDevice(KmBoxDevice&& other) noexcept
    : connectionData_(std::move(other.connectionData_))
    , connected_(other.connected_)
    , config_(std::move(other.config_)) {
    other.connected_ = false;
}

KmBoxDevice& KmBoxDevice::operator=(KmBoxDevice&& other) noexcept {
    if (this != &other) {
        disconnect();
        connectionData_ = std::move(other.connectionData_);
        connected_ = other.connected_;
        config_ = std::move(other.config_);
        other.connected_ = false;
    }
    return *this;
}

void KmBoxDevice::connect() {
    if (connected_) return;

    int result = kmNet_init(
        const_cast<char*>(config_.ip.c_str()),
        const_cast<char*>(config_.port.c_str()),
        const_cast<char*>(config_.mac.c_str())
    );

    handleError(result, "connect");

    connected_ = true;
    connectionData_->initialized = true;
}

void KmBoxDevice::disconnect() {
    // Always join the monitor thread, even when the device is already gone.
    // Must not be called from a monitor callback (the thread can't join itself).
    monitorThreadRunning_ = false;
    if (monitorThread_.joinable()) {
        monitorThread_.join();
    }

    if (!connected_) return;

    if (connectionData_->monitoring) {
        try {
            disableMonitoring();
        } catch (const KmBoxException&) {
            // Device unreachable: the local listener is closed either way
        }
        connectionData_->monitoring = false;
    }

    // Release any masks so the physical keyboard/mouse is not left blocked
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (kmNet_unmask_all() == 0) break;
    }

    connected_ = false;
    connectionData_->initialized = false;
}

bool KmBoxDevice::isConnected() const {
    return connected_;
}

void KmBoxDevice::reboot() {
    checkConnection();
    int result = kmNet_reboot();
    handleError(result, "reboot");
    connected_ = false;
    connectionData_->initialized = false;
}

void KmBoxDevice::moveMouseRelative(int deltaX, int deltaY, MoveType type, int timeMs) {
    checkConnection();

    int result;
    switch (type) {
        case MoveType::Instant:
            result = kmNet_mouse_move(static_cast<short>(deltaX), static_cast<short>(deltaY));
            break;
        case MoveType::Auto:
            result = kmNet_mouse_move_auto(deltaX, deltaY, timeMs > 0 ? timeMs : 50);
            break;
        case MoveType::Bezier:
            // For simple bezier, use midpoint control points
            result = kmNet_mouse_move_beizer(deltaX, deltaY, timeMs > 0 ? timeMs : 100,
                                           deltaX / 3, deltaY / 3, deltaX * 2 / 3, deltaY * 2 / 3);
            break;
        default:
            throw KmBoxException("Invalid move type");
    }

    handleError(result, "moveMouseRelative");
}

void KmBoxDevice::moveMouseBezier(int deltaX, int deltaY, int timeMs, int controlX1, int controlY1, int controlX2, int controlY2) {
    checkConnection();
    int result = kmNet_mouse_move_beizer(deltaX, deltaY, timeMs, controlX1, controlY1, controlX2, controlY2);
    handleError(result, "moveMouseBezier");
}

void KmBoxDevice::pressMouseButton(MouseButton button) {
    checkConnection();

    int result;
    switch (button) {
        case MouseButton::Left:
            result = kmNet_mouse_left(1);
            break;
        case MouseButton::Right:
            result = kmNet_mouse_right(1);
            break;
        case MouseButton::Middle:
            result = kmNet_mouse_middle(1);
            break;
        default:
            throw KmBoxException("Unsupported mouse button for press operation");
    }

    handleError(result, "pressMouseButton");
}

void KmBoxDevice::releaseMouseButton(MouseButton button) {
    checkConnection();

    int result;
    switch (button) {
        case MouseButton::Left:
            result = kmNet_mouse_left(0);
            break;
        case MouseButton::Right:
            result = kmNet_mouse_right(0);
            break;
        case MouseButton::Middle:
            result = kmNet_mouse_middle(0);
            break;
        default:
            throw KmBoxException("Unsupported mouse button for release operation");
    }

    handleError(result, "releaseMouseButton");
}

void KmBoxDevice::clickMouseButton(MouseButton button, int holdTimeMs) {
    pressMouseButton(button);
    if (holdTimeMs > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(holdTimeMs));
    }
    releaseMouseButton(button);
}

void KmBoxDevice::scrollWheel(int wheelDelta) {
    checkConnection();
    int result = kmNet_mouse_wheel(wheelDelta);
    handleError(result, "scrollWheel");
}

void KmBoxDevice::mouseAll(int buttons, int deltaX, int deltaY, int wheelDelta) {
    checkConnection();
    int result = kmNet_mouse_all(buttons, deltaX, deltaY, wheelDelta);
    handleError(result, "mouseAll");
}

void KmBoxDevice::pressKey(int virtualKey) {
    checkConnection();
    int result = kmNet_keydown(virtualKey);
    handleError(result, "pressKey");
}

void KmBoxDevice::releaseKey(int virtualKey) {
    checkConnection();
    int result = kmNet_keyup(virtualKey);
    handleError(result, "releaseKey");
}

void KmBoxDevice::pressAndReleaseKey(int virtualKey, int holdTimeMs) {
    pressKey(virtualKey);
    if (holdTimeMs > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(holdTimeMs));
    }
    releaseKey(virtualKey);
}

void KmBoxDevice::enableMonitoring(short port) {
    checkConnection();
    int result = kmNet_monitor(port);
    // The device may already be streaming even though the local listener failed (port in use)
    if (result != 0) kmNet_monitor(0);
    handleError(result, "enableMonitoring");

    connectionData_->monitoring = true;
    connectionData_->monitorPort = port;
}

void KmBoxDevice::disableMonitoring() {
    if (!connectionData_->monitoring) return;

    checkConnection();
    int result = kmNet_monitor(0);  // 0 disables monitoring
    handleError(result, "disableMonitoring");

    connectionData_->monitoring = false;
    connectionData_->monitorPort = 0;
}

bool KmBoxDevice::isMouseButtonPressed(MouseButton button) const {
    if (!connectionData_->monitoring) {
        throw KmBoxException("Monitoring not enabled. Call enableMonitoring() first.");
    }

    switch (button) {
        case MouseButton::Left:
            return kmNet_monitor_mouse_left() == 1;
        case MouseButton::Right:
            return kmNet_monitor_mouse_right() == 1;
        case MouseButton::Middle:
            return kmNet_monitor_mouse_middle() == 1;
        case MouseButton::Side1:
            return kmNet_monitor_mouse_side1() == 1;
        case MouseButton::Side2:
            return kmNet_monitor_mouse_side2() == 1;
        default:
            return false;
    }
}

bool KmBoxDevice::isKeyPressed(int virtualKey) const {
    if (!connectionData_->monitoring) {
        throw KmBoxException("Monitoring not enabled. Call enableMonitoring() first.");
    }

    return kmNet_monitor_keyboard(static_cast<short>(virtualKey)) == 1;
}

void KmBoxDevice::maskMouseButton(MouseButton button, bool enable) {
    checkConnection();

    int result;
    switch (button) {
        case MouseButton::Left:
            result = kmNet_mask_mouse_left(enable ? 1 : 0);
            break;
        case MouseButton::Right:
            result = kmNet_mask_mouse_right(enable ? 1 : 0);
            break;
        case MouseButton::Middle:
            result = kmNet_mask_mouse_middle(enable ? 1 : 0);
            break;
        case MouseButton::Side1:
            result = kmNet_mask_mouse_side1(enable ? 1 : 0);
            break;
        case MouseButton::Side2:
            result = kmNet_mask_mouse_side2(enable ? 1 : 0);
            break;
        default:
            throw KmBoxException("Invalid mouse button for masking");
    }

    handleError(result, "maskMouseButton");
}

void KmBoxDevice::maskMouseX(bool state) {
    checkConnection();

    int result = kmNet_mask_mouse_x(state);
    handleError(result, "maskMouseAxis X");
}
void KmBoxDevice::maskMouseY(bool state) {
    checkConnection();

    int result = kmNet_mask_mouse_y(state);
    handleError(result, "maskMouseAxis X");
}

void KmBoxDevice::maskMouseWheel(bool enable) {
    checkConnection();
    int result = kmNet_mask_mouse_wheel(enable ? 1 : 0);
    handleError(result, "maskMouseWheel");
}

void KmBoxDevice::maskKey(int virtualKey) {
    checkConnection();
    int result = kmNet_mask_keyboard(static_cast<short>(virtualKey));
    handleError(result, "maskKey");
}

void KmBoxDevice::unmaskKey(int virtualKey) {
    checkConnection();
    int result = kmNet_unmask_keyboard(static_cast<short>(virtualKey));
    handleError(result, "unmaskKey");
}

void KmBoxDevice::unmaskAll() {
    checkConnection();
    int result = kmNet_unmask_all();
    handleError(result, "unmaskAll");
}

void KmBoxDevice::setLcdColor(unsigned short rgb565) {
    checkConnection();
    int result = kmNet_lcd_color(rgb565);
    handleError(result, "setLcdColor");
}

void KmBoxDevice::displayLcdPicture(unsigned char* buffer128x160) {
    checkConnection();
    int result = kmNet_lcd_picture(buffer128x160);
    handleError(result, "displayLcdPicture");
}

void KmBoxDevice::displayLcdPictureBottom(unsigned char* buffer128x80) {
    checkConnection();
    int result = kmNet_lcd_picture_bottom(buffer128x80);
    handleError(result, "displayLcdPictureBottom");
}

std::string KmBoxDevice::getErrorMessage(int errorCode) {
    static const std::unordered_map<int, std::string> errorMessages = {
        {-9000, "Failed to create socket"},
        {-8999, "Socket version error"},
        {-8998, "Socket send error"},
        {-8997, "Socket receive timeout"},
        {-8996, "Command error"},
        {-8995, "Timestamp error"},
        {-8994, "Invalid IP address, port or MAC"},
        {0, "Success"},
        {1, "USB device send timeout"}
    };

    auto it = errorMessages.find(errorCode);
    if (it != errorMessages.end()) {
        return it->second;
    }

    return "Unknown error code: " + std::to_string(errorCode);
}

void KmBoxDevice::checkConnection() const {
    if (!connected_) {
        throw KmBoxException("Device not connected. Call connect() first.");
    }
}

void KmBoxDevice::handleError(int result, const std::string& operation) const {
    if (result != 0) {
        std::string message = "Operation '" + operation + "' failed: " + getErrorMessage(result);
        throw KmBoxException(message, result);
    }
}

// Callback support implementation
void KmBoxDevice::AddButtonStateChangeCallback(StateChangeCallback callback) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    buttonCallbacks_.push_back(callback);
}

void KmBoxDevice::AddKeyStateChangeCallback(StateChangeCallback callback) {
    std::lock_guard<std::mutex> lock(stateMutex_);
    keyCallbacks_.push_back(callback);
}

void KmBoxDevice::startMonitoringThread(short port) {
    if (monitorThreadRunning_) return;

    // Enable monitoring first
    enableMonitoring(port);

    monitorThreadRunning_ = true;
    monitorThread_ = std::thread(&KmBoxDevice::monitorThreadFunction, this);
}

void KmBoxDevice::stopMonitoringThread() {
    if (!monitorThreadRunning_) return;

    monitorThreadRunning_ = false;
    if (monitorThread_.joinable()) {
        monitorThread_.join();
    }

    disableMonitoring();
}

std::map<int, bool> KmBoxDevice::GetButtonStates() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return currentButtonStates_;
}

std::map<int, bool> KmBoxDevice::GetKeyStates() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return currentKeyStates_;
}

void KmBoxDevice::monitorThreadFunction() {
    // Map button bits to button IDs (matching Kmbox convention)
    const std::map<MouseButton, int> buttonMap = {
        {MouseButton::Left, 0},
        {MouseButton::Right, 1},
        {MouseButton::Middle, 2},
        {MouseButton::Side1, 3},
        {MouseButton::Side2, 4}
    };

    while (monitorThreadRunning_) {
        try {
            // Check mouse button states
            std::map<int, bool> newButtonStates;
            for (const auto& [button, id] : buttonMap) {
                bool pressed = isMouseButtonPressed(button);
                newButtonStates[id] = pressed;
            }

            // Check if button states changed
            std::vector<StateChangeCallback> buttonCallbacks;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                if (newButtonStates != currentButtonStates_) {
                    currentButtonStates_ = newButtonStates;
                    buttonCallbacks = buttonCallbacks_;
                }
            }
            // Notify all button callbacks (outside the lock)
            for (const auto& callback : buttonCallbacks) {
                if (callback) {
                    callback(newButtonStates);
                }
            }

            // Check key states (common keys)
            std::map<int, bool> newKeyStates;
            // Check common keys (A-Z, 0-9, etc.)
            for (int key = 0x04; key <= 0x65; ++key) {  // HID usage codes: letters, digits, space, arrows, etc.
                bool pressed = isKeyPressed(key);
                if (pressed) {
                    newKeyStates[key] = true;
                }
            }

            // Check if key states changed
            std::vector<StateChangeCallback> keyCallbacks;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                if (newKeyStates != currentKeyStates_) {
                    currentKeyStates_ = newKeyStates;
                    keyCallbacks = keyCallbacks_;
                }
            }
            // Notify all key callbacks (outside the lock)
            for (const auto& callback : keyCallbacks) {
                if (callback) {
                    callback(newKeyStates);
                }
            }

        } catch (const std::exception&) {
            // Ignore monitoring errors in thread
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(5));  // Poll every 5ms
    }
}