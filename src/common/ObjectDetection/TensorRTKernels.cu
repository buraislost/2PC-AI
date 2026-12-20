#include "TensorRTKernels.h"
#include <cuda_runtime.h>
#include <cuda_fp16.h>
#include <device_launch_parameters.h>

namespace ObjectDetection {

// Ultra-fast uint8 to float32 normalization kernel
__global__ void preprocessUint8ToFloat32Kernel(
    const uint8_t* __restrict__ input,
    float* __restrict__ output,
    const int totalElements,
    const float scale = 1.0f / 255.0f) {

    const int idx = blockIdx.x * blockDim.x + threadIdx.x;
    const int stride = blockDim.x * gridDim.x;

    // Process multiple elements per thread for better memory coalescing
    for (int i = idx; i < totalElements; i += stride) {
        // Vectorized memory access - load 4 uint8 values at once
        if (i + 3 < totalElements) {
            uint32_t packed = *reinterpret_cast<const uint32_t*>(&input[i]);

            // Extract individual bytes and convert to float in parallel
            output[i] = static_cast<float>(packed & 0xFF) * scale;
            output[i + 1] = static_cast<float>((packed >> 8) & 0xFF) * scale;
            output[i + 2] = static_cast<float>((packed >> 16) & 0xFF) * scale;
            output[i + 3] = static_cast<float>((packed >> 24) & 0xFF) * scale;
        } else {
            // Handle remaining elements
            output[i] = static_cast<float>(input[i]) * scale;
        }
    }
}

// Optimized kernel for tensor core friendly layouts (NCHW -> optimized format)
__global__ void preprocessWithTensorCoreOptimization(
    const uint8_t* __restrict__ input,
    float* __restrict__ output,
    const int batch,
    const int channels,
    const int height,
    const int width,
    const float scale = 1.0f / 255.0f) {

    const int totalElements = batch * channels * height * width;
    const int idx = blockIdx.x * blockDim.x + threadIdx.x;

    if (idx < totalElements) {
        // Optimized memory access pattern for tensor cores
        const int w = idx % width;
        const int h = (idx / width) % height;
        const int c = (idx / (width * height)) % channels;
        const int b = idx / (channels * height * width);

        // Calculate optimal memory layout for tensor cores
        const int optimizedIdx = b * channels * height * width +
                                c * height * width +
                                h * width + w;

        // Fast conversion with potential vectorization
        output[optimizedIdx] = static_cast<float>(input[idx]) * scale;
    }
}

// Ultra-fast FP16 preprocessing kernel for maximum tensor core utilization
__global__ void preprocessUint8ToFp16Kernel(
    const uint8_t* __restrict__ input,
    __half* __restrict__ output,
    const int totalElements) {

    const int idx = blockIdx.x * blockDim.x + threadIdx.x;
    const int stride = blockDim.x * gridDim.x;

    const __half scale = __float2half(1.0f / 255.0f);

    // Process 2 elements per thread for optimal FP16 vectorization
    for (int i = idx * 2; i < totalElements; i += stride * 2) {
        if (i + 1 < totalElements) {
            // Load 2 uint8 values and convert to FP16 vector
            uint16_t packed = *reinterpret_cast<const uint16_t*>(&input[i]);

            __half2 input_half2;
            input_half2.x = __float2half(static_cast<float>(packed & 0xFF));
            input_half2.y = __float2half(static_cast<float>((packed >> 8) & 0xFF));

            __half2 result = __hmul2(input_half2, __half2half2(scale));

            output[i] = result.x;
            output[i + 1] = result.y;
        } else if (i < totalElements) {
            output[i] = __hmul(input[i], scale);
        }
    }
}

// Fused preprocessing + memory copy kernel for maximum efficiency
__global__ void fusedPreprocessAndCopyKernel(
    const uint8_t* __restrict__ input,
    float* __restrict__ deviceOutput,
    const int totalElements,
    const float scale = 1.0f / 255.0f) {

    const int idx = blockIdx.x * blockDim.x + threadIdx.x;

    if (idx < totalElements) {
        // Single kernel does both conversion and memory copy
        // This eliminates intermediate buffer and extra kernel launch
        deviceOutput[idx] = static_cast<float>(input[idx]) * scale;
    }
}

// Host interface functions
cudaError_t launchPreprocessingKernel(
    const uint8_t* input,
    float* output,
    int totalElements,
    cudaStream_t stream) {

    // Calculate optimal grid and block dimensions
    const int blockSize = 256; // Optimized for most modern GPUs
    const int numBlocks = (totalElements + blockSize - 1) / blockSize;

    // Launch with maximum occupancy
    const int maxBlocks = 65535; // GPU limit
    const int gridSize = min(numBlocks, maxBlocks);

    preprocessUint8ToFloat32Kernel<<<gridSize, blockSize, 0, stream>>>(
        input, output, totalElements);

    return cudaGetLastError();
}

cudaError_t launchTensorCoreOptimizedPreprocessing(
    const uint8_t* input,
    float* output,
    int batch, int channels, int height, int width,
    cudaStream_t stream) {

    const int totalElements = batch * channels * height * width;
    const int blockSize = 256;
    const int gridSize = (totalElements + blockSize - 1) / blockSize;

    preprocessWithTensorCoreOptimization<<<gridSize, blockSize, 0, stream>>>(
        input, output, batch, channels, height, width);

    return cudaGetLastError();
}

cudaError_t launchFp16Preprocessing(
    const uint8_t* input,
    __half* output,
    int totalElements,
    cudaStream_t stream) {

    const int blockSize = 256;
    const int gridSize = (totalElements / 2 + blockSize - 1) / blockSize;

    preprocessUint8ToFp16Kernel<<<gridSize, blockSize, 0, stream>>>(
        input, output, totalElements);

    return cudaGetLastError();
}

cudaError_t launchFusedPreprocessing(
    const uint8_t* input,
    float* output,
    int totalElements,
    cudaStream_t stream) {

    const int blockSize = 512; // Larger block for better occupancy
    const int gridSize = (totalElements + blockSize - 1) / blockSize;

    fusedPreprocessAndCopyKernel<<<gridSize, blockSize, 0, stream>>>(
        input, output, totalElements);

    return cudaGetLastError();
}

// CUDA kernel for parallel IoU computation (for NMS)
__device__ float computeIoU(float x1_a, float y1_a, float x2_a, float y2_a,
                           float x1_b, float y1_b, float x2_b, float y2_b) {
    // Fast intersection check
    float inter_x1 = fmaxf(x1_a, x1_b);
    float inter_y1 = fmaxf(y1_a, y1_b);
    float inter_x2 = fminf(x2_a, x2_b);
    float inter_y2 = fminf(y2_a, y2_b);

    if (inter_x1 >= inter_x2 || inter_y1 >= inter_y2) {
        return 0.0f;
    }

    float inter_area = (inter_x2 - inter_x1) * (inter_y2 - inter_y1);
    float area_a = (x2_a - x1_a) * (y2_a - y1_a);
    float area_b = (x2_b - x1_b) * (y2_b - y1_b);
    float union_area = area_a + area_b - inter_area;

    return inter_area / union_area;
}

// CUDA kernel for NMS suppression marking
__global__ void nmsSuppressionKernel(const float* boxes, const float* confidences,
                                     const int* classIds, const int* sortedIndices,
                                     bool* suppressed, int numDetections, float iouThreshold) {
    int idx = blockIdx.x * blockDim.x + threadIdx.x;

    if (idx >= numDetections || suppressed[sortedIndices[idx]]) return;

    int current_idx = sortedIndices[idx];
    float x1_a = boxes[current_idx * 4];
    float y1_a = boxes[current_idx * 4 + 1];
    float x2_a = boxes[current_idx * 4 + 2];
    float y2_a = boxes[current_idx * 4 + 3];
    int class_a = classIds[current_idx];

    // Check all subsequent detections (lower confidence)
    for (int j = idx + 1; j < numDetections; ++j) {
        int other_idx = sortedIndices[j];

        if (suppressed[other_idx]) continue;
        if (classIds[other_idx] != class_a) continue;  // Different class

        float x1_b = boxes[other_idx * 4];
        float y1_b = boxes[other_idx * 4 + 1];
        float x2_b = boxes[other_idx * 4 + 2];
        float y2_b = boxes[other_idx * 4 + 3];

        float iou = computeIoU(x1_a, y1_a, x2_a, y2_a, x1_b, y1_b, x2_b, y2_b);

        if (iou > iouThreshold) {
            suppressed[other_idx] = true;
        }
    }
}

cudaError_t launchNMSKernel(
    const float* boxes,
    const float* confidences,
    const int* classIds,
    const int* sortedIndices,
    bool* suppressed,
    int numDetections,
    float iouThreshold,
    cudaStream_t stream) {

    const int blockSize = 256;
    const int gridSize = (numDetections + blockSize - 1) / blockSize;

    nmsSuppressionKernel<<<gridSize, blockSize, 0, stream>>>(
        boxes, confidences, classIds, sortedIndices, suppressed,
        numDetections, iouThreshold);

    return cudaGetLastError();
}

// ULTRA-FAST RGB→CHW conversion kernel for zero-latency preprocessing
__global__ void rgbToChwKernel(
    const uint8_t* __restrict__ rgb_input,  // Input: HWC RGB image data
    uint8_t* __restrict__ chw_output,       // Output: CHW planar format
    const int H,
    const int W,
    const int C) {

    const int idx = blockIdx.x * blockDim.x + threadIdx.x;
    const int totalPixels = H * W;

    if (idx < totalPixels) {
        // Each thread processes one pixel
        // Input pixel location in HWC format (RGB interleaved)
        const uint8_t* pixel = rgb_input + idx * C;

        // Output locations in CHW format (planar)
        const int HW = H * W;
        uint8_t* r_channel = chw_output;           // Red channel starts at offset 0
        uint8_t* g_channel = chw_output + HW;      // Green channel starts at offset H*W
        uint8_t* b_channel = chw_output + 2 * HW; // Blue channel starts at offset 2*H*W

        // Ultra-fast parallel deinterleaving: RGB → planar CHW
        if (C >= 3) {
            r_channel[idx] = pixel[0];  // R
            g_channel[idx] = pixel[1];  // G
            b_channel[idx] = pixel[2];  // B
        } else if (C == 1) {
            // Grayscale: replicate to all channels
            const uint8_t gray = pixel[0];
            r_channel[idx] = gray;
            g_channel[idx] = gray;
            b_channel[idx] = gray;
        }
    }
}

cudaError_t launchRgbToChwKernel(
    const uint8_t* rgb_input,
    uint8_t* chw_output,
    int H, int W, int C,
    cudaStream_t stream) {

    const int totalPixels = H * W;
    const int blockSize = 256;  // Optimal for most GPUs (multiple of 32 for warp efficiency)
    const int gridSize = (totalPixels + blockSize - 1) / blockSize;

    // Launch kernel with optimal configuration
    rgbToChwKernel<<<gridSize, blockSize, 0, stream>>>(
        rgb_input, chw_output, H, W, C);

    return cudaGetLastError();
}

// FUSED RGB→CHW + uint8→float32 conversion kernel (single pass, maximum efficiency)
__global__ void fusedRgbToChwFloat32Kernel(
    const uint8_t* __restrict__ rgb_input,
    float* __restrict__ chw_output,
    const int H,
    const int W,
    const int C) {

    const int idx = blockIdx.x * blockDim.x + threadIdx.x;
    const int totalPixels = H * W;
    const float scale = 1.0f / 255.0f;  // Normalization factor

    if (idx < totalPixels) {
        // Input pixel location in HWC format (RGB interleaved)
        const uint8_t* pixel = rgb_input + idx * C;

        // Output locations in CHW format (planar, normalized FP32)
        const int HW = H * W;
        float* r_channel = chw_output;           // Red channel
        float* g_channel = chw_output + HW;      // Green channel
        float* b_channel = chw_output + 2 * HW;  // Blue channel

        // FUSED OPERATION: RGB→CHW deinterleaving + uint8→float32 normalization
        if (C >= 3) {
            // Single pass: convert and normalize in one operation
            r_channel[idx] = static_cast<float>(pixel[0]) * scale;  // R → normalized FP32
            g_channel[idx] = static_cast<float>(pixel[1]) * scale;  // G → normalized FP32
            b_channel[idx] = static_cast<float>(pixel[2]) * scale;  // B → normalized FP32
        } else if (C == 1) {
            // Grayscale: replicate to all channels with normalization
            const float gray = static_cast<float>(pixel[0]) * scale;
            r_channel[idx] = gray;
            g_channel[idx] = gray;
            b_channel[idx] = gray;
        }
    }
}

cudaError_t launchFusedRgbToChwFloat32Kernel(
    const uint8_t* rgb_input,
    float* chw_output,
    int H, int W, int C,
    cudaStream_t stream) {

    const int totalPixels = H * W;
    const int blockSize = 256;  // Optimal for memory coalescing
    const int gridSize = (totalPixels + blockSize - 1) / blockSize;

    // Launch fused kernel for maximum efficiency
    fusedRgbToChwFloat32Kernel<<<gridSize, blockSize, 0, stream>>>(
        rgb_input, chw_output, H, W, C);

    return cudaGetLastError();
}

// ============================================================================
// BGRA → CHW FP32 kernel for WGC zero-copy path (Phase 2)
// Input: BGRA (4 bytes/pixel, row pitch may differ from width*4)
// Output: CHW planar FP32 normalized [0,1], channels = R, G, B
// ============================================================================

__global__ void fusedBgraToChwFloat32Kernel(
    const uint8_t* __restrict__ bgra_input,
    float* __restrict__ chw_output,
    const int H, const int W,
    const int bgraPitch) {

    const int idx = blockIdx.x * blockDim.x + threadIdx.x;
    if (idx >= H * W) return;

    const int y = idx / W;
    const int x = idx % W;

    const uint8_t* pixel = bgra_input + y * bgraPitch + x * 4;
    const float scale = 1.0f / 255.0f;

    const int planeSize = H * W;
    // BGRA → RGB channel reorder
    chw_output[0 * planeSize + idx] = static_cast<float>(pixel[2]) * scale; // R
    chw_output[1 * planeSize + idx] = static_cast<float>(pixel[1]) * scale; // G
    chw_output[2 * planeSize + idx] = static_cast<float>(pixel[0]) * scale; // B
}

cudaError_t launchFusedBgraToChwFloat32Kernel(
    const uint8_t* bgra_input,
    float* chw_output,
    int H, int W,
    int bgraPitch,
    cudaStream_t stream) {

    const int totalPixels = H * W;
    const int blockSize = 256;
    const int gridSize = (totalPixels + blockSize - 1) / blockSize;

    fusedBgraToChwFloat32Kernel<<<gridSize, blockSize, 0, stream>>>(
        bgra_input, chw_output, H, W, bgraPitch);

    return cudaGetLastError();
}

} // namespace ObjectDetection