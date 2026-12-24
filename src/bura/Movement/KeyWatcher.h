#ifndef KEYWATCHER_H
#define KEYWATCHER_H

#include <memory>
#include <mutex>
#include <atomic>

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

    std::atomic<bool> toggleAim_{false};
    std::atomic<bool> toggleFlick_{false};
    mutable std::mutex profileMutex_;  // guards profile_ (written by SetConfigProfile, read from several threads)
    config::Profile profile_;
    std::shared_ptr<Km> km_;

    std::chrono::steady_clock::time_point lastMovingTime_;
};

#endif
