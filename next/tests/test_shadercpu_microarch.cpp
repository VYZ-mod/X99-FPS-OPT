#include "../core/shadercpu_microarch.hpp"
#include <cassert>
#include <iostream>
int main() {
    auto lat = shadercpu::measureCacheHierarchy(true);
    assert(lat.l1_ns > 0.0 && lat.l2_ns > 0.0 && lat.l3_ns > 0.0 && lat.dram_ns > 0.0);
    assert(lat.tlb_ratio > 0.0);

    std::int32_t order[32]{};
    auto ranking = shadercpu::rankPhysicalCores(14, order, true);
    assert(ranking.size() == 14);
    assert(order[0] >= 0 && order[0] < 14);
    std::cout << "ShaderCPU microarch probe & 14C boost ranking test: PASS"
              << " (L1=" << lat.l1_ns << "ns L2=" << lat.l2_ns
              << "ns L3=" << lat.l3_ns << "ns DRAM=" << lat.dram_ns
              << "ns TLB=" << lat.tlb_ratio << "x)\n";
    return 0;
}
