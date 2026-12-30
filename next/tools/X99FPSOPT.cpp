#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <powrprof.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <cwctype>
#include "../core/shadercpu_arch_style.hpp"
#include "../core/shadercpu_i18n.hpp"
#include "../core/rb_x99_v4.hpp"
#include "../core/shadercpu_v7_profiles.hpp"
#include "../core/shadercpu_v7_engine.hpp"
#include "../core/shadercpu_v75_profiles.hpp"
#include "../core/shadercpu_v75_engine.hpp"
#include "../core/shadercpu_v76_dispatch.hpp"
#include "../core/shadercpu_v77_adaptive.hpp"
#include "../core/shadercpu_r9_runtime.hpp"
#include "../core/shadercpu_r11_hook.hpp"
#include "../core/shadercpu_r12_broadwell.hpp"
#include "../core/shadercpu_r15_r2pcie_probe.hpp"
#include "../core/shadercpu_v8_abi_trainer.hpp"
#include "../core/shadercpu_v8_aot_builder.hpp"
#include "../core/shadercpu_v8_shcp5_loader.hpp"
#include "../core/shadercpu_r16_universal_policy.hpp"
#include "X99FPSOPT_GpuMsiAffinity.hpp"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "PowrProf.lib")

// Compiled into this same EXE from A2_0_ForegroundAutoLease.cpp (NO Pairlat).
bool ForegroundApplyWithProfile(const char* profilePath,
                                bool useAllPhysicalCores,
                                bool targetCpuz,
                                bool useTimer1ms,
                                int* outHotCount,
                                int* outHintedCount,
                                wchar_t* outExeName,
                                size_t outExeCap,
                                DWORD* outTargetPid,
                                std::wstring* outError,
                                std::wstring* outPolicySummary = nullptr);
void ForegroundRestoreOnce();
std::uint32_t ForegroundTickContinuousLearning(const shadercpu::v77::MultiObjectiveMetrics* curMo, bool* outRolledBack = nullptr);

namespace {
constexpr wchar_t kClass[] = L"X99FPSOPT_SHADERCPU_GUI_OFFICIAL";
constexpr wchar_t kOsdClass[] = L"X99FPSOPT_SHADERCPU_OSD_OFFICIAL";
constexpr wchar_t kProgressClass[] = L"X99FPSOPT_PROGRESS_OFFICIAL";

// Palette: Predominantly white technological canvas + crimson accent + crisp slate ink
constexpr COLORREF kColBgCanvas   = RGB(248, 250, 252); // #F8FAFC
constexpr COLORREF kColCard       = RGB(255, 255, 255); // #FFFFFF
constexpr COLORREF kColBorder     = RGB(226, 232, 240); // #E2E8F0
constexpr COLORREF kColBorderDark = RGB(203, 213, 225); // #CBD5E1
constexpr COLORREF kColAccent     = RGB(200, 16, 46);   // #C8102E (crimson)
constexpr COLORREF kColActive     = RGB(21, 128, 61);   // #15803D (forest green)
constexpr COLORREF kColWarn       = RGB(180, 83, 9);    // #B45309
constexpr COLORREF kColInkPrimary = RGB(15, 23, 42);    // #0F172A
constexpr COLORREF kColInkSub     = RGB(71, 85, 105);   // #475569
constexpr COLORREF kColInkMuted   = RGB(100, 116, 139); // #64748B
constexpr COLORREF kColTrack      = RGB(226, 232, 240); // #E2E8F0

constexpr UINT_PTR kTimer = 1;
constexpr UINT_PTR kOsdTimer = 2;
constexpr UINT_PTR kKeyPollTimer = 3;
constexpr UINT_PTR kAnimTimer = 4;
constexpr UINT_PTR kAutoTimer = 5;

constexpr UINT kShaderCpuDone = WM_APP + 18;

constexpr int kToggleButton = 11;
constexpr int kTrainButton = 12;
constexpr int kSaveBinButton = 13;
constexpr int kBeepCheckbox = 14;
constexpr int kTimer1msCheckbox = 15;
constexpr int kAllCoresCheckbox = 16;
constexpr int kCpuzCheckbox = 17;
constexpr int kAutoCheckbox = 18;
constexpr int kBudgetCombo = 19;

shadercpu::i18n::UiLang g_lang = shadercpu::i18n::UiLang::EnUS;
const shadercpu::i18n::Strings* g_tr = &shadercpu::i18n::getStrings(shadercpu::i18n::UiLang::EnUS);

struct CpuInfo {
    std::wstring brand;
    int family=0, model=0, cores=0, threads=0, llcMB=0, baseMHz=0, currentMHz=0, maxMHz=0;
    bool smtOn=false, smtMixed=false, candidate=false;
};

struct alignas(64) ProgressState {
    std::mutex mtx;
    int targetPct = 0;
    double displayPct = 0.0;
    double elapsedSec = 0.0;
    double budgetSec = 600.0;
    std::wstring stage;
    std::wstring detail;
    bool completed = false;
    bool error = false;
};

CpuInfo g_cpuInfo;
shadercpu::HardwareFingerprint g_liveHw{};
bool g_liveHwCached = false;
ProgressState g_prog;
shadercpu::BinaryProfileV3 g_lastTrained{};
shadercpu::v75::BinaryProfileV4 g_lastTrainedV4{};
bool g_hasUnsavedProfile = false;
ULONGLONG g_trainStartTick = 0;

HWND g_status=nullptr, g_cpu=nullptr, g_topology=nullptr, g_langBadge=nullptr;
HWND g_train=nullptr, g_saveBin=nullptr, g_toggle=nullptr, g_budgetCombo=nullptr;
HWND g_profile=nullptr, g_header=nullptr, g_subtitle=nullptr, g_note=nullptr;
HWND g_progBar=nullptr, g_progMeta=nullptr;
HWND g_beepCheck=nullptr, g_allCoresCheck=nullptr, g_timer1msCheck=nullptr, g_cpuzCheck=nullptr, g_autoCheck=nullptr;
HWND g_osd=nullptr;

HBRUSH g_bgBrush=nullptr, g_cardBrush=nullptr, g_accentBrush=nullptr, g_activeBrush=nullptr, g_errBrush=nullptr, g_warnBrush=nullptr, g_trackBrush=nullptr, g_badgeBrush=nullptr;
HPEN g_borderPen=nullptr, g_borderDarkPen=nullptr, g_accentPen=nullptr;
HFONT g_font=nullptr, g_boldFont=nullptr, g_smallFont=nullptr, g_titleFont=nullptr, g_osdFont=nullptr, g_badgeFont=nullptr;

std::atomic<bool> g_cancelTrain{false};
bool g_enabled=false, g_training=false, g_beepEnabled=true;
bool g_useAllCores=true, g_useTimer1ms=true, g_targetCpuz=false, g_autoMode=false;
int g_selectedMinutes=10;
bool g_activeIsCpuz=false;
bool g_f1WasDown=false, g_f2WasDown=false;
bool g_hotkeyF1Ok=false, g_hotkeyF2Ok=false;
ULONGLONG g_lastKeyTick=0;
DWORD g_pid=0;
std::wstring g_activeExe;
std::wstring g_osdText;
COLORREF g_osdBg = kColActive;

std::string g_profilePath = shadercpu::kDefaultProfileFilename;
std::string g_reportPath = "X99_OPT_REPORT.txt";
std::string g_logPath = "X99FPSOPT_F1_log.txt";
std::string g_r9CachePath = "X99_OPT_CACHE.shcc2";

// R10 live runtime state (wires all 4 priority features into F1/F2/Training)
shadercpu::r9::LargePageArena g_r9LargePageArena;
shadercpu::r9::WorkingSetStabilityController g_r9WorkingSet;
shadercpu::r9::WorkingSetPolicyConfig g_r9WsCfg;
shadercpu::r9::CentralizedApiLayer g_r9ApiLayer("X99FPSOPT_CENTRAL_CACHE");
shadercpu::r11::CallInterceptor g_r11Interceptor;
std::string g_r11HookDllPath = "X99FPSOPT_Hook.dll";
std::string g_r13GpuApplyRegPath = "X99_GPU_MSI_APPLY.reg";
std::string g_r13GpuRollbackRegPath = "X99_GPU_MSI_ROLLBACK.reg";
std::string g_r15R2PcieMapPath = "X99_R2PCIE_MAP.txt";
std::string g_v8AbiPgoPath = "jogo_abi.pgo";
std::string g_v8Shcp5Path = "jogo_broadwell.shcp5";
shadercpu::v8::Shcp5RuntimeLoader g_v8Shcp5Loader;
std::string g_r16AutoInjectCfgPath = "X99_R16_AUTOINJECT_CONFIG.txt";
std::atomic<bool> g_r16WatcherStop{false};
std::atomic<DWORD> g_r16LastInjectedPid{0};
shadercpu::r16::AutoInjectConfig g_r16AutoCfg;
shadercpu::r9::CentralizedManifestEntry g_r13LastManifest;
std::uint64_t g_r13LastBackendHash = 0;
shadercpu::r12::TimingSourceController* g_r13Timer = nullptr;
shadercpu::r12::UniversalX99V4Topology g_r12Topo;
std::vector<shadercpu::r12::WorkloadPolicyEntry> g_r12Policies;
shadercpu::r12::PcieGpuDomainPlan g_r12PciePlan;
inline void refreshR12UniversalTopology() {
    g_r12Topo = shadercpu::r12::probeUniversalX99V4Topology();
    g_r12Policies = shadercpu::r12::buildUnifiedWorkloadPolicy(g_r12Topo);
    g_r12PciePlan = shadercpu::r12::buildPcieGpuDomainPlan(g_r12Topo, false);
    (void)shadercpu::r12::sampleRingPmonTelemetry(g_r12Topo);
}

shadercpu::r15::R2PcieLeftRingResult g_r15LeftRingCache{};
bool g_r15LeftRingProbed = false;

inline void saveR15R2PcieMap(const shadercpu::r15::R2PcieLeftRingResult& r) {
    std::ofstream f(g_r15R2PcieMapPath, std::ios::trunc);
    if (!f) return;
    f << "D3D12_OK " << (r.d3d12_available ? 1 : 0) << "\n";
    f << "PROBE_OK " << (r.probe_executed ? 1 : 0) << "\n";
    f << "CONFIDENT " << (r.confident ? 1 : 0) << "\n";
    f << "LEFT_CLUSTER " << r.left_ring_cluster << "\n";
    f << "DELTA_US " << r.delta_us << "\n";
    f << "REL_SEP " << r.relative_separation << "\n";
    f << "CORE_COUNT " << r.cores.size() << "\n";
    for (const auto& c : r.cores) {
        f << "CORE " << c.physical_core << " " << c.logical_thread << " "
          << c.median_us << " " << c.iqr_us << " " << c.samples << " "
          << c.assigned_cluster << "\n";
    }
    f << "NOTE " << r.note << "\n";
}

inline bool loadR15R2PcieMap(shadercpu::r15::R2PcieLeftRingResult& out) {
    std::ifstream f(g_r15R2PcieMapPath);
    if (!f) return false;
    shadercpu::r15::R2PcieLeftRingResult r{};
    std::string tag;
    std::uint32_t maxPhys = 0;
    while (f >> tag) {
        if (tag == "D3D12_OK") { int v = 0; f >> v; r.d3d12_available = (v != 0); }
        else if (tag == "PROBE_OK") { int v = 0; f >> v; r.probe_executed = (v != 0); }
        else if (tag == "CONFIDENT") { int v = 0; f >> v; r.confident = (v != 0); }
        else if (tag == "LEFT_CLUSTER") { f >> r.left_ring_cluster; }
        else if (tag == "DELTA_US") { f >> r.delta_us; }
        else if (tag == "REL_SEP") { f >> r.relative_separation; }
        else if (tag == "CORE_COUNT") { std::size_t n = 0; f >> n; r.cores.reserve(n); }
        else if (tag == "CORE") {
            shadercpu::r15::CoreGpuDistanceSample c{};
            f >> c.physical_core >> c.logical_thread >> c.median_us >> c.iqr_us >> c.samples >> c.assigned_cluster;
            if (c.physical_core > maxPhys) maxPhys = c.physical_core;
            r.cores.push_back(c);
        } else {
            std::string rest; std::getline(f, rest);
            if (tag == "NOTE" && !rest.empty() && rest[0] == ' ') r.note = rest.substr(1);
        }
    }
    if (r.cores.empty()) return false;
    r.physical_core_to_cluster.assign(static_cast<std::size_t>(maxPhys) + 1u, 0u);
    for (const auto& c : r.cores) {
        if (c.assigned_cluster >= 0) r.physical_core_to_cluster[c.physical_core] = static_cast<std::uint8_t>(c.assigned_cluster);
    }
    out = std::move(r);
    return true;
}

inline void runR15R2PcieProbeForTraining() {
    using namespace shadercpu;
    const auto logToPhys = r12::buildLogicalToPhysicalMapWindows();
    g_r15LeftRingCache = r15::probeGpuR2PcieLeftRing(logToPhys, {}, 48, 8);
    g_r15LeftRingProbed = true;
    saveR15R2PcieMap(g_r15LeftRingCache);
}

inline bool prepareR13GpuMsiRegOnF1() {
    using namespace shadercpu;
    std::string gpuKey;
    if (!r12::findPrimaryGpuPciInstanceKeyWindows(gpuKey)) return false;
    r12::GpuMsiSnapshot snap{};
    r12::readGpuMsiSnapshotWindows(gpuKey, snap);
    const auto logToPhys = r12::buildLogicalToPhysicalMapWindows();
    if (!g_r15LeftRingProbed) {
        if (!loadR15R2PcieMap(g_r15LeftRingCache)) {
            g_r15LeftRingCache = r15::probeGpuR2PcieLeftRing(logToPhys, {}, 48, 8);
            saveR15R2PcieMap(g_r15LeftRingCache);
        }
        g_r15LeftRingProbed = true;
    }
    std::vector<std::uint32_t> targetThreads;
    if (g_r15LeftRingCache.confident && g_r15LeftRingCache.left_ring_cluster >= 0) {
        targetThreads = r12::selectOneThreadPerPhysicalCore(
            logToPhys, g_r15LeftRingCache.physical_core_to_cluster, g_r15LeftRingCache.left_ring_cluster);
    }
    if (targetThreads.empty()) {
        targetThreads = r12::selectOneThreadPerPhysicalCore(logToPhys, {}, -1);
    }
    const std::uint64_t mask = r12::logicalListToAffinityMask64(targetThreads);
    if (mask == 0) return false;
    {
        std::ofstream rb(g_r13GpuRollbackRegPath, std::ios::binary | std::ios::trunc);
        if (rb) rb << r12::generateMsiAffinityRollbackReg(snap);
    }
    {
        std::ofstream ap(g_r13GpuApplyRegPath, std::ios::binary | std::ios::trunc);
        if (ap) ap << r12::generateMsiAffinityApplyReg(gpuKey, mask);
    }
    return true;
}
HANDLE g_r9ProcHandle = nullptr;
std::wstring g_r9LastTag;

inline std::string wideToAsciiLower(const std::wstring& w) {
    std::string out; out.reserve(w.size());
    for (wchar_t ch : w) out.push_back((ch >= 32 && ch < 127) ? (char)ch : '_');
    return out;
}

inline bool injectHookDllIntoProcess(DWORD pid, const std::string& dllPath) {
    if (pid == 0 || dllPath.empty()) return false;
    HANDLE hProc = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
        PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!hProc) return false;
    std::wstring wDll(dllPath.begin(), dllPath.end());
    const SIZE_T bytes = (wDll.size() + 1u) * sizeof(wchar_t);
    LPVOID remote = VirtualAllocEx(hProc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { CloseHandle(hProc); return false; }
    bool ok = false;
    if (WriteProcessMemory(hProc, remote, wDll.c_str(), bytes, nullptr)) {
        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        auto loadLib = k32 ? reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(k32, "LoadLibraryW")) : nullptr;
        if (loadLib) {
            HANDLE hThr = CreateRemoteThread(hProc, nullptr, 0, loadLib, remote, 0, nullptr);
            if (hThr) {
                WaitForSingleObject(hThr, 3000u);
                CloseHandle(hThr);
                ok = true;
            }
        }
    }
    VirtualFreeEx(hProc, remote, 0, MEM_RELEASE);
    CloseHandle(hProc);
    return ok;
}

