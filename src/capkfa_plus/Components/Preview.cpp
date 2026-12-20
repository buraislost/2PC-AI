#include "Preview.h"
#include "Frame/Frame.h"
#include "Frame/FrameSlot.h"
#include "Frame/OverlaySlot.h"
#include "ui/widgets.h"
#include "imgui.h"
#include <chrono>
#include <cmath>


#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Access to global D3D11 resources
extern ID3D11Device* g_pd3dDevice;
extern ID3D11DeviceContext* g_pd3dDeviceContext;

Preview::~Preview() {
    // Clean up D3D11 resources
    if (frameSRV_) {
        frameSRV_->Release();
        frameSRV_ = nullptr;
    }
    if (frameTexture_) {
        frameTexture_->Release();
        frameTexture_ = nullptr;
    }
}

void Preview::Render(std::shared_ptr<FrameSlot> frameSlot,
    std::shared_ptr<OverlaySlot> overlaySlot,
    std::shared_ptr<DetectionSlot> detectionSlot,
    std::shared_ptr<KeyWatcher> keyWatcher,
    const config::Profile* profile,
    const capture::CaptureMetrics* captureMetrics,
    const detection::DetectionMetrics* detectionMetrics) {
    // Check if we have frame slot access
    if (!frameSlot) {
        ui::Text("[ERR] No Frame Access", theme::DANGER);
        ImGui::Text("Application was not initialized with FrameSlot access.");
        ImGui::Text("Use the constructor that takes FrameSlot and OverlaySlot parameters.");
        return;
    }

    // Get current frame from FrameSlot
    auto [currentFrame, currentVersion] = frameSlot->GetFrame(lastFrameVersion_);

    bool hasNewFrame = currentFrame && currentVersion != lastFrameVersion_;
    if (hasNewFrame) {
        lastFrameVersion_ = currentVersion;

        if (g_pd3dDevice && g_pd3dDeviceContext) {
            // Limit texture updates to reduce GPU load while maintaining high FPS counting
            auto now = std::chrono::steady_clock::now();
            float timeSinceLastUpdate = std::chrono::duration<float>(now - lastTextureUpdate_).count();

            if (timeSinceLastUpdate >= (1.0f / MAX_TEXTURE_UPDATE_FPS)) {
                const cv::Mat& frameMat = currentFrame->GetMat();
                UpdateFrameTexture(frameMat, g_pd3dDevice, g_pd3dDeviceContext);
                lastTextureUpdate_ = now;
            }
        }
    }

    // Display frame if available
    if (frameSRV_ && frameWidth_ > 0 && frameHeight_ > 0) {
        // Calculate display size while maintaining aspect ratio
        ImVec2 availSize = ImGui::GetContentRegionAvail();
        availSize.y -= 100; // Leave space for controls below

        float aspectRatio = static_cast<float>(frameWidth_) / frameHeight_;
        ImVec2 displaySize;

        if (availSize.x / aspectRatio <= availSize.y) {
            displaySize.x = availSize.x;
            displaySize.y = availSize.x / aspectRatio;
        } else {
            displaySize.y = availSize.y;
            displaySize.x = availSize.y * aspectRatio;
        }

        ImGui::Spacing();

        // Center the image
        ImVec2 cursorPos = ImGui::GetCursorPos();
        ImGui::SetCursorPosX(cursorPos.x + (availSize.x - displaySize.x) * 0.5f);

        // Store image position for overlay drawing
        ImVec2 imagePos = ImGui::GetCursorScreenPos();

        // Display the frame (cast to ImTextureID for ImGui)
        ImGui::Image(reinterpret_cast<ImTextureID>(frameSRV_), displaySize);

        // Draw overlays on top of the frame
        if (static_cast<bool>(detectionSlot) && static_cast<bool>(overlaySlot)) {
            DrawOverlays(imagePos, displaySize, detectionSlot, overlaySlot);
        }

        DrawFOV(imagePos, displaySize, overlaySlot, keyWatcher, profile);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Frame info
        ImGui::Columns(3, "FrameInfo", false);

        ImGui::Text("Resolution:");
        ImGui::Text("%dx%d", frameWidth_, frameHeight_);

        ImGui::NextColumn();

        ImGui::Text("Capture FPS:");
        if (captureMetrics && captureMetrics->isConnected) {
            double captureFPS = captureMetrics->GetCurrentFPS();
            if (captureFPS > 0.0) {
                ImGui::Text("%.1f", captureFPS);

                // Color code based on performance
                if (captureFPS >= 30) {
                    ImGui::SameLine();
                    ui::Text("(GOOD)", theme::OK);
                } else if (captureFPS >= 20) {
                    ImGui::SameLine();
                    ui::Text("(WARN)", theme::WARN);
                } else {
                    ImGui::SameLine();
                    ui::Text("(POOR)", theme::DANGER);
                }
            } else {
                ImGui::Text("--");
            }
        } else {
            ImGui::Text("--");
            ImGui::SameLine();
            ui::Text("(OFFLINE)", theme::DANGER);
        }

        ImGui::NextColumn();

        ImGui::Text("Detection Latency:");
        if (detectionMetrics && detectionMetrics->isActive) {
            double latencyMs = detectionMetrics->averageLatencyMs;
            if (latencyMs > 0.0) {
                ImGui::Text("%.2f ms", latencyMs);

                // Color code based on performance (lower is better for latency)
                if (latencyMs <= 5.0) {
                    ImGui::SameLine();
                    ui::Text("(GOOD)", theme::OK);
                } else if (latencyMs <= 10.0) {
                    ImGui::SameLine();
                    ui::Text("(OK)", theme::WARN);
                } else {
                    ImGui::SameLine();
                    ui::Text("(HIGH)", theme::DANGER);
                }
            } else {
                ImGui::Text("--");
            }
        } else {
            ImGui::Text("--");
            ImGui::SameLine();
            ui::Text("(INACTIVE)", theme::DANGER);
        }
        ImGui::Columns(1);
    } else {
        // No frame available - show placeholder
        ImVec2 availSize = ImGui::GetContentRegionAvail();
        ImVec2 placeholderSize = ImVec2(availSize.x, 300);
        ImVec2 cursorPos = ImGui::GetCursorPos();

        // Draw placeholder border
        ImGui::GetWindowDrawList()->AddRect(
            ImVec2(ImGui::GetWindowPos().x + cursorPos.x, ImGui::GetWindowPos().y + cursorPos.y),
            ImVec2(ImGui::GetWindowPos().x + cursorPos.x + placeholderSize.x, ImGui::GetWindowPos().y + cursorPos.y + placeholderSize.y),
            theme::BORDER_STRONG, theme::RADIUS
        );

        // Placeholder text
        ImGui::SetCursorPos(ImVec2(cursorPos.x + placeholderSize.x/2 - 60, cursorPos.y + placeholderSize.y/2 - 10));
        ui::Text("No Frame Available", theme::TEXT_MUTED);
        ImGui::SetCursorPos(ImVec2(cursorPos.x + placeholderSize.x/2 - 80, cursorPos.y + placeholderSize.y/2 + 10));
        ui::Text("Waiting for capture...", theme::TEXT_MUTED);

        // Move cursor past placeholder
        ImGui::SetCursorPos(ImVec2(cursorPos.x, cursorPos.y + placeholderSize.y + 10));
    }

    // Yield to prevent busy waiting
    std::this_thread::yield();
}

