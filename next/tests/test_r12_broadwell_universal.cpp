#include "../tools/X99FPSOPT_GpuMsiAffinity.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace shadercpu;

namespace {

void testUniversalTopologyAndDynamicRingClustering() {
    // 1. Verify die classification works across ALL E5 v4 sizes (NOT hardcoded to 14C!)
    assert(r12::classifyDieByCoreCount(0x06, 0x4F, 6)  == r12::BdwEpDieClass::LCC_LowCoreCount);
    assert(r12::classifyDieByCoreCount(0x06, 0x4F, 10) == r12::BdwEpDieClass::LCC_LowCoreCount);
    assert(r12::classifyDieByCoreCount(0x06, 0x4F, 12) == r12::BdwEpDieClass::MCC_MedCoreCount);
    assert(r12::classifyDieByCoreCount(0x06, 0x4F, 14) == r12::BdwEpDieClass::MCC_MedCoreCount);
    assert(r12::classifyDieByCoreCount(0x06, 0x4F, 18) == r12::BdwEpDieClass::HCC_HighCoreCount);
    assert(r12::classifyDieByCoreCount(0x06, 0x4F, 22) == r12::BdwEpDieClass::HCC_HighCoreCount);
    assert(r12::classifyDieByCoreCount(0x06, 0x55, 14) == r12::BdwEpDieClass::UnknownOrNonBdwEp);

    // 2. Dynamic N x N latency clustering on a simulated 18-core HCC dual-ring CPU
    constexpr std::size_t N = 18;
    std::vector<double> mat(N * N, 0.0);
    for (std::size_t i = 0; i < N; ++i) {
        for (std::size_t j = 0; j < N; ++j) {
            if (i == j) continue;
            const bool sameRing = (i < 9 && j < 9) || (i >= 9 && j >= 9);
            mat[i * N + j] = sameRing ? 35.0 : 62.0; // SBox cross-ring hop penalty
        }
    }
    const auto clusters = r12::inferRingClustersFromLatency(mat, N);
    assert(clusters.size() == N);
    for (std::size_t i = 1; i < 9; ++i) assert(clusters[i] == clusters[0]);
    for (std::size_t i = 10; i < N; ++i) assert(clusters[i] == clusters[9]);
    assert(clusters[0] != clusters[9]);

    // 3. Live host probe
    const auto live = r12::probeUniversalX99V4Topology();
    assert(live.physical_cores >= 1);
    assert(live.logical_threads >= live.physical_cores);
    assert(!live.direct_ring_id_from_cpuid); // Honest boundary

    std::printf("[PASS] testUniversalTopology (fam=0x%X mod=0x%X step=%u phys=%u log=%u die=%s)\n",
                live.family, live.model, live.stepping, live.physical_cores, live.logical_threads,
                r12::bdwEpDieClassName(live.die_class));
}

void testAvx2DownclockGateAndPrefetch() {
    auto g1 = r12::evaluateAvx2PromotionGate(22.0, 14.0, 2900.0, 2650.0);
    assert(g1.promote_avx2);
    assert(g1.clock_drop_pct > 8.0 && g1.clock_drop_pct < 9.0);

    auto g2 = r12::evaluateAvx2PromotionGate(20.0, 19.6, 2900.0, 2600.0);
    assert(!g2.promote_avx2); // Held back when gain is too small vs downclock

    alignas(64) float data[32]{};
    r12::prefetchAdaptiveRead(data, r12::PrefetchHintKind::T0);
    r12::prefetchAdaptiveRead(data, r12::PrefetchHintKind::NTA);
    std::printf("[PASS] testAvx2DownclockGateAndPrefetch (eff1=%.2fx drop1=%.1f%%)\n",
                g1.effective_speedup, g1.clock_drop_pct);
}

void testLockFreeSpscRingBuffer() {
    r12::SpscRingBuffer<int, 64> q;
    assert(q.empty());
    for (int i = 0; i < 63; ++i) assert(q.tryPush(i));
    assert(!q.tryPush(999)); // Full
    for (int i = 0; i < 63; ++i) {
        int v = -1;
        assert(q.tryPop(v));
        assert(v == i);
    }
    assert(q.empty());
    std::printf("[PASS] testLockFreeSpscRingBuffer (alignas=128, zero LOCK CMPXCHG)\n");
}

void testUnifiedPolicyAndTimingAndPmonAllowlist() {
    // Fake 22-core HCC E5 v4
    r12::UniversalX99V4Topology hcc{};
    hcc.family = 0x06; hcc.model = 0x4F;
    hcc.physical_cores = 22; hcc.logical_threads = 44; hcc.smt_active = true;
    hcc.is_broadwell_ep = true; hcc.dual_ring_topology = true; hcc.has_ddio_capable = true;
    hcc.die_class = r12::classifyDieByCoreCount(0x06, 0x4F, 22);

    const auto policies = r12::buildUnifiedWorkloadPolicy(hcc);
    assert(policies.size() == 8);
    assert(policies[2].recommended_workers == 22); // JobSystem scales to all 22 physical cores
    assert(policies[4].recommended_workers == 44); // AI scales to all 44 logical threads
    assert(policies[5].prefetch_hint == r12::PrefetchHintKind::NTA); // Streaming minimizes LLC pollution

    r12::TimingSourceController tsc(hcc);
    const auto t0 = tsc.cachedNowUs(8);
    const auto t1 = tsc.cachedNowUs(8);
    assert(t0 == t1); // Cached read avoids excessive global counter polling

    // MSR 0x620 Errata BDF103 guard
    assert(!r12::validateMsrPlan(0x620u, true, 28u, 28u).allowed); // Hang risk!
    const auto ok620 = r12::validateMsrPlan(0x620u, true, 28u, 27u);
    assert(ok620.allowed && ok620.safe_min_ratio == 27u);
    // 0x770 / 0xDB0 / 0x1A4 / 0xC8F refuse writes without Ring 0 stepping validation
    assert(!r12::validateMsrPlan(0x770u, true).allowed);
    assert(r12::validateMsrPlan(0x770u, false).allowed);
    assert(!r12::validateMsrPlan(0xDB0u, true).allowed);
    assert(!r12::validateMsrPlan(0xDEADu, true).allowed);

    const auto pmon = r12::sampleRingPmonTelemetry(hcc);
    assert(!pmon.ring0_driver_present);
    assert(pmon.overhead_ns_per_sample >= 0.0);

    const auto pcieUnverified = r12::buildPcieGpuDomainPlan(hcc, false);
    assert(!pcieUnverified.apply_left_ring_affinity);
    const auto pcieVerified = r12::buildPcieGpuDomainPlan(hcc, true);
    assert(pcieVerified.apply_left_ring_affinity && pcieVerified.msi_policy_reversible);

    std::printf("[PASS] testUnifiedPolicyAndTimingAndPmonAllowlist (policies=%zu overhead=%.1fns)\n",
                policies.size(), pmon.overhead_ns_per_sample);
}

} // namespace


