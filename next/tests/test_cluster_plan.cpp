#include "../core/rb_cluster_plan.hpp"
#include <cassert>
#include <cmath>
#include <iostream>
#include <set>

int main() {
    std::vector<std::vector<double>> m(16, std::vector<double>(16));
    std::vector<int> node(16);
    for (int i=0;i<16;i++) node[i]=(i<8?0:1);
    for (int i=0;i<16;i++) for (int j=0;j<16;j++) if(i!=j) {
        const bool sameNode = node[i]==node[j];
        m[i][j] = sameNode ? 80.0 + std::abs(i-j)*0.01 : 170.0 + std::abs(i-j)*0.01;
    }
    std::vector<rbplan::Thread> t={{11,"render"},{12,"render"},{13,"render"},
                                   {21,"audio"},{22,"audio"},{31,"worker"}};
    auto r=rbplan::optimize(t,m,node);
    assert(r.ok && r.numa_constrained);
    assert(r.core_for_thread.size()==t.size());
    for (const auto& a:r.core_for_thread) for (const auto& b:r.core_for_thread)
        if(a.first!=b.first) assert(a.second!=b.second);
    auto group=[&](unsigned long id){for(const auto&x:t)if(x.id==id)return x.cluster;return std::string();};
    for (const auto& a:r.node_for_thread) for (const auto& b:r.node_for_thread)
        if(a.first!=b.first && group(a.first)==group(b.first)) assert(a.second==b.second);
    /* A1.9-HF1: 12 selected foreground threads => 8 primary in one COD-like node,
       then 4 overflow threads placed among the remaining physical cores. */
    std::vector<rbplan::Thread> hf1;
    for (unsigned long id=1;id<=8;id++) hf1.push_back({id,"foreground-cod-primary"});
    for (unsigned long id=9;id<=12;id++) hf1.push_back({id,"foreground-pairlat-overflow"});
    auto hf1Plan=rbplan::optimize(hf1,m,node);
    assert(hf1Plan.ok && hf1Plan.core_for_thread.size()==12);
    std::set<int> primaryNodes, overflowNodes, usedCores;
    for (unsigned long id=1;id<=8;id++) {
        primaryNodes.insert(hf1Plan.node_for_thread.at(id));
        usedCores.insert(hf1Plan.core_for_thread.at(id));
    }
    for (unsigned long id=9;id<=12;id++) {
        overflowNodes.insert(hf1Plan.node_for_thread.at(id));
        usedCores.insert(hf1Plan.core_for_thread.at(id));
    }
    assert(primaryNodes.size()==1 && overflowNodes.size()==1);
    assert(*primaryNodes.begin()!=*overflowNodes.begin());
    assert(usedCores.size()==12);
    /* Threads beyond the detected physical-core count remain scheduler-managed. */
    std::vector<rbplan::Thread> thirtyTwo;
    for(unsigned long id=1;id<=32;id++) thirtyTwo.push_back({id,"busy"});
    auto thirtyTwoPlan=rbplan::optimize(thirtyTwo,m,node);
    assert(thirtyTwoPlan.ok);
    assert(thirtyTwoPlan.core_for_thread.size()==16);
    assert(thirtyTwoPlan.unplaced_thread_ids.size()==16);
    assert(thirtyTwoPlan.unplaced_thread_ids.front()==17 && thirtyTwoPlan.unplaced_thread_ids.back()==32);
    std::vector<rbplan::Thread> sixtyFour;
    for(unsigned long id=1;id<=64;id++) sixtyFour.push_back({id,"busy"});
    auto sixtyFourPlan=rbplan::optimize(sixtyFour,m,node);
    assert(sixtyFourPlan.ok && sixtyFourPlan.core_for_thread.size()==16);
    assert(sixtyFourPlan.unplaced_thread_ids.size()==48);
    auto duplicateLarge=sixtyFour; duplicateLarge.back()=duplicateLarge.front();
    assert(!rbplan::optimize(duplicateLarge,m,node).ok);
    /* Dynamic E5 v4 capacities: 10 through 22 active physical cores. */
    for (int count : {10,11,12,13,14,15,16,17,18,19,20,21,22}) {
        std::vector<std::vector<double>> matrix((size_t)count,std::vector<double>((size_t)count,0.0));
        std::vector<int> numa((size_t)count);
        for(int i=0;i<count;i++) numa[(size_t)i]=(i<count/2?0:1);
        for(int i=0;i<count;i++) for(int j=0;j<count;j++) if(i!=j)
            matrix[(size_t)i][(size_t)j]=(numa[(size_t)i]==numa[(size_t)j]?80.0:170.0);
        std::vector<rbplan::Thread> selected;
        for(unsigned long id=1;id<=count+2;id++) selected.push_back({id,"game"});
        auto dynamicPlan=rbplan::optimize(selected,matrix,numa);
        assert(dynamicPlan.ok && dynamicPlan.core_for_thread.size()==(size_t)count);
        assert(dynamicPlan.unplaced_thread_ids.size()==2);
    }
    auto bad=m; bad[0][1]=0; assert(!rbplan::optimize(t,bad,node).ok);
    auto shortrow=m; shortrow[15].pop_back(); assert(!rbplan::optimize(t,shortrow,node).ok);
    auto dup=t; dup.push_back(t[0]); assert(!rbplan::optimize(dup,m,node).ok);
    auto badNode=node; badNode[0]=-1; assert(!rbplan::optimize(t,m,badNode).ok);
    auto uneven=node; uneven[7]=1; assert(rbplan::optimize(t,m,uneven).ok);
    std::vector<rbplan::Thread> large;
    for(unsigned long id=1;id<=9;id++) large.push_back({id,"large"});
    auto largePlan=rbplan::optimize(large,m,node);
    assert(largePlan.ok);
    std::set<int> largeNodes;
    for(const auto& x:largePlan.node_for_thread) largeNodes.insert(x.second);
    assert(largeNodes.size()==2); /* 9 cooperative threads cannot fit in one 8-core node. */
    std::cout << "A1.6 variable-core cluster planner: PASS; objective=" << r.objective
              << " swaps=" << r.swaps << "\n";
}
