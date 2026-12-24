#pragma once
#include "CaptureInterface.h"
#include "JpegDecoder.h"
#include "Config/ConfigTypes.h"
#include <memory>
#include <atomic>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace capture {

    class CaptureCardSource : public CaptureSourceBase, public IMFSourceReaderCallback {
    public:
        CaptureCardSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot);
        ~CaptureCardSource();

        bool Initialize(const config::RemoteConfig& config) override;
        std::string GetSourceName() const override;

        // IMFSourceReaderCallback
        STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
        STDMETHODIMP_(ULONG) AddRef() override;
        STDMETHODIMP_(ULONG) Release() override;
        STDMETHODIMP OnReadSample(HRESULT hrStatus, DWORD dwStreamIndex, DWORD dwStreamFlags,
                                  LONGLONG llTimestamp, IMFSample* pSample) override;
        STDMETHODIMP OnFlush(DWORD dwStreamIndex) override { return S_OK; }
        STDMETHODIMP OnEvent(DWORD dwStreamIndex, IMFMediaEvent* pEvent) override { return S_OK; }

    protected:
        bool Connect() override;
        void Disconnect() override;
        bool IsConnected() const override;
        bool ReceiveFrame() override;

    private:
        bool InitializeCaptureDevice();
        void CleanupCaptureDevice();
        bool ProcessNV12Frame(BYTE* data);
        bool ProcessMJPEGFrame(BYTE* data, DWORD dataSize);
        bool DecodeSample(IMFSample* pSample);

    private:
        std::atomic<bool> isConnected_{false};
        volatile LONG refCount_{1};
        int deviceIndex_{0};

        // Frame signaling: decode happens in OnReadSample callback thread
        HANDLE frameEvent_{nullptr};          // auto-reset event, signaled when frame decoded
        std::atomic<bool> canDecode_{true};   // gate: safe to write reusableMat_?
        uint32_t frameCounter_{0};

        // Capture dimensions (device resolution)
        int captureWidth_{0};
        int captureHeight_{0};

        // Color format from proto
        config::CaptureCardColorFormat colorFormat_;

        // Pre-calculated crop offsets
        int cropX_{0};
        int cropY_{0};
        int uvOffset_{0};
        int copyWidth_{0};   // video area copied into the output (<= capture.size)
        int copyHeight_{0};
        int padX_{0};        // where that area lands in the output
        int padY_{0};
        cv::Mat padMat_;     // MJPEG scratch buffer when padding

        // Media Foundation components
        ComPtr<IMFMediaSource> mediaSource_;
        ComPtr<IMFSourceReader> sourceReader_;
        DWORD videoStreamIndex_{0};

        // Shared JPEG decoder for MJPEG
        JpegDecoder jpegDecoder_;
    };

} // namespace capture