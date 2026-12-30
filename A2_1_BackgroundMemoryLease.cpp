// RingBusOpt A2.1 — opt-in, reversible background thread memory-priority lease.
// Dry-run is default. Only explicitly allowlisted background process images are eligible.
// The foreground process and any process with a visible window are always excluded.
// This does NOT alter CPU priority, affinity, pagefile policy, or game-process memory priority.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <tlhelp32.h>
#include <processthreadsapi.h>
#include <algorithm>
#include <atomic>
#include <cwctype>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

struct Lease { DWORD tid=0, pid=0; ULONGLONG processCreated=0; HANDLE thread=nullptr; ULONG oldPriority=MEMORY_PRIORITY_NORMAL; };
struct Candidate { DWORD pid=0; ULONGLONG processCreated=0; std::wstring fullPath; };
static std::vector<Lease> g_leases;
static std::set<std::wstring> g_allowNames, g_allowPaths;
static std::map<DWORD,Candidate> g_reportedDryRun;
static HANDLE g_stop=nullptr, g_event=nullptr;
static HWINEVENTHOOK g_hook=nullptr;
alignas(64) static std::atomic<DWORD> g_pending{0};
static DWORD g_foreground=0;
static bool g_apply=false;

static std::wstring lower(std::wstring s) { std::transform(s.begin(),s.end(),s.begin(),[](wchar_t c){return (wchar_t)towlower(c);}); return s; }
static BOOL WINAPI ctrl(DWORD c) { if(c==CTRL_C_EVENT||c==CTRL_BREAK_EVENT||c==CTRL_CLOSE_EVENT||c==CTRL_LOGOFF_EVENT||c==CTRL_SHUTDOWN_EVENT){ if(g_stop) SetEvent(g_stop); return TRUE;} return FALSE; }
static void CALLBACK eventProc(HWINEVENTHOOK,DWORD e,HWND w,LONG,LONG,DWORD,DWORD) {
    if(e!=EVENT_SYSTEM_FOREGROUND) return; DWORD p=0; if(w) GetWindowThreadProcessId(w,&p); g_pending.store(p); if(g_event) SetEvent(g_event);
}
static bool visibleWindow(DWORD pid) {
    struct C { DWORD pid; bool found; } c{pid,false};
    EnumWindows([](HWND w,LPARAM p)->BOOL { auto*c=(C*)p; DWORD id=0; GetWindowThreadProcessId(w,&id); if(id==c->pid && IsWindowVisible(w)){c->found=true;return FALSE;} return TRUE; },(LPARAM)&c);
    return c.found;
}
static std::wstring processPath(HANDLE p) {
    wchar_t b[32768]{}; DWORD n=32768;
    if(!QueryFullProcessImageNameW(p,0,b,&n)) return L"";
    std::wstring s(b,n); std::replace(s.begin(),s.end(),L'/',L'\\'); return lower(s);
}
static std::wstring baseName(const std::wstring& path) {
    const auto x=path.find_last_of(L"\\/");
    return x==std::wstring::npos ? path : path.substr(x+1);
}
static bool processCreation(HANDLE p, ULONGLONG& stamp) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if(!GetProcessTimes(p,&created,&exited,&kernel,&user)) return false;
    stamp=(static_cast<ULONGLONG>(created.dwHighDateTime)<<32)|created.dwLowDateTime;
    return stamp!=0;
}
static bool allowedImage(const std::wstring& fullPath) {
    if(fullPath.empty()) return false;
    if(g_allowNames.count(baseName(fullPath))) return true;
    return g_allowPaths.count(fullPath)!=0;
}
static bool isWindowsPath(const std::wstring& path) {
    wchar_t win[MAX_PATH]{}; UINT wn=GetWindowsDirectoryW(win,MAX_PATH);
    if(!wn||wn>=MAX_PATH) return true;
    std::wstring a=path, b=lower(std::wstring(win,wn));
    std::replace(b.begin(),b.end(),L'/',L'\\');
    return a.size()>b.size() && a.compare(0,b.size(),b)==0 && a[b.size()]==L'\\';
}
static void restore() {
    for(auto i=g_leases.rbegin();i!=g_leases.rend();++i) {
        if(i->thread) { MEMORY_PRIORITY_INFORMATION old{}; old.MemoryPriority=i->oldPriority;
            SetThreadInformation(i->thread,ThreadMemoryPriority,&old,sizeof(old)); CloseHandle(i->thread); }
    }
    g_leases.clear();
}
static void reconcileForForeground(DWORD foreground) {
    g_foreground=foreground;
    std::map<DWORD,Candidate> candidates; // TID -> process identity; rebuilt to catch hot-added threads and PID reuse.
    if(foreground && (!g_allowNames.empty() || !g_allowPaths.empty())) {
        DWORD session=0;
        if(ProcessIdToSessionId(GetCurrentProcessId(),&session)) {
            HANDLE ps=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
            if(ps!=INVALID_HANDLE_VALUE) {
                PROCESSENTRY32W pe{}; pe.dwSize=sizeof(pe);
                if(Process32FirstW(ps,&pe)) do {
                    const DWORD pid=pe.th32ProcessID;
                    if(pid<=4 || pid==foreground) continue;
                    DWORD sid=0;
                    if(!ProcessIdToSessionId(pid,&sid)||sid!=session) continue;
                    HANDLE ph=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
                    if(!ph) continue;
                    const std::wstring path=processPath(ph);
                    ULONGLONG created=0;
                    const bool safe=allowedImage(path) && !isWindowsPath(path) &&
                                    processCreation(ph,created) && !visibleWindow(pid);
                    CloseHandle(ph);
                    if(!safe) continue;

                    HANDLE ts=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
                    if(ts==INVALID_HANDLE_VALUE) continue;
                    THREADENTRY32 te{}; te.dwSize=sizeof(te);
                    if(Thread32First(ts,&te)) do {
                        if(te.th32OwnerProcessID==pid)
                            candidates.emplace(te.th32ThreadID,Candidate{pid,created,path});
                    } while(Thread32Next(ts,&te));
                    CloseHandle(ts);
                } while(Process32NextW(ps,&pe));
                CloseHandle(ps);
            }
        }
    }

    // Keep dry-run output edge-triggered rather than printing the same TID every second.
    for(auto it=g_reportedDryRun.begin();it!=g_reportedDryRun.end();) {
        auto c=candidates.find(it->first);
        if(c==candidates.end() || c->second.pid!=it->second.pid ||
           c->second.processCreated!=it->second.processCreated) it=g_reportedDryRun.erase(it);
        else ++it;
    }

    // Drop leases that are no longer eligible or whose original thread has exited.
    for(auto it=g_leases.begin();it!=g_leases.end();) {
        DWORD exitCode=0;
        const bool alive=it->thread && GetExitCodeThread(it->thread,&exitCode) && exitCode==STILL_ACTIVE;
        const auto c=candidates.find(it->tid);
        const bool stillSameCandidate=(c!=candidates.end() && c->second.pid==it->pid &&
            c->second.processCreated==it->processCreated);
        if(!alive || !stillSameCandidate) {
            if(alive && it->thread) {
                MEMORY_PRIORITY_INFORMATION old{}; old.MemoryPriority=it->oldPriority;
                SetThreadInformation(it->thread,ThreadMemoryPriority,&old,sizeof(old));
            }
            if(it->thread) CloseHandle(it->thread);
            it=g_leases.erase(it);
        } else ++it;
    }

    for(const auto& candidate:candidates) {
        const DWORD tid=candidate.first, pid=candidate.second.pid;
        bool already=false;
        for(const auto& lease:g_leases) if(lease.tid==tid && lease.pid==pid &&
            lease.processCreated==candidate.second.processCreated) { already=true; break; }
        if(already) continue;
        HANDLE th=OpenThread(THREAD_QUERY_INFORMATION|THREAD_SET_INFORMATION,FALSE,tid);
        if(!th) continue; // Thread may have exited between snapshot and OpenThread.
        if(GetProcessIdOfThread(th)!=pid) { CloseHandle(th); continue; }
        // TID/PID may have been recycled after the snapshots; verify process creation identity again.
        HANDLE verifyProcess=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        ULONGLONG verifyCreated=0;
        const bool sameProcess=verifyProcess && processCreation(verifyProcess,verifyCreated) &&
            verifyCreated==candidate.second.processCreated && processPath(verifyProcess)==candidate.second.fullPath;
        if(verifyProcess) CloseHandle(verifyProcess);
        if(!sameProcess) { CloseHandle(th); continue; }
        MEMORY_PRIORITY_INFORMATION before{};
        if(!GetThreadInformation(th,ThreadMemoryPriority,&before,sizeof(before))) { CloseHandle(th); continue; }
        if(!g_apply) {
            auto reported=g_reportedDryRun.find(tid);
            if(reported==g_reportedDryRun.end() || reported->second.pid!=pid ||
               reported->second.processCreated!=candidate.second.processCreated) {
                std::wcout<<L"Thread candidato PID="<<pid<<L" TID="<<tid
                          <<L" prioridade atual="<<before.MemoryPriority<<L" -> LOW (dry-run)\n";
                g_reportedDryRun[tid]=candidate.second;
            }
            CloseHandle(th);
            continue;
        }
        std::wcout<<L"Aplicando Memory Priority LOW: PID="<<pid<<L" TID="<<tid
                  <<L" (anterior="<<before.MemoryPriority<<L")\n";

        // Revalidate foreground and visibility immediately before changing thread state.
        DWORD now=0; HWND fw=GetForegroundWindow(); if(fw) GetWindowThreadProcessId(fw,&now);
        if(now!=foreground || pid==now || visibleWindow(pid) || GetProcessIdOfThread(th)!=pid) { CloseHandle(th); continue; }
        MEMORY_PRIORITY_INFORMATION low{}; low.MemoryPriority=MEMORY_PRIORITY_LOW;
        if(SetThreadInformation(th,ThreadMemoryPriority,&low,sizeof(low)))
            g_leases.push_back({tid,pid,candidate.second.processCreated,th,before.MemoryPriority});
        else CloseHandle(th);
    }
}

