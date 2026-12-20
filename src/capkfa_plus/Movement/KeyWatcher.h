#ifndef KEYWATCHER_H
#define KEYWATCHER_H

#include <memory>

#include "ConfigTypes.h"
#include "Km.h"

class KeyWatcher {
public:
    KeyWatcher(std::shared_ptr<Km> kmbox);
    ~KeyWatcher();

    void SetConfigProfile(const config::Profile& profile);
    bool IsCaptureKeyDown();
    bool IsHandlerKeyDown();
    bool IsAimKeyDown();
    bool IsFlickKeyDown();
    bool IsShotKeyDown();
    bool IsDynamicFovKeyDown(config::Base baseConfig);
    bool IsMoving();
private:
    bool IsKeyDown(uint8_t key);
    std::optional<uint8_t> GetKey(const std::string& key);

    bool toggleAim_{false};
    bool toggleFlick_{false};
    config::Profile profile_;
    std::shared_ptr<Km> km_;

    std::chrono::steady_clock::time_point lastMovingTime_;
};

#endif
