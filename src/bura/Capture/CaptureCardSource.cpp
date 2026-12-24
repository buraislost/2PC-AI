#include "CaptureCardSource.h"
#include <opencv2/opencv.hpp>
#include <opencv2/imgproc.hpp>
#include <mfapi.h>
#include <mferror.h>
#include <shlwapi.h>

#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "shlwapi.lib")

namespace capture {

CaptureCardSource::CaptureCardSource(spdlog::logger& logger, std::shared_ptr<FrameSlot> frameSlot)
    : CaptureSourceBase(logger, frameSlot) {
    frameEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);  // auto-reset
    HRESULT hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) {
        logger_.error("Failed to initialize Media Foundation: 0x{:X}", hr);
    }
}

CaptureCardSource::~CaptureCardSource() {
    Disconnect();
    MFShutdown();
    if (frameEvent_) {
        CloseHandle(frameEvent_);
    }
}

// IUnknown methods
STDMETHODIMP CaptureCardSource::QueryInterface(REFIID riid, void** ppv) {
    static const QITAB qit[] = {
        QITABENT(CaptureCardSource, IMFSourceReaderCallback),
        { 0 }
    };
    return QISearch(this, qit, riid, ppv);
}

STDMETHODIMP_(ULONG) CaptureCardSource::AddRef() {
    return InterlockedIncrement(&refCount_);
}

STDMETHODIMP_(ULONG) CaptureCardSource::Release() {
    LONG count = InterlockedDecrement(&refCount_);
    if (count == 0) {
        delete this;
    }
    return count;
}

// Async callback - decode frame directly here to avoid thread handoff latency
STDMETHODIMP CaptureCardSource::OnReadSample(HRESULT hrStatus, DWORD dwStreamIndex,
                                              DWORD dwStreamFlags, LONGLONG llTimestamp,
                                              IMFSample* pSample) {
    if (SUCCEEDED(hrStatus) && pSample && !(dwStreamFlags & MF_SOURCE_READERF_STREAMTICK)) {
        // Only decode if capture thread is ready (previous frame consumed)
        if (canDecode_.load(std::memory_order_acquire)) {
            if (DecodeSample(pSample)) {
                canDecode_.store(false, std::memory_order_release);
                SetEvent(frameEvent_);
            }
        }
    }

    // Request next frame immediately (async)
    if (isConnected_.load(std::memory_order_acquire)) {
        sourceReader_->ReadSample(videoStreamIndex_, 0, nullptr, nullptr, nullptr, nullptr);
    }

    return S_OK;
}

bool CaptureCardSource::DecodeSample(IMFSample* pSample) {
    ComPtr<IMFMediaBuffer> buffer;
    DWORD bufferCount = 0;
    pSample->GetBufferCount(&bufferCount);

    // Fast path: single buffer (most common)
    if (bufferCount == 1) {
        if (SUCCEEDED(pSample->GetBufferByIndex(0, &buffer))) {
            BYTE* data;
            DWORD dataSize = 0;
            if (SUCCEEDED(buffer->Lock(&data, nullptr, &dataSize))) {
                bool result = (colorFormat_ == config::CaptureCardColorFormat::MJPEG)
                    ? ProcessMJPEGFrame(data, dataSize)
                    : ProcessNV12Frame(data);
                buffer->Unlock();
                return result;
            }
        }
    }

    // Slow path: multiple buffers
    if (SUCCEEDED(pSample->ConvertToContiguousBuffer(&buffer))) {
        BYTE* data;
        DWORD dataSize = 0;
        if (SUCCEEDED(buffer->Lock(&data, nullptr, &dataSize))) {
            bool result = (colorFormat_ == config::CaptureCardColorFormat::MJPEG)
                ? ProcessMJPEGFrame(data, dataSize)
                : ProcessNV12Frame(data);
            buffer->Unlock();
            return result;
        }
    }

    return false;
}

