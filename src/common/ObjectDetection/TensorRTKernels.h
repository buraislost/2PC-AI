#ifndef TENSORRT_KERNELS_H
#define TENSORRT_KERNELS_H

#ifdef CUDA_KERNELS_ENABLED
#include <cuda_runtime.h>
#include <cuda_fp16.h>
#endif

namespace ObjectDetection {

#ifdef CUDA_KERNELS_ENABLED
// Ultra-fast CUDA preprocessing kernels for TensorRT
// These kernels eliminate CPU bottlenecks and maximize GPU utilization

/**
 * Launch optimized uint8 to float32 preprocessing kernel
 * - Vectorized memory access (4x uint8 -> 4x float32 per thread)
 * - Coalesced memory reads/writes
 * - Maximum GPU occupancy
 */
cudaError_t launchPreprocessingKernel(
    const uint8_t* input,
    float* output,
    int totalElements,
    cudaStream_t stream = 0);

/**
 * Launch tensor core optimized preprocessing kernel
 * - Memory layout optimized for tensor core operations
 * - NCHW format with optimal stride patterns
 * - Enhanced performance on Volta/Ampere/Hopper GPUs
 */
cudaError_t launchTensorCoreOptimizedPreprocessing(
    const uint8_t* input,
    float* output,
    int batch, int channels, int height, int width,
    cudaStream_t stream = 0);

/**
 * Launch FP16 preprocessing kernel for maximum tensor core utilization
 * - Native FP16 operations using __half2 vectorization
 * - 2x higher throughput on tensor core GPUs
 * - Optimal for FP16 TensorRT engines
 */
cudaError_t launchFp16Preprocessing(
    const uint8_t* input,
    __half* output,
    int totalElements,
    cudaStream_t stream = 0);

/**
 * Launch fused preprocessing kernel (conversion + copy in single kernel)
 * - Eliminates intermediate buffers
 * - Single kernel launch overhead
 * - Maximum memory bandwidth utilization
 */
cudaError_t launchFusedPreprocessing(
    const uint8_t* input,
    float* output,
    int totalElements,
    cudaStream_t stream = 0);

/**
 * Launch CUDA-accelerated NMS kernel for YOLO post-processing
 * - Parallel IoU computation on GPU
 * - Efficient suppression marking
 * - Optimized for large detection counts (>100 detections)
 */
cudaError_t launchNMSKernel(
    const float* boxes,
    const float* confidences,
    const int* classIds,
    const int* sortedIndices,
    bool* suppressed,
    int numDetections,
    float iouThreshold,
    cudaStream_t stream = 0);

/**
 * ULTRA-FAST RGB→CHW conversion kernel for zero-latency preprocessing
 * - Parallel pixel processing (1 thread per pixel)
 * - Deinterleaved RGB to planar CHW format
 * - Optimized memory access patterns for GPU cache
 * - Eliminates CPU preprocessing bottleneck entirely
 */
cudaError_t launchRgbToChwKernel(
    const uint8_t* rgb_input,  // Input: HWC RGB image data
    uint8_t* chw_output,       // Output: CHW planar format
    int H, int W, int C,       // Image dimensions
    cudaStream_t stream = 0);

/**
 * FUSED RGB→CHW + uint8→float32 conversion kernel
 * - Single kernel does both operations in one pass
 * - Eliminates intermediate buffer and extra kernel launch
 * - Optimized for FP32 TensorRT models
 * - Maximum memory bandwidth utilization
 */
cudaError_t launchFusedRgbToChwFloat32Kernel(
    const uint8_t* rgb_input,  // Input: HWC RGB uint8 image
    float* chw_output,         // Output: CHW FP32 tensor (normalized)
    int H, int W, int C,       // Image dimensions
    cudaStream_t stream = 0);

/**
 * FUSED BGRA→CHW + uint8→float32 conversion kernel (Phase 2 zero-copy WGC path)
 * - Accepts BGRA input directly from WGC/D3D11 textures
 * - Drops alpha channel, reorders B/G/R → R/G/B in CHW planar layout
 * - Single kernel does channel reorder + deinterleave + normalize
 * - Eliminates CPU cvtColor(BGRA2RGB) entirely
 */
cudaError_t launchFusedBgraToChwFloat32Kernel(
    const uint8_t* bgra_input, // Input: HWC BGRA uint8 (4 channels, stride in bytes)
    float* chw_output,         // Output: CHW FP32 tensor (3 channels, normalized)
    int H, int W,              // Image dimensions
    int bgraPitch,             // Row pitch of BGRA input in bytes
    cudaStream_t stream = 0);

#endif // CUDA_KERNELS_ENABLED

} // namespace ObjectDetection

#endif // TENSORRT_KERNELS_H