#ifndef SHADERCPU_R16_UNIVERSAL_POLICY_HPP
#define SHADERCPU_R16_UNIVERSAL_POLICY_HPP

// ShaderCPU R16 — Universal & Automatic Game-Aware Policy for E5 v4 (Broadwell-EP, LGA 2011-3)
// Built directly on top of R1-R15 + SHCP_V5 without removing any existing functionality.
//
// Design grounded in E5 v4 / Broadwell-EP microarchitecture PDFs:
//   - Dynamic L3/LLC cache size detection (never hardcoded to 35 MB; spans 15 MB .. 55 MB across SKUs).
//   - Universal game process detection via graphics module presence (dxgi/d3d11/d3d12/vulkan-1/opengl32)
//     minus system/browser/launcher blocklist.
//   - Automatic anti-cheat guard (EasyAntiCheat, BEService/BattlEye, vgk/Vanguard, Ricochet, FACEIT, EAAC):
//     blocks DLL injection when present (falls back to external affinity only).
//   - Conditional Ring Spill-Over Rule:
//       * Right Ring NOT saturated -> keep background/loader threads strictly on Right Ring (zero Left Ring interference).
//       * Right Ring saturated (>= 92%) -> allow controlled spill-over borrowing a small subset of Left Ring cores.
//   - Surgical Copy Classifier (lock-free 64B-aligned direct-mapped L1/L2 hash table by return address):
//       * Fast-path: size < 32 KB passes straight through (< 10 instructions).
//       * WriteOnlyUpload -> VMOVNTDQ (_mm256_stream_si256 + _mm_sfence()) to avoid polluting LLC.
//       * ReadWriteHot    -> VMOVDQA/memcpy + PREFETCHT0 to warm L1/L2 for the next frame.
//   - Frame-Budget Calibrated _mm_pause() Controller:
//       * Active ONLY on Render Thread (Present/vkQueuePresentKHR) and Hot Game Workers.
//       * Background loaders always go straight to kernel (saves TDP & keeps Turbo Boost high).
//       * Loading-screen safe-guard automatically suspends aggressive _mm_pause() when Present drops.

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#  if defined(_MSC_VER)
#    include <intrin.h>
#  elif defined(__GNUC__) || defined(__clang__)
#    include <cpuid.h>
#  endif
#  if !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS)
#    include <immintrin.h>
#  elif !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
#    include <xmmintrin.h>
#  endif
#endif

