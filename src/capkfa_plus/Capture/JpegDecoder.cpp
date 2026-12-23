#include "JpegDecoder.h"
#include <turbojpeg.h>
#include <algorithm>
#include <cstring>

namespace capture {

// Largest JPEG side accepted from a stream (bounds the temp buffer size)
static constexpr int MAX_JPEG_DIMENSION = 8192;

JpegDecoder::JpegDecoder() {
    handle_ = tjInitTransform();  // Supports both tjTransform and tjDecompress2
}

JpegDecoder::~JpegDecoder() {
    if (handle_) {
        tjDestroy(handle_);
        handle_ = nullptr;
    }
}

JpegDecoder::JpegDecoder(JpegDecoder&& other) noexcept
    : handle_(other.handle_)
    , tempBuffer_(std::move(other.tempBuffer_))
    , tempBufferSize_(other.tempBufferSize_) {
    other.handle_ = nullptr;
    other.tempBufferSize_ = 0;
}

JpegDecoder& JpegDecoder::operator=(JpegDecoder&& other) noexcept {
    if (this != &other) {
        if (handle_) {
            tjDestroy(handle_);
        }
        handle_ = other.handle_;
        tempBuffer_ = std::move(other.tempBuffer_);
        tempBufferSize_ = other.tempBufferSize_;
        other.handle_ = nullptr;
        other.tempBufferSize_ = 0;
    }
    return *this;
}

bool JpegDecoder::GetDimensions(const uint8_t* data, size_t size, int& width, int& height) const {
    if (!handle_ || !data || size == 0) {
        return false;
    }

    int subsamp = 0, colorspace = 0;
    if (tjDecompressHeader3(static_cast<tjhandle>(handle_), data, size,
                           &width, &height, &subsamp, &colorspace) != 0) {
        return false;
    }
    return true;
}

bool JpegDecoder::Decode(const uint8_t* data, size_t size, uint8_t* output,
                         int width, int height, bool bottomUp) const {
    if (!handle_ || !data || size == 0 || !output) {
        return false;
    }

    int flags = TJFLAG_FASTDCT | TJFLAG_FASTUPSAMPLE | TJFLAG_NOREALLOC;
    if (bottomUp) {
        flags |= TJFLAG_BOTTOMUP;
    }

    if (tjDecompress2(static_cast<tjhandle>(handle_), data, size, output,
                     width, 0, height, TJPF_RGB, flags) != 0) {
        return false;
    }
    return true;
}

bool JpegDecoder::DecodeAndCrop(const uint8_t* data, size_t size, uint8_t* output,
                                int outputWidth, int outputHeight,
                                int offsetX, int offsetY) {
    if (!handle_ || !data || size == 0 || !output) {
        return false;
    }

    // Get actual JPEG dimensions
    int jpegWidth = 0, jpegHeight = 0;
    if (!GetDimensions(data, size, jpegWidth, jpegHeight)) {
        return false;
    }

    // Reject sizes the buffers can't hold
    if (jpegWidth <= 0 || jpegHeight <= 0 ||
        jpegWidth > MAX_JPEG_DIMENSION || jpegHeight > MAX_JPEG_DIMENSION) {
        return false;
    }
    if (outputWidth <= 0 || outputHeight <= 0 ||
        outputWidth > jpegWidth || outputHeight > jpegHeight) {
        return false;
    }

    // Fast path: if JPEG matches output size exactly, decode directly
    if (jpegWidth == outputWidth && jpegHeight == outputHeight) {
        return Decode(data, size, output, outputWidth, outputHeight, false);
    }

    // Calculate crop offset (auto-center if offsets are zero)
    int actualOffsetX = offsetX;
    int actualOffsetY = offsetY;
    if (actualOffsetX == 0 && actualOffsetY == 0) {
        if (jpegWidth > outputWidth) {
            actualOffsetX = (jpegWidth - outputWidth) / 2;
        }
        if (jpegHeight > outputHeight) {
            actualOffsetY = (jpegHeight - outputHeight) / 2;
        }
    }

    // Keep the crop inside the image
    actualOffsetX = std::clamp(actualOffsetX, 0, jpegWidth - outputWidth);
    actualOffsetY = std::clamp(actualOffsetY, 0, jpegHeight - outputHeight);

    // Ensure temp buffer is large enough
    size_t fullSize = static_cast<size_t>(jpegWidth) * jpegHeight * 3;
    if (tempBufferSize_ < fullSize) {
        tempBuffer_ = std::make_unique<uint8_t[]>(fullSize + 32);
        tempBufferSize_ = fullSize;
    }

    // Decode full JPEG to temp buffer
    if (!Decode(data, size, tempBuffer_.get(), jpegWidth, jpegHeight, false)) {
        return false;
    }

    // Crop: copy lines from temp buffer to output
    const int dstBytesPerRow = outputWidth * 3;
    const int srcStride = jpegWidth * 3;

    for (int y = 0; y < outputHeight; ++y) {
        const uint8_t* srcRow = tempBuffer_.get() + (actualOffsetY + y) * srcStride + actualOffsetX * 3;
        std::memcpy(output + y * dstBytesPerRow, srcRow, dstBytesPerRow);
    }

    return true;
}

bool JpegDecoder::DecodeScaledCrop(const uint8_t* data, size_t size, uint8_t* output,
                                   int outputWidth, int outputHeight,
                                   int srcWidth, int srcHeight) {
    if (!handle_ || !data || size == 0 || !output) {
        return false;
    }

    // Reject sizes the buffers can't hold
    if (srcWidth > MAX_JPEG_DIMENSION || srcHeight > MAX_JPEG_DIMENSION ||
        outputWidth <= 0 || outputHeight <= 0 ||
        outputWidth > srcWidth || outputHeight > srcHeight) {
        return false;
    }

    // Fast path: source matches output exactly
    if (srcWidth == outputWidth && srcHeight == outputHeight) {
        return Decode(data, size, output, outputWidth, outputHeight, false);
    }

    // Find smallest TurboJPEG scale factor where decoded size still covers output
    int numFactors = 0;
    tjscalingfactor* factors = tjGetScalingFactors(&numFactors);

    int bestSW = srcWidth, bestSH = srcHeight;
    int bestPixels = srcWidth * srcHeight;

    for (int i = 0; i < numFactors; i++) {
        if (factors[i].num > factors[i].denom) continue;  // Skip upscale factors
        int sw = TJSCALED(srcWidth, factors[i]);
        int sh = TJSCALED(srcHeight, factors[i]);
        if (sw >= outputWidth && sh >= outputHeight && sw * sh < bestPixels) {
            bestSW = sw;
            bestSH = sh;
            bestPixels = sw * sh;
        }
    }

    // If scaled size matches output exactly, decode directly to output
    if (bestSW == outputWidth && bestSH == outputHeight) {
        return Decode(data, size, output, bestSW, bestSH, false);
    }

    // Decode at scaled resolution to temp buffer
    size_t scaledSize = static_cast<size_t>(bestSW) * bestSH * 3;
    if (tempBufferSize_ < scaledSize) {
        tempBuffer_ = std::make_unique<uint8_t[]>(scaledSize + 32);
        tempBufferSize_ = scaledSize;
    }

    int flags = TJFLAG_FASTDCT | TJFLAG_FASTUPSAMPLE | TJFLAG_NOREALLOC;
    if (tjDecompress2(static_cast<tjhandle>(handle_), data, size, tempBuffer_.get(),
                     bestSW, 0, bestSH, TJPF_RGB, flags) != 0) {
        return false;
    }

    // Center-crop from scaled image to output
    int cropX = (bestSW - outputWidth) / 2;
    int cropY = (bestSH - outputHeight) / 2;
    const int dstStride = outputWidth * 3;
    const int srcStride = bestSW * 3;

    for (int y = 0; y < outputHeight; ++y) {
        const uint8_t* srcRow = tempBuffer_.get() + (cropY + y) * srcStride + cropX * 3;
        std::memcpy(output + y * dstStride, srcRow, dstStride);
    }

    return true;
}

bool JpegDecoder::DecodeCropped(const uint8_t* data, size_t size, uint8_t* output,
                                int outputWidth, int outputHeight,
                                int srcWidth, int srcHeight) {
    if (!handle_ || !data || size == 0 || !output) {
        return false;
    }

    // No crop needed — decode directly
    if (srcWidth == outputWidth && srcHeight == outputHeight) {
        return Decode(data, size, output, outputWidth, outputHeight, false);
    }

    // Parse header to get subsampling type (needed for MCU alignment)
    int jpegW, jpegH, subsamp, colorspace;
    if (tjDecompressHeader3(static_cast<tjhandle>(handle_), data,
                            static_cast<unsigned long>(size),
                            &jpegW, &jpegH, &subsamp, &colorspace) != 0) {
        return DecodeAndCrop(data, size, output, outputWidth, outputHeight);
    }

    int mcuW = tjMCUWidth[subsamp];
    int mcuH = tjMCUHeight[subsamp];

    // Center crop position in source coordinates
    int centerX = (srcWidth - outputWidth) / 2;
    int centerY = (srcHeight - outputHeight) / 2;

    // Align crop origin to MCU boundaries (round down)
    int cropX = (centerX / mcuW) * mcuW;
    int cropY = (centerY / mcuH) * mcuH;

    // Crop dimensions must cover the output region and be MCU-aligned
    int needW = (centerX - cropX) + outputWidth;
    int needH = (centerY - cropY) + outputHeight;
    int cropW = ((needW + mcuW - 1) / mcuW) * mcuW;
    int cropH = ((needH + mcuH - 1) / mcuH) * mcuH;

    // Clamp to source bounds
    if (cropX + cropW > srcWidth)  cropW = ((srcWidth - cropX) / mcuW) * mcuW;
    if (cropY + cropH > srcHeight) cropH = ((srcHeight - cropY) / mcuH) * mcuH;

    // Fine pixel offset within the MCU-aligned crop region
    int fineX = centerX - cropX;
    int fineY = centerY - cropY;

    // Validate the crop region covers the output
    if (fineX + outputWidth > cropW || fineY + outputHeight > cropH) {
        return DecodeAndCrop(data, size, output, outputWidth, outputHeight);
    }

    // Lossless crop of compressed JPEG data (just rearranges DCT coefficients)
    tjtransform xform;
    std::memset(&xform, 0, sizeof(xform));
    xform.r.x = cropX;
    xform.r.y = cropY;
    xform.r.w = cropW;
    xform.r.h = cropH;
    xform.op = TJXOP_NONE;
    xform.options = TJXOPT_CROP | TJXOPT_TRIM;

    unsigned char* croppedBuf = nullptr;
    unsigned long croppedSize = 0;

    if (tjTransform(static_cast<tjhandle>(handle_), data,
                    static_cast<unsigned long>(size),
                    1, &croppedBuf, &croppedSize, &xform, 0) != 0) {
        if (croppedBuf) tjFree(croppedBuf);
        return DecodeAndCrop(data, size, output, outputWidth, outputHeight);
    }

    int flags = TJFLAG_FASTDCT | TJFLAG_FASTUPSAMPLE | TJFLAG_NOREALLOC;

    // Lucky path: MCU-aligned crop matches output exactly → decode straight to output
    if (fineX == 0 && fineY == 0 && cropW == outputWidth && cropH == outputHeight) {
        int ret = tjDecompress2(static_cast<tjhandle>(handle_), croppedBuf, croppedSize,
                                output, outputWidth, 0, outputHeight, TJPF_RGB, flags);
        tjFree(croppedBuf);
        return ret == 0;
    }

    // Decode the small cropped JPEG to temp buffer, then fine-crop
    size_t tempSize = static_cast<size_t>(cropW) * cropH * 3;
    if (tempBufferSize_ < tempSize) {
        tempBuffer_ = std::make_unique<uint8_t[]>(tempSize + 32);
        tempBufferSize_ = tempSize;
    }

    if (tjDecompress2(static_cast<tjhandle>(handle_), croppedBuf, croppedSize,
                     tempBuffer_.get(), cropW, 0, cropH, TJPF_RGB, flags) != 0) {
        tjFree(croppedBuf);
        return false;
    }
    tjFree(croppedBuf);

    // Fine crop: copy exact output region from decoded temp buffer
    const int dstStride = outputWidth * 3;
    const int srcStride = cropW * 3;
    for (int y = 0; y < outputHeight; ++y) {
        std::memcpy(output + y * dstStride,
                    tempBuffer_.get() + (fineY + y) * srcStride + fineX * 3,
                    dstStride);
    }

    return true;
}

const char* JpegDecoder::GetLastError() const {
    if (!handle_) {
        return "Decoder not initialized";
    }
    return tjGetErrorStr2(static_cast<tjhandle>(handle_));
}

} // namespace capture
