#pragma once

#include "WindowsHeaders.h"
#include <chrono>
#include <d3d11.h>
#include <imgui.h>
#include <memory>
#include <opencv2/opencv.hpp>
#include <vector>

#include "Capture/CaptureInterface.h"
#include "DetectionEngine/DetectionEngine.h"
#include "Movement/KeyWatcher.h"
#include "Frame/OverlaySlot.h"
#include "Frame/DetectionSlot.h"

class Preview {
public:
    Preview() = default;
    ~Preview();

    void Render(std::shared_ptr<FrameSlot> frameSlot,
        std::shared_ptr<OverlaySlot> overlaySlot = nullptr,
        std::shared_ptr<DetectionSlot> detectionSlot = nullptr,
        std::shared_ptr<KeyWatcher> keyWatcher = nullptr,
        const config::Profile* profile = nullptr,
        const capture::CaptureMetrics* captureMetrics = nullptr,
        const detection::DetectionMetrics* detectionMetrics = nullptr);

private:
    void UpdateFrameTexture(const cv::Mat& frame, ID3D11Device* device, ID3D11DeviceContext* context);
    void DrawOverlays(ImVec2 imagePos, ImVec2 imageSize, std::shared_ptr<DetectionSlot> detectionSlot, std::shared_ptr<OverlaySlot> overlaySlot);
    void DrawRoundedCornerBbox(ImDrawList* drawList, ImVec2 topLeft, ImVec2 bottomRight, ImU32 color, float thickness);
    void DrawFOV(ImVec2 imagePos, ImVec2 imageSize, std::shared_ptr<OverlaySlot> overlaySlot, std::shared_ptr<KeyWatcher> keyWatcher, const config::Profile* profile);

    // Frame processing
    uint64_t lastFrameVersion_ = 0;
    uint64_t lastOverlayVersion_ = 0;
    uint64_t lastDetectionVersion_ = 0;
    bool firstFrame_ = true;
    std::chrono::steady_clock::time_point lastFrameTime_;
    std::chrono::steady_clock::time_point lastTextureUpdate_;
    std::vector<float> frameTimes_;
    float currentFPS_ = 0.0f;
    static constexpr float MAX_TEXTURE_UPDATE_FPS = 1000.0f;
    
    // D3D11 resources for frame display
    ID3D11Texture2D* frameTexture_ = nullptr;
    ID3D11ShaderResourceView* frameSRV_ = nullptr;
    int frameWidth_ = 0;
    int frameHeight_ = 0;
};