bool CaptureCardSource::Initialize(const config::RemoteConfig& config) {
    config_ = config;

    // Set capture dimensions and format from config
    captureWidth_ = config.capture.capture_card.width;
    captureHeight_ = config.capture.capture_card.height;
    colorFormat_ = config.capture.capture_card.color_format;

    // Use base class buffer allocation (output size = config.capture.size)
    int outputSize = config.capture.size;
    AllocateFrameBuffer(outputSize, outputSize);

    // Pre-calculate crop offsets for hot path performance
    // The output stays capture.size (aim math is centered on it). When the video is smaller, only the
    // available area is copied, centered, and the rest stays black. NV12 needs even dimensions.
    copyWidth_ = std::min(frameWidth_, captureWidth_) & ~1;
    copyHeight_ = std::min(frameHeight_, captureHeight_) & ~1;
    padX_ = (frameWidth_ - copyWidth_) / 2;
    padY_ = (frameHeight_ - copyHeight_) / 2;
    cropX_ = (captureWidth_ - copyWidth_) / 2;
    cropY_ = (captureHeight_ - copyHeight_) / 2;
    reusableMat_.setTo(cv::Scalar::all(0));
    if (copyWidth_ < frameWidth_ || copyHeight_ < frameHeight_) {
        logger_.warn("CaptureCard: capture size {} exceeds video {}x{}, padding with black",
                     frameWidth_, captureWidth_, captureHeight_);
    }
    uvOffset_ = captureWidth_ * captureHeight_ + (cropY_ / 2) * captureWidth_ + (cropX_ & ~1);

    // Validate JPEG decoder for MJPEG mode
    if (colorFormat_ == config::CaptureCardColorFormat::MJPEG && !jpegDecoder_.IsValid()) {
        logger_.error("Failed to initialize JPEG decoder");
        return false;
    }

    const char* formatName = (colorFormat_ == config::CaptureCardColorFormat::MJPEG) ? "MJPEG" : "NV12";
    logger_.info("CaptureCardSource initialized: capture {}x{} {} -> crop to {}x{} RGB",
                 captureWidth_, captureHeight_, formatName, frameWidth_, frameHeight_);
    return true;
}

std::string CaptureCardSource::GetSourceName() const {
    return "CaptureCard";
}

bool CaptureCardSource::Connect() {
    if (isConnected_) {
        return true;
    }

    logger_.info("Attempting to connect to capture card device {}", deviceIndex_);

    if (!InitializeCaptureDevice()) {
        logger_.error("Failed to initialize capture card device");
        return false;
    }

    isConnected_ = true;
    canDecode_.store(true, std::memory_order_release);

    // Start async reading (first frame request)
    sourceReader_->ReadSample(videoStreamIndex_, 0, nullptr, nullptr, nullptr, nullptr);

    logger_.info("Successfully connected to capture card (zero-copy callback mode)");
    return true;
}

void CaptureCardSource::Disconnect() {
    if (!isConnected_) {
        return;
    }

    logger_.info("Disconnecting from capture card");
    isConnected_ = false;
    SetEvent(frameEvent_);  // Unblock ReceiveFrame if waiting

    CleanupCaptureDevice();
}

bool CaptureCardSource::IsConnected() const {
    return isConnected_;
}

bool CaptureCardSource::ReceiveFrame() {
    if (!isConnected_.load(std::memory_order_acquire)) {
        return false;
    }

    // Signal: callback may now decode into reusableMat_
    canDecode_.store(true, std::memory_order_release);

    // Wait for callback to decode a frame (auto-reset event)
    DWORD result = WaitForSingleObject(frameEvent_, 200);
    if (result == WAIT_OBJECT_0 && isConnected_.load(std::memory_order_acquire)) {
        ++frameCounter_;
        return true;
    }

    return false;
}

