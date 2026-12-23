#ifndef CONFIG_TYPES_H
#define CONFIG_TYPES_H

#include <string>
#include <vector>
#include <cstdint>
#include <mutex>

// Application configuration (plain C++ structs).

namespace config {

// Enums
enum class CaptureMode {
    DXGI = 1,
    NDI = 2,
    UDP = 3,
    CaptureCard = 4,
    WGC = 5,
    Teleport = 6
};

enum class DetectionMode {
    PixelSeek = 1,
    ObjectDetection = 2
};

enum class ModelName {
    V = 1,
    C = 2,
    AllGames = 3,
    CustomModel = 4,
    V_2 = 5,
    V_3 = 6
};

enum class ModelSide {
    T = 1,
    CT = 2,
    AllSides = 3,
};

enum class ColorSwap {
    Yellow = 1,
    Purple = 2,
    Red = 3
};

enum class Compute {
    FP16 = 1,
    INT8 = 2
};

enum class Backend {
    ONNX = 1,
    OpenVINO = 2,
    TensorRT = 3
};

enum class Device {
    CPU = 1,
    GPU = 2,
    NPU = 3
};

enum class ColorProfile {
    Red = 1,
    Yellow = 2,
    Purple = 3
};

enum class MagnetMode {
    AssaultRifle = 1,
    Rifle = 2,
    Silent = 3,
    TrueSilent = 4,
    RifleXTrueSilent = 5,
    AssaultRifleXTrueSilent = 6
};

enum class MagnetZone {
    Head = 1,
    Body = 2,
    Full = 3
};

enum class CommanderMode {
    COM = 0,
    NET = 1,
    Medius = 2
};

enum class CaptureCardColorFormat {
    NV12 = 0,
    MJPEG = 1
};


// Structs
struct SmoothAxis {
    float min = 0.0f;
    float max = 0.0f;

    bool operator==(const SmoothAxis&) const = default;
};

struct SmoothBooster {
    bool enabled = false;
    float short_range = 0.0f;
    float medium = 0.0f;
    float long_range = 0.0f;

    bool operator==(const SmoothBooster&) const = default;
};

struct Smooth {
    SmoothAxis x;
    SmoothAxis y;
    SmoothBooster booster;

    bool operator==(const Smooth&) const = default;
};

struct FovDynamic {
    bool enabled = false;
    std::string key;
    int32_t size = 0;

    bool operator==(const FovDynamic&) const = default;
};

struct Fov {
    int32_t size = 0;
    FovDynamic dynamic;

    bool operator==(const Fov&) const = default;
};

struct Offset {
    int32_t x = 0;
    int32_t y = 0;

    bool operator==(const Offset&) const = default;
};

struct Base {
    bool enabled = false;
    std::string key;
    Fov fov;
    Offset offset;
    Smooth smooth;

    bool operator==(const Base&) const = default;
};

struct Recoil {
    bool enabled = false;
    int32_t delay = 0;
    int32_t duration = 0;
    int32_t factor = 0;
    std::vector<int32_t> pattern;

    bool operator==(const Recoil&) const = default;
};

struct Track {
    Base base;
    bool toggle_mode = false;
    bool always_mode = false;

    bool operator==(const Track&) const = default;
};

struct Magnet {
    Base base;
    MagnetMode mode = MagnetMode::AssaultRifle;
    int32_t cooldown = 0;
    bool toggle_mode = false;
    bool always_mode = false;
    int32_t delay = 0;
    double sensitivity = 0.0;
    bool gay = false;
    int32_t sleep = 0;
    MagnetZone zone = MagnetZone::Head;
    int32_t duration = 0;

    bool operator==(const Magnet&) const = default;
};

struct Profile {
    std::string name;
    Recoil recoil;
    Track aim;
    Magnet flick;

    bool operator==(const Profile&) const = default;
};

struct CustomObject {
    int32_t id = 0;
    int32_t position = 0;

    bool operator==(const CustomObject&) const = default;
};

struct CustomModel {
    std::string path;     // model file relative to a models folder, without extension
    CustomObject head;    // first head / body class (kept for the old web format)
    CustomObject body;
    // What each class of the model means. The logic aims at head / body classes,
    // uses ability classes with their own confidence, and dodges flash classes.
    std::vector<int32_t> head_ids;
    std::vector<int32_t> body_ids;
    std::vector<int32_t> ability_ids;
    std::vector<int32_t> flash_ids;

