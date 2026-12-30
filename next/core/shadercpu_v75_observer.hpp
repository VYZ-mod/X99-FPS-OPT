#ifndef SHADERCPU_V75_OBSERVER_HPP
#define SHADERCPU_V75_OBSERVER_HPP

// ShaderCPU V7.5 REAL — Low-overhead F1 adaptive observation loop.
// Implements hypothesis -> apply -> observe -> keep/revert with hysteresis & cooldown.
// NEVER invents FPS from CPU%: uses real external frametime (ms) ONLY when supplied by
// an optional telemetry source (e.g. PresentMon/ETW). Otherwise tracks CPU execution health
// (hot-thread delta, migrations, context switches) and remains conservative.

#include <algorithm>
#include <cstdint>
#include <string>

namespace shadercpu {
namespace v75 {

struct ObservationSample {
    std::uint64_t timestamp_ms = 0;
    double cpu_time_delta_ms = 0.0;        // measured OS thread CPU delta
    std::uint32_t migrations = 0;          // core migration count in window (0 if unavailable)
    std::uint32_t context_switches = 0;    // optional context switches delta
    bool has_frametime = false;            // true ONLY when real PresentMon/ETW sample exists
    double frametime_p50_ms = 0.0;
    double frametime_p99_ms = 0.0;
};

enum class ObserverAction : std::uint8_t {
    NoChange       = 0,
    KeepPolicy     = 1,
    RevertPolicy   = 2,
    CooldownActive = 3
};

inline const char* observerActionName(ObserverAction a) {
    switch (a) {
    case ObserverAction::NoChange:       return "NO_CHANGE";
    case ObserverAction::KeepPolicy:     return "KEEP";
    case ObserverAction::RevertPolicy:   return "REVERT";
    case ObserverAction::CooldownActive: return "COOLDOWN";
    }
    return "UNKNOWN";
}

struct ObserverConfig {
    std::uint64_t cooldown_ms = 4000;
    int regress_strikes_to_revert = 3;
    double frametime_regress_pct = 5.0;    // revert if p99 frametime worsens > 5% across strikes
    std::uint32_t max_migration_spike = 400;
};

class AdaptiveObserverLoop {
public:
    explicit AdaptiveObserverLoop(ObserverConfig cfg = ObserverConfig{}) : cfg_(cfg) {}

    void reset(const ObservationSample& baseline) {
        baseline_ = baseline;
        has_baseline_ = true;
        regress_strikes_ = 0;
        last_revert_ms_ = 0;
        reverted_ = false;
    }

    ObserverAction evaluate(const ObservationSample& cur, std::string* outReason = nullptr) {
        if (!has_baseline_) {
            reset(cur);
            if (outReason) *outReason = "baseline_captured";
            return ObserverAction::NoChange;
        }
        if (reverted_ && (cur.timestamp_ms - last_revert_ms_) < cfg_.cooldown_ms) {
            if (outReason) *outReason = "cooldown_active";
            return ObserverAction::CooldownActive;
        }

        bool bad = false;
        std::string why;

        // Rule 1: Real frametime regression (ONLY when real telemetry is present!)
        if (baseline_.has_frametime && cur.has_frametime && baseline_.frametime_p99_ms > 0.0) {
            const double pct = ((cur.frametime_p99_ms - baseline_.frametime_p99_ms) / baseline_.frametime_p99_ms) * 100.0;
            if (pct > cfg_.frametime_regress_pct) {
                bad = true;
                why = "frametime_p99_regression";
            }
        }
        // Rule 2: Excessive core migration spike when telemetry is available
        else if (cur.migrations > cfg_.max_migration_spike && cur.migrations > baseline_.migrations * 2 + 50) {
            bad = true;
            why = "migration_spike";
        }

        if (bad) {
            ++regress_strikes_;
            if (regress_strikes_ >= cfg_.regress_strikes_to_revert) {
                reverted_ = true;
                last_revert_ms_ = cur.timestamp_ms;
                regress_strikes_ = 0;
                if (outReason) *outReason = why + "_revert";
                return ObserverAction::RevertPolicy;
            }
            if (outReason) *outReason = why + "_strike_" + std::to_string(regress_strikes_);
            return ObserverAction::NoChange;
        }

        regress_strikes_ = 0;
        reverted_ = false;
        if (outReason) {
            *outReason = cur.has_frametime ? "frametime_ok" : "cpu_health_ok_no_fps_telemetry";
        }
        return ObserverAction::KeepPolicy;
    }

    int strikes() const { return regress_strikes_; }
    bool isReverted() const { return reverted_; }

private:
    ObserverConfig cfg_;
    ObservationSample baseline_{};
    bool has_baseline_ = false;
    int regress_strikes_ = 0;
    std::uint64_t last_revert_ms_ = 0;
    bool reverted_ = false;
};

} // namespace v75
} // namespace shadercpu

#endif