int wmain(int argc,wchar_t**argv) {
    for(int i=1;i<argc;i++) {
        std::wstring a=argv[i];
        if(a==L"--apply") g_apply=true;
        else if(a==L"--allow" && i+1<argc) {
            std::wstring token=argv[++i]; std::replace(token.begin(),token.end(),L'/',L'\\'); token=lower(token);
            if(token.find(L'\\')==std::wstring::npos && token.find(L':')==std::wstring::npos) {
                if(token.find(L'.')==std::wstring::npos) token+=L".exe";
                g_allowNames.insert(token);
            } else {
                wchar_t full[32768]{}; DWORD n=GetFullPathNameW(token.c_str(),32768,full,nullptr);
                if(!n || n>=32768) { std::wcerr<<L"ERRO: caminho --allow invalido: "<<token<<L"\n"; return 2; }
                std::wstring normalized(full,n); std::replace(normalized.begin(),normalized.end(),L'/',L'\\');
                g_allowPaths.insert(lower(normalized));
            }
        }
        else if(a==L"--help") { std::wcout<<L"Uso: A2_1_BackgroundMemoryLease.exe [--allow nome.exe|caminho\\completo\\app.exe ...] [--apply]\nDry-run e padrao; allowlist por nome ou caminho exato; identidade de processo protegida por CreationTime; reconcilia TIDs a cada 1 s; Ctrl+C restaura prioridades capturadas.\n"; return 0; }
    }
    if(g_allowNames.empty() && g_allowPaths.empty()) { std::wcerr<<L"ERRO: informe ao menos um --allow nome.exe ou caminho completo. Nenhum processo sera alterado.\n"; return 2; }
    g_stop=CreateEventW(nullptr,TRUE,FALSE,nullptr); g_event=CreateEventW(nullptr,FALSE,FALSE,nullptr); if(!g_stop||!g_event)return 3;
    SetConsoleCtrlHandler(ctrl,TRUE);
    g_hook=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,nullptr,eventProc,0,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
    if(!g_hook)return 4;
    DWORD initial=0; HWND fw=GetForegroundWindow(); if(fw)GetWindowThreadProcessId(fw,&initial); g_pending.store(initial); SetEvent(g_event);
    std::wcout<<(g_apply?L"A2.1 MEMORY PRIORITY ativo (allowlist + identidade; hot-add polling 1 s); Ctrl+C restaura.\n":L"A2.1 MEMORY PRIORITY DRY-RUN; hot-add polling 1 s; nenhum estado sera alterado.\n");
    MSG m{}; HANDLE waits[2]={g_stop,g_event}; bool done=false;
    while(!done) { DWORD w=MsgWaitForMultipleObjects(2,waits,FALSE,1000,QS_ALLINPUT); if(w==WAIT_OBJECT_0)break;
        if(w==WAIT_OBJECT_0+2) while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE)){if(m.message==WM_QUIT){done=true;break;}TranslateMessage(&m);DispatchMessageW(&m);}
        DWORD p=g_pending.exchange(0), current=0; HWND f=GetForegroundWindow(); if(f)GetWindowThreadProcessId(f,&current); if(p!=current)p=current;
        if(p!=g_foreground) { restore(); reconcileForForeground(p); }
        else if(w==WAIT_TIMEOUT) reconcileForForeground(current);
    }
    UnhookWinEvent(g_hook); restore(); SetConsoleCtrlHandler(ctrl,FALSE); CloseHandle(g_event); CloseHandle(g_stop); return 0;
}
