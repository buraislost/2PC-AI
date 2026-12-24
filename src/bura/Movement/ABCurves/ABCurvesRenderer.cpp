#include "ABCurvesRenderer.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// ---- ABCurves C99 runtime header ----
// These are from the ABCurves repository: runtime/c/include/
// Place them in a reachable include path (or this directory).
//
// If the C99 runtime is not yet integrated, the stub below compiles
// but does nothing — replace it once the .c/.h files are in place.

#if __has_include("abc_online.h")
    #define ABCURVES_AVAILABLE 1
    extern "C" {
        #include "abc_online.h"
    }
#else
    #define ABCURVES_AVAILABLE 0
    // Stub sizes so the wrapper compiles without the C sources
    #define ABC_ONLINE_BLOB_BYTES 44484
    static inline size_t abc_online_model_size()    { return 256; }
    static inline size_t abc_online_renderer_size()  { return 4096; }
    static inline size_t abc_online_report_size()    { return 4; }
#endif

namespace abcurves {

ABCurvesRenderer::ABCurvesRenderer() = default;
ABCurvesRenderer::~ABCurvesRenderer() = default;

bool ABCurvesRenderer::Init(const std::string& blobPath) {
    std::lock_guard<std::mutex> lock(mutex_);

    // Resolve relative paths against the executable directory (not the working directory)
    std::filesystem::path resolved(blobPath);
    if (resolved.is_relative()) {
        wchar_t exePath[MAX_PATH] = {};
        const DWORD n = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            resolved = std::filesystem::path(exePath).parent_path() / resolved;
        }
    }

    // Read the blob file
    std::ifstream file(resolved, std::ios::binary | std::ios::ate);
    if (!file.is_open()) return false;

    const auto size = file.tellg();
    if (size != ABC_ONLINE_BLOB_BYTES) return false;

    blobData_.resize(static_cast<size_t>(size));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(blobData_.data()), size);
    if (!file) return false;

#if ABCURVES_AVAILABLE
    // Allocate model and renderer
    modelBuf_.resize(abc_online_model_size());
    rendererBuf_.resize(abc_online_renderer_size());
    eventBuf_.resize(abc_online_renderer_size());

    auto* model = reinterpret_cast<abc_online_model_t*>(modelBuf_.data());
    if (abc_online_model_init(model, blobData_.data(), blobData_.size()) != 0) {
        return false;
    }

    auto* renderer = reinterpret_cast<abc_online_renderer_t*>(rendererBuf_.data());
    abc_online_reset(renderer, model);
#endif

    observeCount_ = 0;
    ready_ = true;
    return true;
}

void ABCurvesRenderer::ObserveRaw(int dx, int dy) {
    if (!ready_) return;
    std::lock_guard<std::mutex> lock(mutex_);

#if ABCURVES_AVAILABLE
    auto* renderer = reinterpret_cast<abc_online_renderer_t*>(rendererBuf_.data());
    abc_online_observe_raw(renderer, dx, dy);
#endif

    observeCount_++;
}

void ABCurvesRenderer::BeginEvent(uint64_t seed) {
    if (!ready_) return;
    std::lock_guard<std::mutex> lock(mutex_);

    // Copy the template renderer (with its observed profile) into the event buffer
    std::memcpy(eventBuf_.data(), rendererBuf_.data(), rendererBuf_.size());

#if ABCURVES_AVAILABLE
    if (seed == 0) {
        std::random_device rd;
        seed = static_cast<uint64_t>(rd()) << 32 | rd();
    }
    auto* event = reinterpret_cast<abc_online_renderer_t*>(eventBuf_.data());
    abc_online_begin(event, seed);
#endif
}

HumanizedReport ABCurvesRenderer::Step(int32_t smoothDxQ16, int32_t smoothDyQ16) {
    HumanizedReport report{};
    if (!ready_) return report;
    std::lock_guard<std::mutex> lock(mutex_);

#if ABCURVES_AVAILABLE
    auto* event = reinterpret_cast<abc_online_renderer_t*>(eventBuf_.data());
    abc_fixed_report_t raw{};
    abc_online_step(event, smoothDxQ16, smoothDyQ16, &raw);
    report.dx = raw.dx;
    report.dy = raw.dy;
#else
    // Passthrough when runtime not available — just convert Q16 to int
    report.dx = static_cast<int16_t>(smoothDxQ16 >> 16);
    report.dy = static_cast<int16_t>(smoothDyQ16 >> 16);
#endif

    return report;
}

void ABCurvesRenderer::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    observeCount_ = 0;

#if ABCURVES_AVAILABLE
    if (ready_) {
        auto* model    = reinterpret_cast<abc_online_model_t*>(modelBuf_.data());
        auto* renderer = reinterpret_cast<abc_online_renderer_t*>(rendererBuf_.data());
        abc_online_reset(renderer, model);
    }
#endif
}

} // namespace abcurves