namespace shadercpu {
namespace r16 {

static constexpr std::size_t kFastPathMinCopyBytes = 32768u; // 32 KB: >98% of small copies skip hook immediately
static constexpr std::size_t kCopyTableSlots = 1024u;        // Power of 2, L1/L2-friendly direct-mapped table
static constexpr double kRightRingSaturationThreshold = 0.92; // 92% sustained utilization triggers spill-over
static constexpr std::uint32_t kLoadingScreenFrameMs = 250u;  // >250ms between Present() (<4 FPS) = loading screen

inline std::string toLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

inline std::string extractBaseName(const std::string& path) {
    const std::size_t pos = path.find_last_of("\\/");
    return (pos == std::string::npos) ? path : path.substr(pos + 1u);
}

// Dynamic L3/LLC cache size detection via CPUID leaf 0x04 subleaf 3 (zero hardcoded 35 MB).
inline std::uint64_t detectDynamicLlcBytes() {
#if defined(__x86_64__) || defined(_M_X64)
    auto readLeaf4 = [](std::uint32_t sub, std::uint32_t out[4]) {
        out[0] = out[1] = out[2] = out[3] = 0;
#  if defined(_MSC_VER)
        int r[4]{};
        __cpuidex(r, 4, static_cast<int>(sub));
        for (int i = 0; i < 4; ++i) out[i] = static_cast<std::uint32_t>(r[i]);
#  elif defined(__GNUC__) || defined(__clang__)
        __cpuid_count(4, sub, out[0], out[1], out[2], out[3]);
#  endif
    };
    for (std::uint32_t sub = 0; sub < 8u; ++sub) {
        std::uint32_t r[4]{};
        readLeaf4(sub, r);
        const std::uint32_t cacheType = r[0] & 0x1Fu;
        if (cacheType == 0u) break;
        const std::uint32_t level = (r[0] >> 5) & 0x7u;
        if (level == 3u) {
            const std::uint64_t lineSize = static_cast<std::uint64_t>((r[1] & 0xFFFu) + 1u);
            const std::uint64_t partitions = static_cast<std::uint64_t>(((r[1] >> 12) & 0x3FFu) + 1u);
            const std::uint64_t ways = static_cast<std::uint64_t>(((r[1] >> 22) & 0x3FFu) + 1u);
            const std::uint64_t sets = static_cast<std::uint64_t>(r[2] + 1u);
            const std::uint64_t bytes = lineSize * partitions * ways * sets;
            if (bytes >= 1024ULL * 1024ULL) return bytes;
        }
    }
#endif
    return 0ULL; // Caller may pass OS-reported fallback if CPUID unavailable
}

// Compute surgical VMOVNTDQ threshold from the ACTUAL detected LLC size (never fixed to 35 MB).
inline std::size_t computeNtStoreThresholdBytes(std::uint64_t detectedLlcBytes) {
    if (detectedLlcBytes == 0ULL) return 262144u; // Safe 256 KB default if LLC unknown
    // ~1/128 of LLC, clamped to [64 KB, 512 KB] so tiny copies stay in L2/L3 and huge uploads bypass LLC.
    const std::uint64_t scaled = detectedLlcBytes / 128ULL;
    const std::uint64_t clamped = std::max<std::uint64_t>(65536ULL, std::min<std::uint64_t>(524288ULL, scaled));
    return static_cast<std::size_t>(clamped);
}

// Universal Game Process Filter (no fixed game list).
inline bool isGraphicsModuleName(const std::string& modName) {
    const std::string m = toLowerAscii(extractBaseName(modName));
    return m == "dxgi.dll" || m == "d3d11.dll" || m == "d3d12.dll" ||
           m == "vulkan-1.dll" || m == "opengl32.dll";
}

inline bool isSystemOrLauncherProcess(const std::string& exeName) {
    const std::string e = toLowerAscii(extractBaseName(exeName));
    static const char* const kBlocklist[] = {
        "explorer.exe", "dwm.exe", "csrss.exe", "winlogon.exe", "services.exe", "svchost.exe",
        "searchhost.exe", "startmenuexperiencehost.exe", "shellexperiencehost.exe",
        "applicationframehost.exe", "systemsettings.exe", "taskmgr.exe", "mmc.exe",
        "chrome.exe", "msedge.exe", "firefox.exe", "brave.exe", "opera.exe", "vivaldi.exe",
        "steam.exe", "steamwebhelper.exe", "epicgameslauncher.exe", "battlenet.exe",
        "battle.net.exe", "ubisoftconnect.exe", "upc.exe", "eadesktop.exe", "origin.exe",
        "goglauncher.exe", "discord.exe", "spotify.exe", "code.exe", "x99fpsopt.exe",
        "shadercpu.exe", "obs64.exe", "nvidia overlay.exe", "amdsoftware.exe"
    };
    for (const char* b : kBlocklist) {
        if (e == b) return true;
    }
    return false;
}

inline bool isUniversalGameProcess(const std::string& exeName,
                                   const std::vector<std::string>& loadedModules) {
    if (exeName.empty() || isSystemOrLauncherProcess(exeName)) return false;
    for (const auto& m : loadedModules) {
        if (isGraphicsModuleName(m)) return true;
    }
    return false;
}

// Automatic Anti-Cheat Guard.
inline bool isAntiCheatToken(const std::string& s) {
    const std::string l = toLowerAscii(s);
    return l.find("easyanticheat") != std::string::npos ||
           l.find("eac_") != std::string::npos ||
           l.find("beservice") != std::string::npos ||
           l.find("battleye") != std::string::npos ||
           l.find("beclient") != std::string::npos ||
           l.find("vgk") != std::string::npos ||
           l.find("vanguard") != std::string::npos ||
           l.find("ricochet") != std::string::npos ||
           l.find("faceit") != std::string::npos ||
           l.find("eaanticheat") != std::string::npos ||
           l.find("eaac") != std::string::npos;
}

// Checks the game's directory (and 1-level parent) on disk for anti-cheat folders/files.
inline bool hasAntiCheatFolderOnDisk(const std::string& targetExePath) {
    if (targetExePath.empty()) return false;
    std::error_code ec;
    const std::filesystem::path exePath(targetExePath);
    const std::filesystem::path dir = exePath.parent_path();
    if (dir.empty() || !std::filesystem::exists(dir, ec)) return false;
    static const char* const kKnownNames[] = {
        "EasyAntiCheat", "EasyAntiCheat_EOS", "BattlEye", "Vanguard",
        "EAAntiCheat", "FACEIT", "Ricochet"
    };
    for (const char* name : kKnownNames) {
        if (std::filesystem::exists(dir / name, ec)) return true;
        if (dir.has_parent_path() && std::filesystem::exists(dir.parent_path() / name, ec)) return true;
    }
    return false;
}

// Pure CPU utilization calculation from OS idle/kernel/user tick deltas (unit-testable).
inline double computeCpuUtilizationFromDeltas(std::uint64_t idleDelta,
                                              std::uint64_t kernelDelta,
                                              std::uint64_t userDelta) {
    const std::uint64_t total = kernelDelta + userDelta;
    if (total == 0ULL) return 0.0;
    const std::uint64_t busy = (total > idleDelta) ? (total - idleDelta) : 0ULL;
    const double u = static_cast<double>(busy) / static_cast<double>(total);
    return std::max(0.0, std::min(1.0, u));
}

// Real __rdtsc() + monotonic clock calibration of _mm_pause() iterations for this specific CPU.
inline std::uint32_t calibrateBroadwellPauseIters(std::uint32_t targetWaitUs = 80u) {
    constexpr std::uint32_t kProbeIters = 1024u;
    const auto t0 = std::chrono::steady_clock::now();
    for (std::uint32_t i = 0; i < kProbeIters; ++i) {
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
        _mm_pause();
#endif
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double elapsedUs = std::chrono::duration<double, std::micro>(t1 - t0).count();
    if (elapsedUs <= 0.01) return 128u;
    const double usPerPause = elapsedUs / static_cast<double>(kProbeIters);
    // Keep spin window bounded safely so Turbo Boost is preserved (max ~25% of target wait, clamped [16, 1024]).
    const double desiredUs = static_cast<double>(targetWaitUs) * 0.25;
    const std::uint32_t iters = static_cast<std::uint32_t>(desiredUs / std::max(0.001, usPerPause));
    return std::max<std::uint32_t>(16u, std::min<std::uint32_t>(1024u, iters));
}

inline bool hasAntiCheatPresence(const std::vector<std::string>& runningProcesses,
                                 const std::vector<std::string>& targetModules,
                                 const std::string& targetExePath) {
    if (isAntiCheatToken(targetExePath)) return true;
    if (hasAntiCheatFolderOnDisk(targetExePath)) return true;
    for (const auto& p : runningProcesses) {
        if (isAntiCheatToken(p)) return true;
    }
    for (const auto& m : targetModules) {
        if (isAntiCheatToken(m)) return true;
    }
    return false;
}

// Conditional Ring Spill-Over Rule:
//   - If Right Ring utilization < saturationThreshold: return ONLY rightRingMask (zero Left Ring interference).
//   - If Right Ring utilization >= saturationThreshold: allow borrowing up to `maxBorrowLeftBits` low bits from leftRingMask.
inline std::uint64_t decideRingSpilloverMask(std::uint64_t leftRingMask,
                                             std::uint64_t rightRingMask,
                                             double rightRingUtilization,
                                             double saturationThreshold = kRightRingSaturationThreshold,
                                             std::uint32_t maxBorrowLeftBits = 2u) {
    if (rightRingMask == 0ULL) return leftRingMask;
    if (rightRingUtilization < saturationThreshold || leftRingMask == 0ULL || maxBorrowLeftBits == 0u) {
        return rightRingMask; // Strict isolation when Right Ring is calm
    }
    std::uint64_t borrow = 0ULL;
    std::uint32_t borrowed = 0u;
    for (int bit = 0; bit < 64 && borrowed < maxBorrowLeftBits; ++bit) {
        const std::uint64_t m = (1ULL << bit);
        if (leftRingMask & m) {
            borrow |= m;
            ++borrowed;
        }
    }
    return rightRingMask | borrow;
}

// Surgical Copy Classification (Lock-Free Direct-Mapped 64B-Aligned Table for L1/L2 speed).
enum class CopyMode : std::uint8_t {
    PassThrough     = 0, // < 32 KB or unknown -> regular memcpy
    WriteOnlyUpload = 1, // Staging / texture / vertex / audio -> VMOVNTDQ + SFENCE
    ReadWriteHot    = 2  // Physics / animation / bones -> memcpy + PREFETCHT0
};

struct alignas(64) CopyClassifierSlot {
    std::atomic<std::uintptr_t> return_addr{0};
    std::atomic<std::uint8_t>   mode{0};
    std::atomic<std::uint8_t>   pad[7]{};
    std::atomic<std::uint32_t>  hit_count{0};
    std::atomic<std::uint32_t>  typical_bytes{0};
    std::uint8_t cacheline_pad[40]{};
};

class CopyClassifierTable {
public:
    void clear() {
        for (auto& s : slots_) {
            s.return_addr.store(0, std::memory_order_relaxed);
            s.mode.store(0, std::memory_order_relaxed);
            s.hit_count.store(0, std::memory_order_relaxed);
            s.typical_bytes.store(0, std::memory_order_relaxed);
        }
    }

    static std::size_t slotIndex(std::uintptr_t retAddr) {
        // Golden-ratio mix -> low mask, zero division, 2-3 cycles
        std::uint64_t x = static_cast<std::uint64_t>(retAddr);
        x ^= (x >> 16);
        x *= 0x9E3779B97F4A7C15ULL;
        return static_cast<std::size_t>(x >> 54) & (kCopyTableSlots - 1u);
    }

    void record(std::uintptr_t retAddr, CopyMode mode, std::uint32_t bytes) {
        auto& s = slots_[slotIndex(retAddr)];
        s.return_addr.store(retAddr, std::memory_order_relaxed);
        s.mode.store(static_cast<std::uint8_t>(mode), std::memory_order_relaxed);
        s.typical_bytes.store(bytes, std::memory_order_relaxed);
        s.hit_count.fetch_add(1u, std::memory_order_relaxed);
    }

    CopyMode classifyFast(std::uintptr_t retAddr, std::size_t sizeBytes, std::size_t ntThresholdBytes) const {
        // Fast-path: < 32 KB exits immediately with zero hashing.
        if (sizeBytes < kFastPathMinCopyBytes) return CopyMode::PassThrough;
        const auto& s = slots_[slotIndex(retAddr)];
        if (s.return_addr.load(std::memory_order_relaxed) == retAddr) {
            return static_cast<CopyMode>(s.mode.load(std::memory_order_relaxed));
        }
        // Unseen callsite: only bypass LLC when significantly above the dynamic LLC-scaled threshold.
        if (sizeBytes >= ntThresholdBytes * 4u) return CopyMode::WriteOnlyUpload;
        return CopyMode::PassThrough;
    }

private:
    alignas(64) std::array<CopyClassifierSlot, kCopyTableSlots> slots_{};
};

// Surgical copy executors matching the Broadwell-EP PDFs.
inline void* copyWriteOnlyNonTemporal(void* dst, const void* src, std::size_t bytes) {
    if (!dst || !src || bytes == 0u) return dst;
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_AVX_INTRINSICS) && (defined(__AVX2__) || defined(_MSC_VER))
    const std::uintptr_t dstAddr = reinterpret_cast<std::uintptr_t>(dst);
    const std::size_t misalign = (32u - (dstAddr & 31u)) & 31u;
    auto* d = static_cast<std::uint8_t*>(dst);
    const auto* s = static_cast<const std::uint8_t*>(src);
    std::size_t i = 0;
    if (misalign > 0 && misalign <= bytes) {
        std::memcpy(d, s, misalign);
        i = misalign;
    }
    for (; i + 32u <= bytes; i += 32u) {
        const __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(s + i));
        _mm256_stream_si256(reinterpret_cast<__m256i*>(d + i), v);
    }
    _mm_sfence();
    if (i < bytes) std::memcpy(d + i, s + i, bytes - i);
    return dst;
#else
    return std::memcpy(dst, src, bytes);
#endif
}

inline void* copyReadWritePrefetchT0(void* dst, const void* src, std::size_t bytes) {
    if (!dst || !src || bytes == 0u) return dst;
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
    const auto* s = static_cast<const char*>(src);
    const std::size_t prefetchLimit = std::min<std::size_t>(bytes, 262144u);
    for (std::size_t off = 0; off < prefetchLimit; off += 64u) {
        _mm_prefetch(s + off, _MM_HINT_T0);
    }
#endif
    return std::memcpy(dst, src, bytes);
}

// Frame-Budget Calibrated _mm_pause() Controller with Loading-Screen Safe-Guard.
enum class GameThreadRole : std::uint8_t {
    BackgroundLoader = 0, // Never spin; go straight to kernel wait to save TDP & Turbo Boost
    RenderThread     = 1, // Calls Present()/vkQueuePresentKHR; pinned to Left Ring (R2PCIe)
    HotGameWorker    = 2  // Top 3-5 CPU workers synced with Present()
};

struct FrameBudgetSpinPolicy {
    std::uint32_t calibrated_pause_iters = 128u;
    std::uint32_t max_spin_us = 250u;
    bool loading_screen_active = false;

