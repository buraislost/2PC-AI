#include "KeyWatcher.h"
#include "ConfigTypes.h"
#include <windows.h>

KeyWatcher::KeyWatcher(std::shared_ptr<Km> km): km_(km) {
    // Toggle callback for aim
    km_->AddButtonStateChangeCallback([this](const std::map<int, bool>& states){
        std::string keyName;
        bool toggleMode;
        {
            std::lock_guard<std::mutex> lock(profileMutex_);
            keyName = profile_.aim.base.key;
            toggleMode = profile_.aim.toggle_mode;
        }
        auto key = GetKey(keyName);

        if (!key.has_value()) {
            return;
        }

        uint8_t keyValue = key.value();

        // Check if the specific key is pressed
        auto it = states.find(static_cast<int>(keyValue));
        bool state = (it != states.end()) ? it->second : false;

        if (state && toggleMode) {
            toggleAim_ = !toggleAim_;
        }
    });

    // Toggle callback for flick
    km_->AddButtonStateChangeCallback([this](const std::map<int, bool>& states){
        std::string keyName;
        bool toggleMode;
        {
            std::lock_guard<std::mutex> lock(profileMutex_);
            keyName = profile_.flick.base.key;
            toggleMode = profile_.flick.toggle_mode;
        }
        auto key = GetKey(keyName);

        if (!key.has_value()) {
            return;
        }

        uint8_t keyValue = key.value();

        // Check if the specific key is pressed
        auto it = states.find(static_cast<int>(keyValue));
        bool state = (it != states.end()) ? it->second : false;

        if (state && toggleMode) {
            toggleFlick_ = !toggleFlick_;
        }
    });
}

KeyWatcher::~KeyWatcher() {}

void KeyWatcher::SetConfigProfile(const config::Profile& profile) {
    {
        std::lock_guard<std::mutex> lock(profileMutex_);
        profile_ = profile;
    }
    toggleAim_ = false;
    toggleFlick_ = false;
}

bool KeyWatcher::IsKeyDown(uint8_t key) {
    // Try KmBox hardware state first
    if (km_) {
        std::map<int, bool> buttonStates = km_->GetButtonStates();
        auto it = buttonStates.find(key);
        if (it != buttonStates.end() && it->second) return true;
    }

    // Fallback: check via Windows API (KmBox forwards input to PC)
    int vk = 0;
    switch (key) {
        case 0: vk = VK_LBUTTON;  break;
        case 1: vk = VK_RBUTTON;  break;
        case 3: vk = VK_XBUTTON1; break;
        case 4: vk = VK_XBUTTON2; break;
        default: return false;
    }
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

std::optional<uint8_t> KeyWatcher::GetKey(const std::string& key) {
    if (key == "left") {
        return 0;
    } else if (key == "right") {
        return 1;
    } else if (key == "x1") {
        return 3;
    } else if (key == "x2") {
        return 4;
    }

    return std::nullopt; // Handle unknown key string
}

bool KeyWatcher::IsAimKeyDown() {
    bool isEnabled, toggleMode, alwaysMode;
    std::string keyName;
    {
        std::lock_guard<std::mutex> lock(profileMutex_);
        isEnabled = profile_.aim.base.enabled;
        toggleMode = profile_.aim.toggle_mode;
        alwaysMode = profile_.aim.always_mode;
        keyName = profile_.aim.base.key;
    }
    if (!isEnabled) return false;

    if (toggleMode) return toggleAim_;

    auto key = GetKey(keyName);
    if (!key.has_value()) return false;  // Fix: Check for nullopt

    bool key_pressed = IsKeyDown(*key);

    return alwaysMode ? !key_pressed : key_pressed;
}

bool KeyWatcher::IsFlickKeyDown() {
    bool isEnabled, toggleMode, alwaysMode;
    std::string keyName;
    {
        std::lock_guard<std::mutex> lock(profileMutex_);
        isEnabled = profile_.flick.base.enabled;
        toggleMode = profile_.flick.toggle_mode;
        alwaysMode = profile_.flick.always_mode;
        keyName = profile_.flick.base.key;
    }
    if (!isEnabled) return false;

    if (toggleMode) return toggleFlick_;

    auto key = GetKey(keyName);
    if (!key.has_value()) return false;  // Fix: Check for nullopt

    bool key_pressed = IsKeyDown(*key);

    return alwaysMode ? !key_pressed : key_pressed;
}

bool KeyWatcher::IsDynamicFovKeyDown(config::Base baseConfig) {
    bool isEnabled = baseConfig.fov.dynamic.enabled;
    if (!isEnabled) return false;

    if (auto key = GetKey(baseConfig.fov.dynamic.key))
        return IsKeyDown(*key);
    return false;
}

bool KeyWatcher::IsShotKeyDown() {
    return IsKeyDown(0);
}

bool KeyWatcher::IsCaptureKeyDown() {
    return IsAimKeyDown() || IsFlickKeyDown();
}

bool KeyWatcher::IsHandlerKeyDown() {
    // Allow both aim and flick to be active simultaneously
    return IsAimKeyDown() || IsFlickKeyDown();
}

bool KeyWatcher::IsMoving() {
    std::map<int, bool> keyStates = km_->GetKeyStates();
    std::vector<int> movementKeys = {4, 22, 7, 26, 44};

    // Check if any movement key is currently pressed
    bool currentlyMoving = false;
    for (int key : movementKeys) {
        auto it = keyStates.find(key);
        if (it != keyStates.end() && it->second) {
            currentlyMoving = true;
            lastMovingTime_ = std::chrono::steady_clock::now();
            break;
        }
    }

    // If currently moving, return true
    if (currentlyMoving) {
        return true;
    }

    return false;
}
