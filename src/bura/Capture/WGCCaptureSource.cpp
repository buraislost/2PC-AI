#include "WGCCaptureSource.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.System.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <DispatcherQueue.h>

#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif

#include <opencv2/imgproc.hpp>

#pragma comment(lib, "windowsapp")
#pragma comment(lib, "RuntimeObject")

using namespace winrt;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;
using namespace winrt::Windows::Graphics::DirectX::Direct3D11;

namespace capture {

// WinRT state kept out of the header to avoid leaking winrt includes
struct WGCCaptureSource::WinRTState {
    IDirect3DDevice winrtDevice{nullptr};
    GraphicsCaptureItem captureItem{nullptr};
    Direct3D11CaptureFramePool framePool{nullptr};
    GraphicsCaptureSession session{nullptr};
    winrt::event_token frameArrivedToken{};

    // DispatcherQueue required for WGC on non-UI threads
    winrt::Windows::System::DispatcherQueueController dispatcherController{nullptr};
};

// Helper: get IDirect3DDevice from ID3D11Device
static IDirect3DDevice CreateDirect3DDevice(ID3D11Device* d3dDevice) {
    com_ptr<IDXGIDevice> dxgiDevice;
    check_hresult(d3dDevice->QueryInterface(IID_PPV_ARGS(dxgiDevice.put())));

    winrt::com_ptr<::IInspectable> inspectable;
    check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgiDevice.get(), inspectable.put()));

    return inspectable.as<IDirect3DDevice>();
}

// Helper: get ID3D11Texture2D from IDirect3DSurface
static Microsoft::WRL::ComPtr<ID3D11Texture2D> GetDXGIInterfaceFromObject(
    const winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DSurface& surface) {
    auto access = surface.as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    check_hresult(access->GetInterface(IID_PPV_ARGS(&texture)));
    return texture;
}

// Helper: enumerate monitors and find the primary HMONITOR
static HMONITOR GetPrimaryMonitor() {
    return MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

WGCCaptureSource::WGCCaptureSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot)
    : CaptureSourceBase(logger, std::move(frameSlot))
    , winrt_(std::make_unique<WinRTState>()) {}

WGCCaptureSource::~WGCCaptureSource() {
    Disconnect();
}

std::string WGCCaptureSource::GetSourceName() const {
    return "WGC";
}

bool WGCCaptureSource::IsWGCSupported() {
    return winrt::Windows::Foundation::Metadata::ApiInformation::IsTypePresent(
        L"Windows.Graphics.Capture.GraphicsCaptureSession");
}

bool WGCCaptureSource::IsWin11Build22000OrLater() {
    // Probe for the property itself: VerifyVersionInfoW reports build 9200 to executables without a
    // supportedOS manifest entry, which made this always false and left the border visible.
    return winrt::Windows::Foundation::Metadata::ApiInformation::IsPropertyPresent(
        L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsBorderRequired");
}

bool WGCCaptureSource::InitializeD3D11Device() {
    D3D_FEATURE_LEVEL featureLevel;
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        nullptr, 0, D3D11_SDK_VERSION,
        device_.GetAddressOf(), &featureLevel, context_.GetAddressOf());
    if (FAILED(hr)) {
        logger_.error("WGC: D3D11CreateDevice failed: 0x{:08X}", static_cast<unsigned>(hr));
        return false;
    }
    return true;
}

bool WGCCaptureSource::CreateStagingTexture(uint32_t width, uint32_t height) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    HRESULT hr = device_->CreateTexture2D(&desc, nullptr, stagingTexture_.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        logger_.error("WGC: CreateTexture2D staging failed: 0x{:08X}", static_cast<unsigned>(hr));
        return false;
    }
    return true;
}

bool WGCCaptureSource::TryDisableBorder() {
    if (!IsWin11Build22000OrLater()) {
        logger_.info("WGC: Win10 detected — yellow capture border cannot be disabled");
        return false;
    }
    try {
        winrt_->session.IsBorderRequired(false);
        logger_.info("WGC: capture border disabled (Win11 22000+)");
        return true;
    } catch (const winrt::hresult_error& e) {
        logger_.warn("WGC: IsBorderRequired(false) failed: {}", winrt::to_string(e.message()));
        return false;
    }
}

