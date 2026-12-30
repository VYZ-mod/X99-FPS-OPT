#include "../core/shadercpu_v7_f1_policy.hpp"
#include <cassert>
#include <cstring>
#include <iostream>

int main() {
    shadercpu::BinaryProfileV3 p{};
    shadercpu::initProfileV3(p);
    p.profiles[static_cast<std::size_t>(shadercpu::ProfileId::GamingMixed)].winner_config.worker_count = 14;

    // Trigger ALL lab & execution unit adaptations on a 14-core E5-2680 v4 layout
    p.lab.l1_ns = 1.2;
    p.lab.l2_ns = 5.0;                    // 4.17x > 3.5 -> L1L2-ISO (32 KB hint)
    p.lab.l1_bw_gbps = 72.0;
    p.lab.l2_bw_gbps = 48.0;              // 0.67 < 0.72 -> L1L2-ISO
    p.lab.l3_contention_ratio = 1.40;
    p.lab.l3_bw_gbps = 80.0;
    p.lab.dram_read_bw_gbps = 25.0;
    p.lab.dram_write_bw_gbps = 25.0;      // avg 25 / 80 = 0.31 < 0.45 -> RAM-BW-CAP
    p.lab.false_sharing_penalty = 3.20;   // >= 1.50 -> FS-STRIDE
    p.lab.core_pingpong_ns = 155.0;       // > 120 ns -> PP-CLUSTER
    p.exec_units.int_mops = 8000.0;
    p.exec_units.int_dep_mops = 2000.0;   // 0.25 < 0.40 -> INT-DEP-BOOST
    p.exec_units.fp_scalar_mops = 2000.0;
    p.exec_units.avx2_mops = 9000.0;      // 4.5x -> SIMD-ISO

    // Also mark TIMER_1MS_RESOLUTION as HARMFUL
    p.num_win_experiments = 1;
    std::strcpy(p.win_experiments[0].name, "TIMER_1MS_RESOLUTION");
    p.win_experiments[0].classification = static_cast<std::uint8_t>(shadercpu::ExperimentClass::Harmful);

    auto d = shadercpu::computeF1RuntimeDecision(p, shadercpu::ProfileId::GamingMixed, 14, false, true);
    assert(d.l1l2_cache_isolate);
    assert(d.recommended_working_set_kb == 32);
    assert(d.l3_contention_throttle);
    assert(d.ram_bw_cap);
    assert(d.false_sharing_stride);
    assert(d.pingpong_cluster);
    assert(d.int_dep_boost);
    assert(d.simd_phys_isolate);
    assert(!d.allow_timer_1ms);
    assert(d.max_physical_hints == 10); // min(14-2=12, 14*3/4=10)
    assert(d.core_indices.size() == 14);
    assert(d.core_indices[0] == 0 && d.core_indices[1] == 1); // INT-DEP-BOOST + PP-CLUSTER
    assert(d.core_indices[2] == 2 && d.core_indices[3] == 4); // FS-STRIDE spaces remaining cores
    assert(d.summary.find("L1L2-ISO") != std::string::npos);
    assert(d.summary.find("L3-THROTTLE") != std::string::npos);
    assert(d.summary.find("RAM-BW-CAP") != std::string::npos);
    assert(d.summary.find("FS-STRIDE") != std::string::npos);
    assert(d.summary.find("PP-CLUSTER") != std::string::npos);
    assert(d.summary.find("INT-DEP-BOOST") != std::string::npos);
    assert(d.summary.find("SIMD-ISO") != std::string::npos);
    assert(d.summary.find("T1MS-BLOCKED") != std::string::npos);

    // User forcing all physical cores overrides worker cap while preserving ordering & tags
    auto dAll = shadercpu::computeF1RuntimeDecision(p, shadercpu::ProfileId::GamingMixed, 14, true, true);
    assert(dAll.max_physical_hints == 14);
    assert(dAll.l1l2_cache_isolate);
    assert(dAll.int_dep_boost);

    std::cout << "test_f1_policy: PASS (" << d.summary << ", ws=" << d.recommended_working_set_kb << "KB, cap=" << d.max_physical_hints << "/14)\n";
    return 0;
}