inline void startR16AutoInjectWatcher() {
    static std::atomic<bool> started{false};
    bool expected = false;
    if (!started.compare_exchange_strong(expected, true)) return;
    g_r16WatcherStop.store(false);
    std::thread([]() {
        FILETIME prevIdle{}, prevKernel{}, prevUser{};
        GetSystemTimes(&prevIdle, &prevKernel, &prevUser);
        auto ftToU64 = [](const FILETIME& ft) -> std::uint64_t {
            return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
        };
        while (!g_r16WatcherStop.load(std::memory_order_relaxed)) {
            Sleep(500u);
            if (!g_r16AutoCfg.enabled) continue;
            FILETIME curIdle{}, curKernel{}, curUser{};
            if (GetSystemTimes(&curIdle, &curKernel, &curUser)) {
                const double util = shadercpu::r16::computeCpuUtilizationFromDeltas(
                    ftToU64(curIdle) - ftToU64(prevIdle),
                    ftToU64(curKernel) - ftToU64(prevKernel),
                    ftToU64(curUser) - ftToU64(prevUser));
                prevIdle = curIdle; prevKernel = curKernel; prevUser = curUser;
                (void)shadercpu::r16::decideRingSpilloverMask(
                    g_r16AutoCfg.left_ring_mask, g_r16AutoCfg.right_ring_mask,
                    util, g_r16AutoCfg.right_ring_saturation_threshold, 2u);
            }
            HWND fw = GetForegroundWindow();
            if (!fw) continue;
            DWORD pid = 0;
            GetWindowThreadProcessId(fw, &pid);
            if (pid == 0 || pid == GetCurrentProcessId() || pid == g_r16LastInjectedPid.load()) continue;
            std::vector<std::string> mods;
            std::string exePath;
            HANDLE msnap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
            if (msnap != INVALID_HANDLE_VALUE) {
                MODULEENTRY32 me{};
                me.dwSize = sizeof(me);
                if (Module32First(msnap, &me)) {
                    exePath = wideToAsciiLower(me.szExePath);
                    do {
                        mods.push_back(wideToAsciiLower(me.szModule));
                    } while (Module32Next(msnap, &me));
                }
                CloseHandle(msnap);
            }
            if (!shadercpu::r16::isUniversalGameProcess(exePath, mods)) continue;
            std::vector<std::string> procs;
            HANDLE psnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (psnap != INVALID_HANDLE_VALUE) {
                PROCESSENTRY32 pe{};
                pe.dwSize = sizeof(pe);
                if (Process32First(psnap, &pe)) {
                    do { procs.push_back(wideToAsciiLower(pe.szExeFile)); } while (Process32Next(psnap, &pe));
                }
                CloseHandle(psnap);
            }
            if (shadercpu::r16::hasAntiCheatPresence(procs, mods, exePath)) {
                g_r16LastInjectedPid.store(pid); // External affinity only; never inject into anti-cheat process
                continue;
            }
            if (injectHookDllIntoProcess(pid, g_r11HookDllPath)) {
                g_r16LastInjectedPid.store(pid);
            }
        }
    }).detach();
}

