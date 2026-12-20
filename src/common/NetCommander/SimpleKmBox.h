#pragma once

#include "KmBoxDevice.h"
#include <memory>

// Simplified interface for common operations
class SimpleKmBox {
public:
    // Easy initialization
    static std::unique_ptr<SimpleKmBox> create(const std::string& ip, const std::string& port, const std::string& mac);

    explicit SimpleKmBox(std::unique_ptr<KmBoxDevice> device);

    // Connection
    void connect() { device_->connect(); }
    void disconnect() { device_->disconnect(); }
    bool isConnected() const { return device_->isConnected(); }

    // Simple mouse operations
    void moveInstant(int deltaX, int deltaY) {
        device_->moveMouseRelative(deltaX, deltaY, KmBoxDevice::MoveType::Instant);
    }

    void moveSmooth(int deltaX, int deltaY, int timeMs = 100) {
        device_->moveMouseRelative(deltaX, deltaY, KmBoxDevice::MoveType::Auto, timeMs);
    }

    void moveBezier(int deltaX, int deltaY, int timeMs = 200) {
        device_->moveMouseRelative(deltaX, deltaY, KmBoxDevice::MoveType::Bezier, timeMs);
    }

    void leftClick(int holdMs = 50) {
        device_->clickMouseButton(KmBoxDevice::MouseButton::Left, holdMs);
    }

    void rightClick(int holdMs = 50) {
        device_->clickMouseButton(KmBoxDevice::MouseButton::Right, holdMs);
    }

    void middleClick(int holdMs = 50) {
        device_->clickMouseButton(KmBoxDevice::MouseButton::Middle, holdMs);
    }

    void scroll(int delta) {
        device_->scrollWheel(delta);
    }

    // Simple keyboard operations
    void pressKey(int key, int holdMs = 50) {
        device_->pressAndReleaseKey(key, holdMs);
    }

    void holdKey(int key) {
        device_->pressKey(key);
    }

    void releaseKey(int key) {
        device_->releaseKey(key);
    }

    // Monitoring shortcuts
    void startMonitoring(short port = 12345) {
        device_->enableMonitoring(port);
    }

    void stopMonitoring() {
        device_->disableMonitoring();
    }

    bool isLeftPressed() const {
        return device_->isMouseButtonPressed(KmBoxDevice::MouseButton::Left);
    }

    bool isRightPressed() const {
        return device_->isMouseButtonPressed(KmBoxDevice::MouseButton::Right);
    }

    // Access underlying device for advanced operations
    KmBoxDevice* getDevice() { return device_.get(); }
    const KmBoxDevice* getDevice() const { return device_.get(); }

private:
    std::unique_ptr<KmBoxDevice> device_;
};

inline std::unique_ptr<SimpleKmBox> SimpleKmBox::create(const std::string& ip, const std::string& port, const std::string& mac) {
    auto device = createKmBoxDevice(ip, port, mac);
    return std::make_unique<SimpleKmBox>(std::move(device));
}