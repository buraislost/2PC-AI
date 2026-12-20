#include "ModelCatalog.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <unordered_map>

namespace ObjectDetection {

namespace {

namespace fs = std::filesystem;
using Format = ModelLoader::ModelFormat;

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// ---------------------------------------------------------------- metadata parsing

// Metadata as key -> value strings (Ultralytics writes the same keys everywhere).
using Meta = std::map<std::string, std::string>;

bool ReadVarint(std::istream& in, uint64_t& out) {
    out = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        const int c = in.get();
        if (c == EOF) return false;
        out |= static_cast<uint64_t>(c & 0x7F) << shift;
        if (!(c & 0x80)) return true;
    }
    return false;
}

// ONNX ModelProto: walk the top-level fields and keep metadata_props (field 14,
// {1: key, 2: value}); everything else (the graph, weights) is skipped with a seek.
Meta ReadOnnxMeta(const fs::path& file) {
    Meta meta;
    std::ifstream in(file, std::ios::binary);
    if (!in) return meta;
    in.seekg(0, std::ios::end);
    const auto size = static_cast<uint64_t>(in.tellg());
    in.seekg(0);
    uint64_t tag = 0;
    while (static_cast<uint64_t>(in.tellg()) < size && ReadVarint(in, tag)) {
        const uint64_t field = tag >> 3, wire = tag & 7;
        if (wire == 0) {
            uint64_t ignored;
            if (!ReadVarint(in, ignored)) break;
        } else if (wire == 1) {
            in.seekg(8, std::ios::cur);
        } else if (wire == 5) {
            in.seekg(4, std::ios::cur);
        } else if (wire == 2) {
            uint64_t len = 0;
            if (!ReadVarint(in, len)) break;
            const auto start = static_cast<uint64_t>(in.tellg());
            if (start + len > size) break;
            if (field == 14 && len < (1u << 20)) {
                std::string entry(static_cast<size_t>(len), '\0');
                in.read(entry.data(), static_cast<std::streamsize>(len));
                // StringStringEntryProto
                std::string key, value;
                size_t p = 0;
                while (p < entry.size()) {
                    uint64_t t = 0, l = 0;
                    int shift = 0;
                    while (p < entry.size()) {
                        const unsigned char c = entry[p++];
                        t |= static_cast<uint64_t>(c & 0x7F) << shift;
                        shift += 7;
                        if (!(c & 0x80)) break;
                    }
                    shift = 0;
                    while (p < entry.size()) {
                        const unsigned char c = entry[p++];
                        l |= static_cast<uint64_t>(c & 0x7F) << shift;
                        shift += 7;
                        if (!(c & 0x80)) break;
                    }
                    if (p + l > entry.size()) break;
                    std::string s = entry.substr(p, static_cast<size_t>(l));
                    p += static_cast<size_t>(l);
                    if ((t >> 3) == 1) key = std::move(s);
                    else if ((t >> 3) == 2) value = std::move(s);
                }
                if (!key.empty()) meta[key] = value;
            }
            in.seekg(static_cast<std::streamoff>(start + len));
        } else {
            break;  // not a protobuf we understand
        }
        if (!in) break;
    }
    return meta;
}

// "{0: 'body', 1: 'head'}" (Python dict) or {"0":"body"} (JSON) -> names by id.
std::vector<std::string> ParseNames(const std::string& text) {
    static const std::regex re(R"RE(["']?(\d+)["']?\s*:\s*(?:'([^']*)'|"([^"]*)"))RE");
    std::vector<std::string> names;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), re); it != std::sregex_iterator(); ++it) {
        const int id = std::stoi((*it)[1].str());
        if (id < 0 || id > 1000) continue;
        if (static_cast<int>(names.size()) <= id) names.resize(id + 1);
        names[id] = (*it)[2].matched ? (*it)[2].str() : (*it)[3].str();
    }
    return names;
}

int ParseImageSize(const std::string& text) {
    static const std::regex re(R"((\d{2,4}))");
    std::smatch m;
    return std::regex_search(text, m, re) ? std::stoi(m[1].str()) : 0;
}

