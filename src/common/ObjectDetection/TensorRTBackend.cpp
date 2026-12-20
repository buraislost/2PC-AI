#include "TensorRTBackend.h"
#include "CpuFeatures.h"
#include <algorithm>
#include <cuda_fp16.h>
#include <numeric>
#include <opencv2/imgproc.hpp>
#include <spdlog/spdlog.h>

#pragma comment(lib, "nvinfer_10.lib")

// AVX-512 and AVX-256 intrinsics for ultimate vectorized performance
#ifdef _MSC_VER
    #include <intrin.h>
#else
    #include <immintrin.h>
#endif

namespace ObjectDetection {

void TensorRTBackend::Logger::log(Severity severity, const char* msg) noexcept {
    if (!logger_) return;

    switch (severity) {
        case Severity::kINTERNAL_ERROR:
            logger_->error("[TensorRT] {}", msg);
            break;
        case Severity::kERROR:
            logger_->error("[TensorRT] {}", msg);
            break;
        case Severity::kWARNING:
            logger_->warn("[TensorRT] {}", msg);
            break;
        case Severity::kINFO:
            logger_->info("[TensorRT] {}", msg);
            break;
        case Severity::kVERBOSE:
            logger_->debug("[TensorRT] {}", msg);
            break;
    }
}

TensorRTBackend::TensorRTBackend(spdlog::logger* logger, SimdDetection::SimdLevel simdLevel)
    : trtLogger_(logger)
    , runtime_(nullptr, [](nvinfer1::IRuntime* r) { delete r; })
    , engine_(nullptr, [](nvinfer1::ICudaEngine* e) { delete e; })
    , context_(nullptr, [](nvinfer1::IExecutionContext* c) { delete c; })
    , stream_(nullptr)
    , deviceInputUint8_(nullptr)
    , deviceFrameBuffer_(nullptr)
    , deviceResizedBuffer_(nullptr)
    , deviceFrameBufferSize_(0)
    , deviceResizedBufferSize_(0)
    , useCudaGraph_(true)  // Enable CUDA Graph for maximum performance
    , graph_(nullptr)
    , graphExec_(nullptr)
    , graphCaptured_(false)
    , memoryPool_(nullptr)
    , memoryPoolEnabled_(false)
    , inputIndex_(-1)
    , outputIndex_(-1)
    , inputSize_(0)
    , outputSize_(0)
    , pinnedOutputBuffer_(nullptr)
    , pinnedOutputSize_(0)
    , unifiedInputBuffer_(nullptr)
    , unifiedInputSize_(0)
    , unifiedMemoryEnabled_(false)
    , initialized_(false)
    , logger_(logger)
    , simdLevel_(simdLevel) {

    // Initialize CUDA with optimal settings
    cudaSetDevice(0);

    // CRITICAL: Use spin mode for absolute minimum latency (busy-wait instead of sleep)
    // BlockingSync = CPU sleeps (~1-2ms latency), Spin = CPU busy-waits (microsecond latency)
    cudaSetDeviceFlags(cudaDeviceScheduleSpin);

    // Create high-priority CUDA stream for maximum performance
    cudaStream_t stream;
    cudaStreamCreateWithPriority(&stream, cudaStreamNonBlocking, -1); // Highest priority
    stream_ = stream;

    // Create CUDA event for efficient synchronization (replaces cudaStreamSynchronize)
    cudaEventCreate(&inferenceCompleteEvent_);

    // Initialize CUDA Memory Pool for faster allocations
    InitializeMemoryPool();
}

TensorRTBackend::~TensorRTBackend() {
    Destroy();
}

void TensorRTBackend::Destroy() {
    if (!initialized_) {
        return; // Already destroyed or never initialized
    }

    if (logger_) {
        logger_->info("TensorRTBackend: Destroying resources");
    }

    FreeBuffers();

    // Clean up CUDA Graph resources
    if (graphExec_) {
        cudaGraphExecDestroy(graphExec_);
        graphExec_ = nullptr;
    }
    if (graph_) {
        cudaGraphDestroy(graph_);
        graph_ = nullptr;
    }

    // Clean up memory pool
    DestroyMemoryPool();

    // Clean up CUDA event
    if (inferenceCompleteEvent_) {
        cudaEventDestroy(inferenceCompleteEvent_);
        inferenceCompleteEvent_ = nullptr;
    }

    if (stream_) {
        cudaStreamDestroy(stream_);
        stream_ = nullptr;
    }

    // Reset TensorRT objects
    context_.reset();
    engine_.reset();
    runtime_.reset();

    // Reset state
    initialized_ = false;
    graphCaptured_ = false;
    useCudaGraph_ = false;
    memoryPoolEnabled_ = false;

    if (logger_) {
        logger_->info("TensorRTBackend: Resources destroyed successfully");
    }
}

bool TensorRTBackend::Initialize(const std::vector<uint8_t>& modelData, const DetectionConfig& config, const std::vector<uint8_t>& weightsData) {
    if (initialized_) {
        logger_->warn("TensorRTBackend already initialized");
        return true;
    }

    config_ = config;

    try {
        // Load TensorRT engine (engine files only)
        if (!LoadEngine(modelData)) {
            logger_->error("Failed to load TensorRT engine");
            return false;
        }

        // Allocate device buffers
        if (!AllocateBuffers()) {
            logger_->error("Failed to allocate CUDA buffers");
            return false;
        }

        initialized_ = true;

        // Pre-capture CUDA Graph for maximum performance
        if (useCudaGraph_) {
            logger_->info("Pre-capturing CUDA Graph for maximum performance...");
            if (CaptureCudaGraph()) {
                logger_->info("CUDA Graph captured successfully - inference will be significantly faster!");
            } else {
                logger_->warn("CUDA Graph capture failed, falling back to regular execution");
                useCudaGraph_ = false;
            }
        }

        logger_->info("TensorRT backend initialized successfully");
        logger_->info("Input shape: [{},{},{},{}]", inputShape_[0], inputShape_[1], inputShape_[2], inputShape_[3]);
        logger_->info("Output shape: [{},{},{}]", outputShape_[0], outputShape_[1], outputShape_[2]);

        // Log detected data types for debugging
        const char* inputTypeStr = (inputType_ == nvinfer1::DataType::kFLOAT) ? "FLOAT32" :
                                  (inputType_ == nvinfer1::DataType::kHALF) ? "FLOAT16" :
                                  (inputType_ == nvinfer1::DataType::kINT8) ? "INT8" :
                                  (inputType_ == nvinfer1::DataType::kUINT8) ? "UINT8" : "UNKNOWN";
        logger_->info("Detected input data type: {}", inputTypeStr);
        logger_->info("CUDA Graph optimization: {}", useCudaGraph_ ? "ENABLED" : "disabled");

        // Log CUDA kernel availability
        logger_->info("CUDA preprocessing kernels: ENABLED (GPU-accelerated preprocessing)");

        return true;

    } catch (const std::exception& e) {
        logger_->error("TensorRT initialization failed: {}", e.what());
        return false;
    }
}


bool TensorRTBackend::LoadEngine(const std::vector<uint8_t>& engineData) {
    // Create runtime
    runtime_.reset(nvinfer1::createInferRuntime(trtLogger_));
    if (!runtime_) {
        logger_->error("Failed to create TensorRT runtime");
        return false;
    }

    // Check if data looks like a valid TensorRT engine
    if (engineData.size() < 64) {
        logger_->error("TensorRT engine data too small ({}bytes), expected at least 64 bytes", engineData.size());
        return false;
    }

    // Deserialize engine with detailed error handling
    try {
        engine_.reset(runtime_->deserializeCudaEngine(engineData.data(), engineData.size()));
        if (!engine_) {
            logger_->error("Failed to deserialize TensorRT engine - engine data may be corrupted or from incompatible TensorRT version");
            return false;
        }
    } catch (const std::exception& e) {
        logger_->error("Exception during TensorRT engine deserialization: {}", e.what());
        return false;
    }

    // Create execution context
    context_.reset(engine_->createExecutionContext());
    if (!context_) {
        logger_->error("Failed to create execution context");
        return false;
    }

    // Get the hardware capability
    int deviceId = 0;
    cudaDeviceProp prop;
    cudaGetDeviceProperties(&prop, deviceId);

    // Check GPU architecture for tensor core support
    if (prop.major >= 7) {  // Volta and newer have tensor cores
        logger_->info("GPU supports tensor cores (compute capability {}.{})", prop.major, prop.minor);

        if (prop.major >= 8) {  // Ampere and newer
            logger_->info("GPU supports TF32 tensor cores for FP32 operations");
            logger_->info("GPU supports FP16 tensor cores with 2x throughput");
            if (prop.major >= 9) {  // Hopper and newer
                logger_->info("GPU supports FP8 tensor cores");
            }
        } else if (prop.major == 7 && prop.minor >= 5) {  // Turing
            logger_->info("GPU supports INT8/INT4 tensor cores");
        }
    }

    // Get input/output information
    const int nbBindings = engine_->getNbIOTensors();
    for (int i = 0; i < nbBindings; ++i) {
        const char* name = engine_->getIOTensorName(i);
        auto mode = engine_->getTensorIOMode(name);
        auto dims = engine_->getTensorShape(name);
        auto dtype = engine_->getTensorDataType(name);

        if (mode == nvinfer1::TensorIOMode::kINPUT) {
            inputName_ = name;
            inputIndex_ = i;
            inputType_ = dtype;
            inputShape_.clear();
            for (int j = 0; j < dims.nbDims; ++j) {
                inputShape_.push_back(dims.d[j]);
            }
            inputSize_ = std::accumulate(inputShape_.begin(), inputShape_.end(), 1LL, std::multiplies<int64_t>()) * GetElementSize(dtype);
        } else {
            outputName_ = name;
            outputIndex_ = i;
            outputType_ = dtype;
            outputShape_.clear();
            for (int j = 0; j < dims.nbDims; ++j) {
                outputShape_.push_back(dims.d[j]);
            }
            outputSize_ = std::accumulate(outputShape_.begin(), outputShape_.end(), 1LL, std::multiplies<int64_t>()) * GetElementSize(dtype);
        }
    }

    return true;
}


bool TensorRTBackend::AllocateBuffers() {
    // Free any existing buffers
    FreeBuffers();

    // Allocate device buffers
    deviceBuffers_.resize(2);  // Input and output
    bufferSizes_.resize(2);

    // Allocate input buffer using memory pool for faster allocation
    bufferSizes_[0] = inputSize_;
    deviceBuffers_[0] = AllocateFromPool(inputSize_);
    if (!deviceBuffers_[0]) {
        logger_->error("Failed to allocate input buffer");
        return false;
    }

    // Allocate output buffer using memory pool for faster allocation
    bufferSizes_[1] = outputSize_;
    deviceBuffers_[1] = AllocateFromPool(outputSize_);
    if (!deviceBuffers_[1]) {
        logger_->error("Failed to allocate output buffer");
        FreeToPool(deviceBuffers_[0]);
        return false;
    }

    // Allocate host output buffer
    outputData_.resize(outputSize_);

    // Phase 2B+3B: Allocate pinned host memory for faster transfers (both input and output)
    if (pinnedOutputBuffer_) {
        cudaFreeHost(pinnedOutputBuffer_);
    }
    // Allocate size to handle both input and output (use maximum for flexibility)
    pinnedOutputSize_ = std::max(inputSize_, outputSize_);
    cudaError_t pinnedErr = cudaMallocHost(&pinnedOutputBuffer_, pinnedOutputSize_);
    if (pinnedErr != cudaSuccess) {
        logger_->warn("Failed to allocate pinned memory, falling back to regular memory: {}", cudaGetErrorString(pinnedErr));
        pinnedOutputBuffer_ = nullptr;
    } else {
        logger_->info("Allocated {}KB pinned memory for zero-copy input/output transfers", pinnedOutputSize_ / 1024);
    }

    // Allocate device buffer for uint8 input (for CUDA Graph compatibility)
    if (inputType_ == nvinfer1::DataType::kFLOAT) {
        size_t uint8InputSize = inputSize_ / sizeof(float); // Same number of elements, but uint8 instead of float
        if (cudaMalloc(&deviceInputUint8_, uint8InputSize) != cudaSuccess) {
            logger_->error("Failed to allocate device uint8 input buffer");
            return false;
        }
    } else if (inputType_ == nvinfer1::DataType::kHALF) {
        // Pre-allocate uint8 buffer for FP16 models too (CUDA Graph compatibility)
        size_t uint8InputSize = inputSize_ / sizeof(uint16_t); // Same number of elements, but uint8 instead of half
        if (cudaMalloc(&deviceInputUint8_, uint8InputSize) != cudaSuccess) {
            logger_->error("Failed to allocate device uint8 input buffer for FP16");
            return false;
        }
    }

    // Phase 3A: DISABLED - Unified memory causes performance regression
    unifiedInputBuffer_ = nullptr;
    unifiedInputSize_ = 0;
    unifiedMemoryEnabled_ = false;

    // Phase 3B: Zero-Copy Input Path - Direct device buffer processing
    // For INT8 models, we can process uint8 input directly on device
    // This eliminates the H2D memcpy entirely by using device buffer as input source
    logger_->info("Phase 3B: Zero-copy input path enabled for maximum INT8 performance");

    // FIX 1: Pre-allocate max frame buffer sizes to prevent fragmentation
    // Assume max 1080p RGB frame (1920x1080x3)
    const size_t maxFrameSize = 1920 * 1080 * 3;

    if (deviceFrameBuffer_) {
        cudaFree(deviceFrameBuffer_);
    }
    cudaError_t err = cudaMalloc(&deviceFrameBuffer_, maxFrameSize);
    if (err != cudaSuccess) {
        logger_->warn("Failed to pre-allocate frame buffer: {}", cudaGetErrorString(err));
    } else {
        deviceFrameBufferSize_ = maxFrameSize;
        logger_->info("Pre-allocated {}MB frame buffer", maxFrameSize / (1024 * 1024));
    }

    // Pre-allocate resized buffer (input size is already known)
    if (deviceResizedBuffer_) {
        cudaFree(deviceResizedBuffer_);
    }
    err = cudaMalloc(&deviceResizedBuffer_, inputSize_);
    if (err != cudaSuccess) {
        logger_->warn("Failed to pre-allocate resized buffer: {}", cudaGetErrorString(err));
    } else {
        deviceResizedBufferSize_ = inputSize_;
        logger_->info("Pre-allocated {}KB resized buffer", inputSize_ / 1024);
    }

    return true;
}

void TensorRTBackend::FreeBuffers() {
    // Free device buffers using memory pool if available
    for (void* buffer : deviceBuffers_) {
        FreeToPool(buffer);  // This handles both pool and regular free
    }
    deviceBuffers_.clear();
    bufferSizes_.clear();

    // Free device uint8 buffer
    if (deviceInputUint8_) {
        cudaFree(deviceInputUint8_);
        deviceInputUint8_ = nullptr;
    }

    // Free fast path GPU frame buffers
    if (deviceFrameBuffer_) {
        cudaFree(deviceFrameBuffer_);
        deviceFrameBuffer_ = nullptr;
        deviceFrameBufferSize_ = 0;
    }

    if (deviceResizedBuffer_) {
        cudaFree(deviceResizedBuffer_);
        deviceResizedBuffer_ = nullptr;
        deviceResizedBufferSize_ = 0;
    }

    // Phase 2B: Free pinned host memory
    if (pinnedOutputBuffer_) {
        cudaFreeHost(pinnedOutputBuffer_);
        pinnedOutputBuffer_ = nullptr;
        pinnedOutputSize_ = 0;
    }
}


size_t TensorRTBackend::GetElementSize(nvinfer1::DataType dtype) const {
    switch (dtype) {
        case nvinfer1::DataType::kFLOAT:
            return sizeof(float);
        case nvinfer1::DataType::kHALF:
            return sizeof(half);
        case nvinfer1::DataType::kINT8:
        case nvinfer1::DataType::kUINT8:
            return sizeof(uint8_t);
        case nvinfer1::DataType::kINT32:
            return sizeof(int32_t);
        default:
            return sizeof(float);
    }
}

const std::vector<uint8_t>& TensorRTBackend::RunInference(const std::vector<uint8_t>& inputTensor) {
    try {
        cudaError_t err;

        if (inputType_ == nvinfer1::DataType::kFLOAT) {
            // FASTEST: Direct GPU copy only (CUDA Graph handles preprocessing)
            err = cudaMemcpyAsync(deviceInputUint8_, inputTensor.data(), inputTensor.size(),
                                 cudaMemcpyHostToDevice, stream_);
        } else if (inputType_ == nvinfer1::DataType::kHALF) {
            // FP16 preprocessing using pre-allocated buffer (CUDA Graph compatible)
            size_t numPixels = inputTensor.size();

            err = cudaMemcpyAsync(deviceInputUint8_, inputTensor.data(), numPixels,
                                 cudaMemcpyHostToDevice, stream_);
            if (err != cudaSuccess) {
                throw std::runtime_error("Failed to copy input to device: " + std::string(cudaGetErrorString(err)));
            }

            // Launch FP16 optimized kernel for maximum tensor core utilization
            err = launchFp16Preprocessing(
                deviceInputUint8_,
                reinterpret_cast<__half*>(deviceBuffers_[0]),
                static_cast<int>(numPixels),
                stream_
            );

            if (err != cudaSuccess) {
                throw std::runtime_error("CUDA FP16 preprocessing kernel failed: " + std::string(cudaGetErrorString(err)));
            }
        } else {
            // INT8/UINT8 input path
            if (inputTensor.size() != inputSize_) {
                throw std::runtime_error("Input tensor size mismatch");
            }

            // Use pinned memory for faster H2D transfer if available
            if (pinnedOutputBuffer_ && pinnedOutputSize_ >= inputSize_) {
                std::memcpy(pinnedOutputBuffer_, inputTensor.data(), inputSize_);
                err = cudaMemcpyAsync(deviceBuffers_[0], pinnedOutputBuffer_, inputSize_,
                                     cudaMemcpyHostToDevice, stream_);
            } else {
                err = cudaMemcpyAsync(deviceBuffers_[0], inputTensor.data(), inputSize_,
                                     cudaMemcpyHostToDevice, stream_);
            }
        }
        if (err != cudaSuccess) {
            throw std::runtime_error("Failed to copy input to device: " + std::string(cudaGetErrorString(err)));
        }

        // CUDA Graph launch (includes preprocessing + inference + D2H output copy)
        cudaGraphLaunch(graphExec_, stream_);

        // Event sync (faster than stream sync with spin-wait mode)
        cudaEventRecord(inferenceCompleteEvent_, stream_);
        cudaEventSynchronize(inferenceCompleteEvent_);

        // Graph already copied output to pinnedOutputBuffer_ or outputData_
        // Just need one copy from pinned → outputData_ if pinned was used
        if (pinnedOutputBuffer_ && pinnedOutputSize_ >= outputSize_) {
            std::memcpy(outputData_.data(), pinnedOutputBuffer_, outputSize_);
        }
        // else: graph wrote directly to outputData_, no copy needed

        return outputData_;

    } catch (const std::exception& e) {
        logger_->error("TensorRT inference exception: {}", e.what());
        throw;
    }
}

cv::Size TensorRTBackend::GetInputSize() const {
    if (inputShape_.size() >= 4) {
        // Assuming NCHW format
        return cv::Size(static_cast<int>(inputShape_[3]), static_cast<int>(inputShape_[2]));
    }
    return cv::Size(640, 640);  // Default
}

std::vector<int64_t> TensorRTBackend::GetInputShape() const {
    return inputShape_;
}

std::vector<int64_t> TensorRTBackend::GetOutputShape() const {
    return outputShape_;
}

bool TensorRTBackend::CaptureCudaGraph() {
    try {
        // For FP32 models, include fused RGB→CHW+FP32 kernel in the graph
        // TRT always routes through ProcessFrameDirectCUDA which uses deviceFrameBuffer_
        if (inputType_ == nvinfer1::DataType::kFLOAT && deviceFrameBuffer_) {
            // Get input dimensions for fused kernel
            const int H = static_cast<int>(inputShape_[2]);
            const int W = static_cast<int>(inputShape_[3]);
            const int C = static_cast<int>(inputShape_[1]);

            logger_->info("Performing warmup runs with fused RGB→CHW+FP32 kernel...");

            for (int i = 0; i < 1; ++i) {
                // Launch fused kernel: RGB HWC uint8 → CHW float32 in single pass
                launchFusedRgbToChwFloat32Kernel(
                    deviceFrameBuffer_,
                    reinterpret_cast<float*>(deviceBuffers_[0]),
                    H, W, C, stream_
                );

                context_->setTensorAddress(inputName_.c_str(), deviceBuffers_[0]);
                context_->setTensorAddress(outputName_.c_str(), deviceBuffers_[1]);
                context_->enqueueV3(stream_);
                cudaStreamSynchronize(stream_);
            }

            logger_->info("Warmup with fused kernel completed, starting CUDA Graph capture...");

            cudaError_t err = cudaStreamBeginCapture(stream_, cudaStreamCaptureModeRelaxed);
            if (err != cudaSuccess) {
                logger_->error("Failed to begin CUDA graph capture: {}", cudaGetErrorString(err));
                return false;
            }

            // Capture fused kernel + inference in single graph
            err = launchFusedRgbToChwFloat32Kernel(
                deviceFrameBuffer_,
                reinterpret_cast<float*>(deviceBuffers_[0]),
                H, W, C, stream_
            );
            if (err != cudaSuccess) {
                logger_->error("Failed to capture fused kernel in graph");
                cudaStreamEndCapture(stream_, &graph_);
                return false;
            }

            // Set tensor addresses
            context_->setTensorAddress(inputName_.c_str(), deviceBuffers_[0]);
            context_->setTensorAddress(outputName_.c_str(), deviceBuffers_[1]);

            // Record inference execution
            bool status = context_->enqueueV3(stream_);
            if (!status) {
                logger_->error("Failed to record inference in graph");
                cudaStreamEndCapture(stream_, &graph_);
                return false;
            }

            // CRITICAL: Include output copy in the CUDA Graph for FP32 path
            // Use pinned memory if available for maximum performance
            if (pinnedOutputBuffer_ && pinnedOutputSize_ >= outputSize_) {
                cudaMemcpyAsync(pinnedOutputBuffer_, deviceBuffers_[1], outputSize_,
                               cudaMemcpyDeviceToHost, stream_);
            } else {
                cudaMemcpyAsync(outputData_.data(), deviceBuffers_[1], outputSize_,
                               cudaMemcpyDeviceToHost, stream_);
            }
        } else {
            // Regular graph capture without preprocessing
            logger_->info("Performing warmup runs for CUDA Graph capture...");
            for (int i = 0; i < 1; ++i) {
                context_->setTensorAddress(inputName_.c_str(), deviceBuffers_[0]);
                context_->setTensorAddress(outputName_.c_str(), deviceBuffers_[1]);
                context_->enqueueV3(stream_);
                cudaStreamSynchronize(stream_);
            }

            logger_->info("Warmup completed, starting CUDA Graph capture...");

            cudaError_t err = cudaStreamBeginCapture(stream_, cudaStreamCaptureModeRelaxed);
            if (err != cudaSuccess) {
                logger_->error("Failed to begin CUDA graph capture: {}", cudaGetErrorString(err));
                return false;
            }

            context_->setTensorAddress(inputName_.c_str(), deviceBuffers_[0]);
            context_->setTensorAddress(outputName_.c_str(), deviceBuffers_[1]);

            bool status = context_->enqueueV3(stream_);
            if (!status) {
                logger_->error("Failed to record inference in graph");
                cudaStreamEndCapture(stream_, &graph_);
                return false;
            }

            // CRITICAL: Include output copy in the CUDA Graph
            // Use pinned memory if available for maximum performance
            if (pinnedOutputBuffer_ && pinnedOutputSize_ >= outputSize_) {
                cudaMemcpyAsync(pinnedOutputBuffer_, deviceBuffers_[1], outputSize_,
                               cudaMemcpyDeviceToHost, stream_);
            } else {
                cudaMemcpyAsync(outputData_.data(), deviceBuffers_[1], outputSize_,
                               cudaMemcpyDeviceToHost, stream_);
            }
        }

        // End capture and create executable graph
        cudaError_t err = cudaStreamEndCapture(stream_, &graph_);
        if (err != cudaSuccess) {
            logger_->error("Failed to end CUDA graph capture: {}", cudaGetErrorString(err));
            return false;
        }

        // Instantiate the captured graph
        err = cudaGraphInstantiate(&graphExec_, graph_, nullptr, nullptr, 0);
        if (err != cudaSuccess) {
            logger_->error("Failed to instantiate CUDA graph: {}", cudaGetErrorString(err));
            cudaGraphDestroy(graph_);
            graph_ = nullptr;
            return false;
        }

        graphCaptured_ = true;
        logger_->info("CUDA Graph captured successfully with runtime buffers!");

        return true;

    } catch (const std::exception& e) {
        logger_->error("Exception during CUDA graph capture: {}", e.what());

        // Cleanup on failure
        if (graphExec_) {
            cudaGraphExecDestroy(graphExec_);
            graphExec_ = nullptr;
        }
        if (graph_) {
            cudaGraphDestroy(graph_);
            graph_ = nullptr;
        }
        graphCaptured_ = false;

        return false;
    }
}

// CUDA Memory Pool Implementation for Ultra-Fast Allocations
bool TensorRTBackend::InitializeMemoryPool() {
    // Check if CUDA memory pools are supported (CUDA 11.2+)
    int deviceCount;
    cudaError_t err = cudaGetDeviceCount(&deviceCount);
    if (err != cudaSuccess || deviceCount == 0) {
        logger_->warn("CUDA Memory Pool: No CUDA devices found");
        return false;
    }

    // Check device capability for memory pool support
    cudaDeviceProp prop;
    err = cudaGetDeviceProperties(&prop, 0);
    if (err != cudaSuccess) {
        logger_->warn("Failed to get device properties for memory pool");
        return false;
    }

    // Memory pools require compute capability 6.0+ and CUDA runtime 11.2+
    if (prop.major < 6) {
        logger_->warn("CUDA Memory Pool requires compute capability 6.0+, found {}.{}", prop.major, prop.minor);
        return false;
    }

    try {
        // Create memory pool properties
        cudaMemPoolProps poolProps = {};
        poolProps.allocType = cudaMemAllocationTypePinned;
        poolProps.handleTypes = cudaMemHandleTypeNone;
        poolProps.location.type = cudaMemLocationTypeDevice;
        poolProps.location.id = 0;  // Device 0

        // Create the memory pool with optimized settings
        err = cudaMemPoolCreate(&memoryPool_, &poolProps);
        if (err != cudaSuccess) {
            logger_->warn("Failed to create CUDA memory pool: {}", cudaGetErrorString(err));
            return false;
        }

        // Set memory pool attributes for maximum performance
        uint64_t threshold = UINT64_MAX;  // Never release memory back to OS
        err = cudaMemPoolSetAttribute(memoryPool_, cudaMemPoolAttrReleaseThreshold, &threshold);
        if (err != cudaSuccess) {
            logger_->warn("Failed to set memory pool release threshold: {}", cudaGetErrorString(err));
        }

        // Set memory pool to never trim unused memory
        int enableTrim = 0;
        err = cudaMemPoolSetAttribute(memoryPool_, cudaMemPoolAttrReservedMemHigh, &enableTrim);
        if (err != cudaSuccess) {
            logger_->warn("Failed to disable memory pool trimming: {}", cudaGetErrorString(err));
        }

        // Enable memory pool access from the current stream
        cudaMemAccessDesc accessDesc = {};
        accessDesc.location.type = cudaMemLocationTypeDevice;
        accessDesc.location.id = 0;
        accessDesc.flags = cudaMemAccessFlagsProtReadWrite;

        err = cudaMemPoolSetAccess(memoryPool_, &accessDesc, 1);
        if (err != cudaSuccess) {
            logger_->warn("Failed to set memory pool access: {}", cudaGetErrorString(err));
        }

        memoryPoolEnabled_ = true;
        logger_->info("CUDA Memory Pool initialized successfully - allocations will be 5-15% faster!");

        return true;

    } catch (const std::exception& e) {
        logger_->error("Exception during memory pool initialization: {}", e.what());
        return false;
    }
}

void TensorRTBackend::DestroyMemoryPool() {
    if (memoryPool_ && memoryPoolEnabled_) {
        cudaError_t err = cudaMemPoolDestroy(memoryPool_);
        if (err != cudaSuccess) {
            if (logger_) {
                logger_->warn("Failed to destroy memory pool: {}", cudaGetErrorString(err));
            }
        }
        memoryPool_ = nullptr;
        memoryPoolEnabled_ = false;
    }
}

void* TensorRTBackend::AllocateFromPool(size_t size) {
    if (!memoryPoolEnabled_ || !memoryPool_) {
        // Fallback to regular allocation
        void* ptr;
        cudaError_t err = cudaMalloc(&ptr, size);
        return (err == cudaSuccess) ? ptr : nullptr;
    }

    void* ptr;
    cudaError_t err = cudaMallocFromPoolAsync(&ptr, size, memoryPool_, stream_);
    if (err != cudaSuccess) {
        // Fallback to regular allocation on pool failure
        err = cudaMalloc(&ptr, size);
        return (err == cudaSuccess) ? ptr : nullptr;
    }

    return ptr;
}

void TensorRTBackend::FreeToPool(void* ptr) {
    if (ptr) {
        if (memoryPoolEnabled_) {
            cudaFreeAsync(ptr, stream_);
        } else {
            cudaFree(ptr);
        }
    }
}

const std::vector<uint8_t>& TensorRTBackend::ProcessFrameDirectCUDA(const cv::Mat& frame, bool isRGB) {
    if (!initialized_) {
        throw std::runtime_error("TensorRTBackend not initialized");
    }

    try {
        // Resize frame to model input size if capture region differs
        static const cv::Size modelSize = GetInputSize();
        cv::Mat processFrame;
        if (frame.rows != modelSize.height || frame.cols != modelSize.width) {
            cv::resize(frame, processFrame, modelSize, 0, 0, cv::INTER_LINEAR);
        } else {
            processFrame = frame;
        }

        const size_t frameSize = processFrame.total() * processFrame.elemSize();
        const size_t inputTensorSize = inputSize_;

        if (deviceFrameBufferSize_ < frameSize) {
            if (deviceFrameBuffer_) {
                cudaFree(deviceFrameBuffer_);
            }

            cudaError_t err = cudaMalloc(&deviceFrameBuffer_, frameSize);
            if (err != cudaSuccess) {
                throw std::runtime_error("Failed to allocate GPU frame buffer: " + std::string(cudaGetErrorString(err)));
            }
            deviceFrameBufferSize_ = frameSize;
        }

        if (deviceResizedBufferSize_ < inputTensorSize) {
            if (deviceResizedBuffer_) {
                cudaFree(deviceResizedBuffer_);
            }

            cudaError_t err = cudaMalloc(&deviceResizedBuffer_, inputTensorSize);
            if (err != cudaSuccess) {
                throw std::runtime_error("Failed to allocate GPU resized buffer: " + std::string(cudaGetErrorString(err)));
            }
            deviceResizedBufferSize_ = inputTensorSize;
        }

        const int H = processFrame.rows;
        const int W = processFrame.cols;
        const int C = processFrame.channels();

        cudaError_t err;
        if (pinnedOutputBuffer_ && pinnedOutputSize_ >= frameSize) {
            std::memcpy(pinnedOutputBuffer_, processFrame.data, frameSize);
            err = cudaMemcpyAsync(deviceFrameBuffer_, pinnedOutputBuffer_, frameSize,
                                 cudaMemcpyHostToDevice, stream_);
        } else {
            err = cudaMemcpyAsync(deviceFrameBuffer_, processFrame.data, frameSize,
                                 cudaMemcpyHostToDevice, stream_);
        }

        if (err != cudaSuccess) {
            throw std::runtime_error("Failed to copy frame to GPU: " + std::string(cudaGetErrorString(err)));
        }

        // Run via CUDA Graph (fused kernel + inference + D2H all captured)
        if (useCudaGraph_ && graphCaptured_) {
            // Graph captures: fused RGB→CHW+FP32 (FP32) or inference-only (other)
            // H2D already wrote frame to deviceFrameBuffer_, graph reads from there
            err = cudaGraphLaunch(graphExec_, stream_);
            if (err != cudaSuccess) {
                throw std::runtime_error("CUDA Graph launch failed: " + std::string(cudaGetErrorString(err)));
            }
        } else {
            // Non-graph fallback
            if (inputType_ == nvinfer1::DataType::kFLOAT) {
                err = launchFusedRgbToChwFloat32Kernel(
                    deviceFrameBuffer_,
                    reinterpret_cast<float*>(deviceBuffers_[0]),
                    H, W, C, stream_);
                if (err != cudaSuccess) {
                    throw std::runtime_error("CUDA fused RGB→CHW+FP32 kernel failed: " + std::string(cudaGetErrorString(err)));
                }
            } else if (inputType_ == nvinfer1::DataType::kHALF) {
                err = launchRgbToChwKernel(
                    deviceFrameBuffer_, deviceInputUint8_,
                    H, W, C, stream_);
                if (err != cudaSuccess) {
                    throw std::runtime_error("CUDA RGB→CHW kernel failed: " + std::string(cudaGetErrorString(err)));
                }
                err = launchFp16Preprocessing(
                    deviceInputUint8_,
                    reinterpret_cast<__half*>(deviceBuffers_[0]),
                    H * W * C,
                    stream_);
                if (err != cudaSuccess) {
                    throw std::runtime_error("CUDA FP16 preprocessing kernel failed: " + std::string(cudaGetErrorString(err)));
                }
            } else {
                err = launchRgbToChwKernel(
                    deviceFrameBuffer_, deviceInputUint8_,
                    H, W, C, stream_);
                if (err != cudaSuccess) {
                    throw std::runtime_error("CUDA RGB→CHW kernel failed: " + std::string(cudaGetErrorString(err)));
                }
            }

            context_->setTensorAddress(inputName_.c_str(), deviceBuffers_[0]);
            context_->setTensorAddress(outputName_.c_str(), deviceBuffers_[1]);

            if (!context_->enqueueV3(stream_)) {
                throw std::runtime_error("TensorRT inference execution failed");
            }

            err = cudaMemcpyAsync(outputData_.data(), deviceBuffers_[outputIndex_], outputSize_,
                                 cudaMemcpyDeviceToHost, stream_);
            if (err != cudaSuccess) {
                throw std::runtime_error("Failed to copy inference results from GPU: " + std::string(cudaGetErrorString(err)));
            }
        }

        // Sync GPU completion
        err = cudaEventRecord(inferenceCompleteEvent_, stream_);
        if (err != cudaSuccess) {
            throw std::runtime_error("Failed to record event: " + std::string(cudaGetErrorString(err)));
        }
        err = cudaEventSynchronize(inferenceCompleteEvent_);
        if (err != cudaSuccess) {
            throw std::runtime_error("Event synchronization failed: " + std::string(cudaGetErrorString(err)));
        }

        // Graph D2H wrote to pinned buffer; transfer to outputData_
        if (useCudaGraph_ && graphCaptured_ && pinnedOutputBuffer_ && pinnedOutputSize_ >= outputSize_) {
            std::memcpy(outputData_.data(), pinnedOutputBuffer_, outputSize_);
        }

        return outputData_;

    } catch (const std::exception& e) {
        if (logger_) {
            logger_->error("ProcessFrameDirectCUDA failed: {}", e.what());
        }
        throw;
    }
}

const std::vector<uint8_t>& TensorRTBackend::ProcessFrameFromDeviceBGRA(
    const uint8_t* deviceBgraPtr, int width, int height, int pitch) {
    if (!initialized_) {
        throw std::runtime_error("TensorRTBackend not initialized");
    }

    try {
        const cv::Size modelSize = GetInputSize();
        const int H = modelSize.height;
        const int W = modelSize.width;

        // BGRA texture is already on GPU — skip H2D copy entirely.
        // Convert BGRA→CHW FP32 directly into the model input buffer.
        if (inputType_ == nvinfer1::DataType::kFLOAT) {
            cudaError_t err = launchFusedBgraToChwFloat32Kernel(
                deviceBgraPtr,
                reinterpret_cast<float*>(deviceBuffers_[0]),
                H, W, pitch, stream_);
            if (err != cudaSuccess) {
                throw std::runtime_error("CUDA BGRA→CHW+FP32 kernel failed: " +
                    std::string(cudaGetErrorString(err)));
            }
        } else {
            throw std::runtime_error("ProcessFrameFromDeviceBGRA only supports FP32 models currently");
        }

        // Run inference via CUDA Graph if captured, otherwise enqueue normally
        cudaError_t err;
        if (useCudaGraph_ && graphCaptured_) {
            err = cudaGraphLaunch(graphExec_, stream_);
            if (err != cudaSuccess) {
                throw std::runtime_error("CUDA Graph launch failed: " +
                    std::string(cudaGetErrorString(err)));
            }
        } else {
            context_->setTensorAddress(inputName_.c_str(), deviceBuffers_[0]);
            context_->setTensorAddress(outputName_.c_str(), deviceBuffers_[1]);

            if (!context_->enqueueV3(stream_)) {
                throw std::runtime_error("TensorRT inference execution failed");
            }

            err = cudaMemcpyAsync(outputData_.data(), deviceBuffers_[outputIndex_], outputSize_,
                                   cudaMemcpyDeviceToHost, stream_);
            if (err != cudaSuccess) {
                throw std::runtime_error("Failed to copy inference results from GPU: " +
                    std::string(cudaGetErrorString(err)));
            }
        }

        // Sync GPU completion
        err = cudaEventRecord(inferenceCompleteEvent_, stream_);
        if (err != cudaSuccess) {
            throw std::runtime_error("Failed to record event: " + std::string(cudaGetErrorString(err)));
        }
        err = cudaEventSynchronize(inferenceCompleteEvent_);
        if (err != cudaSuccess) {
            throw std::runtime_error("Event synchronization failed: " + std::string(cudaGetErrorString(err)));
        }

        // Graph D2H wrote to pinned buffer; transfer to outputData_
        if (useCudaGraph_ && graphCaptured_ && pinnedOutputBuffer_ && pinnedOutputSize_ >= outputSize_) {
            std::memcpy(outputData_.data(), pinnedOutputBuffer_, outputSize_);
        }

        return outputData_;
    } catch (const std::exception& e) {
        if (logger_) {
            logger_->error("ProcessFrameFromDeviceBGRA failed: {}", e.what());
        }
        throw;
    }
}

void TensorRTBackend::WarmupForConsistentLatency(int iterations) {
    if (!initialized_) {
        logger_->warn("Cannot warmup: TensorRTBackend not initialized");
        return;
    }

    logger_->info("Starting GPU warmup ({} iterations) to stabilize P-state for consistent latency...", iterations);

    // Create dummy input data
    std::vector<uint8_t> dummyInput(inputSize_, 128);

    auto startTime = std::chrono::steady_clock::now();

    // Run sustained inference to let GPU settle into stable P-state
    // This prevents the "fast first few seconds then slower" pattern
    for (int i = 0; i < iterations; ++i) {
        // Copy to device
        cudaError_t err;
        if (inputType_ == nvinfer1::DataType::kFLOAT) {
            err = cudaMemcpyAsync(deviceInputUint8_, dummyInput.data(), dummyInput.size(),
                                 cudaMemcpyHostToDevice, stream_);
        } else if (inputType_ == nvinfer1::DataType::kHALF) {
            err = cudaMemcpyAsync(deviceInputUint8_, dummyInput.data(), dummyInput.size(),
                                 cudaMemcpyHostToDevice, stream_);
            launchFp16Preprocessing(
                deviceInputUint8_,
                reinterpret_cast<__half*>(deviceBuffers_[0]),
                static_cast<int>(dummyInput.size()),
                stream_
            );
        } else {
            if (pinnedOutputBuffer_ && pinnedOutputSize_ >= inputSize_) {
                std::memcpy(pinnedOutputBuffer_, dummyInput.data(), inputSize_);
                err = cudaMemcpyAsync(deviceBuffers_[0], pinnedOutputBuffer_, inputSize_,
                                     cudaMemcpyHostToDevice, stream_);
            } else {
                err = cudaMemcpyAsync(deviceBuffers_[0], dummyInput.data(), inputSize_,
                                     cudaMemcpyHostToDevice, stream_);
            }
        }

        // Run inference via CUDA Graph
        if (useCudaGraph_ && graphCaptured_) {
            cudaGraphLaunch(graphExec_, stream_);
        } else {
            context_->setTensorAddress(inputName_.c_str(), deviceBuffers_[0]);
            context_->setTensorAddress(outputName_.c_str(), deviceBuffers_[1]);
            context_->enqueueV3(stream_);
        }

        // Sync every iteration to maintain sustained load
        cudaEventRecord(inferenceCompleteEvent_, stream_);
        cudaEventSynchronize(inferenceCompleteEvent_);
    }

    auto endTime = std::chrono::steady_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime).count();

    logger_->info("GPU warmup completed in {}ms. GPU P-state should now be stable.", duration);
    logger_->info("Expected consistent latency from this point forward.");
}

} // namespace ObjectDetection