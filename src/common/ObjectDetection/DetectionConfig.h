#ifndef DETECTION_CONFIG_H
#define DETECTION_CONFIG_H

#include <opencv2/core.hpp>
#include <string>

namespace ObjectDetection {

// Supported inference providers
enum class InferenceProvider {
    ONNX_RUNTIME,
    OPENVINO,
    TENSORRT
};

// Device modes for inference
enum class DeviceMode {
    AUTO,       // Let the backend choose best device
    CPU,        // Force CPU inference
    GPU,        // Force GPU inference (CUDA/OpenCL)
    NPU         // Neural Processing Unit (Intel/AMD)
};

// Supported detection algorithms
enum class DetectionProcessor {
    YOLO,       // YOLOv8 algorithm
    RAWDET      // Custom RawDet algorithm
};

enum class IOType {
    FP32,       // 32-bit floating point
    FP16,       // 16-bit floating point
    INT8,       // 8-bit integer (quantized)
    UINT8,      // 8-bit unsigned integer
};

struct DetectionConfig {
    // Backend selection
    DetectionProcessor processor = DetectionProcessor::YOLO;
    
    // Core settings
    InferenceProvider provider = InferenceProvider::ONNX_RUNTIME;
    IOType ioType = IOType::FP32;
    DeviceMode deviceMode = DeviceMode::AUTO;
    cv::Size inputSize = cv::Size(640, 640);
    float confThreshold = 0.25f;
    float iouThreshold = 0.45f;
    
    // Performance optimization
    bool enableCpuPinning = true;             // Pin CPU threads for lower latency
    bool enableMemoryOptimization = true;     // Enable memory pattern optimization
    int numThreads = 0;                       // 0 = use all available threads
    int classCount = 0;                       // Number of classes in the model (0 = auto-detect)
    
    // Preprocessing options - YOLOv8 uses direct resize, no letterboxing
    
    // Fluent setter methods for easy configuration
    DetectionConfig& SetBackend(DetectionProcessor b) { processor = b; return *this; }
    DetectionConfig& SetProvider(InferenceProvider p) { provider = p; return *this; }
    DetectionConfig& SetIOType(IOType type) { ioType = type; return *this; }
    DetectionConfig& SetDevice(DeviceMode device) { deviceMode = device; return *this; }
    DetectionConfig& SetInputSize(const cv::Size& size) { inputSize = size; return *this; }
    DetectionConfig& SetInputSize(int width, int height) { inputSize = cv::Size(width, height); return *this; }
    DetectionConfig& SetConfThreshold(float conf) { confThreshold = conf; return *this; }
    DetectionConfig& SetIouThreshold(float iou) { iouThreshold = iou; return *this; }
    
    // Performance setters
    DetectionConfig& SetCpuPinning(bool enable) { enableCpuPinning = enable; return *this; }
    DetectionConfig& SetMemoryOptimization(bool enable) { enableMemoryOptimization = enable; return *this; }
    DetectionConfig& SetNumThreads(int threads) { numThreads = threads; return *this; }
    DetectionConfig& SetClassCount(int count) { classCount = count; return *this; }
};

} // namespace ObjectDetection

#endif // DETECTION_CONFIG_H