inline void prepareR9LargePageAndShcc2() {
    using namespace shadercpu;
    std::string err;
    if (!g_r9LargePageArena.data()) {
        g_r9LargePageArena.allocate(r9::kLargePageSize2MB, true, err);
    }
    const auto isaCaps = v75::detectIsaCapabilities();
    const auto isa = static_cast<v75::IsaTarget>(isaCaps.max_target);
    const auto code = r8::emitFmaAffineNativeX64(isa, r8::hostAbiTarget());
    const std::uint64_t backendHash = r8::NativeArtifactCacheV2::makeKey(
        0xF1A0001ULL, static_cast<std::uint64_t>(isaCaps.family) << 16 | isaCaps.model,
        isa, r8::hostAbiTarget());

    r8::NativeArtifactEntry art{};
    art.ir_hash = 0xF1A0001ULL;
    art.backend_hash = backendHash;
    art.required_isa = static_cast<std::uint8_t>(isa);
    art.abi = static_cast<std::uint8_t>(r8::hostAbiTarget());
    art.code_crc32 = shadercpu::crc32(code.data(), code.size());
    art.code_fnv64 = r8::computeCodeFnv64(code);
    art.code = code;

    r8::NativeArtifactCacheV2 shcc2;
    shcc2.store(art);
    shcc2.saveToFile(g_r9CachePath, err);

    r9::CentralizedManifestEntry me{};
    me.api_name = "FmaAffine";
    me.expected_backend_key_hash = backendHash;
    me.expected_crc32 = art.code_crc32;
    me.expected_fnv1a64 = art.code_fnv64;
    me.artifact_bytes = code;
    g_r13LastManifest = me;
    g_r13LastBackendHash = backendHash;
    g_r9ApiLayer.registerArtifact(me, backendHash);
}
const char* kProfileFile = shadercpu::kDefaultProfileFilename;
const char* kProfileReport = "X99_OPT_REPORT.txt";
const char* kLogFile = "X99FPSOPT_F1_log.txt";

void initExeDirPaths() {
    wchar_t mod[32768]{}; DWORD len = GetModuleFileNameW(nullptr, mod, 32768);
    if (len && len < 32768) {
        std::wstring wp(mod, len);
        size_t sl = wp.find_last_of(L"\\/");
        if (sl != std::wstring::npos) {
            wp.resize(sl);
            SetCurrentDirectoryW(wp.c_str());
            std::string dir; dir.reserve(wp.size());
            for (wchar_t ch : wp) dir.push_back((ch >= 32 && ch < 127) ? (char)ch : '_');
            g_profilePath = dir + "\\" + shadercpu::kDefaultProfileFilename;
            g_reportPath = dir + "\\X99_OPT_REPORT.txt";
            g_logPath = dir + "\\X99FPSOPT_F1_log.txt";
            g_r9CachePath = dir + "\\X99_OPT_CACHE.shcc2";
            g_r11HookDllPath = dir + "\\X99FPSOPT_Hook.dll";
            g_r13GpuApplyRegPath = dir + "\\X99_GPU_MSI_APPLY.reg";
            g_r13GpuRollbackRegPath = dir + "\\X99_GPU_MSI_ROLLBACK.reg";
            g_r15R2PcieMapPath = dir + "\\X99_R2PCIE_MAP.txt";
        }
    }
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    if (n <= 0) {
        std::wstring ws; ws.reserve(s.size());
        for (unsigned char c : s) ws.push_back((wchar_t)c);
        return ws;
    }
    std::wstring ws(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), ws.data(), n);
    return ws;
}

std::wstring formatClock(double sec) {
    const int s = (std::max)(0, (int)sec);
    wchar_t buf[32]{};
    swprintf_s(buf, L"%02d:%02d", s / 60, s % 60);
    return buf;
}

void appendLog(const wchar_t* state, const std::wstring& exe, DWORD pid, int hinted, int hot, const std::wstring& note) {
    std::ofstream out(kLogFile, std::ios::app);
    if (!out) return;
    const std::time_t now = std::time(nullptr);
    std::tm tmv{};
    localtime_s(&tmv, &now);
    auto toAscii = [](const std::wstring& ws) {
        std::string s; s.reserve(ws.size());
        for (wchar_t ch : ws) s.push_back((ch >= 32 && ch < 127) ? (char)ch : '?');
        return s;
    };
    out << std::put_time(&tmv, "%Y-%m-%d %H:%M:%S")
        << " | " << toAscii(state ? state : L"-")
        << " | PID=" << pid
        << " | EXE=" << (exe.empty() ? "-" : toAscii(exe))
        << " | hints=" << hinted << "/" << hot;
    if (!note.empty()) out << " | " << toAscii(note);
    out << "\n";
}

void playFeedbackBeep(int kind) {
    if (!g_beepEnabled) return;
    std::thread([kind]() {
        if (kind == 1) {          // F1 ACTIVE: 2 ascending beeps
            Beep(880, 70);
            Sleep(45);
            Beep(1175, 85);
        } else if (kind == 2) {   // F2 / RESTORED: 1 descending beep
            Beep(660, 90);
        } else {                  // BLOCKED / ERROR: 1 low beep
            Beep(320, 180);
        }
    }).detach();
}

void drawRoundedPanel(HDC dc, const RECT& rc, COLORREF fillCol, COLORREF borderCol, int radius = 8) {
    HBRUSH br = nullptr; bool ownBr = false;
    if (fillCol == kColCard && g_cardBrush) br = g_cardBrush;
    else if (fillCol == kColAccent && g_accentBrush) br = g_accentBrush;
    else if (fillCol == kColActive && g_activeBrush) br = g_activeBrush;
    else if (fillCol == kColTrack && g_trackBrush) br = g_trackBrush;
    else { br = CreateSolidBrush(fillCol); ownBr = true; }

    HPEN pen = nullptr; bool ownPen = false;
    if (borderCol == kColBorder && g_borderPen) pen = g_borderPen;
    else if (borderCol == kColBorderDark && g_borderDarkPen) pen = g_borderDarkPen;
    else if (borderCol == kColAccent && g_accentPen) pen = g_accentPen;
    else { pen = CreatePen(PS_SOLID, 1, borderCol); ownPen = true; }

    HGDIOBJ oldBr = SelectObject(dc, br);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    SelectObject(dc, oldBr);
    SelectObject(dc, oldPen);
    if (ownBr) DeleteObject(br);
    if (ownPen) DeleteObject(pen);
}

