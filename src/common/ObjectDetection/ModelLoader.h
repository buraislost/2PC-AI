#ifndef MODEL_LOADER_H
#define MODEL_LOADER_H

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <spdlog/logger.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace ObjectDetection {

// Loads plain model files from disk.
//
// Search directories, in order: %MODEL_PATH%, .\models, <exe dir>\models.
// A model name is a path relative to one of them without extension ("valorant_fp16",
// "tensorrt/valorant_fp16"). When that exact path is missing, a file with the same name in a
// sub-folder (a few levels deep) is used. Old short names also match their long file names
// (V_FP16 -> VALORANT_FP16, V_2 -> VALORANT_HEAVY, V_3 -> VALORANT_DUPA_HEAVY, C -> CS2).
//   ONNX:     <name>.onnx
//   OpenVINO: <name>.xml + <name>.bin
//   TensorRT: <name>.engine
class ModelLoader {
public:
    enum class ModelFormat { ONNX, OPENVINO, TENSORRT };

    struct ModelFiles {
        std::vector<uint8_t> model;    // .onnx / .xml / .engine
        std::vector<uint8_t> weights;  // .bin (OpenVINO only)
    };

    // Model ids (config.json, UI) are UTF-8. The narrow std::filesystem conversions use the ANSI code
    // page, which turns names such as "Bản sao của" into '?'/best-fit text (no longer matching the
    // file) or into bytes that are not valid UTF-8 (nlohmann::json then throws when saving).
    static std::string ToUtf8(const std::filesystem::path& p) {
        const auto u = p.u8string();
        return std::string(reinterpret_cast<const char*>(u.data()), u.size());
    }
    static std::filesystem::path FromUtf8(const std::string& s) {
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
    }

    static bool IsModelAvailable(const std::string& modelName, ModelFormat format) {
        return FindModel(modelName, format).has_value();
    }

    // Throws std::runtime_error (listing the searched locations) when not found.
    static ModelFiles Load(const std::string& modelName, ModelFormat format, spdlog::logger* logger = nullptr) {
        auto base = FindModel(modelName, format);
        if (!base) {
            std::string searched;
            for (const auto& dir : SearchDirs()) {
                searched += "\n  " + ToUtf8(dir);
            }
            throw std::runtime_error("Model '" + modelName + "' (" + Extension(format) +
                                     ") not found; searched:" + searched);
        }

        ModelFiles files;
        files.model = LoadFile(PathWithExt(*base, Extension(format)), logger);
        if (format == ModelFormat::OPENVINO) {
            files.weights = LoadFile(PathWithExt(*base, ".bin"), logger);
        }
        if (format == ModelFormat::TENSORRT) {
            StripUltralyticsHeader(files.model);
        }
        return files;
    }

    // Full path of the model file that Load() would read, or empty.
    static std::filesystem::path Resolve(const std::string& modelName, ModelFormat format) {
        auto base = FindModel(modelName, format);
        return base ? PathWithExt(*base, Extension(format)) : std::filesystem::path{};
    }

    // <exe dir>\models, created when missing so there is always a place to drop models.
    static std::filesystem::path AppModelsDir() {
        namespace fs = std::filesystem;
        wchar_t exePath[MAX_PATH];
        const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len == 0 || len >= MAX_PATH) return fs::absolute("models");
        const fs::path dir = fs::path(exePath).parent_path() / "models";
        std::error_code ec;
        fs::create_directories(dir, ec);
        return dir;
    }

    static std::vector<std::filesystem::path> SearchDirs() {
        namespace fs = std::filesystem;
        std::vector<fs::path> dirs;
        if (const char* env = std::getenv("MODEL_PATH"); env && *env) {
            dirs.emplace_back(FromUtf8(env));
        }
        dirs.emplace_back("models");

        wchar_t exePath[MAX_PATH];
        const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            dirs.push_back(fs::path(exePath).parent_path() / "models");
        }
        return dirs;
    }

    static std::vector<uint8_t> LoadFile(const std::filesystem::path& path, spdlog::logger* logger = nullptr) {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file) {
            throw std::runtime_error("Failed to open model file: " + ToUtf8(path));
        }
        const auto size = static_cast<size_t>(file.tellg());
        if (size == 0) {
            throw std::runtime_error("Model file is empty: " + ToUtf8(path));
        }
        std::vector<uint8_t> data(size);
        file.seekg(0);
        if (!file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size))) {
            throw std::runtime_error("Failed to read model file: " + ToUtf8(path));
        }
        if (logger) {
            logger->info("Loaded model file {} ({:.2f} MB)", ToUtf8(path), size / (1024.0 * 1024.0));
        }
        return data;
    }

