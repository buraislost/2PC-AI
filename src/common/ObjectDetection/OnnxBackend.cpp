#include "OnnxBackend.h"
#include "CpuFeatures.h"
#include <algorithm>
#if __has_include(<dml_provider_factory.h>)
#include <dml_provider_factory.h>
#define HAS_DML 1
#endif
#include <filesystem>
#include <numeric>
#include <stdexcept>

// SIMD intrinsics for ultra-fast conversions
#ifdef _MSC_VER
    #include <intrin.h>
#else
    #include <immintrin.h>
#endif

namespace ObjectDetection {

OnnxBackend::OnnxBackend(spdlog::logger* logger, SimdDetection::SimdLevel simdLevel)
    : initialized_(false), tensorsInitialized_(false), inputElementCount_(0), outputElementCount_(0),
      inputByteSize_(0), outputByteSize_(0), logger_(logger), simdLevel_(simdLevel) {
    try {
        env_ = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "ObjectDetection");
        sessionOptions_ = std::make_unique<Ort::SessionOptions>();
        memoryInfo_ = std::make_unique<Ort::MemoryInfo>(
            Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault)
        );
        // Initialize GPU memory info for DirectML
        gpuMemoryInfo_ = std::make_unique<Ort::MemoryInfo>("DML", OrtAllocatorType::OrtDeviceAllocator, 0, OrtMemType::OrtMemTypeDefault);
    } catch (const std::exception& e) {
        if (logger_) logger_->error("OnnxBackend constructor failed: {}", e.what());
        throw;
    }
}

OnnxBackend::~OnnxBackend() {
    Destroy();
}

void OnnxBackend::Destroy() {
    if (!initialized_) {
        return; // Already destroyed or never initialized
    }

    if (logger_) {
        logger_->info("OnnxBackend: Destroying resources");
    }

    // Reset ONNX Runtime objects
    ioBinding_.reset();
    session_.reset();
    sessionOptions_.reset();
    gpuMemoryInfo_.reset();
    memoryInfo_.reset();
    env_.reset();

    // Clear buffers
    gpuInputTensors_.clear();
    gpuOutputTensors_.clear();
    inputTensors_.clear();
    outputTensors_.clear();
    outputData_.clear();
    floatInputBuffer_.clear();
    fp16InputBuffer_.clear();
    floatOutputBuffer_.clear();
    fp16OutputBuffer_.clear();

    // Clear metadata
    inputShape_.clear();
    outputShape_.clear();
    inputNames_.clear();
    outputNames_.clear();
    inputNamePtrs_.clear();
    outputNamePtrs_.clear();

    // Reset state
    initialized_ = false;
    tensorsInitialized_ = false;
    inputElementCount_ = 0;
    outputElementCount_ = 0;
    inputByteSize_ = 0;
    outputByteSize_ = 0;

    if (logger_) {
        logger_->info("OnnxBackend: Resources destroyed successfully");
    }
}

