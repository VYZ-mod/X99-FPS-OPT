// ShaderCPU v7.1 / X99FPSOPT — Foreground Placement Lease (Windows x64, NO Pairlat)
// Uses validated X99_OPT_PROFILE.bin (SHCP v3) + live Windows topology + reversible ideal-processor hints.
// Zero MSR writes, zero EXE patching, zero hard affinity, zero frequency/core changes.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <processthreadsapi.h>
#include <psapi.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "../core/shadercpu_arch_style.hpp"
#include "../core/rb_hot_thread_select.hpp"
#include "../core/rb_x99_v4.hpp"
#include "../core/shadercpu_v7_profiles.hpp"
#include "../core/shadercpu_v7_engine.hpp"
#include "../core/shadercpu_v7_f1_policy.hpp"
#include "../core/shadercpu_v7_win_runtime.hpp"
#include "../core/shadercpu_v75_profiles.hpp"
#include "../core/shadercpu_v75_observer.hpp"
#include "../core/shadercpu_v76_dispatch.hpp"
#include "../core/shadercpu_v77_adaptive.hpp"

struct Core { PROCESSOR_NUMBER lp[2]{}; int lpCount=0; int node=-1; };
struct HotThread { DWORD tid=0; HANDLE h=nullptr; ULONGLONG cpu100ns=0; PROCESSOR_NUMBER old{}; bool changed=false; int oldPrio=0; bool prioChanged=false; };

static HANDLE g_stop=nullptr;
static HANDLE g_event=nullptr;
static std::atomic<DWORD> g_pendingPid{0};
static std::atomic<bool> g_pending{false};
static HWINEVENTHOOK g_hook=nullptr;
static std::vector<HotThread> g_lease;
static DWORD g_leasePid=0;
static bool g_timer1msActive=false;
static shadercpu::WinRuntimeLease g_winLease;
static shadercpu::v77::PerGameAdaptiveStore g_gameStore;
alignas(64) static shadercpu::v77::AdaptivePollingController g_pollCtrl(500, 4000);
static shadercpu::v77::MultiObjectiveMetrics g_baselineMo{};
static shadercpu::v77::MultiObjectiveVerdict g_lastMoVerdict{};
static std::string g_activeExeLower;
static std::uint16_t g_activeCpuFam = 0, g_activeCpuModel = 0, g_activePhysCores = 0;
static shadercpu::v77::GameBoundClass g_activeBoundClass = shadercpu::v77::GameBoundClass::UnknownInsufficientData;


static BOOL WINAPI ctrlHandler(DWORD c){
    if(c==CTRL_C_EVENT||c==CTRL_BREAK_EVENT||c==CTRL_CLOSE_EVENT||c==CTRL_LOGOFF_EVENT||c==CTRL_SHUTDOWN_EVENT){
        if(g_stop) SetEvent(g_stop);
        return TRUE;
    }
    return FALSE;
}

static bool cpuCheck(){
    int r[4]{}; __cpuid(r,0);
    if((DWORD)r[1]!=0x756e6547u||(DWORD)r[3]!=0x49656e69u||(DWORD)r[2]!=0x6c65746eu) return false;
    __cpuid(r,1);
    DWORD s=(DWORD)r[0], f=(s>>8)&15, m=(s>>4)&15;
    if(f==15) f+=(s>>20)&255;
    if(f==6) m|=(s>>12)&0xf0;
    if(f!=6||m!=0x4f) return false;
    char brand[49]{};
    for(int leaf=0;leaf<3;leaf++){ __cpuid(r,0x80000002+leaf); memcpy(brand+leaf*16,r,16); }
    return rbx99v4::supportedSku(std::string(brand));
}

static bool relation(LOGICAL_PROCESSOR_RELATIONSHIP rel, std::vector<unsigned char>& b){
    DWORD n=0; GetLogicalProcessorInformationEx(rel,nullptr,&n);
    if(!n) return false;
    b.resize(n);
    return GetLogicalProcessorInformationEx(rel,(PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)b.data(),&n)!=FALSE;
}

