#include "RawDetProcessor.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <numeric>
#include <opencv2/opencv.hpp>

namespace ObjectDetection {

// Helper functions matching NCNN implementation
static float Sigmoid(float x) {
    return 1.0f / (1.0f + std::exp(-x));
}

static float Tanh(float x) {
    return 2.0f / (1.0f + std::exp(-2.0f * x)) - 1.0f;
}

RawDetProcessor::RawDetProcessor(spdlog::logger& logger, SimdDetection::SimdLevel simdLevel)
    : logger_(logger), simdLevel_(simdLevel) {
    channels_.reserve(3);
    tempBoxes_.reserve(1000);
    tempConfidences_.reserve(1000);
    tempClassIds_.reserve(1000);
    nmsIndices_.reserve(1000);
    // Note: tensorData_ removed to avoid corruption issues
}

void RawDetProcessor::Destroy() {
    // Clear all buffers and free memory
    channels_.clear();
    channels_.shrink_to_fit();
    
    tempBoxes_.clear();
    tempBoxes_.shrink_to_fit();
    
    tempConfidences_.clear();
    tempConfidences_.shrink_to_fit();
    
    tempClassIds_.clear();
    tempClassIds_.shrink_to_fit();
    
    nmsIndices_.clear();
    nmsIndices_.shrink_to_fit();
}

cv::Mat RawDetProcessor::Preprocess(const cv::Mat& image, const cv::Size& inputSize, bool isRGB) {
    cv::Mat processed;
    
    // CRITICAL: Must resize to model input size to prevent buffer overflow
    cv::resize(image, processed, inputSize, 0, 0, cv::INTER_LINEAR);
    
    return processed;
}

std::vector<uint8_t> RawDetProcessor::PrepareInputTensor(const cv::Mat& processed) {
    // Convert HWC to CHW format for inference - optimized direct conversion
    const int height = processed.rows;
    const int width = processed.cols;
    const int channels = processed.channels();
    const int total_pixels = height * width;
    const int required_size = total_pixels * channels;
    
    // Safety check: Ensure processed image has valid dimensions
    if (height <= 0 || width <= 0 || channels <= 0 || !processed.isContinuous()) {
        throw std::runtime_error("Invalid processed image dimensions or non-continuous memory");
    }
    
    // Create a fresh vector to return (avoid member variable corruption)
    std::vector<uint8_t> tensorData(required_size);
    
    if (channels == 3) {
        // Fast direct HWC->CHW conversion for BGR/RGB
        const uint8_t* src = processed.data;
        uint8_t* dst_b = tensorData.data();
        uint8_t* dst_g = dst_b + total_pixels;
        uint8_t* dst_r = dst_g + total_pixels;
        
        // Safety check: Ensure we don't exceed buffer bounds
        if (total_pixels * 3 > static_cast<int>(tensorData.size())) {
            throw std::runtime_error("Tensor buffer overflow: insufficient space for 3-channel conversion");
        }
        
        // Direct memory layout conversion without intermediate channel splits
        for (int i = 0; i < total_pixels; ++i) {
            dst_b[i] = src[i * 3 + 0];  // Blue channel
            dst_g[i] = src[i * 3 + 1];  // Green channel  
            dst_r[i] = src[i * 3 + 2];  // Red channel
        }
    } else if (channels == 1) {
        // Grayscale - direct copy with bounds check
        if (total_pixels > static_cast<int>(tensorData.size())) {
            throw std::runtime_error("Tensor buffer overflow: insufficient space for grayscale conversion");
        }
        std::memcpy(tensorData.data(), processed.data, total_pixels);
    } else {
        // Fallback for other channel counts with bounds checking
        if (total_pixels * channels > static_cast<int>(tensorData.size())) {
            throw std::runtime_error("Tensor buffer overflow: insufficient space for multi-channel conversion");
        }
        for (int c = 0; c < channels; ++c) {
            uint8_t* dst = tensorData.data() + c * total_pixels;
            for (int i = 0; i < total_pixels; ++i) {
                dst[i] = processed.data[i * channels + c];
            }
        }
    }
    
    return tensorData;
}

std::vector<Detection> RawDetProcessor::Postprocess(const std::vector<float>& outputs,
                                                  const std::vector<int64_t>& outputShape,
                                                  const cv::Size& originalSize,
                                                  const cv::Size& inputSize,
                                                  float confThreshold,
                                                  const DetectionConfig& config) {
    std::vector<Detection> detections;
    
    // Get dimensions from actual model output shape (like Python does)
    // Python: raw_output[0].shape gives [1, 7, 16, 16], after [0][0] becomes [7, 16, 16]
    if (outputShape.size() != 4 || outputShape[0] != 1) {
        logger_.error("Unexpected output shape size: {} or batch size: {}", outputShape.size(), outputShape[0]);
        return detections;
    }
    
    int totalChannels = static_cast<int>(outputShape[1]);     // 7
    int featureMapHeight = static_cast<int>(outputShape[2]);  // 16  
    int featureMapWidth = static_cast<int>(outputShape[3]);   // 16
    
    // Verify the size matches
    int expectedSize = totalChannels * featureMapHeight * featureMapWidth;
    if (outputs.size() != expectedSize) {
        logger_.error("Output size mismatch: got {} elements, expected {} ({}x{}x{})",
                     outputs.size(), expectedSize, totalChannels, featureMapHeight, featureMapWidth);
        return detections;
    }
    
    int numClasses = totalChannels - 5; // Subtract obj_score + 4 bbox params
    
    // Use local vectors to avoid potential corruption of member variables
    std::vector<cv::Rect> tempBoxes;
    std::vector<float> tempConfidences;
    std::vector<int> tempClassIds;
    
    tempBoxes.reserve(256);  // Reserve reasonable space
    tempConfidences.reserve(256);
    tempClassIds.reserve(256);
    
    // OPTIMIZED: Direct CHW indexing without transpose (eliminates major bottleneck)
    // Instead of transposing CHW->HWC, calculate CHW indices directly
    const int channel_size = featureMapHeight * featureMapWidth;
    
    // Process detections using direct CHW indexing (much faster than transpose)
    for (int h = 0; h < featureMapHeight; h++) {
        for (int w = 0; w < featureMapWidth; w++) {
            const int spatial_idx = h * featureMapWidth + w;
            
            // Direct CHW access: outputs[c * channel_size + spatial_idx]
            float obj_score = outputs[0 * channel_size + spatial_idx];  // Channel 0
            
            // Find best class using direct CHW indexing
            int best_category = 0;
            float max_cls_score = 0.0f;
            
            // Start from channel 5 for class scores
            for (int c = 0; c < numClasses; c++) {
                float cls_score = outputs[(5 + c) * channel_size + spatial_idx];
                if (cls_score > max_cls_score) {
                    max_cls_score = cls_score;
                    best_category = c;
                }
            }
            
            // Calculate final score (matching NCNN: pow(max_score, 0.4) * pow(obj_score, 0.6))
            float score = std::pow(max_cls_score, 0.4f) * std::pow(obj_score, 0.6f);
            
            // Apply threshold
            if (score > confThreshold) {
                // Get bbox parameters using direct CHW indexing
                float x_offset = Tanh(outputs[1 * channel_size + spatial_idx]);   // Channel 1
                float y_offset = Tanh(outputs[2 * channel_size + spatial_idx]);   // Channel 2
                float box_width = Sigmoid(outputs[3 * channel_size + spatial_idx]); // Channel 3
                float box_height = Sigmoid(outputs[4 * channel_size + spatial_idx]); // Channel 4
                
                // Calculate center coordinates (normalized)
                float cx = (w + x_offset) / featureMapWidth;
                float cy = (h + y_offset) / featureMapHeight;
                
                // Convert to corner coordinates
                int x1 = static_cast<int>((cx - box_width * 0.5f) * originalSize.width);
                int y1 = static_cast<int>((cy - box_height * 0.5f) * originalSize.height);
                int x2 = static_cast<int>((cx + box_width * 0.5f) * originalSize.width);
                int y2 = static_cast<int>((cy + box_height * 0.5f) * originalSize.height);
                
                // Clamp to image bounds
                x1 = std::max(0, std::min(x1, originalSize.width - 1));
                y1 = std::max(0, std::min(y1, originalSize.height - 1));
                x2 = std::max(0, std::min(x2, originalSize.width - 1));
                y2 = std::max(0, std::min(y2, originalSize.height - 1));
                
                // Store as cv::Rect (x, y, width, height)
                tempBoxes.emplace_back(x1, y1, x2 - x1, y2 - y1);
                tempConfidences.push_back(score);
                tempClassIds.push_back(best_category);
            }
        }
    }
    
    // Convert to Detection objects
    detections.reserve(tempBoxes.size());
    for (size_t i = 0; i < tempBoxes.size(); ++i) {
        Detection det;
        det.bbox = tempBoxes[i];
        det.confidence = tempConfidences[i];
        det.class_id = tempClassIds[i];
        detections.push_back(det);
    }
    
    return detections;
}

std::vector<Detection> RawDetProcessor::ApplyNMS(const std::vector<Detection>& detections, float iouThreshold) {
    if (detections.empty()) {
        return {};
    }
    
    // Use local indices vector to avoid corruption
    std::vector<int> indices(detections.size());
    std::iota(indices.begin(), indices.end(), 0);
    
    // Sort by score (descending) using faster comparison
    std::sort(indices.begin(), indices.end(), 
              [&detections](int a, int b) { 
                  return detections[a].confidence > detections[b].confidence; 
              });
    
    std::vector<bool> suppressed(detections.size(), false);
    std::vector<Detection> nmsDetections;
    nmsDetections.reserve(detections.size() / 2);  // Estimate final size
    
    // Optimized NMS with early termination and fast IoU calculation
    for (size_t i = 0; i < indices.size(); ++i) {
        int idx = indices[i];
        
        if (suppressed[idx]) continue;
        
        nmsDetections.push_back(detections[idx]);
        
        const auto& box_a = detections[idx];
        const int x1_a = box_a.bbox.x;
        const int y1_a = box_a.bbox.y;
        const int x2_a = x1_a + box_a.bbox.width;
        const int y2_a = y1_a + box_a.bbox.height;
        const float area_a = static_cast<float>(box_a.bbox.width * box_a.bbox.height);
        
        // Suppress overlapping detections
        for (size_t j = i + 1; j < indices.size(); ++j) {
            int other_idx = indices[j];
            
            if (suppressed[other_idx]) continue;
            
            const auto& box_b = detections[other_idx];
            
            // Only suppress if same category
            if (box_a.class_id != box_b.class_id) continue;
            
            const int x1_b = box_b.bbox.x;
            const int y1_b = box_b.bbox.y;
            const int x2_b = x1_b + box_b.bbox.width;
            const int y2_b = y1_b + box_b.bbox.height;
            
            // Fast intersection check
            const int inter_x1 = std::max(x1_a, x1_b);
            const int inter_y1 = std::max(y1_a, y1_b);
            const int inter_x2 = std::min(x2_a, x2_b);
            const int inter_y2 = std::min(y2_a, y2_b);
            
            if (inter_x1 >= inter_x2 || inter_y1 >= inter_y2) continue;
            
            // Calculate IoU with minimal operations
            const float inter_area = static_cast<float>((inter_x2 - inter_x1) * (inter_y2 - inter_y1));
            const float area_b = static_cast<float>(box_b.bbox.width * box_b.bbox.height);
            const float union_area = area_a + area_b - inter_area;
            const float iou = inter_area / union_area;
            
            if (iou > iouThreshold) {
                suppressed[other_idx] = true;
            }
        }
    }
    
    return nmsDetections;
}

} // namespace ObjectDetection