bool OnnxBackend::Initialize(const std::vector<uint8_t>& modelData, const DetectionConfig& config, const std::vector<uint8_t>& weightsData) {
    try {
        if (modelData.empty()) {
            throw std::runtime_error("Model data is empty");
        }
        
        config_ = config;
        
        // Configure session options based on config
        ConfigureSessionOptions(config);
        
        // Create session from memory buffer
        session_ = std::make_unique<Ort::Session>(*env_, modelData.data(), modelData.size(), *sessionOptions_);
        
        // Get input/output metadata
        Ort::AllocatorWithDefaultOptions allocator;
        
        // Get input/output information
        size_t num_input_nodes = session_->GetInputCount();
        size_t num_output_nodes = session_->GetOutputCount();
        
        inputNames_.clear();
        inputNamePtrs_.clear();
        outputNames_.clear();
        outputNamePtrs_.clear();
        
        // Get input details
        for (size_t i = 0; i < num_input_nodes; i++) {
            auto input_name = session_->GetInputNameAllocated(i, allocator);
            char* name_ptr = input_name.release();
            inputNames_.push_back(name_ptr);
        }
        
        // Store pointers after all names are collected
        for (const auto& name : inputNames_) {
            inputNamePtrs_.push_back(name.c_str());
        }
        
        // Get input shape from first input
        if (num_input_nodes > 0) {
            Ort::TypeInfo input_type_info = session_->GetInputTypeInfo(0);
            auto input_tensor_info = input_type_info.GetTensorTypeAndShapeInfo();
            inputShape_ = input_tensor_info.GetShape();
            inputType_ = input_tensor_info.GetElementType();
        }
        
        // Get output details
        for (size_t i = 0; i < num_output_nodes; i++) {
            auto output_name = session_->GetOutputNameAllocated(i, allocator);
            char* name_ptr = output_name.release();
            outputNames_.push_back(name_ptr);
        }
        
        // Store pointers after all names are collected
        for (const auto& name : outputNames_) {
            outputNamePtrs_.push_back(name.c_str());
        }
        
        // Get output shape from first output
        if (num_output_nodes > 0) {
            Ort::TypeInfo output_type_info = session_->GetOutputTypeInfo(0);
            auto output_tensor_info = output_type_info.GetTensorTypeAndShapeInfo();
            outputShape_ = output_tensor_info.GetShape();
            outputType_ = output_tensor_info.GetElementType();
        }
        
        // Calculate buffer sizes once
        PreAllocateBuffers();
        
        // Initialize reusable tensors
        InitializeTensors();
        
        // Create IO binding and set up PERSISTENT bindings (reused for all RunInference calls)
        // With DML graph capture, persistent bindings allow direct command list replay
        ioBinding_ = std::make_unique<Ort::IoBinding>(*session_);
        ioBinding_->BindInput(inputNamePtrs_[0], inputTensors_[0]);
        ioBinding_->BindOutput(outputNamePtrs_[0], outputTensors_[0]);

        // DirectML warm-up: pre-compile GPU kernels and capture execution graph
        // First inference is ALWAYS slow due to shader compilation
        if (config.deviceMode == DeviceMode::GPU || config.deviceMode == DeviceMode::AUTO) {
            try {
                if (logger_) {
                    logger_->info("DirectML: Running warm-up inference to compile GPU kernels...");
                }

                // Warm-up uses the persistent bindings (captures the graph with these exact bindings)
                session_->Run(runOptions_, *ioBinding_);
                // DO NOT clear bindings - they persist for RunInference

                if (logger_) {
                    logger_->info("DirectML: Warm-up complete. Graph captured with persistent bindings.");
                }
            } catch (const std::exception& e) {
                if (logger_) {
                    logger_->warn("DirectML warm-up failed (non-critical): {}", e.what());
                }
            }
        }

        initialized_ = true;
        return true;
        
    } catch (const std::exception& e) {
        if (logger_) logger_->error("OnnxBackend::Initialize failed: {}", e.what());
        initialized_ = false;
        return false;
    }
}