static bool topology(std::vector<Core>& cores, std::wstring* outReason = nullptr){
    auto fail = [&](const std::wstring& msg) -> bool {
        if (outReason) *outReason = msg;
        return false;
    };
    if(!cpuCheck()){
        return fail(L"CPUID nao reconhecido como E5 v4 class (Family 6 / Model 0x4F).");
    }
    std::vector<unsigned char> cb;
    if(!relation(RelationProcessorCore,cb)){
        return fail(L"Falha ao ler nucleos ativos via GetLogicalProcessorInformationEx.");
    }
    cores.clear();
    size_t off=0; uint64_t unionMask=0; size_t activeLps=0;
    while(off<cb.size()){
        auto* e=(PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(cb.data()+off);
        if(!e->Size || e->Size>cb.size()-off) break;
        if(e->Relationship==RelationProcessorCore){
            if(e->Processor.GroupCount>=1 && e->Processor.GroupMask[0].Group==0){
                uint64_t m=(uint64_t)e->Processor.GroupMask[0].Mask;
                int count=(int)__popcnt64(m);
                if(count>=1 && count<=2 && !(unionMask&m)){
                    unionMask|=m;
                    Core c; c.lpCount=count; c.node=0; int k=0;
                    for(int b=0;b<64;b++) if(m&(1ull<<b)){ c.lp[k].Group=0; c.lp[k].Number=(BYTE)b; ++k; }
                    cores.push_back(c);
                    activeLps+=(size_t)count;
                }
            }
        }
        off+=e->Size;
    }
    if(!rbx99v4::supportedActiveCoreCount((int)cores.size())){
        return fail(L"Nucleos fisicos ativos fora de 10-22 (detectados: " + std::to_wstring(cores.size()) + L").");
    }
    // Optional NUMA mapping (do NOT fail-closed if X99 BIOS/Windows reports quirks).
    std::vector<unsigned char> nb;
    if(relation(RelationNumaNode,nb)){
        struct N{ int id; uint64_t mask; };
        std::vector<N> nodes; off=0;
        while(off<nb.size()){
            auto* e=(PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)(nb.data()+off);
            if(!e->Size || e->Size>nb.size()-off) break;
            if(e->Relationship==RelationNumaNode && e->NumaNode.GroupMask.Group==0){
                uint64_t m=(uint64_t)e->NumaNode.GroupMask.Mask;
                if(m) nodes.push_back({(int)e->NumaNode.NodeNumber,m});
            }
            off+=e->Size;
        }
        if(!nodes.empty()){
            for(auto& c:cores){
                uint64_t m=1ull<<c.lp[0].Number;
                if(c.lpCount==2) m|=1ull<<c.lp[1].Number;
                for(auto& n:nodes) if((m&n.mask)==m){ c.node=n.id; break; }
            }
        }
    }
    return true;
}

static ULONGLONG fileTime64(const FILETIME& f){
    ULARGE_INTEGER u{}; u.LowPart=f.dwLowDateTime; u.HighPart=f.dwHighDateTime;
    return u.QuadPart;
}

static bool getExeName(DWORD pid, std::wstring& outName){
    outName.clear();
    if(!pid||pid==GetCurrentProcessId()||pid<=4) return false;
    HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!p) return false;
    wchar_t name[MAX_PATH]{}; DWORD cap=MAX_PATH;
    const bool ok=QueryFullProcessImageNameW(p,0,name,&cap)!=FALSE;
    CloseHandle(p);
    if(!ok) return false;
    std::wstring s(name);
    const auto pos=s.find_last_of(L"\\/");
    if(pos!=std::wstring::npos) s=s.substr(pos+1);
    outName=s;
    return true;
}

static DWORD findProcessPidByNames(const wchar_t* const names[], size_t count, std::wstring* outExe){
    HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snap==INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{}; pe.dwSize=sizeof(pe);
    DWORD found=0;
    if(Process32FirstW(snap,&pe)){
        do{
            std::wstring exe=pe.szExeFile;
            std::wstring lower=exe;
            std::transform(lower.begin(),lower.end(),lower.begin(),[](wchar_t c){return (wchar_t)towlower(c);});
            for(size_t i=0;i<count;++i){
                if(lower==names[i]){
                    found=pe.th32ProcessID;
                    if(outExe) *outExe=exe;
                    break;
                }
            }
            if(found) break;
            pe.dwSize=sizeof(pe);
        }while(Process32NextW(snap,&pe));
    }
    CloseHandle(snap);
    return found;
}

static bool eligibleWindow(HWND w, DWORD& pid, std::wstring* outExe=nullptr){
    if(!w||!IsWindowVisible(w)) return false;
    GetWindowThreadProcessId(w,&pid);
    std::wstring exe;
    if(!getExeName(pid,exe)) return false;
    std::wstring lower=exe;
    std::transform(lower.begin(),lower.end(),lower.begin(),[](wchar_t c){return (wchar_t)towlower(c);});
    static const wchar_t* deny[]={
        L"explorer.exe",L"dwm.exe",L"winlogon.exe",L"csrss.exe",L"sihost.exe",
        L"searchhost.exe",L"startmenuexperiencehost.exe",L"applicationframehost.exe",
        L"taskmgr.exe",L"x99fpsopt.exe",L"a1_9_foregroundautolease.exe"
    };
    for(auto* x:deny) if(lower==x) return false;
    if(outExe) *outExe=exe;
    return true;
}