LRESULT CALLBACK osdWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc{}; GetClientRect(h, &rc);
        HBRUSH br = CreateSolidBrush(g_osdBg);
        FillRect(dc, &rc, br);
        DeleteObject(br);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        HGDIOBJ old = SelectObject(dc, g_osdFont ? g_osdFont : GetStockObject(DEFAULT_GUI_FONT));
        RECT tr = rc; tr.left += 16; tr.right -= 16;
        DrawTextW(dc, g_osdText.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(dc, old);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_TIMER:
        if (w == kOsdTimer) {
            KillTimer(h, kOsdTimer);
            ShowWindow(h, SW_HIDE);
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

LRESULT CALLBACK progressWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc{}; GetClientRect(h, &rc);
        const int W = rc.right - rc.left;
        const int H = rc.bottom - rc.top;

        double pct = 0.0;
        bool done = false, err = false;
        std::wstring stage;
        {
            std::lock_guard<std::mutex> lk(g_prog.mtx);
            pct = g_prog.displayPct;
            done = g_prog.completed;
            err = g_prog.error;
            stage = g_prog.stage;
        }
        pct = (std::max)(0.0, (std::min)(100.0, pct));

        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, W, H);
        HGDIOBJ oldBmp = SelectObject(mem, bmp);

        HBRUSH bgBr = CreateSolidBrush(kColCard);
        FillRect(mem, &rc, bgBr);
        DeleteObject(bgBr);

        // Light technological track
        HBRUSH trackBr = CreateSolidBrush(kColTrack);
        FillRect(mem, &rc, trackBr);
        DeleteObject(trackBr);

        // Filled bar
        const int fillW = (int)((W * pct) / 100.0);
        if (fillW > 0) {
            RECT fr{0, 0, fillW, H};
            const COLORREF col = err ? RGB(185, 28, 28) : (done ? kColActive : kColAccent);
            HBRUSH fillBr = CreateSolidBrush(col);
            FillRect(mem, &fr, fillBr);
            DeleteObject(fillBr);
        }

        // Crisp border
        HPEN borderPen = CreatePen(PS_SOLID, 1, kColBorderDark);
        HGDIOBJ oldPen = SelectObject(mem, borderPen);
        HGDIOBJ oldBr = SelectObject(mem, GetStockObject(NULL_BRUSH));
        Rectangle(mem, 0, 0, W, H);
        SelectObject(mem, oldBr);
        SelectObject(mem, oldPen);
        DeleteObject(borderPen);

        // Centered label with readable contrast
        SetBkMode(mem, TRANSPARENT);
        SetTextColor(mem, (fillW > W / 2) ? RGB(255, 255, 255) : kColInkPrimary);
        HGDIOBJ oldFont = SelectObject(mem, g_smallFont ? g_smallFont : GetStockObject(DEFAULT_GUI_FONT));
        wchar_t label[256]{};
        swprintf_s(label, L"%3d%%  |  %s", (int)(pct + 0.5), stage.c_str());
        DrawTextW(mem, label, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(mem, oldFont);

        BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldBmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void showOsd(const std::wstring& text, COLORREF bg, UINT ms = 4500) {
    g_osdText = text;
    g_osdBg = bg;
    if (!g_osd) {
        g_osd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            kOsdClass, L"", WS_POPUP, 18, 18, 560, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (g_osd) SetLayeredWindowAttributes(g_osd, 0, 235, LWA_ALPHA);
    }
    if (!g_osd) return;
    SetWindowPos(g_osd, HWND_TOPMOST, 18, 18, 560, 40, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_osd, nullptr, TRUE);
    KillTimer(g_osd, kOsdTimer);
    SetTimer(g_osd, kOsdTimer, ms, nullptr);
}

int countRelation(LOGICAL_PROCESSOR_RELATIONSHIP rel) {
    DWORD bytes=0; GetLogicalProcessorInformationEx(rel,nullptr,&bytes);
    if(!bytes) return 0;
    std::vector<BYTE> data(bytes);
    if(!GetLogicalProcessorInformationEx(rel,reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(data.data()),&bytes)) return 0;
    int count=0; BYTE* p=data.data(); BYTE* end=p+bytes;
    while(p<end){auto* e=reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(p);if(!e->Size||p+e->Size>end)break;if(e->Relationship==rel)++count;p+=e->Size;}
    return count;
}

CpuInfo detectCpu() {
    CpuInfo c; int r[4]{}; __cpuid(r,0x80000000); unsigned maxExt=(unsigned)r[0];
    if(maxExt>=0x80000004) {
        char b[49]{};
        for(unsigned leaf=0;leaf<3;leaf++){__cpuid(r,0x80000002+(int)leaf); memcpy(b+leaf*16,r,16);}
        c.brand.assign(b,b+strlen(b));
    }
    __cpuid(r,1); unsigned eax=(unsigned)r[0];
    int baseFamily=(eax>>8)&0xf, extFamily=(eax>>20)&0xff, baseModel=(eax>>4)&0xf, extModel=(eax>>16)&0xf;
    c.family=baseFamily==0xf?baseFamily+extFamily:baseFamily;
    c.model=(baseFamily==6||baseFamily==0xf)?(extModel<<4)|baseModel:baseModel;
    DWORD bytes=0; GetLogicalProcessorInformationEx(RelationProcessorCore,nullptr,&bytes);
    std::vector<BYTE> data(bytes);
    int single=0, dual=0;
    if(bytes && GetLogicalProcessorInformationEx(RelationProcessorCore,
        reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(data.data()),&bytes)) {
        BYTE* p=data.data(); BYTE* end=p+bytes;
        while(p<end) {
            auto* e=reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(p);
            if(!e->Size || p+e->Size>end) break;
            if(e->Relationship==RelationProcessorCore) {
                ++c.cores; int nlp=0;
                for(WORD i=0;i<e->Processor.GroupCount;i++) nlp+=(int)__popcnt64(e->Processor.GroupMask[i].Mask);
                c.threads+=nlp;
                if(nlp==1)++single; else if(nlp==2)++dual;
            }
            p+=e->Size;
        }
    }
    for(int sub=0; sub<16; ++sub){ int q[4]{}; __cpuidex(q,4,sub); if((q[0]&0x1f)==0) break; int level=(q[0]>>5)&7; if(level==3){ unsigned long long b=(unsigned long long)(q[1]>>22&0x3ff)+1; b*=((q[1]>>12&0x3ff)+1); b*=((q[1]&0xfff)+1); b*=((unsigned long long)q[2]+1); c.llcMB=(int)(b/(1024*1024)); } }
    c.smtOn=(dual>0); c.smtMixed=(single>0&&dual>0);
    DWORD activeCount=GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if(activeCount){ std::vector<PROCESSOR_POWER_INFORMATION> pi(activeCount); if(CallNtPowerInformation(ProcessorInformation,nullptr,0,pi.data(),(ULONG)(pi.size()*sizeof(PROCESSOR_POWER_INFORMATION)))==0){ for(const auto& x:pi){c.currentMHz=(std::max)(c.currentMHz,(int)x.CurrentMhz);c.maxMHz=(std::max)(c.maxMHz,(int)x.MaxMhz);} } }
    size_t at=c.brand.find(L"@"); if(at!=std::wstring::npos){double ghz=0; if(swscanf_s(c.brand.c_str()+at+1,L" %lfGHz",&ghz)==1)c.baseMHz=(int)(ghz*1000.0+0.5);}
    c.candidate=(c.family==6 && c.model==0x4F && rbx99v4::supportedSku(c.brand) && rbx99v4::supportedActiveCoreCount(c.cores) && c.threads>=c.cores && c.threads<=c.cores*2 && countRelation(RelationProcessorPackage)>=1);
    return c;
}

void setStatus(const wchar_t* s){ if(g_status) SetWindowTextW(g_status,s); }

bool isRunningAsAdmin() {
    BOOL elevated = FALSE;
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        TOKEN_ELEVATION elev{}; DWORD sz = sizeof(elev);
        if (GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &sz))
            elevated = elev.TokenIsElevated;
        CloseHandle(token);
    }
    return elevated != FALSE;
}

bool passKeyDebounce() {
    const ULONGLONG now = GetTickCount64();
    if (now - g_lastKeyTick < 400) return false;
    g_lastKeyTick = now;
    return true;
}

void updateProfileBanner() {
    if (!g_profile) return;
    shadercpu::v75::BinaryProfileV4 p{}; bool mig = false; std::string err;
    if (shadercpu::v75::loadBinaryProfileV4OrMigrate(g_profilePath, p, mig, err)) {
        std::string mismatch;
        if (!g_liveHwCached) { g_liveHw = shadercpu::detectHardware(); g_liveHwCached = true; }
        const auto& live = g_liveHw;
        const bool match = shadercpu::hardwareMatches(p.hardware, live, mismatch);
        const auto& mx = p.kernels[static_cast<std::size_t>(shadercpu::v75::KernelClass::MixedWorkload)];
        std::wstringstream ss;
        ss << L"SHCP v4" << (mig ? L" <- v3" : L"") << L"  |  GEN #" << p.training_generation
           << L"  |  " << (match ? g_tr->prof_ok : g_tr->prof_stale)
           << L"  |  MIXED: " << mx.winner_workers << L"w / " << mx.winner_tile_kb << L"KB"
           << L"  |  " << (p.passes_conservative_gate ? L"GATE PASS" : L"HOLD");
        SetWindowTextW(g_profile, ss.str().c_str());
    } else {
        SetWindowTextW(g_profile, g_tr->prof_not_trained);
    }
}

void restore(bool notifyFeedback, const wchar_t* osdMsg = nullptr) {
    const bool wasEnabled = g_enabled;
    const DWORD oldPid = g_pid;
    const std::wstring oldExe = g_activeExe;
    ForegroundRestoreOnce();
    g_r9WorkingSet.restoreWindowsProcessOnF2(g_r9ProcHandle);
    if (g_r9ProcHandle) { CloseHandle(g_r9ProcHandle); g_r9ProcHandle = nullptr; }
    g_r9ApiLayer.detachAndRestore();
    g_r11Interceptor.detachAndRestoreAll();
    g_r9LastTag.clear();
    g_pid=0; g_enabled=false; g_activeIsCpuz=false; g_activeExe.clear();
    if(g_toggle) { SetWindowTextW(g_toggle, g_tr->btn_activate); InvalidateRect(g_toggle, nullptr, TRUE); }
    if(notifyFeedback && wasEnabled){
        appendLog(g_tr->log_restored, oldExe, oldPid, 0, 0, L"F2/focus/exit");
        playFeedbackBeep(2);
        showOsd(osdMsg ? osdMsg : g_tr->osd_restored, RGB(51, 65, 85), 3500);
    }
}