void testGpuMsiAffinityAndPhysicalCoreRingSelector() {
    // Simulated 14C/28T MCC (interleaved SMT pairs: 0,1->core0, 2,3->core1, ...),
    // cluster 0 = cores 0..6, cluster 1 = cores 7..13 (NOT hardcoded inside helper!).
    std::vector<std::uint32_t> logToPhys(28);
    for (std::uint32_t i = 0; i < 28; ++i) logToPhys[i] = i / 2u;
    std::vector<std::uint8_t> physToCluster(14);
    for (std::uint32_t c = 0; c < 14; ++c) physToCluster[c] = (c < 7u) ? 0u : 1u;

    const auto ring0Phys = r12::selectOneThreadPerPhysicalCore(logToPhys, physToCluster, 0);
    assert(ring0Phys.size() == 7u);
    for (std::size_t i = 0; i < ring0Phys.size(); ++i) assert(ring0Phys[i] == i * 2u);

    const std::uint64_t mask = r12::logicalListToAffinityMask64(ring0Phys);
    assert(mask == 0x1555ull); // bits 0,2,4,6,8,10,12

    const std::string applyReg = r12::generateMsiAffinityApplyReg(
        "PCI\\VEN_10DE&DEV_2782&SUBSYS_00000000&REV_A1\\4&123456&0&0018", mask);
    assert(applyReg.find("\"DevicePolicy\"=dword:00000004") != std::string::npos);
    assert(applyReg.find("55,15,00,00,00,00,00,00") != std::string::npos);

    r12::GpuMsiSnapshot snap{};
    snap.pci_instance_key = "PCI\\VEN_10DE&DEV_2782&SUBSYS_00000000&REV_A1\\4&123456&0&0018";
    snap.had_device_policy = false;
    snap.had_assignment_override = false;
    const std::string rbReg = r12::generateMsiAffinityRollbackReg(snap);
    assert(rbReg.find("\"DevicePolicy\"=-") != std::string::npos);
    assert(rbReg.find("\"AssignmentSetOverride\"=-") != std::string::npos);

    std::printf("[PASS] testGpuMsiAffinityAndPhysicalCoreRingSelector (mask=0x%llX rollback=.reg OK)\n",
                static_cast<unsigned long long>(mask));
}

int main() {
    testUniversalTopologyAndDynamicRingClustering();
    testAvx2DownclockGateAndPrefetch();
    testLockFreeSpscRingBuffer();
    testUnifiedPolicyAndTimingAndPmonAllowlist();
    testGpuMsiAffinityAndPhysicalCoreRingSelector();
    std::printf("ALL SHADERCPU R12 UNIVERSAL BROADWELL-EP TESTS PASSED!\n");
    return 0;
}