static void CALLBACK winEvent(HWINEVENTHOOK,DWORD ev,HWND hwnd,LONG,LONG,DWORD,DWORD){
    if(ev!=EVENT_SYSTEM_FOREGROUND) return;
    DWORD pid=0; if(hwnd) GetWindowThreadProcessId(hwnd,&pid);
    g_pendingPid.store(pid); g_pending.store(true);
    if(g_event) SetEvent(g_event);
}

static bool snapshotThreadTimes(DWORD pid, std::map<DWORD,ULONGLONG>& out){
    out.clear();
    HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
    if(snap==INVALID_HANDLE_VALUE) return false;
    THREADENTRY32 te{}; te.dwSize=sizeof(te);
    if(Thread32First(snap,&te)){
        do{
            if(te.th32OwnerProcessID==pid){
                HANDLE h=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,te.th32ThreadID);
                if(h){
                    FILETIME c,e,k,u;
                    if(GetThreadTimes(h,&c,&e,&k,&u)) out[te.th32ThreadID]=fileTime64(k)+fileTime64(u);
                    CloseHandle(h);
                }
            }
            te.dwSize=sizeof(te);
        }while(Thread32Next(snap,&te));
    }
    CloseHandle(snap);
    return !out.empty();
}

static bool sampleHot(DWORD pid, std::vector<HotThread>& hot){
    std::map<DWORD,ULONGLONG> a,b;
    if(!snapshotThreadTimes(pid,a)) return false;
    Sleep(220);
    if(!snapshotThreadTimes(pid,b)) return false;
    std::vector<rbhot::Sample> samples;
    for(auto& x:b){
        auto i=a.find(x.first);
        if(i!=a.end()&&x.second>i->second) samples.push_back({x.first,x.second-i->second});
    }
    std::vector<rbhot::Sample> selected;
    if(!rbhot::select_dynamic(samples,selected)) return false;
    hot.clear();
    for(const auto& sample:selected){
        HotThread t;
        t.tid=sample.tid; t.cpu100ns=sample.cpu100ns_delta;
        t.h=OpenThread(THREAD_QUERY_LIMITED_INFORMATION|THREAD_SET_INFORMATION,FALSE,t.tid);
        if(!t.h||GetProcessIdOfThread(t.h)!=pid){ if(t.h) CloseHandle(t.h); continue; }
        if(!GetThreadIdealProcessorEx(t.h,&t.old)){ CloseHandle(t.h); continue; }
        hot.push_back(t);
    }
    return !hot.empty();
}

static void restoreLease(){
    for(auto i=g_lease.rbegin();i!=g_lease.rend();++i){
        if(i->prioChanged&&i->h){
            SetThreadPriority(i->h,i->oldPrio);
        }
        if(i->changed&&i->h){
            PROCESSOR_NUMBER prev{};
            SetThreadIdealProcessorEx(i->h,&i->old,&prev);
        }
    }
    for(auto& t:g_lease) if(t.h) CloseHandle(t.h);
    g_lease.clear();
    g_leasePid=0;
    g_winLease.restore();
    if(g_timer1msActive){ timeEndPeriod(1); g_timer1msActive=false; }
}

/* Order cores so the fastest single-thread physical cores come first, clustered by
   largest NUMA node to reduce cross-node migration hints on Broadwell-EP CoD/2-node systems. */
static std::vector<size_t> buildCoreOrder(const std::vector<Core>& cores, const shadercpu::BinaryProfileV3& profile){
    std::vector<size_t> ranked;
    std::vector<bool> seen(cores.size(), false);
    for(int i=0;i<32;++i){
        const int idx=profile.preferred_core_order[i];
        if(idx>=0 && (size_t)idx<cores.size() && !seen[(size_t)idx]){
            ranked.push_back((size_t)idx);
            seen[(size_t)idx]=true;
        }
    }
    for(size_t i=0;i<cores.size();++i) if(!seen[i]) ranked.push_back(i);

    std::map<int,std::vector<size_t>> byNode;
    for(size_t idx:ranked) byNode[cores[idx].node].push_back(idx);
    std::vector<std::pair<int,std::vector<size_t>>> groups(byNode.begin(),byNode.end());
    std::sort(groups.begin(),groups.end(),[](const auto& a,const auto& b){
        if(a.second.size()!=b.second.size()) return a.second.size()>b.second.size();
        return a.first<b.first;
    });
    std::vector<size_t> order;
    for(const auto& g:groups) for(size_t idx:g.second) order.push_back(idx);
    return order;
}

