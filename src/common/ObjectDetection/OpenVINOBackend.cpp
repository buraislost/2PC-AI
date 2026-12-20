#include "WindowsHeaders.h"
#include "OpenVINOBackend.h"
#include <stdexcept>
#include <algorithm>
#include <filesystem>

// SIMD intrinsics for ultra-fast conversions
#ifdef _MSC_VER
    #include <intrin.h>
#else
    #include <immintrin.h>
#endif

namespace ObjectDetection {

OpenVINOBackend::OpenVINOBackend(spdlog::logger* logger, SimdDetection::SimdLevel simdLevel)
    : initialized_(false), logger_(logger), simdLevel_(simdLevel) {
}

OpenVINOBackend::~OpenVINOBackend() {
    Destroy();
}

void OpenVINOBackend::Destroy() {
    if (!initialized_) {
        return; // Already destroyed or never initialized
    }

    std::lock_guard<std::mutex> lock(inferenceMutex_);

    // CRITICAL: Increment generation to invalidate all thread-local caches
    // This forces all threads to recreate their OpenVINO objects on next inference
    generation_++;

    // DON'T try to destroy OpenVINO objects - they can be problematic to reset
    // Just leave them as-is and let them be replaced by new initialization
    // inferRequest_ = ov::InferRequest{}; 
    // compiledModel_ = ov::CompiledModel{};
    // model_.reset();

    // Clear buffers and metadata only
    outputData_.clear();
    inputShape_.clear();
    outputShape_.clear();
    inputNames_.clear();
    outputNames_.clear();
    // Keep modelData_ and weightsData_ for potential reuse

    // Reset state - this prevents any further inference until reinitialized
    initialized_ = false;
}

bool OpenVINOBackend::Initialize(const std::vector<uint8_t>& modelData, const DetectionConfig& config, const std::vector<uint8_t>& weightsData) {
    try {
        if (modelData.empty()) {
            throw std::runtime_error("Model data (XML) is empty");
        }
        if (weightsData.empty()) {
            throw std::runtime_error("Weights data (BIN) is empty");
        }

        config_ = config;
        
        // Store model data for thread-local recreation
        modelData_ = modelData;
        weightsData_ = weightsData;

        // Load model from memory buffers (XML + BIN)
        std::string xmlStr(modelData.begin(), modelData.end());
        ov::Tensor weightsTensor(ov::element::u8, {weightsData.size()}, const_cast<uint8_t*>(weightsData.data()));
        model_ = core_.read_model(xmlStr, weightsTensor);
        
        // Configure compiled model based on config
        ConfigureCompiledModel(config);
        
        // Compile model
        std::string device = "CPU";
        switch (config.deviceMode) {
            case DeviceMode::GPU:
                device = "GPU";
                break;
            case DeviceMode::NPU:
                device = "NPU";
                break;
            case DeviceMode::AUTO:
                device = "AUTO";
                break;
            default:
                device = "CPU";
                break;
        }
        
        compiledModel_ = core_.compile_model(model_, device);
        inferRequest_ = compiledModel_.create_infer_request();
        
        // Get input/output metadata
        auto inputs = model_->inputs();
        auto outputs = model_->outputs();
        
        if (inputs.empty() || outputs.empty()) {
            throw std::runtime_error("Model has no inputs or outputs");
        }
        
        // Input info (first input)
        auto inputPort = inputs[0];
        for (auto name : inputPort.get_names()) {
            inputNames_.push_back(name);
        }
        auto inputShape = inputPort.get_shape();
        inputShape_.assign(inputShape.begin(), inputShape.end());
        inputType_ = inputPort.get_element_type();

        // Output info (first output)
        auto outputPort = outputs[0];
        for (auto name : outputPort.get_names())
        {
            outputNames_.push_back(name);
        }
        auto outputShape = outputPort.get_shape();
        outputShape_.assign(outputShape.begin(), outputShape.end());
        outputType_ = outputPort.get_element_type();
        
        // Prepare output buffer
        size_t outputSize = 1;
        for (auto dim : outputShape_) {
            if (dim > 0) outputSize *= dim;
        }
        outputData_.resize(outputSize);
        
        initialized_ = true;
        return true;
    } catch (const std::exception& e) {
        // Log the actual error for debugging
        std::cerr << "OpenVINO initialization failed: " << e.what() << std::endl;
        initialized_ = false;
        return false;
    }
}

const std::vector<uint8_t>& OpenVINOBackend::RunInference(const std::vector<uint8_t>& inputTensor) {
    if (!initialized_) {
        throw std::runtime_error("Backend not initialized");
    }

    // Thread safety: OpenVINO inference requests are not thread-safe
    std::lock_guard<std::mutex> lock(inferenceMutex_);

    try {
        // COMPLETE THREAD ISOLATION: Recreate entire OpenVINO pipeline in worker thread
        // This prevents any cross-thread contamination of OpenVINO objects
        static thread_local std::unique_ptr<ov::Core> threadCore;
        static thread_local std::shared_ptr<ov::Model> threadModel;
        static thread_local std::unique_ptr<ov::CompiledModel> threadCompiledModel;
        static thread_local std::unique_ptr<ov::InferRequest> threadInferRequest;
        static thread_local uint32_t threadGeneration = 0;

        // Check if we need to recreate due to generation change (after Destroy())
        uint32_t currentGeneration = generation_.load();
        if (!threadInferRequest || threadGeneration != currentGeneration || 
            modelData_.empty() || weightsData_.empty()) {
            
            // FORCE complete reset of all thread-local objects
            threadCore.reset();
            threadModel.reset();
            threadCompiledModel.reset();
            threadInferRequest.reset();
            
            try {
                // Create fresh core in this thread
                threadCore = std::make_unique<ov::Core>();

                // Configure thread-local core with same settings
                ConfigureThreadLocalCore(*threadCore);

                // Validate model data is available
                if (modelData_.empty() || weightsData_.empty()) {
                    throw std::runtime_error("Model data not available for thread-local recreation");
                }

                // Load model from stored data
                std::string xmlStr(modelData_.begin(), modelData_.end());
                ov::Tensor weightsTensor(ov::element::u8, {weightsData_.size()}, const_cast<uint8_t*>(weightsData_.data()));
                threadModel = threadCore->read_model(xmlStr, weightsTensor);

                // Compile model in this thread
                std::string device = "CPU";
                switch (config_.deviceMode) {
                    case DeviceMode::GPU: device = "GPU"; break;
                    case DeviceMode::NPU: device = "NPU"; break;
                    case DeviceMode::AUTO: device = "AUTO"; break;
                    default: device = "CPU"; break;
                }

                threadCompiledModel = std::make_unique<ov::CompiledModel>(threadCore->compile_model(threadModel, device));
                threadInferRequest = std::make_unique<ov::InferRequest>(threadCompiledModel->create_infer_request());

                // Update generation to match current - this marks the thread-local objects as up-to-date
                threadGeneration = currentGeneration;
            } catch (const std::exception& e) {
                // Reset all objects on error
                threadCore.reset();
                threadModel.reset();
                threadCompiledModel.reset();
                threadInferRequest.reset();
                throw std::runtime_error("Thread-local OpenVINO initialization failed: " + std::string(e.what()));
            }
        }

        // Use completely isolated thread-local objects
        auto& localInferRequest = *threadInferRequest;


        // Handle different data types: fp16, fp32, uint8
        auto inputTensorOv = localInferRequest.get_input_tensor(0);
        
        // Input data is always UINT8 bytes, model expects various types
        size_t expectedElementCount = inputTensorOv.get_size(); // Number of elements the model expects
        
        // For FP32/FP16 models: we convert each input byte to one element
        // For UINT8 models: direct byte copy
        if (inputTensor.size() != expectedElementCount) {
            throw std::runtime_error("Input size mismatch: got " + std::to_string(inputTensor.size()) + 
                                    " bytes, expected " + std::to_string(expectedElementCount) + " elements");
        }
        
        if (inputType_ == ov::element::u8) {
            // UINT8 input - direct memory copy
            uint8_t* inputData = inputTensorOv.data<uint8_t>();
            size_t copySize = std::min(inputTensor.size(), static_cast<size_t>(inputTensorOv.get_size()));
            std::memcpy(inputData, inputTensor.data(), copySize);
        }
        else if (inputType_ == ov::element::f32) {
            // FP32 input - SIMD-optimized uint8→float conversion with normalization
            float* inputData = inputTensorOv.data<float>();
            size_t elementCount = inputTensorOv.get_size();
            size_t copyCount = std::min(inputTensor.size(), elementCount);
            const uint8_t* src = inputTensor.data();
            float* dst = inputData;
            constexpr float scale = 1.0f / 255.0f;
            size_t i = 0;

            if (simdLevel_ >= SimdDetection::SimdLevel::AVX512) {
                // AVX-512: Process 16 elements at once
                const __m512 scale_vec = _mm512_set1_ps(scale);
                const size_t avx512_end = (copyCount / 16) * 16;

                for (; i < avx512_end; i += 16) {
                    __m128i u8_values = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
                    __m512i i32_values = _mm512_cvtepu8_epi32(u8_values);
                    __m512 f32_values = _mm512_cvtepi32_ps(i32_values);
                    __m512 normalized = _mm512_mul_ps(f32_values, scale_vec);
                    _mm512_storeu_ps(dst + i, normalized);
                }
            } else if (simdLevel_ >= SimdDetection::SimdLevel::AVX2) {
                // AVX2: Process 8 elements at once
                const __m256 scale_vec = _mm256_set1_ps(scale);
                const size_t avx2_end = (copyCount / 8) * 8;

                for (; i < avx2_end; i += 8) {
                    __m128i u8_values = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src + i));
                    __m256i i32_values = _mm256_cvtepu8_epi32(u8_values);
                    __m256 f32_values = _mm256_cvtepi32_ps(i32_values);
                    __m256 normalized = _mm256_mul_ps(f32_values, scale_vec);
                    _mm256_storeu_ps(dst + i, normalized);
                }
            } else if (simdLevel_ >= SimdDetection::SimdLevel::SSE41) {
                // SSE4.1: Process 4 elements at once
                const __m128 scale_vec = _mm_set1_ps(scale);
                const size_t sse_end = (copyCount / 4) * 4;

                for (; i < sse_end; i += 4) {
                    __m128i u8_values = _mm_cvtsi32_si128(*reinterpret_cast<const int32_t*>(src + i));
                    __m128i i32_values = _mm_cvtepu8_epi32(u8_values);
                    __m128 f32_values = _mm_cvtepi32_ps(i32_values);
                    __m128 normalized = _mm_mul_ps(f32_values, scale_vec);
                    _mm_storeu_ps(dst + i, normalized);
                }
            }

            // Scalar fallback for remaining elements
            for (; i < copyCount; ++i) {
                dst[i] = static_cast<float>(src[i]) * scale;
            }
        }