std::vector<uint8_t> OnnxBackend::ProcessFrameDirectGPU(const cv::UMat& frame, bool isRGB) {
    if (!initialized_ || !tensorsInitialized_) {
        throw std::runtime_error("Backend not properly initialized");
    }
    
    try {
        // Convert UMat to proper CHW format entirely on GPU
        cv::UMat floatFrame;
        frame.convertTo(floatFrame, CV_32F, 1.0f / 255.0f);
        
        // Convert HWC to CHW on GPU
        std::vector<cv::UMat> channels;
        cv::split(floatFrame, channels);
        
        // Stack channels in CHW format on GPU
        cv::UMat chwFrame;
        cv::vconcat(channels, chwFrame);
        
        // Download from GPU to CPU only once for tensor creation
        cv::Mat cpuData;
        chwFrame.copyTo(cpuData);
        
        // Create input tensor with the CPU data (DirectML will upload to GPU)
        Ort::Value inputTensor = Ort::Value::CreateTensor<float>(
            *memoryInfo_, reinterpret_cast<float*>(cpuData.data), inputElementCount_,
            inputShape_.data(), inputShape_.size());
        
        // Use IO binding for optimal GPU performance
        ioBinding_->ClearBoundInputs();
        ioBinding_->ClearBoundOutputs();
        
        // Bind input tensor
        ioBinding_->BindInput(inputNamePtrs_[0], inputTensor);
        
        // Bind output to device for GPU allocation
        ioBinding_->BindOutput(outputNamePtrs_[0], *gpuMemoryInfo_);
        
        // Run inference with IO binding
        session_->Run(Ort::RunOptions{nullptr}, *ioBinding_);
        
        // Get GPU output tensor
        auto outputs = ioBinding_->GetOutputValues();
        const auto& outputTensor = outputs[0];
        auto outputData = outputTensor.GetTensorData<float>();
        
        // Copy result to output buffer
        outputData_.resize(outputByteSize_);
        std::memcpy(outputData_.data(), outputData, outputByteSize_);
        
        return outputData_;
        
    } catch (const std::exception& e) {
        if (logger_) logger_->error("ProcessFrameDirectGPU failed: {}", e.what());
        throw std::runtime_error("GPU inference failed: " + std::string(e.what()));
    }
}

const std::vector<uint8_t>& OnnxBackend::RunInference(const std::vector<uint8_t>& inputTensor) {
    if (!initialized_ || !tensorsInitialized_) {
        throw std::runtime_error("Backend not properly initialized");
    }

    try {
        // Fast data conversion without allocations
        if (inputType_ == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            ConvertUInt8ToFloat(inputTensor.data(), floatInputBuffer_.data(), inputElementCount_);
        }
        else if (inputType_ == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
            ConvertUInt8ToFloat16(inputTensor.data(), fp16InputBuffer_.data(), inputElementCount_);
        }
        else {
            // UINT8 input - must rebind since tensor data pointer changes
            inputTensors_[0] = Ort::Value::CreateTensor<uint8_t>(
                *memoryInfo_, const_cast<uint8_t*>(inputTensor.data()), inputTensor.size(),
                inputShape_.data(), inputShape_.size());
            ioBinding_->BindInput(inputNamePtrs_[0], inputTensors_[0]);
        }

        // IO bindings are persistent from Initialize - no rebinding needed
        // For DML with graph capture, this allows direct command list replay
        session_->Run(runOptions_, *ioBinding_);

        // Output tensor writes directly to outputData_ - no copy needed
        return outputData_;

    } catch (const std::exception& e) {
        if (logger_) logger_->error("RunInference failed: {}", e.what());
        throw std::runtime_error("Inference failed: " + std::string(e.what()));
    }
}

cv::Size OnnxBackend::GetInputSize() const {
    if (inputShape_.size() < 4) return cv::Size(256, 256);
    
    // Assume NCHW format: [batch, channels, height, width]
    int width = static_cast<int>(inputShape_[3]);
    int height = static_cast<int>(inputShape_[2]);
    
    return cv::Size(width, height);
}

std::vector<int64_t> OnnxBackend::GetInputShape() const {
    return inputShape_;
}

std::vector<int64_t> OnnxBackend::GetOutputShape() const {
    return outputShape_;
}

