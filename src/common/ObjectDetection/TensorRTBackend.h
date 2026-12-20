#ifndef TENSORRT_BACKEND_H
#define TENSORRT_BACKEND_H

#include "InferenceBackend.h"
#include "TensorRTKernels.h"
#include "CpuFeatures.h"
#include <NvInfer.h>
#include <NvInferRuntime.h>
#include <cuda_runtime.h>
#include <memory>
#include <vector>
#include <string>
#include <mutex>
#include <spdlog/logger.h>

namespace ObjectDetection {

class TensorRTBackend : public InferenceBackend {
public:
    explicit TensorRTBackend(spdlog::logger* logger, SimdDetection::SimdLevel simdLevel);
    ~TensorRTBackend() override;
    
    // InferenceBackend interface
    bool Initialize(const std::vector<uint8_t>& modelData, const DetectionConfig& config, const std::vector<uint8_t>& weightsData = {}) override;
    void Destroy() override;
    const std::vector<uint8_t>& RunInference(const std::vector<uint8_t>& inputTensor) override;
    
    cv::Size GetInputSize() const override;
    std::vector<int64_t> GetInputShape() const override;
    std::vector<int64_t> GetOutputShape() const override;
    
    // TENSORRT-SPECIFIC FAST PATH: Direct CUDA frame processing (bypasses CPU preprocessing)
    const std::vector<uint8_t>& ProcessFrameDirectCUDA(const cv::Mat& frame, bool isRGB = true);

    // Phase 2 zero-copy: Process BGRA texture already on GPU (skips H2D copy entirely)
    const std::vector<uint8_t>& ProcessFrameFromDeviceBGRA(
        const uint8_t* deviceBgraPtr, int width, int height, int pitch);

    // Warmup GPU to stable P-state for consistent latency (prevents initial fast then slower pattern)
    void WarmupForConsistentLatency(int iterations = 200);

    InferenceProvider GetProvider() const override { return InferenceProvider::TENSORRT; }

private:
    // Helper classes for TensorRT resource management
    class Logger : public nvinfer1::ILogger {
    public:
        explicit Logger(spdlog::logger* logger = nullptr) : logger_(logger) {}
        void log(Severity severity, const char* msg) noexcept override;
    private:
        spdlog::logger* logger_;
    };
    
    // TensorRT deleter functors
    struct CudaMemDeleter {
        void operator()(void* ptr) {
            if (ptr) cudaFree(ptr);
        }
    };
    
    // Helper methods
    bool LoadEngine(const std::vector<uint8_t>& engineData);
    bool AllocateBuffers();
    void FreeBuffers();
    bool CaptureCudaGraph();
    size_t GetElementSize(nvinfer1::DataType dtype) const;
    
    // CUDA Memory Pool helpers
    bool InitializeMemoryPool();
    void DestroyMemoryPool();
    void* AllocateFromPool(size_t size);
    void FreeToPool(void* ptr);
    
    
    // TensorRT objects
    Logger trtLogger_;
    std::unique_ptr<nvinfer1::IRuntime, void(*)(nvinfer1::IRuntime*)> runtime_;
    std::unique_ptr<nvinfer1::ICudaEngine, void(*)(nvinfer1::ICudaEngine*)> engine_;
    std::unique_ptr<nvinfer1::IExecutionContext, void(*)(nvinfer1::IExecutionContext*)> context_;
    
    // CUDA resources
    cudaStream_t stream_;
    cudaEvent_t inferenceCompleteEvent_;  // For efficient synchronization
    std::vector<void*> deviceBuffers_;
    std::vector<size_t> bufferSizes_;
    
    // Additional device buffers for CUDA kernel preprocessing
    uint8_t* deviceInputUint8_;
    
    // FAST PATH: Direct CUDA frame processing buffers
    uint8_t* deviceFrameBuffer_;     // Raw frame on GPU
    uint8_t* deviceResizedBuffer_;   // Resized frame on GPU
    size_t deviceFrameBufferSize_;
    size_t deviceResizedBufferSize_;
    
    // CUDA Graph resources (for maximum performance)
    bool useCudaGraph_;
    cudaGraph_t graph_;
    cudaGraphExec_t graphExec_;
    bool graphCaptured_;
    
    // CUDA Memory Pool for maximum allocation performance
    cudaMemPool_t memoryPool_;
    bool memoryPoolEnabled_;
    
    // Model metadata
    std::vector<int64_t> inputShape_;
    std::vector<int64_t> outputShape_;
    std::string inputName_;
    std::string outputName_;
    int inputIndex_;
    int outputIndex_;
    nvinfer1::DataType inputType_;
    nvinfer1::DataType outputType_;
    size_t inputSize_;
    size_t outputSize_;
    
    // Host output buffer  
    std::vector<uint8_t> outputData_;
    
    // Phase 2B: Pinned host memory for faster H2D transfers
    void* pinnedOutputBuffer_;
    size_t pinnedOutputSize_;
    
    // Phase 3A: Unified Memory for zero-copy input transfers
    uint8_t* unifiedInputBuffer_;
    size_t unifiedInputSize_;
    bool unifiedMemoryEnabled_;
    
    // Configuration
    DetectionConfig config_;
    bool initialized_;
    spdlog::logger* logger_;
    SimdDetection::SimdLevel simdLevel_;
};

} // namespace ObjectDetection

#endif // TENSORRT_BACKEND_H