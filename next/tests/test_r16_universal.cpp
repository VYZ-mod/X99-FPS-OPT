#include "../core/shadercpu_r16_universal_policy.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

int main() {
    using namespace shadercpu::r16;

    // 1. Dynamic LLC threshold scaling (never hardcoded 35 MB)
    const std::size_t t15 = computeNtStoreThresholdBytes(15ULL * 1024ULL * 1024ULL);
    const std::size_t t35 = computeNtStoreThresholdBytes(35ULL * 1024ULL * 1024ULL);
    const std::size_t t55 = computeNtStoreThresholdBytes(55ULL * 1024ULL * 1024ULL);
    assert(t15 < t35 && t35 < t55);
    assert(t15 >= 65536u && t55 <= 524288u);

    // 2. Universal game process filter
    assert(isUniversalGameProcess("C:\\Games\\MyGame.exe", { "kernel32.dll", "d3d11.dll" }));
    assert(isUniversalGameProcess("C:\\Games\\VulkanApp.exe", { "vulkan-1.dll" }));
    assert(!isUniversalGameProcess("C:\\Program Files\\Google\\Chrome\\chrome.exe", { "dxgi.dll", "d3d11.dll" }));
    assert(!isUniversalGameProcess("C:\\Windows\\explorer.exe", { "dxgi.dll" }));
    assert(!isUniversalGameProcess("C:\\Steam\\steam.exe", { "d3d11.dll" }));
    assert(!isUniversalGameProcess("C:\\Tools\\notepad.exe", { "kernel32.dll", "user32.dll" }));

    // 3. Automatic anti-cheat guard
    assert(hasAntiCheatPresence({ "explorer.exe", "BEService.exe" }, { "d3d11.dll" }, "C:\\Game\\g.exe"));
    assert(hasAntiCheatPresence({ "explorer.exe" }, { "EasyAntiCheat_x64.dll" }, "C:\\Game\\g.exe"));
    assert(hasAntiCheatPresence({ "vgk.sys" }, { "d3d12.dll" }, "C:\\Game\\g.exe"));
    assert(!hasAntiCheatPresence({ "explorer.exe", "discord.exe" }, { "d3d11.dll", "dxgi.dll" }, "C:\\Games\\CleanGame.exe"));

    // 4. Conditional Ring spill-over rule
    const std::uint64_t leftMask  = 0b000000001111111ULL; // 7 cores
    const std::uint64_t rightMask = 0b111111100000000ULL; // 7 cores
    assert(decideRingSpilloverMask(leftMask, rightMask, 0.50) == rightMask); // calm -> ZERO Left Ring interference
    assert(decideRingSpilloverMask(leftMask, rightMask, 0.91) == rightMask); // still below 92%
    const std::uint64_t spilled = decideRingSpilloverMask(leftMask, rightMask, 0.95, 0.92, 2u);
    assert((spilled & rightMask) == rightMask);
    assert((spilled & leftMask) == 0b11ULL); // borrows only 2 cores when saturated

    // 5. Lock-free 64B-aligned CopyClassifierTable + < 32 KB fast-path
    static_assert(alignof(CopyClassifierSlot) == 64, "CopyClassifierSlot must be 64B aligned");
    CopyClassifierTable tbl;
    tbl.clear();
    const std::uintptr_t csUpload = 0x140010000ULL;
    const std::uintptr_t csHot    = 0x140020000ULL;
    tbl.record(csUpload, CopyMode::WriteOnlyUpload, 131072u);
    tbl.record(csHot, CopyMode::ReadWriteHot, 65536u);
    assert(tbl.classifyFast(csUpload, 1024u, t35) == CopyMode::PassThrough);      // < 32 KB fast-path
    assert(tbl.classifyFast(csUpload, 131072u, t35) == CopyMode::WriteOnlyUpload);
    assert(tbl.classifyFast(csHot, 65536u, t35) == CopyMode::ReadWriteHot);
    assert(tbl.classifyFast(0xDEADBEEFULL, 65536u, t35) == CopyMode::PassThrough);
    assert(tbl.classifyFast(0xDEADBEEFULL, t35 * 4u, t35) == CopyMode::WriteOnlyUpload);

    // 6. Surgical copy bit-exactness
    alignas(32) static std::uint8_t src[131072], dst1[131072], dst2[131072];
    for (std::size_t i = 0; i < sizeof(src); ++i) src[i] = static_cast<std::uint8_t>((i * 29u + 7u) & 0xFFu);
    copyWriteOnlyNonTemporal(dst1, src, sizeof(src));
    copyReadWritePrefetchT0(dst2, src, sizeof(src));
    assert(std::memcmp(dst1, src, sizeof(src)) == 0);
    assert(std::memcmp(dst2, src, sizeof(src)) == 0);

    // 7. Frame-budget calibrated _mm_pause() + Loading-Screen Safe-Guard
    FrameBudgetSpinPolicy sp{};
    sp.calibrated_pause_iters = 64u;
    sp.max_spin_us = 250u;
    sp.loading_screen_active = false;
    assert(sp.shouldSpinWait(GameThreadRole::RenderThread, 100u));
    assert(sp.shouldSpinWait(GameThreadRole::HotGameWorker, 200u));
    assert(!sp.shouldSpinWait(GameThreadRole::BackgroundLoader, 50u));   // never spin background loaders
    assert(!sp.shouldSpinWait(GameThreadRole::RenderThread, 500u));      // > frame wait budget
    sp.loading_screen_active = FrameBudgetSpinPolicy::isLoadingScreenByFrameDeltaMs(300u);
    assert(sp.loading_screen_active);
    assert(!sp.shouldSpinWait(GameThreadRole::RenderThread, 100u));      // suspended on loading screen

    // 8. AutoInjectConfig roundtrip
    AutoInjectConfig cfg{};
    cfg.llc_bytes = 35ULL * 1024ULL * 1024ULL;
    cfg.nt_store_threshold_bytes = t35;
    cfg.left_ring_mask = leftMask;
    cfg.right_ring_mask = rightMask;
    cfg.train_duration_sec = 600u;
    const std::string cfgPath = "/tmp/test_r16_cfg.txt";
    std::string err;
    assert(saveAutoInjectConfig(cfgPath, cfg, err));
    AutoInjectConfig reloaded{};
    assert(loadAutoInjectConfig(cfgPath, reloaded, err));
    assert(reloaded.enabled && reloaded.llc_bytes == cfg.llc_bytes);
    assert(reloaded.nt_store_threshold_bytes == t35);
    assert(reloaded.left_ring_mask == leftMask && reloaded.right_ring_mask == rightMask);
    std::remove(cfgPath.c_str());

    // 9. Real PAUSE calibration (non-hardcoded, safely clamped [16, 1024])
    const std::uint32_t cal = calibrateBroadwellPauseIters(80u);
    assert(cal >= 16u && cal <= 1024u);

    // 10. CPU utilization delta calculation
    assert(computeCpuUtilizationFromDeltas(500u, 500u, 500u) == 0.5);
    assert(computeCpuUtilizationFromDeltas(0u, 1000u, 1000u) == 1.0);
    assert(computeCpuUtilizationFromDeltas(0u, 0u, 0u) == 0.0);

    // 11. On-disk anti-cheat folder check
    std::error_code ec;
    const std::filesystem::path fakeGame = "/tmp/r16_ac_test_game";
    std::filesystem::create_directories(fakeGame / "EasyAntiCheat", ec);
    assert(hasAntiCheatFolderOnDisk((fakeGame / "game.exe").string()));
    std::filesystem::remove_all(fakeGame, ec);
    assert(!hasAntiCheatFolderOnDisk((fakeGame / "game.exe").string()));

    std::puts("PASS: R16 Universal & Automatic Policy (Dynamic L3 / Game Filter / AC Guard / Ring Spill-Over / L1 Copy Table / Frame-Budget Spin)");
    return 0;
}
