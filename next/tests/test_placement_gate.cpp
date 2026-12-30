#include "../core/rb_placement_gate.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

static std::vector<std::vector<double>> makeMatrix(double intra, double inter) {
    std::vector<std::vector<double>> m(16,std::vector<double>(16,0.0));
    for(int i=0;i<16;i++) for(int j=0;j<16;j++) if(i!=j)
        m[(size_t)i][(size_t)j]=(i/8==j/8?intra:inter);
    return m;
}
int main() {
    std::vector<unsigned long> tids={11,12,21,22};
    std::vector<std::string> groups={"render","render","audio","audio"};
    auto cost=makeMatrix(80.0,170.0);
    std::vector<std::vector<double>> mad(16,std::vector<double>(16,0.0));
    for(int i=0;i<16;i++) for(int j=0;j<16;j++) if(i!=j) mad[(size_t)i][(size_t)j]=0.5;
    std::vector<int> baseline={0,8,1,9};
    std::vector<int> proposed={0,1,2,3};
    auto good=rbplace::assess(tids,groups,baseline,proposed,cost,mad);
    assert(good.eligible && good.relative_gain>0.5);
    /* Inter-cluster pairs are excluded: only two pairs contribute (170+170 -> 80+80). */
    assert(std::fabs(good.baseline_cost-340.0)<1e-9);
    assert(std::fabs(good.proposed_cost-160.0)<1e-9);
    auto noGain=rbplace::assess(tids,groups,proposed,proposed,cost,mad);
    assert(!noGain.eligible);
    auto duplicate=baseline; duplicate[1]=baseline[0];
    assert(!rbplace::assess(tids,groups,duplicate,proposed,cost,mad).eligible);
    auto noisy=mad; for(auto& row:noisy) for(auto& v:row) v=100.0;
    assert(!rbplace::assess(tids,groups,baseline,proposed,cost,noisy).eligible);
    auto bad=cost; bad[0].pop_back();
    assert(!rbplace::assess(tids,groups,baseline,proposed,bad,mad).eligible);
    auto asymmetric=cost; asymmetric[0][1]=50.0;
    assert(!rbplace::assess(tids,groups,baseline,proposed,asymmetric,mad).eligible);
    std::cout << "A1.7 conservative placement gate: PASS\n";
}
