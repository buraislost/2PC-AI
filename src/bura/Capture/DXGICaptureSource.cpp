#include "DXGICaptureSource.h"
#include <opencv2/imgproc.hpp>
#include "Utils.h"

namespace capture {

    DXGICaptureSource::DXGICaptureSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot)
        : CaptureSourceBase(logger, frameSlot) {}

    bool DXGICaptureSource::Initialize(const config::RemoteConfig& config) {
        sharedConfig_.Store(config);

        if (!InitializeDeviceManager()) {
            logger_.error("Failed to initialize DeviceManager for DXGI capture");
            return false;
        }

        output_ = deviceManager_->GetOutput();
        device_ = deviceManager_->GetDevice();
        context_ = deviceManager_->GetContext();

        if (!output_ || !device_ || !context_) {
            logger_.error("Failed to get required DXGI components");
            return false;
        }

        DXGI_OUTPUT_DESC outputDesc;
        HRESULT hr = output_->GetDesc(&outputDesc);
        if (FAILED(hr)) {
            logger_.error("Failed to get output");
            return false;
        }

        int monitorWidth = outputDesc.DesktopCoordinates.right - outputDesc.DesktopCoordinates.left;
        int monitorHeight = outputDesc.DesktopCoordinates.bottom - outputDesc.DesktopCoordinates.top;

        // The exe is not DPI aware, so DesktopCoordinates is virtualized at scale > 100%.
        // Ask for the real pixel size of the display instead (ReceiveFrame re-centers from the texture size).
        DEVMODEW devMode{};
        devMode.dmSize = sizeof(devMode);
        if (EnumDisplaySettingsW(outputDesc.DeviceName, ENUM_CURRENT_SETTINGS, &devMode) &&
            devMode.dmPelsWidth > 0 && devMode.dmPelsHeight > 0) {
            monitorWidth = static_cast<int>(devMode.dmPelsWidth);
            monitorHeight = static_cast<int>(devMode.dmPelsHeight);
        }

        int captureSize;
        {
            auto cfg = sharedConfig_.Access();
            captureSize = cfg->capture.size;
        }

        if (monitorWidth < captureSize || monitorHeight < captureSize) {
            logger_.error("Capture size {}x{} exceeds monitor dimensions {}x{}",
                         captureSize, captureSize, monitorWidth, monitorHeight);
            return false;
        }

        if (captureSize <= 0) {
            logger_.error("Invalid capture size: {}", captureSize);
            return false;
        }

        offsetX_ = (monitorWidth - captureSize) / 2;
        offsetY_ = (monitorHeight - captureSize) / 2;

        if (!CreateStagingTexture()) {
            logger_.error("Failed to create staging texture");
            return false;
        }

        // Use base class buffer allocation
        AllocateFrameBuffer(captureSize, captureSize);

        return true;
    }

    std::string DXGICaptureSource::GetSourceName() const {
        return "Desktop";
    }

    bool DXGICaptureSource::Connect() {
        if (isConnected_) return true;

        HRESULT hr = output_->DuplicateOutput(device_.Get(), &duplication_);
        if (FAILED(hr)) {
            logger_.error("DuplicateOutput failed: {}", _com_error(hr).ErrorMessage());
            return false;
        }

        isConnected_ = true;
        frameCounter_ = 0;
        return true;
    }

    void DXGICaptureSource::Disconnect() {
        if (duplication_) {
            duplication_.Reset();
        }
        isConnected_ = false;
    }

    bool DXGICaptureSource::IsConnected() const {
        return isConnected_;
    }

    bool DXGICaptureSource::ReceiveFrame() {
        if (!duplication_) {
            isConnected_ = false;
            return false;
        }

        ComPtr<IDXGIResource> desktopResource;
        ComPtr<ID3D11Texture2D> desktopTexture;
        DXGI_OUTDUPL_FRAME_INFO frameInfo;

        // Acquire frame with reasonable timeout
        HRESULT hr = duplication_->AcquireNextFrame(16, &frameInfo, &desktopResource);
        if (hr == DXGI_ERROR_ACCESS_LOST) {
            isConnected_ = false;
            duplication_.Reset();
            return false;
        }
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            return false;
        }
        if (FAILED(hr)) {
            return false;
        }

        // Auto-release frame
        auto releaseFrame = [this](void*) { duplication_->ReleaseFrame(); };
        std::unique_ptr<void, decltype(releaseFrame)> guard(reinterpret_cast<void*>(1), releaseFrame);

        // Get texture
        if (FAILED(desktopResource->QueryInterface(IID_PPV_ARGS(&desktopTexture)))) {
            return false;
        }

        int captureSize;
        {
            auto cfg = sharedConfig_.Access();
            captureSize = cfg->capture.size;
        }

        // Center the crop on the real desktop texture size (not DesktopCoordinates, which DPI virtualization skews)
        D3D11_TEXTURE2D_DESC desktopDesc{};
        desktopTexture->GetDesc(&desktopDesc);
        if (desktopDesc.Width < static_cast<UINT>(captureSize) || desktopDesc.Height < static_cast<UINT>(captureSize)) {
            return false;
        }
        offsetX_ = (static_cast<int>(desktopDesc.Width) - captureSize) / 2;
        offsetY_ = (static_cast<int>(desktopDesc.Height) - captureSize) / 2;

        // Copy region to staging texture
        D3D11_BOX srcBox = {
            static_cast<UINT>(offsetX_),
            static_cast<UINT>(offsetY_),
            0,
            static_cast<UINT>(offsetX_ + captureSize),
            static_cast<UINT>(offsetY_ + captureSize),
            1
        };
        context_->CopySubresourceRegion(stagingTexture_.Get(), 0, 0, 0, 0, desktopTexture.Get(), 0, &srcBox);

        // Map staging texture
        D3D11_MAPPED_SUBRESOURCE mapped;
        if (FAILED(context_->Map(stagingTexture_.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            return false;
        }

        // Auto-unmap
        auto unmap = [this](void*) { context_->Unmap(stagingTexture_.Get(), 0); };
        std::unique_ptr<void, decltype(unmap)> unmapGuard(reinterpret_cast<void*>(1), unmap);

        // Convert and create frame
        try {
            cv::Mat sourceBGRA(captureSize, captureSize, CV_8UC4, mapped.pData, mapped.RowPitch);
            cv::cvtColor(sourceBGRA, reusableMat_, cv::COLOR_BGRA2RGB);
            frameCounter_++;
            return true;

        } catch (...) {
            return false;
        }
    }

    bool DXGICaptureSource::InitializeDeviceManager() {
        try {
            deviceManager_ = std::make_unique<DeviceManager>();
            if (!deviceManager_) {
                logger_.error("Failed to create DeviceManager instance");
                return false;
            }
            return true;
        } catch (const std::exception& e) {
            logger_.error("DeviceManager initialization failed: {}", e.what());
            return false;
        } catch (...) {
            logger_.error("Unknown exception during DeviceManager initialization");
            return false;
        }
    }

    bool DXGICaptureSource::CreateStagingTexture() {
        if (!device_) {
            logger_.error("Device is null, cannot create staging texture");
            return false;
        }

        int captureSize;
        {
            auto cfg = sharedConfig_.Access();
            captureSize = cfg->capture.size;
        }

        D3D11_TEXTURE2D_DESC stagingDesc = {};
        stagingDesc.Width = captureSize;
        stagingDesc.Height = captureSize;
        stagingDesc.MipLevels = 1;
        stagingDesc.ArraySize = 1;
        stagingDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        stagingDesc.SampleDesc.Count = 1;
        stagingDesc.SampleDesc.Quality = 0;
        stagingDesc.Usage = D3D11_USAGE_STAGING;
        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        stagingDesc.BindFlags = 0; // No binding for staging textures
        stagingDesc.MiscFlags = 0;

        HRESULT hr = device_->CreateTexture2D(&stagingDesc, nullptr, &stagingTexture_);
        if (FAILED(hr)) {
            logger_.error("CreateTexture2D failed: {}", _com_error(hr).ErrorMessage());
            return false;
        }

        if (!stagingTexture_) {
            logger_.error("Staging texture is null after creation");
            return false;
        }

        return true;
    }

} // namespace capture