void OnnxBackend::ConfigureSessionOptions(const DetectionConfig& config) {
    // ULTRA-AGGRESSIVE DirectML optimization for maximum performance

    // Set optimization level to EXTENDED (most aggressive)
    sessionOptions_->SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_EXTENDED);

    // PARALLEL execution for multi-op concurrency (faster than SEQUENTIAL)
    sessionOptions_->SetExecutionMode(ExecutionMode::ORT_PARALLEL);

    // Enable memory pattern matching for faster allocation
    sessionOptions_->EnableMemPattern();
    sessionOptions_->EnableCpuMemArena();

    // Disable profiling overhead (profiling adds latency)
    sessionOptions_->DisableProfiling();

    // Core optimization flags
    sessionOptions_->AddConfigEntry("session.enable_quant_qdq", "1");
    sessionOptions_->AddConfigEntry("session.enable_mem_reuse", "1");
    sessionOptions_->AddConfigEntry("session.use_env_allocators", "1");

    // Set thread count for CPU operations (used for pre/post processing)
    sessionOptions_->SetIntraOpNumThreads(1);
    sessionOptions_->SetInterOpNumThreads(1);

    // Configure providers based on device mode
    try {
        switch (config.deviceMode) {
            case DeviceMode::CPU:
                // CPU provider - standard configuration
                break;

            case DeviceMode::AUTO:
            case DeviceMode::GPU:
                // DirectML provider with ULTRA-FAST settings
                try {
                    // Enable DirectML on default adapter (GPU 0)
#ifdef HAS_DML
                    Ort::ThrowOnError(OrtSessionOptionsAppendExecutionProvider_DML(*sessionOptions_, 0));
#else
                    throw std::runtime_error("DirectML not available (dml_provider_factory.h missing)");
#endif

                    // CRITICAL: DirectML-specific performance optimizations
                    // Graph capture: Pre-compile and cache GPU command lists (HUGE speedup!)
                    sessionOptions_->AddConfigEntry("ep.dml.enable_graph_capture", "1");

                    // Disable metacommands for better compatibility and sometimes better perf
                    sessionOptions_->AddConfigEntry("ep.dml.disable_metacommands", "0");

                    // Enable memory growth to avoid fragmentation
                    sessionOptions_->AddConfigEntry("ep.dml.enable_dynamic_graph_fusion", "1");

                    // Aggressive memory optimization
                    sessionOptions_->AddConfigEntry("session.disable_prepacking", "0");

                    if (logger_) {
                        logger_->info("DirectML provider configured with graph capture enabled (GPU 0)");
                    }
                } catch (const std::exception& e) {
                    if (logger_) {
                        logger_->warn("DirectML provider failed: {}. Falling back to CPU.", e.what());
                    }
                    // DirectML not available, will use CPU
                }
                break;
        }
    } catch (...) {
        // Provider configuration failed, continue with default CPU
        if (logger_) {
            logger_->warn("Provider configuration failed, using CPU fallback");
        }
    }
}

void OnnxBackend::PreAllocateBuffers() {
    // Calculate input element count
    inputElementCount_ = 1;
    for (auto dim : inputShape_) {
        if (dim > 0) {
            inputElementCount_ *= dim;
        } else if (dim == -1) {
            inputElementCount_ *= 1; // Assume batch size of 1 for dynamic dimensions
        }
    }
    
    // Calculate output element count
    outputElementCount_ = 1;
    for (auto dim : outputShape_) {
        if (dim > 0) {
            outputElementCount_ *= dim;
        } else if (dim == -1) {
            outputElementCount_ *= 1; // Assume batch size of 1 for dynamic dimensions
        }
    }
    
    // Pre-allocate all buffers based on data types
    if (inputType_ == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        floatInputBuffer_.resize(inputElementCount_);
    } else if (inputType_ == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
        fp16InputBuffer_.resize(inputElementCount_);
    }
    
    if (outputType_ == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        floatOutputBuffer_.resize(outputElementCount_);
        outputByteSize_ = outputElementCount_ * sizeof(float);
        outputData_.resize(outputByteSize_);
    } else if (outputType_ == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
        fp16OutputBuffer_.resize(outputElementCount_);
        outputByteSize_ = outputElementCount_ * sizeof(Ort::Float16_t);
        outputData_.resize(outputByteSize_);
    } else {
        outputData_.resize(outputElementCount_);
    }
}