// Small YAML subset: Ultralytics' metadata.yaml next to an exported model.
Meta ReadMetadataYaml(const fs::path& file) {
    Meta meta;
    std::ifstream in(file);
    if (!in) return meta;
    std::string line, section, names, imgsz;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line[0] != ' ' && line[0] != '-') {
            const auto colon = line.find(':');
            if (colon == std::string::npos) continue;
            section = line.substr(0, colon);
            std::string value = line.substr(colon + 1);
            value.erase(0, value.find_first_not_of(' '));
            if (!value.empty()) meta[section] = value;
            continue;
        }
        if (section == "names") names += line + ",";
        else if (section == "imgsz") imgsz += line + " ";
    }
    if (!names.empty()) {
        // "  0: body" -> "0: 'body'"
        static const std::regex item(R"(\s*(\d+)\s*:\s*['"]?([^'",]*)['"]?\s*,)");
        std::string dict;
        for (auto it = std::sregex_iterator(names.begin(), names.end(), item); it != std::sregex_iterator(); ++it) {
            dict += (*it)[1].str() + ": '" + (*it)[2].str() + "', ";
        }
        meta["names"] = "{" + dict + "}";
    }
    if (!imgsz.empty()) meta["imgsz"] = imgsz;
    for (auto& [k, v] : meta) {
        if (v.size() >= 2 && (v.front() == '\'' || v.front() == '"') && v.back() == v.front()) v = v.substr(1, v.size() - 2);
    }
    return meta;
}