static shadercpu::ProfileId matchPerGameProfile(const shadercpu::BinaryProfileV3& profile, const std::wstring& exeName) {
    if (exeName.empty()) return shadercpu::ProfileId::GamingMixed;
    std::string lower; lower.reserve(exeName.size());
    for (wchar_t ch : exeName) lower.push_back((char)towlower(ch));
    for (std::uint16_t i = 0; i < profile.num_per_game_profiles && i < shadercpu::kMaxPerGameProfiles; ++i) {
        std::string g = profile.per_game_profiles[i].exe_name;
        std::transform(g.begin(), g.end(), g.begin(), [](unsigned char c){ return (char)tolower(c); });
        if (!g.empty() && lower == g) return static_cast<shadercpu::ProfileId>(profile.per_game_profiles[i].profile_id);
    }
    return shadercpu::ProfileId::GamingMixed;
}

static size_t selectWorkerBudget(const shadercpu::BinaryProfileV3& profile,
                                 size_t activePhysicalCores,
                                 bool useAllPhysicalCores,
                                 shadercpu::ProfileId pid){
    if(useAllPhysicalCores) return activePhysicalCores;
    const std::size_t idx = (static_cast<std::size_t>(pid) < shadercpu::kNumSpecializedProfiles) ? static_cast<std::size_t>(pid) : static_cast<std::size_t>(shadercpu::ProfileId::GamingMixed);
    const auto& gm = profile.profiles[idx];
    size_t w = gm.winner_config.worker_count;
    if(w == 0) {
        const auto& gmain = profile.profiles[static_cast<std::size_t>(shadercpu::ProfileId::GamingMain)];
        w = gmain.winner_config.worker_count;
    }
    return std::min<size_t>(activePhysicalCores, std::max<size_t>(1, w));
}