void activate(bool silentIfBlocked = false) {
    if(!g_cpuInfo.candidate){
        if(!silentIfBlocked){
            setStatus(g_tr->status_cpu_incompatible);
            playFeedbackBeep(0);
            showOsd(g_tr->osd_blocked_cpu, RGB(185, 28, 28));
        }
        return;
    }
    if(g_training){
        if(!silentIfBlocked){
            setStatus(g_tr->status_wait_training);
            playFeedbackBeep(0);
            showOsd(g_tr->osd_blocked_train, kColWarn);
        }
        return;
    }
    restore(false);
    DWORD pid=0;
    if(!g_targetCpuz){
        HWND w=GetForegroundWindow(); GetWindowThreadProcessId(w,&pid);
        if(!pid || pid==GetCurrentProcessId()){
            if(!silentIfBlocked){
                setStatus(g_tr->status_focus_game);
                playFeedbackBeep(0);
                showOsd(g_tr->osd_blocked_focus, kColWarn);
            }
            return;
        }
    }

    int hotCount=0, hintedCount=0; DWORD targetPid=0;
    wchar_t exeBuf[MAX_PATH]{};
    std::wstring err, policyTag;
    if(ForegroundApplyWithProfile(g_profilePath.c_str(), g_useAllCores, g_targetCpuz, g_useTimer1ms,
                                  &hotCount, &hintedCount, exeBuf, MAX_PATH, &targetPid, &err, &policyTag)) {
        g_enabled=true; g_pid=targetPid?targetPid:pid; g_activeExe=exeBuf; g_activeIsCpuz=g_targetCpuz;
        // R10: Activate all 4 priority layers (LP 2MB/4KB + SHCC v2 + Anti-Cheat guard + Working Set)
        refreshR12UniversalTopology();
        prepareR9LargePageAndShcc2();
        const std::string exeAscii = wideToAsciiLower(g_activeExe);
        const auto apiMode = g_r9ApiLayer.attachForGame(exeAscii);
        if (g_r9ProcHandle) { CloseHandle(g_r9ProcHandle); g_r9ProcHandle = nullptr; }
        g_r9ProcHandle = OpenProcess(PROCESS_SET_QUOTA | PROCESS_QUERY_INFORMATION, FALSE, g_pid);
        bool wsApplied = false;
        if (g_r9ProcHandle) {
            wsApplied = g_r9WorkingSet.applyToWindowsProcess(g_r9ProcHandle, g_r9WsCfg, nullptr, 0);
        }
        const bool hookAllowed = (apiMode == shadercpu::r9::CentralizedRuntimeMode::CentralizedApiAttached) &&
            g_r11Interceptor.prepareAndGate(exeAscii, {}, {}, g_r13LastManifest, g_r13LastBackendHash);
        const bool gpuRegReady = prepareR13GpuMsiRegOnF1();
        // R16.1: Load & warm trained SHCP_V5 + AutoInjectConfig directly on F1
        std::string r16F1Err;
        if (!g_r16AutoCfg.enabled) {
            (void)shadercpu::r16::loadAutoInjectConfig(g_r16AutoInjectCfgPath, g_r16AutoCfg, r16F1Err);
        }
        std::uint64_t f1LeftMask = g_r16AutoCfg.left_ring_mask;
        if (f1LeftMask == 0ULL && g_r15LeftRingCache.confident && g_r15LeftRingCache.left_ring_cluster >= 0) {
            const auto lp = shadercpu::r12::queryLogicalToPhysicalMapWindows();
            const auto lt = shadercpu::r12::selectOneThreadPerPhysicalCore(
                lp, g_r15LeftRingCache.physical_core_to_cluster, g_r15LeftRingCache.left_ring_cluster);
            f1LeftMask = shadercpu::r12::logicalListToAffinityMask64(lt);
        }
        const bool shcp5Warm = g_v8Shcp5Loader.isLoaded() ||
            g_v8Shcp5Loader.loadFromFile(g_v8Shcp5Path, r16F1Err, f1LeftMask);
        bool r16Hooked = false;
        if (hookAllowed && !shadercpu::r16::hasAntiCheatPresence({}, {}, exeAscii)) {
            if (g_r16LastInjectedPid.load() != g_pid) {
                if (injectHookDllIntoProcess(g_pid, g_r11HookDllPath)) {
                    g_r16LastInjectedPid.store(g_pid);
                    r16Hooked = true;
                }
            } else {
                r16Hooked = true;
            }
        }
        if (!g_r13Timer) g_r13Timer = new shadercpu::r12::TimingSourceController(g_r12Topo);
        (void)g_r13Timer->cachedNowUs(16u);
        g_r9LastTag = std::wstring(g_r9LargePageArena.usedLargePages() ? L"LP=2MB" : L"LP=4KB")
            + (wsApplied ? L"|WS=ON" : L"|WS=SAFE")
            + (hookAllowed ? L"|API=SHCC2" : L"|AC=EXT_SAFE")
            + (shcp5Warm ? L"|SHCP5=WARM" : L"|SHCP5=NA")
            + (r16Hooked ? L"|R16=HOOKED" : L"|R16=EXT_ONLY")
            + (gpuRegReady
                ? (g_r15LeftRingCache.confident
                    ? (L"|GPU_MSI=R2PCIE_C" + std::to_wstring(g_r15LeftRingCache.left_ring_cluster))
                    : L"|GPU_MSI=REG_READY")
                : L"|GPU_MSI=NA");
        SetWindowTextW(g_toggle, g_tr->btn_restore);
        InvalidateRect(g_toggle, nullptr, TRUE);
        std::wstringstream st;
        st << g_tr->active_in << g_activeExe << L" (PID " << g_pid << L") — "
           << hintedCount << L"/" << hotCount << L" threads [" << (policyTag.empty() ? L"BASE" : policyTag) << (g_r9LastTag.empty() ? L"" : (L" | " + g_r9LastTag)) << L"]."
           << g_tr->active_f2_hint;
        setStatus(st.str().c_str());

        std::wstringstream osd;
        osd << g_tr->osd_active_prefix << g_activeExe << L"  |  " << hintedCount << L"/" << hotCount << L" threads";
        playFeedbackBeep(1);
        showOsd(osd.str(), kColActive, 4500);
        appendLog(g_tr->log_active, g_activeExe, g_pid, hintedCount, hotCount, policyTag.empty() ? L"F1" : (L"F1 | " + policyTag));
    } else if(!silentIfBlocked) {
        std::wstring msg = err.empty() ? g_tr->status_apply_blocked : err;
        setStatus(msg.c_str());
        playFeedbackBeep(0);
        showOsd(std::wstring(g_tr->osd_blocked_prefix) + msg, RGB(185, 28, 28), 4500);
        appendLog(g_tr->log_blocked, exeBuf, pid, hintedCount, hotCount, msg);
    }
}

void saveCurrentBin() {
    if (!g_hasUnsavedProfile) {
        shadercpu::v75::BinaryProfileV4 p{};
        bool migrated = false;
        std::string err;
        if (shadercpu::v75::loadBinaryProfileV4OrMigrate(g_profilePath, p, migrated, err)) {
            setStatus(g_tr->status_bin_already_ok);
        } else {
            setStatus(g_tr->status_bin_none);
        }
        return;
    }
    std::string err;
    if (shadercpu::v75::saveBinaryProfileV4(g_profilePath, g_lastTrainedV4, err)) {
        auto plan = shadercpu::v76::compileDispatchPlanV5(g_lastTrainedV4, g_lastTrainedV4.isa);
        shadercpu::v76::saveDispatchPlanV5(g_profilePath + ".plan", plan, err);
        shadercpu::v75::saveReportV4(g_reportPath, g_lastTrainedV4, err);
        prepareR9LargePageAndShcc2();
        g_hasUnsavedProfile = false;
        updateProfileBanner();
        setStatus(g_tr->status_bin_saved);
        playFeedbackBeep(1);
    } else {
        setStatus((std::wstring(g_tr->error_save_bin) + utf8ToWide(err)).c_str());
        playFeedbackBeep(0);
    }
}

