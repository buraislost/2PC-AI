// NetworkCaptureSource.cpp - MJPEG network stream capture via FFmpeg
#include "NetworkCaptureSource.h"
#include <opencv2/imgproc.hpp>

namespace capture {

    // Stream address for logs: hides user:pass@ and drops the query string
    static std::string RedactUri(const std::string& uri) {
        std::string out = uri;
        const size_t scheme = out.find("://");
        const size_t start = scheme == std::string::npos ? 0 : scheme + 3;
        const size_t at = out.rfind('@');
        if (at != std::string::npos && at >= start) {
            out.replace(start, at - start, "***");
        }
        const size_t query = out.find_first_of("?#", start);
        if (query != std::string::npos) {
            out.erase(query);
        }
        return out;
    }

    NetworkCaptureSource::NetworkCaptureSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot)
        : CaptureSourceBase(logger, frameSlot) {
        avformat_network_init();
    }

    NetworkCaptureSource::~NetworkCaptureSource() {
        Stop();
        CleanupFFmpeg();

        avformat_network_deinit();
    }

    bool NetworkCaptureSource::Initialize(const config::RemoteConfig& config) {
        config_ = config;

        // Use base class buffer allocation
        int captureSize = config_.capture.size;
        AllocateFrameBuffer(captureSize, captureSize);

        // Get crop offset from config
        cropOffsetX_ = config_.capture.udp.offset_x;
        cropOffsetY_ = config_.capture.udp.offset_y;
        logger_.info("NetworkCaptureSource: crop offset ({}, {})", cropOffsetX_, cropOffsetY_);

        return true;
    }

    std::string NetworkCaptureSource::GetSourceName() const {
        return RedactUri(config_.capture.udp.uri);
    }

    bool NetworkCaptureSource::Connect() {
        if (isConnected_) return true;

        CleanupFFmpeg();
        if (!InitializeFFmpeg()) {
            return false;
        }

        AVDictionary* options = nullptr;

        // Optimized for MJPEG
        av_dict_set(&options, "fflags", "nobuffer+discardcorrupt+fastseek", 0);
        av_dict_set(&options, "flush_packets", "1", 0);
        av_dict_set(&options, "max_delay", "0", 0);
        av_dict_set(&options, "analyzeduration", "1", 0);
        av_dict_set(&options, "probesize", "32768", 0);
        av_dict_set(&options, "avioflags", "direct", 0);
        av_dict_set(&options, "buffer_size", "524288", 0);
        av_dict_set(&options, "rtbufsize", "2097152", 0);
        av_dict_set(&options, "reorder_queue_size", "0", 0);
        av_dict_set(&options, "timeout", "5000", 0);

        av_dict_set(&options, "threads", "2", 0);
        av_dict_set(&options, "thread_type", "frame", 0);

        av_dict_set(&options, "drop_pkts_on_overflow", "1", 0);
        av_dict_set(&options, "fpsprobesize", "1", 0);

        int ret = avformat_open_input(&fmtCtx_, config_.capture.udp.uri.c_str(), nullptr, &options);
        av_dict_free(&options);

        if (ret < 0) {
            char error_buf[AV_ERROR_MAX_STRING_SIZE];
            av_strerror(ret, error_buf, AV_ERROR_MAX_STRING_SIZE);
            logger_.error("Failed to open network stream: {}", error_buf);
            return false;
        }

        // Skip expensive stream analysis - assume first stream is video
        videoStreamIdx_ = 0;
        if (fmtCtx_->nb_streams == 0) {
            logger_.error("No streams found");
            return false;
        }

        isConnected_ = true;
        consecutiveErrors_ = 0;
        logger_.info("Successfully connected to stream: {}", RedactUri(config_.capture.udp.uri));
        return true;
    }

    void NetworkCaptureSource::Disconnect() {
        CleanupFFmpeg();
        isConnected_ = false;
    }

    bool NetworkCaptureSource::IsConnected() const {
        return isConnected_;
    }

    bool NetworkCaptureSource::ReceiveFrame() {
        if (!fmtCtx_ || !packet_) {
            isConnected_ = false;
            return false;
        }

        // Blocking read
        int ret = av_read_frame(fmtCtx_, packet_);
        if (ret < 0) {
            consecutiveErrors_++;

            if (ret == AVERROR_EOF) {
                logger_.info("End of stream reached");
                isConnected_ = false;
                return false;
            }

            // Too many consecutive errors - disconnect
            if (consecutiveErrors_ >= MAX_CONSECUTIVE_ERRORS) {
                logger_.error("Too many consecutive errors, disconnecting");
                isConnected_ = false;
                return false;
            }

            return false;
        }

        // Reset error counter on successful read
        consecutiveErrors_ = 0;

        // Process video packets only
        if (packet_->stream_index != videoStreamIdx_ || packet_->size <= 0) {
            av_packet_unref(packet_);
            return false;
        }

        bool success = ProcessFrame(packet_->data, packet_->size);
        av_packet_unref(packet_);

        return success;
    }

    bool NetworkCaptureSource::InitializeFFmpeg() {
        fmtCtx_ = avformat_alloc_context();
        if (!fmtCtx_) return false;

        // Low-latency flags
        fmtCtx_->flags |= AVFMT_FLAG_NOBUFFER | AVFMT_FLAG_FLUSH_PACKETS;
        fmtCtx_->max_delay = 0;

        // Abort blocking open/read calls once Stop() has been requested, so shutdown cannot hang
        fmtCtx_->interrupt_callback.callback = &NetworkCaptureSource::InterruptCallback;
        fmtCtx_->interrupt_callback.opaque = this;

        packet_ = av_packet_alloc();
        if (!packet_) {
            avformat_free_context(fmtCtx_);
            fmtCtx_ = nullptr;
            return false;
        }

        return true;
    }

    int NetworkCaptureSource::InterruptCallback(void* opaque) {
        const auto* self = static_cast<const NetworkCaptureSource*>(opaque);
        return self->running_.load() ? 0 : 1;
    }

    void NetworkCaptureSource::CleanupFFmpeg() {
        if (packet_) {
            av_packet_free(&packet_);
            packet_ = nullptr;
        }
        if (fmtCtx_) {
            avformat_close_input(&fmtCtx_);
            fmtCtx_ = nullptr;
        }
        videoStreamIdx_ = -1;
    }

    bool NetworkCaptureSource::ProcessFrame(const uint8_t* data, size_t dataSize) {
        if (dataSize < 10) {
            return false;
        }

        // Decode with the shared JpegDecoder and crop to the capture size
        return jpegDecoder_.DecodeAndCrop(data, dataSize, rgbBuffer_.get(),
                                          frameWidth_, frameHeight_,
                                          cropOffsetX_, cropOffsetY_);
    }

} // namespace capture