static bool applyForPid(DWORD pid,
                        const std::vector<Core>& cores,
                        const shadercpu::BinaryProfileV3& profile,
                        bool doApply,
                        bool useAllPhysicalCores,
                        bool requireForeground,
                        bool useTimer1ms,
                        int* outHotCount,
                        const std::wstring& exeName,
                        int* outHintedCount,
                        std::wstring* outPolicySummary = nullptr,
                        const shadercpu::v76::DispatchPlanV5* planV5 = nullptr,
                        const shadercpu::v75::BinaryProfileV4* profV4 = nullptr,
                        shadercpu::v77::InterventionLevel level = shadercpu::v77::InterventionLevel::Adaptive){
    std::vector<HotThread> hot;
    if(!sampleHot(pid,hot)) return false;
    auto closeAll=[&](){ for(auto& t:hot) if(t.h){ CloseHandle(t.h); t.h=nullptr; } };
    if(WaitForSingleObject(g_stop,0)==WAIT_OBJECT_0){ closeAll(); return false; }
    DWORD currentPid=0;
    if(requireForeground && (!eligibleWindow(GetForegroundWindow(),currentPid)||currentPid!=pid)){
        closeAll(); return false;
    }

    // Fix #2: Feed REAL measured OS thread CPU deltas from sampleHot() into classifyGameBehaviorV77()
    shadercpu::v77::GameTelemetryInput gti{};
    gti.thread_cpu_deltas_desc.reserve(hot.size());
    for (const auto& t : hot) gti.thread_cpu_deltas_desc.push_back(static_cast<double>(t.cpu100ns));
    std::sort(gti.thread_cpu_deltas_desc.begin(), gti.thread_cpu_deltas_desc.end(), std::greater<double>());
    gti.lab_ram_to_l3_bw_ratio = (profile.lab.l3_bw_gbps > 0.0) ? (profile.lab.dram_read_bw_gbps / profile.lab.l3_bw_gbps) : 1.0;
    gti.lab_l3_contention_ratio = profile.lab.l3_contention_ratio;
    // Note: has_frametime & has_external_gpu_util remain false until real external PresentMon/ETW/GPU telemetry is supplied.
    const auto gameAssess = shadercpu::v77::classifyGameBehaviorV77(gti);
    g_activeBoundClass = gameAssess.bound_class;

    // Fix #1: Build & EFFECTIVELY ENFORCE F1ExecutionPlanV77 (apply_reversible_hints & hint_thread_budget)
    shadercpu::v77::F1ExecutionPlanV77 f1Plan{};
    bool hasV77Plan = false;
    if (planV5 != nullptr) {
        const auto liveIsa = shadercpu::v75::detectIsaCapabilities();
        const std::uint16_t liveFam = profV4 ? profV4->hardware.cpu_family : profile.hardware.cpu_family;
        const std::uint16_t liveMod = profV4 ? profV4->hardware.cpu_model : profile.hardware.cpu_model;
        const int liveLog = profV4 ? (int)profV4->hardware.active_logical_threads : (int)profile.hardware.active_logical_threads;
        f1Plan = shadercpu::v77::buildF1ExecutionPlanV77(*planV5, liveIsa, liveFam, liveMod, (int)cores.size(), liveLog, level, gameAssess);
        if (!f1Plan.valid) { closeAll(); return false; }
        hasV77Plan = true;
    }

    // Fix #3: Update PerGameAdaptiveStore & AdaptivePollingController in the main F1 path
    std::string exeLower; exeLower.reserve(exeName.size());
    for (wchar_t ch : exeName) exeLower.push_back((char)towlower(ch));
    g_activeExeLower = exeLower;
    g_activeCpuFam = profile.hardware.cpu_family;
    g_activeCpuModel = profile.hardware.cpu_model;
    g_activePhysCores = (std::uint16_t)cores.size();
    if (!exeLower.empty()) {
        shadercpu::v77::PerGameAdaptiveRecord rec{};
        if (const auto* prev = g_gameStore.findCompatible(exeLower, g_activeCpuFam, g_activeCpuModel, g_activePhysCores)) {
            rec = *prev;
            if (rec.last_bound_class != gameAssess.bound_class) g_pollCtrl.nextIntervalMs(false);
            else g_pollCtrl.nextIntervalMs(true);
        } else {
            rec.exe_lower = exeLower;
            rec.cpu_family = g_activeCpuFam;
            rec.cpu_model = g_activeCpuModel;
            rec.active_phys_cores = g_activePhysCores;
            g_pollCtrl.nextIntervalMs(false);
        }
        rec.last_bound_class = gameAssess.bound_class;
        rec.level = level;
        rec.observations += 1;
        g_gameStore.upsert(rec);
    }

    const auto matchedPid = matchPerGameProfile(profile, exeName);
    const auto f1Decision = shadercpu::computeF1RuntimeDecision(profile, matchedPid, cores.size(), useAllPhysicalCores, useTimer1ms);
    size_t maxPhysHints = f1Decision.max_physical_hints;
    if (hasV77Plan) {
        if (!f1Plan.apply_reversible_hints) {
            // Conservative / observe-only mode: apply ZERO thread hints!
            if (outHotCount) *outHotCount = (int)hot.size();
            if (outHintedCount) *outHintedCount = 0;
            if (outPolicySummary) outPolicySummary->assign(f1Plan.summary.begin(), f1Plan.summary.end());
            g_leasePid = pid;
            closeAll();
            return true;
        }
        if (!useAllPhysicalCores) {
            maxPhysHints = std::min(cores.size(), std::max<size_t>(1, f1Plan.hint_thread_budget));
        }
    }
    const size_t placeCount = std::min(hot.size(), maxPhysHints);
    const auto baseOrder = buildCoreOrder(cores, profile);
    std::vector<size_t> coreOrder; coreOrder.reserve(baseOrder.size());
    for (size_t pi : f1Decision.core_indices) if (pi < baseOrder.size()) coreOrder.push_back(baseOrder[pi]);
    if (coreOrder.size() < baseOrder.size()) coreOrder = baseOrder;
    if (outPolicySummary) {
        const std::string& sum = hasV77Plan ? f1Plan.summary : f1Decision.summary;
        outPolicySummary->assign(sum.begin(), sum.end());
    }

    if(outHotCount) *outHotCount=(int)hot.size();
    if(outHintedCount) *outHintedCount=(int)placeCount;

    if(!doApply){ closeAll(); return placeCount>0; }
    if(WaitForSingleObject(g_stop,0)==WAIT_OBJECT_0){ closeAll(); return false; }
    if(requireForeground && (!eligibleWindow(GetForegroundWindow(),currentPid)||currentPid!=pid)){
        closeAll(); return false;
    }

    bool ok=true;
    for(size_t k=0;k<placeCount;++k){
        auto& t=hot[k];
        PROCESSOR_NUMBER cur{};
        if(!GetThreadIdealProcessorEx(t.h,&cur)||cur.Group!=0){ ok=false; break; }
        t.old=cur;
        PROCESSOR_NUMBER target=cores[coreOrder[k]].lp[0];
        PROCESSOR_NUMBER prev{};
        if(!SetThreadIdealProcessorEx(t.h,&target,&prev)){ ok=false; break; }
        if(prev.Group!=t.old.Group||prev.Number!=t.old.Number){
            PROCESSOR_NUMBER back{};
            SetThreadIdealProcessorEx(t.h,&prev,&back);
            ok=false; break;
        }
        t.changed=true;
    }
    if(!ok){
        for(auto i=hot.rbegin();i!=hot.rend();++i){
            if(i->changed){ PROCESSOR_NUMBER p{}; SetThreadIdealProcessorEx(i->h,&i->old,&p); }
        }
        closeAll();
        return false;
    }

    if(f1Decision.int_dep_boost && placeCount>0 && hot[0].h){
        const int curPrio = GetThreadPriority(hot[0].h);
        if(curPrio != THREAD_PRIORITY_ERROR_RETURN && curPrio < THREAD_PRIORITY_ABOVE_NORMAL){
            hot[0].oldPrio = curPrio;
            if(SetThreadPriority(hot[0].h, THREAD_PRIORITY_ABOVE_NORMAL)){
                hot[0].prioChanged = true;
                if(outPolicySummary){ if(!outPolicySummary->empty()) *outPolicySummary += L"+"; *outPolicySummary += L"MAIN-BOOST"; }
            }
        }
    }

    if(f1Decision.allow_timer_1ms && !g_timer1msActive){
        if(timeBeginPeriod(1)==TIMERR_NOERROR) g_timer1msActive=true;
    }

    std::vector<HotThread> lease; lease.reserve(placeCount);
    for(size_t i=0;i<hot.size();++i){
        if(i<placeCount) lease.push_back(std::move(hot[i]));
        else if(hot[i].h){ CloseHandle(hot[i].h); hot[i].h=nullptr; }
    }
    std::vector<std::uint8_t> preferredLogicalCpus;
    preferredLogicalCpus.reserve(placeCount);
    for(size_t k=0;k<placeCount;++k){
        preferredLogicalCpus.push_back(static_cast<std::uint8_t>(cores[coreOrder[k]].lp[0].Number));
    }
    g_winLease.apply(pid, profile, f1Decision, preferredLogicalCpus);
    if (outPolicySummary && !g_winLease.active_tags.empty()) {
        std::wstring wt(g_winLease.active_tags.begin(), g_winLease.active_tags.end());
        if (!outPolicySummary->empty()) *outPolicySummary += L"+";
        *outPolicySummary += wt;
    }

    g_lease=std::move(lease);
    g_leasePid=pid;
    return true;
}

