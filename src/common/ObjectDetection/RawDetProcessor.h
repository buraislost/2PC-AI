#ifndef RAWDET_PROCESSOR_H
#define RAWDET_PROCESSOR_H

#include "Detection.h"
#include "DetectionConfig.h"
#include "CpuFeatures.h"
#include <opencv2/core/mat.hpp>
#include <vector>
#include <spdlog/logger.h>

namespace ObjectDetection {

// RawDet/FastestDet algorithm processing - matches NCNN implementation
class RawDetProcessor {
public:
    explicit RawDetProcessor(spdlog::logger& logger, SimdDetection::SimdLevel simdLevel);
    
    // Explicitly destroy all resources and reset state
    void Destroy();
    
    // Preprocessing - resize to model input size and handle RGB/BGR conversion
    cv::Mat Preprocess(const cv::Mat& image, const cv::Size& inputSize, bool isRGB = false);
    
    // Postprocessing - NCNN FastestDet style
    std::vector<Detection> Postprocess(const std::vector<float>& outputs,
                                     const std::vector<int64_t>& outputShape,
                                     const cv::Size& originalSize,
                                     const cv::Size& inputSize,
                                     float confThreshold,
                                     const DetectionConfig& config);
    
    // NMS - matching NCNN implementation
    std::vector<Detection> ApplyNMS(const std::vector<Detection>& detections, float iouThreshold);
    
    // Prepare input tensor for inference (HWC to CHW conversion)
    std::vector<uint8_t> PrepareInputTensor(const cv::Mat& processed);

private:
    spdlog::logger& logger_;
    SimdDetection::SimdLevel simdLevel_;

    // Pre-allocated buffers for performance (eliminate all allocations)
    mutable std::vector<cv::Mat> channels_;
    mutable std::vector<cv::Rect> tempBoxes_;
    mutable std::vector<float> tempConfidences_;
    mutable std::vector<int> tempClassIds_;
    mutable std::vector<int> nmsIndices_;
};

} // namespace ObjectDetection

#endif // RAWDET_PROCESSOR_H