bool WGCCaptureSource::Initialize(const config::RemoteConfig& config) {
    config_ = config;

    if (!IsWGCSupported()) {
        logger_.error("WGC: Windows.Graphics.Capture not available (requires Win10 20H1+)");
        return false;
    }

    if (!InitializeD3D11Device()) return false;

    // Get monitor dimensions
    HMONITOR hmon = GetPrimaryMonitor();
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hmon, &mi)) {
        logger_.error("WGC: GetMonitorInfo failed");
        return false;
    }
    monitorWidth_ = mi.rcMonitor.right - mi.rcMonitor.left;
    monitorHeight_ = mi.rcMonitor.bottom - mi.rcMonitor.top;

    // Calculate center crop
    const int captureSize = config_.capture.size;
    auto [ox, oy] = CalculateCenterCrop(monitorWidth_, monitorHeight_);
    offsetX_ = ox;
    offsetY_ = oy;

    // Allocate the output RGB buffer
    AllocateFrameBuffer(captureSize, captureSize);

    // Create staging texture for CPU readback
    if (!CreateStagingTexture(captureSize, captureSize)) return false;

    // Phase 2 zero-copy: check if CUDA-D3D11 interop is available
    // TODO: Implement cudaD3D11GetDevice check and cudaGraphicsD3D11RegisterResource
    // For now, always use CPU path (useZeroCopy_ = false)
    useZeroCopy_ = false;
    logger_.info("WGC: zero-copy GPU path not yet enabled (Phase 2 pending)");

    logger_.info("WGC: initialized {}x{} monitor, crop offset ({},{}), output {}x{}, zero-copy={}",
                 monitorWidth_, monitorHeight_, offsetX_, offsetY_, captureSize, captureSize, useZeroCopy_);
    return true;
}

bool WGCCaptureSource::Connect() {
    try {
        // Ensure DispatcherQueue exists for this thread
        if (!winrt_->dispatcherController) {
            DispatcherQueueOptions opts{};
            opts.dwSize = sizeof(opts);
            opts.threadType = DQTYPE_THREAD_CURRENT;
            opts.apartmentType = DQTAT_COM_NONE;
            ABI::Windows::System::IDispatcherQueueController* rawController = nullptr;
            HRESULT hr = CreateDispatcherQueueController(opts, &rawController);
            if (SUCCEEDED(hr) && rawController) {
                winrt_->dispatcherController = {rawController, take_ownership_from_abi};
            }
            // Not fatal if it fails — the thread may already have one
        }

        // Create WinRT device wrapper
        winrt_->winrtDevice = CreateDirect3DDevice(device_.Get());

        // Create GraphicsCaptureItem for the primary monitor
        HMONITOR hmon = GetPrimaryMonitor();
        auto interop = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        GraphicsCaptureItem item{nullptr};
        check_hresult(interop->CreateForMonitor(
            hmon, winrt::guid_of<GraphicsCaptureItem>(), winrt::put_abi(item)));
        winrt_->captureItem = item;

        // Create frame pool (free-threaded for capture thread callback)
        winrt_->framePool = Direct3D11CaptureFramePool::CreateFreeThreaded(
            winrt_->winrtDevice,
            DirectXPixelFormat::B8G8R8A8UIntNormalized,
            2,  // double buffer for high refresh rate monitors
            item.Size());
        poolWidth_ = item.Size().Width;
        poolHeight_ = item.Size().Height;

        // Set up frame arrival callback
        winrt_->frameArrivedToken = winrt_->framePool.FrameArrived(
            [this](auto&&, auto&&) {
                std::lock_guard<std::mutex> lock(frameMutex_);
                frameReady_ = true;
                frameCv_.notify_one();
            });

        // Create and start the capture session
        winrt_->session = winrt_->framePool.CreateCaptureSession(item);
        winrt_->session.IsCursorCaptureEnabled(false);

        // Minimize frame delivery interval for high refresh rate monitors (540Hz+)
        try {
            winrt_->session.MinUpdateInterval(winrt::Windows::Foundation::TimeSpan{ std::chrono::milliseconds(1) });
            logger_.info("WGC: MinUpdateInterval set to 1ms");
        } catch (...) {
            logger_.warn("WGC: MinUpdateInterval not supported on this OS version");
        }

        if (config_.capture.wgc.disable_border) { TryDisableBorder(); }
        winrt_->session.StartCapture();

        isConnected_ = true;
        logger_.info("WGC: capture session started");
        return true;
    } catch (const winrt::hresult_error& e) {
        logger_.error("WGC: Connect failed: {}", winrt::to_string(e.message()));
        return false;
    }
}

