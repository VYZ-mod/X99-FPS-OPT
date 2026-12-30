#ifndef SHADERCPU_R9_RUNTIME_HPP
#define SHADERCPU_R9_RUNTIME_HPP

// ShaderCPU R9 — Priority Extensions (strictly inside the 5 official modules, no 6th module):
//   1. Module 1 & 3: Large Pages 2 MB support query & LargePageArena (silent 4 KB fallback)
//   2. Module 4:     External, reversible Working Set Stability Controller (PrefetchVirtualMemory
//                    + SetProcessWorkingSetSizeEx + GetProcessMemoryInfo + low-RAM auto-backoff)
//   3. Module 5:     Centralized SHCC v2 DLL/API layer (no game-folder copies, strict anti-cheat
//                    guard for EAC/BattlEye/Vanguard/Ricochet/FACEIT/etc., CRC32/FNV1a-64 +
//                    backend_key_hash validation, HIT/MISS/INVALID dispatch counters, F2 detach)
//   4. Module 2:     PGO/LTO integration metadata & honest boundary documentation
//
// Engineering rules preserved:
//   - Never limits physical cores, never disables SMT, never applies restrictive affinity.
//   - Zero telemetry, zero network calls, zero BIOS/MSR/driver writes.
//   - CRC32/FNV1a-64 verify accidental corruption only (NOT cryptographic origin authentication).
//   - External apps cannot convert already-allocated memory of a closed process to 2 MB pages.

#include "shadercpu_r8_native.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <psapi.h>
#elif defined(__linux__) || defined(__unix__)
#  include <sys/mman.h>
#  include <unistd.h>
#endif

namespace shadercpu {
namespace r9 {

constexpr std::size_t kBasePageSize4KB  = 4u * 1024u;
constexpr std::size_t kLargePageSize2MB = 2u * 1024u * 1024u;
constexpr std::size_t kLargePageCoverageRatio = kLargePageSize2MB / kBasePageSize4KB; // 512x

// Honest build-time status flags
constexpr bool kClosedGameLargePageConversionPossible = false;
constexpr bool kRemoteDllInjectTestedOnWindows        = false;

// ================= 1. Large Pages 2 MB (Modules 1 & 3) =================

struct LargePageCapabilities {
    bool supported = false;
    bool privilege_available = false;
    std::size_t large_page_bytes = 0;
    std::size_t base_page_bytes = kBasePageSize4KB;
    std::size_t tlb_coverage_ratio = kLargePageCoverageRatio;
    std::size_t os_hugepages_total = 0;
    std::string note;
};

inline LargePageCapabilities queryLargePageSupport() {
    LargePageCapabilities cap{};
#if defined(_WIN32)
    cap.large_page_bytes = static_cast<std::size_t>(GetLargePageMinimum());
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        LUID luid{};
        if (LookupPrivilegeValueW(nullptr, L"SeLockMemoryPrivilege", &luid)) {
            PRIVILEGE_SET ps{};
            ps.PrivilegeCount = 1;
            ps.Control = PRIVILEGE_SET_ALL_NECESSARY;
            ps.Privilege[0].Luid = luid;
            ps.Privilege[0].Attributes = SE_PRIVILEGE_ENABLED;
            BOOL hasPriv = FALSE;
            if (PrivilegeCheck(tok, &ps, &hasPriv)) {
                cap.privilege_available = (hasPriv == TRUE);
            }
        }
        CloseHandle(tok);
    }
    cap.supported = (cap.large_page_bytes >= kLargePageSize2MB) && cap.privilege_available;
    cap.note = cap.supported
        ? "Windows SeLockMemoryPrivilege active; MEM_LARGE_PAGES available for ShaderCPU arenas"
        : "Windows large pages unavailable (missing privilege or contiguous RAM); silent 4 KB fallback active";
#elif defined(__linux__)
    std::ifstream f("/proc/meminfo");
    std::string line;
    std::size_t hpTotal = 0;
    std::size_t hpSizeKB = 0;
    while (std::getline(f, line)) {
        if (line.rfind("HugePages_Total:", 0) == 0) {
            std::size_t pos = line.find_first_of("0123456789");
            if (pos != std::string::npos) hpTotal = static_cast<std::size_t>(std::strtoull(line.c_str() + pos, nullptr, 10));
        } else if (line.rfind("Hugepagesize:", 0) == 0) {
            std::size_t pos = line.find_first_of("0123456789");
            if (pos != std::string::npos) hpSizeKB = static_cast<std::size_t>(std::strtoull(line.c_str() + pos, nullptr, 10));
        }
    }
    cap.os_hugepages_total = hpTotal;
    cap.large_page_bytes = hpSizeKB * 1024u;
    cap.privilege_available = (hpTotal > 0);
    cap.supported = (hpTotal > 0 && cap.large_page_bytes >= kLargePageSize2MB);
    cap.note = cap.supported
        ? "Linux HugePages available; MAP_HUGETLB attempted with silent 4 KB fallback"
        : "Linux HugePages_Total=0; silent 4 KB fallback active";
#else
    cap.note = "Unsupported OS for large pages; silent 4 KB fallback active";
#endif
    return cap;
}

inline const char* describeClosedGameLargePageConstraint() {
    return "External processes cannot convert already-allocated memory of a closed game to 2 MB Large Pages; "
           "2 MB pages apply to ShaderCPU/SHCC v2 arenas and only to games that request MEM_LARGE_PAGES or load a compatible allocator.";
}

inline std::size_t roundUpTo(std::size_t value, std::size_t align) {
    if (align == 0) return value;
    const std::size_t rem = value % align;
    return rem == 0 ? value : (value + (align - rem));
}

// Arena allocator supporting optional 2 MB Large Pages with silent 4 KB fallback
// and optional W^X transition (RW -> RX) for SHCC v2 native kernels.
class LargePageArena {
public:
    LargePageArena() = default;
    ~LargePageArena() { release(); }