bool CaptureCardSource::InitializeCaptureDevice() {
    HRESULT hr = S_OK;

    // Enumerate video capture devices
    ComPtr<IMFAttributes> attributes;
    hr = MFCreateAttributes(&attributes, 1);
    if (FAILED(hr)) {
        logger_.error("Failed to create attributes: 0x{:X}", hr);
        return false;
    }

    hr = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (FAILED(hr)) {
        logger_.error("Failed to set source type: 0x{:X}", hr);
        return false;
    }

    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    hr = MFEnumDeviceSources(attributes.Get(), &devices, &count);
    if (FAILED(hr) || count == 0) {
        logger_.error("No capture devices found: 0x{:X}", hr);
        return false;
    }

    logger_.info("Found {} capture device(s)", count);

    // Use the specified device index
    if (deviceIndex_ >= (int)count) {
        logger_.warn("Device index {} out of range, using device 0", deviceIndex_);
        deviceIndex_ = 0;
    }

    // Activate the device
    hr = devices[deviceIndex_]->ActivateObject(IID_PPV_ARGS(&mediaSource_));

    // Cleanup device array
    for (UINT32 i = 0; i < count; i++) {
        devices[i]->Release();
    }
    CoTaskMemFree(devices);

    if (FAILED(hr)) {
        logger_.error("Failed to activate device: 0x{:X}", hr);
        return false;
    }

    // Create source reader with async callback + low latency
    ComPtr<IMFAttributes> readerAttribs;
    MFCreateAttributes(&readerAttribs, 4);
    readerAttribs->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, TRUE);
    readerAttribs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, FALSE);
    readerAttribs->SetUINT32(MF_LOW_LATENCY, TRUE);  // Low-latency pipeline
    readerAttribs->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, this);

    hr = MFCreateSourceReaderFromMediaSource(mediaSource_.Get(), readerAttribs.Get(), &sourceReader_);
    if (FAILED(hr)) {
        logger_.error("Failed to create source reader: 0x{:X}", hr);
        return false;
    }

    logger_.info("Source reader created with low-latency mode");

    // Enumerate native formats and select HIGHEST FRAME RATE match
    GUID requestedFormat = (colorFormat_ == config::CaptureCardColorFormat::MJPEG)
        ? MFVideoFormat_MJPG
        : MFVideoFormat_NV12;

    const char* formatName = (colorFormat_ == config::CaptureCardColorFormat::MJPEG) ? "MJPEG" : "NV12";
    logger_.info("Looking for {} format at {}x{} with highest FPS", formatName, captureWidth_, captureHeight_);

    ComPtr<IMFMediaType> selectedType = nullptr;
    float highestFPS = 0.0f;
    DWORD bestIndex = 0;

    // Enumerate all native formats and find highest FPS match
    for (DWORD i = 0; i < 100; i++) {
        ComPtr<IMFMediaType> nativeType;
        hr = sourceReader_->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &nativeType);
        if (FAILED(hr)) {
            break;  // No more formats
        }

        GUID subtype;
        nativeType->GetGUID(MF_MT_SUBTYPE, &subtype);

        UINT32 width = 0, height = 0;
        MFGetAttributeSize(nativeType.Get(), MF_MT_FRAME_SIZE, &width, &height);

        UINT32 fpsNum = 0, fpsDen = 1;
        MFGetAttributeRatio(nativeType.Get(), MF_MT_FRAME_RATE, &fpsNum, &fpsDen);
        float fps = (fpsDen > 0) ? (float)fpsNum / (float)fpsDen : 0.0f;

        // Log available formats for debugging
        if (i < 10) {
            // Convert GUID to readable format name
            const char* formatStr = "Unknown";
            if (IsEqualGUID(subtype, MFVideoFormat_NV12)) formatStr = "NV12";
            else if (IsEqualGUID(subtype, MFVideoFormat_YUY2)) formatStr = "YUY2";
            else if (IsEqualGUID(subtype, MFVideoFormat_MJPG)) formatStr = "MJPEG";
            else if (IsEqualGUID(subtype, MFVideoFormat_RGB32)) formatStr = "RGB32";
            else if (IsEqualGUID(subtype, MFVideoFormat_UYVY)) formatStr = "UYVY";
            else if (IsEqualGUID(subtype, MFVideoFormat_I420)) formatStr = "I420";

            logger_.info("  Format {}: {}x{} @ {:.1f} fps, Format: {}",
                        i, width, height, fps, formatStr);
        }

        // Check if this format matches our requirements and has higher FPS
        if (IsEqualGUID(subtype, requestedFormat) &&
            width == (UINT32)captureWidth_ &&
            height == (UINT32)captureHeight_ &&
            fps > highestFPS) {
            selectedType = nativeType;
            highestFPS = fps;
            bestIndex = i;
            logger_.info("Found better match at index {}: {:.1f} fps", i, fps);
        }
    }

    // If exact match found, use it
    if (selectedType) {
        logger_.info("Selected native format: {}x{} {} @ {:.1f} fps (index {})",
                    captureWidth_, captureHeight_, formatName, highestFPS, bestIndex);
    } else {
        // No exact match - create media type WITHOUT frame rate, let MF auto-select
        logger_.warn("No native format match found, creating media type with auto frame rate");

        ComPtr<IMFMediaType> mediaType;
        hr = MFCreateMediaType(&mediaType);
        if (FAILED(hr)) {
            logger_.error("Failed to create media type: 0x{:X}", hr);
            return false;
        }

        mediaType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        mediaType->SetGUID(MF_MT_SUBTYPE, requestedFormat);
        MFSetAttributeSize(mediaType.Get(), MF_MT_FRAME_SIZE, captureWidth_, captureHeight_);
        // NO frame rate specified - let Media Foundation auto-select

        selectedType = mediaType;
        logger_.info("Created media type: {}x{} {} with auto FPS", captureWidth_, captureHeight_, formatName);
    }

    // Apply the selected media type
    hr = sourceReader_->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, selectedType.Get());
    if (FAILED(hr)) {
        logger_.error("Failed to set media type (HRESULT: 0x{:X})", hr);
        logger_.error("Device doesn't support requested format/resolution. Check logs above for available formats.");
        return false;
    }

    videoStreamIndex_ = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
    logger_.info("Capture device initialized successfully (async mode)");
    return true;
}