// GUI bridge: instant reversible application guided by SHCP v3 profile (NO benchmarks during gameplay, NO Pairlat).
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
                                std::wstring* outPolicySummary){
    if(outHotCount) *outHotCount=0;
    if(outHintedCount) *outHintedCount=0;
    if(outExeName&&outExeCap) outExeName[0]=L'\0';
    if(outTargetPid) *outTargetPid=0;
    if(outError) outError->clear();

    if(g_leasePid) restoreLease();
    if(g_stop){ CloseHandle(g_stop); g_stop=nullptr; }
    g_stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    if(!g_stop){ if(outError)*outError=L"Falha interna ao criar evento de controle."; return false; }

    shadercpu::v75::BinaryProfileV4 profV4{};
    bool migratedFromV3 = false;
    std::string err;
    if(!profilePath||!shadercpu::v75::loadBinaryProfileV4OrMigrate(profilePath,profV4,migratedFromV3,err)){
        if(outError)*outError=L"Perfil X99_OPT_PROFILE.bin (SHCP v4/v3) ausente ou invalido. Clique em TREINAR primeiro.";
        CloseHandle(g_stop); g_stop=nullptr; return false;
    }
    if(!profV4.restore_policy.allow_ideal_processor_hints){
        if(outError)*outError=L"Politica do perfil desabilitou dicas reversiveis.";
        CloseHandle(g_stop); g_stop=nullptr; return false;
    }
    shadercpu::BinaryProfileV3 profile{};
    profile.hardware = profV4.hardware;
    profile.lab = profV4.lab;
    profile.exec_units = profV4.exec_units;
    profile.windows_env = profV4.windows_env;
    profile.restore_policy.allow_ideal_processor_hints = profV4.restore_policy.allow_ideal_processor_hints;
    profile.restore_policy.allow_bg_memory_priority = profV4.restore_policy.allow_bg_opt_in_throttle;
    profile.num_win_experiments = profV4.num_win_experiments;
    for (std::uint16_t i = 0; i < profV4.num_win_experiments && i < shadercpu::kMaxWinExperiments; ++i) {
        profile.win_experiments[i] = profV4.win_experiments[i];
    }
    for (std::size_t i = 0; i < 32; ++i) profile.preferred_core_order[i] = (std::int32_t)profV4.preferred_core_order[i];
    const auto& mxV4 = profV4.kernels[static_cast<std::size_t>(shadercpu::v75::KernelClass::MixedWorkload)];
    if (mxV4.validated_independent && mxV4.verdict == (std::uint8_t)shadercpu::v75::PromotionVerdict::Promote) {
        profile.profiles[static_cast<std::size_t>(shadercpu::ProfileId::GamingMixed)].winner_config.worker_count = mxV4.winner_workers;
        profile.profiles[static_cast<std::size_t>(shadercpu::ProfileId::GamingMixed)].winner_config.tile_kb = mxV4.winner_tile_kb;
    }
    const auto live=shadercpu::detectHardware();
    std::string mismatch;
    if(!shadercpu::hardwareMatches(profile.hardware,live,mismatch)){
        if(outError)*outError=L"Perfil desatualizado para esta CPU/BIOS/SMT. Clique em TREINAR novamente.";
        CloseHandle(g_stop); g_stop=nullptr; return false;
    }

    std::vector<Core> cores;
    std::wstring topoReason;
    if(!topology(cores,&topoReason)){
        if(outError)*outError=topoReason.empty()?L"Topologia fora do suporte E5 v4 class (10-22 nucleos ativos).":topoReason;
        CloseHandle(g_stop); g_stop=nullptr; return false;
    }

    DWORD pid=0; std::wstring exe; bool reqFg=true;
    if(targetCpuz){
        static const wchar_t* kCpuzNames[]={L"cpuz_x64.exe", L"cpuz.exe"};
        pid=findProcessPidByNames(kCpuzNames, 2, &exe);
        if(!pid){
            if(outError)*outError=L"CPU-Z (cpuz.exe / cpuz_x64.exe) nao encontrado em execucao.";
            CloseHandle(g_stop); g_stop=nullptr; return false;
        }
        reqFg=false; // Works even when CPU-Z is unmaximized or behind other windows
    } else {
        if(!eligibleWindow(GetForegroundWindow(),pid,&exe)){
            if(outError)*outError=L"Coloque o jogo em primeiro plano e pressione F1 (ou marque Alvo CPU-Z).";
            CloseHandle(g_stop); g_stop=nullptr; return false;
        }
    }
    if(outExeName&&outExeCap) wcsncpy_s(outExeName,outExeCap,exe.c_str(),_TRUNCATE);
    if(outTargetPid) *outTargetPid=pid;

    // V7.7 REAL: Load or compile SHCP v5 DispatchPlanV5 and pass DIRECTLY into applyForPid()
    // so real hot-thread deltas drive classifyGameBehaviorV77() and F1ExecutionPlanV77 controls placement.
    shadercpu::v76::DispatchPlanV5 planV5{};
    std::string planErr;
    const std::string planPath = std::string(profilePath) + ".plan";
    if (!shadercpu::v76::loadDispatchPlanV5(planPath, planV5, planErr)) {
        planV5 = shadercpu::v76::compileDispatchPlanV5(profV4, shadercpu::v75::detectIsaCapabilities());
    }
    const bool ok = applyForPid(pid, cores, profile, true, useAllPhysicalCores, reqFg, useTimer1ms,
                                outHotCount, exe, outHintedCount, outPolicySummary,
                                &planV5, &profV4, shadercpu::v77::InterventionLevel::Adaptive);
    if(ok && outPolicySummary && migratedFromV3){ if(!outPolicySummary->empty()) *outPolicySummary += L"+"; *outPolicySummary += L"MIG-V3"; }
    if(!ok){
        if(outError)*outError=targetCpuz
            ? L"Inicie o Bench do CPU-Z antes de apertar F1 (ou rode este app como Admin)."
            : L"Nenhuma thread quente elegivel encontrada ou janela mudou durante a medicao.";
        restoreLease();
        CloseHandle(g_stop); g_stop=nullptr;
    }
    return ok;
}

