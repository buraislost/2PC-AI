#pragma once

#include <string>
#include <memory>
#include <stdexcept>
#include <functional>
#include <map>
#include <vector>
#include <thread>
#include <atomic>

// Forward declarations to avoid exposing C interface
struct ConnectionData;

class KmBoxException : public std::runtime_error {
public:
    explicit KmBoxException(const std::string& message, int errorCode = 0)
        : std::runtime_error(message), errorCode_(errorCode) {}

    int getErrorCode() const { return errorCode_; }

private:
    int errorCode_;
};

class KmBoxDevice {
public:
    struct Config {
        std::string ip;
        std::string port;
        std::string mac;
    };

    enum class MouseButton {
        Left = 0x01,
        Right = 0x02,
        Middle = 0x04,
        Side1 = 0x08,
        Side2 = 0x10
    };

    enum class Key {
        A = 4,
        S = 22,
        D = 7,
        W = 26,
        SPACE = 44,
    };

    enum class MoveType {
        Instant,        // Direct movement, fastest
        Auto,           // Smooth movement simulation
        Bezier          // Bezier curve movement
    };

    // Callback types for state changes
    using StateChangeCallback = std::function<void(const std::map<int, bool>&)>;

    // Constructor & Destructor
    explicit KmBoxDevice(const Config& config);
    ~KmBoxDevice();

    // Non-copyable but moveable
    KmBoxDevice(const KmBoxDevice&) = delete;
    KmBoxDevice& operator=(const KmBoxDevice&) = delete;
    KmBoxDevice(KmBoxDevice&& other) noexcept;
    KmBoxDevice& operator=(KmBoxDevice&& other) noexcept;

    // Connection management
    void connect();
    void disconnect();
    bool isConnected() const;
    void reboot();

    // Mouse operations
    void moveMouseRelative(int deltaX, int deltaY, MoveType type = MoveType::Instant, int timeMs = 0);
    void moveMouseBezier(int deltaX, int deltaY, int timeMs, int controlX1, int controlY1, int controlX2, int controlY2);
    void pressMouseButton(MouseButton button);
    void releaseMouseButton(MouseButton button);
    void clickMouseButton(MouseButton button, int holdTimeMs = 50);
    void scrollWheel(int wheelDelta);
    void mouseAll(int buttons, int deltaX, int deltaY, int wheelDelta);

    // Keyboard operations
    void pressKey(int virtualKey);
    void releaseKey(int virtualKey);
    void pressAndReleaseKey(int virtualKey, int holdTimeMs = 50);

    // Monitoring (requires port setup)
    void enableMonitoring(short port);
    void disableMonitoring();
    bool isMouseButtonPressed(MouseButton button) const;
    bool isKeyPressed(int virtualKey) const;

    // Callback support
    void AddButtonStateChangeCallback(StateChangeCallback callback);
    void AddKeyStateChangeCallback(StateChangeCallback callback);
    void startMonitoringThread(short port = 12345);
    void stopMonitoringThread();
    std::map<int, bool> GetButtonStates() const;
    std::map<int, bool> GetKeyStates() const;

    // Input masking/blocking
    void maskMouseButton(MouseButton button, bool enable);
    void maskMouseX(bool state);
    void maskMouseY(bool state);
    void maskMouseWheel(bool enable);
    void maskKey(int virtualKey);
    void unmaskKey(int virtualKey);
    void unmaskAll();

    // Configuration
    void setNetworkConfig(const std::string& ip, unsigned short port);
    void enableDebug(short port, bool enable);

    // Display operations
    void setLcdColor(unsigned short rgb565);
    void displayLcdPicture(unsigned char* buffer128x160);
    void displayLcdPictureBottom(unsigned char* buffer128x80);

    // Utility methods
    static std::string getErrorMessage(int errorCode);

private:
    void checkConnection() const;
    void handleError(int result, const std::string& operation) const;
    void monitorThreadFunction();

    std::unique_ptr<ConnectionData> connectionData_;
    bool connected_;
    Config config_;

    // Callback support
    std::vector<StateChangeCallback> buttonCallbacks_;
    std::vector<StateChangeCallback> keyCallbacks_;
    std::thread monitorThread_;
    std::atomic<bool> monitorThreadRunning_{false};
    mutable std::map<int, bool> currentButtonStates_;
    mutable std::map<int, bool> currentKeyStates_;
};

// Convenience function for easy initialization
inline std::unique_ptr<KmBoxDevice> createKmBoxDevice(const std::string& ip, const std::string& port, const std::string& mac) {
    return std::make_unique<KmBoxDevice>(KmBoxDevice::Config{ip, port, mac});
}