// Example usage of the new OOP KmBox interface

#include "src/common/NetCommander/SimpleKmBox.h"
#include "src/common/NetCommander/KmBoxDevice.h"
#include <iostream>
#include <thread>
#include <chrono>

void basicUsageExample() {
    std::cout << "=== Basic Usage Example ===\n";

    try {
        // Simple interface - easiest to use
        auto kmbox = SimpleKmBox::create("192.168.2.88", "6234", "12345");

        // Connect to device
        kmbox->connect();
        std::cout << "Connected successfully!\n";

        // Basic movement
        kmbox->moveSmooth(100, 50, 200);  // Move 100px right, 50px down over 200ms
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        // Click operations
        kmbox->leftClick();               // Quick left click
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        kmbox->rightClick(100);           // Right click held for 100ms
        std::this_thread::sleep_for(std::chrono::milliseconds(200));

        // Scroll
        kmbox->scroll(3);                 // Scroll up 3 units

        // Keyboard
        kmbox->pressKey(0x41, 100);       // Press 'A' key for 100ms

        std::cout << "Basic operations completed!\n";

    } catch (const KmBoxException& e) {
        std::cerr << "KmBox error: " << e.what() << " (Code: " << e.getErrorCode() << ")\n";
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
    }
}

void advancedUsageExample() {
    std::cout << "\n=== Advanced Usage Example ===\n";

    try {
        // Advanced interface - more control
        KmBoxDevice::Config config;
        config.ip = "192.168.2.88";
        config.port = "6234";
        config.mac = "12345";

        KmBoxDevice device(config);
        device.connect();
        std::cout << "Connected to device!\n";

        // Bezier curve movement for more natural motion
        device.moveMouseBezier(200, 100, 300, 50, 25, 150, 75);
        std::this_thread::sleep_for(std::chrono::milliseconds(400));

        // Precise mouse control
        device.mouseAll(0x01, 10, 5, 0);  // Left button + small movement
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        device.mouseAll(0x00, 0, 0, 0);   // Release button

        // Enable monitoring for input detection
        device.enableMonitoring(12345);
        std::cout << "Monitoring enabled. Press left mouse button...\n";

        // Monitor for 5 seconds
        auto startTime = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - startTime < std::chrono::seconds(5)) {
            if (device.isMouseButtonPressed(KmBoxDevice::MouseButton::Left)) {
                std::cout << "Left mouse button detected!\n";
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        device.disableMonitoring();
        std::cout << "Advanced operations completed!\n";

    } catch (const KmBoxException& e) {
        std::cerr << "KmBox error: " << e.what() << " (Code: " << e.getErrorCode() << ")\n";
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
    }
}

void errorHandlingExample() {
    std::cout << "\n=== Error Handling Example ===\n";

    try {
        // Try to connect with invalid configuration
        auto kmbox = SimpleKmBox::create("192.168.1.999", "invalid", "wrongmac");
        kmbox->connect();

    } catch (const KmBoxException& e) {
        std::cout << "Expected error caught: " << e.what() << "\n";
        std::cout << "Error code: " << e.getErrorCode() << "\n";
        std::cout << "Error message: " << KmBoxDevice::getErrorMessage(e.getErrorCode()) << "\n";
    }
}

int main() {
    std::cout << "KmBox OOP Interface Examples\n";
    std::cout << "============================\n";

    // Run examples
    basicUsageExample();
    advancedUsageExample();
    errorHandlingExample();

    std::cout << "\nAll examples completed!\n";
    return 0;
}