void WGCCaptureSource::Disconnect() {
    isConnected_ = false;
    if (winrt_->session) {
        try { winrt_->session.Close(); } catch (...) {}
        winrt_->session = nullptr;
    }
    if (winrt_->framePool) {
        try {
            winrt_->framePool.FrameArrived(winrt_->frameArrivedToken);
            winrt_->framePool.Close();
        } catch (...) {}
        winrt_->framePool = nullptr;
    }
    winrt_->captureItem = nullptr;
    winrt_->winrtDevice = nullptr;
    stagingTexture_.Reset();
}

bool WGCCaptureSource::IsConnected() const {
    return isConnected_.load();
}

bool WGCCaptureSource::ReceiveFrame() {
    // Wait for a frame with timeout
    {
        std::unique_lock<std::mutex> lock(frameMutex_);
        if (!frameCv_.wait_for(lock, std::chrono::milliseconds(100), [this] { return frameReady_; })) {
            return false;  // timeout, no frame
        }
        frameReady_ = false;
    }

    try {
        auto frame = winrt_->framePool.TryGetNextFrame();
        if (!frame) return false;

        // Resolution change: recreate the pool at the new content size, otherwise frames keep the old
        // size and the crop box can fall outside the texture (copy skipped -> stale image).
        {
            const auto cs = frame.ContentSize();
            if (cs.Width != poolWidth_ || cs.Height != poolHeight_) {
                frame.Close();
                winrt_->framePool.Recreate(winrt_->winrtDevice, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, cs);
                poolWidth_ = cs.Width;
                poolHeight_ = cs.Height;
                return false;
            }
        }

        auto surface = frame.Surface();
        auto srcTexture = GetDXGIInterfaceFromObject(surface);

        const int captureSize = config_.capture.size;

        if (useZeroCopy_) {
            // Phase 2: Store GPU texture for direct CUDA consumption
            // TODO: Use cudaGraphicsD3D11RegisterResource to register srcTexture,
            // map it with cudaGraphicsMapResources, get device pointer via
            // cudaGraphicsSubResourceGetMappedArray, then call
            // frameSlot_->UpdateFrameGPU({devicePtr, captureSize, captureSize, pitch});
            // For now, fall through to CPU path
            lastCapturedTexture_ = srcTexture;
        } else {
            // CPU path: copy center crop region from captured texture to staging
            // Center the crop on the ACTUAL frame size (monitor size from GetMonitorInfo can be
            // DPI-virtualized and differ from the real texture size, causing an off-center crop).
            const auto contentSize = frame.ContentSize();
            const int frameW = contentSize.Width;
            const int frameH = contentSize.Height;
            if (frameW < captureSize || frameH < captureSize) {
                logger_.warn("WGC: frame {}x{} smaller than capture size {}", frameW, frameH, captureSize);
                frame.Close();
                return false;
            }
            offsetX_ = (frameW - captureSize) / 2;
            offsetY_ = (frameH - captureSize) / 2;

            D3D11_BOX srcBox{};
            srcBox.left = offsetX_;
            srcBox.top = offsetY_;
            srcBox.right = offsetX_ + captureSize;
            srcBox.bottom = offsetY_ + captureSize;
            srcBox.front = 0;
            srcBox.back = 1;
            context_->CopySubresourceRegion(stagingTexture_.Get(), 0, 0, 0, 0,
                                             srcTexture.Get(), 0, &srcBox);

            // Map staging texture for CPU read
            D3D11_MAPPED_SUBRESOURCE mapped{};
            HRESULT hr = context_->Map(stagingTexture_.Get(), 0, D3D11_MAP_READ, 0, &mapped);
            if (FAILED(hr)) {
                logger_.warn("WGC: Map failed: 0x{:08X}", static_cast<unsigned>(hr));
                return false;
            }

            // Convert BGRA -> RGB into reusableMat_
            cv::Mat bgraMat(captureSize, captureSize, CV_8UC4, mapped.pData, mapped.RowPitch);
            cv::cvtColor(bgraMat, reusableMat_, cv::COLOR_BGRA2RGB);

            context_->Unmap(stagingTexture_.Get(), 0);
        }

        frame.Close();
        // metrics_.RecordFrame() is called by the capture loop (counting here would double the FPS)
        return true;
    } catch (const winrt::hresult_error& e) {
        logger_.warn("WGC: ReceiveFrame error: {}", winrt::to_string(e.message()));
        return false;
    }
}

} // namespace capture
