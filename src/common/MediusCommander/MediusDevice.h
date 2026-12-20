#pragma once

#include <string>
#include <memory>
#include <functional>
#include <map>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>

// Medius C API v3.5.1 (from libmedius_capi)
// If the library is not available, the stub compiles but does nothing.
#if __has_include("medius.h")
    #define MEDIUS_AVAILABLE 1
    #pragma push_macro("interface")
    #undef interface
    extern "C" {
        #include "medius.h"
    }
    #pragma pop_macro("interface")
#else
    #define MEDIUS_AVAILABLE 0
#endif

namespace spdlog { class logger; }

class MediusDevice {
public:
    using StateChangeCallback = std::function<void(const std::map<int, bool>&)>;

    explicit MediusDevice(spdlog::logger& logger);
    ~MediusDevice();

    MediusDevice(const MediusDevice&) = delete;
    MediusDevice& operator=(const MediusDevice&) = delete;

    // Open the first Medius mouse box found, or a specific port like "COM3".
    void Connect(const std::string& port = "");
    void Disconnect();
    bool IsConnected() const;

    // Mouse movement (relative, counts)
    void MoveRelative(int dx, int dy);

    // Mouse buttons: 0=Left, 1=Right, 2=Middle, 3=Side1, 4=Side2
    void PressButton(int buttonId);
    void ReleaseButton(int buttonId);

    // Keyboard: HID usage codes (e.g. 0x04 = A, 0xE0 = LeftCtrl)
    void PressKey(int hidUsage);
    void ReleaseKey(int hidUsage);

    // Mask input (Lock/Unlock via device lock API)
    void MaskMouseX(bool enable);
    void MaskMouseY(bool enable);
    void MaskButton(int buttonId, bool enable);
    void MaskKey(int hidUsage, bool enable);

    // Reset all overrides
    void ResetAll();

    // Version query
    std::string QueryVersion();

    // Callback support (button/key monitoring via CATCH event stream)
    void AddButtonStateChangeCallback(StateChangeCallback cb);
    void AddKeyStateChangeCallback(StateChangeCallback cb);
    std::map<int, bool> GetButtonStates() const;
    std::map<int, bool> GetKeyStates() const;

private:
#if MEDIUS_AVAILABLE
    struct MediusDevice* device_{nullptr};
    struct MediusEventStream* eventStream_{nullptr};
    std::thread eventThread_;
    std::atomic<bool> eventThreadRunning_{false};

    void StartEventStream();
    void StopEventStream();
    void EventThreadFunc();
    std::string GetLastError();
#else
    void* device_{nullptr};
#endif
    spdlog::logger& logger_;
    std::atomic<bool> connected_{false};

    mutable std::mutex stateMutex_;
    std::map<int, bool> buttonStates_;
    std::map<int, bool> keyStates_;

    std::mutex cbMutex_;
    std::vector<StateChangeCallback> buttonCallbacks_;
    std::vector<StateChangeCallback> keyCallbacks_;

    void NotifyButtonCallbacks();
    void NotifyKeyCallbacks();
};
