#ifndef OBJECT_DETECTION_MANAGER_H
#define OBJECT_DETECTION_MANAGER_H

#include "Detection.h"
#include "DetectionConfig.h"
#include "InferenceBackend.h"
#include "YoloProcessor.h"
#include "RawDetProcessor.h"
#include "CpuFeatures.h"
#include <opencv2/core/mat.hpp>
#include <vector>
#include <memory>
#include <spdlog/logger.h>

namespace ObjectDetection {

    // Main interface that combines algorithm processing with inference backend
    class ObjectDetectionManager {
    public:
        explicit ObjectDetectionManager(spdlog::logger& logger);
        ~ObjectDetectionManager();

        // Initialize with model data and configuration
        // For ONNX: only modelData is used
        // For OpenVINO: modelData = XML, weightsData = BIN
        bool Initialize(const std::vector<uint8_t>& modelData,
                       const DetectionConfig& config,
                       const std::vector<uint8_t>& weightsData = {});

        // Explicitly destroy all resources and reset state
        void Destroy();

        // Main detection pipeline with RGB support
        std::vector<Detection> Detect(const cv::Mat& image, bool isRGB = false);
        
        // TENSORRT FAST PATH: Direct CUDA processing (bypasses CPU preprocessing entirely)
        std::vector<Detection> DetectFastTensorRT(const cv::Mat& image, bool isRGB = true);

        // Get configuration and model info
        const DetectionConfig& GetConfig() const { return config_; }
        cv::Size GetInputSize() const;
        bool IsInitialized() const { return initialized_; }

        // GPU warmup for consistent latency (TensorRT only)
        // Call after Initialize() to let GPU settle into stable P-state
        void WarmupGPU(int iterations = 200);

    private:
        void CreateInferenceBackend();
        void CreateAlgorithmProcessor();

        // Components
        std::unique_ptr<InferenceBackend> inferenceBackend_;
        std::unique_ptr<YoloProcessor> yoloProcessor_;
        std::unique_ptr<RawDetProcessor> rawDetProcessor_;

        // Pre-allocated buffer for output tensor conversion (avoids heap alloc per frame)
        std::vector<float> floatOutput_;
        cv::Mat trtResized_;  // capture frame resized to the TensorRT input size

        // Configuration
        DetectionConfig config_;
        spdlog::logger& logger_;
        bool initialized_;
        SimdDetection::SimdLevel simdLevel_;
    };

} // namespace ObjectDetection

#endif // OBJECT_DETECTION_MANAGER_H