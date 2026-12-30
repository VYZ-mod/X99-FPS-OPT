#ifndef SHADERCPU_V75_POOL_HPP
#define SHADERCPU_V75_POOL_HPP

// ShaderCPU V7.5 REAL — Persistent 64-byte aligned worker pool.
// Fixes v7.4 bug where game kernels spawned and destroyed std::thread on every rep.
// Supports scheduling strategies inspired by HLSL FX "techniques":
//   - Serial          (0 worker threads, caller executes)
//   - Static          (contiguous chunk per worker)
//   - WorkStealing    (dynamic atomic chunk stealing across all workers)
//   - ClusterLocal    (per-cluster queues with local-first steal, fallback cross-cluster)
// Tracks dispatch/join overhead separately from pure kernel execution time.

#include "shadercpu_arch_style.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace shadercpu {
namespace v75 {

enum class SchedStrategy : std::uint8_t {
    Serial       = 0,
    Static       = 1,
    WorkStealing = 2,
    ClusterLocal = 3
};

inline const char* schedStrategyName(SchedStrategy s) {
    switch (s) {
    case SchedStrategy::Serial:       return "SERIAL";
    case SchedStrategy::Static:       return "STATIC";
    case SchedStrategy::WorkStealing: return "WORK_STEAL";
    case SchedStrategy::ClusterLocal: return "CLUSTER_LOCAL";
    }
    return "UNKNOWN";
}

struct PoolRunMetrics {
    double total_us = 0.0;        // wall time including dispatch + completion wait
    double dispatch_us = 0.0;     // setup + notify overhead
    double kernel_max_us = 0.0;   // slowest worker pure compute time
    double overhead_us = 0.0;     // total_us - kernel_max_us (approx scheduling/sync overhead)
    std::size_t workers_used = 1;
    std::size_t tasks_executed = 0;
};

class PersistentWorkerPool {
public:
    explicit PersistentWorkerPool(std::size_t numWorkers = 0) {
        if (numWorkers == 0) {
            numWorkers = std::max<std::size_t>(1, std::thread::hardware_concurrency());
        }
        start(numWorkers);
    }

    ~PersistentWorkerPool() { stop(); }

    PersistentWorkerPool(const PersistentWorkerPool&) = delete;
    PersistentWorkerPool& operator=(const PersistentWorkerPool&) = delete;

    std::size_t workerCount() const { return workers_.size(); }

    // Execute taskIdx in [0, numTasks) using the chosen strategy and activeWorkers cap.
    // fn(workerId, taskIdx)
    PoolRunMetrics parallelFor(std::size_t numTasks,
                               std::size_t activeWorkers,
                               std::size_t batchSize,
                               SchedStrategy strategy,
                               const std::function<void(std::size_t, std::size_t)>& fn) {
        PoolRunMetrics m{};
        if (numTasks == 0) return m;

        const std::size_t maxW = std::min<std::size_t>(
            std::max<std::size_t>(1, activeWorkers),
            std::max<std::size_t>(1, workers_.size()));
        const std::size_t grain = std::max<std::size_t>(1, batchSize);

        if (strategy == SchedStrategy::Serial || maxW == 1 || numTasks <= grain) {
            const auto t0 = std::chrono::steady_clock::now();
            for (std::size_t i = 0; i < numTasks; ++i) fn(0, i);
            const auto t1 = std::chrono::steady_clock::now();
            const double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
            m.total_us = us;
            m.kernel_max_us = us;
            m.overhead_us = 0.0;
            m.workers_used = 1;
            m.tasks_executed = numTasks;
            return m;
        }

        const auto tStart = std::chrono::steady_clock::now();
        {
            std::lock_guard<std::mutex> lk(mtx_);
            job_.fn = &fn;
            job_.numTasks = numTasks;
            job_.grain = grain;
            job_.activeWorkers = maxW;
            job_.strategy = strategy;
            job_.nextTask.store(0, std::memory_order_relaxed);
            for (std::size_t ci = 0; ci < 4; ++ci) {
                clusterCursors_[ci].next.store(0, std::memory_order_relaxed);
                clusterCursors_[ci].end.store(0, std::memory_order_relaxed);
            }
            if (strategy == SchedStrategy::ClusterLocal) {
                const std::size_t numClusters = std::min<std::size_t>(2, std::max<std::size_t>(1, maxW / 2));
                const std::size_t perCluster = (numTasks + numClusters - 1) / numClusters;
                for (std::size_t ci = 0; ci < numClusters; ++ci) {
                    const std::size_t b = ci * perCluster;
                    const std::size_t e = std::min(numTasks, b + perCluster);
                    clusterCursors_[ci].next.store(b, std::memory_order_relaxed);
                    clusterCursors_[ci].end.store(e, std::memory_order_relaxed);
                }
                job_.numClusters = numClusters;
            } else {
                job_.numClusters = 1;
            }
            for (std::size_t w = 0; w < maxW; ++w) {
                workerMaxUs_[w].us.store(0.0, std::memory_order_relaxed);
                workerDone_[w].done.store(0, std::memory_order_relaxed);
            }
            remaining_.store(static_cast<std::int64_t>(workers_.size()), std::memory_order_release);
            ++generation_;
        }
        const auto tDispatched = std::chrono::steady_clock::now();
        cvWork_.notify_all();

        // Caller waits for all active workers to complete this generation (immune to winpthread lost wakeups)
        {
            std::unique_lock<std::mutex> lk(mtx_);
            while (remaining_.load(std::memory_order_acquire) > 0) {
                cvDone_.wait_for(lk, std::chrono::milliseconds(1), [&]() {
                    return remaining_.load(std::memory_order_acquire) == 0;
                });
            }
        }
        const auto tEnd = std::chrono::steady_clock::now();

        double maxWorker = 0.0;
        for (std::size_t w = 0; w < maxW; ++w) {
            maxWorker = std::max(maxWorker, workerMaxUs_[w].us.load(std::memory_order_relaxed));
        }

        m.total_us = std::chrono::duration<double, std::micro>(tEnd - tStart).count();
        m.dispatch_us = std::chrono::duration<double, std::micro>(tDispatched - tStart).count();
        m.kernel_max_us = maxWorker;
        m.overhead_us = std::max(0.0, m.total_us - m.kernel_max_us);
        m.workers_used = maxW;
        m.tasks_executed = numTasks;
        return m;
    }

private:
    struct alignas(64) PaddedDouble {
        std::atomic<double> us{0.0};
    };
    struct alignas(64) PaddedFlag {
        std::atomic<int> done{0};
    };
    struct alignas(64) ClusterCursor {
        // BPG pp. 43-44: separate write-hot fetch_add counter from read-only bound
        // so peer cluster reads never share a coherency line with concurrent writes.
        alignas(64) std::atomic<std::size_t> next{0};
        alignas(64) std::atomic<std::size_t> end{0};
    };
    struct JobState {
        const std::function<void(std::size_t, std::size_t)>* fn = nullptr;
        std::size_t numTasks = 0;
        std::size_t grain = 1;
        std::size_t activeWorkers = 1;
        std::size_t numClusters = 1;
        SchedStrategy strategy = SchedStrategy::Static;
        alignas(64) std::atomic<std::size_t> nextTask{0};
    };