        else if (inputType_ == ov::element::f16) {
            // FP16 input - convert uint8 bytes to normalized float16 elements
            ov::float16* inputData = inputTensorOv.data<ov::float16>();
            size_t elementCount = inputTensorOv.get_size();
            size_t copyCount = std::min(inputTensor.size(), elementCount);
            constexpr float inv255 = 0.003921569f;  // 1/255 as constant
            for (size_t i = 0; i < copyCount; ++i) {
                inputData[i] = ov::float16(static_cast<float>(inputTensor[i]) * inv255);
            }
        }

        // Run inference
        localInferRequest.infer();

        // Get output tensor and copy data efficiently
        auto outputTensorOv = localInferRequest.get_output_tensor(0);
        
        if (outputType_ == ov::element::f32) {
            const float* outputPtr = outputTensorOv.data<const float>();
            size_t elementCount = outputTensorOv.get_size();
            size_t byteCount = elementCount * sizeof(float);
            
            // Only resize if needed to avoid repeated allocations
            if (outputData_.size() != byteCount) {
                outputData_.resize(byteCount);
            }
            std::memcpy(outputData_.data(), outputPtr, byteCount);
        } else if (outputType_ == ov::element::f16) {
            const ov::float16* outputPtr = outputTensorOv.data<const ov::float16>();
            size_t elementCount = outputTensorOv.get_size();
            size_t byteCount = elementCount * sizeof(ov::float16);
            
            // Only resize if needed to avoid repeated allocations
            if (outputData_.size() != byteCount) {
                outputData_.resize(byteCount);
            }
            std::memcpy(outputData_.data(), outputPtr, byteCount);
        } else {
            // UINT8 output - avoid reallocation if size matches
            const uint8_t* outputPtr = outputTensorOv.data<const uint8_t>();
            size_t elementCount = outputTensorOv.get_size();
            
            if (outputData_.size() != elementCount) {
                outputData_.resize(elementCount);
            }
            std::memcpy(outputData_.data(), outputPtr, elementCount);
        }