void startShaderCpuTraining(HWND window) {
    if (g_training) { setStatus(g_tr->status_train_busy); return; }
    if (g_enabled) restore(true);
    g_cancelTrain.store(false);
    g_training = true;
    g_trainStartTick = GetTickCount64();
    EnableWindow(g_train, FALSE);
    EnableWindow(g_budgetCombo, FALSE);
    EnableWindow(g_saveBin, FALSE);
    EnableWindow(g_toggle, FALSE);
    SetWindowTextW(g_train, g_tr->btn_training);
    InvalidateRect(g_train, nullptr, TRUE);
    {
        std::lock_guard<std::mutex> lk(g_prog.mtx);
        g_prog.targetPct = 1;
        g_prog.displayPct = 0.0;
        g_prog.elapsedSec = 0.0;
        g_prog.budgetSec = (double)(g_selectedMinutes * 60);
        g_prog.stage = g_tr->prog_init_stage;
        g_prog.detail = g_tr->prog_init_detail;
        g_prog.completed = false;
        g_prog.error = false;
    }
    if (g_progBar) InvalidateRect(g_progBar, nullptr, FALSE);
    setStatus(g_tr->status_train_started);

    std::thread([window](){
        shadercpu::v75::TrainingOptionsV75 opts;
        opts.quick_mode = false;
        opts.budget_seconds = g_selectedMinutes * 60;
        opts.base_repetitions = 5;
        opts.cancel_flag = &g_cancelTrain;

        auto cb = [](int pct, double elapsed, double budget, const std::string& stage, const std::string& detail) {
            std::lock_guard<std::mutex> lk(g_prog.mtx);
            g_prog.targetPct = pct;
            g_prog.elapsedSec = elapsed;
            g_prog.budgetSec = budget;
            g_prog.stage = utf8ToWide(stage);
            g_prog.detail = utf8ToWide(detail);
        };

        auto tr = shadercpu::v75::runTrainingV75(g_profilePath, opts, cb);
        int rc = 1;
        if (tr.cancelled) {
            rc = 2;
        } else if (tr.ok) {
            g_lastTrainedV4 = tr.profile;
            g_hasUnsavedProfile = true;
            std::string err;
            if (shadercpu::v75::saveBinaryProfileV4(g_profilePath, g_lastTrainedV4, err)) {
                auto plan = shadercpu::v76::compileDispatchPlanV5(g_lastTrainedV4, g_lastTrainedV4.isa);
                shadercpu::v76::saveDispatchPlanV5(g_profilePath + ".plan", plan, err);
                shadercpu::v75::saveReportV4(g_reportPath, g_lastTrainedV4, err);
                {
                    std::lock_guard<std::mutex> lk(g_prog.mtx);
                    g_prog.targetPct = 97;
                    g_prog.stage = L"Etapa 4/4: D3D12 Fence (R2PCIe)";
                    g_prog.detail = L"Medindo latencia de cada nucleo fisico ate a GPU...";
                }
                runR15R2PcieProbeForTraining();
                (void)prepareR13GpuMsiRegOnF1();
                {
                    std::lock_guard<std::mutex> lk(g_prog.mtx);
                    g_prog.targetPct = 98;
                    g_prog.stage = L"Finalizando SHCC v2...";
                    g_prog.detail = L"Salvando cache nativo e relatorio...";
                }
                prepareR9LargePageAndShcc2();
                {
                    std::lock_guard<std::mutex> lk(g_prog.mtx);
                    g_prog.targetPct = 99;
                    g_prog.stage = L"Gerando cache ABI/SHCP_V5 Broadwell-EP...";
                    g_prog.detail = L"Salvando jogo_abi.pgo e jogo_broadwell.shcp5 (DSB 32B / VMOVNTDQ)...";
                }
                {
                    std::string v8Err;
                    const auto abiProf = shadercpu::v8::buildBaselineAbiProfileFromTraining(
                        static_cast<std::uint32_t>(g_selectedMinutes * 60),
                        static_cast<std::uint32_t>(g_cpuInfo.family),
                        static_cast<std::uint32_t>(g_cpuInfo.model));
                    (void)shadercpu::v8::saveAbiPgoFile(g_v8AbiPgoPath, abiProf, v8Err);
                    const auto shcp5Bundle = shadercpu::v8::buildShcp5FromAbiPgo(abiProf);
                    if (shadercpu::v8::saveShcp5File(g_v8Shcp5Path, shcp5Bundle, v8Err)) {
                        std::uint64_t lrMask = 0;
                        if (g_r15LeftRingCache.confident && g_r15LeftRingCache.left_ring_cluster >= 0) {
                            const auto logToPhys = shadercpu::r12::queryLogicalToPhysicalMapWindows();
                            const auto threads = shadercpu::r12::selectOneThreadPerPhysicalCore(
                                logToPhys, g_r15LeftRingCache.physical_core_to_cluster,
                                g_r15LeftRingCache.left_ring_cluster);
                            lrMask = shadercpu::r12::logicalListToAffinityMask64(threads);
                        }
                        (void)g_v8Shcp5Loader.loadBundle(shcp5Bundle, v8Err, lrMask);
                        // R16: persist universal auto-injection config derived from this training session
                        std::uint64_t realLlc = shadercpu::r16::detectDynamicLlcBytes();
                        if (realLlc == 0ULL && g_cpuInfo.llcMB > 0) {
                            realLlc = static_cast<std::uint64_t>(g_cpuInfo.llcMB) * 1024ULL * 1024ULL;
                        }
                        std::uint64_t rrMask = 0ULL;
                        if (g_r15LeftRingCache.confident && g_r15LeftRingCache.left_ring_cluster >= 0) {
                            const int rrCluster = (g_r15LeftRingCache.left_ring_cluster == 0) ? 1 : 0;
                            const auto logToPhys2 = shadercpu::r12::queryLogicalToPhysicalMapWindows();
                            const auto rrThreads = shadercpu::r12::selectOneThreadPerPhysicalCore(
                                logToPhys2, g_r15LeftRingCache.physical_core_to_cluster, rrCluster);
                            rrMask = shadercpu::r12::logicalListToAffinityMask64(rrThreads);
                        }
                        shadercpu::r16::AutoInjectConfig cfg{};
                        cfg.enabled = true;
                        cfg.cpu_family = static_cast<std::uint32_t>(g_cpuInfo.family);
                        cfg.cpu_model = static_cast<std::uint32_t>(g_cpuInfo.model);
                        cfg.llc_bytes = realLlc;
                        cfg.nt_store_threshold_bytes = shadercpu::r16::computeNtStoreThresholdBytes(realLlc);
                        cfg.calibrated_pause_iters = shadercpu::r16::calibrateBroadwellPauseIters(80u);
                        cfg.max_spin_us = 250u;
                        cfg.left_ring_mask = lrMask;
                        cfg.right_ring_mask = rrMask;
                        cfg.right_ring_saturation_threshold = shadercpu::r16::kRightRingSaturationThreshold;
                        cfg.train_duration_sec = static_cast<std::uint32_t>(g_selectedMinutes * 60);
                        g_r16AutoCfg = cfg;
                        (void)shadercpu::r16::saveAutoInjectConfig(g_r16AutoInjectCfgPath, cfg, v8Err);
                        startR16AutoInjectWatcher();
                    }
                }
                g_hasUnsavedProfile = false;
                rc = 0;
            }
        }
        PostMessageW(window, kShaderCpuDone, (WPARAM)rc, 0);
    }).detach();
}