// Ultralytics TensorRT export: 4-byte little-endian length + JSON metadata before the engine.
Meta ReadEngineMeta(const fs::path& file) {
    Meta meta;
    std::ifstream in(file, std::ios::binary);
    unsigned char lenBytes[4] = {};
    if (!in.read(reinterpret_cast<char*>(lenBytes), 4)) return meta;
    const uint32_t len = lenBytes[0] | (lenBytes[1] << 8) | (lenBytes[2] << 16) | (static_cast<uint32_t>(lenBytes[3]) << 24);
    if (len < 2 || len > (1u << 20)) return meta;
    std::string json(len, '\0');
    if (!in.read(json.data(), len) || json.front() != '{') return meta;
    static const std::regex str(R"RE("(description|task|batch)"\s*:\s*"?([^",}]*))RE");
    for (auto it = std::sregex_iterator(json.begin(), json.end(), str); it != std::sregex_iterator(); ++it) {
        meta[(*it)[1].str()] = (*it)[2].str();
    }
    if (auto p = json.find("\"names\""); p != std::string::npos) {
        const auto open = json.find('{', p), close = json.find('}', p);
        if (open != std::string::npos && close != std::string::npos) meta["names"] = json.substr(open, close - open + 1);
    }
    if (auto p = json.find("\"imgsz\""); p != std::string::npos) meta["imgsz"] = json.substr(p + 7, 16);
    if (json.find("\"half\": true") != std::string::npos || json.find("\"half\":true") != std::string::npos) meta["half"] = "true";
    if (json.find("\"int8\": true") != std::string::npos || json.find("\"int8\":true") != std::string::npos) meta["int8"] = "true";
    return meta;
}

// OpenVINO IR: Ultralytics puts "labels" (space separated) in <rt_info> at the end of the .xml.
Meta ReadOpenVinoMeta(const fs::path& file) {
    Meta meta;
    std::ifstream in(file, std::ios::binary);
    if (!in) return meta;
    in.seekg(0, std::ios::end);
    const auto size = static_cast<int64_t>(in.tellg());
    const int64_t tail = std::min<int64_t>(size, 256 * 1024);
    in.seekg(size - tail);
    std::string text(static_cast<size_t>(tail), '\0');
    in.read(text.data(), tail);
    static const std::regex labels(R"(<labels value="([^"]*)\")");
    std::smatch m;
    if (std::regex_search(text, m, labels)) {
        std::string dict;
        int id = 0;
        std::string word;
        for (char c : m[1].str() + " ") {
            if (c == ' ') {
                if (!word.empty()) dict += std::to_string(id++) + ": '" + word + "', ";
                word.clear();
            } else {
                word += c;
            }
        }
        meta["names"] = "{" + dict + "}";
        meta["names_from"] = "labels";
    }
    return meta;
}

void ApplyMeta(ModelInfo& info, const Meta& meta, const std::string& from) {
    if (auto it = meta.find("description"); it != meta.end() && info.description.empty()) {
        info.description = it->second;
        static const std::regex re(R"(Ultralytics\s+(\S+)\s+model trained on\s+([^/\s]+))");
        std::smatch m;
        if (std::regex_search(info.description, m, re)) {
            info.architecture = m[1].str();
            info.dataset = m[2].str();
            if (info.dataset.size() > 5 && Lower(info.dataset).ends_with(".yaml")) {
                info.dataset = info.dataset.substr(0, info.dataset.size() - 5);
            }
        }
    }
    if (auto it = meta.find("imgsz"); it != meta.end() && info.imageSize == 0) info.imageSize = ParseImageSize(it->second);
    if (auto it = meta.find("names"); it != meta.end() && info.classes.empty()) {
        info.classes = ParseNames(it->second);
        if (!info.classes.empty()) {
            auto f = meta.find("names_from");
            info.classesFrom = f != meta.end() ? f->second : from;
        }
    }
    if (info.precision.empty()) {
        auto args = meta.find("args");
        const std::string a = args != meta.end() ? args->second : "";
        if (a.find("'int8': True") != std::string::npos || meta.count("int8")) info.precision = "INT8";
        else if (a.find("'half': True") != std::string::npos || meta.count("half")) info.precision = "FP16";
    }
}

std::string PrecisionFromName(const std::string& lowerStem) {
    if (lowerStem.find("int8") != std::string::npos) return "INT8";
    if (lowerStem.find("fp16") != std::string::npos || lowerStem.find("half") != std::string::npos) return "FP16";
    if (lowerStem.find("fp32") != std::string::npos) return "FP32";
    return "";
}

// ---------------------------------------------------------------- scanning

struct CacheEntry {
    uintmax_t bytes = 0;
    fs::file_time_type time{};
    ModelInfo info;
};

std::mutex g_cacheMutex;
std::unordered_map<std::wstring, CacheEntry> g_cache;

ModelInfo ReadFileInfo(const fs::path& file, Format format, const std::string& id, uintmax_t bytes) {
    ModelInfo info;
    info.id = id;
    info.file = file;
    info.format = format;
    info.bytes = bytes;
    switch (format) {
        case Format::ONNX: ApplyMeta(info, ReadOnnxMeta(file), "metadata"); break;
        case Format::OPENVINO: ApplyMeta(info, ReadOpenVinoMeta(file), "labels"); break;
        case Format::TENSORRT: ApplyMeta(info, ReadEngineMeta(file), "metadata"); break;
    }
    // Ultralytics export folders carry a metadata.yaml next to the model
    const fs::path yaml = file.parent_path() / "metadata.yaml";
    std::error_code ec;
    if (fs::is_regular_file(yaml, ec)) ApplyMeta(info, ReadMetadataYaml(yaml), "metadata.yaml");
    if (info.precision.empty()) info.precision = PrecisionFromName(Lower(ModelLoader::ToUtf8(file.stem())));
    return info;
}

bool IsSkippedDir(const fs::path& dir) {
    const std::string name = Lower(ModelLoader::ToUtf8(dir.filename()));
    return name.empty() || name[0] == '.' || name == "datasets" || name == "__pycache__" || name == "runs" ||
           name == "temp_synthetic" || name == "node_modules";
}

} // namespace

const char* ModelCatalog::FormatName(Format format) {
    switch (format) {
        case Format::OPENVINO: return "OpenVINO";
        case Format::TENSORRT: return "TensorRT";
        case Format::ONNX:
        default: return "ONNX";
    }
}

std::vector<std::string> ModelCatalog::ReadOnnxClasses(const fs::path& file) {
    const Meta meta = ReadOnnxMeta(file);
    auto it = meta.find("names");
    return it != meta.end() ? ParseNames(it->second) : std::vector<std::string>{};
}

std::vector<ModelInfo> ModelCatalog::Scan() {
    std::vector<ModelInfo> models;
    std::vector<std::pair<std::string, Format>> seen;  // (lower id, format): first folder wins, like the loader
    std::lock_guard<std::mutex> lock(g_cacheMutex);

    for (const fs::path& root : ModelLoader::SearchDirs()) {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) continue;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        int visited = 0;
        for (; !ec && it != end && visited < 20000; it.increment(ec), ++visited) {
            const fs::directory_entry& entry = *it;
            if (entry.is_directory(ec)) {
                if (it.depth() >= 3 || IsSkippedDir(entry.path())) it.disable_recursion_pending();
                continue;
            }
            const std::string ext = Lower(ModelLoader::ToUtf8(entry.path().extension()));
            Format format;
            if (ext == ".onnx") format = Format::ONNX;
            else if (ext == ".engine") format = Format::TENSORRT;
            else if (ext == ".xml") format = Format::OPENVINO;
            else continue;
            if (format == Format::OPENVINO) {
                fs::path bin = entry.path();
                bin.replace_extension(".bin");
                if (!fs::is_regular_file(bin, ec)) continue;
            }

            fs::path rel = fs::relative(entry.path(), root, ec);
            if (ec) continue;
            rel.replace_extension();
            std::string id = ModelLoader::ToUtf8(rel);
            std::replace(id.begin(), id.end(), '\\', '/');
            const std::string key = Lower(id);
            if (std::find(seen.begin(), seen.end(), std::make_pair(key, format)) != seen.end()) continue;
            seen.emplace_back(key, format);

            const uintmax_t bytes = entry.file_size(ec);
            const fs::file_time_type time = entry.last_write_time(ec);
            auto cached = g_cache.find(entry.path().native());
            if (cached == g_cache.end() || cached->second.bytes != bytes || cached->second.time != time) {
                CacheEntry ce;
                ce.bytes = bytes;
                ce.time = time;
                ce.info = ReadFileInfo(entry.path(), format, id, bytes);
                cached = g_cache.insert_or_assign(entry.path().native(), std::move(ce)).first;
            }
            ModelInfo info = cached->second.info;
            info.id = id;  // the same file can sit under several roots
            models.push_back(std::move(info));
        }
    }

    // TensorRT engines (and models without labels) get class names from an ONNX file of the same
    // name: same stem, or the same stem with another precision (valorant_int8 -> valorant_fp16).
    auto baseName = [](const fs::path& file) {
        std::string s = Lower(ModelLoader::ToUtf8(file.stem()));
        for (const char* suffix : {"_fp16", "_int8", "_fp32", "-fp16", "-int8", "-fp32"}) {
            if (s.ends_with(suffix)) return s.substr(0, s.size() - 6);
        }
        return s;
    };
    for (ModelInfo& m : models) {
        if (!m.classes.empty() && !m.description.empty()) continue;
        const std::string want = baseName(m.file);
        const ModelInfo* best = nullptr;
        for (const ModelInfo& o : models) {
            if (o.format != Format::ONNX || &o == &m || o.classes.empty() || baseName(o.file) != want) continue;
            if (!best || Lower(ModelLoader::ToUtf8(o.file.stem())) == Lower(ModelLoader::ToUtf8(m.file.stem()))) best = &o;
        }
        if (!best) continue;
        if (m.classes.empty()) {
            m.classes = best->classes;
            m.classesFrom = ModelLoader::ToUtf8(best->file.filename());
        }
        if (m.description.empty()) {
            m.description = best->description;
            m.architecture = best->architecture;
            m.dataset = best->dataset;
        }
        if (m.imageSize == 0) m.imageSize = best->imageSize;
    }

    std::sort(models.begin(), models.end(), [](const ModelInfo& a, const ModelInfo& b) {
        const std::string la = Lower(ModelLoader::ToUtf8(a.file.stem())), lb = Lower(ModelLoader::ToUtf8(b.file.stem()));
        if (la != lb) return la < lb;
        return static_cast<int>(a.format) < static_cast<int>(b.format);
    });
    return models;
}

} // namespace ObjectDetection
