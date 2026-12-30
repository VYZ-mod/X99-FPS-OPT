#ifndef X99FPSOPT_GPU_MSI_AFFINITY_HPP
#define X99FPSOPT_GPU_MSI_AFFINITY_HPP

// ShaderCPU R12 — Reversible User-Mode GPU MSI/MSI-X Affinity & Physical-Core Ring Selector
// Rules:
//   - Zero kernel drivers, zero C-States changes, zero BIOS edits, zero interrupt-coalescing disables.
//   - Never uses hardcoded 7-core / 14-core masks or guessed APIC IDs.
//   - Always generates a complete .reg rollback backup before any optional registry change.
//   - Keeps SMT enabled globally; critical-thread selection picks 1 thread/physical core dynamically.

#include "../core/shadercpu_r12_broadwell.hpp"
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace shadercpu {
namespace r12 {

struct GpuMsiSnapshot {
    std::string pci_instance_key; // e.g. PCI\VEN_10DE&DEV_XXXX&...\XXXXXXXX
    bool msi_supported = false;
    bool had_device_policy = false;
    std::uint32_t orig_device_policy = 0;
    bool had_assignment_override = false;
    std::uint64_t orig_assignment_mask = 0;
};

// Selects 1 logical thread per physical core inside the target cluster (or full CPU if cluster < 0).
// Preserves SMT globally (never disables Hyper-Threading or removes cores from Windows).
inline std::vector<std::uint32_t> selectOneThreadPerPhysicalCore(
    const std::vector<std::uint32_t>& logicalToPhysicalCore,
    const std::vector<std::uint8_t>& physicalCoreToCluster,
    int targetCluster = -1) {
    std::vector<std::uint32_t> picked;
    if (logicalToPhysicalCore.empty()) return picked;
    std::vector<bool> coreUsed(physicalCoreToCluster.empty() ? logicalToPhysicalCore.size()
                                                             : physicalCoreToCluster.size(),
                               false);
    for (std::uint32_t logicalIdx = 0; logicalIdx < logicalToPhysicalCore.size(); ++logicalIdx) {
        const std::uint32_t phys = logicalToPhysicalCore[logicalIdx];
        if (phys >= coreUsed.size()) continue;
        if (targetCluster >= 0 && phys < physicalCoreToCluster.size() &&
            static_cast<int>(physicalCoreToCluster[phys]) != targetCluster) {
            continue;
        }
        if (!coreUsed[phys]) {
            coreUsed[phys] = true;
            picked.push_back(logicalIdx);
        }
    }
    return picked;
}

inline std::uint64_t logicalListToAffinityMask64(const std::vector<std::uint32_t>& logicalIndices) {
    std::uint64_t mask = 0;
    for (std::uint32_t idx : logicalIndices) {
        if (idx < 64u) mask |= (1ull << idx);
    }
    return mask;
}

inline std::string formatHexBytesLE64(std::uint64_t v) {
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (int i = 0; i < 8; ++i) {
        if (i > 0) oss << ",";
        oss << std::setw(2) << ((v >> (i * 8)) & 0xFFu);
    }
    return oss.str();
}

// Generates a standard Windows .reg file to apply specified-processor MSI affinity (DevicePolicy=4).
inline std::string generateMsiAffinityApplyReg(const std::string& pciInstanceKey,
                                               std::uint64_t verifiedRingMask64) {
    std::ostringstream oss;
    oss << "Windows Registry Editor Version 5.00\r\n\r\n";
    oss << "[HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\" << pciInstanceKey
        << "\\Device Parameters\\Interrupt Management\\Affinity Policy]\r\n";
    oss << "\"DevicePolicy\"=dword:00000004\r\n";
    oss << "\"AssignmentSetOverride\"=hex(b):" << formatHexBytesLE64(verifiedRingMask64) << "\r\n";
    return oss.str();
}

// Generates a verbatim Windows .reg rollback file restoring the original pre-change state.
inline std::string generateMsiAffinityRollbackReg(const GpuMsiSnapshot& snap) {
    std::ostringstream oss;
    oss << "Windows Registry Editor Version 5.00\r\n\r\n";
    oss << "[HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\" << snap.pci_instance_key
        << "\\Device Parameters\\Interrupt Management\\Affinity Policy]\r\n";
    if (snap.had_device_policy) {
        oss << "\"DevicePolicy\"=dword:" << std::hex << std::setw(8) << std::setfill('0')
            << snap.orig_device_policy << "\r\n";
    } else {
        oss << "\"DevicePolicy\"=-\r\n";
    }
    if (snap.had_assignment_override) {
        oss << "\"AssignmentSetOverride\"=hex(b):" << formatHexBytesLE64(snap.orig_assignment_mask) << "\r\n";
    } else {
        oss << "\"AssignmentSetOverride\"=-\r\n";
    }
    return oss.str();
}

#if defined(_WIN32)
// Reads existing MSI affinity policy from Windows Registry (read-only; never modifies without opt-in).
inline bool readGpuMsiSnapshotWindows(const std::string& pciInstanceKey, GpuMsiSnapshot& out) {
    out = GpuMsiSnapshot{};
    out.pci_instance_key = pciInstanceKey;
    const std::string base = "SYSTEM\\CurrentControlSet\\Enum\\" + pciInstanceKey +
                             "\\Device Parameters\\Interrupt Management";
    HKEY hMsi = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, (base + "\\MessageSignaledInterruptProperties").c_str(),
                      0, KEY_READ, &hMsi) == ERROR_SUCCESS) {
        DWORD val = 0, sz = sizeof(val), type = 0;
        if (RegQueryValueExA(hMsi, "MSISupported", nullptr, &type,
                             reinterpret_cast<LPBYTE>(&val), &sz) == ERROR_SUCCESS) {
            out.msi_supported = (val != 0);
        }
        RegCloseKey(hMsi);
    }
    HKEY hAff = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, (base + "\\Affinity Policy").c_str(),
                      0, KEY_READ, &hAff) == ERROR_SUCCESS) {
        DWORD val = 0, sz = sizeof(val), type = 0;
        if (RegQueryValueExA(hAff, "DevicePolicy", nullptr, &type,
                             reinterpret_cast<LPBYTE>(&val), &sz) == ERROR_SUCCESS) {
            out.had_device_policy = true;
            out.orig_device_policy = val;
        }
        std::uint64_t qval = 0;
        sz = sizeof(qval);
        if (RegQueryValueExA(hAff, "AssignmentSetOverride", nullptr, &type,
                             reinterpret_cast<LPBYTE>(&qval), &sz) == ERROR_SUCCESS) {
            out.had_assignment_override = true;
            out.orig_assignment_mask = qval;
        }
        RegCloseKey(hAff);
    }
    return true;
}
#endif


