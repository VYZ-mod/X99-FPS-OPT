#ifndef SHADERCPU_V7_WIN_RUNTIME_HPP
#define SHADERCPU_V7_WIN_RUNTIME_HPP

#include "shadercpu_v7_profiles.hpp"
#include "shadercpu_v7_f1_policy.hpp"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#  include <windows.h>
#  include <tlhelp32.h>
#  include <powrprof.h>
#  include <psapi.h>
#endif

namespace shadercpu {

inline bool isEssentialSystemProcessAscii(const std::string& exeName) {
    std::string lower = exeName;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    static const char* const kProtected[] = {
        "system", "idle", "registry", "smss.exe", "csrss.exe", "wininit.exe",
        "winlogon.exe", "services.exe", "lsass.exe", "lsaiso.exe", "svchost.exe",
        "fontdrvhost.exe", "dwm.exe", "explorer.exe", "sihost.exe", "ctfmon.exe",
        "audiodg.exe", "spoolsv.exe", "taskhostw.exe", "searchhost.exe",
        "startmenuexperiencehost.exe", "runtimebroker.exe", "shellexperiencehost.exe",
        "msmpeng.exe", "mpdefendercoreservice.exe", "securityhealthservice.exe",
        "securityhealthsystray.exe", "nissrv.exe", "smartscreen.exe",
        "memory compression", "conhost.exe", "dashost.exe", "dllhost.exe",
        "x99fpsopt.exe", "shadercpu.exe", "a2_0_foregroundautolease.exe"
    };
    for (const char* name : kProtected) {
        if (lower == name) return true;
    }
    return false;
}

inline bool shouldApplyBackgroundMemThrottle(const BinaryProfileV3& profile,
                                             const F1RuntimeDecision& decision) {
    if (decision.ram_bw_cap) return true;
    if (profile.windows_env.memory_pressure_pct >= 65) return true;
    if (profile.restore_policy.allow_bg_memory_priority != 0) return true;
    return false;
}

inline bool shouldSwitchToHighPerfPower(const BinaryProfileV3& profile,
                                        const F1RuntimeDecision& decision = F1RuntimeDecision{}) {
    const std::string plan = profile.windows_env.power_scheme;
    if (decision.int_dep_boost && plan.find("High") == std::string::npos && plan.find("Ultimate") == std::string::npos) return true;
    if (plan.find("Balanced") != std::string::npos) return true;
    if (plan.find("Power Saver") != std::string::npos) return true;
    return false;
}

struct BgProcessLeaseEntry {
    std::uint32_t pid = 0;
    std::uint32_t old_priority_class = 0;
    std::uint32_t old_mem_priority = 5; // MEMORY_PRIORITY_NORMAL
    bool prio_changed = false;
    bool mem_changed = false;
#if defined(_WIN32)
    HANDLE handle = nullptr;
#endif
};

struct WinRuntimeLease {
    bool active = false;
    bool game_prio_changed = false;
    bool power_plan_changed = false;
    bool cpu_sets_changed = false;
    std::uint32_t game_pid = 0;
    std::uint32_t old_game_prio = 0;
    int bg_throttled_count = 0;
    std::string active_tags;
    std::vector<BgProcessLeaseEntry> bg_entries;
#if defined(_WIN32)
    HANDLE game_handle = nullptr;
    GUID old_power_guid{};
#endif

    void clearStateOnly() {
        active = false;
        game_prio_changed = false;
        power_plan_changed = false;
        cpu_sets_changed = false;
        game_pid = 0;
        old_game_prio = 0;
        bg_throttled_count = 0;
        active_tags.clear();
        bg_entries.clear();
    }

