#include "../core/shadercpu_v7_win_runtime.hpp"
#include <cassert>
#include <cstring>
#include <iostream>
#include <vector>

int main() {
    // 1. Protected system/security process denylist
    assert(shadercpu::isEssentialSystemProcessAscii("System"));
    assert(shadercpu::isEssentialSystemProcessAscii("dwm.exe"));
    assert(shadercpu::isEssentialSystemProcessAscii("MsMpEng.exe"));
    assert(shadercpu::isEssentialSystemProcessAscii("AUDIODG.EXE"));
    assert(shadercpu::isEssentialSystemProcessAscii("explorer.exe"));
    assert(shadercpu::isEssentialSystemProcessAscii("X99FPSOPT.exe"));
    assert(!shadercpu::isEssentialSystemProcessAscii("chrome.exe"));
    assert(!shadercpu::isEssentialSystemProcessAscii("discord.exe"));
    assert(!shadercpu::isEssentialSystemProcessAscii("steamwebhelper.exe"));

    // 2. Background memory throttling policy
    shadercpu::BinaryProfileV3 prof{};
    shadercpu::F1RuntimeDecision dec{};
    prof.windows_env.memory_pressure_pct = 40;
    prof.restore_policy.allow_bg_memory_priority = 0;
    dec.ram_bw_cap = false;
    assert(!shadercpu::shouldApplyBackgroundMemThrottle(prof, dec));

    dec.ram_bw_cap = true;
    assert(shadercpu::shouldApplyBackgroundMemThrottle(prof, dec));

    dec.ram_bw_cap = false;
    prof.windows_env.memory_pressure_pct = 72;
    assert(shadercpu::shouldApplyBackgroundMemThrottle(prof, dec));

    prof.windows_env.memory_pressure_pct = 40;
    prof.restore_policy.allow_bg_memory_priority = 1;
    assert(shadercpu::shouldApplyBackgroundMemThrottle(prof, dec));

    // 3. Power scheme switch decision
    std::strncpy(prof.windows_env.power_scheme, "Balanced", sizeof(prof.windows_env.power_scheme) - 1);
    assert(shadercpu::shouldSwitchToHighPerfPower(prof));
    std::strncpy(prof.windows_env.power_scheme, "Power Saver", sizeof(prof.windows_env.power_scheme) - 1);
    assert(shadercpu::shouldSwitchToHighPerfPower(prof));
    std::strncpy(prof.windows_env.power_scheme, "High performance", sizeof(prof.windows_env.power_scheme) - 1);
    assert(!shadercpu::shouldSwitchToHighPerfPower(prof));

    // 4. WinRuntimeLease apply / restore lifecycle
    std::strncpy(prof.windows_env.power_scheme, "Balanced", sizeof(prof.windows_env.power_scheme) - 1);
    dec.ram_bw_cap = true;
    shadercpu::WinRuntimeLease lease;
    std::vector<std::uint8_t> lps = {0, 2, 4, 6};
    assert(lease.apply(1234, prof, dec, lps));
    assert(lease.active);
    assert(lease.game_pid == 1234);
    assert(lease.active_tags.find("PWR-HIGH") != std::string::npos);
    assert(lease.active_tags.find("BG-READY") != std::string::npos);

    lease.restore();
    assert(!lease.active);
    assert(lease.game_pid == 0);
    assert(lease.active_tags.empty());
    assert(!lease.power_plan_changed);

    // INT-DEP-BOOST triggers PWR-HIGH even on custom non-High plans
    std::strncpy(prof.windows_env.power_scheme, "Custom Plan", sizeof(prof.windows_env.power_scheme) - 1);
    dec.int_dep_boost = false;
    assert(!shadercpu::shouldSwitchToHighPerfPower(prof, dec));
    dec.int_dep_boost = true;
    assert(shadercpu::shouldSwitchToHighPerfPower(prof, dec));

    // Zero PID rejected cleanly
    assert(!lease.apply(0, prof, dec, lps));
    assert(!lease.active);

    std::cout << "test_win_runtime: PASS\n";
    return 0;
}
