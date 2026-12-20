#pragma once
#include "CaptureInterface.h"
#include "Config/ConfigTypes.h"
#include <wrl/client.h>
#include <dxgi1_2.h>
#include <d3d11.h>
#include <memory>
#include <atomic>
#include "DeviceManager.h"

using Microsoft::WRL::ComPtr;

namespace capture {

    class DXGICaptureSource : public CaptureSourceBase {
    public:
        DXGICaptureSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot);

        // Disable copy
        DXGICaptureSource(const DXGICaptureSource&) = delete;
        DXGICaptureSource& operator=(const DXGICaptureSource&) = delete;

        bool Initialize(const config::RemoteConfig& config) override;
        std::string GetSourceName() const override;

    protected:
        bool Connect() override;
        void Disconnect() override;
        bool IsConnected() const override;
        bool ReceiveFrame() override;

    private:
        bool InitializeDeviceManager();
        bool CreateStagingTexture();

    private:
        config::SharedConfig sharedConfig_;

        std::unique_ptr<DeviceManager> deviceManager_;
        ComPtr<IDXGIOutput1> output_;
        ComPtr<ID3D11Device> device_;
        ComPtr<ID3D11DeviceContext> context_;
        ComPtr<ID3D11Texture2D> stagingTexture_;
        ComPtr<IDXGIOutputDuplication> duplication_;

        std::atomic<bool> isConnected_{false};
        int offsetX_{0};
        int offsetY_{0};
        uint32_t frameCounter_{0};
    };

} // namespace capture