    LargePageArena(const LargePageArena&) = delete;
    LargePageArena& operator=(const LargePageArena&) = delete;

    LargePageArena(LargePageArena&& o) noexcept
        : ptr_(o.ptr_), capacity_(o.capacity_), used_(o.used_),
          page_size_(o.page_size_), used_large_pages_(o.used_large_pages_),
          executable_(o.executable_) {
        o.ptr_ = nullptr;
        o.capacity_ = 0;
        o.used_ = 0;
        o.page_size_ = kBasePageSize4KB;
        o.used_large_pages_ = false;
        o.executable_ = false;
    }

    bool allocate(std::size_t minBytes, bool tryLargePages, std::string& err) {
        release();
        if (minBytes == 0) {
            err = "Arena size must be > 0";
            return false;
        }
        const auto cap = queryLargePageSupport();
        if (tryLargePages && cap.supported && cap.large_page_bytes >= kLargePageSize2MB) {
            const std::size_t lpSize = roundUpTo(minBytes, cap.large_page_bytes);
#if defined(_WIN32)
            void* p = VirtualAlloc(nullptr, lpSize, MEM_COMMIT | MEM_RESERVE | MEM_LARGE_PAGES, PAGE_READWRITE);
            if (p) {
                ptr_ = static_cast<std::uint8_t*>(p);
                capacity_ = lpSize;
                page_size_ = cap.large_page_bytes;
                used_large_pages_ = true;
                return true;
            }
#elif defined(__linux__) && defined(MAP_HUGETLB)
            void* p = mmap(nullptr, lpSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB, -1, 0);
            if (p != MAP_FAILED) {
                ptr_ = static_cast<std::uint8_t*>(p);
                capacity_ = lpSize;
                page_size_ = cap.large_page_bytes;
                used_large_pages_ = true;
                return true;
            }
#endif
            // Silent fallback to 4 KB below if contiguous 2 MB pages cannot be reserved.
        }

        const std::size_t baseSize = roundUpTo(minBytes, kBasePageSize4KB);
#if defined(_WIN32)
        void* p = VirtualAlloc(nullptr, baseSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!p) {
            err = "VirtualAlloc(4KB RW) failed";
            return false;
        }
#else
        void* p = mmap(nullptr, baseSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) {
            err = "mmap(4KB RW) failed";
            return false;
        }
#endif
        ptr_ = static_cast<std::uint8_t*>(p);
        capacity_ = baseSize;
        page_size_ = kBasePageSize4KB;
        used_large_pages_ = false;
        return true;
    }

    // Sub-allocates aligned slice inside the arena (RW phase only).
    std::uint8_t* bumpAlloc(std::size_t bytes, std::size_t align = 64) {
        if (!ptr_ || executable_ || bytes == 0) return nullptr;
        const std::size_t off = roundUpTo(used_, align);
        if (off + bytes > capacity_) return nullptr;
        std::uint8_t* out = ptr_ + off;
        used_ = off + bytes;
        return out;
    }

