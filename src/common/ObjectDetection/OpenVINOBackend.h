#ifndef OPENVINO_BACKEND_H
#define OPENVINO_BACKEND_H

#include "InferenceBackend.h"
#include "CpuFeatures.h"
#include <openvino/openvino.hpp>
#include <spdlog/logger.h>
#include <memory>
#include <vector>
#include <string>
#include <mutex>
#include <atomic>

namespace ObjectDetection {

class OpenVINOBackend : public InferenceBackend {
public:
    explicit OpenVINOBackend(spdlog::logger* logger, SimdDetection::SimdLevel simdLevel);
    ~OpenVINOBackend() override;
    
    // InferenceBackend interface
    bool Initialize(const std::vector<uint8_t>& modelData, const DetectionConfig& config, const std::vector<uint8_t>& weightsData = {}) override;
    void Destroy() override;
    const std::vector<uint8_t>& RunInference(const std::vector<uint8_t>& inputTensor) override;
    
    cv::Size GetInputSize() const override;
    std::vector<int64_t> GetInputShape() const override;
    std::vector<int64_t> GetOutputShape() const override;
    
    InferenceProvider GetProvider() const override { return InferenceProvider::OPENVINO; }

private:
    void ConfigureCompiledModel(const DetectionConfig& config);
    void ConfigureThreadLocalCore(ov::Core& core);  // Configure thread-local core
    
    // OpenVINO objects
    ov::Core core_;
    std::shared_ptr<ov::Model> model_;
    ov::CompiledModel compiledModel_;
    ov::InferRequest inferRequest_;
    
    // Model metadata
    std::vector<int64_t> inputShape_;
    std::vector<int64_t> outputShape_;
    std::vector<std::string> inputNames_;
    std::vector<std::string> outputNames_;
    ov::element::Type inputType_;
    ov::element::Type outputType_;
    
    // Runtime data
    std::vector<uint8_t> outputData_;
    
    // Configuration
    DetectionConfig config_;
    bool initialized_;
    spdlog::logger* logger_;
    SimdDetection::SimdLevel simdLevel_;

    // Thread safety
    mutable std::mutex inferenceMutex_;

    // Store model data for thread-local recreation
    std::vector<uint8_t> modelData_;
    std::vector<uint8_t> weightsData_;

    // Generation counter to invalidate thread-local caches after Destroy()
    std::atomic<uint32_t> generation_{0};
};

} // namespace ObjectDetection

#endif // OPENVINO_BACKEND_H