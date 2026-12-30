// ShaderCPU R11 — Centralized User-Mode Hook DLL (X99FPSOPT_Hook.dll)
// Stored centrally inside the X99FPSOPT folder — ZERO files copied to game folders.
// Anti-cheat gated: refuses to attach if EAC/BattlEye/Vanguard/Ricochet/FACEIT/EAAC are present.
// Fully reversible: X99Hook_Detach() and DLL_PROCESS_DETACH restore every patched IAT pointer.

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <tlhelp32.h>
#  include "../core/shadercpu_r11_hook.hpp"
#  include "../core/shadercpu_v8_abi_trainer.hpp"
#  include "../core/shadercpu_v8_aot_builder.hpp"
#  include "../core/shadercpu_v8_shcp5_loader.hpp"
#  include "../core/shadercpu_r16_universal_policy.hpp"
#  include "../core/shadercpu_r16_inline_hook.hpp"
#  include <atomic>
#  include <string>
#  include <vector>

namespace {

shadercpu::r11::CallInterceptor g_interceptor;
using VirtualAllocFn = LPVOID(WINAPI*)(LPVOID, SIZE_T, DWORD, DWORD);
using SetAffinityFn  = DWORD_PTR(WINAPI*)(HANDLE, DWORD_PTR);

VirtualAllocFn g_origVirtualAlloc = nullptr;
SetAffinityFn  g_origSetAffinity  = nullptr;
bool g_largePagesReady = false;
DWORD_PTR g_fullSystemMask = 0;
shadercpu::v8::AbiBoundaryTrainer g_abiTrainer;
shadercpu::v8::Shcp5RuntimeLoader g_shcp5Loader;
bool g_abiRecording = false;
ULONGLONG g_abiStartTick = 0;
std::uint64_t g_abiRecordedCount = 0;

// R16 Universal Game-Aware state (lock-free hot path)
shadercpu::r16::CopyClassifierTable g_r16CopyTable;
shadercpu::r16::FrameBudgetSpinPolicy g_r16SpinPolicy;
std::size_t g_r16NtThresholdBytes = 262144u;
std::uint64_t g_r16LeftRingMask = 0ULL;
std::uint64_t g_r16RightRingMask = 0ULL;
std::atomic<DWORD> g_r16RenderTid{0};
std::atomic<ULONGLONG> g_r16LastPresentTick{0};
std::atomic<std::uint64_t> g_r16NtCopies{0};
std::atomic<std::uint64_t> g_r16PrefetchCopies{0};
std::atomic<std::uint64_t> g_r16SpinWaits{0};
std::atomic<std::uint64_t> g_r16LoadingSkips{0};

using MemcpyFn = void*(__cdecl*)(void*, const void*, std::size_t);
using SleepFn  = void(WINAPI*)(DWORD);
using NtWaitFn = LONG(WINAPI*)(HANDLE, BOOLEAN, PLARGE_INTEGER);

MemcpyFn g_origMemcpy = nullptr;
MemcpyFn g_origMemmove = nullptr;
SleepFn  g_origSleep = nullptr;
NtWaitFn g_origNtWait = nullptr;

shadercpu::r16::InlineHookManager g_inlineHooks;
using DxgiPresentFn = HRESULT(WINAPI*)(void*, UINT, UINT);
using VkPresentFn   = int(WINAPI*)(void*, const void*);
DxgiPresentFn g_origDxgiPresent = nullptr;
VkPresentFn   g_origVkPresent   = nullptr;
std::atomic<std::uint64_t> g_r16PresentFrames{0};
std::atomic<std::uint64_t> g_r16LastSpillMask{0};

extern "C" __declspec(dllexport) void __cdecl X99Hook_NotifyPresent();

HRESULT WINAPI Detour_DxgiPresent(void* swapChain, UINT syncInterval, UINT flags) {
    X99Hook_NotifyPresent();
    g_r16PresentFrames.fetch_add(1u, std::memory_order_relaxed);
    return g_origDxgiPresent ? g_origDxgiPresent(swapChain, syncInterval, flags) : 0;
}

int WINAPI Detour_VkQueuePresentKHR(void* queue, const void* presentInfo) {
    X99Hook_NotifyPresent();
    g_r16PresentFrames.fetch_add(1u, std::memory_order_relaxed);
    return g_origVkPresent ? g_origVkPresent(queue, presentInfo) : 0;
}

inline void installInlineOrIat(HMODULE mainMod, const char* dllName, const char* procName,
                               void* detour, void** outOrig) {
    HMODULE mod = GetModuleHandleA(dllName);
    if (mod) {
        FARPROC addr = GetProcAddress(mod, procName);
        if (addr && g_inlineHooks.install(reinterpret_cast<void*>(addr), detour, outOrig)) {
            return;
        }
    }
    g_interceptor.installIatHookWindows(mainMod, dllName, procName, detour, outOrig);
}

// Zero-SDK automatic IDXGISwapChain::Present (vtable slot 8) hook using a hidden dummy swap chain.
inline bool installDxgiPresentVtableInlineHook() {
    HMODULE d3d11 = GetModuleHandleA("d3d11.dll");
    if (!d3d11) d3d11 = LoadLibraryA("d3d11.dll");
    if (!d3d11) return false;
    using D3D11CreateDeviceAndSwapChainFn = HRESULT(WINAPI*)(
        void*, int, HMODULE, UINT, const void*, UINT, UINT,
        const void*, void**, void**, void*, void**);
    auto createFn = reinterpret_cast<D3D11CreateDeviceAndSwapChainFn>(
        GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain"));
    if (!createFn) return false;

    // Minimal DXGI_SWAP_CHAIN_DESC layout for Win64 (zero SDK header needed)
    struct MiniRational { UINT Num; UINT Den; };
    struct MiniModeDesc { UINT W; UINT H; MiniRational Rate; UINT Format; UINT Scan; UINT Scale; };
    struct MiniSampleDesc { UINT Count; UINT Quality; };
    struct MiniSwapDesc {
        MiniModeDesc BufferDesc;
        MiniSampleDesc SampleDesc;
        UINT BufferUsage;
        UINT BufferCount;
        HWND OutputWindow;
        BOOL Windowed;
        UINT SwapEffect;
        UINT Flags;
    };
    HWND dummyHwnd = CreateWindowExA(0, "STATIC", "x99_dummy", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, nullptr, nullptr);
    if (!dummyHwnd) return false;

    MiniSwapDesc sd{};
    sd.BufferDesc.W = 16;
    sd.BufferDesc.H = 16;
    sd.BufferDesc.Format = 28; // DXGI_FORMAT_R8G8B8A8_UNORM
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = 0x20; // DXGI_USAGE_RENDER_TARGET_OUTPUT
    sd.BufferCount = 1;
    sd.OutputWindow = dummyHwnd;
    sd.Windowed = TRUE;
    sd.SwapEffect = 0; // DXGI_SWAP_EFFECT_DISCARD

    void* swapChain = nullptr;
    void* device = nullptr;
    void* context = nullptr;
    const UINT sdkVer = 7u; // D3D11_SDK_VERSION
    const HRESULT hr = createFn(nullptr, 1 /*HARDWARE*/, nullptr, 0, nullptr, 0, sdkVer,
                                &sd, &swapChain, &device, nullptr, &context);
    bool hooked = false;
    if (hr >= 0 && swapChain) {
        void** vtbl = *reinterpret_cast<void***>(swapChain);
        if (vtbl && vtbl[8]) { // Official IDXGISwapChain::Present slot 8
            hooked = g_inlineHooks.install(
                vtbl[8],
                reinterpret_cast<void*>(&Detour_DxgiPresent),
                reinterpret_cast<void**>(&g_origDxgiPresent));
        }
    }
    auto releaseCom = [](void* p) {
        if (!p) return;
        void** vtbl = *reinterpret_cast<void***>(p);
        if (vtbl && vtbl[2]) reinterpret_cast<ULONG(WINAPI*)(void*)>(vtbl[2])(p);
    };
    releaseCom(context);
    releaseCom(device);
    releaseCom(swapChain);
    DestroyWindow(dummyHwnd);
    return hooked;
}

inline bool installVulkanPresentInlineHook() {
    HMODULE vk = GetModuleHandleA("vulkan-1.dll");
    if (!vk) return false;
    FARPROC proc = GetProcAddress(vk, "vkQueuePresentKHR");
    if (!proc) return false;
    return g_inlineHooks.install(
        reinterpret_cast<void*>(proc),
        reinterpret_cast<void*>(&Detour_VkQueuePresentKHR),
        reinterpret_cast<void**>(&g_origVkPresent));
}

inline void* getCallerAddr() {
#if defined(_MSC_VER)
    return _ReturnAddress();
#elif defined(__GNUC__) || defined(__clang__)
    return __builtin_return_address(0);
#else
    return nullptr;
#endif
}

HMODULE g_selfModule = nullptr;
std::atomic<bool> g_r16RoleThreadStop{false};
std::atomic<DWORD> g_r16HotWorkerTids[5]{0, 0, 0, 0, 0};

inline shadercpu::r16::GameThreadRole classifyCurrentThreadRole() {
    const DWORD tid = GetCurrentThreadId();
    const DWORD rtid = g_r16RenderTid.load(std::memory_order_relaxed);
    if (rtid != 0 && tid == rtid) return shadercpu::r16::GameThreadRole::RenderThread;
    for (int i = 0; i < 5; ++i) {
        if (g_r16HotWorkerTids[i].load(std::memory_order_relaxed) == tid) {
            return shadercpu::r16::GameThreadRole::HotGameWorker;
        }
    }
    // If role monitor has not populated yet, treat non-loader hot thread conservatively.
    if (g_r16HotWorkerTids[0].load(std::memory_order_relaxed) == 0) {
        return shadercpu::r16::GameThreadRole::HotGameWorker;
    }
    return shadercpu::r16::GameThreadRole::BackgroundLoader;
}

DWORD WINAPI R16ThreadRoleMonitorProc(LPVOID) {
    FILETIME prevIdle{}, prevKernel{}, prevUser{};
    GetSystemTimes(&prevIdle, &prevKernel, &prevUser);
    auto ftToU64 = [](const FILETIME& ft) -> std::uint64_t {
        return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    };
    while (!g_r16RoleThreadStop.load(std::memory_order_relaxed)) {
        Sleep(1000u);
        FILETIME curIdle{}, curKernel{}, curUser{};
        std::uint64_t bgMask = 0ULL;
        bool updateBgAffinity = false;
        if (g_r16RightRingMask != 0ULL && GetSystemTimes(&curIdle, &curKernel, &curUser)) {
            const double util = shadercpu::r16::computeCpuUtilizationFromDeltas(
                ftToU64(curIdle) - ftToU64(prevIdle),
                ftToU64(curKernel) - ftToU64(prevKernel),
                ftToU64(curUser) - ftToU64(prevUser));
            prevIdle = curIdle; prevKernel = curKernel; prevUser = curUser;
            bgMask = shadercpu::r16::decideRingSpilloverMask(
                g_r16LeftRingMask, g_r16RightRingMask, util,
                shadercpu::r16::kRightRingSaturationThreshold, 2u);
            if (bgMask != g_r16LastSpillMask.load(std::memory_order_relaxed)) {
                g_r16LastSpillMask.store(bgMask, std::memory_order_relaxed);
                updateBgAffinity = true;
            }
        }
        const DWORD pid = GetCurrentProcessId();
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snap == INVALID_HANDLE_VALUE) continue;
        struct TidTime { DWORD tid; ULONGLONG cpu; };
        std::vector<TidTime> list;
        THREADENTRY32 te{};
        te.dwSize = sizeof(te);
        if (Thread32First(snap, &te)) {
            do {
                if (te.th32OwnerProcessID != pid) continue;
                HANDLE ht = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
                if (!ht) continue;
                FILETIME c{}, e{}, k{}, u{};
                if (GetThreadTimes(ht, &c, &e, &k, &u)) {
                    ULARGE_INTEGER uk{}, uu{};
                    uk.LowPart = k.dwLowDateTime; uk.HighPart = k.dwHighDateTime;
                    uu.LowPart = u.dwLowDateTime; uu.HighPart = u.dwHighDateTime;
                    list.push_back({ te.th32ThreadID, uk.QuadPart + uu.QuadPart });
                }
                CloseHandle(ht);
            } while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
        std::sort(list.begin(), list.end(), [](const TidTime& a, const TidTime& b) { return a.cpu > b.cpu; });
        for (int i = 0; i < 5; ++i) {
            g_r16HotWorkerTids[i].store(
                (i < static_cast<int>(list.size())) ? list[i].tid : 0u,
                std::memory_order_relaxed);
        }
        // Apply dynamic Ring spill-over ONLY to BackgroundLoader threads (never fights F1 hot/render threads).
        if (updateBgAffinity && bgMask != 0ULL) {
            const DWORD rtid = g_r16RenderTid.load(std::memory_order_relaxed);
            for (std::size_t i = 5u; i < list.size(); ++i) {
                if (list[i].tid == rtid) continue;
                HANDLE ht = OpenThread(THREAD_SET_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION, FALSE, list[i].tid);
                if (ht) {
                    SetThreadAffinityMask(ht, static_cast<DWORD_PTR>(bgMask));
                    CloseHandle(ht);
                }
            }
        }
    }
    return 0;
}

inline bool isCurrentlyLoadingScreen() {
    const ULONGLONG last = g_r16LastPresentTick.load(std::memory_order_relaxed);
    if (last == 0ULL) return false;
    const ULONGLONG now = GetTickCount64();
    return shadercpu::r16::FrameBudgetSpinPolicy::isLoadingScreenByFrameDeltaMs(
        static_cast<std::uint32_t>(now - last));
}

void* __cdecl Detour_Memcpy(void* dst, const void* src, std::size_t size) {
    // Fast-path (< 10 instructions): >98% of small copies skip straight to original.
    if (size < shadercpu::r16::kFastPathMinCopyBytes) {
        return g_origMemcpy ? g_origMemcpy(dst, src, size) : std::memcpy(dst, src, size);
    }
    const std::uintptr_t caller = reinterpret_cast<std::uintptr_t>(getCallerAddr());
    const auto mode = g_r16CopyTable.classifyFast(caller, size, g_r16NtThresholdBytes);
    if (mode == shadercpu::r16::CopyMode::PassThrough && size >= g_r16NtThresholdBytes) {
        // Automatically learn large streaming upload callsites without locks/allocations.
        g_r16CopyTable.record(caller, shadercpu::r16::CopyMode::WriteOnlyUpload,
                              static_cast<std::uint32_t>(size > 0xFFFFFFFFu ? 0xFFFFFFFFu : size));
    }
    if (mode == shadercpu::r16::CopyMode::WriteOnlyUpload) {
        g_r16NtCopies.fetch_add(1u, std::memory_order_relaxed);
        return shadercpu::r16::copyWriteOnlyNonTemporal(dst, src, size);
    }
    if (mode == shadercpu::r16::CopyMode::ReadWriteHot) {
        g_r16PrefetchCopies.fetch_add(1u, std::memory_order_relaxed);
        return shadercpu::r16::copyReadWritePrefetchT0(dst, src, size);
    }
    return g_origMemcpy ? g_origMemcpy(dst, src, size) : std::memcpy(dst, src, size);
}

void* __cdecl Detour_Memmove(void* dst, const void* src, std::size_t size) {
    if (size < shadercpu::r16::kFastPathMinCopyBytes) {
        return g_origMemmove ? g_origMemmove(dst, src, size) : std::memmove(dst, src, size);
    }
    // memmove may overlap: only accelerate with PREFETCHT0 (never non-temporal on overlap).
    const std::uintptr_t caller = reinterpret_cast<std::uintptr_t>(getCallerAddr());
    const auto mode = g_r16CopyTable.classifyFast(caller, size, g_r16NtThresholdBytes);
    if (mode == shadercpu::r16::CopyMode::ReadWriteHot) {
        g_r16PrefetchCopies.fetch_add(1u, std::memory_order_relaxed);
    }
    return g_origMemmove ? g_origMemmove(dst, src, size) : std::memmove(dst, src, size);
}

void WINAPI Detour_Sleep(DWORD ms) {
    if (ms <= 1u) {
        if (isCurrentlyLoadingScreen()) {
            g_r16LoadingSkips.fetch_add(1u, std::memory_order_relaxed);
        } else {
            g_r16SpinPolicy.loading_screen_active = false;
            if (g_r16SpinPolicy.shouldSpinWait(classifyCurrentThreadRole(), 200u)) {
                g_r16SpinWaits.fetch_add(1u, std::memory_order_relaxed);
                for (std::uint32_t i = 0; i < g_r16SpinPolicy.calibrated_pause_iters; ++i) {
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
                    _mm_pause();
#endif
                }
                if (ms == 0u) return;
            }
        }
    }
    if (g_origSleep) g_origSleep(ms);
}

LONG WINAPI Detour_NtWaitForSingleObject(HANDLE handle, BOOLEAN alertable, PLARGE_INTEGER timeout) {
    if (timeout && timeout->QuadPart < 0 && (-timeout->QuadPart) <= 2500LL /* <= 250 us */) {
        if (!isCurrentlyLoadingScreen() &&
            g_r16SpinPolicy.shouldSpinWait(classifyCurrentThreadRole(), 250u)) {
            g_r16SpinWaits.fetch_add(1u, std::memory_order_relaxed);
            for (std::uint32_t i = 0; i < g_r16SpinPolicy.calibrated_pause_iters; ++i) {
                if (WaitForSingleObject(handle, 0u) == WAIT_OBJECT_0) return 0 /* STATUS_SUCCESS */;
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
                _mm_pause();
#endif
            }
        }
    }
    return g_origNtWait ? g_origNtWait(handle, alertable, timeout) : -1;
}

LPVOID WINAPI Detour_VirtualAlloc(LPVOID addr, SIZE_T size, DWORD allocType, DWORD protect) {
    if (!g_origVirtualAlloc) return nullptr;
    const DWORD preferred = static_cast<DWORD>(
        g_interceptor.decideLargePageAllocFlags(
            static_cast<std::size_t>(size),
            static_cast<std::uint32_t>(allocType),
            g_largePagesReady,
            MEM_LARGE_PAGES));
    if (preferred != allocType) {
        LPVOID p = g_origVirtualAlloc(addr, size, preferred, protect);
        if (p) return p;
    }
    LPVOID res = g_origVirtualAlloc(addr, size, allocType, protect);
    if (g_abiRecording) {
        g_abiTrainer.recordApiCall(
            shadercpu::v8::ApiBoundaryId::Kernel32_VirtualAlloc,
            static_cast<std::uint32_t>(size > 0xFFFFFFFFu ? 0xFFFFFFFFu : size),
            static_cast<std::uint32_t>(allocType),
            0ULL, static_cast<std::uint32_t>(GetCurrentThreadId()), 0u, 0u);
        ++g_abiRecordedCount;
    }
    return res;
}

DWORD_PTR WINAPI Detour_SetThreadAffinityMask(HANDLE hThread, DWORD_PTR mask) {
    if (!g_origSetAffinity) return 0;
    const DWORD_PTR safeMask = static_cast<DWORD_PTR>(
        g_interceptor.interceptAffinityMask(
            static_cast<std::uint64_t>(mask),
            static_cast<std::uint64_t>(g_fullSystemMask),
            true));
    return g_origSetAffinity(hThread, safeMask);
}

std::vector<std::string> enumerateLoadedModuleNames() {
    std::vector<std::string> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return out;
    MODULEENTRY32 me{};
    me.dwSize = sizeof(me);
    if (Module32First(snap, &me)) {
        do {
            std::string name;
            for (const auto* p = me.szModule; *p; ++p) {
                name.push_back((*p >= 32 && *p < 127) ? static_cast<char>(*p) : '_');
            }
            out.push_back(name);
        } while (Module32Next(snap, &me));
    }
    CloseHandle(snap);
    return out;
}

} // namespace

extern "C" __declspec(dllexport) int __cdecl X99Hook_Attach(const char* shcc2Path) {
    using namespace shadercpu;
    if (!shcc2Path || !*shcc2Path) return 0;

    DWORD_PTR procMask = 0, sysMask = 0;
    GetProcessAffinityMask(GetCurrentProcess(), &procMask, &sysMask);
    g_fullSystemMask = sysMask;
    g_largePagesReady = r9::queryLargePageSupport().supported;

    char exePath[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    const std::string exeName(exePath);
    const auto mods = enumerateLoadedModuleNames();

    r8::NativeArtifactCacheV2 cache;
    std::string err;
    if (!cache.loadFromFile(shcc2Path, err)) return -1;

    const auto isaCaps = v75::detectIsaCapabilities();
    const auto isa = static_cast<v75::IsaTarget>(isaCaps.max_target);
    const std::uint64_t backendHash = r8::NativeArtifactCacheV2::makeKey(
        0xF1A0001ULL, (static_cast<std::uint64_t>(isaCaps.family) << 16) | isaCaps.model,
        isa, r8::hostAbiTarget());

    r7::BroadwellArchProfile backend{};
    backend.isa = isaCaps;
    backend.backend_key_hash = backendHash;
    r8::NativeArtifactEntry artEntry{};
    std::string lookupReason;
    const r8::NativeArtifactEntry* art = &artEntry;
    if (cache.lookup(0xF1A0001ULL, backend, isa, r8::hostAbiTarget(), artEntry, lookupReason) != r8::CacheLookupStatus::Hit) {
        return -2;
    }

    r9::CentralizedManifestEntry entry{};
    entry.api_name = "FmaAffine";
    entry.expected_backend_key_hash = backendHash;
    entry.expected_crc32 = art->code_crc32;
    entry.expected_fnv1a64 = art->code_fnv64;
    entry.artifact_bytes = art->code;

    if (!g_interceptor.prepareAndGate(exeName, mods, {}, entry, backendHash)) {
        return -3;
    }

    HMODULE mainMod = GetModuleHandleW(nullptr);
    g_interceptor.installIatHookWindows(
        mainMod, "kernel32.dll", "VirtualAlloc",
        reinterpret_cast<void*>(&Detour_VirtualAlloc),
        reinterpret_cast<void**>(&g_origVirtualAlloc));
    g_interceptor.installIatHookWindows(
        mainMod, "kernel32.dll", "SetThreadAffinityMask",
        reinterpret_cast<void*>(&Detour_SetThreadAffinityMask),
        reinterpret_cast<void**>(&g_origSetAffinity));
    // R16: universal low-layer copy & wait IAT hooks (fully reversible on detach)
    const std::uint64_t llcBytes = shadercpu::r16::detectDynamicLlcBytes();
    if (llcBytes > 0ULL) {
        g_r16NtThresholdBytes = shadercpu::r16::computeNtStoreThresholdBytes(llcBytes);
    }
    installInlineOrIat(mainMod, "ucrtbase.dll", "memcpy",
                       reinterpret_cast<void*>(&Detour_Memcpy), reinterpret_cast<void**>(&g_origMemcpy));
    installInlineOrIat(mainMod, "vcruntime140.dll", "memcpy",
                       reinterpret_cast<void*>(&Detour_Memcpy), reinterpret_cast<void**>(&g_origMemcpy));
    installInlineOrIat(mainMod, "ntdll.dll", "memcpy",
                       reinterpret_cast<void*>(&Detour_Memcpy), reinterpret_cast<void**>(&g_origMemcpy));
    installInlineOrIat(mainMod, "ntdll.dll", "RtlCopyMemory",
                       reinterpret_cast<void*>(&Detour_Memcpy), reinterpret_cast<void**>(&g_origMemcpy));
    installInlineOrIat(mainMod, "ucrtbase.dll", "memmove",
                       reinterpret_cast<void*>(&Detour_Memmove), reinterpret_cast<void**>(&g_origMemmove));
    installInlineOrIat(mainMod, "ntdll.dll", "memmove",
                       reinterpret_cast<void*>(&Detour_Memmove), reinterpret_cast<void**>(&g_origMemmove));
    installInlineOrIat(mainMod, "ntdll.dll", "NtWaitForSingleObject",
                       reinterpret_cast<void*>(&Detour_NtWaitForSingleObject), reinterpret_cast<void**>(&g_origNtWait));
    installInlineOrIat(mainMod, "kernelbase.dll", "Sleep",
                       reinterpret_cast<void*>(&Detour_Sleep), reinterpret_cast<void**>(&g_origSleep));
    (void)installDxgiPresentVtableInlineHook();
    (void)installVulkanPresentInlineHook();
    return 1;
}

extern "C" __declspec(dllexport) void __cdecl X99Hook_Detach() {
    g_inlineHooks.removeAll();
    g_interceptor.detachAndRestoreAll();
    g_origVirtualAlloc = nullptr;
    g_origSetAffinity = nullptr;
    g_abiRecording = false;
    g_shcp5Loader.unload();
    g_origMemcpy = nullptr;
    g_origMemmove = nullptr;
    g_origSleep = nullptr;
    g_origNtWait = nullptr;
}

extern "C" __declspec(dllexport) int __cdecl X99Hook_StartAbiRecording(std::uint32_t cpuFamily, std::uint32_t cpuModel) {
    g_abiTrainer.reset(cpuFamily, cpuModel);
    g_abiStartTick = GetTickCount64();
    g_abiRecordedCount = 0;
    g_abiRecording = true;
    return 1;
}

extern "C" __declspec(dllexport) int __cdecl X99Hook_StopAndSaveAbiPgo(const char* pgoPath, const char* shcp5OutPath) {
    g_abiRecording = false;
    if (!pgoPath || !*pgoPath) return 0;
    const ULONGLONG elapsedMs = (g_abiStartTick > 0) ? (GetTickCount64() - g_abiStartTick) : 0;
    const auto profile = g_abiTrainer.finalize(static_cast<std::uint32_t>(elapsedMs / 1000ULL));
    std::string err;
    if (!shadercpu::v8::saveAbiPgoFile(pgoPath, profile, err)) return -1;
    if (shcp5OutPath && *shcp5OutPath) {
        const auto bundle = shadercpu::v8::buildShcp5FromAbiPgo(profile);
        if (!shadercpu::v8::saveShcp5File(shcp5OutPath, bundle, err)) return -2;
    }
    return 1;
}

extern "C" __declspec(dllexport) int __cdecl X99Hook_LoadShcp5(const char* shcp5Path, std::uint64_t leftRingAffinityMask) {
    if (!shcp5Path || !*shcp5Path) return 0;
    std::string err;
    return g_shcp5Loader.loadFromFile(shcp5Path, err, leftRingAffinityMask) ? 1 : -1;
}

extern "C" __declspec(dllexport) int __cdecl X99Hook_DispatchHash(std::uint64_t hash64, std::uint32_t* outResult) {
    std::uint32_t val = 0;
    if (!g_shcp5Loader.executeByHash(hash64, val)) return 0;
    if (outResult) *outResult = val;
    return 1;
}

extern "C" __declspec(dllexport) std::uint64_t __cdecl X99Hook_GetAbiRecordedCount() {
    return g_abiRecordedCount;
}

extern "C" __declspec(dllexport) int __cdecl X99Hook_ConfigureR16(
    std::uint64_t ntThresholdBytes,
    std::uint32_t calibratedPauseIters,
    std::uint32_t maxSpinUs,
    std::uint64_t leftRingMask,
    std::uint64_t rightRingMask) {
    if (ntThresholdBytes >= shadercpu::r16::kFastPathMinCopyBytes) {
        g_r16NtThresholdBytes = static_cast<std::size_t>(ntThresholdBytes);
    }
    g_r16SpinPolicy.calibrated_pause_iters = calibratedPauseIters;
    g_r16SpinPolicy.max_spin_us = maxSpinUs;
    g_r16LeftRingMask = leftRingMask;
    g_r16RightRingMask = rightRingMask;
    return 1;
}

extern "C" __declspec(dllexport) void __cdecl X99Hook_NotifyPresent() {
    g_r16RenderTid.store(GetCurrentThreadId(), std::memory_order_relaxed);
    g_r16LastPresentTick.store(GetTickCount64(), std::memory_order_relaxed);
}

extern "C" __declspec(dllexport) void __cdecl X99Hook_GetR16Stats(
    std::uint64_t* outNtCopies,
    std::uint64_t* outPrefetchCopies,
    std::uint64_t* outSpinWaits,
    std::uint64_t* outLoadingSkips) {
    if (outNtCopies) *outNtCopies = g_r16NtCopies.load(std::memory_order_relaxed);
    if (outPrefetchCopies) *outPrefetchCopies = g_r16PrefetchCopies.load(std::memory_order_relaxed);
    if (outSpinWaits) *outSpinWaits = g_r16SpinWaits.load(std::memory_order_relaxed);
    if (outLoadingSkips) *outLoadingSkips = g_r16LoadingSkips.load(std::memory_order_relaxed);
}

extern "C" __declspec(dllexport) std::uint64_t __cdecl X99Hook_GetInterceptedCount() {
    return g_interceptor.counters().calls_intercepted;
}

DWORD WINAPI R16AutoBootstrapProc(LPVOID) {
    // Runs outside Windows loader lock so file I/O and IAT setup are deadlock-free.
    char dllPath[MAX_PATH]{};
    if (!g_selfModule || !GetModuleFileNameA(g_selfModule, dllPath, MAX_PATH)) return 0;
    std::string dir(dllPath);
    const std::size_t slash = dir.find_last_of("\\/");
    if (slash != std::string::npos) dir.resize(slash);

    std::string err;
    shadercpu::r16::AutoInjectConfig cfg{};
    const std::string cfgPath = dir + "\\X99_R16_AUTOINJECT_CONFIG.txt";
    if (shadercpu::r16::loadAutoInjectConfig(cfgPath, cfg, err)) {
        X99Hook_ConfigureR16(
            static_cast<std::uint64_t>(cfg.nt_store_threshold_bytes),
            cfg.calibrated_pause_iters,
            cfg.max_spin_us,
            cfg.left_ring_mask,
            cfg.right_ring_mask);
    }
    const std::string shcc2Path = dir + "\\X99_OPT_CACHE.shcc2";
    const int attached = X99Hook_Attach(shcc2Path.c_str());
    if (attached > 0) {
        const std::string shcp5Path = dir + "\\jogo_broadwell.shcp5";
        X99Hook_LoadShcp5(shcp5Path.c_str(), cfg.left_ring_mask);
        g_r16RoleThreadStop.store(false);
        HANDLE ht = CreateThread(nullptr, 0, R16ThreadRoleMonitorProc, nullptr, 0, nullptr);
        if (ht) CloseHandle(ht);
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_selfModule = hInst;
        DisableThreadLibraryCalls(hInst);
        HANDLE ht = CreateThread(nullptr, 0, R16AutoBootstrapProc, nullptr, 0, nullptr);
        if (ht) CloseHandle(ht);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_r16RoleThreadStop.store(true);
        X99Hook_Detach();
    }
    return TRUE;
}
#else
// Non-Windows stub so the source remains cataloged and clearly scoped.
int main() { return 0; }
#endif