void Preview::UpdateFrameTexture(const cv::Mat& frame, ID3D11Device* device, ID3D11DeviceContext* context) {
    if (frame.empty() || !device || !context) return;

    int width = frame.cols;
    int height = frame.rows;

    // Check if we need to recreate texture (minimize this expensive operation)
    if (!frameTexture_ || frameWidth_ != width || frameHeight_ != height) {
        // Clean up old resources
        if (frameSRV_) {
            frameSRV_->Release();
            frameSRV_ = nullptr;
        }
        if (frameTexture_) {
            frameTexture_->Release();
            frameTexture_ = nullptr;
        }

        // Create new texture
        D3D11_TEXTURE2D_DESC textureDesc = {};
        textureDesc.Width = width;
        textureDesc.Height = height;
        textureDesc.MipLevels = 1;
        textureDesc.ArraySize = 1;
        textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; // D3D11 doesn't support RGB24, so we need RGBA
        textureDesc.SampleDesc.Count = 1;
        textureDesc.Usage = D3D11_USAGE_DYNAMIC; // Optimized for frequent updates
        textureDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        textureDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

        if (SUCCEEDED(device->CreateTexture2D(&textureDesc, nullptr, &frameTexture_))) {
            // Create shader resource view
            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
            srvDesc.Format = textureDesc.Format;
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = 1;

            if (SUCCEEDED(device->CreateShaderResourceView(frameTexture_, &srvDesc, &frameSRV_))) {
                frameWidth_ = width;
                frameHeight_ = height;
            }
        }
    }

    // Update texture data
    if (frameTexture_ && frameSRV_) {
        D3D11_MAPPED_SUBRESOURCE mappedResource;
        if (SUCCEEDED(context->Map(frameTexture_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedResource))) {
            // High performance path: minimize memory operations
            uint8_t* dest = static_cast<uint8_t*>(mappedResource.pData);
            const uint8_t* src = frame.data;

            // Direct copy with RGB->RGBA conversion in one pass (faster than opencv)
            size_t srcRowBytes = width * 3; // RGB
            size_t destRowBytes = width * 4; // RGBA

            for (int y = 0; y < height; ++y) {
                const uint8_t* srcRow = src + y * srcRowBytes;
                uint8_t* destRow = dest + y * mappedResource.RowPitch;

                // Convert RGB to RGBA in single loop (much faster)
                for (int x = 0; x < width; ++x) {
                    destRow[x*4 + 0] = srcRow[x*3 + 0]; // R
                    destRow[x*4 + 1] = srcRow[x*3 + 1]; // G
                    destRow[x*4 + 2] = srcRow[x*3 + 2]; // B
                    destRow[x*4 + 3] = 255;             // A (opaque)
                }
            }

            context->Unmap(frameTexture_, 0);
        }
    }
}

