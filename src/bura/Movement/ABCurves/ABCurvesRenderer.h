#pragma once

// C++ wrapper around the ABCurves C99 runtime renderer.
// Humanizes raw mouse deltas into natural-looking movement reports.
//
// Setup:
//   1. Place the ABCurves C99 runtime sources in this directory:
//      - abc_online.h, abc_w5_stream.h, abc_fixed.h          (include/)
//      - abc_online.c, abc_fixed.c, abc_w5_stream.c           (src/)
//      - abc_fixed_internal.h, abc_fixed_000..006.inc          (src/abc_fixed_parts/)
//   2. Place renderer_global_h80.bin (44484 bytes) next to the executable.
//
// The renderer is a *post-processor*: it takes the smoothed dx/dy from the
// existing aim pipeline and outputs humanized per-tick mouse reports.

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

typedef struct abc_online_model abc_online_model_t;
typedef struct abc_online_renderer abc_online_renderer_t;

namespace abcurves {

struct ABCurvesConfig {
    bool enabled = false;
    std::string blob_path = "renderer_global_h80.bin";
    int   observe_ticks   = 256;    // raw ticks fed before first event
    float strength        = 1.0f;   // 0.0 = bypass, 1.0 = full humanization

    bool operator==(const ABCurvesConfig&) const = default;
};

struct HumanizedReport {
    int16_t dx = 0;
    int16_t dy = 0;
};

class ABCurvesRenderer {
public:
    ABCurvesRenderer();
    ~ABCurvesRenderer();

    // Load the blob file. Returns false on failure (file missing / wrong size).
    bool Init(const std::string& blobPath);
    bool IsReady() const { return ready_; }
    // Drop the loaded blob (e.g. before loading a different file).
    void Unload() { std::lock_guard<std::mutex> lock(mutex_); ready_ = false; observeCount_ = 0; }

    // Feed a raw mouse observation (call during idle / normal mouse use).
    // Must feed observe_ticks before humanization produces meaningful output.
    void ObserveRaw(int dx, int dy);

    // Begin a new aim event (e.g. target acquired). Call once per engagement.
    void BeginEvent(uint64_t seed = 0);

    // Humanize one tick of movement. Input is the smoothed aim delta (Q16 fixed-point).
    // Returns the humanized output delta in real mouse counts.
    HumanizedReport Step(int32_t smoothDxQ16, int32_t smoothDyQ16);

    // Reset to initial state (target lost, etc.)
    void Reset();

    // Convert float delta to Q16 fixed-point (multiply by 65536)
    static int32_t ToQ16(float v) { return static_cast<int32_t>(v * 65536.0f); }

    int ObservationCount() const { return observeCount_; }

private:
    bool ready_ = false;
    int  observeCount_ = 0;

    std::vector<uint8_t> blobData_;

    // Opaque C runtime allocations â€” stored as raw byte buffers
    std::vector<uint8_t> modelBuf_;
    std::vector<uint8_t> rendererBuf_;    // template renderer (observed profile)
    std::vector<uint8_t> eventBuf_;       // per-event copy

    mutable std::mutex mutex_;
};

} // namespace abcurves
