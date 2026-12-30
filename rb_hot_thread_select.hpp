#ifndef RB_HOT_THREAD_SELECT_HPP
#define RB_HOT_THREAD_SELECT_HPP
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <vector>
namespace rbhot {
struct Sample { std::uint32_t tid=0; std::uint64_t cpu100ns_delta=0; };
/* Select every materially active thread relative to the busiest thread.
   12.5% is the midpoint of the documented 10-15% operating band.
   No thread-count cap is imposed: games may create more runnable worker TIDs
   than logical processors. Physical placement capacity is handled separately. */
constexpr std::uint64_t kRelativeThresholdDenominator = 8;
inline bool select_dynamic(const std::vector<Sample>& input,
                           std::vector<Sample>& output) {
    output.clear();
    if (input.empty()) return false;
    std::set<std::uint32_t> ids;
    std::uint64_t peak = 0;
    for (const auto& s : input) {
        if (!s.tid || !ids.insert(s.tid).second) return false;
        peak = std::max(peak, s.cpu100ns_delta);
    }
    if (!peak) return false;
    /* Integer arithmetic avoids floating-point boundary drift. */
    for (const auto& s : input) {
        const std::uint64_t threshold =
            (peak / kRelativeThresholdDenominator) +
            ((peak % kRelativeThresholdDenominator) ? 1u : 0u);
        if (s.cpu100ns_delta >= threshold) output.push_back(s);
    }
    std::sort(output.begin(), output.end(), [](const Sample& a, const Sample& b) {
        if (a.cpu100ns_delta != b.cpu100ns_delta)
            return a.cpu100ns_delta > b.cpu100ns_delta;
        return a.tid < b.tid;
    });
    return !output.empty();
}
}
#endif
