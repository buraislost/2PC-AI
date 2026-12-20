#include <iostream>
#include <thread>
#include <chrono>
#include <map>
#include <mutex>
#include <atomic>
#include <ctime>
#include <iomanip>
#include <sstream>
#include "NetCommander/KmBoxDevice.h"

class EventLogger {
private:
    std::mutex logMutex_;
    std::atomic<bool> running_{true};

    std::string getCurrentTime() {
        auto now = std::chrono::system_clock::now();
        auto time_t = std::chrono::system_clock::to_time_t(now);
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch()) % 1000;

        std::stringstream ss;
        ss << std::put_time(std::localtime(&time_t), "%H:%M:%S");
        ss << "." << std::setfill('0') << std::setw(3) << ms.count();
        return ss.str();
    }

public:
    void onButtonStateChange(const std::map<int, bool>& buttonStates) {
        if (!running_) return;

        std::lock_guard<std::mutex> lock(logMutex_);

        // Map of button IDs to names
        std::map<int, std::string> buttonNames = {
            {0, "Left"},     // MouseButton::Left
            {1, "Right"},    // MouseButton::Right
            {2, "Middle"},   // MouseButton::Middle
            {3, "Side1"},    // MouseButton::Side1
            {4, "Side2"}     // MouseButton::Side2
        };

        std::cout << "[" << getCurrentTime() << "] Mouse Button Event:" << std::endl;

        for (const auto& [buttonId, name] : buttonNames) {
            auto it = buttonStates.find(buttonId);
            bool pressed = (it != buttonStates.end()) ? it->second : false;
            std::cout << "  " << name << ": " << (pressed ? "PRESSED" : "RELEASED") << std::endl;
        }
        std::cout << std::endl;
    }

    void onKeyStateChange(const std::map<int, bool>& keyStates) {
        if (!running_) return;

        std::lock_guard<std::mutex> lock(logMutex_);

        // The wrapper monitors ASCII keys (0x30-0x5A)
        std::map<int, std::string> keyNames = {
            // Numbers (0x30-0x39)
            {0x30, "0"}, {0x31, "1"}, {0x32, "2"}, {0x33, "3"}, {0x34, "4"},
            {0x35, "5"}, {0x36, "6"}, {0x37, "7"}, {0x38, "8"}, {0x39, "9"},

            // Letters (0x41-0x5A)
            {0x41, "A"}, {0x42, "B"}, {0x43, "C"}, {0x44, "D"}, {0x45, "E"},
            {0x46, "F"}, {0x47, "G"}, {0x48, "H"}, {0x49, "I"}, {0x4A, "J"},
            {0x4B, "K"}, {0x4C, "L"}, {0x4D, "M"}, {0x4E, "N"}, {0x4F, "O"},
            {0x50, "P"}, {0x51, "Q"}, {0x52, "R"}, {0x53, "S"}, {0x54, "T"},
            {0x55, "U"}, {0x56, "V"}, {0x57, "W"}, {0x58, "X"}, {0x59, "Y"},
            {0x5A, "Z"}
        };

        std::cout << "[" << getCurrentTime() << "] Keyboard Event:" << std::endl;

        bool anyPressed = false;
        for (const auto& [keyId, pressed] : keyStates) {
            if (pressed) {
                anyPressed = true;
                auto it = keyNames.find(keyId);
                std::string name = (it != keyNames.end()) ? it->second : ("Key_0x" + std::to_string(keyId));
                std::cout << "  " << name << ": PRESSED" << std::endl;
            }
        }

        if (!anyPressed) {
            std::cout << "  All keys released" << std::endl;
        }
        std::cout << std::endl;
    }

    void stop() {
        running_ = false;
    }
};

int main() {
    std::string ip, port, mac;

    std::cout << "=== KmBox Net Event-Driven Monitor ===" << std::endl;
    std::cout << "Enter KmBox IP address: ";
    std::getline(std::cin, ip);

    std::cout << "Enter port: ";
    std::getline(std::cin, port);

    std::cout << "Enter MAC address: ";
    std::getline(std::cin, mac);

    std::cout << "Connecting to KmBox Net..." << std::endl;
    std::cout << "IP: " << ip << std::endl;
    std::cout << "Port: " << port << std::endl;
    std::cout << "MAC: " << mac << std::endl;

    try {
        // Use fixed port 9000 for monitoring
        short monitorPort = 9000;
        std::cout << "Using fixed monitoring port: " << monitorPort << std::endl;

        // Create event logger
        auto eventLogger = std::make_shared<EventLogger>();

        // Create KmBoxDevice using the wrapper
        KmBoxDevice::Config config{ip, port, mac};
        auto kmbox = std::make_unique<KmBoxDevice>(config);

        // Connect to the device
        kmbox->connect();
        std::cout << "Successfully connected to KmBox Net!" << std::endl;

        // Add callbacks for state changes (event-driven approach)
        std::cout << "Setting up event callbacks..." << std::endl;
        kmbox->AddButtonStateChangeCallback([eventLogger](const std::map<int, bool>& states) {
            eventLogger->onButtonStateChange(states);
        });

        kmbox->AddKeyStateChangeCallback([eventLogger](const std::map<int, bool>& states) {
            eventLogger->onKeyStateChange(states);
        });

        // Start monitoring with automatic thread management
        std::cout << "Starting monitoring thread on port " << monitorPort << "..." << std::endl;
        kmbox->startMonitoringThread(monitorPort);

        // Give it a moment to start monitoring
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        std::cout << "\n=== Event-Driven Button State Monitor ===" << std::endl;
        std::cout << "Events will be logged below as they occur." << std::endl;
        std::cout << "Press Ctrl+C to exit." << std::endl;
        std::cout << "===========================================" << std::endl;

        // Simple loop to keep the program running and allow user interaction
        while (true) {
            std::string input;
            std::cout << "\nCommands: 'move' to test mouse movement, 'click' to test click, 'quit' to exit: ";
            std::getline(std::cin, input);

            if (input == "quit" || input == "q") {
                break;
            } else if (input == "move") {
                std::cout << "Sending small mouse movement..." << std::endl;
                kmbox->moveMouseRelative(5, 5);
            } else if (input == "click") {
                std::cout << "Sending left click..." << std::endl;
                kmbox->clickMouseButton(KmBoxDevice::MouseButton::Left, 50);
            } else if (input == "help") {
                std::cout << "Available commands:" << std::endl;
                std::cout << "  move  - Send a small mouse movement" << std::endl;
                std::cout << "  click - Send a left mouse click" << std::endl;
                std::cout << "  quit  - Exit the program" << std::endl;
            }
        }

        // Cleanup
        std::cout << "\nShutting down..." << std::endl;
        eventLogger->stop();
        kmbox->stopMonitoringThread();
        kmbox->disconnect();
        std::cout << "Disconnected successfully." << std::endl;

    } catch (const KmBoxException& e) {
        std::cout << "KmBox Error: " << e.what();
        if (e.getErrorCode() != 0) {
            std::cout << " (Error code: " << e.getErrorCode() << ")";
        }
        std::cout << std::endl;
        return 1;
    } catch (const std::exception& e) {
        std::cout << "Error: " << e.what() << std::endl;
        return 1;
    }

    return 0;
}