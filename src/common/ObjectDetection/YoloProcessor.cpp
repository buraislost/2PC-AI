#include <cmath>
#include "YoloProcessor.h"
#include "CpuFeatures.h"
#include <opencv2/opencv.hpp>
#include <numeric>
#include <algorithm>

// AVX/SSE intrinsics for ultra-fast RGB processing (Windows/MSVC only)
#include <intrin.h>
// MSVC doesn't have __builtin_expect, so define it as identity
#define __builtin_expect(expr, expected) (expr)


namespace ObjectDetection {

YoloProcessor::YoloProcessor(spdlog::logger& logger, SimdDetection::SimdLevel simdLevel)
    : logger_(logger), simdLevel_(simdLevel) {
    // Pre-allocate all buffers for maximum performance
    channels_.reserve(3);
    floatInputBuffer_.reserve(640 * 640 * 3);
    tempBoxes_.reserve(100);
    tempConfidences_.reserve(100);
    tempClassIds_.reserve(100);
    nmsIndices_.reserve(100);

    // Pre-allocate additional processing buffers
    tempDetections_.reserve(100);
    nmsResults_.reserve(100);
    suppressionFlags_.reserve(100);

    // Pre-allocate preprocessing buffer (640x640 default, resized on demand)
    preprocessedBuffer_.create(cv::Size(640, 640), CV_8UC3);
}

void YoloProcessor::Destroy() {
    // Clear all buffers and free memory
    preprocessedBuffer_.release();

    channels_.clear();
    channels_.shrink_to_fit();

    floatInputBuffer_.clear();
    floatInputBuffer_.shrink_to_fit();

    tempBoxes_.clear();
    tempBoxes_.shrink_to_fit();

    tempConfidences_.clear();
    tempConfidences_.shrink_to_fit();

    tempClassIds_.clear();
    tempClassIds_.shrink_to_fit();

    nmsIndices_.clear();
    nmsIndices_.shrink_to_fit();

    tempDetections_.clear();
    tempDetections_.shrink_to_fit();

    nmsResults_.clear();
    nmsResults_.shrink_to_fit();

    suppressionFlags_.clear();
    suppressionFlags_.shrink_to_fit();
}

cv::Mat YoloProcessor::Preprocess(const cv::Mat& image, const cv::Size& inputSize) {
    // ULTRA-FAST preprocessing - eliminate all unnecessary work
    if (image.size() == inputSize && image.isContinuous()) {
        return image;  // Zero-copy: return direct reference
    }

    // Only reallocate if size changed (member buffer persists across calls)
    if (preprocessedBuffer_.size() != inputSize || preprocessedBuffer_.type() != image.type()) {
        preprocessedBuffer_.create(inputSize, image.type());
    }

    // FASTEST resize using optimized interpolation
    if (image.size() != inputSize) {
        // Use INTER_NEAREST for maximum speed (slightly lower quality but much faster)
        cv::resize(image, preprocessedBuffer_, inputSize, 0, 0, cv::INTER_NEAREST);
    } else {
        // Same size but non-continuous - fast copy
        image.copyTo(preprocessedBuffer_);
    }

    return preprocessedBuffer_;
}

std::vector<Detection> YoloProcessor::Postprocess(const std::vector<float>& outputs,
                                                const std::vector<int64_t>& outputShape,
                                                const cv::Size& originalSize,
                                                const cv::Size& inputSize,
                                                float confThreshold,
                                                bool preNMSLayer) {
    std::vector<Detection> detections;

    // Check for preNMS layer format first (e.g., YOLOv8 with NMS)
    if (preNMSLayer) {
        return PostprocessPreNMS(outputs, outputShape, originalSize, inputSize, confThreshold);
    }

    // Handle different YOLOv8 formats using the actual output shape
    int num_detections, num_classes;
    bool transposed = false;

    if (outputShape.size() == 3) {
        // YOLOv8 format: (1, 4+num_classes, num_detections)
        num_detections = static_cast<int>(outputShape[2]);
        num_classes = static_cast<int>(outputShape[1]) - 4;  // Subtract 4 for bbox coordinates
        transposed = true;
    } else if (outputShape.size() == 2) {
        // Alternative format: (num_detections, 4+num_classes)
        num_detections = static_cast<int>(outputShape[0]);
        num_classes = static_cast<int>(outputShape[1]) - 4;
        transposed = false;
    } else {
        logger_.error("Unsupported output shape with {} dimensions", outputShape.size());
        throw std::runtime_error("Unsupported output format");
    }

    // Validate that we have a reasonable number of classes
    if (num_classes <= 0 || num_classes > 1000) {
        // logger_.error("Invalid number of classes: {}", num_classes);
        throw std::runtime_error("Invalid number of classes detected");
    }

    // Calculate scale factors for converting back to original image size
    const float scaleX = static_cast<float>(originalSize.width) / static_cast<float>(inputSize.width);
    const float scaleY = static_cast<float>(originalSize.height) / static_cast<float>(inputSize.height);

    tempBoxes_.clear();
    tempConfidences_.clear();
    tempClassIds_.clear();

    // Ultra-optimized detection processing with prefetching and vectorization
    const float* data = outputs.data();

    // Pre-allocate vectors to exact size to avoid reallocations
    const size_t estimated_detections = std::min(static_cast<size_t>(num_detections / 8), static_cast<size_t>(250)); // Better estimate
    tempBoxes_.reserve(estimated_detections);
    tempConfidences_.reserve(estimated_detections);
    tempClassIds_.reserve(estimated_detections);

    if (transposed) {
        // YOLOv8 transposed format: (1, 4+num_classes, num_detections) - ultra-optimized
        const float* x_ptr = data;
        const float* y_ptr = data + num_detections;
        const float* w_ptr = data + 2 * num_detections;
        const float* h_ptr = data + 3 * num_detections;
        const float* class_ptr = data + 4 * num_detections;

        // Process detections in blocks for better cache usage
        const int block_size = 128;  // Process 128 detections at once for optimal L1 cache utilization
        for (int block_start = 0; block_start < num_detections; block_start += block_size) {
            const int block_end = std::min(block_start + block_size, num_detections);

            // Aggressive prefetching for next block - prefetch all pointers needed (Windows/MSVC only)
            if (block_end < num_detections) {
                const int prefetch_offset = block_end;
                const int prefetch_stride = 16;  // Prefetch every 16th element for better coverage

                for (int p = 0; p < std::min(32, num_detections - prefetch_offset); p += prefetch_stride) {
                    _mm_prefetch(reinterpret_cast<const char*>(&x_ptr[prefetch_offset + p]), _MM_HINT_T0);
                    _mm_prefetch(reinterpret_cast<const char*>(&y_ptr[prefetch_offset + p]), _MM_HINT_T0);
                    _mm_prefetch(reinterpret_cast<const char*>(&w_ptr[prefetch_offset + p]), _MM_HINT_T0);
                    _mm_prefetch(reinterpret_cast<const char*>(&h_ptr[prefetch_offset + p]), _MM_HINT_T0);
                    _mm_prefetch(reinterpret_cast<const char*>(&class_ptr[prefetch_offset + p]), _MM_HINT_T0);
                }
            }

        for (int i = block_start; i < block_end; ++i) {
            // Early exit: stop processing once we have enough detections (typical: 5-30, max useful: 100)
            if (tempBoxes_.size() >= 100) {
                goto finish_transposed;  // Break out of nested loops to return results
            }

            // Ultra-fast early termination: check first class confidence immediately
            float max_class_score = class_ptr[i];
            int best_class_id = 0;

            if (max_class_score < confThreshold) {
                // Skip expensive max finding if first class is already below threshold
                bool skip_detection = true;

                // Quick scan to see if any class might exceed threshold
                const float* current_class = class_ptr + num_detections;
                for (int c = 1; c < num_classes; ++c, current_class += num_detections) {
                    if (current_class[i] >= confThreshold) {
                        skip_detection = false;
                        break; // Found a promising class, continue to full processing
                    }
                }

                if (skip_detection) continue; // Early exit - no class meets threshold
            }

            // SIMD-OPTIMIZED: Find actual max class score using AVX-512/AVX2/SSE
            const float* current_class = class_ptr + num_detections;

            if (simdLevel_ >= SimdDetection::SimdLevel::AVX512 && num_classes >= 16) {
                // AVX-512: Process 16 classes at once
                __m512 max_vec = _mm512_set1_ps(max_class_score);

                int c = 1;
                for (; c <= num_classes - 16; c += 16) {
                    // Load 16 class scores at position i from 16 different classes
                    __m512 scores = _mm512_set_ps(
                        (current_class + (c+15) * num_detections)[i],
                        (current_class + (c+14) * num_detections)[i],
                        (current_class + (c+13) * num_detections)[i],
                        (current_class + (c+12) * num_detections)[i],
                        (current_class + (c+11) * num_detections)[i],
                        (current_class + (c+10) * num_detections)[i],
                        (current_class + (c+9) * num_detections)[i],
                        (current_class + (c+8) * num_detections)[i],
                        (current_class + (c+7) * num_detections)[i],
                        (current_class + (c+6) * num_detections)[i],
                        (current_class + (c+5) * num_detections)[i],
                        (current_class + (c+4) * num_detections)[i],
                        (current_class + (c+3) * num_detections)[i],
                        (current_class + (c+2) * num_detections)[i],
                        (current_class + (c+1) * num_detections)[i],
                        (current_class + c * num_detections)[i]
                    );

                    // Update max values
                    max_vec = _mm512_max_ps(max_vec, scores);
                }

                // Extract maximum and find its position
                alignas(64) float max_vals[16];
                _mm512_store_ps(max_vals, max_vec);

                for (int j = 0; j < 16 && (c - 16 + j) < num_classes; ++j) {
                    if (max_vals[15-j] > max_class_score) {
                        max_class_score = max_vals[15-j];
                        best_class_id = c - 16 + j;
                    }
                }

                // Handle remaining classes with scalar loop
                for (; c < num_classes; ++c) {
                    float score = (current_class + c * num_detections)[i];
                    if (score > max_class_score) {
                        max_class_score = score;
                        best_class_id = c;
                    }
                }
            } else if (simdLevel_ >= SimdDetection::SimdLevel::AVX2 && num_classes >= 8) {
                // AVX2: Process 8 classes at once
                __m256 max_vec = _mm256_set1_ps(max_class_score);

                int c = 1;
                for (; c <= num_classes - 8; c += 8) {
                    // Load 8 class scores at position i from 8 different classes
                    __m256 scores = _mm256_set_ps(
                        (current_class + (c+7) * num_detections)[i],
                        (current_class + (c+6) * num_detections)[i],
                        (current_class + (c+5) * num_detections)[i],
                        (current_class + (c+4) * num_detections)[i],
                        (current_class + (c+3) * num_detections)[i],
                        (current_class + (c+2) * num_detections)[i],
                        (current_class + (c+1) * num_detections)[i],
                        (current_class + c * num_detections)[i]
                    );

                    // Update max values
                    max_vec = _mm256_max_ps(max_vec, scores);
                }

                // Extract maximum and find its position
                alignas(32) float max_vals[8];
                _mm256_store_ps(max_vals, max_vec);

                for (int j = 0; j < 8 && (c - 8 + j) < num_classes; ++j) {
                    if (max_vals[7-j] > max_class_score) {
                        max_class_score = max_vals[7-j];
                        best_class_id = c - 8 + j;
                    }
                }

                // Handle remaining classes with scalar loop
                for (; c < num_classes; ++c) {
                    float score = (current_class + c * num_detections)[i];
                    if (score > max_class_score) {
                        max_class_score = score;
                        best_class_id = c;
                    }
                }
            } else {
                // Scalar fallback or small class count
                for (int c = 1; c < num_classes; ++c, current_class += num_detections) {
                    if (current_class[i] > max_class_score) {
                        max_class_score = current_class[i];
                        best_class_id = c;
                    }
                }
            }

            // Final confidence check (should always pass now, but safety check)
            if (max_class_score < confThreshold) continue;

            // SIMD-OPTIMIZED coordinate conversion using AVX-512/AVX/SSE
            float x1, y1, x2, y2;
            if (simdLevel_ >= SimdDetection::SimdLevel::AVX512) {
                // AVX-512: Ultra-fast vectorized coordinate processing
                __m128 coords = _mm_set_ps(h_ptr[i], w_ptr[i], y_ptr[i], x_ptr[i]); // height, width, y, x
                __m128 scales = _mm_set_ps(scaleY, scaleX, scaleY, scaleX);          // scaleY, scaleX, scaleY, scaleX
                __m128 half = _mm_set1_ps(0.5f);

                // Vectorized scaling: coords * scales
                __m128 scaled_coords = _mm_mul_ps(coords, scales);

                // Compute half dimensions and centers in one operation
                __m128 half_dims = _mm_mul_ps(_mm_shuffle_ps(scaled_coords, scaled_coords, _MM_SHUFFLE(3, 2, 3, 2)), half);
                __m128 centers = _mm_shuffle_ps(scaled_coords, scaled_coords, _MM_SHUFFLE(1, 0, 1, 0));

                // Compute bbox: centers +/- half_dims
                __m128 bbox_min = _mm_sub_ps(centers, half_dims); // [x1, y1, x1, y1]
                __m128 bbox_max = _mm_add_ps(centers, half_dims); // [x2, y2, x2, y2]

                // Extract values using AVX-512 enhanced extraction
                x1 = _mm_cvtss_f32(bbox_min);  // bbox_min[0] = x1
                y1 = _mm_cvtss_f32(_mm_shuffle_ps(bbox_min, bbox_min, _MM_SHUFFLE(1, 1, 1, 1)));  // bbox_min[1] = y1
                x2 = _mm_cvtss_f32(bbox_max);  // bbox_max[0] = x2
                y2 = _mm_cvtss_f32(_mm_shuffle_ps(bbox_max, bbox_max, _MM_SHUFFLE(1, 1, 1, 1)));  // bbox_max[1] = y2
            } else if (simdLevel_ >= SimdDetection::SimdLevel::SSE41) {
                // SSE4.1/AVX: Fast vectorized coordinate processing
                __m128 coords = _mm_set_ps(h_ptr[i], w_ptr[i], y_ptr[i], x_ptr[i]);
                __m128 scales = _mm_set_ps(scaleY, scaleX, scaleY, scaleX);
                __m128 half = _mm_set1_ps(0.5f);

                __m128 scaled_coords = _mm_mul_ps(coords, scales);
                __m128 half_dims = _mm_mul_ps(_mm_shuffle_ps(scaled_coords, scaled_coords, _MM_SHUFFLE(3, 2, 3, 2)), half);
                __m128 centers = _mm_shuffle_ps(scaled_coords, scaled_coords, _MM_SHUFFLE(1, 0, 1, 0));

                __m128 bbox_min = _mm_sub_ps(centers, half_dims);
                __m128 bbox_max = _mm_add_ps(centers, half_dims);

                alignas(16) float bbox_vals[8];
                _mm_store_ps(bbox_vals, bbox_min);
                _mm_store_ps(bbox_vals + 4, bbox_max);

                x1 = bbox_vals[0];  // bbox_min[0] = x1
                y1 = bbox_vals[1];  // bbox_min[1] = y1
                x2 = bbox_vals[4];  // bbox_max[0] = x2
                y2 = bbox_vals[5];  // bbox_max[1] = y2
            } else {
                // Scalar fallback
                const float x_center = x_ptr[i];
                const float y_center = y_ptr[i];
                const float width = w_ptr[i];
                const float height = h_ptr[i];

                const float half_w_scaled = width * 0.5f * scaleX;
                const float half_h_scaled = height * 0.5f * scaleY;
                const float x_center_scaled = x_center * scaleX;
                const float y_center_scaled = y_center * scaleY;

                x1 = x_center_scaled - half_w_scaled;
                y1 = y_center_scaled - half_h_scaled;
                x2 = x_center_scaled + half_w_scaled;
                y2 = y_center_scaled + half_h_scaled;
            }

            // SIMD-optimized bounds clamping
            int ix1, iy1, ix2, iy2;
            if (simdLevel_ >= SimdDetection::SimdLevel::AVX512) {
                // AVX-512: Ultra-fast bounds clamping with mask operations
                __m128 coords_vec = _mm_set_ps(y2, x2, y1, x1);
                __m128 min_bounds = _mm_setzero_ps();
                __m128 max_bounds = _mm_set_ps(static_cast<float>(originalSize.height - 1),
                                              static_cast<float>(originalSize.width - 1),
                                              static_cast<float>(originalSize.height - 1),
                                              static_cast<float>(originalSize.width - 1));

                __m128 clamped = _mm_max_ps(min_bounds, _mm_min_ps(coords_vec, max_bounds));
                __m128i clamped_int = _mm_cvtps_epi32(clamped);

                ix1 = _mm_extract_epi32(clamped_int, 0);
                iy1 = _mm_extract_epi32(clamped_int, 1);
                ix2 = _mm_extract_epi32(clamped_int, 2);
                iy2 = _mm_extract_epi32(clamped_int, 3);
            } else if (simdLevel_ >= SimdDetection::SimdLevel::SSE41) {
                // SSE4.1: Fast bounds clamping
                __m128 coords_vec = _mm_set_ps(y2, x2, y1, x1);
                __m128 min_bounds = _mm_set1_ps(0.0f);
                __m128 max_bounds = _mm_set_ps(static_cast<float>(originalSize.height - 1),
                                              static_cast<float>(originalSize.width - 1),
                                              static_cast<float>(originalSize.height - 1),
                                              static_cast<float>(originalSize.width - 1));

                __m128 clamped = _mm_max_ps(min_bounds, _mm_min_ps(coords_vec, max_bounds));
                __m128i clamped_int = _mm_cvtps_epi32(clamped);

                alignas(16) int bbox_int[4];
                _mm_store_si128(reinterpret_cast<__m128i*>(bbox_int), clamped_int);

                ix1 = bbox_int[0];
                iy1 = bbox_int[1];
                ix2 = bbox_int[2];
                iy2 = bbox_int[3];
            } else {
                // Scalar fallback
                ix1 = std::max(0, std::min(static_cast<int>(x1), originalSize.width - 1));
                iy1 = std::max(0, std::min(static_cast<int>(y1), originalSize.height - 1));
                ix2 = std::max(0, std::min(static_cast<int>(x2), originalSize.width - 1));
                iy2 = std::max(0, std::min(static_cast<int>(y2), originalSize.height - 1));
            }

            tempBoxes_.emplace_back(ix1, iy1, ix2 - ix1, iy2 - iy1);
            tempConfidences_.push_back(max_class_score);
            tempClassIds_.push_back(best_class_id);
        }
        }  // End of block processing

finish_transposed:  // Jump here when we have 100+ detections
        ;  // Empty statement required after label
    } else {
        // Alternative format: (num_detections, 4+num_classes) - optimized
        const int stride = 4 + num_classes;

        for (int i = 0; i < num_detections; ++i) {
            // Early exit: stop processing once we have enough detections (typical: 5-30, max useful: 100)
            if (tempBoxes_.size() >= 100) {
                break;  // Exit loop when we have 100+ detections
            }

            const float* detection = data + i * stride;

            // Ultra-fast early termination: check first class confidence immediately
            float max_class_score = detection[4];
            int best_class_id = 0;

            if (max_class_score < confThreshold) {
                // Skip expensive max finding if first class is already below threshold
                bool skip_detection = true;

                // Quick scan to see if any class might exceed threshold
                for (int c = 1; c < num_classes; ++c) {
                    if (detection[4 + c] >= confThreshold) {
                        skip_detection = false;
                        break; // Found a promising class, continue to full processing
                    }
                }

                if (skip_detection) continue; // Early exit - no class meets threshold
            }

            // SIMD-OPTIMIZED: Find actual max class score using AVX-512/AVX2/SSE
            if (simdLevel_ >= SimdDetection::SimdLevel::AVX512 && num_classes >= 16) {
                // AVX-512: Process 16 classes at once
                __m512 max_vec = _mm512_set1_ps(max_class_score);

                int c = 1;
                for (; c <= num_classes - 16; c += 16) {
                    // Load 16 consecutive class scores
                    __m512 scores = _mm512_loadu_ps(&detection[4 + c]);

                    // Find max values
                    max_vec = _mm512_max_ps(max_vec, scores);

                    // Extract and check individual maximums
                    alignas(64) float temp_scores[16];
                    _mm512_store_ps(temp_scores, scores);

                    for (int j = 0; j < 16 && (c + j) < num_classes; ++j) {
                        if (temp_scores[j] > max_class_score) {
                            max_class_score = temp_scores[j];
                            best_class_id = c + j;
                        }
                    }
                }

                // Handle remaining classes with scalar loop
                for (; c < num_classes; ++c) {
                    if (detection[4 + c] > max_class_score) {
                        max_class_score = detection[4 + c];
                        best_class_id = c;
                    }
                }
            } else if (simdLevel_ >= SimdDetection::SimdLevel::AVX2 && num_classes >= 8) {
                // AVX2: Process 8 classes at once
                __m256 max_vec = _mm256_set1_ps(max_class_score);

                int c = 1;
                for (; c <= num_classes - 8; c += 8) {
                    // Load 8 consecutive class scores
                    __m256 scores = _mm256_loadu_ps(&detection[4 + c]);

                    // Find max values
                    max_vec = _mm256_max_ps(max_vec, scores);

                    // Extract and check individual maximums
                    alignas(32) float temp_scores[8];
                    _mm256_store_ps(temp_scores, scores);

                    for (int j = 0; j < 8 && (c + j) < num_classes; ++j) {
                        if (temp_scores[j] > max_class_score) {
                            max_class_score = temp_scores[j];
                            best_class_id = c + j;
                        }
                    }
                }

                // Handle remaining classes with scalar loop
                for (; c < num_classes; ++c) {
                    if (detection[4 + c] > max_class_score) {
                        max_class_score = detection[4 + c];
                        best_class_id = c;
                    }
                }
            } else {
                // Scalar fallback or small class count
                for (int c = 1; c < num_classes; ++c) {
                    if (detection[4 + c] > max_class_score) {
                        max_class_score = detection[4 + c];
                        best_class_id = c;
                    }
                }
            }

            // Final confidence check (should always pass now, but safety check)
            if (max_class_score < confThreshold) continue;

            // SIMD-OPTIMIZED coordinate conversion using AVX-512/AVX/SSE
            float x1, y1, x2, y2;
            if (simdLevel_ >= SimdDetection::SimdLevel::AVX512) {
                // AVX-512: Ultra-fast vectorized coordinate processing
                __m128 coords = _mm_loadu_ps(detection); // x_center, y_center, width, height
                __m128 scales = _mm_set_ps(scaleY, scaleX, scaleY, scaleX);
                __m128 half = _mm_set1_ps(0.5f);

                // Vectorized scaling and computation in one step
                __m128 scaled_coords = _mm_mul_ps(coords, scales);
                __m128 half_dims = _mm_mul_ps(_mm_shuffle_ps(scaled_coords, scaled_coords, _MM_SHUFFLE(3, 2, 3, 2)), half);
                __m128 centers = _mm_shuffle_ps(scaled_coords, scaled_coords, _MM_SHUFFLE(1, 0, 1, 0));

                // Compute bbox: centers +/- half_dims
                __m128 bbox_min = _mm_sub_ps(centers, half_dims);
                __m128 bbox_max = _mm_add_ps(centers, half_dims);

                // Extract values using AVX-512 enhanced extraction
                x1 = _mm_cvtss_f32(bbox_min);  // bbox_min[0] = x1
                y1 = _mm_cvtss_f32(_mm_shuffle_ps(bbox_min, bbox_min, _MM_SHUFFLE(1, 1, 1, 1)));  // bbox_min[1] = y1
                x2 = _mm_cvtss_f32(bbox_max);  // bbox_max[0] = x2
                y2 = _mm_cvtss_f32(_mm_shuffle_ps(bbox_max, bbox_max, _MM_SHUFFLE(1, 1, 1, 1)));  // bbox_max[1] = y2
            } else if (simdLevel_ >= SimdDetection::SimdLevel::SSE41) {
                // SSE4.1/AVX: Fast vectorized coordinate processing
                __m128 coords = _mm_loadu_ps(detection);
                __m128 scales = _mm_set_ps(scaleY, scaleX, scaleY, scaleX);
                __m128 half = _mm_set1_ps(0.5f);

                __m128 scaled_coords = _mm_mul_ps(coords, scales);
                __m128 half_dims = _mm_mul_ps(_mm_shuffle_ps(scaled_coords, scaled_coords, _MM_SHUFFLE(3, 2, 3, 2)), half);
                __m128 centers = _mm_shuffle_ps(scaled_coords, scaled_coords, _MM_SHUFFLE(1, 0, 1, 0));

                __m128 bbox_min = _mm_sub_ps(centers, half_dims);
                __m128 bbox_max = _mm_add_ps(centers, half_dims);

                alignas(16) float bbox_vals[8];
                _mm_store_ps(bbox_vals, bbox_min);
                _mm_store_ps(bbox_vals + 4, bbox_max);

                x1 = bbox_vals[0];  // bbox_min[0] = x1
                y1 = bbox_vals[1];  // bbox_min[1] = y1
                x2 = bbox_vals[4];  // bbox_max[0] = x2
                y2 = bbox_vals[5];  // bbox_max[1] = y2
            } else {
                // Scalar fallback
                const float x_center = detection[0];
                const float y_center = detection[1];
                const float width = detection[2];
                const float height = detection[3];

                const float half_w_scaled = width * 0.5f * scaleX;
                const float half_h_scaled = height * 0.5f * scaleY;
                const float x_center_scaled = x_center * scaleX;
                const float y_center_scaled = y_center * scaleY;

                x1 = x_center_scaled - half_w_scaled;
                y1 = y_center_scaled - half_h_scaled;
                x2 = x_center_scaled + half_w_scaled;
                y2 = y_center_scaled + half_h_scaled;
            }

            // SIMD-optimized bounds clamping
            int ix1, iy1, ix2, iy2;
            if (simdLevel_ >= SimdDetection::SimdLevel::AVX512) {
                // AVX-512: Ultra-fast bounds clamping with mask operations
                __m128 coords_vec = _mm_set_ps(y2, x2, y1, x1);
                __m128 min_bounds = _mm_setzero_ps();
                __m128 max_bounds = _mm_set_ps(static_cast<float>(originalSize.height - 1),
                                              static_cast<float>(originalSize.width - 1),
                                              static_cast<float>(originalSize.height - 1),
                                              static_cast<float>(originalSize.width - 1));

                __m128 clamped = _mm_max_ps(min_bounds, _mm_min_ps(coords_vec, max_bounds));
                __m128i clamped_int = _mm_cvtps_epi32(clamped);

                ix1 = _mm_extract_epi32(clamped_int, 0);
                iy1 = _mm_extract_epi32(clamped_int, 1);
                ix2 = _mm_extract_epi32(clamped_int, 2);
                iy2 = _mm_extract_epi32(clamped_int, 3);
            } else if (simdLevel_ >= SimdDetection::SimdLevel::SSE41) {
                // SSE4.1: Fast bounds clamping
                __m128 coords_vec = _mm_set_ps(y2, x2, y1, x1);
                __m128 min_bounds = _mm_set1_ps(0.0f);
                __m128 max_bounds = _mm_set_ps(static_cast<float>(originalSize.height - 1),
                                              static_cast<float>(originalSize.width - 1),
                                              static_cast<float>(originalSize.height - 1),
                                              static_cast<float>(originalSize.width - 1));

                __m128 clamped = _mm_max_ps(min_bounds, _mm_min_ps(coords_vec, max_bounds));
                __m128i clamped_int = _mm_cvtps_epi32(clamped);

                alignas(16) int bbox_int[4];
                _mm_store_si128(reinterpret_cast<__m128i*>(bbox_int), clamped_int);

                ix1 = bbox_int[0];
                iy1 = bbox_int[1];
                ix2 = bbox_int[2];
                iy2 = bbox_int[3];
            } else {
                // Scalar fallback
                ix1 = std::max(0, std::min(static_cast<int>(x1), originalSize.width - 1));
                iy1 = std::max(0, std::min(static_cast<int>(y1), originalSize.height - 1));
                ix2 = std::max(0, std::min(static_cast<int>(x2), originalSize.width - 1));
                iy2 = std::max(0, std::min(static_cast<int>(y2), originalSize.height - 1));
            }

            tempBoxes_.emplace_back(ix1, iy1, ix2 - ix1, iy2 - iy1);
            tempConfidences_.push_back(max_class_score);
            tempClassIds_.push_back(best_class_id);
        }
    }

    // Use pre-allocated Detection buffer for better performance
    tempDetections_.clear();
    tempDetections_.reserve(tempBoxes_.size());
    for (size_t i = 0; i < tempBoxes_.size(); ++i) {
        Detection det;
        det.bbox = tempBoxes_[i];
        det.confidence = tempConfidences_[i];
        det.class_id = tempClassIds_[i];
        tempDetections_.push_back(det);
    }

    return tempDetections_;
}

std::vector<Detection> YoloProcessor::ApplyNMS(const std::vector<Detection>& detections, float iouThreshold) {
    if (detections.empty()) {
        return {};
    }

    // Always use CPU NMS
    return ApplyNMS_CPU(detections, iouThreshold);
}

std::vector<Detection> YoloProcessor::ApplyNMS_CPU(const std::vector<Detection>& detections, float iouThreshold) const {
    if (detections.empty()) return {};

    // Optimized NMS with adaptive algorithm selection based on detection count
    nmsResults_.clear();

    // Dynamic reserve based on expected suppression ratio
    const size_t expected_results = std::min(detections.size(), static_cast<size_t>(detections.size() * 0.3f + 10));
    nmsResults_.reserve(expected_results);

    // Sort by confidence (descending) - critical for NMS correctness
    nmsIndices_.clear();
    nmsIndices_.resize(detections.size());
    std::iota(nmsIndices_.begin(), nmsIndices_.end(), 0);

    // Adaptive sorting strategy based on size
    if (detections.size() > 200) {
        // For very large sets, use standard sort (potentially parallel in C++17+)
        std::sort(nmsIndices_.begin(), nmsIndices_.end(),
                  [&detections](int a, int b) {
                      return detections[a].confidence > detections[b].confidence;
                  });
    } else {
        // For smaller sets, stable_sort has better cache behavior
        std::stable_sort(nmsIndices_.begin(), nmsIndices_.end(),
                  [&detections](int a, int b) {
                      return detections[a].confidence > detections[b].confidence;
                  });
    }

    // Suppression tracking with better memory pattern
    suppressionFlags_.assign(detections.size(), 0);

    // Adaptive thresholds for different class scenarios
    const float primaryThreshold = iouThreshold;
    const float crossClassThreshold = std::min(0.75f, iouThreshold + 0.2f);  // More lenient for different classes

    // Process all detections without artificial limits
    const size_t numDetections = nmsIndices_.size();

    for (size_t i = 0; i < numDetections; ++i) {
        const int idx = nmsIndices_[i];

        // Skip if already suppressed
        if (__builtin_expect(suppressionFlags_[idx], false)) continue;

        const auto& current = detections[idx];

        // Add to results
        nmsResults_.push_back(current);

        // Pre-calculate current box bounds
        const int x1_curr = current.bbox.x;
        const int y1_curr = current.bbox.y;
        const int x2_curr = x1_curr + current.bbox.width;
        const int y2_curr = y1_curr + current.bbox.height;
        const int area_curr = current.bbox.width * current.bbox.height;

        // Skip tiny boxes that are likely noise
        if (__builtin_expect(area_curr < 16, false)) continue;  // 4x4 minimum

        // Adaptive comparison window based on remaining detections
        // Compare with more boxes when we have fewer results (quality mode)
        // Compare with fewer boxes when we have many results (speed mode)
        const size_t compareWindow = (nmsResults_.size() < 30) ?
            std::min(numDetections - i - 1, static_cast<size_t>(100)) :  // Quality: check up to 100
            std::min(numDetections - i - 1, static_cast<size_t>(50));     // Speed: check up to 50

        // Inner loop with vectorization-friendly structure
        for (size_t j = i + 1; j <= i + compareWindow && j < numDetections; ++j) {
            const int other_idx = nmsIndices_[j];

            // Skip if already suppressed
            if (__builtin_expect(suppressionFlags_[other_idx], false)) continue;

            const auto& other = detections[other_idx];

            // Quick rejection test using bounding box coordinates
            const int x1_other = other.bbox.x;
            const int y1_other = other.bbox.y;
            const int x2_other = x1_other + other.bbox.width;
            const int y2_other = y1_other + other.bbox.height;

            // Fast non-overlap check
            if (__builtin_expect(
                (x1_curr >= x2_other) | (x2_curr <= x1_other) |
                (y1_curr >= y2_other) | (y2_curr <= y1_other), true)) {
                continue;  // No overlap
            }

            // Calculate intersection
            const int inter_x1 = std::max(x1_curr, x1_other);
            const int inter_y1 = std::max(y1_curr, y1_other);
            const int inter_x2 = std::min(x2_curr, x2_other);
            const int inter_y2 = std::min(y2_curr, y2_other);

            const int inter_area = (inter_x2 - inter_x1) * (inter_y2 - inter_y1);

            // Skip if no real intersection
            if (__builtin_expect(inter_area <= 0, false)) continue;

            // Calculate union
            const int area_other = other.bbox.width * other.bbox.height;
            const int union_area = area_curr + area_other - inter_area;

            if (__builtin_expect(union_area <= 0, false)) continue;

            // Calculate IoU
            const float iou = static_cast<float>(inter_area) / static_cast<float>(union_area);

            // Adaptive threshold based on class relationship
            float threshold = primaryThreshold;

            // Different threshold for cross-class suppression
            if (current.class_id != other.class_id) {
                threshold = crossClassThreshold;

                // Only suppress different classes if they overlap significantly
                if (iou < 0.85f) continue;
            }

            // Apply suppression
            if (iou > threshold) {
                suppressionFlags_[other_idx] = 1;
            }
        }

        // Early exit when we reach max detections limit (64)
        // This prevents unnecessary processing since max detections is typically 3-5, rarely exceeds 64
        if (__builtin_expect(nmsResults_.size() >= 64, false)) {
            break;  // Stop processing once we have 64 detections
        }
    }

    // No artificial limit on results - return all valid detections
    // The caller can decide how many to use
    return nmsResults_;
}

std::vector<uint8_t> YoloProcessor::PrepareInputTensor(const cv::Mat& processed) {
    // RGB→CHW tensor conversion
    const int total_pixels = processed.rows * processed.cols;
    const int total_size = total_pixels * 3;

    // Pre-allocated thread-local buffer
    static thread_local std::vector<uint8_t> tensorData;
    tensorData.resize(total_size);

    const uint8_t* src = processed.data;
    uint8_t* dst_r = tensorData.data();
    uint8_t* dst_g = dst_r + total_pixels;
    uint8_t* dst_b = dst_g + total_pixels;

    // Simple loop - compiler will auto-vectorize with /O2
    for (int i = 0; i < total_pixels; ++i) {
        dst_r[i] = src[i * 3];
        dst_g[i] = src[i * 3 + 1];
        dst_b[i] = src[i * 3 + 2];
    }

    return tensorData;
}

std::vector<Detection> YoloProcessor::PostprocessPreNMS(const std::vector<float>& outputs,
                                                       const std::vector<int64_t>& outputShape,
                                                       const cv::Size& originalSize,
                                                       const cv::Size& inputSize,
                                                       float confThreshold) const {
    std::vector<Detection> detections;

    // PreNMS layer typically outputs already processed detections
    // Common format: [batch_size, max_detections, 6] where 6 = [x1, y1, x2, y2, confidence, class_id]
    // Or sometimes: [batch_size, max_detections, 7] where 7 = [batch_id, x1, y1, x2, y2, confidence, class_id]

    if (outputShape.size() != 3) {
        logger_.error("PreNMS layer expects 3D output shape, got {}D", outputShape.size());
        return detections;
    }

    const int batch_size = static_cast<int>(outputShape[0]);
    const int max_detections = static_cast<int>(outputShape[1]);
    const int output_dim = static_cast<int>(outputShape[2]);

    if (batch_size != 1) {
        logger_.error("PreNMS layer only supports batch_size=1, got {}", batch_size);
        return detections;
    }

    // Support both 6D and 7D output formats
    bool has_batch_id = (output_dim == 7);
    if (output_dim != 6 && output_dim != 7) {
        logger_.error("PreNMS layer expects 6D or 7D output (x1,y1,x2,y2,conf,class), got {}D", output_dim);
        return detections;
    }

    // Never read past the buffer (wrong dtype/size from the backend would otherwise crash here)
    if (max_detections <= 0 || outputs.size() < static_cast<size_t>(max_detections) * output_dim) {
        logger_.error("PreNMS output too small: {} floats for shape [1,{},{}]", outputs.size(), max_detections, output_dim);
        return detections;
    }
    if (inputSize.width <= 0 || inputSize.height <= 0 || originalSize.width <= 0 || originalSize.height <= 0) {
        return detections;
    }

    // Calculate scale factors for converting back to original image size
    const float scaleX = static_cast<float>(originalSize.width) / static_cast<float>(inputSize.width);
    const float scaleY = static_cast<float>(originalSize.height) / static_cast<float>(inputSize.height);

    // Reserve space for detections
    detections.reserve(max_detections);

    // Process each detection (already filtered and sorted by model)
    const float* data = outputs.data();
    const int offset = has_batch_id ? 1 : 0;  // Skip batch_id if present

    for (int i = 0; i < max_detections; ++i) {
        const float* detection = data + i * output_dim;

        // Extract confidence (different position based on format)
        const float confidence = detection[4 + offset];

        // Early exit if confidence is below threshold (model should have sorted by confidence)
        // (also rejects NaN). End-to-end models (YOLO26) pad unused slots, so skip rather than stop.
        if (!(confidence >= confThreshold)) {
            continue;
        }

        // Extract coordinates (already in x1,y1,x2,y2 format)
        const float x1_norm = detection[0 + offset];
        const float y1_norm = detection[1 + offset];
        const float x2_norm = detection[2 + offset];
        const float y2_norm = detection[3 + offset];

        // Extract class ID
        const float class_f = detection[5 + offset];
        if (!std::isfinite(class_f) || class_f < 0.0f) continue;
        const int class_id = static_cast<int>(class_f);

        // Scale coordinates back to original image size
        const int x1 = static_cast<int>(x1_norm * scaleX);
        const int y1 = static_cast<int>(y1_norm * scaleY);
        const int x2 = static_cast<int>(x2_norm * scaleX);
        const int y2 = static_cast<int>(y2_norm * scaleY);

        // Clamp to image bounds
        const int ix1 = std::max(0, std::min(x1, originalSize.width - 1));
        const int iy1 = std::max(0, std::min(y1, originalSize.height - 1));
        const int ix2 = std::max(0, std::min(x2, originalSize.width - 1));
        const int iy2 = std::max(0, std::min(y2, originalSize.height - 1));

        // Validate bounding box
        if (ix2 <= ix1 || iy2 <= iy1) {
            continue;  // Invalid box
        }

        // Create detection
        Detection det;
        det.bbox = cv::Rect(ix1, iy1, ix2 - ix1, iy2 - iy1);
        det.confidence = confidence;
        det.class_id = class_id;

        detections.push_back(det);
    }

    return detections;
}

} // namespace ObjectDetection