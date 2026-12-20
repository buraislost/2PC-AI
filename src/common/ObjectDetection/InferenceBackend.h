#ifndef INFERENCE_BACKEND_H
#define INFERENCE_BACKEND_H

#include "Detection.h"
#include "DetectionConfig.h"
#include <opencv2/core/mat.hpp>
#include <vector>
#include <string>
#include <memory>

namespace ObjectDetection {

// Pure inference interface - handles model loading and raw inference
class InferenceBackend {
public:
    virtual ~InferenceBackend() = default;
    
    // Initialize the inference engine with model from memory
    // For ONNX: only modelData is used
    // For OpenVINO: modelData = XML, weightsData = BIN
    virtual bool Initialize(const std::vector<uint8_t>& modelData, const DetectionConfig& config, const std::vector<uint8_t>& weightsData = {}) = 0;
    
    // Explicitly destroy all resources and reset state
    virtual void Destroy() = 0;
    
    // Run inference on preprocessed input tensor
    virtual const std::vector<uint8_t>& RunInference(const std::vector<uint8_t>& inputTensor) = 0;
    
    // Get model input/output information
    virtual cv::Size GetInputSize() const = 0;
    virtual std::vector<int64_t> GetInputShape() const = 0;
    virtual std::vector<int64_t> GetOutputShape() const = 0;
    
    // Backend information
    virtual InferenceProvider GetProvider() const = 0;
};

} // namespace ObjectDetection

#endif // INFERENCE_BACKEND_H