#include "Kmbox.h"
#include <thread>
#include <chrono>
#include <optional>
#include <unordered_map>
#include <sstream>
#include <set>
#include <boost/asio.hpp>
#include <fmt/format.h>

#ifdef _WIN32
#include <windows.h>
static void SetSerialTimeouts(boost::asio::serial_port& sp, DWORD interval = 50, DWORD const_ms = 50, DWORD mult_ms = 10) {
    COMMTIMEOUTS t = {interval, const_ms, mult_ms, 50, 10};
    SetCommTimeouts(sp.native_handle(), &t);
}
#endif

static const uint8_t kmbox_baud_switch_cmd[] = {0xDE, 0xAD, 0x05, 0x00, 0xA5, 0x00, 0x09, 0x3D, 0x00};

void Kmbox::ConfigurePort(spdlog::logger& logger, boost::asio::serial_port& sp, unsigned int baud) {
    logger.debug("Configuring port at baud={}", baud);
    sp.set_option(boost::asio::serial_port_base::baud_rate(baud));
    sp.set_option(boost::asio::serial_port_base::character_size(8));
    sp.set_option(boost::asio::serial_port_base::parity(boost::asio::serial_port_base::parity::none));
    sp.set_option(boost::asio::serial_port_base::stop_bits(boost::asio::serial_port_base::stop_bits::one));
    sp.set_option(boost::asio::serial_port_base::flow_control(boost::asio::serial_port_base::flow_control::none));
#ifdef _WIN32
    SetSerialTimeouts(sp);
#endif
}

