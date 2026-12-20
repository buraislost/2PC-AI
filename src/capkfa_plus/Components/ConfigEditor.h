#pragma once

#include <chrono>
#include <functional>
#include <string>

#include <imgui.h>

#include "Config/ConfigTypes.h"
#include "ObjectDetection/ModelCatalog.h"

// Settings pages for the live configuration. Every Render* returns true when
// it changed `draft` (the caller applies and saves it).
class ConfigEditor {
public:
    struct DeviceStatus {
        std::string state;       // "Connected", "Disconnected", ...
        ImU32 color = 0;
        std::string version;     // firmware / device version when connected
        bool busy = false;       // connecting right now
        std::function<void()> reconnect;
    };

    struct ProfileState {
        int activeIndex = -1;          // active profile in the applied config, -1 if none
        int appliedCount = 0;          // number of profiles in the applied config
        std::function<void(int)> setActive;
    };

    // Toolbar pill + popup: pick the profile being edited, rename / add /
    // duplicate / delete it, make it active. Returns the pill's screen rect in `rect`.
    bool RenderProfilePicker(config::RemoteConfig& draft, const ProfileState& state, ImVec4* rect);

    // Pages for the profile being edited
    bool RenderAim(config::RemoteConfig& draft);
    bool RenderFlick(config::RemoteConfig& draft);
    bool RenderRecoil(config::RemoteConfig& draft);

    // System pages
    bool RenderDetection(config::RemoteConfig& draft);
    bool RenderDevices(config::RemoteConfig& draft, const DeviceStatus& status);  // capture + kmbox

    // ABCurves page (separate tab for human-like curve customization)
    bool RenderABCurves(config::RemoteConfig& draft);

    int SelectedProfile() const { return selected_; }
    void Reset();

private:
    config::Profile& Selected(config::RemoteConfig& draft);
    bool CaptureCards(config::RemoteConfig& draft);
    bool DeviceCards(config::RemoteConfig& draft, const DeviceStatus& status);
    // Detection page parts
    bool ModelListCard(config::Model& model);
    bool ModelInfoCard(config::Model& model, const ObjectDetection::ModelInfo* info);
    bool ClassesCard(config::Model& model, const ObjectDetection::ModelInfo* info);
    void RefreshModels(bool force);
    const ObjectDetection::ModelInfo* SelectedModel(const config::Model& model) const;

    int selected_ = 0;

    // Models found in the models folders, rescanned every few seconds while the page is open
    std::vector<ObjectDetection::ModelInfo> models_;
    std::chrono::steady_clock::time_point scannedAt_{};
    int formatFilter_ = 0;        // 0 all, 1 ONNX, 2 OpenVINO, 3 TensorRT
    int unknownClassCount_ = 2;   // class rows shown when the model has no class names
};
