#include "NDICaptureSource.h"
#include <opencv2/imgproc.hpp>

namespace capture {

    NDICaptureSource::NDICaptureSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot)
        : CaptureSourceBase(logger, frameSlot) {
        if (!NDIlib_initialize()) {
            throw std::runtime_error("Failed to initialize NDI");
        }

        finder_ = NDIlib_find_create_v2(nullptr);
        if (!finder_) {
            NDIlib_destroy();
            throw std::runtime_error("Failed to create NDI finder");
        }
    }

    NDICaptureSource::~NDICaptureSource() {
        Disconnect();
        if (finder_) {
            NDIlib_find_destroy(finder_);
        }
        NDIlib_destroy();
    }

    bool NDICaptureSource::Initialize(const config::RemoteConfig& config) {
        config_ = config;

        // Get crop offset from config
        cropOffsetX_ = config_.capture.ndi.offset_x;
        cropOffsetY_ = config_.capture.ndi.offset_y;

        // Use base class buffer allocation
        int captureSize = config_.capture.size;
        AllocateFrameBuffer(captureSize, captureSize);

        logger_.info("NDI initialized with {}x{} buffer ({}KB), crop offset ({}, {})",
                    frameWidth_, frameHeight_, bufferSize_ / 1024, cropOffsetX_, cropOffsetY_);
        return true;
    }

    std::string NDICaptureSource::GetSourceName() const {
        return selectedSourceName_.empty() ? "NDI Source" : selectedSourceName_;
    }

    bool NDICaptureSource::Connect() {
        if (isConnected_) return true;

        if (!FindSources()) {
            return false;
        }

        uint32_t sourceCount = 0;
        const NDIlib_source_t* sources = NDIlib_find_get_current_sources(finder_, &sourceCount);
        if (sourceCount == 0) {
            return false;
        }

        // Print all available sources
        logger_.info("Found {} NDI source(s):", sourceCount);
        for (uint32_t i = 0; i < sourceCount; ++i) {
            if (sources[i].p_ndi_name) {
                logger_.info("  [{}] Name: '{}', URL: '{}'",
                    i,
                    sources[i].p_ndi_name,
                    sources[i].p_url_address ? sources[i].p_url_address : "N/A");
            }
        }

        // Find source containing "OBS"
        const NDIlib_source_t* obsSource = nullptr;
        for (uint32_t i = 0; i < sourceCount; ++i) {
            if (sources[i].p_ndi_name) {
                std::string sourceName = sources[i].p_ndi_name;
                // Check if source name contains "OBS" (case-sensitive)
                if (sourceName.find("OBS") != std::string::npos) {
                    obsSource = &sources[i];
                    selectedSourceName_ = sourceName;
                    logger_.info("Selected source containing 'OBS': '{}'", sourceName);
                    break;
                }
            }
        }

        if (!obsSource) {
            logger_.warn("No source containing 'OBS' found among {} available sources", sourceCount);
            return false;
        }

        NDIlib_recv_create_v3_t recvDesc{};
        recvDesc.source_to_connect_to = *obsSource;
        recvDesc.color_format = NDIlib_recv_color_format_BGRX_BGRA;
        recvDesc.bandwidth = NDIlib_recv_bandwidth_highest;  // Receive full resolution frames
        recvDesc.allow_video_fields = false;

        receiver_ = NDIlib_recv_create_v3(&recvDesc);
        if (!receiver_) {
            return false;
        }

        isConnected_ = true;
        frameCounter_ = 0;
        logger_.info("Connected to NDI source: {}", selectedSourceName_);
        return true;
    }

    void NDICaptureSource::Disconnect() {
        if (receiver_) {
            NDIlib_recv_destroy(receiver_);
            receiver_ = nullptr;
        }
        isConnected_ = false;
    }

    bool NDICaptureSource::IsConnected() const {
        return isConnected_;
    }

    bool NDICaptureSource::ReceiveFrame() {
        if (!isConnected_) return false;

        NDIlib_video_frame_v2_t vframe{};

        NDIlib_frame_type_e frameType = NDIlib_recv_capture_v2(receiver_, &vframe, nullptr, nullptr, 100);

        switch (frameType) {
            case NDIlib_frame_type_none:
                return false;
            case NDIlib_frame_type_video:
                break;
            case NDIlib_frame_type_error:
                logger_.error("NDI connection error detected");
                isConnected_ = false;
                return false;
            default:
                return false;
        }

        if (!vframe.p_data) {
            NDIlib_recv_free_video_v2(receiver_, &vframe);
            return false;
        }

        bool needsCrop = (static_cast<int>(vframe.xres) != frameWidth_ ||
                          static_cast<int>(vframe.yres) != frameHeight_);
        bool success = false;

        // Use base class helper for crop offset calculation
        auto [actualOffsetX, actualOffsetY] = needsCrop
            ? CalculateCenterCrop(vframe.xres, vframe.yres)
            : std::make_pair(0, 0);

        try {
            switch (vframe.FourCC) {
                case NDIlib_FourCC_video_type_BGRA:
                case NDIlib_FourCC_video_type_BGRX: {
                    cv::Mat sourceBGRA(vframe.yres, vframe.xres, CV_8UC4, vframe.p_data, vframe.line_stride_in_bytes);
                    if (needsCrop) {
                        if (actualOffsetX + frameWidth_ > static_cast<int>(vframe.xres) ||
                            actualOffsetY + frameHeight_ > static_cast<int>(vframe.yres)) {
                            break;
                        }
                        cv::Rect cropRect(actualOffsetX, actualOffsetY, frameWidth_, frameHeight_);
                        cv::cvtColor(sourceBGRA(cropRect), reusableMat_, cv::COLOR_BGRA2RGB);
                    } else {
                        cv::cvtColor(sourceBGRA, reusableMat_, cv::COLOR_BGRA2RGB);
                    }
                    success = true;
                    break;
                }

                case NDIlib_FourCC_video_type_RGBA:
                case NDIlib_FourCC_video_type_RGBX: {
                    cv::Mat sourceRGBA(vframe.yres, vframe.xres, CV_8UC4, vframe.p_data, vframe.line_stride_in_bytes);
                    if (needsCrop) {
                        if (actualOffsetX + frameWidth_ > static_cast<int>(vframe.xres) ||
                            actualOffsetY + frameHeight_ > static_cast<int>(vframe.yres)) {
                            break;
                        }
                        cv::Rect cropRect(actualOffsetX, actualOffsetY, frameWidth_, frameHeight_);
                        cv::cvtColor(sourceRGBA(cropRect), reusableMat_, cv::COLOR_RGBA2RGB);
                    } else {
                        cv::cvtColor(sourceRGBA, reusableMat_, cv::COLOR_RGBA2RGB);
                    }
                    success = true;
                    break;
                }

                case NDIlib_FourCC_video_type_UYVY: {
                    cv::Mat sourceUYVY(vframe.yres, vframe.xres, CV_8UC2, vframe.p_data, vframe.line_stride_in_bytes);
                    if (needsCrop) {
                        if (actualOffsetX + frameWidth_ > static_cast<int>(vframe.xres) ||
                            actualOffsetY + frameHeight_ > static_cast<int>(vframe.yres)) {
                            break;
                        }
                        cv::Rect cropRect(actualOffsetX, actualOffsetY, frameWidth_, frameHeight_);
                        cv::cvtColor(sourceUYVY(cropRect), reusableMat_, cv::COLOR_YUV2RGB_UYVY);
                    } else {
                        cv::cvtColor(sourceUYVY, reusableMat_, cv::COLOR_YUV2RGB_UYVY);
                    }
                    success = true;
                    break;
                }

                default:
                    logger_.error("Unsupported NDI pixel format: FourCC={}", static_cast<uint32_t>(vframe.FourCC));
                    break;
            }

            if (success) {
                frameCounter_++;
            }
        } catch (const std::exception& e) {
            logger_.error("Frame processing failed: {}", e.what());
            success = false;
        }

        NDIlib_recv_free_video_v2(receiver_, &vframe);
        return success;
    }

    bool NDICaptureSource::FindSources() {
        uint32_t sourceCount = 0;
        constexpr int maxRetries = 5;

        for (int retry = 0; retry < maxRetries && sourceCount == 0; ++retry) {
            NDIlib_find_wait_for_sources(finder_, 1000);
            const NDIlib_source_t* sources = NDIlib_find_get_current_sources(finder_, &sourceCount);

            if (sourceCount == 0) {
                logger_.warn("No NDI sources found, retrying ({}/{})", retry + 1, maxRetries);
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
        }

        return sourceCount > 0;
    }

} // namespace capture