    // W^X transition: RW -> RX so kernels placed inside the arena can execute safely.
    bool sealExecutable(std::string& err) {
        if (!ptr_ || capacity_ == 0) {
            err = "Arena not allocated";
            return false;
        }
        if (executable_) return true;
#if defined(_WIN32)
        DWORD oldProt = 0;
        if (!VirtualProtect(ptr_, capacity_, PAGE_EXECUTE_READ, &oldProt)) {
            err = "VirtualProtect(RX) denied on arena";
            return false;
        }
        FlushInstructionCache(GetCurrentProcess(), ptr_, capacity_);
#else
        if (mprotect(ptr_, capacity_, PROT_READ | PROT_EXEC) != 0) {
            err = "mprotect(RX) denied on arena";
            return false;
        }
#endif
        executable_ = true;
        return true;
    }

    void release() {
        if (!ptr_) return;
#if defined(_WIN32)
        VirtualFree(ptr_, 0, MEM_RELEASE);
#else
        munmap(ptr_, capacity_);
#endif
        ptr_ = nullptr;
        capacity_ = 0;
        used_ = 0;
        page_size_ = kBasePageSize4KB;
        used_large_pages_ = false;
        executable_ = false;
    }

    std::uint8_t* data() const { return ptr_; }
    std::size_t capacity() const { return capacity_; }
    std::size_t used() const { return used_; }
    std::size_t pageSizeBytes() const { return page_size_; }
    bool usedLargePages() const { return used_large_pages_; }
    bool isExecutable() const { return executable_; }
    std::size_t estimatedTlbEntries4KB() const { return capacity_ / kBasePageSize4KB; }
    std::size_t estimatedTlbEntriesUsed() const { return page_size_ ? (capacity_ / page_size_) : 0; }

private:
    std::uint8_t* ptr_ = nullptr;
    std::size_t capacity_ = 0;
    std::size_t used_ = 0;
    std::size_t page_size_ = kBasePageSize4KB;
    bool used_large_pages_ = false;
    bool executable_ = false;
};

// ================= 2. Working Set Stability Controller (Module 4) =================

struct WorkingSetPolicyConfig {
    std::size_t min_free_ram_bytes     = 2048ull * 1024ull * 1024ull; // Require >= 2 GB free to raise floor
    std::size_t backoff_free_ram_bytes = 1536ull * 1024ull * 1024ull; // Back off automatically if < 1.5 GB free
    double min_free_ram_pct            = 12.0;                        // Or < 12% system RAM free
    std::size_t min_floor_bytes        = 512ull * 1024ull * 1024ull;  // 512 MB minimum safe floor
    std::size_t max_floor_bytes        = 6144ull * 1024ull * 1024ull; // Cap floor at 6 GB
    double fault_spike_per_sec         = 250.0;                       // Trigger prefetch/hold when faults spike
};

struct MemoryTelemetrySample {
    std::uint64_t total_phys_bytes = 0;
    std::uint64_t avail_phys_bytes = 0;
    std::uint64_t process_working_set_bytes = 0;
    std::uint64_t page_fault_count = 0;
    std::uint64_t timestamp_ms = 0;
};

enum class WorkingSetAction : std::uint8_t {
    NoOp                  = 0,
    PrefetchAndRaiseFloor = 1,
    HoldFloor             = 2,
    AutoBackoffRestore    = 3,
    RestoreOnF2           = 4
};

inline const char* workingSetActionName(WorkingSetAction a) {
    switch (a) {
    case WorkingSetAction::NoOp:                  return "NO_OP";
    case WorkingSetAction::PrefetchAndRaiseFloor: return "PREFETCH_AND_RAISE_FLOOR";
    case WorkingSetAction::HoldFloor:             return "HOLD_FLOOR";
    case WorkingSetAction::AutoBackoffRestore:    return "AUTO_BACKOFF_RESTORE";
    case WorkingSetAction::RestoreOnF2:           return "RESTORE_ON_F2";
    }
    return "UNKNOWN";
}

struct WorkingSetDecision {
    WorkingSetAction action = WorkingSetAction::NoOp;
    std::size_t target_min_ws_bytes = 0;
    std::size_t target_max_ws_bytes = 0;
    bool prefetch_requested = false;
    double faults_per_sec = 0.0;
    double free_ram_pct = 0.0;
    std::string reason;
};

// Pure decision function (100% deterministic and unit-testable on any OS)
inline WorkingSetDecision evaluateWorkingSetPolicy(const WorkingSetPolicyConfig& cfg,
                                                   const MemoryTelemetrySample& prev,
                                                   const MemoryTelemetrySample& cur,
                                                   bool floorCurrentlyActive) {
    WorkingSetDecision d{};
    if (cur.total_phys_bytes > 0) {
        d.free_ram_pct = (static_cast<double>(cur.avail_phys_bytes) * 100.0) /
                         static_cast<double>(cur.total_phys_bytes);
    }
    if (cur.timestamp_ms > prev.timestamp_ms && cur.page_fault_count >= prev.page_fault_count) {
        const double dtSec = static_cast<double>(cur.timestamp_ms - prev.timestamp_ms) / 1000.0;
        if (dtSec > 0.0) {
            d.faults_per_sec = static_cast<double>(cur.page_fault_count - prev.page_fault_count) / dtSec;
        }
    }

    const bool lowRamPressure = (cur.avail_phys_bytes < cfg.backoff_free_ram_bytes) ||
                                (cur.total_phys_bytes > 0 && d.free_ram_pct < cfg.min_free_ram_pct);
    if (lowRamPressure) {
        d.action = floorCurrentlyActive ? WorkingSetAction::AutoBackoffRestore : WorkingSetAction::NoOp;
        d.reason = "Free physical RAM below safety threshold; auto-backoff avoids worsening paging";
        return d;
    }

    const bool enoughRamToRaise = cur.avail_phys_bytes >= cfg.min_free_ram_bytes;
    const bool firstAttach = !floorCurrentlyActive;
    const bool faultSpike = d.faults_per_sec >= cfg.fault_spike_per_sec;

    if (enoughRamToRaise && (firstAttach || faultSpike)) {
        const std::size_t desiredBase = static_cast<std::size_t>(
            std::max<std::uint64_t>(cur.process_working_set_bytes, cfg.min_floor_bytes));
        const std::size_t maxSafeByAvail = static_cast<std::size_t>(
            cur.avail_phys_bytes > cfg.min_free_ram_bytes
                ? (cur.avail_phys_bytes - cfg.min_free_ram_bytes) / 2u + cur.process_working_set_bytes
                : cur.process_working_set_bytes);
        const std::size_t targetMin = std::min({desiredBase, maxSafeByAvail, cfg.max_floor_bytes});
        const std::size_t targetMax = std::max(targetMin * 2u, targetMin + kLargePageSize2MB * 16u);

        d.action = WorkingSetAction::PrefetchAndRaiseFloor;
        d.target_min_ws_bytes = targetMin;
        d.target_max_ws_bytes = targetMax;
        d.prefetch_requested = true;
        d.reason = firstAttach
            ? "Initial F1 prefetch + safe working-set floor to prevent trimming"
            : "Page-fault spike detected; prefetching hot regions and stabilizing floor";
        return d;
    }

    if (floorCurrentlyActive) {
        d.action = WorkingSetAction::HoldFloor;
        d.reason = "Working-set floor stable with healthy free RAM";
    }
    return d;
}

inline MemoryTelemetrySample sampleSystemMemory() {
    MemoryTelemetrySample s{};
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    s.timestamp_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
#if defined(_WIN32)
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        s.total_phys_bytes = static_cast<std::uint64_t>(ms.ullTotalPhys);
        s.avail_phys_bytes = static_cast<std::uint64_t>(ms.ullAvailPhys);
    }
#elif defined(__linux__)
    std::ifstream f("/proc/meminfo");
    std::string line;
    while (std::getline(f, line)) {
        if (line.rfind("MemTotal:", 0) == 0) {
            std::size_t pos = line.find_first_of("0123456789");
            if (pos != std::string::npos) s.total_phys_bytes = std::strtoull(line.c_str() + pos, nullptr, 10) * 1024ull;
        } else if (line.rfind("MemAvailable:", 0) == 0) {
            std::size_t pos = line.find_first_of("0123456789");
            if (pos != std::string::npos) s.avail_phys_bytes = std::strtoull(line.c_str() + pos, nullptr, 10) * 1024ull;
        }
    }
#endif
    return s;
}

