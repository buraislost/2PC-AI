#include "DetectionEngine.h"
#include "ObjectDetection/ModelLoader.h"
#include "Config/ConfigFile.h"
#include "CpuFeatures.h"

#include <fmt/core.h>
#include <opencv2/core/ocl.hpp>
#include <opencv2/imgcodecs.hpp>
#include <numeric>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <thread>

// SIMD intrinsics
#include <immintrin.h>  // AVX2 (includes SSE as well)

// Cross-platform popcount
#ifdef _MSC_VER
    #include <intrin.h>
    #define POPCOUNT(x) __popcnt(x)
#else
    #define POPCOUNT(x) __builtin_popcount(x)
#endif

namespace detection {

DetectionEngine::DetectionEngine(
    spdlog::logger& logger,
    std::shared_ptr<FrameSlot> frameSlot,
    std::shared_ptr<DetectionSlot> detectionSlot)
    : logger_(logger)
    , frameSlot_(frameSlot)
    , detectionSlot_(detectionSlot)
    , mode_(DetectionMode::PixelSeek)
    , isRunning_(false)
    , lastFrameVersion_(0)
{
    if (cv::ocl::haveOpenCL()) {
        cv::ocl::setUseOpenCL(true);
    }

    // Initialize metrics
    lastMetricsUpdate_ = std::chrono::steady_clock::now();
    metrics_.isActive = false;
    metrics_.averageLatencyMs = 0.0;
}

DetectionEngine::~DetectionEngine()
{
    Stop();
}

void DetectionEngine::Initialize(const config::RemoteConfig& config)
{
    // Stop if running
    Stop();

    logger_.info("DetectionEngine: Initializing with mode type: {}", static_cast<int>(config.mode.type));

    // Clean up previous resources
    hsvFrame_.release();
    mask_.release();

    if (objectDetectionManager_) {
        logger_.info("DetectionEngine: Destroying existing ObjectDetectionManager");
        objectDetectionManager_->Destroy();
        objectDetectionManager_.reset();
    }

    // Initialize based on mode
    if (config.mode.type == config::DetectionMode::PixelSeek) {
        InitializePixelSeek(config);
    } else {
        InitializeObjectDetection(config);
    }

    metrics_.isActive = false;
}

void DetectionEngine::InitializePixelSeek(const config::RemoteConfig& config)
{
    logger_.info("DetectionEngine: Initializing PixelSeek mode");

    mode_ = DetectionMode::PixelSeek;

    // Mask is always capture size for coordinate consistency
    int captureSize = config.capture.size;

    hsvFrame_ = cv::Mat(captureSize, captureSize, CV_8UC3);
    mask_ = cv::Mat(captureSize, captureSize, CV_8UC1);

    // Set color range based on color profile
    switch (config.mode.color_profile) {
        case config::ColorProfile::Purple:
            colorRange_ = PURPLE_RANGE;
            break;
        case config::ColorProfile::Red:
            colorRange_ = RED_RANGE;
            break;
        case config::ColorProfile::Yellow:
            colorRange_ = YELLOW_RANGE;
            break;
        default:
            logger_.error("DetectionEngine: Unknown color profile");
            throw std::runtime_error("Unknown color profile");
    }

    if (hsvFrame_.empty() || mask_.empty()) {
        logger_.error("DetectionEngine: Failed to initialize hsvFrame_ or mask_");
        throw std::runtime_error("Resource initialization failed");
    }

    logger_.info("DetectionEngine: PixelSeek mode initialized (HSV filtering, {}x{} masks)", captureSize, captureSize);
}

void DetectionEngine::InitializeObjectDetection(const config::RemoteConfig& config)
{
    logger_.info("DetectionEngine: Initializing ObjectDetection mode");

    mode_ = DetectionMode::ObjectDetection;

    // Create ObjectDetectionManager
    if (!objectDetectionManager_) {
        objectDetectionManager_ = std::make_unique<ObjectDetection::ObjectDetectionManager>(logger_);
        logger_.info("DetectionEngine: Created new ObjectDetectionManager instance");
    }

    // The model file picked in the models folder (older built-in choices are converted
    // to the matching file when the config loads, see config::NormalizeModel).
    config::Model model = config.mode.model;
    config::NormalizeModel(model);
    const std::string modelName = model.custom.path;
    if (modelName.empty()) {
        logger_.error("DetectionEngine: No model selected");
        throw std::runtime_error("No model selected - pick one on the Detection page");
    }

    // Determine processor type
    auto processor = ObjectDetection::DetectionProcessor::YOLO;

    // Get provider and device
    auto provider = GetInferenceProvider(config.mode.model.backend);
    auto device = GetDeviceMode(config.mode.model.device);

    // Model file format follows the inference backend
    ObjectDetection::ModelLoader::ModelFormat format = ObjectDetection::ModelLoader::ModelFormat::ONNX;
    if (provider == ObjectDetection::InferenceProvider::OPENVINO) {
        format = ObjectDetection::ModelLoader::ModelFormat::OPENVINO;
    } else if (provider == ObjectDetection::InferenceProvider::TENSORRT) {
        format = ObjectDetection::ModelLoader::ModelFormat::TENSORRT;
    }

    // Load model files from disk (see ModelLoader for search locations)
    std::vector<uint8_t> modelData;
    std::vector<uint8_t> weightsData;
    try {
        auto files = ObjectDetection::ModelLoader::Load(modelName, format, &logger_);
        modelData = std::move(files.model);
        weightsData = std::move(files.weights);
    } catch (const std::exception& e) {
        logger_.error("DetectionEngine: Failed to load model {}: {}", modelName, e.what());
        throw std::runtime_error("Model '" + modelName + "' not found in the models folder");
    }

    // Configure detection settings
    ObjectDetection::DetectionConfig detectionConfig;
    detectionConfig.SetBackend(processor);
    detectionConfig.SetProvider(provider);
    detectionConfig.SetDevice(device);
    detectionConfig.SetIOType(ObjectDetection::IOType::FP32);
    ConfigureDetectionSettings(detectionConfig, config);


    // Initialize model
    bool success = objectDetectionManager_->Initialize(modelData, detectionConfig, weightsData);
    if (!success) {
        logger_.error("DetectionEngine: Failed to initialize detection model");
        throw std::runtime_error("Detection model initialization failed");
    }

    logger_.info("DetectionEngine: ObjectDetection mode initialized successfully");
}

std::string DetectionEngine::GetModelName(config::ModelName modelName)
{
    switch (modelName) {
    case config::ModelName::V:
        return "V";
    case config::ModelName::V_2:
        return "V_2";
    case config::ModelName::V_3:
        return "V_3";
    case config::ModelName::AllGames:
        return "ALL_GAMES";
    case config::ModelName::C:
        return "C";
    default:
        logger_.error("DetectionEngine: Unsupported model selected: {}", static_cast<int>(modelName));
        throw std::runtime_error("Unsupported model selected");
    }
}

std::string DetectionEngine::GetModelSuffix(config::Compute computeMode)
{
    switch (computeMode) {
    case config::Compute::FP16:
        return "FP16";
    case config::Compute::INT8:
        return "INT8";
    default:
        logger_.error("DetectionEngine: Unsupported model compute mode: {}", static_cast<int>(computeMode));
        throw std::runtime_error("Unsupported model compute mode");
    }
}

ObjectDetection::InferenceProvider DetectionEngine::GetInferenceProvider(config::Backend backend)
{
    switch (backend) {
    case config::Backend::ONNX:
        return ObjectDetection::InferenceProvider::ONNX_RUNTIME;
    case config::Backend::OpenVINO:
        return ObjectDetection::InferenceProvider::OPENVINO;
    case config::Backend::TensorRT:
        return ObjectDetection::InferenceProvider::TENSORRT;
    default:
        logger_.error("DetectionEngine: Unknown model backend");
        throw std::runtime_error("Unknown model backend");
    }
}

ObjectDetection::DeviceMode DetectionEngine::GetDeviceMode(config::Device device)
{
    switch (device) {
    case config::Device::CPU:
        return ObjectDetection::DeviceMode::CPU;
    case config::Device::GPU:
        return ObjectDetection::DeviceMode::GPU;
    case config::Device::NPU:
        return ObjectDetection::DeviceMode::NPU;
    default:
        logger_.error("DetectionEngine: Unsupported device type: {}", static_cast<int>(device));
        throw std::runtime_error("Unsupported device type");
    }
}

void DetectionEngine::ConfigureDetectionSettings(ObjectDetection::DetectionConfig& config, const config::RemoteConfig& remoteConfig)
{
    config.SetInputSize(remoteConfig.capture.size, remoteConfig.capture.size);
    config.SetConfThreshold(remoteConfig.mode.model.min_confidence);
    config.SetIouThreshold(0.30f);
    config.SetCpuPinning(true);
    config.SetMemoryOptimization(true);
    config.SetNumThreads(6);
}

void DetectionEngine::Start()
{
    if (!isRunning_) {
        if (mode_ == DetectionMode::PixelSeek && (hsvFrame_.empty() || mask_.empty())) {
            logger_.error("DetectionEngine: PixelSeek mode not configured");
            return;
        }
        if (mode_ == DetectionMode::ObjectDetection && !objectDetectionManager_) {
            logger_.error("DetectionEngine: ObjectDetection mode not configured");
            return;
        }

        // A crashed loop clears isRunning_ but leaves the thread joinable: join before reassigning
        if (detectionThread_.joinable()) { detectionThread_.join(); }
        isRunning_ = true;
        detectionThread_ = std::thread(&DetectionEngine::DetectionLoop, this);
        logger_.info("DetectionEngine: Started");
    }
}

void DetectionEngine::Stop()
{
    // Join even when the loop already exited on its own (crash): the thread stays joinable
    const bool wasRunning = isRunning_;
    isRunning_ = false;
    if (detectionThread_.joinable()) {
        detectionThread_.join();
    }
    if (wasRunning) {

        // Clean up resources
        hsvFrame_.release();
        mask_.release();

        if (objectDetectionManager_) {
            logger_.info("DetectionEngine: Destroying ObjectDetectionManager");
            objectDetectionManager_->Destroy();
        }

        metrics_.isActive = false;
        logger_.info("DetectionEngine: Stopped");
    }
}

void DetectionEngine::DetectionLoop()
{
    try {
        while (isRunning_) {
            // Block until new frame is available
            auto [frame, newVersion] = frameSlot_->GetFrame(lastFrameVersion_);
            if (!frame) {
                // GetFrame does not block: back off briefly instead of spinning a core
                std::this_thread::sleep_for(std::chrono::microseconds(200));
                continue;
            }

            lastFrameVersion_ = newVersion;

            // Check for GPU frame (zero-copy path from WGC)
            auto gpuFrame = frameSlot_->GetGPUFrame();
            if (gpuFrame.devicePtr != nullptr && objectDetectionManager_) {
                // TODO Phase 2: Use ProcessFrameFromDeviceBGRA for direct GPU inference
                // For now, fall through to CPU path
                // objectDetectionManager_->GetBackend()->ProcessFrameFromDeviceBGRA(
                //     gpuFrame.devicePtr, gpuFrame.width, gpuFrame.height, gpuFrame.pitchBytes);
            }

            const cv::Mat& frameMat = frame->GetMat();

            // Run detection based on mode
            if (mode_ == DetectionMode::PixelSeek) {
                DetectPixel(frameMat);
            } else {
                DetectObject(frameMat);
            }
        }
    } catch (const std::exception& e) {
        logger_.error("DetectionEngine: Detection loop crashed: {}", e.what());
        isRunning_ = false;
    } catch (...) {
        logger_.error("DetectionEngine: Detection loop crashed with unknown error");
        isRunning_ = false;
    }
}

void DetectionEngine::DetectPixel(const cv::Mat& frame)
{
    auto detectionStart = std::chrono::steady_clock::now();

    // HSV conversion and inRange filtering
    cv::cvtColor(frame, hsvFrame_, cv::COLOR_RGB2HSV);
    cv::inRange(hsvFrame_, colorRange_.getLower(), colorRange_.getUpper(), mask_);

    auto detectionEnd = std::chrono::steady_clock::now();
    double detectionLatencyMs = std::chrono::duration_cast<std::chrono::microseconds>(
        detectionEnd - detectionStart).count() / 1000.0;

    // Store mask in DetectionSlot - must clone since mask_ is reused each frame
    cv::Mat maskCopy = mask_.clone();
    detectionSlot_->StoreMask(std::move(maskCopy));

    // Update metrics
    UpdateMetrics(detectionLatencyMs);
}

void DetectionEngine::DetectObject(const cv::Mat& frame)
{
    auto detectionStart = std::chrono::steady_clock::now();

    // Run object detection
    std::vector<Detection> detections;
    try {
        detections = objectDetectionManager_->Detect(frame, false);
    } catch (const std::exception& e) {
        logger_.error("DetectionEngine: Object detection failed: {}", e.what());
        detections.clear();
    }

    auto detectionEnd = std::chrono::steady_clock::now();
    double detectionLatencyMs = std::chrono::duration_cast<std::chrono::microseconds>(
        detectionEnd - detectionStart).count() / 1000.0;

    // Clone frame only in debug builds (for SaveDevFrame)
#ifdef ENABLE_CONSOLE
    cv::Mat frameClone = frame.clone();
    detectionSlot_->StoreDetections(std::move(detections), std::move(frameClone));
#else
    detectionSlot_->StoreDetections(std::move(detections), std::nullopt);
#endif

    // Update metrics
    UpdateMetrics(detectionLatencyMs);
}

void DetectionEngine::UpdateMetrics(double detectionLatencyMs)
{
    latencyTimes_.push_back(detectionLatencyMs);
    if (latencyTimes_.size() > MAX_LATENCY_SAMPLES) {
        latencyTimes_.erase(latencyTimes_.begin());
    }

    if (!latencyTimes_.empty()) {
        double sum = std::accumulate(latencyTimes_.begin(), latencyTimes_.end(), 0.0);
        metrics_.averageLatencyMs = sum / latencyTimes_.size();
    }

    metrics_.isActive = isRunning_;
    lastMetricsUpdate_ = std::chrono::steady_clock::now();
}

} // namespace detection