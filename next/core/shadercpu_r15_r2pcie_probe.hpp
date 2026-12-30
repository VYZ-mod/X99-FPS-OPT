#ifndef SHADERCPU_R15_R2PCIE_PROBE_HPP
#define SHADERCPU_R15_R2PCIE_PROBE_HPP

// ShaderCPU R14+ — Real Dynamic DirectX 12 Fence Left-Ring (R2PCIe) GPU Distance Detector
//   - Zero external SDK headers or extra link libraries required (dynamically loads d3d12.dll).
//   - Compiles cleanly on MSVC, MinGW-w64 (w64devkit), LLVM-MinGW, and portable C++17 Linux tests.
//   - Pins 1 logical thread per physical core during interleaved D3D12 Fence Signal->Event->Wait
//     round-trips, computes per-core median + IQR, and separates Left vs Right ring honestly.
//   - Conservative confidence gate: if separation between clusters is inside noise, marks
//     confident=false and falls back to 1-thread-per-physical-core across the full CPU.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace shadercpu {
namespace r15 {

struct CoreGpuDistanceSample {
    std::uint32_t physical_core = 0;
    std::uint32_t logical_thread = 0;
    double median_us = 0.0;
    double iqr_us = 0.0;
    std::uint32_t samples = 0;
    int assigned_cluster = -1;
};

struct R2PcieLeftRingResult {
    bool d3d12_available = false;
    bool probe_executed = false;
    bool confident = false;
    int left_ring_cluster = -1; // Cluster with lower measured GPU Fence median latency
    double cluster0_median_us = 0.0;
    double cluster1_median_us = 0.0;
    double delta_us = 0.0;
    double relative_separation = 0.0; // delta / max(c0, c1)
    std::vector<CoreGpuDistanceSample> cores;
    std::vector<std::uint8_t> physical_core_to_cluster;
    std::string note;
};

inline double computeMedian(std::vector<double> v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    return (n % 2 == 1) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

inline double computeIqr(std::vector<double> v) {
    if (v.size() < 4) return 0.0;
    std::sort(v.begin(), v.end());
    const double q1 = v[v.size() / 4];
    const double q3 = v[(v.size() * 3) / 4];
    return std::max(0.0, q3 - q1);
}

// Pure statistical Left-Ring (R2PCIe) classifier (unit-testable on any OS).
inline R2PcieLeftRingResult analyzeR2PcieCoreLatencies(
    const std::vector<CoreGpuDistanceSample>& inputSamples,
    const std::vector<std::uint8_t>& knownCoreToCluster = {},
    double minDeltaUs = 0.25,
    double minRelativeSep = 0.02) {
    R2PcieLeftRingResult res{};
    res.cores = inputSamples;
    if (res.cores.size() < 4) {
        res.note = "Insufficient physical cores (<4) for dual-ring GPU distance classification";
        return res;
    }

    res.probe_executed = true;
    std::uint32_t maxPhys = 0;
    for (const auto& c : res.cores) {
        if (c.physical_core > maxPhys) maxPhys = c.physical_core;
    }
    res.physical_core_to_cluster.assign(static_cast<std::size_t>(maxPhys) + 1u, 0u);

    bool useKnown = !knownCoreToCluster.empty() && knownCoreToCluster.size() > maxPhys;
    if (useKnown) {
        int c0 = 0, c1 = 0;
        for (const auto& c : res.cores) {
            const std::uint8_t cl = knownCoreToCluster[c.physical_core];
            if (cl == 0) ++c0;
            else if (cl == 1) ++c1;
        }
        if (c0 < 2 || c1 < 2) useKnown = false;
    }

    if (useKnown) {
        for (auto& c : res.cores) {
            c.assigned_cluster = static_cast<int>(knownCoreToCluster[c.physical_core] ? 1 : 0);
            res.physical_core_to_cluster[c.physical_core] = static_cast<std::uint8_t>(c.assigned_cluster);
        }
    } else {
        // Honest 1D 2-means split by measured GPU Fence median latency.
        double lo = res.cores.front().median_us;
        double hi = lo;
        for (const auto& c : res.cores) {
            lo = std::min(lo, c.median_us);
            hi = std::max(hi, c.median_us);
        }
        double mu0 = lo, mu1 = hi;
        for (int it = 0; it < 12; ++it) {
            double s0 = 0.0, s1 = 0.0;
            int n0 = 0, n1 = 0;
            for (auto& c : res.cores) {
                const bool to1 = std::fabs(c.median_us - mu1) < std::fabs(c.median_us - mu0);
                c.assigned_cluster = to1 ? 1 : 0;
                if (to1) { s1 += c.median_us; ++n1; }
                else     { s0 += c.median_us; ++n0; }
            }
            if (n0 == 0 || n1 == 0) break;
            mu0 = s0 / n0;
            mu1 = s1 / n1;
        }
        for (const auto& c : res.cores) {
            res.physical_core_to_cluster[c.physical_core] =
                static_cast<std::uint8_t>(c.assigned_cluster >= 0 ? c.assigned_cluster : 0);
        }
    }

    std::vector<double> g0, g1;
    for (const auto& c : res.cores) {
        if (c.assigned_cluster == 0) g0.push_back(c.median_us);
        else if (c.assigned_cluster == 1) g1.push_back(c.median_us);
    }
    if (g0.size() < 2 || g1.size() < 2) {
        res.note = "Could not form two balanced clusters (>=2 cores each); safe fallback";
        return res;
    }

    res.cluster0_median_us = computeMedian(g0);
    res.cluster1_median_us = computeMedian(g1);
    res.delta_us = std::fabs(res.cluster1_median_us - res.cluster0_median_us);
    const double denom = std::max(res.cluster0_median_us, res.cluster1_median_us);
    res.relative_separation = (denom > 0.0) ? (res.delta_us / denom) : 0.0;

    if (res.delta_us >= minDeltaUs && res.relative_separation >= minRelativeSep) {
        res.confident = true;
        res.left_ring_cluster = (res.cluster0_median_us <= res.cluster1_median_us) ? 0 : 1;
        res.note = "Empirical D3D12 Fence Left-Ring (R2PCIe) cluster identified";
    } else {
        res.confident = false;
        res.left_ring_cluster = -1;
        res.note = "Ring separation within measurement noise; falling back to all physical cores";
    }
    return res;
}

#ifdef _WIN32

namespace d3d12_abi {

struct QueueDesc {
    std::uint32_t type;     // 0 = D3D12_COMMAND_LIST_TYPE_DIRECT
    std::int32_t  priority; // 0 = NORMAL
    std::uint32_t flags;    // 0 = NONE
    std::uint32_t nodeMask; // 0
};

using PFN_CreateDevice = HRESULT(WINAPI*)(void* pAdapter, std::uint32_t minFeatureLevel, REFIID riid, void** ppDevice);
using PFN_Release      = ULONG(WINAPI*)(void* self);
using PFN_CreateQueue  = HRESULT(WINAPI*)(void* self, const QueueDesc* desc, REFIID riid, void** ppQueue);
using PFN_CreateFence  = HRESULT(WINAPI*)(void* self, std::uint64_t initialValue, std::uint32_t flags, REFIID riid, void** ppFence);
using PFN_QueueSignal  = HRESULT(WINAPI*)(void* self, void* pFence, std::uint64_t value);
using PFN_GetCompleted = std::uint64_t(WINAPI*)(void* self);
using PFN_SetEvent     = HRESULT(WINAPI*)(void* self, std::uint64_t value, HANDLE hEvent);

inline void** vtbl(void* obj) {
    return *reinterpret_cast<void***>(obj);
}

inline void safeRelease(void*& obj) {
    if (obj) {
        reinterpret_cast<PFN_Release>(vtbl(obj)[2])(obj);
        obj = nullptr;
    }
}

// Official Microsoft D3D12 GUIDs (d3d12.idl):
// IID_ID3D12Device       = {189819f1-1db6-4b57-be54-1821339b85f7}
// IID_ID3D12CommandQueue = {0ec870a6-5d7e-4c22-8cfc-5baae07616ed}
// IID_ID3D12Fence        = {0a753dcf-c4d8-4b91-adf6-be5a60d95a76}
inline const GUID& iidDevice() {
    static const GUID g = {0x189819f1u, 0x1db6u, 0x4b57u, {0xbe, 0x54, 0x18, 0x21, 0x33, 0x9b, 0x85, 0xf7}};
    return g;
}
inline const GUID& iidCommandQueue() {
    static const GUID g = {0x0ec870a6u, 0x5d7eu, 0x4c22u, {0x8c, 0xfc, 0x5b, 0xaa, 0xe0, 0x76, 0x16, 0xed}};
    return g;
}
inline const GUID& iidFence() {
    static const GUID g = {0x0a753dcfu, 0xc4d8u, 0x4b91u, {0xad, 0xf6, 0xbe, 0x5a, 0x60, 0xd9, 0x5a, 0x76}};
    return g;
}

} // namespace d3d12_abi

inline R2PcieLeftRingResult probeGpuR2PcieLeftRing(
    const std::vector<std::uint32_t>& logicalToPhysicalCore,
    const std::vector<std::uint8_t>& knownCoreToCluster = {},
    int roundsPerCore = 24,
    int warmupRounds = 4) {
    R2PcieLeftRingResult out{};
    if (logicalToPhysicalCore.empty()) {
        out.note = "Empty logical-to-physical topology map";
        return out;
    }

    HMODULE d3d12 = LoadLibraryA("d3d12.dll");
    if (!d3d12) {
        out.note = "d3d12.dll unavailable";
        return out;
    }
    auto createDevice = reinterpret_cast<d3d12_abi::PFN_CreateDevice>(
        GetProcAddress(d3d12, "D3D12CreateDevice"));
    if (!createDevice) {
        FreeLibrary(d3d12);
        out.note = "D3D12CreateDevice entry point not found";
        return out;
    }

    void* device = nullptr;
    // D3D_FEATURE_LEVEL_11_0 = 0xb000
    if (FAILED(createDevice(nullptr, 0xb000u, d3d12_abi::iidDevice(), &device)) || !device) {
        FreeLibrary(d3d12);
        out.note = "D3D12CreateDevice failed (no compatible DX12 GPU adapter)";
        return out;
    }
    out.d3d12_available = true;

    void* queue = nullptr;
    void* fence = nullptr;
    d3d12_abi::QueueDesc qd{0u, 0, 0u, 0u}; // DIRECT, NORMAL
    auto fnCreateQueue = reinterpret_cast<d3d12_abi::PFN_CreateQueue>(d3d12_abi::vtbl(device)[8]);
    auto fnCreateFence = reinterpret_cast<d3d12_abi::PFN_CreateFence>(d3d12_abi::vtbl(device)[36]);
    if (FAILED(fnCreateQueue(device, &qd, d3d12_abi::iidCommandQueue(), &queue)) || !queue ||
        FAILED(fnCreateFence(device, 0ULL, 0u, d3d12_abi::iidFence(), &fence)) || !fence) {
        d3d12_abi::safeRelease(fence);
        d3d12_abi::safeRelease(queue);
        d3d12_abi::safeRelease(device);
        FreeLibrary(d3d12);
        out.note = "Failed to create D3D12 CommandQueue or Fence";
        return out;
    }

    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ev) {
        d3d12_abi::safeRelease(fence);
        d3d12_abi::safeRelease(queue);
        d3d12_abi::safeRelease(device);
        FreeLibrary(d3d12);
        out.note = "CreateEventW failed";
        return out;
    }

    auto fnSignal       = reinterpret_cast<d3d12_abi::PFN_QueueSignal>(d3d12_abi::vtbl(queue)[14]);
    auto fnGetCompleted = reinterpret_cast<d3d12_abi::PFN_GetCompleted>(d3d12_abi::vtbl(fence)[8]);
    auto fnSetEvent     = reinterpret_cast<d3d12_abi::PFN_SetEvent>(d3d12_abi::vtbl(fence)[9]);

    // Pick 1 logical thread per physical core (skipping SMT siblings)
    std::vector<CoreGpuDistanceSample> cores;
    std::uint32_t maxPhys = 0;
    for (std::uint32_t p : logicalToPhysicalCore) if (p > maxPhys) maxPhys = p;
    std::vector<bool> used(static_cast<std::size_t>(maxPhys) + 1u, false);
    for (std::uint32_t l = 0; l < logicalToPhysicalCore.size() && l < 64u; ++l) {
        const std::uint32_t p = logicalToPhysicalCore[l];
        if (!used[p]) {
            used[p] = true;
            CoreGpuDistanceSample s{};
            s.physical_core = p;
            s.logical_thread = l;
            cores.push_back(s);
        }
    }

    std::vector<std::vector<double>> perCoreUs(cores.size());
    for (auto& v : perCoreUs) v.reserve(static_cast<std::size_t>(std::max(1, roundsPerCore)));

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    const double invFreqUs = (freq.QuadPart > 0) ? (1000000.0 / static_cast<double>(freq.QuadPart)) : 0.0;

    HANDLE thisThread = GetCurrentThread();
    DWORD_PTR origMask = SetThreadAffinityMask(thisThread, 1ULL);
    if (origMask != 0) SetThreadAffinityMask(thisThread, origMask);

    std::uint64_t fenceVal = 0;
    const int totalRounds = std::max(1, warmupRounds) + std::max(4, roundsPerCore);
    for (int r = 0; r < totalRounds; ++r) {
        const bool record = (r >= warmupRounds);
        for (std::size_t idx = 0; idx < cores.size(); ++idx) {
            const DWORD_PTR target = (1ULL << cores[idx].logical_thread);
            SetThreadAffinityMask(thisThread, target);
            const std::uint64_t targetVal = ++fenceVal;
            LARGE_INTEGER t0{}, t1{};
            QueryPerformanceCounter(&t0);
            if (SUCCEEDED(fnSignal(queue, fence, targetVal))) {
                if (fnGetCompleted(fence) < targetVal) {
                    if (SUCCEEDED(fnSetEvent(fence, targetVal, ev))) {
                        WaitForSingleObject(ev, 50u);
                    }
                }
            }
            QueryPerformanceCounter(&t1);
            if (record && invFreqUs > 0.0) {
                perCoreUs[idx].push_back(static_cast<double>(t1.QuadPart - t0.QuadPart) * invFreqUs);
            }
        }
    }

    if (origMask != 0) SetThreadAffinityMask(thisThread, origMask);

    CloseHandle(ev);
    d3d12_abi::safeRelease(fence);
    d3d12_abi::safeRelease(queue);
    d3d12_abi::safeRelease(device);
    FreeLibrary(d3d12);

    for (std::size_t idx = 0; idx < cores.size(); ++idx) {
        cores[idx].median_us = computeMedian(perCoreUs[idx]);
        cores[idx].iqr_us = computeIqr(perCoreUs[idx]);
        cores[idx].samples = static_cast<std::uint32_t>(perCoreUs[idx].size());
    }

    out = analyzeR2PcieCoreLatencies(cores, knownCoreToCluster);
    out.d3d12_available = true;
    return out;
}

#else

inline R2PcieLeftRingResult probeGpuR2PcieLeftRing(
    const std::vector<std::uint32_t>& /*logicalToPhysicalCore*/,
    const std::vector<std::uint8_t>& /*knownCoreToCluster*/ = {},
    int /*roundsPerCore*/ = 24,
    int /*warmupRounds*/ = 4) {
    R2PcieLeftRingResult out{};
    out.note = "D3D12 Fence probe is Windows-only; use analyzeR2PcieCoreLatencies() on non-Windows hosts";
    return out;
}

#endif // _WIN32

} // namespace r15
} // namespace shadercpu

#endif