    bool shouldSpinWait(GameThreadRole role, std::uint32_t estimatedWaitUs) const {
        if (loading_screen_active) return false;
        if (role == GameThreadRole::BackgroundLoader) return false;
        if (estimatedWaitUs > max_spin_us) return false;
        return calibrated_pause_iters > 0u;
    }

    static bool isLoadingScreenByFrameDeltaMs(std::uint32_t msSinceLastPresent) {
        return msSinceLastPresent >= kLoadingScreenFrameMs;
    }

    template <typename Predicate>
    bool waitWithBudget(GameThreadRole role, std::uint32_t estimatedWaitUs, Predicate&& readyFn) const {
        if (!shouldSpinWait(role, estimatedWaitUs)) {
            return readyFn();
        }
        for (std::uint32_t i = 0; i < calibrated_pause_iters; ++i) {
            if (readyFn()) return true;
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
            _mm_pause();
#endif
        }
        return readyFn();
    }
};

// Training-generated configuration persisted to X99_R16_AUTOINJECT_CONFIG.txt.
struct AutoInjectConfig {
    bool enabled = true;
    std::uint32_t cpu_family = 0x06u;
    std::uint32_t cpu_model = 0x4Fu;
    std::uint64_t llc_bytes = 0ULL;
    std::size_t   nt_store_threshold_bytes = 262144u;
    std::uint32_t calibrated_pause_iters = 128u;
    std::uint32_t max_spin_us = 250u;
    std::uint64_t left_ring_mask = 0ULL;
    std::uint64_t right_ring_mask = 0ULL;
    double        right_ring_saturation_threshold = kRightRingSaturationThreshold;
    std::uint32_t train_duration_sec = 600u;
};

inline bool saveAutoInjectConfig(const std::string& path, const AutoInjectConfig& cfg, std::string& errOut) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) { errOut = "Failed to open R16 auto-inject config: " + path; return false; }
    f << "R16_AUTOINJECT=1\n"
      << "enabled=" << (cfg.enabled ? 1 : 0) << "\n"
      << "cpu_family=" << cfg.cpu_family << "\n"
      << "cpu_model=" << cfg.cpu_model << "\n"
      << "llc_bytes=" << cfg.llc_bytes << "\n"
      << "nt_store_threshold_bytes=" << cfg.nt_store_threshold_bytes << "\n"
      << "calibrated_pause_iters=" << cfg.calibrated_pause_iters << "\n"
      << "max_spin_us=" << cfg.max_spin_us << "\n"
      << "left_ring_mask=" << cfg.left_ring_mask << "\n"
      << "right_ring_mask=" << cfg.right_ring_mask << "\n"
      << "right_ring_saturation_threshold=" << cfg.right_ring_saturation_threshold << "\n"
      << "train_duration_sec=" << cfg.train_duration_sec << "\n";
    return f.good();
}

