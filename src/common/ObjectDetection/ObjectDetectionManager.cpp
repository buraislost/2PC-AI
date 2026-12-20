#include "ObjectDetectionManager.h"
#include "OnnxBackend.h"
#include "OpenVINOBackend.h"
#include "TensorRTBackend.h"
#include "GpuClockManager.h"
#include <stdexcept>
#include <chrono>
#include <opencv2/imgproc.hpp>

namespace ObjectDetection {

ObjectDetectionManager::ObjectDetectionManager(spdlog::logger& logger)
    : logger_(logger), initialized_(false) {
    // Detect CPU SIMD capabilities once at construction
    simdLevel_ = SimdDetection::Detector::GetSimdLevel();

    // Initialize GPU clock manager
    GpuClockManager::Instance().Initialize(&logger_);
}

ObjectDetectionManager::~ObjectDetectionManager() {
    Destroy();
}

void ObjectDetectionManager::Destroy() {
    if (!initialized_) {
        return; // Already destroyed or never initialized
    }

    logger_.info("ObjectDetectionManager: Destroying resources");

    // Unlock GPU clocks
    GpuClockManager::Instance().UnlockClocks();

    // Call explicit Destroy() methods on each component before resetting
    if (yoloProcessor_) {
        yoloProcessor_->Destroy();
    }
    if (rawDetProcessor_) {
        rawDetProcessor_->Destroy();
    }
    inferenceBackend_->Destroy();

    // Reset processors after explicit destruction
    yoloProcessor_.reset();
    rawDetProcessor_.reset();

    // Reset inference backend after explicit destruction
    inferenceBackend_.reset();

    // Clear pre-allocated buffers
    floatOutput_.clear();
    floatOutput_.shrink_to_fit();

    // Reset state
    initialized_ = false;
    config_ = DetectionConfig{};

    logger_.info("ObjectDetectionManager: Resources destroyed successfully");
}

bool ObjectDetectionManager::Initialize(const std::vector<uint8_t>& modelData,
                                       const DetectionConfig& config,
                                       const std::vector<uint8_t>& weightsData) {
    try {
        config_ = config;

        // Create inference backend based on provider
        CreateInferenceBackend();

        // Initialize inference backend
        if (!inferenceBackend_->Initialize(modelData, config, weightsData)) {
            logger_.error("Failed to initialize inference backend");
            return false;
        }

        // Lock GPU clocks to max for consistent latency (TensorRT and ONNX GPU)
        if (config_.provider == InferenceProvider::TENSORRT ||
            (config_.provider == InferenceProvider::ONNX_RUNTIME && config_.deviceMode == DeviceMode::GPU)) {
            GpuClockManager::Instance().LockClocksToMax();
        }

        // Log model information for debugging
        auto inputShape = inferenceBackend_->GetInputShape();
        auto outputShape = inferenceBackend_->GetOutputShape();

        // Create algorithm processor based on backend type
        CreateAlgorithmProcessor();

        initialized_ = true;
        return true;

    } catch (const std::exception& e) {
        logger_.error("Failed to initialize ObjectDetectionManager: {}", e.what());
        initialized_ = false;
        return false;
    }
}

std::vector<Detection> ObjectDetectionManager::Detect(const cv::Mat& image, bool isRGB) {
    if (!initialized_) {
        throw std::runtime_error("ObjectDetectionManager not initialized");
    }


    if (config_.provider == InferenceProvider::TENSORRT) {
        return DetectFastTensorRT(image, isRGB);
    }

    try {
        cv::Size inputSize = inferenceBackend_->GetInputSize();

        // Step 1: Preprocess based on algorithm type
        cv::Mat preprocessed;
        std::vector<uint8_t> inputTensor;

        if (config_.processor == DetectionProcessor::YOLO) {
            preprocessed = yoloProcessor_->Preprocess(image, inputSize);
            inputTensor = yoloProcessor_->PrepareInputTensor(preprocessed);
        } else {
            preprocessed = rawDetProcessor_->Preprocess(image, inputSize, isRGB);
            inputTensor = rawDetProcessor_->PrepareInputTensor(preprocessed);
        }

        // Step 2: Run inference
        std::vector<uint8_t> outputTensor = inferenceBackend_->RunInference(inputTensor);

        // Step 3: Postprocess based on algorithm type
        std::vector<Detection> detections;

        // Auto-detect pre-NMS format (declared here for scope across YOLO and NMS sections)
        bool autoDetectedPreNMS = false;

        if (config_.processor == DetectionProcessor::YOLO) {
            // YOLO processing - use IOType from config
            floatOutput_.clear();

            switch (config_.ioType) {
                case IOType::FP16: {
                    if (outputTensor.size() % 2 != 0) {
                        logger_.error("Invalid FP16 tensor size: {}", outputTensor.size());
                        return {};
                    }
                    size_t fp16_count = outputTensor.size() / 2;
                    floatOutput_.reserve(fp16_count);

                    const Ort::Float16_t* fp16_data = reinterpret_cast<const Ort::Float16_t*>(outputTensor.data());
                    for (size_t i = 0; i < fp16_count; i++) {
                        floatOutput_.push_back(static_cast<float>(fp16_data[i]));
                    }
                    break;
                }

                case IOType::FP32: {
                    if (outputTensor.size() % 4 != 0) {
                        logger_.error("Invalid FP32 tensor size: {}", outputTensor.size());
                        return {};
                    }
                    const float* float_data = reinterpret_cast<const float*>(outputTensor.data());
                    size_t float_count = outputTensor.size() / 4;
                    floatOutput_.assign(float_data, float_data + float_count);
                    break;
                }

                case IOType::INT8: {
                    floatOutput_.resize(outputTensor.size());
                    std::transform(outputTensor.begin(), outputTensor.end(), floatOutput_.begin(),
                                  [](uint8_t val) {
                                      int8_t signed_val = static_cast<int8_t>(val);
                                      return static_cast<float>(signed_val) / 127.0f;
                                  });
                    break;
                }

                case IOType::UINT8: {
                    floatOutput_.resize(outputTensor.size());
                    std::transform(outputTensor.begin(), outputTensor.end(), floatOutput_.begin(),
                                  [](uint8_t val) {
                                      return static_cast<float>(val) / 255.0f;
                                  });
                    break;
                }

                default:
                    logger_.error("Unsupported IOType for YOLO processing");
                    return {};
            }

            std::vector<int64_t> outputShape = inferenceBackend_->GetOutputShape();

            // Auto-detect pre-NMS format based on output tensor shape
            if (outputShape.size() == 3) {
                // Pre-NMS format: second dimension is typically a round number (like 300, 8400, etc.)
                // Normal YOLO format: second dimension is classes+5 (like 85 for 80 classes)
                int64_t secondDim = outputShape[1];
                if (secondDim % 100 == 0 && secondDim >= 100) {
                    autoDetectedPreNMS = true;
                }
            }

            detections = yoloProcessor_->Postprocess(floatOutput_, outputShape, image.size(), inputSize, config_.confThreshold, autoDetectedPreNMS);

        } else {
            // RawDet processing - use IOType from config
            floatOutput_.clear();

            switch (config_.ioType) {
                case IOType::FP16: {
                    if (outputTensor.size() % 2 != 0) {
                        logger_.error("Invalid FP16 tensor size: {}", outputTensor.size());
                        return {};
                    }
                    size_t fp16_count = outputTensor.size() / 2;
                    floatOutput_.reserve(fp16_count);

                    const Ort::Float16_t* fp16_data = reinterpret_cast<const Ort::Float16_t*>(outputTensor.data());
                    for (size_t i = 0; i < fp16_count; i++) {
                        floatOutput_.push_back(static_cast<float>(fp16_data[i]));
                    }
                    break;
                }

                case IOType::FP32: {
                    if (outputTensor.size() % 4 != 0) {
                        logger_.error("Invalid FP32 tensor size: {}", outputTensor.size());
                        return {};
                    }
                    const float* float_data = reinterpret_cast<const float*>(outputTensor.data());
                    size_t float_count = outputTensor.size() / 4;
                    floatOutput_.assign(float_data, float_data + float_count);

                    break;
                }

                case IOType::INT8: {
                    floatOutput_.resize(outputTensor.size());
                    std::transform(outputTensor.begin(), outputTensor.end(), floatOutput_.begin(),
                                  [](uint8_t val) {
                                      // Convert INT8 (-128 to 127) to float
                                      int8_t signed_val = static_cast<int8_t>(val);
                                      return static_cast<float>(signed_val) / 127.0f;
                                  });
                    break;
                }

                case IOType::UINT8: {
                    floatOutput_.resize(outputTensor.size());
                    std::transform(outputTensor.begin(), outputTensor.end(), floatOutput_.begin(),
                                  [](uint8_t val) {
                                      return static_cast<float>(val) / 255.0f;
                                  });
                    break;
                }

                default:
                    logger_.error("Unsupported IOType for RawDet processing");
                    return {};
            }

            std::vector<int64_t> outputShape = inferenceBackend_->GetOutputShape();
            detections = rawDetProcessor_->Postprocess(floatOutput_, outputShape, image.size(), inputSize, config_.confThreshold, config_);
        }

        // Step 4: Apply NMS (skip if YOLO model has auto-detected preNMS layer)
        if (config_.processor == DetectionProcessor::YOLO) {
            // For YOLO: skip NMS if auto-detected preNMS format
            if (!autoDetectedPreNMS) {
                detections = yoloProcessor_->ApplyNMS(detections, config_.iouThreshold);
            }
        } else {
            // For RawDet: always apply NMS
            detections = rawDetProcessor_->ApplyNMS(detections, config_.iouThreshold);
        }

        return detections;

    } catch (const std::exception& e) {
        // logger_.error("Detection failed: {}", e.what());
        return {};
    }
}

// std::vector<Detection> ObjectDetectionManager::DetectFastONNXGPU(const cv::UMat& image, bool isRGB) {
//
// }

std::vector<Detection> ObjectDetectionManager::DetectFastTensorRT(const cv::Mat& image, bool isRGB) {
    if (!initialized_) {
        throw std::runtime_error("ObjectDetectionManager not initialized");
    }

    // FAST PATH: Only available for TensorRT backend
    if (config_.provider != InferenceProvider::TENSORRT) {
        logger_.warn("DetectFastTensorRT called but backend is not TensorRT - falling back to standard Detect");
        return Detect(image, isRGB);
    }

    try {
        // Cast to TensorRT backend for direct access
        auto* tensorrtBackend = dynamic_cast<TensorRTBackend*>(inferenceBackend_.get());
        if (!tensorrtBackend) {
            throw std::runtime_error("Failed to cast to TensorRTBackend");
        }

        // ULTRA-FAST PATH: Direct GPU processing (no CPU preprocessing)
        // This bypasses:
        // - CPU image resize/format conversion
        // - CPU RGB→CHW tensor conversion
        // - CPU-to-GPU memory copy
        // Instead: GPU resize + GPU RGB→CHW + GPU inference in one stream
        // The CUDA path copies the frame straight into the input tensor, so it
        // must already be the model's input size (e.g. capture 320 vs model 192).
        // Postprocess scales boxes back to image.size().
        cv::Size inputSize = inferenceBackend_->GetInputSize();
        const cv::Mat* frame = &image;
        if (image.size() != inputSize || !image.isContinuous()) {
            cv::resize(image, trtResized_, inputSize, 0, 0, cv::INTER_LINEAR);
            frame = &trtResized_;
        }
        std::vector<uint8_t> outputTensor = tensorrtBackend->ProcessFrameDirectCUDA(*frame, isRGB);

        // Step 2: Postprocess based on algorithm type (keep CPU postprocessing for now)
        std::vector<Detection> detections;

        // Auto-detect pre-NMS format (declared here for scope across YOLO and NMS sections)
        bool autoDetectedPreNMS = false;

        if (config_.processor == DetectionProcessor::YOLO) {
            // YOLO processing - use IOType from config
            floatOutput_.clear();

            switch (config_.ioType) {
                case IOType::FP16: {
                    if (outputTensor.size() % 2 != 0) {
                        logger_.error("Invalid FP16 tensor size: {}", outputTensor.size());
                        return {};
                    }
                    size_t fp16_count = outputTensor.size() / 2;
                    floatOutput_.reserve(fp16_count);

                    const Ort::Float16_t* fp16_data = reinterpret_cast<const Ort::Float16_t*>(outputTensor.data());
                    for (size_t i = 0; i < fp16_count; i++) {
                        floatOutput_.push_back(static_cast<float>(fp16_data[i]));
                    }
                    break;
                }

                case IOType::FP32: {
                    if (outputTensor.size() % 4 != 0) {
                        logger_.error("Invalid FP32 tensor size: {}", outputTensor.size());
                        return {};
                    }
                    const float* float_data = reinterpret_cast<const float*>(outputTensor.data());
                    size_t float_count = outputTensor.size() / 4;
                    floatOutput_.assign(float_data, float_data + float_count);
                    break;
                }

                case IOType::INT8: {
                    floatOutput_.resize(outputTensor.size());
                    std::transform(outputTensor.begin(), outputTensor.end(), floatOutput_.begin(),
                                  [](uint8_t val) {
                                      int8_t signed_val = static_cast<int8_t>(val);
                                      return static_cast<float>(signed_val) / 127.0f;
                                  });
                    break;
                }

                case IOType::UINT8: {
                    floatOutput_.resize(outputTensor.size());
                    std::transform(outputTensor.begin(), outputTensor.end(), floatOutput_.begin(),
                                  [](uint8_t val) {
                                      return static_cast<float>(val) / 255.0f;
                                  });
                    break;
                }

                default:
                    logger_.error("Unsupported IOType for YOLO processing");
                    return {};
            }

            std::vector<int64_t> outputShape = inferenceBackend_->GetOutputShape();

            // Auto-detect pre-NMS format based on output tensor shape
            if (outputShape.size() == 3) {
                // Pre-NMS format: second dimension is typically a round number (like 300, 8400, etc.)
                // Normal YOLO format: second dimension is classes+5 (like 85 for 80 classes)
                int64_t secondDim = outputShape[1];
                if (secondDim % 100 == 0 && secondDim >= 100) {
                    autoDetectedPreNMS = true;
                }
            }

            detections = yoloProcessor_->Postprocess(floatOutput_, outputShape, image.size(), inputSize, config_.confThreshold, autoDetectedPreNMS);

        } else {
            // RawDet processing - use IOType from config
            floatOutput_.clear();

            switch (config_.ioType) {
                case IOType::FP16: {
                    if (outputTensor.size() % 2 != 0) {
                        logger_.error("Invalid FP16 tensor size: {}", outputTensor.size());
                        return {};
                    }
                    size_t fp16_count = outputTensor.size() / 2;
                    floatOutput_.reserve(fp16_count);

                    const Ort::Float16_t* fp16_data = reinterpret_cast<const Ort::Float16_t*>(outputTensor.data());
                    for (size_t i = 0; i < fp16_count; i++) {
                        floatOutput_.push_back(static_cast<float>(fp16_data[i]));
                    }
                    break;
                }

                case IOType::FP32: {
                    if (outputTensor.size() % 4 != 0) {
                        logger_.error("Invalid FP32 tensor size: {}", outputTensor.size());
                        return {};
                    }
                    const float* float_data = reinterpret_cast<const float*>(outputTensor.data());
                    size_t float_count = outputTensor.size() / 4;
                    floatOutput_.assign(float_data, float_data + float_count);

                    break;
                }

                case IOType::INT8: {
                    floatOutput_.resize(outputTensor.size());
                    std::transform(outputTensor.begin(), outputTensor.end(), floatOutput_.begin(),
                                  [](uint8_t val) {
                                      // Convert INT8 (-128 to 127) to float
                                      int8_t signed_val = static_cast<int8_t>(val);
                                      return static_cast<float>(signed_val) / 127.0f;
                                  });
                    break;
                }

                case IOType::UINT8: {
                    floatOutput_.resize(outputTensor.size());
                    std::transform(outputTensor.begin(), outputTensor.end(), floatOutput_.begin(),
                                  [](uint8_t val) {
                                      return static_cast<float>(val) / 255.0f;
                                  });
                    break;
                }

                default:
                    logger_.error("Unsupported IOType for RawDet processing");
                    return {};
            }

            std::vector<int64_t> outputShape = inferenceBackend_->GetOutputShape();
            detections = rawDetProcessor_->Postprocess(floatOutput_, outputShape, image.size(), inputSize, config_.confThreshold, config_);
        }

        // Step 3: Apply NMS (skip if YOLO model has auto-detected preNMS layer)
        if (config_.processor == DetectionProcessor::YOLO) {
            // For YOLO: skip NMS if auto-detected preNMS format
            if (!autoDetectedPreNMS) {
                detections = yoloProcessor_->ApplyNMS(detections, config_.iouThreshold);
            }
        } else {
            // For RawDet: always apply NMS
            detections = rawDetProcessor_->ApplyNMS(detections, config_.iouThreshold);
        }

        return detections;

    } catch (const std::exception& e) {
        logger_.error("TensorRT fast detection failed: {}", e.what());
        return {};
    }
}

cv::Size ObjectDetectionManager::GetInputSize() const {
    if (!initialized_) {
        return cv::Size(640, 640);
    }
    return inferenceBackend_->GetInputSize();
}

void ObjectDetectionManager::WarmupGPU(int iterations) {
    if (!initialized_) {
        logger_.warn("Cannot warmup GPU: ObjectDetectionManager not initialized");
        return;
    }

    // Only perform warmup for TensorRT backend
    if (config_.provider != InferenceProvider::TENSORRT) {
        logger_.info("GPU warmup skipped: not using TensorRT backend");
        return;
    }

    // Cast to TensorRT backend and call warmup
    auto* tensorrtBackend = dynamic_cast<TensorRTBackend*>(inferenceBackend_.get());
    if (tensorrtBackend) {
        tensorrtBackend->WarmupForConsistentLatency(iterations);
    } else {
        logger_.warn("GPU warmup failed: could not cast to TensorRTBackend");
    }
}

void ObjectDetectionManager::CreateInferenceBackend() {
    switch (config_.provider) {
        case InferenceProvider::ONNX_RUNTIME:
            inferenceBackend_ = std::make_unique<OnnxBackend>(&logger_, simdLevel_);
            logger_.info("Created ONNX Runtime backend");
            break;

        case InferenceProvider::OPENVINO:
            logger_.info("Creating OpenVINO backend");
            inferenceBackend_ = std::make_unique<OpenVINOBackend>(&logger_, simdLevel_);
            logger_.info("Created OpenVINO backend");
            break;

    case InferenceProvider::TENSORRT: {
        inferenceBackend_ = std::make_unique<TensorRTBackend>(&logger_, simdLevel_);
        logger_.info("Created TensorRT backend");
        break;
        }

        default:
            throw std::runtime_error("Unsupported inference provider");
    }
}

void ObjectDetectionManager::CreateAlgorithmProcessor() {
    switch (config_.processor) {
        case DetectionProcessor::YOLO:
            yoloProcessor_ = std::make_unique<YoloProcessor>(logger_, simdLevel_);
            logger_.info("Created YOLO processor");
            break;

        case DetectionProcessor::RAWDET:
            rawDetProcessor_ = std::make_unique<RawDetProcessor>(logger_, simdLevel_);
            logger_.info("Created RawDet processor");
            break;

        default:
            throw std::runtime_error("Unsupported detection backend");
    }
}

} // namespace ObjectDetection