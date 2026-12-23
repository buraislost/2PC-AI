#include "ConfigFile.h"

#include <algorithm>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace config {

// ---------------------------------------------------------------- enums (stored as readable strings)
// Spellings match the old web config (cheetah) so its exported JSON loads as is.
// The first entry for a value is what gets written; later entries are accepted on load
// (the lowercase ones come from earlier builds of this app).
NLOHMANN_JSON_SERIALIZE_ENUM(CaptureMode, {
    {CaptureMode::DXGI, "DXGI"}, {CaptureMode::NDI, "NDI"}, {CaptureMode::UDP, "UDP"},
    {CaptureMode::CaptureCard, "CaptureCard"}, {CaptureMode::WGC, "WGC"}, {CaptureMode::Teleport, "Teleport"},
    {CaptureMode::DXGI, "dxgi"}, {CaptureMode::NDI, "ndi"}, {CaptureMode::UDP, "udp"},
    {CaptureMode::CaptureCard, "capture_card"}, {CaptureMode::WGC, "wgc"}, {CaptureMode::Teleport, "teleport"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(DetectionMode, {
    {DetectionMode::PixelSeek, "PixelSeek"}, {DetectionMode::ObjectDetection, "ObjectDetection"},
    {DetectionMode::PixelSeek, "pixel_seek"}, {DetectionMode::ObjectDetection, "object_detection"},
})
// Web: V = optimized 192, V_2 = optimized 256, V_3 = accuracy 256, V_4 = accuracy + flash 640.
// This client knows three Valorant models; V_4 loads as V_3 (the one with flash classes).
NLOHMANN_JSON_SERIALIZE_ENUM(ModelName, {
    {ModelName::V, "V"}, {ModelName::V_2, "V_2"}, {ModelName::V_3, "V_3"}, {ModelName::C, "CS2"},
    {ModelName::AllGames, "AllGames"}, {ModelName::CustomModel, "CustomModel"},
    {ModelName::V_3, "V_4"}, {ModelName::C, "C"},
    {ModelName::V, "valorant"}, {ModelName::C, "cs2"}, {ModelName::AllGames, "all_games"},
    {ModelName::CustomModel, "custom"}, {ModelName::V_2, "valorant_heavy"}, {ModelName::V_3, "valorant_dupa_heavy"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(ModelSide, {
    {ModelSide::AllSides, "AllSides"}, {ModelSide::T, "T"}, {ModelSide::CT, "CT"},
    {ModelSide::T, "t"}, {ModelSide::CT, "ct"}, {ModelSide::AllSides, "all"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(ColorSwap, {
    {ColorSwap::Yellow, "Yellow"}, {ColorSwap::Purple, "Purple"}, {ColorSwap::Red, "Red"},
    {ColorSwap::Yellow, "yellow"}, {ColorSwap::Purple, "purple"}, {ColorSwap::Red, "red"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(Compute, {
    {Compute::FP16, "FP16"}, {Compute::INT8, "INT8"},
    {Compute::FP16, "fp16"}, {Compute::INT8, "int8"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(Backend, {
    {Backend::ONNX, "ONNX"}, {Backend::OpenVINO, "OpenVINO"}, {Backend::TensorRT, "TensorRT"},
    {Backend::ONNX, "onnx"}, {Backend::OpenVINO, "openvino"}, {Backend::TensorRT, "tensorrt"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(Device, {
    {Device::GPU, "GPU"}, {Device::CPU, "CPU"}, {Device::NPU, "NPU"},
    {Device::CPU, "cpu"}, {Device::GPU, "gpu"}, {Device::NPU, "npu"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(ColorProfile, {
    {ColorProfile::Red, "Red"}, {ColorProfile::Yellow, "Yellow"}, {ColorProfile::Purple, "Purple"},
    {ColorProfile::Red, "red"}, {ColorProfile::Yellow, "yellow"}, {ColorProfile::Purple, "purple"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(MagnetMode, {
    {MagnetMode::Rifle, "Rifle"}, {MagnetMode::AssaultRifle, "AssaultRifle"}, {MagnetMode::Silent, "Silent"},
    {MagnetMode::TrueSilent, "TrueSilent"}, {MagnetMode::RifleXTrueSilent, "RifleXTrueSilent"},
    {MagnetMode::AssaultRifleXTrueSilent, "AssaultRifleXTrueSilent"},
    {MagnetMode::AssaultRifle, "assault_rifle"}, {MagnetMode::Rifle, "rifle"}, {MagnetMode::Silent, "silent"},
    {MagnetMode::TrueSilent, "true_silent"}, {MagnetMode::RifleXTrueSilent, "rifle_x_true_silent"},
    {MagnetMode::AssaultRifleXTrueSilent, "assault_rifle_x_true_silent"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(MagnetZone, {
    {MagnetZone::Full, "Full"}, {MagnetZone::Head, "Head"}, {MagnetZone::Body, "Body"},
    {MagnetZone::Head, "head"}, {MagnetZone::Body, "body"}, {MagnetZone::Full, "full"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(CommanderMode, {
    {CommanderMode::COM, "COM"}, {CommanderMode::NET, "NET"}, {CommanderMode::Medius, "Medius"},
    {CommanderMode::COM, "com"}, {CommanderMode::NET, "net"}, {CommanderMode::Medius, "medius"},
})
NLOHMANN_JSON_SERIALIZE_ENUM(CaptureCardColorFormat, {
    {CaptureCardColorFormat::NV12, "NV12"}, {CaptureCardColorFormat::MJPEG, "MJPEG"},
    {CaptureCardColorFormat::NV12, "nv12"}, {CaptureCardColorFormat::MJPEG, "mjpeg"},
})

// ---------------------------------------------------------------- structs (missing keys keep defaults)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SmoothAxis, min, max)

// Booster keys are "short" / "medium" / "long" (web format); "short_range" / "long_range"
// from earlier builds still load and win when present.
static void to_json(nlohmann::json& j, const SmoothBooster& b) {
    j = nlohmann::json{{"enabled", b.enabled}, {"short", b.short_range}, {"medium", b.medium}, {"long", b.long_range}};
}
static void from_json(const nlohmann::json& j, SmoothBooster& b) {
    auto read = [&](const char* key, const char* legacy, float& out) {
        if (auto it = j.find(legacy); it != j.end() && it->is_number()) out = it->get<float>();
        else if (auto it2 = j.find(key); it2 != j.end() && it2->is_number()) out = it2->get<float>();
    };
    if (auto it = j.find("enabled"); it != j.end() && it->is_boolean()) b.enabled = it->get<bool>();
    read("short", "short_range", b.short_range);
    read("medium", "medium", b.medium);
    read("long", "long_range", b.long_range);
}NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Smooth, x, y, booster)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(FovDynamic, enabled, key, size)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Fov, size, dynamic)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Offset, x, y)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Base, enabled, key, fov, offset, smooth)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Recoil, enabled, delay, duration, factor, pattern)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Track, base, toggle_mode, always_mode)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Magnet, base, mode, cooldown, toggle_mode, always_mode, delay,
                                                sensitivity, gay, sleep, zone, duration)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Profile, name, recoil, aim, flick)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(CustomObject, id, position)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(CustomModel, path, head, body, head_ids, body_ids, ability_ids, flash_ids)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Model, name, side, mode, backend, device, min_confidence, custom,
                                                color_swap, ability_min_confidence, flash_min_confidence,
                                                in_game_sensitivity)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Mode, type, model, color_profile)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(UDPInner, uri, offset_x, offset_y)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(NDIInner, offset_x, offset_y)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(TeleportInner, host, offset_x, offset_y)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(CaptureCardInner, width, height, color_format)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(WGCInner, disable_border)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Capture, size, mode, udp, ndi, teleport, capture_card, wgc)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Monitor, height, width)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Commander, mode, ip, port, uuid, no_mask)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ABCurves, enabled, blob_path, observe_ticks, strength, tick_rate_us, dodge_humanize)

// RemoteConfig is written by hand so the file carries a version and an empty
// profile list never loads. (Missing keys are filled in by LoadConfigFile,
// which merges the file onto the serialized defaults.)
static void to_json(nlohmann::json& j, const RemoteConfig& c) {
    j = nlohmann::json{
        {"version", 1},
        {"capture", c.capture},
        {"mode", c.mode},
        {"profiles", c.profiles},
        {"monitor", c.monitor},
        {"commander", c.commander},
        {"abcurves", c.abcurves},
    };
}

static void from_json(const nlohmann::json& j, RemoteConfig& c) {
    if (auto it = j.find("capture"); it != j.end()) it->get_to(c.capture);
    if (auto it = j.find("mode"); it != j.end()) it->get_to(c.mode);
    if (auto it = j.find("monitor"); it != j.end()) it->get_to(c.monitor);
    if (auto it = j.find("commander"); it != j.end()) it->get_to(c.commander);
    if (auto it = j.find("profiles"); it != j.end()) {
        std::vector<Profile> profiles = it->get<std::vector<Profile>>();
        if (!profiles.empty()) c.profiles = std::move(profiles);
    }
    if (c.profiles.empty()) c.profiles.push_back(DefaultProfile());
    if (auto it = j.find("abcurves"); it != j.end()) it->get_to(c.abcurves);
}

// ---------------------------------------------------------------- defaults

Profile DefaultProfile() {
    Profile p;
    p.name = "Default";

    p.aim.base.enabled = false;
    p.aim.base.key = "x2";
    p.aim.base.fov.size = 100;
    p.aim.base.fov.dynamic.size = 50;
    p.aim.base.smooth.x = {2.0f, 4.0f};
    p.aim.base.smooth.y = {2.0f, 4.0f};
    p.aim.base.smooth.booster = {false, 1.0f, 1.5f, 2.0f};

    p.flick.base.enabled = false;
    p.flick.base.key = "x1";
    p.flick.base.fov.size = 60;
    p.flick.base.fov.dynamic.size = 30;
    p.flick.base.smooth.x = {1.0f, 1.0f};
    p.flick.base.smooth.y = {1.0f, 1.0f};
    p.flick.base.smooth.booster = {false, 1.0f, 1.5f, 2.0f};
    p.flick.cooldown = 150;
    p.flick.sensitivity = 1.0;

    p.recoil.enabled = false;
    p.recoil.factor = 100;
    return p;
}

RemoteConfig DefaultConfig() {
    RemoteConfig c;
    c.capture.size = 320;
    c.capture.mode = CaptureMode::DXGI;
    c.capture.capture_card = {1920, 1080, CaptureCardColorFormat::NV12};

    c.mode.type = DetectionMode::ObjectDetection;
    c.mode.model.name = ModelName::CustomModel;  // models are picked from the models folder
    c.mode.model.side = ModelSide::AllSides;
    c.mode.model.mode = Compute::FP16;
    c.mode.model.backend = Backend::ONNX;
    c.mode.model.device = Device::GPU;
    c.mode.model.min_confidence = 0.5;
    c.mode.model.ability_min_confidence = 0.5;
    c.mode.model.flash_min_confidence = 0.5;
    c.mode.model.in_game_sensitivity = 1.0f;
    c.mode.color_profile = ColorProfile::Red;

    c.monitor.width = GetSystemMetrics(SM_CXSCREEN);
    c.monitor.height = GetSystemMetrics(SM_CYSCREEN);

    c.commander.mode = CommanderMode::COM;
    c.commander.port = 8888;

    c.profiles.push_back(DefaultProfile());
    return c;
}

void NormalizeModel(Model& m) {
    CustomModel& cm = m.custom;
    if (m.name != ModelName::CustomModel) {
        // Built-in model from older configs -> the same file as a custom model, with its classes.
        const char* base = "valorant";
        switch (m.name) {
            case ModelName::V: base = "valorant"; break;
            case ModelName::V_2: base = "valorant_heavy"; break;
            case ModelName::V_3: base = "valorant_dupa_heavy"; break;
            case ModelName::C: base = "cs2"; break;
            case ModelName::AllGames: base = "all_games"; break;
            default: break;
        }
        const bool int8 = m.mode == Compute::INT8 && m.name != ModelName::AllGames;
        cm.path = std::string(base) + (int8 ? "_int8" : "_fp16");
        cm.head_ids.clear();
        cm.body_ids.clear();
        cm.ability_ids.clear();
        cm.flash_ids.clear();
        switch (m.name) {
            case ModelName::AllGames:
                cm.body_ids = {0};
                cm.head_ids = {7};
                break;
            case ModelName::C:  // c, ch, t, th
                if (m.side == ModelSide::CT) {
                    cm.body_ids = {0};
                    cm.head_ids = {1};
                } else if (m.side == ModelSide::T) {
                    cm.body_ids = {2};
                    cm.head_ids = {3};
                } else {
                    cm.body_ids = {0, 2};
                    cm.head_ids = {1, 3};
                }
                break;
            default:  // body, head, tm, ability, flash
                cm.body_ids = {0};
                cm.head_ids = {1};
                cm.ability_ids = {3};
                if (m.name == ModelName::V_3) cm.flash_ids = {4};
                break;
        }
        m.name = ModelName::CustomModel;
    }
    // Configs saved before flash support: the V_3 model has flash at class 4.
    if (cm.flash_ids.empty() && cm.path.find("valorant_dupa_heavy") != std::string::npos) {
        cm.flash_ids = {4};
    }
    // Custom models from the web only had one head / body id.
    if (cm.head_ids.empty() && cm.body_ids.empty() && !cm.path.empty()) {
        cm.head_ids = {cm.head.id};
        if (cm.body.id != cm.head.id) cm.body_ids = {cm.body.id};
    }
    if (!cm.head_ids.empty()) cm.head.id = cm.head_ids.front();
    if (!cm.body_ids.empty()) cm.body.id = cm.body_ids.front();
}

// Keeps hand-edited values inside the ranges the settings pages allow.
static void ClampConfig(RemoteConfig& c) {
    c.capture.size = std::clamp(c.capture.size, 64, 1024);
    for (int32_t* offset : {&c.capture.udp.offset_x, &c.capture.udp.offset_y, &c.capture.ndi.offset_x,
                            &c.capture.ndi.offset_y, &c.capture.teleport.offset_x, &c.capture.teleport.offset_y}) {
        *offset = std::clamp(*offset, 0, 4096);
    }
    c.commander.port = std::clamp(c.commander.port, 1, 65535);
}

// ---------------------------------------------------------------- files

std::filesystem::path DefaultConfigPath() {
    wchar_t exePath[MAX_PATH];
    const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return std::filesystem::path("config.json");
    }
    return std::filesystem::path(exePath).parent_path() / "config.json";
}

bool LoadConfigFile(const std::filesystem::path& path, RemoteConfig& out, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot open " + path.string();
        return false;
    }
    try {
        nlohmann::json j = nlohmann::json::parse(file, nullptr, true, /*ignore_comments=*/true);
        if (!j.is_object()) {
            error = "top level is not a JSON object";
            return false;
        }
        // Fill keys the file doesn't have from the defaults (each profile
        // from DefaultProfile()), so older or hand-written files still load.
        if (auto it = j.find("profiles"); it != j.end() && it->is_array()) {
            for (auto& p : *it) {
                nlohmann::json filled = DefaultProfile();
                filled.merge_patch(p);
                p = std::move(filled);
            }
        }
        nlohmann::json merged = DefaultConfig();
        merged.merge_patch(j);
        out = merged.get<RemoteConfig>();
        NormalizeModel(out.mode.model);
        ClampConfig(out);
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

bool SaveConfigFile(const std::filesystem::path& path, const RemoteConfig& cfg, std::string& error) {
    try {
        const std::string text = nlohmann::json(cfg).dump(2);
        std::filesystem::path tmp = path;
        tmp += ".tmp";
        {
            std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
            if (!file) {
                error = "cannot write " + tmp.string();
                return false;
            }
            file << text << '\n';
            if (!file) {
                error = "write failed: " + tmp.string();
                return false;
            }
        }
        std::filesystem::rename(tmp, path);
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

} // namespace config