static bool ReadSerialLine(spdlog::logger& logger, boost::asio::serial_port& sp, std::string& out, int timeout_ms = 100) {
    out.clear();
    char c = 0;
    auto start = std::chrono::steady_clock::now();

    while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(timeout_ms)) {
        boost::system::error_code ec;
        size_t n = sp.read_some(boost::asio::buffer(&c, 1), ec);
        if (!ec && n > 0) {
            if (c == '\n') {
                logger.debug("Received line: '{}'", out);
                return true;
            }
            if (c != '\r' && c != '\0') out += c;
        } else if (ec) {
            logger.error("Serial read error: {}", ec.message());
            return false;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    logger.debug("Read timeout");
    return false;
}

static std::string TryKmVersion(spdlog::logger& logger, const std::string& port, unsigned int baud) {
    boost::asio::io_context ctx;
    boost::asio::serial_port sp(ctx);
    try {
        logger.debug("Trying {}@{}...", port, baud);
        sp.open(port);
        Kmbox::ConfigurePort(logger, sp, baud);
        std::string cmd = "km.version()" + std::string(Kmbox::CMD_TERMINATOR);
        boost::asio::write(sp, boost::asio::buffer(cmd));
        logger.debug("Sent km.version()");

        std::string echo, reply;
        if (!ReadSerialLine(logger, sp, echo, 200)) return "";
        logger.debug("Got echo: {}", echo);

        if (echo == "km.version()") {
            if (ReadSerialLine(logger, sp, reply, 200)) {
                logger.debug("Got reply: {}", reply);
                return reply;
            }
            return "";
        }
        return echo; // Echo might be the response for some devices
    } catch (const std::exception& e) {
        logger.error("Exception in TryKmVersion: {}", e.what());
        return "";
    }
}

#ifdef _WIN32
static bool IsPortAccessible(const std::string& port) {
    HANDLE hPort = CreateFileA(port.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hPort == INVALID_HANDLE_VALUE) return false;
    CloseHandle(hPort);
    return true;
}
#endif

std::optional<KmboxFound> Kmbox::FindDevice(spdlog::logger& logger) {
    logger.info("Scanning COM ports...");
    for (int i = 1; i <= 32; ++i) {
        std::string port = "\\\\.\\COM" + std::to_string(i);
#ifdef _WIN32
        if (!IsPortAccessible(port)) continue;
#endif
        for (unsigned int baud : {115200, 4000000}) {
            std::string ver = TryKmVersion(logger, port, baud);
            if (!ver.empty()) {
                logger.debug("Found device @{}", baud);
                return KmboxFound{port, baud, ver};
            }
        }
    }
    logger.error("No devices found");
    return std::nullopt;
}

Kmbox::Kmbox(spdlog::logger& logger) : logger_(logger) {}

Kmbox::~Kmbox() {
    StopListener();
    if (serial_ && serial_->is_open()) serial_->close();
    // Don't block on thread join - let it finish naturally
    if (listener_thread_.joinable()) listener_thread_.join();
}

void Kmbox::Initialize() {
    auto dev = FindDevice(logger_);
    if (!dev) throw std::runtime_error("No Kmbox device found");

    port_ = dev->port;
    baud_ = dev->baud;
    version_ = dev->version;
    logger_.debug("Selected device: {}@{}", port_, baud_);

    serial_ = std::make_unique<boost::asio::serial_port>(io_);
    serial_->open(port_);
    ConfigurePort(logger_, *serial_, baud_);

    if ((version_.find("Ferrum") != std::string::npos || version_ == "km.MAKCU") && baud_ == 115200) {
        if (SwitchBaud(4000000)) {
            logger_.info("Switched to 4000000 baud");
        }
    }

    StartListener();
    Write("km.buttons(1,1)\r"); // Enable buttons synchronously
    Write("km.buttons(1)\r"); // Enable buttons synchronously
    Write("km.keys(1)\r"); // Enable keys synchronously
    Write("km.axes(1)\r"); // Enable axis state change callback
}

void Kmbox::Disconnect() {
    logger_.info("Disconnecting Kmbox device...");
    StopListener();

    // Quick non-blocking serial port close
    try {
        if (serial_ && serial_->is_open()) {
            serial_->close();
            logger_.debug("Serial port closed");
        }
    } catch (const std::exception& e) {
        logger_.debug("Exception during serial close: {}", e.what());
    }

    // Clear all state
    port_.clear();
    version_.clear();
    baud_ = 0;
}

bool Kmbox::SwitchBaud(unsigned int new_baud) {
    if (version_ == "km.MAKCU") {
        boost::asio::write(*serial_, boost::asio::buffer(kmbox_baud_switch_cmd, sizeof(kmbox_baud_switch_cmd)));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    serial_->set_option(boost::asio::serial_port_base::baud_rate(new_baud));
    version_ = WriteLineAndReadLineSync("km.version()", 500);
    baud_ = new_baud;
    return true;
}

void Kmbox::StartListener() {
    running_ = true;
    listener_thread_ = std::thread([this]() {
        io_.restart();
        AsyncRead();
        io_.run();
    });
}

void Kmbox::StopListener() {
    running_ = false;

    // Use async stop to avoid blocking
    try {
        if (serial_ && serial_->is_open()) {
            serial_->cancel();
        }
        // Post a stop command to the io_context to avoid blocking
        boost::asio::post(io_, [this]() {
            io_.stop();
        });
    } catch (const std::exception& e) {
        logger_.debug("Exception during StopListener: {}", e.what());
        // Force stop if async fails
        io_.stop();
    }
}

void Kmbox::AsyncRead() {
    if (!running_) return;
    // Read until ">>> " prompt (Kmbox protocol ends each message with this)
    boost::asio::async_read_until(*serial_, read_buffer_, ">>> ",
        [this](const boost::system::error_code& ec, std::size_t bytes_transferred) {
            if (!ec && bytes_transferred > 0) {
                ProcessReadBuffer(bytes_transferred);
            } else if (ec) {
                logger_.error("Async read error: {}", ec.message());
                running_ = false;
            }
            if (running_) AsyncRead();
        });
}

void Kmbox::ProcessReadBuffer(std::size_t bytes_transferred) {
    // Extract binary data from the buffer
    std::vector<uint8_t> data(bytes_transferred);
    std::istream stream(&read_buffer_);
    stream.read(reinterpret_cast<char*>(data.data()), bytes_transferred);

    ProcessBinaryData(data);
}

void Kmbox::ProcessBinaryData(const std::vector<uint8_t>& data) {
    // Strip trailing ">>> " suffix (0x3E 0x3E 0x3E 0x20) that ends each message
    std::vector<uint8_t> processed_data = data;
    if (data.size() >= 4) {
        size_t suffix_pos = data.size() - 4;
        if (data[suffix_pos] == 0x3E && data[suffix_pos+1] == 0x3E &&
            data[suffix_pos+2] == 0x3E && data[suffix_pos+3] == 0x20) {
            processed_data = std::vector<uint8_t>(data.begin(), data.begin() + suffix_pos);
        }
    }

    // CRITICAL: Implement Python's ignore sequence mechanism
    // After \r (0x0D), the kmbox sends 5 garbage bytes before >>>
    // We need to strip these to avoid corrupting button states
    size_t cr_pos = std::string::npos;
    for (size_t i = 0; i < processed_data.size(); ++i) {
        if (processed_data[i] == 0x0D) {  // \r
            cr_pos = i;
            break;
        }
    }

    // If we found \r, truncate at that position (ignore the 5 bytes after it)
    if (cr_pos != std::string::npos) {
        processed_data.resize(cr_pos);
        // IMPORTANT: Don't strip \n after truncating at \r!
        // Everything after \r is already removed, and the button mask might BE 0x0A (\n)!
    } else {
        // Only strip \n if we didn't find \r (unlikely edge case for text commands)
        while (!processed_data.empty() && processed_data.back() == '\n') {
            processed_data.pop_back();
        }
    }

    // Check for button state message: "km." followed by a single button mask byte
    if (processed_data.size() >= 4 && processed_data[0] == 0x6B && processed_data[1] == 0x6D && processed_data[2] == 0x2E) {
        // Check if this looks like a button state message (km. + 1 byte, may not have complete \r\n)
        if (processed_data.size() >= 4 && processed_data.size() <= 6) {
            // Check that it's not a longer text command by looking for alphanumeric chars after position 4
            bool isTextCommand = false;
            for (size_t i = 4; i < processed_data.size(); ++i) {
                uint8_t byte = processed_data[i];
                // Skip \r\n terminators
                if (byte == 0x0D || byte == 0x0A) continue;
                // If we find alphanumeric characters, it's likely a text command
                if ((byte >= 0x30 && byte <= 0x39) ||  // 0-9
                    (byte >= 0x41 && byte <= 0x5A) ||  // A-Z
                    (byte >= 0x61 && byte <= 0x7A) ||  // a-z
                    byte == 0x28 || byte == 0x29) {    // ( )
                    isTextCommand = true;
                    break;
                }
            }

            if (!isTextCommand) {
                // FERRUM PROTOCOL: "km." followed by single byte button mask
                uint8_t button_mask = processed_data[3]; // The byte after "km."
                ProcessButtonStates(button_mask);
                return;
            }
        }
        // Otherwise it's a text command like "km.move(-7,0)" - ignore it
    }

    // Check for text-based messages - convert binary to string for parsing
    std::string data_str(processed_data.begin(), processed_data.end());
    if (data_str.length() >= 4 && data_str.substr(0, 4) == "Keys") {
        ProcessKeyStateLine(data_str);
        return;
    }
    if (data_str.length() >= 4 && data_str.substr(0, 4) == "Axes") {
        ProcessAxisStateLine(data_str);
        return;
    }
}

void Kmbox::ProcessLine(const std::string& line) {
    // Skip empty lines
    if (line.empty()) {
        return;
    }

    // FERRUM PROTOCOL: Parse button and key state messages
    if (line.length() >= 2 && line.substr(0, 2) == "km") {
        // Mouse button state message: "km" followed by button data
        ProcessButtonStateLine(line);
    }
    else if (line.length() >= 4 && line.substr(0, 4) == "Keys") {
        // Keyboard key state message: "Keys(x,x,x)" format
        ProcessKeyStateLine(line);
    }
    else if (line.length() >= 4 && line.substr(0, 4) == "Axes") {
        // Mouse axis state message: "Axes(x,y,scroll)" format
        ProcessAxisStateLine(line);
    }
    // Ignore other lines (commands, responses, etc.)
}


void Kmbox::ProcessButtonStateLine(const std::string& line) {
    logger_.trace("Processing button state line: '{}'", line);

    // FERRUM PROTOCOL: "km" prefix indicates button state
    // Extract button data after "km" prefix
    if (line.length() > 2) {
        std::string button_data = line.substr(2);

        // Parse button data based on Ferrum documentation format
        // This could be various formats like button masks or individual button states
        try {
            // For now, assume simple numeric format after "km"
            if (!button_data.empty() && std::isdigit(button_data[0])) {
                int button_mask = std::stoi(button_data);
                ProcessButtonStates(static_cast<uint8_t>(button_mask));
            }
        } catch (const std::exception& e) {
            logger_.warn("Failed to parse button data '{}': {}", button_data, e.what());
        }
    }
}


void Kmbox::ResetAllButtons() {
    logger_.trace("Resetting all mouse buttons (0x00 command)");

    // Update internal state
    {
        std::lock_guard<std::mutex> lock(button_states_mutex_);
        for (int i = 0; i < 5; ++i) {
            button_states_[i] = false;
        }
    }

    // Notify callbacks of state change
    NotifyStateChangeCallbacks();
}

void Kmbox::ProcessButtonStates(uint8_t button_mask) {
    bool any_change = false;

    // Check each button bit for state changes
    {
        std::lock_guard<std::mutex> lock(button_states_mutex_);
        for (int button_id = 0; button_id < 5; ++button_id) {
            bool is_pressed = (button_mask & (1 << button_id)) != 0;

            if (is_pressed != button_states_[button_id]) {
                button_states_[button_id] = is_pressed;
                any_change = true;
            }
        }
    }

    // Notify callbacks if any button state changed
    if (any_change) {
        NotifyStateChangeCallbacks();
    }
}

std::string Kmbox::GetButtonName(int button_id) const {
    static const std::array<std::string, 5> button_names = {
        "LEFT", "RIGHT", "MIDDLE", "MOUSE4", "MOUSE5"
    };

    if (button_id >= 0 && button_id < 5) {
        return button_names[button_id];
    }
    return "UNKNOWN";
}

void Kmbox::NotifyStateChangeCallbacks() {
    // Get current state snapshot (thread-safe)
    std::map<int, bool> current_states = GetCurrentButtonStates();

    // Notify all registered callbacks
    {
        std::lock_guard<std::mutex> lock(callbacks_mutex_);
        for (const auto& callback : state_change_callbacks_) {
            if (callback) {
                try {
                    callback(current_states);
                } catch (const std::exception& e) {
                    logger_.error("Button state callback error: {}", e.what());
                }
            }
        }
    }
}

std::map<int, bool> Kmbox::GetCurrentButtonStates() const {
    std::lock_guard<std::mutex> lock(button_states_mutex_);
    return button_states_;
}

void Kmbox::HandleButtonMask(uint8_t mask) {
    static const std::unordered_map<int, std::string> button_map = {
        {0, "LEFT"}, {1, "RIGHT"}, {2, "MIDDLE"}, {3, "MOUSE4"}, {4, "MOUSE5"}
    };
    // Process all button states (legacy method - mainly used internally)
    for (int i = 0; i < 5; ++i) {
        bool pressed = (mask & (1 << i)) != 0;
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(button_states_mutex_);
            if (button_states_[i] != pressed) {
                button_states_[i] = pressed;
                changed = true;
            }
        }
        if (changed) {
            // Call all registered callbacks
            std::map<int, bool> current_states;
            {
                std::lock_guard<std::mutex> lock(button_states_mutex_);
                current_states = button_states_;
            }
            {
                std::lock_guard<std::mutex> lock(callbacks_mutex_);
                for (const auto& callback : state_change_callbacks_) {
                    if (callback) callback(current_states);
                }
            }
        }
    }
}

std::future<void> Kmbox::WriteLineOnlyAsync(const std::string& cmd) {
    auto promise = std::make_shared<std::promise<void>>();
    std::string msg = cmd + CMD_TERMINATOR;
    auto buffer = std::make_shared<std::string>(msg);

    boost::asio::async_write(*serial_, boost::asio::buffer(*buffer),
        [promise, buffer](const boost::system::error_code& ec, std::size_t) {
            if (ec) promise->set_exception(std::make_exception_ptr(std::runtime_error(ec.message())));
            else promise->set_value();
        });
    return promise->get_future();
}

void Kmbox::Write(const std::string& msg) {
    boost::system::error_code ec;
    boost::asio::write(*serial_, boost::asio::buffer(msg), ec);
    if (ec) logger_.error("Serial write error: {}", ec.message());
}

std::string Kmbox::WriteLineAndReadLineSync(const std::string& cmd, int timeout_ms) {
    logger_.trace("Writing sync: {}", cmd);
    std::string full_cmd = cmd + CMD_TERMINATOR;
    Write(full_cmd);

    std::string echo, reply;
    if (!ReadSerialLine(logger_, *serial_, echo, timeout_ms)) {
        logger_.error("Sync read echo timeout");
        return "";
    }
    if (echo == cmd) {
        if (!ReadSerialLine(logger_, *serial_, reply, timeout_ms)) {
            logger_.error("Sync read reply timeout");
            return "";
        }
        return reply;
    }
    return ProcessEcho(echo);
}

std::future<std::string> Kmbox::WriteLineAndReadLine(const std::string& cmd) {
    auto promise = std::make_shared<std::promise<std::string>>();
    std::string full_cmd = cmd + CMD_TERMINATOR;
    auto write_buffer = std::make_shared<std::string>(full_cmd);

    boost::asio::async_write(*serial_, boost::asio::buffer(*write_buffer),
        [this, write_buffer, cmd, promise](const boost::system::error_code& ec, std::size_t) {
            if (ec) {
                promise->set_value("");
                return;
            }
            boost::asio::async_read_until(*serial_, read_buffer_, '\n',
                [this, cmd, promise](const boost::system::error_code& ec, std::size_t) {
                    if (ec) {
                        promise->set_value("");
                        return;
                    }
                    std::string echo;
                    std::istream is(&read_buffer_);
                    std::getline(is, echo);
                    echo = ProcessEcho(echo);
                    if (echo == cmd) {
                        boost::asio::async_read_until(*serial_, read_buffer_, '\n',
                            [this, promise](const boost::system::error_code& ec2, std::size_t) {
                                if (ec2) promise->set_value("");
                                else {
                                    std::string reply;
                                    std::istream is2(&read_buffer_);
                                    std::getline(is2, reply);
                                    promise->set_value(reply);
                                }
                            });
                    } else {
                        promise->set_value(echo);
                    }
                });
        });
    return promise->get_future();
}

std::string Kmbox::Version() const {
    return version_;
}

std::future<void> Kmbox::LockButtonAsync(const std::string& button, bool state) {
    auto promise = std::make_shared<std::promise<void>>();
    std::string cmd = fmt::format("km.lock_{}({}){}", button, state ? "1" : "0", CMD_TERMINATOR);
    std::lock_guard<std::mutex> lock(queue_mutex_);
    command_queue_.push({{{CommandItem::Type::Write, cmd}}, promise});
    boost::asio::post(io_, [this] { ProcessCommandQueue(); });
    return promise->get_future();
}

std::future<void> Kmbox::LockKeyAsync(const int& key, bool state) {
    auto promise = std::make_shared<std::promise<void>>();
    std::string cmd = fmt::format("km.mask({},{}){}", key, state ? "1" : "0", CMD_TERMINATOR);
    std::lock_guard<std::mutex> lock(queue_mutex_);
    command_queue_.push({{{CommandItem::Type::Write, cmd}}, promise});
    boost::asio::post(io_, [this] { ProcessCommandQueue(); });
    return promise->get_future();
}

std::future<void> Kmbox::LockMxAsync(bool state) {
    auto promise = std::make_shared<std::promise<void>>();
    std::string cmd = fmt::format("km.lock_mx({}){}", state ? "1" : "0", CMD_TERMINATOR);
    std::lock_guard<std::mutex> lock(queue_mutex_);
    RemoveStaleCommands("km.lock_mx(");
    command_queue_.push({{{CommandItem::Type::Write, cmd}}, promise});
    boost::asio::post(io_, [this] { ProcessCommandQueue(); });
    return promise->get_future();
}

std::future<void> Kmbox::LockMyAsync(bool state) {
    auto promise = std::make_shared<std::promise<void>>();
    std::string cmd = fmt::format("km.lock_my({}){}", state ? "1" : "0", CMD_TERMINATOR);
    std::lock_guard<std::mutex> lock(queue_mutex_);
    RemoveStaleCommands("km.lock_my(");
    command_queue_.push({{{CommandItem::Type::Write, cmd}}, promise});
    boost::asio::post(io_, [this] { ProcessCommandQueue(); });
    return promise->get_future();
}

std::future<void> Kmbox::MoveAsync(int x, int y) {
    auto promise = std::make_shared<std::promise<void>>();
    std::string cmd = fmt::format("km.move({},{}){}", x, y, CMD_TERMINATOR);
    std::lock_guard<std::mutex> lock(queue_mutex_);
    RemoveStaleCommands("km.move(");
    command_queue_.push({{{CommandItem::Type::Write, cmd}}, promise});
    boost::asio::post(io_, [this] { ProcessCommandQueue(); });
    return promise->get_future();
}

std::future<void> Kmbox::BatchLockMovingKeysAsync(bool state) {
    auto promise = std::make_shared<std::promise<void>>();
    std::string val = state ? "1" : "0";
    // Batch W(26),A(4),S(22),D(7),SPACE(44) + lock_mx + lock_my into one serial write
    std::string cmd = fmt::format(
        "km.mask(4,{})\rkm.mask(7,{})\rkm.mask(22,{})\rkm.mask(26,{})\rkm.mask(44,{})\rkm.lock_mx({})\rkm.lock_my({})\r\n",
        val, val, val, val, val, val, val);
    std::lock_guard<std::mutex> lock(queue_mutex_);
    command_queue_.push({{{CommandItem::Type::Write, cmd}}, promise});
    boost::asio::post(io_, [this] { ProcessCommandQueue(); });
    return promise->get_future();
}

std::future<void> Kmbox::FlickMoveAsync(int x, int y) {
    auto promise = std::make_shared<std::promise<void>>();
    std::string cmd = fmt::format("km.move({},{})\rkm.left(1)\rkm.move({},{})\rkm.left(0)\r\n", x, y, -x, -y);
    std::lock_guard<std::mutex> lock(queue_mutex_);
    command_queue_.push({{{CommandItem::Type::Write, cmd}}, promise});
    boost::asio::post(io_, [this] { ProcessCommandQueue(); });
    return promise->get_future();
}

std::future<void> Kmbox::BulkMoveAsync(const std::vector<std::pair<int, int>>& moves) {
    auto promise = std::make_shared<std::promise<void>>();
    std::vector<CommandItem> items;
    for (const auto& [x, y] : moves) {
        std::string cmd = fmt::format("km.move({},{}){}", x, y, CMD_TERMINATOR);
        items.push_back({CommandItem::Type::Write, cmd});
        items.push_back({CommandItem::Type::SleepUs, "", 50});
    }
    std::lock_guard<std::mutex> lock(queue_mutex_);
    command_queue_.push({std::move(items), promise});
    boost::asio::post(io_, [this] { ProcessCommandQueue(); });
    return promise->get_future();
}

std::future<void> Kmbox::LeftAsync(bool state) {
    auto promise = std::make_shared<std::promise<void>>();
    std::vector<CommandItem> items = {
        {CommandItem::Type::Write, fmt::format("km.left({}){}", state ? "1" : "0", CMD_TERMINATOR)},
    };
    std::lock_guard<std::mutex> lock(queue_mutex_);
    command_queue_.push({std::move(items), promise});
    boost::asio::post(io_, [this] { ProcessCommandQueue(); });
    return promise->get_future();
}

std::future<void> Kmbox::RightAsync(bool state) {
    auto promise = std::make_shared<std::promise<void>>();
    std::vector<CommandItem> items = {
        {CommandItem::Type::Write, fmt::format("km.right({}){}", state ? "1" : "0", CMD_TERMINATOR)},
    };
    std::lock_guard<std::mutex> lock(queue_mutex_);
    command_queue_.push({std::move(items), promise});
    boost::asio::post(io_, [this] { ProcessCommandQueue(); });
    return promise->get_future();
}

void Kmbox::ProcessCommandQueue(bool fromCompletion) {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    if (fromCompletion) {
        queue_busy_ = false;  // the operation in flight has finished
    } else if (queue_busy_) {
        return;  // a write/sleep is still outstanding: its completion will pick up the next item
    }
    if (command_queue_.empty()) return;

    auto& group = command_queue_.front();
    if (group.items.empty()) {
        if (group.promise) group.promise->set_value();
        command_queue_.pop();
        boost::asio::post(io_, [this] { ProcessCommandQueue(); });
        return;
    }

    queue_busy_ = true;  // set before starting the async operation below
    CommandItem item = std::move(group.items.front());
    group.items.erase(group.items.begin());

    if (item.type == CommandItem::Type::SleepUs || item.type == CommandItem::Type::SleepMs) {
        auto timer = std::make_shared<boost::asio::steady_timer>(io_);
        if (item.type == CommandItem::Type::SleepUs) {
            timer->expires_after(std::chrono::microseconds(item.duration));
        } else {
            timer->expires_after(std::chrono::milliseconds(item.duration));
        }
        timer->async_wait([this, timer](const boost::system::error_code& ec) {
            if (ec) logger_.error("Timer error: {}", ec.message());
            ProcessCommandQueue(true);
        });
    } else if (item.type == CommandItem::Type::Write) {
        auto data = std::make_shared<std::string>(std::move(item.data));
        boost::asio::async_write(*serial_, boost::asio::buffer(*data),
            [this, data](const boost::system::error_code& ec, std::size_t) {
                if (ec) logger_.error("Write error: {}", ec.message());
                ProcessCommandQueue(true);
            });
    }
}

void Kmbox::RemoveStaleCommands(const std::string& prefix) {
    // Called with queue_mutex_ held. Rebuilds the queue keeping only commands
    // whose single Write item does NOT start with `prefix`.
    std::queue<Command> filtered;
    while (!command_queue_.empty()) {
        auto cmd = std::move(command_queue_.front());
        command_queue_.pop();
        bool is_stale = (cmd.items.size() == 1 &&
                         cmd.items[0].type == CommandItem::Type::Write &&
                         cmd.items[0].data.rfind(prefix, 0) == 0);
        if (is_stale) {
            // Fulfill the promise so callers waiting on the future don't hang.
            if (cmd.promise) cmd.promise->set_value();
        } else {
            filtered.push(std::move(cmd));
        }
    }
    command_queue_ = std::move(filtered);
}

std::map<int, bool> Kmbox::GetButtonStates() const {
    std::lock_guard<std::mutex> lock(button_states_mutex_);
    return button_states_;
}

void Kmbox::MoveSync(int x, int y) {
    auto future = MoveAsync(x, y);
    future.wait(); // Block until the move command completes
}

void Kmbox::FlickMoveSync(int x, int y) {
    auto future = FlickMoveAsync(x, y);
    future.wait(); // Block until the flick move command completes
}

std::string Kmbox::ProcessEcho(const std::string& echo) {
    // No need to strip prefix anymore - async_read_until strips ">>> " suffix
    return echo;
}

void Kmbox::AddButtonStateChangeCallback(ButtonStateChangeCallback callback) {
    std::lock_guard<std::mutex> lock(callbacks_mutex_);
    state_change_callbacks_.push_back(std::move(callback));
}

void Kmbox::RemoveAllButtonStateChangeCallbacks() {
    std::lock_guard<std::mutex> lock(callbacks_mutex_);
    state_change_callbacks_.clear();
}

// ========== KEYBOARD KEY STATE CALLBACK IMPLEMENTATION ==========

void Kmbox::ProcessParsedKeyStates(const std::vector<int>& key_values) {
    bool any_change = false;

    // Update key states based on parsed values
    {
        std::lock_guard<std::mutex> lock(key_states_mutex_);

        // For Keys(x,x,x) format, interpret as key codes that are currently pressed
        // Create a set of currently pressed keys from the new values
        std::set<int> new_pressed_keys(key_values.begin(), key_values.end());

        // Find keys to release (currently pressed but not in new list)
        std::vector<int> keys_to_release;
        for (const auto& [key_id, is_pressed] : key_states_) {
            if (is_pressed && new_pressed_keys.find(key_id) == new_pressed_keys.end()) {
                keys_to_release.push_back(key_id);
            }
        }

        // Release keys that are no longer pressed
        for (int key_id : keys_to_release) {
            key_states_[key_id] = false;
            any_change = true;
        }

        // Set new pressed keys
        for (int key_value : key_values) {
            if (key_value > 0) {  // Only process valid key codes
                if (key_states_.find(key_value) == key_states_.end() || !key_states_[key_value]) {
                    key_states_[key_value] = true;
                    any_change = true;
                }
            }
        }
    }

    // Notify callbacks if any key state changed
    if (any_change) {
        NotifyKeyStateChangeCallbacks();
    }
}

void Kmbox::ResetAllKeys() {
    logger_.trace("Resetting all keyboard keys (0x00 command)");

    // Update internal state
    {
        std::lock_guard<std::mutex> lock(key_states_mutex_);
        for (int i = 0; i < 256; ++i) {  // Support full extended key range
            key_states_[i] = false;
        }
    }

    // Notify callbacks of state change
    NotifyKeyStateChangeCallbacks();
}

void Kmbox::ProcessKeyStateLine(const std::string& line) {
    // logger_.trace("Processing key state line: '{}'", line);

    // FERRUM PROTOCOL: "Keys(x,x,x)" format
    // Extract key data between parentheses
    size_t start = line.find('(');
    size_t end = line.find(')');

    if (start != std::string::npos && end != std::string::npos && end > start) {
        std::string key_data = line.substr(start + 1, end - start - 1);

        // Parse comma-separated key values
        std::vector<int> key_values;
        std::stringstream ss(key_data);
        std::string token;

        while (std::getline(ss, token, ',')) {
            try {
                int key_value = std::stoi(token);
                key_values.push_back(key_value);
            } catch (const std::exception& e) {
                logger_.warn("Failed to parse key value '{}': {}", token, e.what());
            }
        }

        // Process the parsed key values
        ProcessParsedKeyStates(key_values);
    } else {
        logger_.warn("Invalid Keys() format: '{}'", line);
    }
}


void Kmbox::NotifyKeyStateChangeCallbacks() {
    // Get current state snapshot (thread-safe)
    std::map<int, bool> current_states = GetCurrentKeyStates();

    // Notify all registered callbacks
    {
        std::lock_guard<std::mutex> lock(key_callbacks_mutex_);
        for (const auto& callback : key_state_change_callbacks_) {
            if (callback) {
                try {
                    callback(current_states);
                } catch (const std::exception& e) {
                    logger_.error("Key state callback error: {}", e.what());
                }
            }
        }
    }
}

std::map<int, bool> Kmbox::GetCurrentKeyStates() const {
    std::lock_guard<std::mutex> lock(key_states_mutex_);
    return key_states_;
}

// ========== PUBLIC API IMPLEMENTATION ==========

void Kmbox::AddKeyStateChangeCallback(KeyStateChangeCallback callback) {
    std::lock_guard<std::mutex> lock(key_callbacks_mutex_);
    key_state_change_callbacks_.push_back(std::move(callback));
    logger_.debug("Added key state change callback (total: {})", key_state_change_callbacks_.size());
}

void Kmbox::RemoveAllKeyStateChangeCallbacks() {
    std::lock_guard<std::mutex> lock(key_callbacks_mutex_);
    key_state_change_callbacks_.clear();
    logger_.debug("Removed all key state change callbacks");
}

std::map<int, bool> Kmbox::GetKeyStates() const {
    return GetCurrentKeyStates();
}

// ========== MOUSE AXIS STATE CALLBACK IMPLEMENTATION ==========

void Kmbox::ProcessAxisStateLine(const std::string& line) {
    // FERRUM PROTOCOL: "Axes(x, y, scroll)" format
    size_t start = line.find('(');
    size_t end = line.find(')');

    if (start != std::string::npos && end != std::string::npos && end > start) {
        std::string axis_data = line.substr(start + 1, end - start - 1);

        std::vector<int> values;
        std::stringstream ss(axis_data);
        std::string token;

        while (std::getline(ss, token, ',')) {
            // Trim whitespace
            size_t first = token.find_first_not_of(" \t");
            if (first == std::string::npos) {
                values.push_back(0);
                continue;
            }
            token = token.substr(first);
            try {
                values.push_back(std::stoi(token));
            } catch (const std::exception& e) {
                logger_.warn("Failed to parse axis value '{}': {}", token, e.what());
                values.push_back(0);
            }
        }

        AxisState state;
        state.time = std::chrono::steady_clock::now();
        if (values.size() >= 1) state.x = values[0];
        if (values.size() >= 2) state.y = values[1];
        if (values.size() >= 3) state.scroll = values[2];

        NotifyAxisStateChangeCallbacks(state);
    } else {
        logger_.warn("Invalid Axes() format: '{}'", line);
    }
}

void Kmbox::NotifyAxisStateChangeCallbacks(const AxisState& state) {
    std::lock_guard<std::mutex> lock(axis_callbacks_mutex_);
    for (const auto& callback : axis_state_change_callbacks_) {
        if (callback) {
            try {
                callback(state);
            } catch (const std::exception& e) {
                logger_.error("Axis state callback error: {}", e.what());
            }
        }
    }
}

void Kmbox::AddAxisStateChangeCallback(AxisStateChangeCallback callback) {
    std::lock_guard<std::mutex> lock(axis_callbacks_mutex_);
    axis_state_change_callbacks_.push_back(std::move(callback));
    logger_.debug("Added axis state change callback (total: {})", axis_state_change_callbacks_.size());
}

void Kmbox::RemoveAllAxisStateChangeCallbacks() {
    std::lock_guard<std::mutex> lock(axis_callbacks_mutex_);
    axis_state_change_callbacks_.clear();
    logger_.debug("Removed all axis state change callbacks");
}