#pragma once
#include "CaptureInterface.h"
#include "JpegDecoder.h"
#include "Config/ConfigTypes.h"
#include <memory>
#include <atomic>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}

namespace capture {

    class NetworkCaptureSource : public CaptureSourceBase {
    public:
        NetworkCaptureSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot);
        ~NetworkCaptureSource();

        bool Initialize(const config::RemoteConfig& config) override;
        std::string GetSourceName() const override;

    protected:
        bool Connect() override;
        void Disconnect() override;
        bool IsConnected() const override;
        bool ReceiveFrame() override;

    private:
        bool InitializeFFmpeg();
        void CleanupFFmpeg();
        static int InterruptCallback(void* opaque);  // AVIOInterruptCB: non-zero aborts blocking I/O
        bool ProcessFrame(const uint8_t* jpegData, size_t jpegSize);

    private:
        // FFmpeg components
        AVFormatContext* fmtCtx_{nullptr};
        AVPacket* packet_{nullptr};
        int videoStreamIdx_{-1};

        // Shared JPEG decoder
        JpegDecoder jpegDecoder_;

        std::atomic<bool> isConnected_{false};
        int consecutiveErrors_{0};

        static constexpr int MAX_CONSECUTIVE_ERRORS = 10;
    };

} // namespace capture
