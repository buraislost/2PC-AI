#ifndef YOLO_PROCESSOR_H
#define YOLO_PROCESSOR_H

#include "Detection.h"
#include "DetectionConfig.h"
#include "CpuFeatures.h"
#include <opencv2/core/mat.hpp>
#include <vector>
#include <spdlog/logger.h>


namespace ObjectDetection {

// Pure YOLOv8 algorithm processing - no inference infrastructure
class YoloProcessor {
public:
    explicit YoloProcessor(spdlog::logger& logger, SimdDetection::SimdLevel simdLevel);
    
    // Explicitly destroy all resources and reset state
    void Destroy();
    
    // YOLOv8 preprocessing (direct resize, normalization, CHW conversion)
    cv::Mat Preprocess(const cv::Mat& image, const cv::Size& inputSize);
    
    // YOLOv8 postprocessing (parse detections only)
    std::vector<Detection> Postprocess(const std::vector<float>& outputs,
                                     const std::vector<int64_t>& outputShape,
                                     const cv::Size& originalSize,
                                     const cv::Size& inputSize,
                                     float confThreshold,
                                     bool preNMSLayer = false);
    
    // Unified NMS with automatic GPU/CPU selection for optimal performance
    std::vector<Detection> ApplyNMS(const std::vector<Detection>& detections, float iouThreshold);

    // Prepare input tensor for inference (HWC -> CHW conversion)
    std::vector<uint8_t> PrepareInputTensor(const cv::Mat& processed);

private:
    spdlog::logger& logger_;
    SimdDetection::SimdLevel simdLevel_;

    // Pre-allocated buffers for performance
    mutable std::vector<cv::Mat> channels_;
    mutable std::vector<float> floatInputBuffer_;
    mutable std::vector<cv::Rect> tempBoxes_;
    mutable std::vector<float> tempConfidences_;
    mutable std::vector<int> tempClassIds_;
    mutable std::vector<int> nmsIndices_;

    // Additional pre-allocated buffers for optimized processing
    mutable std::vector<Detection> tempDetections_;
    mutable std::vector<Detection> nmsResults_;
    mutable std::vector<uint8_t> suppressionFlags_;

    // Pre-allocated preprocessing buffer (eliminates thread_local and first-call allocation)
    cv::Mat preprocessedBuffer_;
    
    // CPU fallback NMS
    std::vector<Detection> ApplyNMS_CPU(const std::vector<Detection>& detections, float iouThreshold) const;
    
    // PreNMS layer postprocessing for models with built-in NMS
    std::vector<Detection> PostprocessPreNMS(const std::vector<float>& outputs,
                                           const std::vector<int64_t>& outputShape,
                                           const cv::Size& originalSize,
                                           const cv::Size& inputSize,
                                           float confThreshold) const;
};

} // namespace ObjectDetection

#endif // YOLO_PROCESSOR_H