void OnnxBackend::InitializeTensors() {
    inputTensors_.clear();
    outputTensors_.clear();
    
    // Reserve space to avoid reallocations
    inputTensors_.reserve(1);
    outputTensors_.reserve(1);
    
    // Create input tensors based on data type
    if (inputType_ == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        inputTensors_.emplace_back(Ort::Value::CreateTensor<float>(
            *memoryInfo_, floatInputBuffer_.data(), floatInputBuffer_.size(),
            inputShape_.data(), inputShape_.size()));
    } else if (inputType_ == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
        inputTensors_.emplace_back(Ort::Value::CreateTensor<Ort::Float16_t>(
            *memoryInfo_, fp16InputBuffer_.data(), fp16InputBuffer_.size(),
            inputShape_.data(), inputShape_.size()));
    } else {
        // For UINT8 input, we'll create tensor dynamically in RunInference
        // to point to the actual input data buffer
        inputTensors_.resize(1);
    }
    
    // Create output tensors - write directly to outputData_ to skip copies
    if (outputType_ == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        outputTensors_.emplace_back(Ort::Value::CreateTensor<float>(
            *memoryInfo_, reinterpret_cast<float*>(outputData_.data()), outputElementCount_,
            outputShape_.data(), outputShape_.size()));
    } else if (outputType_ == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
        outputTensors_.emplace_back(Ort::Value::CreateTensor<Ort::Float16_t>(
            *memoryInfo_, reinterpret_cast<Ort::Float16_t*>(outputData_.data()), outputElementCount_,
            outputShape_.data(), outputShape_.size()));
    } else {
        outputTensors_.emplace_back(Ort::Value::CreateTensor<uint8_t>(
            *memoryInfo_, outputData_.data(), outputData_.size(),
            outputShape_.data(), outputShape_.size()));
    }
    
    tensorsInitialized_ = true;
}

inline void OnnxBackend::ConvertUInt8ToFloat(const uint8_t* src, float* dst, size_t count) const {
    // ULTRA-FAST SIMD conversion: uint8 → float32 with normalization
    constexpr float scale = 1.0f / 255.0f;
    size_t i = 0;

    if (simdLevel_ >= SimdDetection::SimdLevel::AVX512) {
        // AVX-512: Process 16 elements at once (16x faster!)
        const __m512 scale_vec = _mm512_set1_ps(scale);
        const size_t avx512_end = (count / 16) * 16;

        for (; i < avx512_end; i += 16) {
            // Load 16 uint8 values into lower 128 bits of zmm register
            __m128i u8_values = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));

            // Zero-extend uint8 → int32 (16 elements)
            __m512i i32_values = _mm512_cvtepu8_epi32(u8_values);

            // Convert int32 → float32
            __m512 f32_values = _mm512_cvtepi32_ps(i32_values);

            // Multiply by scale (normalize to [0, 1])
            __m512 normalized = _mm512_mul_ps(f32_values, scale_vec);

            // Store result
            _mm512_storeu_ps(dst + i, normalized);
        }
    } else if (simdLevel_ >= SimdDetection::SimdLevel::AVX2) {
        // AVX2: Process 8 elements at once (8x faster!)
        const __m256 scale_vec = _mm256_set1_ps(scale);
        const size_t avx2_end = (count / 8) * 8;

        for (; i < avx2_end; i += 8) {
            // Load 8 uint8 values into lower 64 bits of xmm register
            __m128i u8_values = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src + i));

            // Zero-extend uint8 → int32 (8 elements)
            __m256i i32_values = _mm256_cvtepu8_epi32(u8_values);

            // Convert int32 → float32
            __m256 f32_values = _mm256_cvtepi32_ps(i32_values);

            // Multiply by scale (normalize to [0, 1])
            __m256 normalized = _mm256_mul_ps(f32_values, scale_vec);

            // Store result
            _mm256_storeu_ps(dst + i, normalized);
        }
    } else if (simdLevel_ >= SimdDetection::SimdLevel::SSE41) {
        // SSE4.1: Process 4 elements at once (4x faster!)
        const __m128 scale_vec = _mm_set1_ps(scale);
        const size_t sse_end = (count / 4) * 4;

        for (; i < sse_end; i += 4) {
            // Load 4 uint8 values into lower 32 bits of xmm register
            __m128i u8_values = _mm_cvtsi32_si128(*reinterpret_cast<const int32_t*>(src + i));

            // Zero-extend uint8 → int32 (4 elements)
            __m128i i32_values = _mm_cvtepu8_epi32(u8_values);

            // Convert int32 → float32
            __m128 f32_values = _mm_cvtepi32_ps(i32_values);

            // Multiply by scale (normalize to [0, 1])
            __m128 normalized = _mm_mul_ps(f32_values, scale_vec);

            // Store result
            _mm_storeu_ps(dst + i, normalized);
        }
    }

    // Scalar fallback for remaining elements
    for (; i < count; ++i) {
        dst[i] = static_cast<float>(src[i]) * scale;
    }
}