#if defined(_WIN32)
// Dynamically finds the first Display Adapter PCI instance key (class GUID {4d36e968-e325-11ce-bfc1-08002be10318}).
inline bool findPrimaryGpuPciInstanceKeyWindows(std::string& outKey) {
    outKey.clear();
    HKEY hPci = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Enum\\PCI",
                      0, KEY_READ, &hPci) != ERROR_SUCCESS) {
        return false;
    }
    char venDev[256]{};
    for (DWORD i = 0; ; ++i) {
        DWORD vdLen = sizeof(venDev);
        if (RegEnumKeyExA(hPci, i, venDev, &vdLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        HKEY hVen = nullptr;
        if (RegOpenKeyExA(hPci, venDev, 0, KEY_READ, &hVen) != ERROR_SUCCESS) continue;
        char inst[256]{};
        for (DWORD j = 0; ; ++j) {
            DWORD inLen = sizeof(inst);
            if (RegEnumKeyExA(hVen, j, inst, &inLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
            HKEY hInst = nullptr;
            if (RegOpenKeyExA(hVen, inst, 0, KEY_READ, &hInst) != ERROR_SUCCESS) continue;
            char cls[128]{};
            DWORD clsLen = sizeof(cls), type = 0;
            if (RegQueryValueExA(hInst, "ClassGUID", nullptr, &type,
                                 reinterpret_cast<LPBYTE>(cls), &clsLen) == ERROR_SUCCESS) {
                if (_stricmp(cls, "{4d36e968-e325-11ce-bfc1-08002be10318}") == 0) {
                    outKey = std::string("PCI\\") + venDev + "\\" + inst;
                    RegCloseKey(hInst);
                    RegCloseKey(hVen);
                    RegCloseKey(hPci);
                    return true;
                }
            }
            RegCloseKey(hInst);
        }
        RegCloseKey(hVen);
    }
    RegCloseKey(hPci);
    return false;
}

// Dynamically builds logical-thread -> physical-core index map via GetLogicalProcessorInformationEx.
inline std::vector<std::uint32_t> buildLogicalToPhysicalMapWindows() {
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
    if (bytes == 0) return {};
    std::vector<std::uint8_t> buf(bytes);
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore,
            reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()), &bytes)) {
        return {};
    }
    std::vector<std::uint32_t> logToPhys(64, 0u);
    std::uint32_t maxLog = 0u;
    std::uint32_t physIdx = 0u;
    DWORD off = 0;
    while (off < bytes) {
        auto* info = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + off);
        if (info->Relationship == RelationProcessorCore) {
            for (WORD g = 0; g < info->Processor.GroupCount; ++g) {
                KAFFINITY m = info->Processor.GroupMask[g].Mask;
                for (std::uint32_t bit = 0; bit < 64u; ++bit) {
                    if (m & (static_cast<KAFFINITY>(1) << bit)) {
                        if (bit < logToPhys.size()) logToPhys[bit] = physIdx;
                        if (bit + 1u > maxLog) maxLog = bit + 1u;
                    }
                }
            }
            ++physIdx;
        }
        if (info->Size == 0) break;
        off += info->Size;
    }
    logToPhys.resize(maxLog);
    return logToPhys;
}
#endif

} // namespace r12
} // namespace shadercpu

#endif
