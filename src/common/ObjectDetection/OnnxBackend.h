#ifndef ONNX_BACKEND_H
#define ONNX_BACKEND_H

#include <chrono>
#include <memory>
#include <onnxruntime_cxx_api.h>
#include <spdlog/logger.h>
#include <string>
#include <vector>
#include "InferenceBackend.h"
#include "CpuFeatures.h"

namespace ObjectDetection {

class OnnxBackend : public InferenceBackend {
public:
    explicit OnnxBackend(spdlog::logger* logger, SimdDetection::SimdLevel simdLevel);
    ~OnnxBackend() override;
    
    // InferenceBackend interface
    bool Initialize(const std::vector<uint8_t>& modelData, const DetectionConfig& config, const std::vector<uint8_t>& weightsData = {}) override;
    void Destroy() override;
    const std::vector<uint8_t>& RunInference(const std::vector<uint8_t>& inputTensor) override;
    
    cv::Size GetInputSize() const override;
    std::vector<int64_t> GetInputShape() const override;
    std::vector<int64_t> GetOutputShape() const override;

    // TENSORRT-SPECIFIC FAST PATH: Direct GPU frame processing (bypasses CPU preprocessing)
    std::vector<uint8_t> ProcessFrameDirectGPU(const cv::UMat& frame, bool isRGB = true);
    
    InferenceProvider GetProvider() const override { return InferenceProvider::ONNX_RUNTIME; }

private:
    void ConfigureSessionOptions(const DetectionConfig& config);
    void PreAllocateBuffers();
    void InitializeTensors();
    
    // Optimized conversion functions
    inline void ConvertUInt8ToFloat(const uint8_t* src, float* dst, size_t count) const;
    inline void ConvertUInt8ToFloat16(const uint8_t* src, Ort::Float16_t* dst, size_t count) const;
    
    // ONNX Runtime objects
    std::unique_ptr<Ort::Env> env_;
    std::unique_ptr<Ort::Session> session_;
    std::unique_ptr<Ort::SessionOptions> sessionOptions_;
    std::unique_ptr<Ort::MemoryInfo> memoryInfo_;
    std::unique_ptr<Ort::MemoryInfo> gpuMemoryInfo_;
    std::unique_ptr<Ort::IoBinding> ioBinding_;
    
    // GPU tensors for zero-copy processing
    std::vector<Ort::Value> gpuInputTensors_;
    std::vector<Ort::Value> gpuOutputTensors_;
    
    // Model metadata
    std::vector<int64_t> inputShape_;
    std::vector<int64_t> outputShape_;
    std::vector<std::string> inputNames_;
    std::vector<std::string> outputNames_;
    std::vector<const char*> inputNamePtrs_;
    std::vector<const char*> outputNamePtrs_;
    ONNXTensorElementDataType inputType_;
    ONNXTensorElementDataType outputType_;
    
    // Runtime data (pre-allocated, reused)
    std::vector<Ort::Value> inputTensors_;
    std::vector<Ort::Value> outputTensors_;
    std::vector<uint8_t> outputData_;
    
    // Buffers for different data types (pre-allocated, persistent)
    std::vector<float> floatInputBuffer_;
    std::vector<Ort::Float16_t> fp16InputBuffer_;
    std::vector<float> floatOutputBuffer_;
    std::vector<Ort::Float16_t> fp16OutputBuffer_;
    
    // Pre-computed sizes for optimization
    size_t inputElementCount_;
    size_t outputElementCount_;
    size_t inputByteSize_;
    size_t outputByteSize_;
    bool tensorsInitialized_;
    
    // Configuration
    DetectionConfig config_;
    bool initialized_;
    spdlog::logger* logger_;
    SimdDetection::SimdLevel simdLevel_;
    Ort::RunOptions runOptions_{nullptr};
};

} // namespace ObjectDetection

#endif // ONNX_BACKEND_H