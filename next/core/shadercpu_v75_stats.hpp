#ifndef SHADERCPU_V75_STATS_HPP
#define SHADERCPU_V75_STATS_HPP

// ShaderCPU V7.5 REAL — Statistical Analysis & Conservative Promotion Gate.
// Fixes v7.4 issues:
//   - Reports uncertainty interval (MAD-based half-width %) instead of fake "confidence probability".
//   - Separates median, p50, p95, p99, p99.9, IQR, MAD, and CV%.
//   - Enforces conservative A/B promotion: requires non-overlapping improvement above noise floor
//     AND independent hold-out validation gain.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace shadercpu {
namespace v75 {

#pragma pack(push, 1)
struct SampleStats {
    std::uint32_t count = 0;
    double mean = 0.0;
    double stddev = 0.0;
    double median = 0.0;
    double mad = 0.0;                    // Median Absolute Deviation
    double iqr = 0.0;                    // p75 - p25
    double p50 = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
    double p99_9 = 0.0;
    double cv_pct = 0.0;                 // 100 * stddev / mean (spread, NOT probability)
    double uncertainty_hw_pct = 100.0;   // half-width % = 100 * (1.4826 * MAD * 1.96 / sqrt(n)) / median
};
#pragma pack(pop)

inline double percentileSorted(const std::vector<double>& sorted, double p) {
    if (sorted.empty()) return 0.0;
    if (sorted.size() == 1) return sorted[0];
    const double clamped = std::max(0.0, std::min(1.0, p));
    const double pos = clamped * static_cast<double>(sorted.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
    const std::size_t hi = std::min(sorted.size() - 1, lo + 1);
    const double frac = pos - static_cast<double>(lo);
    return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
}

inline SampleStats computeSampleStats(const std::vector<double>& values) {
    SampleStats s{};
    if (values.empty()) return s;
    s.count = static_cast<std::uint32_t>(values.size());

    std::vector<double> sorted = values;
    std::sort(sorted.begin(), sorted.end());

    double sum = 0.0;
    for (double v : sorted) sum += v;
    s.mean = sum / static_cast<double>(sorted.size());

    double var = 0.0;
    for (double v : sorted) {
        const double d = v - s.mean;
        var += d * d;
    }
    s.stddev = (sorted.size() > 1) ? std::sqrt(var / static_cast<double>(sorted.size() - 1)) : 0.0;

    s.p50 = percentileSorted(sorted, 0.50);
    s.median = s.p50;
    s.p95 = percentileSorted(sorted, 0.95);
    s.p99 = percentileSorted(sorted, 0.99);
    s.p99_9 = percentileSorted(sorted, 0.999);
    s.iqr = percentileSorted(sorted, 0.75) - percentileSorted(sorted, 0.25);

    std::vector<double> absDev;
    absDev.reserve(sorted.size());
    for (double v : sorted) absDev.push_back(std::fabs(v - s.median));
    std::sort(absDev.begin(), absDev.end());
    s.mad = percentileSorted(absDev, 0.50);

    if (std::fabs(s.mean) > 1e-12) {
        s.cv_pct = (s.stddev / std::fabs(s.mean)) * 100.0;
    }

    if (std::fabs(s.median) > 1e-12 && sorted.size() >= 2) {
        // Robust Gaussian-scaled MAD standard error * 1.96 (approximate 95% half-width around median)
        const double sigmaRobust = 1.4826 * s.mad;
        const double hw = 1.96 * sigmaRobust / std::sqrt(static_cast<double>(sorted.size()));
        s.uncertainty_hw_pct = std::min(100.0, (hw / std::fabs(s.median)) * 100.0);
    } else if (sorted.size() == 1) {
        s.uncertainty_hw_pct = 100.0;
    } else {
        s.uncertainty_hw_pct = 0.0;
    }
    return s;
}

enum class PromotionVerdict : std::uint8_t {
    Hold    = 0,  // Not enough evidence / inside noise band
    Promote = 1,  // Reproducible improvement outside uncertainty band
    Reject  = 2   // Regression detected
};

inline const char* promotionVerdictName(PromotionVerdict v) {
    switch (v) {
    case PromotionVerdict::Hold:    return "HOLD";
    case PromotionVerdict::Promote: return "PROMOTE";
    case PromotionVerdict::Reject:  return "REJECT";
    }
    return "UNKNOWN";
}

struct ABComparisonResult {
    PromotionVerdict verdict = PromotionVerdict::Hold;
    double delta_pct = 0.0;             // positive = candidate improved
    double combined_hw_pct = 0.0;       // uncertainty margin
    double tail_regression_pct = 0.0;   // positive = p99 got worse
    bool passes_independent = false;
};

// Lower-is-better comparison (e.g. latency / execution time in us or ms).
inline ABComparisonResult evaluateLowerIsBetterAB(const SampleStats& baseline,
                                                  const SampleStats& candidate,
                                                  double minGainPct,
                                                  double maxTailRegressPct,
                                                  bool independentValidationPassed) {
    ABComparisonResult r{};
    r.passes_independent = independentValidationPassed;
    if (baseline.count < 3 || candidate.count < 3 || baseline.median <= 1e-12) {
        r.verdict = PromotionVerdict::Hold;
        return r;
    }

    r.delta_pct = ((baseline.median - candidate.median) / baseline.median) * 100.0;
    r.combined_hw_pct = std::sqrt(baseline.uncertainty_hw_pct * baseline.uncertainty_hw_pct +
                                  candidate.uncertainty_hw_pct * candidate.uncertainty_hw_pct);
    if (baseline.p99 > 1e-12) {
        r.tail_regression_pct = ((candidate.p99 - baseline.p99) / baseline.p99) * 100.0;
    }

    if (r.delta_pct < -std::max(minGainPct, r.combined_hw_pct)) {
        r.verdict = PromotionVerdict::Reject;
        return r;
    }
    if (r.tail_regression_pct > maxTailRegressPct) {
        r.verdict = PromotionVerdict::Reject;
        return r;
    }
    if (r.delta_pct >= minGainPct && r.delta_pct > r.combined_hw_pct && independentValidationPassed) {
        r.verdict = PromotionVerdict::Promote;
        return r;
    }
    r.verdict = PromotionVerdict::Hold;
    return r;
}

} // namespace v75
} // namespace shadercpu

#endif