inline void OnnxBackend::ConvertUInt8ToFloat16(const uint8_t* src, Ort::Float16_t* dst, size_t count) const {
    // ULTRA-FAST SIMD conversion: uint8 → float16 with normalization
    constexpr float scale = 1.0f / 255.0f;
    size_t i = 0;

    // F16C requires compile-time support, so we use hybrid compile-time + runtime checks
#if defined(__F16C__)
    if (simdLevel_ >= SimdDetection::SimdLevel::AVX2) {
        // AVX2 + F16C: Process 8 elements at once (8x faster!)
        const __m256 scale_vec = _mm256_set1_ps(scale);
        const size_t avx2_end = (count / 8) * 8;

        for (; i < avx2_end; i += 8) {
            // Load 8 uint8 values into lower 64 bits
            __m128i u8_values = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src + i));

            // Zero-extend uint8 → int32 (8 elements)
            __m256i i32_values = _mm256_cvtepu8_epi32(u8_values);

            // Convert int32 → float32
            __m256 f32_values = _mm256_cvtepi32_ps(i32_values);

            // Multiply by scale (normalize to [0, 1])
            __m256 normalized = _mm256_mul_ps(f32_values, scale_vec);

            // Convert float32 → float16 using F16C (8 FP32 → 8 FP16)
            __m128i fp16_values = _mm256_cvtps_ph(normalized, _MM_FROUND_TO_NEAREST_INT);

            // Store result (store as raw uint16_t, Ort::Float16_t is compatible)
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), fp16_values);
        }
    } else if (simdLevel_ >= SimdDetection::SimdLevel::SSE41) {
        // SSE4.1 + F16C: Process 4 elements at once (4x faster!)
        const __m128 scale_vec = _mm_set1_ps(scale);
        const size_t sse_end = (count / 4) * 4;

        for (; i < sse_end; i += 4) {
            // Load 4 uint8 values into lower 32 bits
            __m128i u8_values = _mm_cvtsi32_si128(*reinterpret_cast<const int32_t*>(src + i));

            // Zero-extend uint8 → int32 (4 elements)
            __m128i i32_values = _mm_cvtepu8_epi32(u8_values);

            // Convert int32 → float32
            __m128 f32_values = _mm_cvtepi32_ps(i32_values);

            // Multiply by scale (normalize to [0, 1])
            __m128 normalized = _mm_mul_ps(f32_values, scale_vec);

            // Convert float32 → float16 using F16C (4 FP32 → 4 FP16)
            __m128i fp16_values = _mm_cvtps_ph(normalized, _MM_FROUND_TO_NEAREST_INT);

            // Store result (64 bits = 4 FP16 values)
            _mm_storel_epi64(reinterpret_cast<__m128i*>(dst + i), fp16_values);
        }
    }
#endif

    // Scalar fallback for remaining elements
    for (; i < count; ++i) {
        dst[i] = Ort::Float16_t(static_cast<float>(src[i]) * scale);
    }
}

} // namespace ObjectDetection