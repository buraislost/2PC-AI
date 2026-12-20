#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "ModelLoader.h"

namespace ObjectDetection {

// What the app knows about one model file found in the model folders.
struct ModelInfo {
    std::string id;                 // path relative to its models folder, no extension, '/' separators
                                    // (what config.mode.model.custom.path stores)
    std::filesystem::path file;     // full path of the .onnx / .xml / .engine
    ModelLoader::ModelFormat format = ModelLoader::ModelFormat::ONNX;
    uintmax_t bytes = 0;

    // From the model's metadata (Ultralytics exports) when present
    std::string description;        // "Ultralytics YOLO11n model trained on heavy-dataset/data.yaml"
    std::string architecture;       // "YOLO11n"
    std::string dataset;            // "heavy-dataset"
    int imageSize = 0;              // input size in px (square), 0 = unknown
    std::string precision;          // "FP16" / "INT8" / "FP32" / "" (guessed from metadata or file name)
    std::vector<std::string> classes;  // class names by id; empty = unknown
    std::string classesFrom;        // where the names came from ("metadata", "labels", "metadata.yaml", "<file>.onnx")
};

// Scans %MODEL_PATH%, .\models and <exe>\models (and their sub-folders, a few levels deep).
// Results are cached per file (path + size + time); calling it again only re-reads changed files.
class ModelCatalog {
public:
    static std::vector<ModelInfo> Scan();

    // Class names stored in an ONNX file's metadata ("names"), or empty.
    static std::vector<std::string> ReadOnnxClasses(const std::filesystem::path& file);

    static const char* FormatName(ModelLoader::ModelFormat format);
};

} // namespace ObjectDetection
