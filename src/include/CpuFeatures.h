#ifndef CPU_FEATURES_H
#define CPU_FEATURES_H

#include <cstdint>

namespace SimdDetection {

// SIMD optimization levels (for fast runtime dispatch)
enum class SimdLevel {
    SCALAR,   // No SIMD support or fallback
    SSE41,    // SSE 4.1
    AVX2,     // AVX2 (includes SSE4.1)
    AVX512    // AVX-512 (includes AVX2 and SSE4.1)
};

// CPU feature detection results
struct Features {
    bool sse41;      // SSE4.1 support
    bool avx2;       // AVX2 support
    bool avx512f;    // AVX-512 Foundation support
    bool f16c;       // F16C (FP16 conversion) support
    bool fma;        // FMA (Fused Multiply-Add) support
};

// CPU feature detection singleton
class Detector {
public:
    // Get singleton instance with cached CPU features
    static const Features& Get() {
        static Features features = DetectFeatures();
        return features;
    }

    // Check individual features (inline for zero overhead)
    static inline bool HasSSE41()   { return Get().sse41; }
    static inline bool HasAVX2()    { return Get().avx2; }
    static inline bool HasAVX512F() { return Get().avx512f; }
    static inline bool HasF16C()    { return Get().f16c; }
    static inline bool HasFMA()     { return Get().fma; }

    // Get best SIMD level (for cached dispatch)
    static inline SimdLevel GetSimdLevel() {
        const auto& features = Get();
        if (features.avx512f) return SimdLevel::AVX512;
        if (features.avx2) return SimdLevel::AVX2;
        if (features.sse41) return SimdLevel::SSE41;
        return SimdLevel::SCALAR;
    }

private:
    // Detect CPU features at runtime using CPUID instruction
    static Features DetectFeatures();

    // CPUID wrapper for cross-platform support
    static void RunCPUID(uint32_t eax, uint32_t ecx, uint32_t* regs);
};

// Implementation details
#ifdef _MSC_VER
    #include <intrin.h>
#else
    #include <cpuid.h>
#endif

inline void Detector::RunCPUID(uint32_t eax, uint32_t ecx, uint32_t* regs) {
#ifdef _MSC_VER
    // MSVC intrinsic
    __cpuidex(reinterpret_cast<int*>(regs), static_cast<int>(eax), static_cast<int>(ecx));
#else
    // GCC/Clang intrinsic
    __cpuid_count(eax, ecx, regs[0], regs[1], regs[2], regs[3]);
#endif
}

inline Features Detector::DetectFeatures() {
    Features features = {};
    uint32_t regs[4];

    // Check if CPUID is available (EAX=0 for max supported function)
    RunCPUID(0, 0, regs);
    uint32_t maxFunctionId = regs[0];

    if (maxFunctionId >= 1) {
        // EAX=1: Processor Info and Feature Bits
        RunCPUID(1, 0, regs);
        // ECX register (regs[2]) contains feature flags
        features.sse41 = (regs[2] & (1 << 19)) != 0;  // SSE4.1 bit
        features.f16c  = (regs[2] & (1 << 29)) != 0;  // F16C bit
        features.fma   = (regs[2] & (1 << 12)) != 0;  // FMA bit
    }

    if (maxFunctionId >= 7) {
        // EAX=7, ECX=0: Extended Features
        RunCPUID(7, 0, regs);
        // EBX register (regs[1]) contains extended feature flags
        features.avx2    = (regs[1] & (1 << 5)) != 0;   // AVX2 bit
        features.avx512f = (regs[1] & (1 << 16)) != 0;  // AVX-512F bit
    }

    return features;
}

} // namespace SimdDetection

#endif // CPU_FEATURES_H