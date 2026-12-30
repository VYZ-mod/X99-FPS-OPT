#include "../core/shadercpu_engine.hpp"
#include "../core/shadercpu_r8_native.hpp"
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

using namespace shadercpu;
using namespace shadercpu::r7;
using namespace shadercpu::r8;

static double benchNative(NativeFmaFn fn, const float* in, float* out, std::size_t n, const float* params, int reps) {
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < reps; ++i) fn(in, out, n, params);
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / reps;
}

static void verifyEquivalence(NativeFmaFn fn, const float* in, std::vector<float>& out, std::size_t n, float a, float b) {
    const float params[2] = {a, b};
    std::vector<float> ref(n);
    execFmaAffineScalar(in, ref.data(), n, a, b);
    out.assign(n, 0.0f);
    fn(in, out.data(), n, params);
    double maxDiff = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        maxDiff = std::max(maxDiff, static_cast<double>(std::fabs(ref[i] - out[i])));
    }
    assert(maxDiff < 1e-4);
}

int main(int argc, char** argv) {
    const auto hw = detectHardware();
    const auto isa = v75::detectIsaCapabilities();
    const auto backend = detectArchBackend(hw, isa);
    const AbiTarget abi = hostAbiTarget();

    WorkloadIR ir{WorkloadOp::FmaAffine, 1.0005f, 0.001f, -1.0f, 1.0f, 0.0f, 256u};
    const std::uint64_t irHash = canonicalizeIrHash(ir);
    const v75::IsaTarget bestIsa = selectSafeIsaTarget(backend, v75::IsaTarget::AVX2_FMA);

    // 2-process persistence proof mode:
    //   --phase=write <path>  -> Cold cache MISS, emits real machine code, saves SHCC v2
    //   --phase=read  <path>  -> New process, loads SHCC v2, NEVER emits, HIT & executes!
    if (argc == 3 && std::string(argv[1]) == "--phase=write") {
        const std::string path = argv[2];
        NativeArtifactCacheV2 cache;
        NativeArtifactEntry e{};
        std::string reason;
        assert(cache.lookup(irHash, backend, bestIsa, abi, e, reason) == CacheLookupStatus::Miss);

        const auto tC0 = std::chrono::steady_clock::now();
        auto code = emitFmaAffineNativeX64(bestIsa, abi);
        const double compileUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - tC0).count();
        assert(!code.empty() && code.back() == 0xC3);

        e.ir_hash = irHash;
        e.backend_hash = backend.backend_key_hash;
        e.required_isa = static_cast<std::uint8_t>(bestIsa);
        e.abi = static_cast<std::uint8_t>(abi);
        e.code_crc32 = shadercpu::crc32(code.data(), code.size());
        e.code_fnv64 = computeCodeFnv64(code);
        e.code = std::move(code);
        cache.store(e);

        std::string err;
        assert(cache.saveToFile(path, err));
        std::printf("[WRITE] MISS->COMPILED %zu bytes in %.2fus -> saved %s\n",
                    cache.totalCodeBytes(), compileUs, path.c_str());
        return 0;
    }

    if (argc == 3 && std::string(argv[1]) == "--phase=read") {
        const std::string path = argv[2];
        NativeArtifactCacheV2 cache;
        std::string err;
        const auto tL0 = std::chrono::steady_clock::now();
        assert(cache.loadFromFile(path, err));
        const double loadUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - tL0).count();

        NativeArtifactEntry e{};
        std::string reason;
        assert(cache.lookup(irHash, backend, bestIsa, abi, e, reason) == CacheLookupStatus::Hit);

        ExecutableCodeBuffer exec;
        assert(exec.loadWx(e.code, err));
        auto fn = exec.as<NativeFmaFn>();
        assert(fn != nullptr);

        std::vector<float> in(1024), out(1024);
        for (std::size_t i = 0; i < in.size(); ++i) in[i] = static_cast<float>(i) * 0.125f - 50.0f;
        verifyEquivalence(fn, in.data(), out, in.size(), ir.param_a, ir.param_b);
        std::printf("[READ] WARM CACHE HIT (no recompile) %zu bytes loaded in %.2fus, verified OK\n",
                    e.code.size(), loadUs);
        return 0;
    }

    // Standard full suite
    std::vector<float> in(131072), out(131072);
    for (std::size_t i = 0; i < in.size(); ++i) {
        in[i] = static_cast<float>((static_cast<int>(i % 2000) - 1000)) * 0.005f;
    }

    // 1. Emit & verify SSE2 native machine code
    std::string err;
    auto sseCode = emitFmaAffineNativeX64(v75::IsaTarget::SSE2, abi);
    assert(!sseCode.empty() && sseCode.back() == 0xC3);
    ExecutableCodeBuffer sseExec;
    assert(sseExec.loadWx(sseCode, err));
    auto sseFn = sseExec.as<NativeFmaFn>();
    for (std::size_t sz : {std::size_t(0), std::size_t(1), std::size_t(3), std::size_t(4), std::size_t(7), std::size_t(15), std::size_t(1024), std::size_t(131072)}) {
        verifyEquivalence(sseFn, in.data(), out, sz, ir.param_a, ir.param_b);
    }

    // 2. Emit & verify AVX2+FMA native machine code (when supported)
    double avxUs = 0.0;
    const float params[2] = {ir.param_a, ir.param_b};
    if (bestIsa == v75::IsaTarget::AVX2_FMA) {
        auto avxCode = emitFmaAffineNativeX64(v75::IsaTarget::AVX2_FMA, abi);
        assert(!avxCode.empty() && avxCode.back() == 0xC3);
        // Verify vzeroupper (C5 F8 77) is emitted inside AVX2 kernel
        bool hasVzeroupper = false;
        for (std::size_t i = 0; i + 2 < avxCode.size(); ++i) {
            if (avxCode[i] == 0xC5 && avxCode[i + 1] == 0xF8 && avxCode[i + 2] == 0x77) {
                hasVzeroupper = true;
                break;
            }
        }
        assert(hasVzeroupper);
        ExecutableCodeBuffer avxExec;
        assert(avxExec.loadWx(avxCode, err));
        auto avxFn = avxExec.as<NativeFmaFn>();
        for (std::size_t sz : {std::size_t(0), std::size_t(1), std::size_t(7), std::size_t(8), std::size_t(15), std::size_t(16), std::size_t(1024), std::size_t(131072)}) {
            verifyEquivalence(avxFn, in.data(), out, sz, ir.param_a, ir.param_b);
        }
        avxUs = benchNative(avxFn, in.data(), out.data(), in.size(), params, 200);
    }

    const double sseUs = benchNative(sseFn, in.data(), out.data(), in.size(), params, 200);
    const auto tS0 = std::chrono::steady_clock::now();
    for (int r = 0; r < 200; ++r) execFmaAffineScalar(in.data(), out.data(), in.size(), ir.param_a, ir.param_b);
    const double scalarUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - tS0).count() / 200.0;

    // 3. Async warmup + HIT/MISS/INVALID + corruption + ABI/ISA mismatch
    NativeArtifactCacheV2 cache;
    assert(warmupNativeFmaAsync(cache, backend, ir, bestIsa, abi));
    NativeArtifactEntry e{};
    std::string reason;
    assert(cache.lookup(irHash, backend, bestIsa, abi, e, reason) == CacheLookupStatus::Hit);

    // Deduplication check
    const std::size_t before = cache.size();
    cache.store(e);
    assert(cache.size() == before && cache.stats.dedup_hits == 1);

    // Corrupt 1 byte inside persisted artifact -> INVALID
    const std::string cpath = "/tmp/test_r8_native.shcc2";
    assert(cache.saveToFile(cpath, err));
    {
        std::fstream fs(cpath, std::ios::binary | std::ios::in | std::ios::out);
        fs.seekg(-2, std::ios::end);
        char b = 0;
        fs.get(b);
        fs.seekp(-2, std::ios::end);
        b ^= 0x3F;
        fs.put(b);
    }
    NativeArtifactCacheV2 corruptCache;
    assert(corruptCache.loadFromFile(cpath, err));
    assert(corruptCache.lookup(irHash, backend, bestIsa, abi, e, reason) == CacheLookupStatus::Invalid);
    std::remove(cpath.c_str());

    // ABI mismatch -> MISS/INVALID
    AbiTarget wrongAbi = (abi == AbiTarget::SysV_AMD64) ? AbiTarget::Win64 : AbiTarget::SysV_AMD64;
    assert(cache.lookup(irHash, backend, bestIsa, wrongAbi, e, reason) == CacheLookupStatus::Miss);

    std::printf("ALL SHADERCPU R8 NATIVE X86-64 TESTS PASSED! (scalar=%.1fus sse2=%.1fus avx2_fma=%.1fus sse_bytes=%zu)\n",
                scalarUs, sseUs, avxUs, sseCode.size());
    return 0;
}