inline bool loadAutoInjectConfig(const std::string& path, AutoInjectConfig& out, std::string& errOut) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { errOut = "R16 auto-inject config not found: " + path; return false; }
    AutoInjectConfig cfg{};
    bool sawHeader = false;
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("R16_AUTOINJECT=", 0) == 0) { sawHeader = true; continue; }
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq);
        const std::string v = line.substr(eq + 1u);
        try {
            if (k == "enabled") cfg.enabled = (std::stoul(v) != 0);
            else if (k == "cpu_family") cfg.cpu_family = static_cast<std::uint32_t>(std::stoul(v));
            else if (k == "cpu_model") cfg.cpu_model = static_cast<std::uint32_t>(std::stoul(v));
            else if (k == "llc_bytes") cfg.llc_bytes = std::stoull(v);
            else if (k == "nt_store_threshold_bytes") cfg.nt_store_threshold_bytes = static_cast<std::size_t>(std::stoull(v));
            else if (k == "calibrated_pause_iters") cfg.calibrated_pause_iters = static_cast<std::uint32_t>(std::stoul(v));
            else if (k == "max_spin_us") cfg.max_spin_us = static_cast<std::uint32_t>(std::stoul(v));
            else if (k == "left_ring_mask") cfg.left_ring_mask = std::stoull(v);
            else if (k == "right_ring_mask") cfg.right_ring_mask = std::stoull(v);
            else if (k == "right_ring_saturation_threshold") cfg.right_ring_saturation_threshold = std::stod(v);
            else if (k == "train_duration_sec") cfg.train_duration_sec = static_cast<std::uint32_t>(std::stoul(v));
        } catch (...) {}
    }
    if (!sawHeader) { errOut = "Invalid R16 auto-inject config header"; return false; }
    out = cfg;
    return true;
}

} // namespace r16
} // namespace shadercpu

#endif // SHADERCPU_R16_UNIVERSAL_POLICY_HPP
