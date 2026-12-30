#include "../core/shadercpu_profile.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>

int main() {
    using namespace shadercpu;
    BinaryProfile p{};
    initPreferredCoreOrder(p);
    copyFixedString(p.hardware.cpu_brand, sizeof(p.hardware.cpu_brand),
                    rbx99v4::decodeAsciiPrefix((const unsigned char[]){0x49, 0x6e, 0x74, 0x65, 0x6c, 0x28, 0x52, 0x29, 0x20, 0x58, 0x65, 0x6f, 0x6e, 0x28, 0x52, 0x29, 0x20, 0x43, 0x50, 0x55, 0x20, 0x45, 0x35, 0x2d, 0x32, 0x36, 0x39, 0x39, 0x20, 0x76, 0x34, 0x20, 0x40, 0x20, 0x32, 0x2e, 0x32, 0x30, 0x47, 0x48, 0x7a}, 41));
    copyFixedString(p.hardware.os_tag, sizeof(p.hardware.os_tag), "Windows 11 x64");
    p.hardware.cpu_family = 6;
    p.hardware.cpu_model = 0x4F;
    p.hardware.active_physical_cores = 22;
    p.hardware.active_logical_threads = 44;
    p.hardware.smt_state = static_cast<std::uint8_t>(SmtState::On);
    p.hardware.numa_nodes = 1;
    p.hardware.l1d_kb = 32;
    p.hardware.l2_kb = 256;
    p.hardware.l3_mb = 55;
    p.hardware.broadwell_ep_eligible = 1;

    p.best_config.worker_count = 20;
    p.best_config.use_smt_threads = 0;
    p.best_config.scheduler_mode = static_cast<std::uint8_t>(SchedulerMode::ClusterLocalSteal);
    p.best_config.tile_kb = 256;
    p.best_config.steal_batch = 2;
    p.best_config.align_bytes = 64;

    p.baseline_metrics.composite_score = 1000.0;
    p.best_metrics.composite_score = 1120.0;
    p.relative_gain_vs_baseline = 0.12;
    p.passes_conservative_gate = 1;

    const std::string path = "test_x99_opt_profile.bin";
    std::string err;
    assert(saveBinaryProfile(path, p, err));
    assert(p.crc32_checksum != 0);

    // 1. Round-trip load
    BinaryProfile loaded{};
    assert(loadBinaryProfile(path, loaded, err));
    assert(loaded.crc32_checksum == p.crc32_checksum);
    assert(loaded.hardware.active_physical_cores == 22);
    assert(loaded.best_config.worker_count == 20);
    assert(loaded.best_config.tile_kb == 256);

    // 2. Machine fingerprint match / mismatch checks
    std::string reason;
    assert(hardwareMatches(loaded.hardware, p.hardware, reason));
    auto diff = p.hardware;
    diff.active_physical_cores = 18;
    assert(!hardwareMatches(loaded.hardware, diff, reason));
    assert(!reason.empty());

    auto diffSmt = p.hardware;
    diffSmt.smt_state = static_cast<std::uint8_t>(SmtState::Off);
    assert(!hardwareMatches(loaded.hardware, diffSmt, reason));

    // 3. Corruption (flip 1 byte) must fail CRC32 check
    {
        std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(static_cast<std::streamoff>(sizeof(BinaryProfile) - 10));
        char byte = 0x5A;
        f.write(&byte, 1);
    }
    BinaryProfile corrupt{};
    assert(!loadBinaryProfile(path, corrupt, err));
    assert(err.find("CRC32") != std::string::npos);

    std::remove(path.c_str());

    // 4. Safety invariant enforcement
    p.restore_policy.never_modify_msr = 0;
    assert(!validateProfile(p, err));

    std::cout << "ShaderCPU binary profile & CRC32 test: PASS\n";
    return 0;
}