private:
    static std::string Extension(ModelFormat format) {
        switch (format) {
            case ModelFormat::OPENVINO: return ".xml";
            case ModelFormat::TENSORRT: return ".engine";
            case ModelFormat::ONNX:
            default: return ".onnx";
        }
    }

    static std::filesystem::path PathWithExt(const std::filesystem::path& base, const std::string& ext) {
        return std::filesystem::path(base.native() + std::filesystem::path(ext).native());
    }

    // Long file name used by the shipped models: V_FP16 -> VALORANT_FP16, C_INT8 -> CS2_INT8.
    static std::string LongModelName(const std::string& modelName) {
        if (modelName.rfind("V_2_", 0) == 0) return "VALORANT_HEAVY_" + modelName.substr(4);
        if (modelName.rfind("V_3_", 0) == 0) return "VALORANT_DUPA_HEAVY_" + modelName.substr(4);
        if (modelName.rfind("V_", 0) == 0) return "VALORANT_" + modelName.substr(2);
        if (modelName.rfind("C_", 0) == 0) return "CS2_" + modelName.substr(2);
        return modelName;
    }

    // Ultralytics' TensorRT export prepends a 4-byte length + JSON metadata to the engine.
    static void StripUltralyticsHeader(std::vector<uint8_t>& data) {
        if (data.size() < 8) return;
        const uint32_t len = data[0] | (data[1] << 8) | (data[2] << 16) | (static_cast<uint32_t>(data[3]) << 24);
        if (len < 2 || len > (1u << 20) || 4ull + len >= data.size() || data[4] != '{') return;
        data.erase(data.begin(), data.begin() + 4 + len);
    }

    static bool SameName(const std::string& a, const std::string& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
                   return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
               });
    }

    // Returns the model path without extension, or nullopt when no complete file set exists.
    static std::optional<std::filesystem::path> FindModel(const std::string& modelName, ModelFormat format) {
        namespace fs = std::filesystem;
        std::vector<std::string> names{modelName};
        if (const auto longName = LongModelName(modelName); longName != modelName) {
            names.push_back(longName);
        }

        std::error_code ec;
        auto complete = [&](const fs::path& base) {
            if (!fs::is_regular_file(PathWithExt(base, Extension(format)), ec)) return false;
            return format != ModelFormat::OPENVINO || fs::is_regular_file(PathWithExt(base, ".bin"), ec);
        };
        for (const auto& dir : SearchDirs()) {
            for (const auto& name : names) {
                if (complete(dir / FromUtf8(name))) return dir / FromUtf8(name);
            }
        }
        // Same file name in a sub-folder (e.g. models/tensorrt/valorant_fp16.engine)
        const std::string ext = Extension(format);
        for (const auto& dir : SearchDirs()) {
            if (!fs::is_directory(dir, ec)) continue;
            fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
            int visited = 0;
            for (; !ec && it != end && visited < 20000; it.increment(ec), ++visited) {
                if (it->is_directory(ec)) {
                    if (it.depth() >= 3) it.disable_recursion_pending();
                    continue;
                }
                if (!SameName(ToUtf8(it->path().extension()), ext)) continue;
                fs::path base = it->path();
                base.replace_extension();
                for (const auto& name : names) {
                    if (SameName(ToUtf8(base.filename()), ToUtf8(FromUtf8(name).filename())) && complete(base)) return base;
                }
            }
        }
        return std::nullopt;
    }
};

} // namespace ObjectDetection

#endif // MODEL_LOADER_H
