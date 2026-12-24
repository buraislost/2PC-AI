#pragma once
#include "CaptureInterface.h"
#include "Config/ConfigTypes.h"
#include <wrl/client.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <atomic>
#include <mutex>
#include <condition_variable>

// Forward declarations for WinRT types (avoid pulling winrt headers here)
struct ID3D11Texture2D;

namespace capture {

class WGCCaptureSource : public CaptureSourceBase {
public:
    WGCCaptureSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot);
    ~WGCCaptureSource() override;

    WGCCaptureSource(const WGCCaptureSource&) = delete;
    WGCCaptureSource& operator=(const WGCCaptureSource&) = delete;

    bool Initialize(const config::RemoteConfig& config) override;
    std::string GetSourceName() const override;

protected:
    bool Connect() override;
    void Disconnect() override;
    bool IsConnected() const override;
    bool ReceiveFrame() override;

private:
    bool InitializeD3D11Device();
    bool CreateStagingTexture(uint32_t width, uint32_t height);
    bool TryDisableBorder();
    static bool IsWGCSupported();
    static bool IsWin11Build22000OrLater();

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> stagingTexture_;

    // WinRT capture session state (opaque pointers; actual WinRT types in .cpp)
    struct WinRTState;
    std::unique_ptr<WinRTState> winrt_;

    std::atomic<bool> isConnected_{false};
    int poolWidth_{0};   // current frame pool size (winrt types are kept out of this header)
    int poolHeight_{0};
    int offsetX_{0};
    int offsetY_{0};
    uint32_t monitorWidth_{0};
    uint32_t monitorHeight_{0};

    // Phase 2 zero-copy: GPU-side frame for direct CUDA consumption
    bool useZeroCopy_{false};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> lastCapturedTexture_;

    // Frame arrival signaling from WinRT callback
    std::mutex frameMutex_;
    std::condition_variable frameCv_;
    bool frameReady_{false};
};

} // namespace capture
