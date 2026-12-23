#pragma once

#include <map>
#include <string>

#include <imgui.h>

// Read-only status page: pipeline health, input monitor, active profile.
class Overview {
public:
    struct Data {
        std::string configState;
        ImU32 configColor = 0;

        std::string kmboxState;
        ImU32 kmboxColor = 0;
        std::string kmboxVersion;

        bool captureConnected = false;
        double captureFps = 0.0;
        bool detectionActive = false;
        double detectionLatencyMs = 0.0;

        std::string profileName;  // empty when no config is applied
        int profileIndex = 0;
        int profileCount = 0;

        std::map<int, bool> buttons;  // kmbox mouse buttons, 0..4
        std::map<int, bool> keys;     // kmbox HID key codes
    };

    void Render(const Data& data);
};