        return outputData_;
        
    } catch (const std::exception& e) {
        throw std::runtime_error("Inference failed: " + std::string(e.what()));
    }
}

cv::Size OpenVINOBackend::GetInputSize() const {
    if (inputShape_.size() < 4) return cv::Size(640, 640);
    
    // Assume NCHW format: [batch, channels, height, width]
    int width = static_cast<int>(inputShape_[3]);
    int height = static_cast<int>(inputShape_[2]);
    
    return cv::Size(width, height);
}

std::vector<int64_t> OpenVINOBackend::GetInputShape() const {
    return inputShape_;
}

std::vector<int64_t> OpenVINOBackend::GetOutputShape() const {
    return outputShape_;
}

void OpenVINOBackend::ConfigureCompiledModel(const DetectionConfig& config) {
    ConfigureThreadLocalCore(core_);
}

void OpenVINOBackend::ConfigureThreadLocalCore(ov::Core& core) {
    // High-performance settings matching benchmark_app optimal configuration
    core.set_property("CPU", ov::hint::performance_mode(ov::hint::PerformanceMode::LATENCY));
    core.set_property("CPU", ov::streams::num(1));  // Single stream for latency optimization

    // Let OpenVINO automatically determine optimal thread count based on physical cores
    // OpenVINO is smart enough to detect hyperthreading and use physical cores only
    // when hyperthreading is disabled in ov::hint::enable_hyper_threading(false)
    core.set_property("CPU", ov::inference_num_threads(0));  // 0 = auto-detect optimal threads

    // Enable performance optimizations
    core.set_property("CPU", ov::hint::enable_hyper_threading(false));  // Match benchmark: ENABLE_HYPER_THREADING: False
    core.set_property("CPU", ov::hint::enable_cpu_pinning(true));  // Enable CPU pinning for better cache locality
    core.set_property("CPU", ov::hint::enable_cpu_reservation(false));  // Match benchmark: ENABLE_CPU_RESERVATION: False

    // Performance-focused execution mode
    core.set_property("CPU", ov::hint::execution_mode(ov::hint::ExecutionMode::PERFORMANCE));  // Match benchmark: EXECUTION_MODE_HINT: ExecutionMode.PERFORMANCE
    core.set_property("CPU", ov::enable_profiling(false));  // Disable profiling for max performance

    // Set scheduling core type to PCORE_ONLY for maximum performance (prefer P-cores over E-cores)
    core.set_property("CPU", ov::hint::scheduling_core_type(ov::hint::SchedulingCoreType::PCORE_ONLY));

    // Additional CPU-specific optimizations
    core.set_property("CPU", ov::hint::inference_precision(ov::element::f32));  // Ensure FP32 precision

    // NEW: Enable model caching for faster subsequent loads (helps after first run)
    // Note: Cache is disabled above for benchmarking, but enabling it speeds up initialization
    // core.set_property("CPU", ov::cache_dir("./openvino_cache"));  // Enable if you want faster startup after first run

    // NEW: Optimize memory allocation - use arena allocator for better performance
    core.set_property("CPU", ov::enable_mmap(true));  // Memory-map model weights (reduces memory footprint, can improve perf)

    // Disable cache for consistent performance measurement (override if you want caching)
    core.set_property("CPU", ov::cache_dir(""));

    // Additional performance optimizations
    core.set_property("CPU", ov::hint::num_requests(1));  // Match benchmark: PERFORMANCE_HINT_NUM_REQUESTS: 1

    // NEW: Optimize dynamic shapes (if model has dynamic shapes)
    // core.set_property("CPU", ov::hint::allow_auto_batching(false));  // Disable auto-batching for latency

    // NEW: Model priority (if running multiple models)
    // core.set_property("CPU", ov::hint::model_priority(ov::hint::Priority::HIGH));  // HIGH, MEDIUM, LOW
}


} // namespace ObjectDetection