    void start(std::size_t n) {
        workers_.reserve(n);
        workerMaxUs_.reset(new PaddedDouble[n]);
        workerDone_.reset(new PaddedFlag[n]);
        clusterCursors_.reset(new ClusterCursor[4]);
        for (std::size_t id = 0; id < n; ++id) {
            workers_.emplace_back([this, id]() { workerLoop(id); });
        }
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            stopping_ = true;
            ++generation_;
        }
        cvWork_.notify_all();
        for (auto& t : workers_) {
            if (t.joinable()) t.join();
        }
        workers_.clear();
    }

    void workerLoop(std::size_t id) {
        std::uint64_t seenGen = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> lk(mtx_);
                while (!stopping_ && generation_ == seenGen) {
                    cvWork_.wait_for(lk, std::chrono::milliseconds(1), [&]() {
                        return stopping_ || generation_ != seenGen;
                    });
                }
                if (stopping_) return;
                seenGen = generation_;
            }

            if (id < job_.activeWorkers && job_.fn != nullptr) {
                const auto t0 = std::chrono::steady_clock::now();
                const auto& fn = *job_.fn;
                const std::size_t N = job_.numTasks;
                const std::size_t W = job_.activeWorkers;
                const std::size_t G = job_.grain;

                if (job_.strategy == SchedStrategy::Static) {
                    const std::size_t chunk = (N + W - 1) / W;
                    const std::size_t b = id * chunk;
                    const std::size_t e = std::min(N, b + chunk);
                    for (std::size_t i = b; i < e; ++i) fn(id, i);
                } else if (job_.strategy == SchedStrategy::WorkStealing) {
                    for (;;) {
                        const std::size_t b = job_.nextTask.fetch_add(G, std::memory_order_relaxed);
                        if (b >= N) break;
                        const std::size_t e = std::min(N, b + G);
                        for (std::size_t i = b; i < e; ++i) fn(id, i);
                    }
                } else if (job_.strategy == SchedStrategy::ClusterLocal) {
                    const std::size_t nc = job_.numClusters;
                    const std::size_t home = (nc > 1) ? (id * nc) / W : 0;
                    // Drain home cluster first, then steal from peer clusters
                    for (std::size_t off = 0; off < nc; ++off) {
                        const std::size_t ci = shadercpu::arch::wrapIndex(home + off, nc);
                        const std::size_t cEnd = clusterCursors_[ci].end.load(std::memory_order_relaxed);
                        for (;;) {
                            const std::size_t b = clusterCursors_[ci].next.fetch_add(G, std::memory_order_relaxed);
                            if (b >= cEnd) break;
                            const std::size_t e = std::min(cEnd, b + G);
                            for (std::size_t i = b; i < e; ++i) fn(id, i);
                        }
                    }
                }

                const auto t1 = std::chrono::steady_clock::now();
                workerMaxUs_[id].us.store(
                    std::chrono::duration<double, std::micro>(t1 - t0).count(),
                    std::memory_order_relaxed);
                workerDone_[id].done.store(1, std::memory_order_relaxed);
            }
            // EVERY worker participates in the generation barrier so job_ is never
            // overwritten while a slow worker is still waking up from an earlier generation.
            {
                std::lock_guard<std::mutex> lk(mtx_);
                if (remaining_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    cvDone_.notify_all();
                }
            }
        }
    }

    std::mutex mtx_;
    std::condition_variable cvWork_;
    std::condition_variable cvDone_;
    std::uint64_t generation_ = 0;
    bool stopping_ = false;
    alignas(64) std::atomic<std::int64_t> remaining_{0};
    JobState job_;
    std::unique_ptr<ClusterCursor[]> clusterCursors_;
    std::unique_ptr<PaddedDouble[]> workerMaxUs_;
    std::unique_ptr<PaddedFlag[]> workerDone_;
    std::vector<std::thread> workers_;
};

} // namespace v75
} // namespace shadercpu

#endif
