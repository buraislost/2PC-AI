#pragma once

#include "WindowsHeaders.h"
#include <string>
#include <vector>
#include <memory>
#include <thread>
#include <atomic>
#include <map>
#include <mutex>
#include <queue>
#include <functional>
#include <future>
#include <boost/asio.hpp>
#include <spdlog/spdlog.h>

struct CommandItem {
    enum class Type { Write, SleepMs, SleepUs };
    Type type;
    std::string data; // Used for Write commands
    int duration = 0; // Duration for sleep commands
    std::chrono::milliseconds timeout = std::chrono::milliseconds(100); // Command timeout
};

struct KmboxFound {
    std::string port;
    unsigned int baud;
    std::string version;
};

class Kmbox {
public:
    explicit Kmbox(spdlog::logger& logger);
    ~Kmbox();

    void Initialize();

    // Constants
    static constexpr const char* CMD_TERMINATOR = "\r\n";

    // Static utility functions
    static std::optional<KmboxFound> FindDevice(spdlog::logger& logger);
    static void ConfigurePort(spdlog::logger& logger, boost::asio::serial_port& sp, unsigned int baud);

    // Device operations
    void Disconnect(); // Properly close connection and stop listener
    std::string Version() const;
    std::future<void> LockButtonAsync(const std::string& button, bool state);
    std::future<void> LockKeyAsync(const int& key, bool state);
    std::future<void> LockMxAsync(bool state);
    std::future<void> LockMyAsync(bool state);
    std::future<void> FlickMoveAsync(int x, int y);
    std::future<void> BatchLockMovingKeysAsync(bool state);
    std::future<void> MoveAsync(int x, int y);
    std::future<void> BulkMoveAsync(const std::vector<std::pair<int, int>>& moves);
    std::future<void> LeftAsync(bool state);
    std::future<void> RightAsync(bool state);
    std::future<void> WriteLineOnlyAsync(const std::string& cmd);
    std::future<std::string> WriteLineAndReadLine(const std::string& cmd);
    std::string WriteLineAndReadLineSync(const std::string& cmd, int timeout_ms);

    // Synchronous versions
    void MoveSync(int x, int y);
    void FlickMoveSync(int x, int y);

    std::map<int, bool> GetButtonStates() const;

    // Callback for button state changes
    using ButtonStateChangeCallback = std::function<void(const std::map<int, bool>&)>;
    void AddButtonStateChangeCallback(ButtonStateChangeCallback callback);
    void RemoveAllButtonStateChangeCallbacks();

    // Callback for keyboard key state changes
    using KeyStateChangeCallback = std::function<void(const std::map<int, bool>&)>;
    void AddKeyStateChangeCallback(KeyStateChangeCallback callback);
    void RemoveAllKeyStateChangeCallbacks();

    // Callback for mouse axis state changes (movement + scroll)
    struct AxisState {
        std::chrono::steady_clock::time_point time;  // Timestamp when received from serial
        int x = 0;      // Horizontal movement (positive = right, negative = left)
        int y = 0;      // Vertical movement (positive = down, negative = up)
        int scroll = 0;  // Scroll amount (positive = up, negative = down)
    };
    using AxisStateChangeCallback = std::function<void(const AxisState&)>;
    void AddAxisStateChangeCallback(AxisStateChangeCallback callback);
    void RemoveAllAxisStateChangeCallbacks();

    // Get current key states
    std::map<int, bool> GetKeyStates() const;

private:
    struct Command {
        std::vector<CommandItem> items;
        std::shared_ptr<std::promise<void>> promise;
    };

    // Internal methods
    void StartListener();
    void StopListener();
    void AsyncRead();
    void ProcessReadBuffer(std::size_t bytes_transferred);
    void ProcessBinaryData(const std::vector<uint8_t>& data);
    void HandleButtonMask(uint8_t mask);
    std::string ProcessEcho(const std::string& echo);
    // fromCompletion is true when called from the completion handler of the operation in flight.
    void ProcessCommandQueue(bool fromCompletion = false);
    // Remove queued commands whose single Write item starts with `prefix`.
    // Must be called with queue_mutex_ held. Stale promises are fulfilled.
    void RemoveStaleCommands(const std::string& prefix);
    bool SwitchBaud(unsigned int new_baud);
    void Write(const std::string& msg);

    // Line-based message processing (Ferrum protocol)
    void ProcessLine(const std::string& line);
    void ProcessButtonStateLine(const std::string& line);
    void ProcessKeyStateLine(const std::string& line);
    void ProcessParsedKeyStates(const std::vector<int>& key_values);
    void ProcessAxisStateLine(const std::string& line);
    void NotifyAxisStateChangeCallbacks(const AxisState& state);

    // Button and key state management
    void ResetAllButtons();
    void ResetAllKeys();
    void ProcessButtonStates(uint8_t button_mask);
    std::string GetButtonName(int button_id) const;
    void NotifyStateChangeCallbacks();
    void NotifyKeyStateChangeCallbacks();
    std::map<int, bool> GetCurrentButtonStates() const;
    std::map<int, bool> GetCurrentKeyStates() const;

    // Members
    spdlog::logger& logger_;
    std::string port_;
    unsigned int baud_;
    std::string version_;
    boost::asio::io_context io_;
    std::unique_ptr<boost::asio::serial_port> serial_;

    // Mouse button state management
    std::map<int, bool> button_states_ = { // Button IDs 0-4
        {0, false},
        {1, false},
        {2, false},
        {3, false},
        {4, false}
    };
    mutable std::mutex button_states_mutex_; // Protects button_states_
    std::vector<ButtonStateChangeCallback> state_change_callbacks_;
    std::mutex callbacks_mutex_; // Protects state_change_callbacks_

    // Keyboard key state management
    std::map<int, bool> key_states_;
    mutable std::mutex key_states_mutex_; // Protects key_states_
    std::vector<KeyStateChangeCallback> key_state_change_callbacks_;
    std::mutex key_callbacks_mutex_; // Protects key_state_change_callbacks_

    // Mouse axis state management
    std::vector<AxisStateChangeCallback> axis_state_change_callbacks_;
    std::mutex axis_callbacks_mutex_; // Protects axis_state_change_callbacks_

    // Serial communication
    std::queue<Command> command_queue_;
    std::mutex queue_mutex_; // Protects command_queue_ and queue_busy_
    bool queue_busy_ = false; // A write or sleep is outstanding; only its completion handler chains the next item
    boost::asio::streambuf read_buffer_;
    std::thread listener_thread_;
    std::atomic<bool> running_{false};
};