// V7.7 continuous learning hook: evaluates real external frametime/lows when provided,
// updates AdaptivePollingController interval, updates PerGameAdaptiveStore, and rolls back on Reject.
std::uint32_t ForegroundTickContinuousLearning(const shadercpu::v77::MultiObjectiveMetrics* curMo,
                                               bool* outRolledBack = nullptr) {
    if (outRolledBack) *outRolledBack = false;
    if (!curMo || !curMo->valid) {
        return g_pollCtrl.nextIntervalMs(true);
    }
    if (!g_baselineMo.valid) {
        g_baselineMo = *curMo;
        return g_pollCtrl.nextIntervalMs(false);
    }
    g_lastMoVerdict = shadercpu::v77::evaluateMultiObjectiveAB(g_baselineMo, *curMo);
    const bool stable = (g_lastMoVerdict.verdict != shadercpu::v75::PromotionVerdict::Reject);
    if (!g_activeExeLower.empty()) {
        if (const auto* prev = g_gameStore.findCompatible(g_activeExeLower, g_activeCpuFam, g_activeCpuModel, g_activePhysCores)) {
            auto rec = *prev;
            if (g_lastMoVerdict.verdict == shadercpu::v75::PromotionVerdict::Promote) {
                rec.promoted = true;
                rec.best_composite_delta_pct = g_lastMoVerdict.composite_delta_pct;
            } else if (g_lastMoVerdict.verdict == shadercpu::v75::PromotionVerdict::Reject) {
                rec.regressions += 1;
            }
            g_gameStore.upsert(rec);
        }
    }
    if (!stable && g_leasePid != 0) {
        restoreLease();
        g_baselineMo = shadercpu::v77::MultiObjectiveMetrics{};
        if (outRolledBack) *outRolledBack = true;
    }
    return g_pollCtrl.nextIntervalMs(stable);
}