void Preview::DrawOverlays(ImVec2 imagePos, ImVec2 imageSize, std::shared_ptr<DetectionSlot> detectionSlot, std::shared_ptr<OverlaySlot> overlaySlot) {
    // Read detection data from DetectionSlot
    auto [detectionData, detectionVersion] = detectionSlot->GetDetectionData(lastDetectionVersion_);

    if (!detectionData) {
        return; // No detection data available
    }

    lastDetectionVersion_ = detectionVersion;

    ImDrawList* drawList = ImGui::GetWindowDrawList();

    // Calculate scaling factors from capture size to display size
    float scaleX = imageSize.x / frameWidth_;
    float scaleY = imageSize.y / frameHeight_;

    // Draw detection boxes (from DetectionSlot)
    if (!detectionData->detections.empty()) {
        // Group nearby detections for combined labels
        struct DetectionGroup {
            std::vector<size_t> indices;
            float x1, y1, x2, y2;  // Bounding area of all detections in group
        };
        std::vector<DetectionGroup> groups;
        std::vector<bool> processed(detectionData->detections.size(), false);

        // Group detections that are close together
        for (size_t i = 0; i < detectionData->detections.size(); ++i) {
            if (processed[i]) continue;

            const auto& det1 = detectionData->detections[i];
            float x1 = imagePos.x + det1.bbox.x * scaleX;
            float y1 = imagePos.y + det1.bbox.y * scaleY;
            float x2 = imagePos.x + (det1.bbox.x + det1.bbox.width) * scaleX;
            float y2 = imagePos.y + (det1.bbox.y + det1.bbox.height) * scaleY;

            DetectionGroup group;
            group.indices.push_back(i);
            group.x1 = x1;
            group.y1 = y1;
            group.x2 = x2;
            group.y2 = y2;
            processed[i] = true;

            // Find other detections that overlap or are very close
            for (size_t j = i + 1; j < detectionData->detections.size(); ++j) {
                if (processed[j]) continue;

                const auto& det2 = detectionData->detections[j];
                float jx1 = imagePos.x + det2.bbox.x * scaleX;
                float jy1 = imagePos.y + det2.bbox.y * scaleY;
                float jx2 = imagePos.x + (det2.bbox.x + det2.bbox.width) * scaleX;
                float jy2 = imagePos.y + (det2.bbox.y + det2.bbox.height) * scaleY;

                // Check if boxes overlap or are within 30 pixels
                float threshold = 30.0f;
                bool isClose = !(jx2 + threshold < group.x1 || jx1 - threshold > group.x2 ||
                                jy2 + threshold < group.y1 || jy1 - threshold > group.y2);

                if (isClose) {
                    group.indices.push_back(j);
                    group.x1 = std::min(group.x1, jx1);
                    group.y1 = std::min(group.y1, jy1);
                    group.x2 = std::max(group.x2, jx2);
                    group.y2 = std::max(group.y2, jy2);
                    processed[j] = true;
                }
            }

            groups.push_back(group);
        }

        // Draw all detection boxes first
        for (const auto& detection : detectionData->detections) {
            // Scale detection box to display coordinates
            float x1 = imagePos.x + detection.bbox.x * scaleX;
            float y1 = imagePos.y + detection.bbox.y * scaleY;
            float x2 = imagePos.x + (detection.bbox.x + detection.bbox.width) * scaleX;
            float y2 = imagePos.y + (detection.bbox.y + detection.bbox.height) * scaleY;

            // Choose vibrant, distinct colors based on class ID - optimized for visibility
            ImU32 color;
            switch (detection.class_id) {
                case 0: color = IM_COL32(255, 69, 0, 255);    break; // Red Orange (OrangeRed)
                case 1: color = IM_COL32(50, 205, 50, 255);   break; // Lime Green
                case 2: color = IM_COL32(30, 144, 255, 255);  break; // Dodger Blue
                case 3: color = IM_COL32(255, 215, 0, 255);   break; // Gold
                case 4: color = IM_COL32(255, 20, 147, 255);  break; // Deep Pink
                case 5: color = IM_COL32(0, 206, 209, 255);   break; // Dark Turquoise
                case 6: color = IM_COL32(255, 140, 0, 255);   break; // Dark Orange
                case 7: color = IM_COL32(138, 43, 226, 255);  break; // Blue Violet
                case 8: color = IM_COL32(255, 105, 180, 255); break; // Hot Pink
                case 9: color = IM_COL32(220, 20, 60, 255);   break; // Crimson
                case 10: color = IM_COL32(127, 255, 0, 255);  break; // Chartreuse
                case 11: color = IM_COL32(70, 130, 180, 255); break; // Steel Blue
                case 12: color = IM_COL32(255, 99, 71, 255);  break; // Tomato
                case 13: color = IM_COL32(154, 205, 50, 255); break; // Yellow Green
                case 14: color = IM_COL32(255, 0, 255, 255);  break; // Magenta
                default:
                    // Advanced color generation for class IDs > 14
                    // Use Fibonacci-based golden angle for maximum color distinction
                    int hue = (detection.class_id * 222) % 360; // Golden angle * 360
                    float h = hue / 360.0f;

                    // Alternate between high and medium saturation for variety
                    float s = ((detection.class_id % 3) == 0) ? 0.95f : 0.75f;
                    // Alternate brightness for better contrast
                    float v = ((detection.class_id % 2) == 0) ? 1.0f : 0.85f;

                    // Convert HSV to RGB with optimized calculation
                    int hi = (int)(h * 6) % 6;
                    float f = h * 6 - hi;
                    float p = v * (1 - s);
                    float q = v * (1 - f * s);
                    float t = v * (1 - (1 - f) * s);

                    float r, g, b;
                    switch (hi) {
                        case 0: r = v; g = t; b = p; break;
                        case 1: r = q; g = v; b = p; break;
                        case 2: r = p; g = v; b = t; break;
                        case 3: r = p; g = q; b = v; break;
                        case 4: r = t; g = p; b = v; break;
                        default: r = v; g = p; b = q; break;
                    }

                    // Ensure minimum brightness for visibility
                    r = std::max(0.3f, r);
                    g = std::max(0.3f, g);
                    b = std::max(0.3f, b);

                    color = IM_COL32((int)(r * 255), (int)(g * 255), (int)(b * 255), 255);
                    break;
            }

            // Draw corner markers instead of full rectangle for cleaner look
            float cornerSize = 12.0f; // Length of corner lines
            float cornerThickness = 2.5f;

            // Top-left corner
            drawList->AddLine(ImVec2(x1, y1), ImVec2(x1 + cornerSize, y1), color, cornerThickness);
            drawList->AddLine(ImVec2(x1, y1), ImVec2(x1, y1 + cornerSize), color, cornerThickness);

            // Top-right corner
            drawList->AddLine(ImVec2(x2, y1), ImVec2(x2 - cornerSize, y1), color, cornerThickness);
            drawList->AddLine(ImVec2(x2, y1), ImVec2(x2, y1 + cornerSize), color, cornerThickness);

            // Bottom-left corner
            drawList->AddLine(ImVec2(x1, y2), ImVec2(x1 + cornerSize, y2), color, cornerThickness);
            drawList->AddLine(ImVec2(x1, y2), ImVec2(x1, y2 - cornerSize), color, cornerThickness);

            // Bottom-right corner
            drawList->AddLine(ImVec2(x2, y2), ImVec2(x2 - cornerSize, y2), color, cornerThickness);
            drawList->AddLine(ImVec2(x2, y2), ImVec2(x2, y2 - cornerSize), color, cornerThickness);
        }

        // Now draw grouped labels
        for (const auto& group : groups) {
            // Build combined label text for the group
            std::string groupLabel;
            for (size_t i = 0; i < group.indices.size(); ++i) {
                const auto& det = detectionData->detections[group.indices[i]];
                char detLabel[32];
                snprintf(detLabel, sizeof(detLabel), "[%d] %d%%",
                         det.class_id, (int)(det.confidence * 100));

                if (i > 0) groupLabel += " | ";
                groupLabel += detLabel;
            }

            // Calculate text size
            ImVec2 textSize = ImGui::CalcTextSize(groupLabel.c_str());
            float padding = 6.0f;

            // Position label at top of group bounding area
            ImVec2 labelPos = ImVec2(group.x1 + 2, group.y1 - textSize.y - 8);

            // Ensure label stays within image bounds
            if (labelPos.y < imagePos.y) {
                labelPos.y = group.y1 + 2; // Place inside if no room above
            }
            if (labelPos.x + textSize.x + padding > imagePos.x + imageSize.x) {
                labelPos.x = imagePos.x + imageSize.x - textSize.x - padding;
            }
            if (labelPos.x < imagePos.x) {
                labelPos.x = imagePos.x + 2;
            }

            // Draw semi-transparent background
            drawList->AddRectFilled(
                ImVec2(labelPos.x - padding/2, labelPos.y - padding/2),
                ImVec2(labelPos.x + textSize.x + padding/2, labelPos.y + textSize.y + padding/2),
                IM_COL32(0, 0, 0, 220), // Darker background for better contrast
                4.0f // Rounded corners
            );

            // Draw colored border (use first detection's color)
            const auto& firstDet = detectionData->detections[group.indices[0]];
            ImU32 borderColor;
            switch (firstDet.class_id) {
                case 0: borderColor = IM_COL32(255, 69, 0, 255);    break;
                case 1: borderColor = IM_COL32(50, 205, 50, 255);   break;
                case 2: borderColor = IM_COL32(30, 144, 255, 255);  break;
                case 3: borderColor = IM_COL32(255, 215, 0, 255);   break;
                case 4: borderColor = IM_COL32(255, 20, 147, 255);  break;
                case 5: borderColor = IM_COL32(0, 206, 209, 255);   break;
                case 6: borderColor = IM_COL32(255, 140, 0, 255);   break;
                case 7: borderColor = IM_COL32(138, 43, 226, 255);  break;
                case 8: borderColor = IM_COL32(255, 105, 180, 255); break;
                case 9: borderColor = IM_COL32(220, 20, 60, 255);   break;
                default: borderColor = IM_COL32(255, 255, 255, 255); break;
            }

            drawList->AddRect(
                ImVec2(labelPos.x - padding/2, labelPos.y - padding/2),
                ImVec2(labelPos.x + textSize.x + padding/2, labelPos.y + textSize.y + padding/2),
                borderColor,
                4.0f, // Rounded corners
                0,
                2.0f // Border thickness
            );

            // Draw text in white
            drawList->AddText(labelPos, IM_COL32(255, 255, 255, 255), groupLabel.c_str());
        }
    }

    // Draw mask overlay (for pixel seek mode) - simple and reliable approach
    if (detectionData->mask.has_value()) {
        const cv::Mat& mask = detectionData->mask.value();
        if (!mask.empty()) {
            // Convert mask to CPU for processing
            // Simple approach: draw circles for mask pixels (more efficient than rectangles)
            for (int y = 0; y < mask.rows; y += 2) { // Skip every other row for performance
                for (int x = 0; x < mask.cols; x += 2) { // Skip every other column for performance
                    if (mask.at<uint8_t>(y, x) > 0) {
                        float screenX = imagePos.x + x * scaleX;
                        float screenY = imagePos.y + y * scaleY;

                        // Draw a circle instead of rectangle for better visual appearance
                        float radius = std::max(scaleX, scaleY) * 1.5f;
                        drawList->AddCircleFilled(ImVec2(screenX, screenY), radius, IM_COL32(255, 255, 0, 120));
                    }
                }
            }
        }
    }
}