LRESULT CALLBACK wndproc(HWND h,UINT m,WPARAM w,LPARAM l){
    switch(m){
    case WM_CREATE:{
        if(!g_bgBrush) g_bgBrush=CreateSolidBrush(kColBgCanvas);
        if(!g_cardBrush) g_cardBrush=CreateSolidBrush(kColCard);
        if(!g_accentBrush) g_accentBrush=CreateSolidBrush(kColAccent);
        if(!g_activeBrush) g_activeBrush=CreateSolidBrush(kColActive);
        if(!g_errBrush) g_errBrush=CreateSolidBrush(RGB(185, 28, 28));
        if(!g_warnBrush) g_warnBrush=CreateSolidBrush(kColWarn);
        if(!g_trackBrush) g_trackBrush=CreateSolidBrush(kColTrack);
        if(!g_badgeBrush) g_badgeBrush=CreateSolidBrush(RGB(254, 226, 226));
        if(!g_borderPen) g_borderPen=CreatePen(PS_SOLID, 1, kColBorder);
        if(!g_borderDarkPen) g_borderDarkPen=CreatePen(PS_SOLID, 1, kColBorderDark);
        if(!g_accentPen) g_accentPen=CreatePen(PS_SOLID, 1, kColAccent);

        const wchar_t* face = shadercpu::i18n::preferredFontFace(g_lang);
        g_font      = CreateFontW(15,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_SWISS,face);
        g_boldFont  = CreateFontW(15,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_SWISS,face);
        g_smallFont = CreateFontW(13,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_SWISS,face);
        g_badgeFont = CreateFontW(12,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_SWISS,face);
        g_titleFont = CreateFontW(24,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_SWISS,face);
        g_osdFont   = CreateFontW(16,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_SWISS,face);

        // Header region
        g_header    = CreateWindowW(L"STATIC",g_tr->app_title,WS_CHILD|WS_VISIBLE,26,18,492,30,h,nullptr,nullptr,nullptr);
        g_langBadge = CreateWindowW(L"STATIC",g_tr->lang_badge,WS_CHILD|WS_VISIBLE|SS_CENTER|SS_CENTERIMAGE,530,22,64,22,h,nullptr,nullptr,nullptr);
        g_subtitle  = CreateWindowW(L"STATIC",g_tr->app_subtitle,WS_CHILD|WS_VISIBLE,26,50,568,20,h,nullptr,nullptr,nullptr);

        // Hardware Info card text
        g_cpu       = CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE|SS_LEFT,38,90,544,78,h,nullptr,nullptr,nullptr);
        g_topology  = CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE,38,170,544,20,h,nullptr,nullptr,nullptr);

        // Action bar (all owner-drawn modern buttons)
        g_budgetCombo=CreateWindowW(L"COMBOBOX",L"",WS_CHILD|WS_VISIBLE|CBS_DROPDOWNLIST,26,214,96,120,h,(HMENU)kBudgetCombo,nullptr,nullptr);
        SendMessageW(g_budgetCombo,CB_ADDSTRING,0,(LPARAM)g_tr->opt_10m);
        SendMessageW(g_budgetCombo,CB_ADDSTRING,0,(LPARAM)g_tr->opt_15m);
        SendMessageW(g_budgetCombo,CB_ADDSTRING,0,(LPARAM)g_tr->opt_30m);
        SendMessageW(g_budgetCombo,CB_SETCURSEL,0,0);

        g_train   = CreateWindowW(L"BUTTON",g_tr->btn_train,WS_CHILD|WS_VISIBLE|BS_OWNERDRAW,130,208,118,38,h,(HMENU)kTrainButton,nullptr,nullptr);
        g_saveBin = CreateWindowW(L"BUTTON",g_tr->btn_save_bin,WS_CHILD|WS_VISIBLE|BS_OWNERDRAW,256,208,120,38,h,(HMENU)kSaveBinButton,nullptr,nullptr);
        g_toggle  = CreateWindowW(L"BUTTON",g_tr->btn_activate,WS_CHILD|WS_VISIBLE|BS_OWNERDRAW,384,208,210,38,h,(HMENU)kToggleButton,nullptr,nullptr);

        // Progress bar + meta
        g_progBar  = CreateWindowW(kProgressClass,L"",WS_CHILD|WS_VISIBLE,26,258,568,28,h,nullptr,nullptr,nullptr);
        std::wstring initMeta = L"00:00 / 10:00  |  " + std::wstring(g_tr->prog_ready_meta);
        g_progMeta = CreateWindowW(L"STATIC",initMeta.c_str(),WS_CHILD|WS_VISIBLE,26,291,568,20,h,nullptr,nullptr,nullptr);

        // Options card controls (all 5 checkboxes preserved)
        g_beepCheck     = CreateWindowW(L"BUTTON",g_tr->chk_beep_osd,WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX,38,326,216,22,h,(HMENU)kBeepCheckbox,nullptr,nullptr);
        SendMessageW(g_beepCheck, BM_SETCHECK, BST_CHECKED, 0);
        g_timer1msCheck = CreateWindowW(L"BUTTON",g_tr->chk_timer_1ms,WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX,260,326,174,22,h,(HMENU)kTimer1msCheckbox,nullptr,nullptr);
        SendMessageW(g_timer1msCheck, BM_SETCHECK, BST_CHECKED, 0);
        g_autoCheck     = CreateWindowW(L"BUTTON",g_tr->chk_auto_mode,WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX,438,326,148,22,h,(HMENU)kAutoCheckbox,nullptr,nullptr);

        g_allCoresCheck = nullptr;
        g_cpuzCheck     = nullptr;
        g_useAllCores   = true;
        g_targetCpuz    = false;

        // Status & Footer
        g_profile = CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE,26,396,568,22,h,nullptr,nullptr,nullptr);
        g_status  = CreateWindowW(L"STATIC",g_tr->status_initial,WS_CHILD|WS_VISIBLE,26,422,568,40,h,nullptr,nullptr,nullptr);
        g_note    = nullptr;

        HWND controls[]={g_subtitle,g_cpu,g_budgetCombo,g_beepCheck,g_timer1msCheck,g_autoCheck,g_allCoresCheck,g_cpuzCheck,g_status,g_note};
        for(HWND c:controls) SendMessageW(c,WM_SETFONT,(WPARAM)g_font,TRUE);
        HWND boldCtrls[]={g_train,g_saveBin,g_toggle,g_profile};
        for(HWND c:boldCtrls) SendMessageW(c,WM_SETFONT,(WPARAM)g_boldFont,TRUE);
        SendMessageW(g_progMeta,WM_SETFONT,(WPARAM)g_smallFont,TRUE);
        SendMessageW(g_topology,WM_SETFONT,(WPARAM)g_smallFont,TRUE);
        SendMessageW(g_langBadge,WM_SETFONT,(WPARAM)g_badgeFont,TRUE);
        SendMessageW(g_header,WM_SETFONT,(WPARAM)g_titleFont,TRUE);

        g_hotkeyF1Ok = (RegisterHotKey(h,1,0,VK_F1) != FALSE);
        g_hotkeyF2Ok = (RegisterHotKey(h,2,0,VK_F2) != FALSE);
        SetTimer(h,kTimer,500,nullptr);
        SetTimer(h,kKeyPollTimer,40,nullptr);
        SetTimer(h,kAnimTimer,80,nullptr);
        SetTimer(h,kAutoTimer,2000,nullptr);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc{}; GetClientRect(h, &rc);

        // Crisp white-alabaster background
        FillRect(dc, &rc, g_bgBrush);

        // Top crimson accent stripe (4px) inspired by X99 FPS OPT identity
        RECT stripe{0, 0, rc.right, 5};
        HBRUSH accBr = CreateSolidBrush(kColAccent);
        FillRect(dc, &stripe, accBr);
        DeleteObject(accBr);

        // Hardware Info white card
        RECT cpuCard{24, 80, 596, 198};
        drawRoundedPanel(dc, cpuCard, kColCard, kColBorder, 8);
        // Subtle left crimson bar on CPU card
        RECT cpuAccent{24, 88, 28, 190};
        HBRUSH caBr = CreateSolidBrush(kColAccent);
        FillRect(dc, &cpuAccent, caBr);
        DeleteObject(caBr);

        // Options white card
        RECT optCard{24, 316, 596, 386};
        drawRoundedPanel(dc, optCard, kColCard, kColBorder, 8);

        EndPaint(h, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(l);
        if (!dis || dis->CtlType != ODT_BUTTON) break;
        const bool isDisabled = (dis->itemState & ODS_DISABLED) != 0;
        const bool isPressed  = (dis->itemState & ODS_SELECTED) != 0;

        COLORREF bg = kColCard, border = kColBorderDark, fg = kColInkPrimary;
        if (dis->CtlID == kToggleButton) {
            if (isDisabled) {
                bg = RGB(226, 232, 240); border = kColBorderDark; fg = kColInkMuted;
            } else if (g_enabled) {
                bg = isPressed ? RGB(17, 100, 48) : kColActive;
                border = bg; fg = RGB(255, 255, 255);
            } else {
                bg = isPressed ? RGB(165, 13, 38) : kColAccent;
                border = bg; fg = RGB(255, 255, 255);
            }
        } else {
            if (isDisabled) {
                bg = RGB(241, 245, 249); border = kColBorder; fg = kColInkMuted;
            } else if (isPressed) {
                bg = RGB(241, 245, 249); border = kColAccent; fg = kColAccent;
            }
        }

        drawRoundedPanel(dis->hDC, dis->rcItem, bg, border, 6);
        wchar_t text[128]{};
        GetWindowTextW(dis->hwndItem, text, 128);
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, fg);
        HGDIOBJ oldF = SelectObject(dis->hDC, g_boldFont ? g_boldFont : GetStockObject(DEFAULT_GUI_FONT));
        RECT tr = dis->rcItem;
        DrawTextW(dis->hDC, text, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dis->hDC, oldF);
        return TRUE;
    }
    case WM_CTLCOLORSTATIC:{
        HDC dc=(HDC)w;
        HWND ctrl=(HWND)l;
        if (ctrl == g_langBadge) {
            SetTextColor(dc, kColAccent);
            SetBkColor(dc, RGB(254, 226, 226));
            return (LRESULT)g_badgeBrush;
        }
        if (ctrl == g_cpu || ctrl == g_topology) {
            SetTextColor(dc, (ctrl == g_topology) ? kColAccent : kColInkPrimary);
            SetBkColor(dc, kColCard);
            return (LRESULT)g_cardBrush;
        }
        if (ctrl == g_beepCheck || ctrl == g_timer1msCheck || ctrl == g_autoCheck ||
            ctrl == g_allCoresCheck || ctrl == g_cpuzCheck) {
            SetTextColor(dc, kColInkPrimary);
            SetBkColor(dc, kColCard);
            return (LRESULT)g_cardBrush;
        }
        if (ctrl == g_header)      SetTextColor(dc, kColInkPrimary);
        else if (ctrl == g_subtitle || ctrl == g_note) SetTextColor(dc, kColInkMuted);
        else if (ctrl == g_profile) SetTextColor(dc, kColInkSub);
        else                        SetTextColor(dc, kColInkPrimary);
        SetBkColor(dc, kColBgCanvas);
        return (LRESULT)g_bgBrush;
    }
    case WM_CTLCOLORBTN: {
        HDC dc = (HDC)w;
        SetTextColor(dc, kColInkPrimary);
        SetBkColor(dc, kColCard);
        return (LRESULT)g_cardBrush;
    }
    case WM_HOTKEY:
        if(!passKeyDebounce()) return 0;
        if(w==1) activate(false);
        else if(w==2){ restore(true); setStatus(g_tr->status_restored); }
        return 0;
    case WM_COMMAND:
        if(LOWORD(w)==kTrainButton) startShaderCpuTraining(h);
        else if(LOWORD(w)==kSaveBinButton) saveCurrentBin();
        else if(LOWORD(w)==kToggleButton) activate(false);
        else if(LOWORD(w)==kBeepCheckbox) g_beepEnabled=(SendMessageW(g_beepCheck,BM_GETCHECK,0,0)==BST_CHECKED);
        else if(LOWORD(w)==kTimer1msCheckbox) g_useTimer1ms=(SendMessageW(g_timer1msCheck,BM_GETCHECK,0,0)==BST_CHECKED);
        /* All physical cores forced ON silently; CPU-Z target removed. */
        else if(LOWORD(w)==kAutoCheckbox) g_autoMode=(SendMessageW(g_autoCheck,BM_GETCHECK,0,0)==BST_CHECKED);
        else if(LOWORD(w)==kBudgetCombo && HIWORD(w)==CBN_SELCHANGE){
            LRESULT idx=SendMessageW(g_budgetCombo,CB_GETCURSEL,0,0);
            g_selectedMinutes=(idx==2)?30:((idx==1)?15:10);
            if(!g_training && g_progMeta){
                std::wstring meta=L"00:00 / "+formatClock((double)(g_selectedMinutes*60))+L"  |  "+g_tr->prog_ready_meta;
                SetWindowTextW(g_progMeta,meta.c_str());
            }
        }
        return 0;
    case WM_TIMER:
        if(w==kKeyPollTimer){
            const bool f1Down = (GetAsyncKeyState(VK_F1) & 0x8000) != 0;
            const bool f2Down = (GetAsyncKeyState(VK_F2) & 0x8000) != 0;
            if(f1Down && !g_f1WasDown && passKeyDebounce()){
                activate(false);
            } else if(f2Down && !g_f2WasDown && passKeyDebounce()){
                restore(true);
                setStatus(g_tr->status_restored);
            }
            g_f1WasDown = f1Down;
            g_f2WasDown = f2Down;
            return 0;
        }
        if(w==kAnimTimer){
            bool dirty = false;
            std::wstring meta;
            {
                std::lock_guard<std::mutex> lk(g_prog.mtx);
                const double diff = (double)g_prog.targetPct - g_prog.displayPct;
                if (diff > 0.1 || diff < -0.1) {
                    g_prog.displayPct += diff * 0.22;
                    if (g_prog.targetPct == 100 && g_prog.displayPct > 99.4) g_prog.displayPct = 100.0;
                    dirty = true;
                }
                if (g_training && g_trainStartTick > 0) {
                    const double liveSec = static_cast<double>(GetTickCount64() - g_trainStartTick) / 1000.0;
                    if (liveSec > g_prog.elapsedSec) g_prog.elapsedSec = liveSec;
                }
                if (g_training || g_prog.completed || g_prog.error) {
                    meta = formatClock(g_prog.elapsedSec) + L" / " + formatClock(g_prog.budgetSec)
                         + L"  |  " + g_prog.detail;
                    dirty = true;
                }
            }
            if (dirty && g_progBar) InvalidateRect(g_progBar, nullptr, FALSE);
            if (!meta.empty() && g_progMeta) SetWindowTextW(g_progMeta, meta.c_str());
            return 0;
        }
        if(w==kAutoTimer && g_autoMode && !g_enabled && !g_training){
            activate(true);
            return 0;
        }
        if(w==kTimer && g_enabled){
            bool rolledBack = false;
            const std::uint32_t nextMs = ForegroundTickContinuousLearning(nullptr, &rolledBack);
            if (g_r13Timer) (void)g_r13Timer->cachedNowUs(16u);
            if (g_r9ProcHandle) { g_r9WorkingSet.applyToWindowsProcess(g_r9ProcHandle, g_r9WsCfg, nullptr, 0); }
            if(nextMs >= 500 && nextMs <= 4000) SetTimer(h, kTimer, nextMs, nullptr);
            if(rolledBack){
                restore(true, g_tr->osd_rollback);
                setStatus(g_tr->status_auto_rollback);
            } else if(!g_activeIsCpuz){
                HWND fw=GetForegroundWindow(); DWORD p=0; GetWindowThreadProcessId(fw,&p);
                if(p!=g_pid){
                    restore(true, g_tr->osd_focus_lost);
                    setStatus(g_tr->status_focus_lost);
                }
            }
        }
        return 0;
    case kShaderCpuDone: {
        g_training=false;
        EnableWindow(g_train,TRUE);
        EnableWindow(g_budgetCombo,TRUE);
        EnableWindow(g_saveBin,TRUE);
        EnableWindow(g_toggle,TRUE);
        SetWindowTextW(g_train, g_tr->btn_train);
        InvalidateRect(g_train, nullptr, TRUE);
        updateProfileBanner();
        const int rc = (int)w;
        {
            std::lock_guard<std::mutex> lk(g_prog.mtx);
            if (rc == 0) {
                g_prog.targetPct = 100;
                g_prog.displayPct = 100.0;
                g_prog.completed = true;
                g_prog.error = false;
                g_prog.stage = g_tr->prog_done_stage;
                g_prog.detail = g_tr->prog_done_detail;
            } else if (rc == 2) {
                g_prog.error = true;
                g_prog.stage = g_tr->prog_cancel_stage;
                g_prog.detail = g_tr->prog_cancel_detail;
            } else {
                g_prog.error = true;
                g_prog.stage = g_tr->prog_fail_stage;
                g_prog.detail = g_tr->prog_fail_detail;
            }
        }
        if (g_progBar) InvalidateRect(g_progBar, nullptr, FALSE);
        if (rc == 0) {
            setStatus(g_tr->status_train_done);
            playFeedbackBeep(1);
        } else if (rc == 2) {
            setStatus(g_tr->status_train_cancelled);
        } else {
            setStatus(g_tr->status_train_failed);
            playFeedbackBeep(0);
        }
        return 0;
    }
    case WM_DESTROY:
        g_cancelTrain.store(true);
        g_r16WatcherStop.store(true);
        if(g_enabled) restore(false);
        if(g_osd){ DestroyWindow(g_osd); g_osd=nullptr; }
        UnregisterHotKey(h,1); UnregisterHotKey(h,2);
        KillTimer(h,kTimer); KillTimer(h,kKeyPollTimer); KillTimer(h,kAnimTimer); KillTimer(h,kAutoTimer);
        if(g_font)DeleteObject(g_font);
        if(g_boldFont)DeleteObject(g_boldFont);
        if(g_smallFont)DeleteObject(g_smallFont);
        if(g_badgeFont)DeleteObject(g_badgeFont);
        if(g_titleFont)DeleteObject(g_titleFont);
        if(g_osdFont)DeleteObject(g_osdFont);
        if(g_bgBrush)DeleteObject(g_bgBrush);
        if(g_cardBrush)DeleteObject(g_cardBrush);
        if(g_accentBrush)DeleteObject(g_accentBrush);
        if(g_activeBrush)DeleteObject(g_activeBrush);
        if(g_errBrush)DeleteObject(g_errBrush);
        if(g_warnBrush)DeleteObject(g_warnBrush);
        if(g_trackBrush)DeleteObject(g_trackBrush);
        if(g_badgeBrush)DeleteObject(g_badgeBrush);
        if(g_borderPen)DeleteObject(g_borderPen);
        if(g_borderDarkPen)DeleteObject(g_borderDarkPen);
        if(g_accentPen)DeleteObject(g_accentPen);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h,m,w,l);
}
}

