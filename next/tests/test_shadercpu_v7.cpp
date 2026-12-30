#include "../core/shadercpu_v7_profiles.hpp"
#include "../core/shadercpu_v7_engine.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

int main() {
    const std::string path = "tmp_test_shadercpu_v7_1.bin";
    std::remove(path.c_str());

    int maxPct = 0, callbackCount = 0;
    shadercpu::DeepTrainingOptions opts{};
    opts.quick_mode = true;
    auto res = shadercpu::runDeepTrainingV7(path, opts, [&](int pct, double, double, const std::string&, const std::string&) {
        assert(pct >= 0 && pct <= 100);
        if (pct > maxPct) maxPct = pct;
        ++callbackCount;
    });
    assert(res.ok);
    assert(!res.cancelled);
    assert(callbackCount >= 10);
    assert(maxPct == 100);
    assert(res.profile.format_version == 3);
    assert(res.profile.num_profiles == shadercpu::kNumSpecializedProfiles);
    assert(res.profile.num_per_game_profiles >= 4);

    // Lab metrics
    assert(res.profile.lab.l1_bw_gbps > 0.0);
    assert(res.profile.lab.dram_read_bw_gbps > 0.0);
    assert(res.profile.lab.dram_write_bw_gbps > 0.0);
    assert(res.profile.lab.core_pingpong_ns > 0.0);
    assert(res.profile.lab.false_sharing_ns > 0.0);
    assert(res.profile.lab.padded_sharing_ns > 0.0);

    // Execution units
    assert(res.profile.exec_units.int_mops > 0.0);
    assert(res.profile.exec_units.int_dep_mops > 0.0);
    assert(res.profile.exec_units.fp_scalar_mops > 0.0);
    assert(res.profile.exec_units.sse_mops > 0.0);
    assert(res.profile.exec_units.avx2_mops > 0.0);
    assert(res.profile.exec_units.fma_mops > 0.0);

    // 9 dedicated AAA game kernels
    for (std::size_t i = 0; i < shadercpu::kNumGameKernels; ++i) {
        assert(res.profile.game_kernels[i].p50_us > 0.0);
        assert(res.profile.game_kernels[i].p99_us >= res.profile.game_kernels[i].p50_us);
    }

    // Save & reload SHCP v3
    std::string err;
    assert(shadercpu::saveBinaryProfileV3(path, res.profile, err));
    shadercpu::BinaryProfileV3 loaded{};
    assert(shadercpu::loadBinaryProfileV3(path, loaded, err));
    assert(loaded.crc32_checksum == res.profile.crc32_checksum);
    assert(loaded.training_generation == 1);

    // Report check
    const std::string rep = shadercpu::formatProfileV3Report(loaded);
    assert(rep.find("SHCP v3") != std::string::npos);
    assert(rep.find("MainThread") != std::string::npos);
    assert(rep.find("MixedWorkload") != std::string::npos);
    assert(rep.find("AVX2") != std::string::npos);
    assert(rep.find("FMA") != std::string::npos);
    assert(rep.find("FalseShare") != std::string::npos);

    // Generation #2 reload
    auto res2 = shadercpu::runDeepTrainingV7(path, opts, nullptr);
    assert(res2.ok);
    assert(res2.profile.training_generation == 2);

    // Corruption rejection
    {
        std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
        f.seekg(sizeof(shadercpu::BinaryProfileV3) - 10);
        char b = 0; f.get(b);
        f.seekp(sizeof(shadercpu::BinaryProfileV3) - 10);
        f.put(static_cast<char>(b ^ 0xFF));
    }
    shadercpu::BinaryProfileV3 bad{};
    assert(!shadercpu::loadBinaryProfileV3(path, bad, err));
    assert(err.find("CRC32") != std::string::npos);

    std::remove(path.c_str());
    std::cout << "test_shadercpu_v7 (SHCP v3 Full Lab): PASS\n";
    return 0;
}