void Preview::DrawRoundedCornerBbox(ImDrawList* drawList, ImVec2 topLeft, ImVec2 bottomRight, ImU32 color, float thickness) {
    // Draw corner markers instead of full rectangle for cleaner look
    float cornerSize = 12.0f; // Length of corner lines
    
    // Top-left corner
    drawList->AddLine(ImVec2(topLeft.x, topLeft.y), ImVec2(topLeft.x + cornerSize, topLeft.y), color, thickness);
    drawList->AddLine(ImVec2(topLeft.x, topLeft.y), ImVec2(topLeft.x, topLeft.y + cornerSize), color, thickness);
    
    // Top-right corner
    drawList->AddLine(ImVec2(bottomRight.x, topLeft.y), ImVec2(bottomRight.x - cornerSize, topLeft.y), color, thickness);
    drawList->AddLine(ImVec2(bottomRight.x, topLeft.y), ImVec2(bottomRight.x, topLeft.y + cornerSize), color, thickness);
    
    // Bottom-left corner
    drawList->AddLine(ImVec2(topLeft.x, bottomRight.y), ImVec2(topLeft.x + cornerSize, bottomRight.y), color, thickness);
    drawList->AddLine(ImVec2(topLeft.x, bottomRight.y), ImVec2(topLeft.x, bottomRight.y - cornerSize), color, thickness);
    
    // Bottom-right corner
    drawList->AddLine(ImVec2(bottomRight.x, bottomRight.y), ImVec2(bottomRight.x - cornerSize, bottomRight.y), color, thickness);
    drawList->AddLine(ImVec2(bottomRight.x, bottomRight.y), ImVec2(bottomRight.x, bottomRight.y - cornerSize), color, thickness);
}

