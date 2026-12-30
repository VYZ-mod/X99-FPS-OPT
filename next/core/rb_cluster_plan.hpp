#ifndef RB_CLUSTER_PLAN_HPP
#define RB_CLUSTER_PLAN_HPP
#include "rb_x99_v4.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <iterator>
#include <numeric>
#include <set>
#include <string>
#include <vector>

namespace rbplan {
struct Thread { unsigned long id; std::string cluster; };
struct Result {
    bool ok = false;
    std::string error;
    double objective = 0;
    std::map<unsigned long, int> core_for_thread;
    std::map<unsigned long, int> node_for_thread;
    std::vector<int> cluster_for_core;
    /* TIDs beyond the detected physical-core capacity remain scheduler-managed. */
    std::vector<unsigned long> unplaced_thread_ids;
    unsigned swaps = 0;
    bool numa_constrained = false;
};

inline bool bestSubset(const std::vector<int>& pool, int k,
                       const std::vector<std::vector<double>>& cost,
                       std::vector<int>& bestSet, double& bestCost)
{
    std::vector<int> cur;
    bestSet.clear();
    bestCost = INFINITY;
    if ((int)pool.size() < k) return false;
    auto visit = [&](auto&& self, int pos) -> void {
        if ((int)cur.size() == k) {
            double sum = 0.0;
            for (int a = 0; a < k; ++a)
                for (int b = a + 1; b < k; ++b)
                    sum += cost[cur[a]][cur[b]];
            if (sum < bestCost - 1e-9 ||
                (std::fabs(sum - bestCost) <= 1e-9 &&
                 (bestSet.empty() || cur < bestSet))) {
                bestCost = sum;
                bestSet = cur;
            }
            return;
        }
        const int need = k - (int)cur.size();
        for (int q = pos; q <= (int)pool.size() - need; ++q) {
            cur.push_back(pool[q]);
            self(self, q + 1);
            cur.pop_back();
        }
    };
    visit(visit, 0);
    return (int)bestSet.size() == k;
}

inline Result optimize(const std::vector<Thread>& threads,
                       const std::vector<std::vector<double>>& cost,
                       const std::vector<int>& numaNode = {})
{
    Result r;
    const int n = (int)cost.size();
    if (!rbx99v4::supportedActiveCoreCount(n) || threads.empty()) {
        r.error = "expected 10-22 active physical cores and at least one selected thread";
        return r;
    }
    /* Validate every selected TID before splitting placement from detection. */
    std::set<unsigned long> allIds;
    for (const auto& t : threads) {
        if (!t.id || t.cluster.empty() || !allIds.insert(t.id).second) {
            r.error = "invalid or duplicate thread id/cluster";
            return r;
        }
    }
    if (threads.size() > (size_t)n) {
        /* The first n are already ordered by measured CPU activity by the caller.
           They are the only TIDs eligible for distinct physical-core hints.
           All remaining hot TIDs are explicitly reported, never silently dropped. */
        std::vector<Thread> placeable(threads.begin(), threads.begin() + n);
        r = optimize(placeable, cost, numaNode);
        if (!r.ok) return r;
        for (size_t i = (size_t)n; i < threads.size(); ++i)
            r.unplaced_thread_ids.push_back(threads[i].id);
        return r;
    }
    for (int i = 0; i < n; ++i) {
        if ((int)cost[i].size() != n) {
            r.error = "matrix is not square";
            return r;
        }
    }
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            if (i == j) {
                if (cost[i][j] != 0.0) {
                    r.error = "diagonal must be zero";
                    return r;
                }
            } else if (!std::isfinite(cost[i][j]) || cost[i][j] <= 0.0 ||
                       !std::isfinite(cost[j][i]) || cost[j][i] <= 0.0 ||
                       std::fabs(cost[i][j] - cost[j][i]) >
                           0.02 * std::max(cost[i][j], cost[j][i])) {
                r.error = "matrix must be positive, finite and symmetric within 2%";
                return r;
            }
        }
    }

    if (!numaNode.empty() && (int)numaNode.size() != n) {
        r.error = "NUMA map must contain one entry per physical core";
        return r;
    }
    std::map<int, std::vector<int>> coresByNode;
    if (!numaNode.empty()) {
        for (int i = 0; i < n; ++i) {
            if (numaNode[i] < 0) {
                r.error = "invalid NUMA node id";
                return r;
            }
            coresByNode[numaNode[i]].push_back(i);
        }
        if (coresByNode.size() > 2) {
            r.error = "target supports one UMA node or two COD-like NUMA nodes";
            return r;
        }
    }

    std::set<unsigned long> ids;
    std::map<std::string, std::vector<unsigned long>> groups;
    for (const auto& t : threads) {
        if (!t.id || t.cluster.empty() || !ids.insert(t.id).second) {
            r.error = "invalid or duplicate thread id/cluster";
            return r;
        }
        groups[t.cluster].push_back(t.id);
    }
    for (auto& g : groups) std::sort(g.second.begin(), g.second.end());
    std::vector<std::pair<std::string, std::vector<unsigned long>>> order(groups.begin(), groups.end());
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
        if (a.second.size() != b.second.size()) return a.second.size() > b.second.size();
        return a.first < b.first;
    });

    r.cluster_for_core.assign(n, -1);
    std::vector<int> available(n);
    std::iota(available.begin(), available.end(), 0);

    for (size_t ci = 0; ci < order.size(); ++ci) {
        const int k = (int)order[ci].second.size();
        std::vector<int> bestSet;
        double bestCost = INFINITY;
        bool foundNodeLocal = false;
        size_t bestRemaining = 0;

        /* If a user-declared communicating cluster fits inside one NUMA node,
           keep it local. This is an OS-visible locality hint, not a Ring-ID claim. */
        if (!numaNode.empty() && coresByNode.size() == 2) {
            for (const auto& node : coresByNode) {
                std::vector<int> pool;
                for (int c : available)
                    if (numaNode[c] == node.first) pool.push_back(c);
                std::vector<int> candidate;
                double candidateCost = INFINITY;
                if (!bestSubset(pool, k, cost, candidate, candidateCost)) continue;
                const size_t remaining = pool.size() - (size_t)k;
                if (!foundNodeLocal || candidateCost < bestCost - 1e-9 ||
                    (std::fabs(candidateCost - bestCost) <= 1e-9 && remaining > bestRemaining) ||
                    (std::fabs(candidateCost - bestCost) <= 1e-9 && remaining == bestRemaining && candidate < bestSet)) {
                    foundNodeLocal = true;
                    bestCost = candidateCost;
                    bestSet = candidate;
                    bestRemaining = remaining;
                }
            }
        }
        if (!foundNodeLocal && !bestSubset(available, k, cost, bestSet, bestCost)) {
            r.error = "could not select a disjoint core subset";
            return r;
        }
        for (int c : bestSet) r.cluster_for_core[c] = (int)ci;
        std::set<int> chosen(bestSet.begin(), bestSet.end());
        available.erase(std::remove_if(available.begin(), available.end(),
                         [&](int c) { return chosen.count(c) != 0; }), available.end());
    }

    auto objective = [&]() {
        double sum = 0.0;
        for (int i = 0; i < n; ++i)
            if (r.cluster_for_core[i] >= 0)
                for (int j = i + 1; j < n; ++j)
                    if (r.cluster_for_core[j] == r.cluster_for_core[i])
                        sum += cost[i][j];
        return sum;
    };

    /* Deterministic best-improvement swaps. With NUMA constraints, swaps stay
       within a node so they cannot split a node-local cluster. */
    for (unsigned pass = 0; pass < 256; ++pass) {
        const double base = objective();
        double best = base - 1e-9;
        int bi = -1, bj = -1;
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                if (r.cluster_for_core[i] == r.cluster_for_core[j]) continue;
                if (!numaNode.empty() && numaNode[i] != numaNode[j]) continue;
                std::swap(r.cluster_for_core[i], r.cluster_for_core[j]);
                const double v = objective();
                std::swap(r.cluster_for_core[i], r.cluster_for_core[j]);
                if (v < best - 1e-9) { best = v; bi = i; bj = j; }
            }
        }
        if (bi < 0) break;
        std::swap(r.cluster_for_core[bi], r.cluster_for_core[bj]);
        ++r.swaps;
    }

    r.objective = objective();
    r.numa_constrained = !numaNode.empty() && coresByNode.size() == 2;
    for (size_t ci = 0; ci < order.size(); ++ci) {
        std::vector<int> selected;
        for (int c = 0; c < n; ++c)
            if (r.cluster_for_core[c] == (int)ci) selected.push_back(c);
        std::sort(selected.begin(), selected.end());
        if (selected.size() != order[ci].second.size()) {
            r.error = "internal cluster cardinality mismatch";
            return r;
        }
        for (size_t k = 0; k < selected.size(); ++k) {
            const unsigned long tid = order[ci].second[k];
            r.core_for_thread[tid] = selected[k];
            if (!numaNode.empty()) r.node_for_thread[tid] = numaNode[selected[k]];
        }
    }
    r.ok = true;
    return r;
}
}
#endif