    bool operator==(const CustomModel&) const = default;
};

struct Model {
    ModelName name = ModelName::V;
    ModelSide side = ModelSide::T;
    Compute mode = Compute::FP16;
    Backend backend = Backend::ONNX;
    Device device = Device::GPU;
    double min_confidence = 0.0;
    CustomModel custom;
    ColorSwap color_swap = ColorSwap::Yellow;
    double ability_min_confidence = 0.0;
    double flash_min_confidence = 0.0;
    float in_game_sensitivity = 0.0f;

    bool operator==(const Model&) const = default;
};

struct Mode {
    DetectionMode type = DetectionMode::ObjectDetection;
    Model model;
    ColorProfile color_profile = ColorProfile::Red;

    bool operator==(const Mode&) const = default;
};

struct UDPInner {
    std::string uri;
    int32_t offset_x = 0;
    int32_t offset_y = 0;

    bool operator==(const UDPInner&) const = default;
};

struct NDIInner {
    int32_t offset_x = 0;
    int32_t offset_y = 0;

    bool operator==(const NDIInner&) const = default;
};

struct TeleportInner {
    std::string host;  // only accept this sender's IPv4 address; empty = any
    int32_t offset_x = 0;
    int32_t offset_y = 0;

    bool operator==(const TeleportInner&) const = default;
};

struct CaptureCardInner {
    int32_t width = 0;
    int32_t height = 0;
    CaptureCardColorFormat color_format = CaptureCardColorFormat::NV12;

    bool operator==(const CaptureCardInner&) const = default;
};

struct WGCInner {
    bool disable_border = true;

    bool operator==(const WGCInner&) const = default;
};

struct Capture {
    int32_t size = 0;
    CaptureMode mode = CaptureMode::DXGI;
    UDPInner udp;
    NDIInner ndi;
    TeleportInner teleport;
    CaptureCardInner capture_card;
    WGCInner wgc;

    bool operator==(const Capture&) const = default;
};

struct Monitor {
    int32_t height = 0;
    int32_t width = 0;

    bool operator==(const Monitor&) const = default;
};

struct Commander {
    CommanderMode mode = CommanderMode::COM;
    std::string ip;
    int32_t port = 0;
    std::string uuid;
    bool no_mask = false;

    bool operator==(const Commander&) const = default;
};

struct ABCurves {
    bool enabled = false;
    std::string blob_path = "renderer_global_h80.bin";
    int32_t observe_ticks = 256;
    float strength = 1.0f;
    int32_t tick_rate_us = 1000;
    bool dodge_humanize = false;

    bool operator==(const ABCurves&) const = default;
};

struct RemoteConfig {
    Capture capture;
    Mode mode;
    std::vector<Profile> profiles;
    Monitor monitor;
    Commander commander;
    ABCurves abcurves;

    bool operator==(const RemoteConfig&) const = default;
};

// Thread-safe holder for the active RemoteConfig. Access() returns a guard
// that holds the lock for as long as it lives.
class SharedConfig {
public:
    class Accessor {
    public:
        explicit Accessor(const SharedConfig& parent)
            : lock_(parent.mutex_), cfg_(&parent.config_) {}

        Accessor(const Accessor&) = delete;
        Accessor& operator=(const Accessor&) = delete;

        RemoteConfig* operator->() { return cfg_; }
        RemoteConfig& operator*() { return *cfg_; }
        const RemoteConfig* operator->() const { return cfg_; }
        const RemoteConfig& operator*() const { return *cfg_; }

    private:
        std::unique_lock<std::mutex> lock_;
        RemoteConfig* cfg_;
    };

    void Store(const RemoteConfig& cfg) {
        std::lock_guard<std::mutex> lock(mutex_);
        config_ = cfg;
        loaded_ = true;
    }

    Accessor Access() const { return Accessor(*this); }

    bool IsLoaded() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return loaded_;
    }

private:
    mutable std::mutex mutex_;
    mutable RemoteConfig config_;
    bool loaded_ = false;
};

} // namespace config

#endif // CONFIG_TYPES_H