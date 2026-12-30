#include "../core/shadercpu_engine.hpp"
#include <cassert>
#include <cstdio>
#include <iostream>

int main() {
    using namespace shadercpu;

    // 1. Verify worker candidate generation for E5 v4 10C, 16C, 22C topologies
    HardwareFingerprint hw10{};
    hw10.active_physical_cores = 10;
    hw10.active_logical_threads = 20;
    auto w10 = buildWorkerCandidates(hw10, false);
    assert(!w10.empty());
    assert(w10.front() >= 1 && w10.back() == 20);

    HardwareFingerprint hw22Off{};
    hw22Off.active_physical_cores = 22;
    hw22Off.active_logical_threads = 22;
    auto w22 = buildWorkerCandidates(hw22Off, false);
    assert(!w22.empty());
    assert(w22.back() == 22);

    // 2. Verify tile candidates include L1d (32KB), L2 (256KB), and L3 slice (2560KB)
    auto tiles = buildTileCandidatesKB(hw22Off, false);
    bool has32 = false, has256 = false, has2560 = false;
    for (auto t : tiles) {
        if (t == 32) has32 = true;
        if (t == 256) has256 = true;
        if (t == 2560) has2560 = true;
    }
    assert(has32 && has256 && has2560);

    // 3. End-to-end training & multi-generation persistence test
    const std::string pPath = "test_engine_profile.bin";
    const std::string rPath = "test_engine_report.txt";
    std::remove(pPath.c_str());
    std::remove(rPath.c_str());

    TrainingOptions opts;
    opts.quick_mode = true;
    opts.repetitions = 3;
    auto tr1 = runAdaptiveTraining(pPath, opts);
    assert(tr1.ok);
    assert(tr1.profile.training_generation == 1);
    assert(!tr1.sweep_log.empty());

    std::string err;
    assert(saveBinaryProfile(pPath, tr1.profile, err));
    assert(tr1.profile.crc32_checksum != 0);
    assert(saveTrainingReport(rPath, tr1, err));

    // Generation #2 must load generation #1 and increment generation counter
    auto tr2 = runAdaptiveTraining(pPath, opts);
    assert(tr2.ok);
    assert(tr2.profile.training_generation == 2);
    assert(saveBinaryProfile(pPath, tr2.profile, err));

    std::remove(pPath.c_str());
    std::remove(rPath.c_str());

    std::cout << "ShaderCPU adaptive training engine test: PASS\n";
    return 0;
}