int WINAPI wWinMain(HINSTANCE inst,HINSTANCE, PWSTR,int show){
    initExeDirPaths();
    g_lang = shadercpu::i18n::detectSystemLanguage();
    g_tr   = &shadercpu::i18n::getStrings(g_lang);
    {
        std::lock_guard<std::mutex> lk(g_prog.mtx);
        g_prog.stage  = g_tr->prog_ready_stage;
        g_prog.detail = g_tr->prog_ready_meta;
    }
    g_cpuInfo=detectCpu();
    g_liveHw=shadercpu::detectHardware();
    g_liveHwCached=true;
    g_bgBrush=CreateSolidBrush(kColBgCanvas);
    g_cardBrush=CreateSolidBrush(kColCard);

    WNDCLASSW wc{}; wc.lpfnWndProc=wndproc; wc.hInstance=inst; wc.lpszClassName=kClass;
    wc.hCursor=LoadCursor(nullptr,IDC_ARROW); wc.hbrBackground=g_bgBrush;
    RegisterClassW(&wc);

    WNDCLASSW owc{}; owc.lpfnWndProc=osdWndProc; owc.hInstance=inst; owc.lpszClassName=kOsdClass;
    owc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    RegisterClassW(&owc);

    WNDCLASSW pwc{}; pwc.lpfnWndProc=progressWndProc; pwc.hInstance=inst; pwc.lpszClassName=kProgressClass;
    pwc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    RegisterClassW(&pwc);

    HWND h=CreateWindowExW(0,kClass,g_tr->app_title,
                           WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,
                           CW_USEDEFAULT,CW_USEDEFAULT,636,536,nullptr,nullptr,inst,nullptr);
    if(!h) return 1;
    ShowWindow(h,show);

    std::wstringstream a;
    a<<g_tr->cpu_label_cpu<<g_cpuInfo.brand
     <<L"\n"<<g_tr->cpu_label_cores<<g_cpuInfo.cores
     <<L"    "<<g_tr->cpu_label_threads<<g_cpuInfo.threads
     <<L"    "<<g_tr->cpu_label_smt<<(g_cpuInfo.smtMixed?g_tr->cpu_smt_mixed:(g_cpuInfo.smtOn?L"ON":L"OFF"))
     <<L"\n"<<g_tr->cpu_label_l3<<g_cpuInfo.llcMB<<L" MB    "<<g_tr->cpu_label_base
     <<(g_cpuInfo.baseMHz?std::to_wstring(g_cpuInfo.baseMHz)+L" MHz":g_tr->cpu_unreported)
     <<L"    "<<g_tr->cpu_label_cur<<(g_cpuInfo.currentMHz?std::to_wstring(g_cpuInfo.currentMHz)+L" MHz":g_tr->cpu_unavailable)
     <<L"    "<<g_tr->cpu_label_max<<(g_cpuInfo.maxMHz?std::to_wstring(g_cpuInfo.maxMHz)+L" MHz":g_tr->cpu_unavailable)
     <<L"\n"<<(g_cpuInfo.candidate?g_tr->cpu_compat_ok:g_tr->cpu_compat_no);
    SetWindowTextW(g_cpu,a.str().c_str());

    std::wstring t=L"CPUID Family "+std::to_wstring(g_cpuInfo.family)+L" / Model 0x";
    wchar_t hex[8]{}; swprintf_s(hex,L"%X",g_cpuInfo.model);
    t+=hex; t+=g_cpuInfo.candidate?g_tr->topo_compat_ok:g_tr->topo_compat_no;
    SetWindowTextW(g_topology,t.c_str());
    updateProfileBanner();
    {
        std::string r16Err;
        if (shadercpu::r16::loadAutoInjectConfig(g_r16AutoInjectCfgPath, g_r16AutoCfg, r16Err) && g_r16AutoCfg.enabled) {
            startR16AutoInjectWatcher();
        }
    }

    MSG msg{};
    while(GetMessageW(&msg,nullptr,0,0)>0){ TranslateMessage(&msg); DispatchMessageW(&msg); }
    return (int)msg.wParam;
}