void Preview::DrawFOV(ImVec2 imagePos, ImVec2 imageSize, std::shared_ptr<OverlaySlot> overlaySlot, std::shared_ptr<KeyWatcher> keyWatcher, const config::Profile* profile) {
    if (!profile || !keyWatcher) return;  // no config applied yet

    ImDrawList* drawList = ImGui::GetWindowDrawList();

    // Calculate scaling factors from capture size to display size
    float scaleX = imageSize.x / frameWidth_;
    float scaleY = imageSize.y / frameHeight_;

    // Calculate center of the image in display coordinates
    float centerX = imagePos.x + imageSize.x * 0.5f;
    float centerY = imagePos.y + imageSize.y * 0.5f;

    // Determine which aimConfig to use based on KeyWatcher
    std::optional<config::Base> baseConfig;

    // Check if aim key is active
    if (keyWatcher->IsFlickKeyDown()) {
        baseConfig = profile->flick.base;
    } else {
        baseConfig = profile->aim.base;
    }

    // Check for dynamic FOV using KeyWatcher
    bool isDynamicFOV = false;
    if (baseConfig->fov.dynamic.enabled && keyWatcher->IsDynamicFovKeyDown(baseConfig.value())) {
        isDynamicFOV = true;
    }

    // Use normal FOV if dynamic is not active
    int fovSize = isDynamicFOV ? baseConfig->fov.dynamic.size : baseConfig->fov.size;
    // Convert FOV from capture coordinates to display coordinates
    float fovRadius = (fovSize / 2.0f) * std::min(scaleX, scaleY); // Use smaller scale to maintain circle

    // Choose FOV circle color and style - more visible but clean
    ImU32 fovColor = isDynamicFOV ? IM_COL32(255, 255, 0, 220) : IM_COL32(0, 255, 255, 180); // Yellow for dynamic, cyan for normal
    float thickness = 2.0f; // Slightly thicker for better visibility

    // Draw FOV circle - clean and simple
    drawList->AddCircle(ImVec2(centerX, centerY), fovRadius, fovColor, 64, thickness);

    // Draw crosshair center point for reference - smaller and cleaner
    drawList->AddCircleFilled(ImVec2(centerX, centerY), 1.0f, IM_COL32(255, 255, 255, 150));

    // Draw target aim point if available
    auto [overlay, overlayVersion] = overlaySlot->GetOverlay(lastOverlayVersion_);
    if (overlay && overlayVersion > lastOverlayVersion_ && overlay->aimPoint.has_value()) {
        lastOverlayVersion_ = overlayVersion;

        const cv::Point& aimPoint = overlay->aimPoint.value();

        const int offsetX = baseConfig->offset.x;
        const int offsetY = baseConfig->offset.y;

        // Scale aim point to display coordinates with offset
        float targetX = imagePos.x + (aimPoint.x + offsetX) * scaleX;
        float targetY = imagePos.y + (aimPoint.y + offsetY) * scaleY;

        // Target aim point styling - much more visible
        const ImU32 targetColor = isDynamicFOV ? IM_COL32(255, 215, 0, 255) : IM_COL32(255, 20, 147, 255); // Bright gold for dynamic, bright pink for normal
        const ImU32 targetOutline = IM_COL32(0, 0, 0, 255); // Solid black outline
        const ImU32 targetGlow = isDynamicFOV ? IM_COL32(255, 215, 0, 120) : IM_COL32(255, 20, 147, 120); // Glow effect
        const float targetRadius = 6.0f; // Larger radius
        const float crossSize = 12.0f; // Longer crosshair lines

        // Draw glow effect first
        drawList->AddCircleFilled(ImVec2(targetX, targetY), targetRadius + 3.0f, targetGlow);

        // Draw target crosshair - thicker and more visible
        drawList->AddLine(ImVec2(targetX - crossSize, targetY), ImVec2(targetX + crossSize, targetY), targetOutline, 4.0f);
        drawList->AddLine(ImVec2(targetX, targetY - crossSize), ImVec2(targetX, targetY + crossSize), targetOutline, 4.0f);
        drawList->AddLine(ImVec2(targetX - crossSize, targetY), ImVec2(targetX + crossSize, targetY), targetColor, 2.5f);
        drawList->AddLine(ImVec2(targetX, targetY - crossSize), ImVec2(targetX, targetY + crossSize), targetColor, 2.5f);

        // Draw target center circle - larger and more prominent
        drawList->AddCircleFilled(ImVec2(targetX, targetY), targetRadius + 2.0f, targetOutline);
        drawList->AddCircleFilled(ImVec2(targetX, targetY), targetRadius, targetColor);
        drawList->AddCircle(ImVec2(targetX, targetY), targetRadius, IM_COL32(255, 255, 255, 200), 32, 1.5f); // White ring

        // Draw connecting line from FOV center to target (if not at center) - much more visible
        float distance = std::sqrt((targetX - centerX) * (targetX - centerX) + (targetY - centerY) * (targetY - centerY));
        if (distance > 5.0f) { // Only draw line if target is away from center
            // Draw thicker, brighter connecting line with outline
            ImU32 lineColor = isDynamicFOV ? IM_COL32(255, 255, 0, 220) : IM_COL32(0, 255, 255, 220); // Much brighter
            ImU32 lineOutline = IM_COL32(0, 0, 0, 180); // Dark outline for contrast
            
            // Draw outline first (thicker)
            drawList->AddLine(ImVec2(centerX, centerY), ImVec2(targetX, targetY), lineOutline, 3.0f);
            // Draw main line on top
            drawList->AddLine(ImVec2(centerX, centerY), ImVec2(targetX, targetY), lineColor, 2.0f);
        }
    }
}