void CaptureCardSource::CleanupCaptureDevice() {
    logger_.info("Cleaning up capture card device");

    sourceReader_.Reset();
    mediaSource_.Reset();
}

bool CaptureCardSource::ProcessNV12Frame(BYTE* data) {
    // Wrap NV12 planes with Mat headers (zero-copy)
    cv::Mat yPlane(copyHeight_, copyWidth_, CV_8UC1,
                   data + cropY_ * captureWidth_ + cropX_,
                   captureWidth_);

    cv::Mat uvPlane(copyHeight_ >> 1, copyWidth_ >> 1, CV_8UC2,
                    data + uvOffset_,
                    captureWidth_);

    cv::Mat target = reusableMat_(cv::Rect(padX_, padY_, copyWidth_, copyHeight_));
    cv::cvtColorTwoPlane(yPlane, uvPlane, target, cv::COLOR_YUV2RGB_NV12);

    return true;
}

bool CaptureCardSource::ProcessMJPEGFrame(BYTE* data, DWORD dataSize) {
    // Lossless crop on compressed JPEG then decode only the cropped region
    // For 1920x1080 -> 640x640: decodes ~640x656 instead of 1920x1080 (~5x fewer pixels)
    const bool padded = copyWidth_ != frameWidth_ || copyHeight_ != frameHeight_;
    if (padded) { padMat_.create(copyHeight_, copyWidth_, CV_8UC3); }

    if (!jpegDecoder_.DecodeCropped(data, dataSize, padded ? padMat_.data : rgbBuffer_.get(),
                                    copyWidth_, copyHeight_,
                                    captureWidth_, captureHeight_)) {
        logger_.error("Failed to decode MJPEG frame: {}", jpegDecoder_.GetLastError());
        return false;
    }

    if (padded) { padMat_.copyTo(reusableMat_(cv::Rect(padX_, padY_, copyWidth_, copyHeight_))); }

    return true;
}

} // namespace capture