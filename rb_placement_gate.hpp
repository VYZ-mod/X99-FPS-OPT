#ifndef RB_PLACEMENT_GATE_HPP
#define RB_PLACEMENT_GATE_HPP
#include "rb_x99_v4.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace rbplace {
struct Assessment {
    bool eligible = false;
    std::string reason;
    double baseline_cost = 0.0;
    double proposed_cost = 0.0;
    double uncertainty_budget = 0.0;
    double relative_gain = 0.0;
};

/* Conservative pre-apply gate. It compares configured ideal-processor hints,
   not observed runtime placement. A pair contributes only when both TIDs are
   in the same user-declared cooperative cluster. */
inline Assessment assess(const std::vector<unsigned long>& tids,
                         const std::vector<std::string>& clusters,
                         const std::vector<int>& baselineCore,
                         const std::vector<int>& proposedCore,
                         const std::vector<std::vector<double>>& cost,
                         const std::vector<std::vector<double>>& mad,
                         double minRelativeGain = 0.05,
                         double madSigma = 2.0) {
    Assessment a;
    const size_t n = tids.size();
    const size_t coreCount = cost.size();
    if (!n || n > coreCount || !rbx99v4::supportedActiveCoreCount((int)coreCount) || clusters.size()!=n || baselineCore.size()!=n || proposedCore.size()!=n ||
        mad.size()!=coreCount || !std::isfinite(minRelativeGain) ||
        minRelativeGain < 0.0 || minRelativeGain >= 1.0 || !std::isfinite(madSigma) || madSigma < 0.0) {
        a.reason="invalid dimensions or thresholds"; return a;
    }
    std::set<unsigned long> uniqueTid;
    std::set<int> baselineUsed, proposedUsed;
    for (size_t i=0;i<n;i++) {
        if (!tids[i] || clusters[i].empty() || !uniqueTid.insert(tids[i]).second ||
            baselineCore[i]<0 || baselineCore[i]>=(int)coreCount || proposedCore[i]<0 || proposedCore[i]>=(int)coreCount) {
            a.reason="invalid TID, cluster, or core mapping"; return a;
        }
        if (!baselineUsed.insert(baselineCore[i]).second) {
            a.reason="current ideal hints share a physical core; baseline is not comparable"; return a;
        }
        if (!proposedUsed.insert(proposedCore[i]).second) {
            a.reason="proposed placement shares a physical core"; return a;
        }
    }
    for (size_t i=0;i<coreCount;i++) {
        if (cost[i].size()!=coreCount || mad[i].size()!=coreCount) {
            a.reason="cost/MAD matrix dimensions do not match"; return a;
        }
        for (size_t j=0;j<coreCount;j++) {
            if (!std::isfinite(cost[i][j]) ||
                !std::isfinite(mad[i][j]) || mad[i][j]<0.0 ||
                (i==j && (cost[i][j]!=0.0 || mad[i][j]!=0.0)) ||
                (i!=j && (cost[i][j]<=0.0 ||
                    std::fabs(cost[i][j]-cost[j][i]) >
                        0.02*std::max(cost[i][j],cost[j][i]) ||
                    std::fabs(mad[i][j]-mad[j][i]) >
                        0.02*std::max(1.0,std::max(mad[i][j],mad[j][i]))))) {
                a.reason="invalid or asymmetric cost/MAD matrix"; return a;
            }
        }
    }
    for (size_t i=0;i<n;i++) for (size_t j=i+1;j<n;j++) {
        if (clusters[i]!=clusters[j]) continue;
        const int b0=baselineCore[i], b1=baselineCore[j];
        const int p0=proposedCore[i], p1=proposedCore[j];
        a.baseline_cost += cost[(size_t)b0][(size_t)b1];
        a.proposed_cost += cost[(size_t)p0][(size_t)p1];
        a.uncertainty_budget += mad[(size_t)b0][(size_t)b1] + mad[(size_t)p0][(size_t)p1];
    }
    if (a.baseline_cost <= 0.0) {
        a.reason="no measured intra-cluster pair exists; no evidence to apply"; return a;
    }
    a.relative_gain=(a.baseline_cost-a.proposed_cost)/a.baseline_cost;
    const double required=std::max(minRelativeGain*a.baseline_cost, madSigma*a.uncertainty_budget);
    if ((a.baseline_cost-a.proposed_cost) <= required) {
        a.reason="measured improvement does not exceed the conservative gain/MAD threshold"; return a;
    }
    a.eligible=true;
    a.reason="proposed hint mapping clears the conservative measured-cost gate";
    return a;
}
}
#endif