// Reversible external controller (safe even with anti-cheat because it uses only OS memory hints).
class WorkingSetStabilityController {
public:
    bool floorActive() const { return floor_active_; }
    const WorkingSetDecision& lastDecision() const { return last_decision_; }

    WorkingSetDecision evaluateAndApplyMockOrLive(const WorkingSetPolicyConfig& cfg,
                                                  const MemoryTelemetrySample& sample) {
        const auto decision = evaluateWorkingSetPolicy(cfg, prev_sample_, sample, floor_active_);
        prev_sample_ = sample;
        last_decision_ = decision;
        if (decision.action == WorkingSetAction::PrefetchAndRaiseFloor) {
            if (!floor_active_) {
                saved_min_ws_ = sample.process_working_set_bytes;
                saved_max_ws_ = sample.process_working_set_bytes * 2u;
                floor_active_ = true;
            }
            applied_min_ws_ = decision.target_min_ws_bytes;
            applied_max_ws_ = decision.target_max_ws_bytes;
        } else if (decision.action == WorkingSetAction::AutoBackoffRestore) {
            floor_active_ = false;
            applied_min_ws_ = saved_min_ws_;
            applied_max_ws_ = saved_max_ws_;
        }
        return decision;
    }

    WorkingSetDecision restoreOnF2() {
        WorkingSetDecision d{};
        d.action = WorkingSetAction::RestoreOnF2;
        d.target_min_ws_bytes = saved_min_ws_;
        d.target_max_ws_bytes = saved_max_ws_;
        d.reason = "F2 disabled: restored original process working-set limits";
        floor_active_ = false;
        applied_min_ws_ = saved_min_ws_;
        applied_max_ws_ = saved_max_ws_;
        last_decision_ = d;
        return d;
    }

#if defined(_WIN32)
    // Live Windows external Working Set stabilizer (100% reversible via restoreProcessOnF2).
    // NOTE: Requires PROCESS_SET_QUOTA | PROCESS_QUERY_INFORMATION. Fails gracefully if denied.
    bool applyToWindowsProcess(HANDLE hProcess, const WorkingSetPolicyConfig& cfg,
                               void* hotRegionAddr, std::size_t hotRegionBytes) {
        if (!hProcess) return false;
        MemoryTelemetrySample s = sampleSystemMemory();
        PROCESS_MEMORY_COUNTERS pmc{};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(hProcess, &pmc, sizeof(pmc))) {
            s.process_working_set_bytes = static_cast<std::uint64_t>(pmc.WorkingSetSize);
            s.page_fault_count = static_cast<std::uint64_t>(pmc.PageFaultCount);
        }
        if (!have_win_saved_) {
            SIZE_T origMin = 0, origMax = 0;
            DWORD origFlags = 0;
            if (GetProcessWorkingSetSizeEx(hProcess, &origMin, &origMax, &origFlags)) {
                win_saved_min_ = origMin;
                win_saved_max_ = origMax;
                win_saved_flags_ = origFlags;
                have_win_saved_ = true;
            }
        }
        const auto d = evaluateAndApplyMockOrLive(cfg, s);
        if (d.action == WorkingSetAction::PrefetchAndRaiseFloor) {
            if (d.prefetch_requested && hotRegionAddr && hotRegionBytes > 0) {
                using PrefetchFn = BOOL(WINAPI*)(HANDLE, ULONG_PTR, PWIN32_MEMORY_RANGE_ENTRY, ULONG);
                HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
                auto pPrefetch = k32 ? reinterpret_cast<PrefetchFn>(GetProcAddress(k32, "PrefetchVirtualMemory")) : nullptr;
                if (pPrefetch) {
                    WIN32_MEMORY_RANGE_ENTRY entry{};
                    entry.VirtualAddress = hotRegionAddr;
                    entry.NumberOfBytes = hotRegionBytes;
                    pPrefetch(hProcess, 1, &entry, 0);
                }
            }
            SetProcessWorkingSetSizeEx(hProcess, d.target_min_ws_bytes, d.target_max_ws_bytes,
                                       QUOTA_LIMITS_HARDWS_MIN_DISABLE | QUOTA_LIMITS_HARDWS_MAX_DISABLE);
            return true;
        }
        if (d.action == WorkingSetAction::AutoBackoffRestore && have_win_saved_) {
            SetProcessWorkingSetSizeEx(hProcess, win_saved_min_, win_saved_max_, win_saved_flags_);
        }
        return false;
    }

    void restoreWindowsProcessOnF2(HANDLE hProcess) {
        if (hProcess && have_win_saved_) {
            SetProcessWorkingSetSizeEx(hProcess, win_saved_min_, win_saved_max_, win_saved_flags_);
        }
        restoreOnF2();
    }