void ForegroundRestoreOnce(){
    restoreLease();
    if(g_stop){ SetEvent(g_stop); CloseHandle(g_stop); g_stop=nullptr; }
}

int wmain(int argc, wchar_t** argv){
    bool apply=false;
    std::string profilePath=shadercpu::kDefaultProfileFilename;
    for(int i=1;i<argc;i++){
        const std::wstring a(argv[i]);
        if(a==L"--apply") apply=true;
        else if(a==L"--profile"&&i+1<argc){
            const std::wstring wp(argv[++i]);
            profilePath.assign(wp.begin(),wp.end());
        }
    }
    shadercpu::BinaryProfileV3 profile{}; std::string err;
    if(!shadercpu::loadBinaryProfileV3(profilePath,profile,err)){
        std::wcerr<<L"Perfil ShaderCPU v7 (SHCP v3) invalido ou ausente. Treine com ShaderCPU --train primeiro.\n";
        return 2;
    }
    std::vector<Core> cores;
    if(!topology(cores)){
        std::wcerr<<L"Topologia nao corresponde a 10-22 nucleos ativos E5-26xx/46xx v4 class.\n";
        return 3;
    }
    g_stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    g_event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!g_stop||!g_event) return 5;
    SetConsoleCtrlHandler(ctrlHandler,TRUE);
    g_hook=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,nullptr,winEvent,0,0,
                           WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
    if(!g_hook){ std::wcerr<<L"SetWinEventHook falhou.\n"; return 6; }
    DWORD initial=0;
    if(eligibleWindow(GetForegroundWindow(),initial)){ g_pendingPid.store(initial); g_pending.store(true); SetEvent(g_event); }
    std::wcout<<L"A2.0 v7 ativo (ShaderCPU SHCP v3, sem Pairlat); modo "<<(apply?L"APPLY":L"DRY-RUN")<<L". Ctrl+C restaura.\n";
    MSG msg{}; bool stop=false; HANDLE waits[2]={g_stop,g_event};
    while(!stop){
        DWORD w=MsgWaitForMultipleObjects(2,waits,FALSE,INFINITE,QS_ALLINPUT);
        if(w==WAIT_OBJECT_0){ stop=true; break; }
        if(w==WAIT_OBJECT_0+2){
            while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
                if(msg.message==WM_QUIT){ stop=true; break; }
                TranslateMessage(&msg); DispatchMessageW(&msg);
            }
        }
        if(g_pending.exchange(false)){
            DWORD pid=0; eligibleWindow(GetForegroundWindow(),pid);
            if(pid!=g_leasePid){
                restoreLease();
                if(pid){ int h=0,p=0; applyForPid(pid,cores,profile,apply,false,true,false,&h,L"",&p); }
            }
        }
    }
    UnhookWinEvent(g_hook); restoreLease(); SetConsoleCtrlHandler(ctrlHandler,FALSE);
    CloseHandle(g_event); CloseHandle(g_stop);
    return 0;
}