    void restore() {
#if defined(_WIN32)
        // 1. Restore background processes (priority & memory priority)
        for (auto& e : bg_entries) {
            if (e.handle) {
                if (e.prio_changed) {
                    SetPriorityClass(e.handle, e.old_priority_class);
                }
                if (e.mem_changed) {
                    using FnSetProcInfo = BOOL(WINAPI*)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
                    static FnSetProcInfo fnSet = reinterpret_cast<FnSetProcInfo>(
                        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation"));
                    if (fnSet) {
                        MEMORY_PRIORITY_INFORMATION mpi{};
                        mpi.MemoryPriority = e.old_mem_priority;
                        fnSet(e.handle, ProcessMemoryPriority, &mpi, sizeof(mpi));
                    }
                }
                CloseHandle(e.handle);
                e.handle = nullptr;
            }
        }
        // 2. Restore game priority & clear soft CPU Sets
        if (game_handle) {
            if (game_prio_changed) {
                SetPriorityClass(game_handle, old_game_prio);
            }
            if (cpu_sets_changed) {
                using FnSetCpuSets = BOOL(WINAPI*)(HANDLE, const ULONG*, ULONG);
                static FnSetCpuSets fnSets = reinterpret_cast<FnSetCpuSets>(
                    GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessDefaultCpuSets"));
                if (fnSets) {
                    fnSets(game_handle, nullptr, 0); // Reset to unrestricted default
                }
            }
            CloseHandle(game_handle);
            game_handle = nullptr;
        }
        // 3. Restore original Windows power scheme GUID
        if (power_plan_changed) {
            PowerSetActiveScheme(nullptr, &old_power_guid);
        }
#endif
        clearStateOnly();
    }

    bool apply(std::uint32_t targetPid,
               const BinaryProfileV3& profile,
               const F1RuntimeDecision& decision,
               const std::vector<std::uint8_t>& preferredLogicalCpus) {
        restore();
        if (targetPid == 0) return false;
        game_pid = targetPid;
        std::vector<std::string> tags;

#if defined(_WIN32)
        // A. Game process: reversible ABOVE_NORMAL priority boost (never REALTIME)
        game_handle = OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, targetPid);
        if (game_handle) {
            const DWORD cur = GetPriorityClass(game_handle);
            if (cur != 0 && cur != ABOVE_NORMAL_PRIORITY_CLASS && cur != HIGH_PRIORITY_CLASS && cur != REALTIME_PRIORITY_CLASS) {
                old_game_prio = cur;
                if (SetPriorityClass(game_handle, ABOVE_NORMAL_PRIORITY_CLASS)) {
                    game_prio_changed = true;
                    tags.push_back("GAME-PRIO");
                }
            }

            // B. Optional soft CPU Sets when L3 contention or SIMD isolation was measured
            if ((decision.l1l2_cache_isolate || decision.l3_contention_throttle || decision.simd_phys_isolate) && !preferredLogicalCpus.empty()) {
                using FnGetCpuSets = BOOL(WINAPI*)(PSYSTEM_CPU_SET_INFORMATION, ULONG, PULONG, HANDLE, ULONG);
                using FnSetCpuSets = BOOL(WINAPI*)(HANDLE, const ULONG*, ULONG);
                static FnGetCpuSets fnGet = reinterpret_cast<FnGetCpuSets>(
                    GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetSystemCpuSetInformation"));
                static FnSetCpuSets fnSet = reinterpret_cast<FnSetCpuSets>(
                    GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessDefaultCpuSets"));
                if (fnGet && fnSet) {
                    ULONG needed = 0;
                    fnGet(nullptr, 0, &needed, game_handle, 0);
                    if (needed > 0) {
                        std::vector<unsigned char> buf(needed);
                        if (fnGet(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data()), needed, &needed, game_handle, 0)) {
                            std::vector<ULONG> chosenIds;
                            ULONG off = 0;
                            while (off < needed) {
                                auto* info = reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buf.data() + off);
                                if (!info->Size) break;
                                if (info->Type == CpuSetInformation && info->CpuSet.Group == 0) {
                                    const std::uint8_t lp = static_cast<std::uint8_t>(info->CpuSet.LogicalProcessorIndex);
                                    if (std::find(preferredLogicalCpus.begin(), preferredLogicalCpus.end(), lp) != preferredLogicalCpus.end()) {
                                        chosenIds.push_back(info->CpuSet.Id);
                                    }
                                }
                                off += info->Size;
                            }
                            if (!chosenIds.empty() && fnSet(game_handle, chosenIds.data(), static_cast<ULONG>(chosenIds.size()))) {
                                cpu_sets_changed = true;
                                tags.push_back("CPU-SETS");
                            }
                        }
                    }
                }
            }
        }

        // C. Reversible Windows power plan switch -> High Performance (restored on F2/exit)
        if (shouldSwitchToHighPerfPower(profile, decision)) {
            GUID* cur = nullptr;
            if (PowerGetActiveScheme(nullptr, &cur) == ERROR_SUCCESS && cur) {
                static const GUID kHighPerf = {0x8c5e7fda,0xe8bf,0x4a96,{0x9a,0x85,0xa6,0xe2,0x3a,0x8c,0x63,0x5c}};
                if (std::memcmp(cur, &kHighPerf, sizeof(GUID)) != 0) {
                    old_power_guid = *cur;
                    if (PowerSetActiveScheme(nullptr, &kHighPerf) == ERROR_SUCCESS) {
                        power_plan_changed = true;
                        tags.push_back("PWR-HIGH");
                    }
                }
                LocalFree(cur);
            }
        }

        // D. Reversible background process throttling (non-essential only, never kills anything)
        if (shouldApplyBackgroundMemThrottle(profile, decision)) {
            HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snap != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
                if (Process32FirstW(snap, &pe)) {
                    do {
                        const DWORD pid = pe.th32ProcessID;
                        if (pid <= 4 || pid == targetPid || pid == GetCurrentProcessId()) {
                            pe.dwSize = sizeof(pe);
                            continue;
                        }
                        std::string exeAscii;
                        for (const wchar_t* w = pe.szExeFile; *w; ++w) {
                            exeAscii.push_back((*w >= 32 && *w < 127) ? static_cast<char>(*w) : '?');
                        }
                        if (isEssentialSystemProcessAscii(exeAscii)) {
                            pe.dwSize = sizeof(pe);
                            continue;
                        }
                        HANDLE hp = OpenProcess(PROCESS_SET_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                        if (hp) {
                            BgProcessLeaseEntry entry{};
                            entry.pid = pid;
                            entry.handle = hp;
                            const DWORD oldPrio = GetPriorityClass(hp);
                            if (oldPrio == NORMAL_PRIORITY_CLASS || oldPrio == ABOVE_NORMAL_PRIORITY_CLASS) {
                                entry.old_priority_class = oldPrio;
                                if (SetPriorityClass(hp, BELOW_NORMAL_PRIORITY_CLASS)) {
                                    entry.prio_changed = true;
                                }
                            }
                            using FnGetProcInfo = BOOL(WINAPI*)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
                            using FnSetProcInfo = BOOL(WINAPI*)(HANDLE, PROCESS_INFORMATION_CLASS, LPVOID, DWORD);
                            static FnGetProcInfo fnGetInfo = reinterpret_cast<FnGetProcInfo>(
                                GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetProcessInformation"));
                            static FnSetProcInfo fnSetInfo = reinterpret_cast<FnSetProcInfo>(
                                GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation"));
                            if (fnGetInfo && fnSetInfo) {
                                MEMORY_PRIORITY_INFORMATION curMem{};
                                if (fnGetInfo(hp, ProcessMemoryPriority, &curMem, sizeof(curMem)) &&
                                    curMem.MemoryPriority > MEMORY_PRIORITY_LOW) {
                                    entry.old_mem_priority = curMem.MemoryPriority;
                                    MEMORY_PRIORITY_INFORMATION lowMem{};
                                    lowMem.MemoryPriority = MEMORY_PRIORITY_LOW;
                                    if (fnSetInfo(hp, ProcessMemoryPriority, &lowMem, sizeof(lowMem))) {
                                        entry.mem_changed = true;
                                    }
                                }
                            }
                            if (entry.prio_changed || entry.mem_changed) {
                                bg_entries.push_back(entry);
                                ++bg_throttled_count;
                            } else {
                                CloseHandle(hp);
                            }
                        }
                        pe.dwSize = sizeof(pe);
                    } while (Process32NextW(snap, &pe) && bg_entries.size() < 48);
                }
                CloseHandle(snap);
            }
            if (bg_throttled_count > 0) {
                tags.push_back("BG-" + std::to_string(bg_throttled_count));
            }
        }
#else
        (void)preferredLogicalCpus;
        if (shouldSwitchToHighPerfPower(profile, decision)) {
            power_plan_changed = true;
            tags.push_back("PWR-HIGH");
        }
        if (shouldApplyBackgroundMemThrottle(profile, decision)) {
            tags.push_back("BG-READY");
        }
#endif

        active = true;
        active_tags.clear();
        for (std::size_t i = 0; i < tags.size(); ++i) {
            if (i) active_tags += "+";
            active_tags += tags[i];
        }
        return true;
    }
};


// V7.5 REAL: Explicit opt-in positive allowlist for background throttling.
// Never throttles arbitrary processes by denylist alone! Essential system processes
// remain permanently blocked even if mistakenly added to the allowlist.
inline bool isBgThrottleAllowedOptIn(const std::string& exeName,
                                     bool userOptInEnabled,
                                     const std::vector<std::string>& allowlist) {
    if (!userOptInEnabled) return false;
    if (isEssentialSystemProcessAscii(exeName)) return false;
    std::string lower = exeName;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const auto& entry : allowlist) {
        std::string a = entry;
        std::transform(a.begin(), a.end(), a.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!a.empty() && lower == a) return true;
    }
    return false;
}

} // namespace shadercpu

#endif