#endif

private:
    MemoryTelemetrySample prev_sample_{};
    WorkingSetDecision last_decision_{};
    bool floor_active_ = false;
    std::size_t saved_min_ws_ = 0;
    std::size_t saved_max_ws_ = 0;
    std::size_t applied_min_ws_ = 0;
    std::size_t applied_max_ws_ = 0;
#if defined(_WIN32)
    bool have_win_saved_ = false;
    SIZE_T win_saved_min_ = 0;
    SIZE_T win_saved_max_ = 0;
    DWORD win_saved_flags_ = 0;
#endif
};

// ================= 3. Centralized DLL/API Layer + Anti-Cheat Guard (Module 5) =================

inline std::string toLowerAscii(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

struct AntiCheatCheckResult {
    bool detected = false;
    std::string matched_signature;
    std::string matched_source;
};

// Checks foreground exe, loaded modules, and active services against known anti-cheat signatures.
inline AntiCheatCheckResult detectAntiCheatSignature(const std::string& exeName,
                                                     const std::vector<std::string>& loadedModules = {},
                                                     const std::vector<std::string>& runningServices = {}) {
    static const char* kSignatures[] = {
        "easyanticheat", "eac_launcher", "eac_service", "start_protected_game",
        "battleye", "beservice", "beclient", "bedaisy",
        "vanguard", "vgk.sys", "vgk", "vgc.exe",
        "ricochet", "randgrid.sys",
        "faceit", "faceitclient", "faceitservice",
        "eaanticheat", "eaac",
        "gameguard", "nprotect", "npggnt",
        "punkbuster", "pnkbstra", "pnkbstrb",
        "xigncode", "equ8", "ace-guard", "ace-base"
    };

    auto scan = [&](const std::string& text, const char* source) -> AntiCheatCheckResult {
        const std::string low = toLowerAscii(text);
        for (const char* sig : kSignatures) {
            if (low.find(sig) != std::string::npos) {
                return {true, sig, source};
            }
        }
        return {};
    };

    if (auto r = scan(exeName, "exe"); r.detected) return r;
    for (const auto& m : loadedModules) {
        if (auto r = scan(m, "module"); r.detected) return r;
    }
    for (const auto& s : runningServices) {
        if (auto r = scan(s, "service"); r.detected) return r;
    }
    return {};
}

enum class CentralizedRuntimeMode : std::uint8_t {
    ExternalSafeOnly       = 0, // Anti-cheat detected OR validation failed -> zero DLL load
    CentralizedApiAttached = 1, // No anti-cheat + validated SHCC v2 -> compatible calls routed
    DetachedRestored       = 2  // Cleanly unloaded on F2 or game exit
};

inline const char* centralizedModeName(CentralizedRuntimeMode m) {
    switch (m) {
    case CentralizedRuntimeMode::ExternalSafeOnly:       return "EXTERNAL_SAFE_ONLY";
    case CentralizedRuntimeMode::CentralizedApiAttached: return "CENTRALIZED_API_ATTACHED";
    case CentralizedRuntimeMode::DetachedRestored:       return "DETACHED_RESTORED";
    }
    return "UNKNOWN";
}

struct CentralizedManifestEntry {
    std::string api_name;
    std::uint64_t expected_backend_key_hash = 0;
    std::uint32_t expected_crc32 = 0;
    std::uint64_t expected_fnv1a64 = 0;
    std::vector<std::uint8_t> artifact_bytes; // SHCC v2 code bytes stored in X99FPSOPT central folder
};

struct CentralizedDispatchCounters {
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;
    std::uint64_t invalids = 0;
    std::uint64_t anti_cheat_blocks = 0;
    std::uint64_t game_folder_files_written = 0; // Always 0 by design
};

// Centralized SHCC v2 API layer: keeps all proxy metadata/artifacts in X99FPSOPT's own folder,
// checks anti-cheat FIRST, validates integrity + backend_key_hash, and dispatches compatible
// calls to pre-compiled native kernels without recompiling during gameplay.
class CentralizedApiLayer {
public:
    explicit CentralizedApiLayer(std::string centralDir = "X99FPSOPT_CENTRAL_CACHE")
        : central_dir_(std::move(centralDir)) {}

    CentralizedRuntimeMode mode() const { return mode_; }
    const std::string& centralDir() const { return central_dir_; }
    const std::string& lastStatus() const { return last_status_; }
    const CentralizedDispatchCounters& counters() const { return counters_; }

    // Registers & validates a centralized artifact entry before gameplay (e.g. during warmup).
    bool registerArtifact(const CentralizedManifestEntry& entry, std::uint64_t activeBackendHash) {
        if (entry.api_name.empty() || entry.artifact_bytes.empty()) {
            ++counters_.invalids;
            last_status_ = "Rejected empty manifest entry";
            return false;
        }
        if (entry.expected_backend_key_hash != activeBackendHash) {
            ++counters_.invalids;
            last_status_ = "Rejected manifest entry: backend_key_hash mismatch";
            return false;
        }
        const std::uint32_t crc = shadercpu::crc32(entry.artifact_bytes.data(), entry.artifact_bytes.size());
        const std::uint64_t fnv = r8::computeCodeFnv64(entry.artifact_bytes);
        if (crc != entry.expected_crc32 || fnv != entry.expected_fnv1a64) {
            ++counters_.invalids;
            last_status_ = "Rejected manifest entry: CRC32/FNV1a-64 integrity mismatch";
            return false;
        }
        r8::ExecutableCodeBuffer exec;
        std::string err;
        if (!exec.loadWx(entry.artifact_bytes, err)) {
            ++counters_.invalids;
            last_status_ = "Rejected manifest entry: W^X load failed (" + err + ")";
            return false;
        }
        loaded_fn_ = exec.as<r8::NativeFmaFn>();
        active_code_ = std::move(exec);
        active_api_name_ = entry.api_name;
        last_status_ = "Validated and staged centralized artifact: " + entry.api_name;
        return true;
    }

    // F1 attach gate: ALWAYS checks anti-cheat first, NEVER copies files into the game directory.
    CentralizedRuntimeMode attachForGame(const std::string& exeName,
                                         const std::vector<std::string>& loadedModules = {},
                                         const std::vector<std::string>& runningServices = {}) {
        const auto ac = detectAntiCheatSignature(exeName, loadedModules, runningServices);
        if (ac.detected) {
            ++counters_.anti_cheat_blocks;
            mode_ = CentralizedRuntimeMode::ExternalSafeOnly;
            last_status_ = "Anti-cheat detected (" + ac.matched_signature + " via " + ac.matched_source +
                           "): DLL layer BLOCKED; running external safe mode only";
            return mode_;
        }
        if (!loaded_fn_) {
            ++counters_.misses;
            mode_ = CentralizedRuntimeMode::ExternalSafeOnly;
            last_status_ = "No validated centralized SHCC v2 artifact staged; staying in external safe mode";
            return mode_;
        }
        mode_ = CentralizedRuntimeMode::CentralizedApiAttached;
        last_status_ = "Attached centralized SHCC v2 API layer (0 files copied into game folder)";
        return mode_;
    }

    // Routes compatible FmaAffine call through the pre-compiled SHCC v2 native kernel (zero recompile).
    bool dispatchFmaAffine(const std::string& apiName, const float* in, float* out,
                           std::size_t n, const float* params) {
        if (mode_ != CentralizedRuntimeMode::CentralizedApiAttached || !loaded_fn_) {
            ++counters_.misses;
            return false;
        }
        if (apiName != active_api_name_) {
            ++counters_.misses;
            return false;
        }
        if (!in || !out || !params) {
            ++counters_.invalids;
            return false;
        }
        loaded_fn_(in, out, n, params);
        ++counters_.hits;
        return true;
    }

    // F2 or game-exit detach: cleanly releases native code mapping and restores state.
    void detachAndRestore() {
        loaded_fn_ = nullptr;
        active_code_.release();
        active_api_name_.clear();
        mode_ = CentralizedRuntimeMode::DetachedRestored;
        last_status_ = "Centralized SHCC v2 API layer detached cleanly; 0 files left in game folder";
    }

private:
    std::string central_dir_;
    std::string active_api_name_;
    std::string last_status_;
    CentralizedRuntimeMode mode_ = CentralizedRuntimeMode::DetachedRestored;
    CentralizedDispatchCounters counters_{};
    r8::ExecutableCodeBuffer active_code_{};
    r8::NativeFmaFn loaded_fn_ = nullptr;
};

} // namespace r9
} // namespace shadercpu

#endif
