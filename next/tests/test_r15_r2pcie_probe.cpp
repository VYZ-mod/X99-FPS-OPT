#include "shadercpu_r15_r2pcie_probe.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
    using namespace shadercpu::r15;

    // 1. Clear asymmetric dual-ring (14 cores: 0..6 Left Ring ~18.2 us, 7..13 Right Ring ~20.4 us)
    std::vector<CoreGpuDistanceSample> samples;
    for (std::uint32_t c = 0; c < 14; ++c) {
        CoreGpuDistanceSample s{};
        s.physical_core = c;
        s.logical_thread = c * 2;
        s.median_us = (c < 7) ? (18.1 + 0.05 * c) : (20.2 + 0.05 * (c - 7));
        s.iqr_us = 0.2;
        s.samples = 24;
        samples.push_back(s);
    }
    auto r1 = analyzeR2PcieCoreLatencies(samples);
    assert(r1.probe_executed);
    assert(r1.confident);
    assert(r1.left_ring_cluster >= 0);
    for (std::uint32_t c = 0; c < 7; ++c) {
        assert(r1.physical_core_to_cluster[c] == r1.left_ring_cluster);
    }
    for (std::uint32_t c = 7; c < 14; ++c) {
        assert(r1.physical_core_to_cluster[c] != r1.left_ring_cluster);
    }
    std::printf("[PASS] testAsymmetricDualRing (left=C%d c0=%.2fus c1=%.2fus delta=%.2fus sep=%.1f%%)\n",
                r1.left_ring_cluster, r1.cluster0_median_us, r1.cluster1_median_us,
                r1.delta_us, r1.relative_separation * 100.0);

    // 2. Flat/noisy dual-ring (within noise -> must honestly refuse to guess)
    std::vector<CoreGpuDistanceSample> flat;
    for (std::uint32_t c = 0; c < 14; ++c) {
        CoreGpuDistanceSample s{};
        s.physical_core = c;
        s.logical_thread = c * 2;
        s.median_us = 19.0 + ((c % 2 == 0) ? 0.03 : -0.03);
        s.iqr_us = 0.2;
        s.samples = 24;
        flat.push_back(s);
    }
    auto r2 = analyzeR2PcieCoreLatencies(flat);
    assert(r2.probe_executed);
    assert(!r2.confident);
    assert(r2.left_ring_cluster == -1);
    std::printf("[PASS] testNoisyFallback (confident=false, left=-1, delta=%.3fus)\n", r2.delta_us);

    // 3. Verify non-Windows stub returns cleanly
    auto r3 = probeGpuR2PcieLeftRing({0, 1, 2, 3});
    assert(!r3.confident);
    std::printf("[PASS] testPortableProbeStub\n");
    std::printf("ALL SHADERCPU R15 R2PCIE PROBE TESTS PASSED!\n");
    return 0;
}
