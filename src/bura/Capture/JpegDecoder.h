#pragma once
#include <memory>
#include <cstdint>
#include <cstddef>

namespace capture {

// Shared TurboJPEG decoder utility
// Manages tjhandle lifecycle and provides common decode operations
class JpegDecoder {
public:
    JpegDecoder();
    ~JpegDecoder();

    // Non-copyable
    JpegDecoder(const JpegDecoder&) = delete;
    JpegDecoder& operator=(const JpegDecoder&) = delete;

    // Movable
    JpegDecoder(JpegDecoder&& other) noexcept;
    JpegDecoder& operator=(JpegDecoder&& other) noexcept;

    // Check if decoder is valid
    bool IsValid() const { return handle_ != nullptr; }

    // Get JPEG dimensions without decoding
    bool GetDimensions(const uint8_t* data, size_t size, int& width, int& height) const;

    // Decode JPEG to RGB buffer (must be pre-allocated: width * height * 3 bytes)
    // bottomUp: decode with bottom-up row order (for some video formats)
    bool Decode(const uint8_t* data, size_t size, uint8_t* output,
                int width, int height, bool bottomUp = false) const;

    // Decode JPEG and center-crop to output buffer
    // Handles larger source images by cropping to center
    // Uses internal temp buffer for full decode, then crops
    bool DecodeAndCrop(const uint8_t* data, size_t size, uint8_t* output,
                       int outputWidth, int outputHeight,
                       int offsetX = 0, int offsetY = 0);

    // Decode JPEG at optimal downscale factor then center-crop to output buffer
    // Skips header parsing by using known source dimensions
    // Uses TurboJPEG scaling factors to decode fewer pixels (e.g. 5/8 scale for 1080p->640)
    bool DecodeScaledCrop(const uint8_t* data, size_t size, uint8_t* output,
                          int outputWidth, int outputHeight,
                          int srcWidth, int srcHeight);

    // Lossless crop of compressed JPEG then decode only the cropped region
    // Uses tjTransform to crop MCU-aligned region from compressed data,
    // then decodes only ~640x656 instead of full 1920x1080. ~3-5x faster.
    // Falls back to DecodeAndCrop if transform fails.
    bool DecodeCropped(const uint8_t* data, size_t size, uint8_t* output,
                       int outputWidth, int outputHeight,
                       int srcWidth, int srcHeight);

    // Get last error message
    const char* GetLastError() const;

private:
    void* handle_{nullptr};  // tjhandle (tjInitTransform — supports both transform and decompress)
    std::unique_ptr<uint8_t[]> tempBuffer_;
    size_t tempBufferSize_{0};
};

} // namespace capture
