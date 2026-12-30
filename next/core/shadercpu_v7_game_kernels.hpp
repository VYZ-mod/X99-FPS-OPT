#ifndef SHADERCPU_V7_GAME_KERNELS_HPP
#define SHADERCPU_V7_GAME_KERNELS_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <thread>
#include <vector>

namespace shadercpu {

constexpr std::size_t kNumGameKernels = 9;

enum class GameKernelId : std::uint8_t {
    MainThread = 0,
    RenderSubmission = 1,
    JobSystem = 2,
    Physics = 3,
    Animation = 4,
    AI = 5,
    AssetStreaming = 6,
    Audio = 7,
    MixedWorkload = 8
};

inline const char* toString(GameKernelId id) {
    switch (id) {
        case GameKernelId::MainThread:       return "MainThread";
        case GameKernelId::RenderSubmission: return "RenderSubmission";
        case GameKernelId::JobSystem:        return "JobSystem";
        case GameKernelId::Physics:          return "Physics";
        case GameKernelId::Animation:        return "Animation";
        case GameKernelId::AI:               return "AI";
        case GameKernelId::AssetStreaming:   return "AssetStreaming";
        case GameKernelId::Audio:            return "Audio";
        case GameKernelId::MixedWorkload:    return "MixedWorkload";
        default:                             return "Unknown";
    }
}

#pragma pack(push, 1)
struct GameKernelReport {
    std::uint8_t kernel_id = 0;
    std::uint8_t reserved = 0;
    std::uint16_t workers_used = 1;
    double throughput_mops = 0.0;
    double p50_us = 0.0;
    double p95_us = 0.0;
    double p99_us = 0.0;
    double jitter_us = 0.0;
};
#pragma pack(pop)

inline void fillPercentiles(std::vector<double>& samples, GameKernelReport& out) {
    if (samples.empty()) return;
    std::sort(samples.begin(), samples.end());
    auto pct = [&](double f) -> double {
        const std::size_t idx = std::min(samples.size() - 1,
            static_cast<std::size_t>(f * static_cast<double>(samples.size() - 1)));
        return samples[idx];
    };
    out.p50_us = pct(0.50);
    out.p95_us = pct(0.95);
    out.p99_us = pct(0.99);
    std::vector<double> absDev;
    absDev.reserve(samples.size());
    for (double v : samples) absDev.push_back(std::fabs(v - out.p50_us));
    std::sort(absDev.begin(), absDev.end());
    out.jitter_us = absDev[absDev.size() / 2];
}

// 1. MainThread: serial latency-sensitive branchy frame logic
inline void kernelMainThread(int work) {
    std::uint64_t state = 0xCAFEBABE12345678ULL;
    float acc = 1.0f;
    for (int i = 0; i < work * 64; ++i) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        if (state & 1ULL) acc = acc * 1.0001f + 0.001f;
        else acc = acc * 0.9999f - 0.0005f;
    }
    volatile float sink = acc + static_cast<float>(state & 0xFF); (void)sink;
}

// 2. RenderSubmission: aligned 64B command packet creation
inline void kernelRenderSubmission(int work) {
    struct alignas(64) CmdPacket { std::uint32_t op, state, tex, vtx; float m[12]; };
    constexpr int kCmds = 256;
    std::vector<CmdPacket> ring(kCmds);
    for (int r = 0; r < work; ++r) {
        for (int i = 0; i < kCmds; ++i) {
            ring[i].op = static_cast<std::uint32_t>(i ^ r);
            ring[i].state = static_cast<std::uint32_t>(i * 3);
            ring[i].tex = static_cast<std::uint32_t>(r & 63);
            ring[i].vtx = static_cast<std::uint32_t>(i * 12);
            ring[i].m[0] = static_cast<float>(i) * 0.01f;
        }
    }
    volatile std::uint32_t sink = ring[kCmds - 1].op; (void)sink;
}

// 3. JobSystem: atomic queue dispatching tiny jobs across workers
inline void kernelJobSystem(int workers, int totalJobs) {
    alignas(64) std::atomic<int> next{0};
    alignas(64) std::atomic<std::uint64_t> checksum{0};
    std::vector<std::thread> pool;
    pool.reserve(static_cast<std::size_t>(workers));
    for (int w = 0; w < workers; ++w) {
        pool.emplace_back([&]() {
            std::uint64_t local = 0;
            for (;;) {
                const int j = next.fetch_add(1, std::memory_order_relaxed);
                if (j >= totalJobs) break;
                std::uint64_t v = static_cast<std::uint64_t>(j) * 2654435761ULL;
                for (int k = 0; k < 24; ++k) v ^= (v << 7) ^ (v >> 5);
                local += v;
            }
            checksum.fetch_add(local, std::memory_order_relaxed);
        });
    }
    for (auto& t : pool) t.join();
    volatile std::uint64_t sink = checksum.load(); (void)sink;
}

// 4. Physics: parallel particle integration & simple pairwise repulsion
inline void kernelPhysics(int workers, int particles) {
    std::vector<float> px(particles, 1.0f), py(particles, 2.0f), vx(particles, 0.1f), vy(particles, -0.1f);
    std::vector<std::thread> pool;
    const int chunk = std::max(1, particles / workers);
    for (int w = 0; w < workers; ++w) {
        const int s = w * chunk;
        const int e = (w + 1 == workers) ? particles : std::min(particles, s + chunk);
        pool.emplace_back([&, s, e]() {
            for (int i = s; i < e; ++i) {
                float fx = 0.0f, fy = -9.81f;
                const float x = px[i], y = py[i];
                for (int j = (i & ~15); j < std::min(particles, (i & ~15) + 16); ++j) {
                    const float dx = x - px[j], dy = y - py[j];
                    const float d2 = dx * dx + dy * dy + 0.01f;
                    const float inv = 1.0f / std::sqrt(d2);
                    fx += dx * inv * 0.001f;
                    fy += dy * inv * 0.001f;
                }
                vx[i] += fx * 0.016f;
                vy[i] += fy * 0.016f;
                px[i] += vx[i] * 0.016f;
                py[i] += vy[i] * 0.016f;
            }
        });
    }
    for (auto& t : pool) t.join();
    volatile float sink = px[particles - 1]; (void)sink;
}

// 5. Animation: 4x4 bone matrix transforms
inline void kernelAnimation(int workers, int bones) {
    std::vector<float> out(static_cast<std::size_t>(bones) * 16, 0.0f);
    std::vector<std::thread> pool;
    const int chunk = std::max(1, bones / workers);
    for (int w = 0; w < workers; ++w) {
        const int s = w * chunk;
        const int e = (w + 1 == workers) ? bones : std::min(bones, s + chunk);
        pool.emplace_back([&, s, e]() {
            for (int b = s; b < e; ++b) {
                float* m = &out[static_cast<std::size_t>(b) * 16];
                const float ang = static_cast<float>(b) * 0.017f;
                const float cs = std::cos(ang), sn = std::sin(ang);
                for (int r = 0; r < 4; ++r) {
                    for (int c = 0; c < 4; ++c) {
                        m[r * 4 + c] = (r == c ? cs : sn) * 0.5f + static_cast<float>(r + c) * 0.01f;
                    }
                }
            }
        });
    }
    for (auto& t : pool) t.join();
    volatile float sink = out[0]; (void)sink;
}

// 6. AI: independent agent steering & decision scoring
inline void kernelAI(int workers, int agents) {
    std::vector<float> scores(static_cast<std::size_t>(agents), 0.0f);
    std::vector<std::thread> pool;
    const int chunk = std::max(1, agents / workers);
    for (int w = 0; w < workers; ++w) {
        const int s = w * chunk;
        const int e = (w + 1 == workers) ? agents : std::min(agents, s + chunk);
        pool.emplace_back([&, s, e]() {
            for (int a = s; a < e; ++a) {
                float sc = 0.0f;
                for (int k = 0; k < 20; ++k) {
                    const float d = std::fabs(std::sin(static_cast<float>(a * 13 + k)));
                    sc += (d > 0.4f) ? d * 1.5f : -d * 0.5f;
                }
                scores[static_cast<std::size_t>(a)] = sc;
            }
        });
    }
    for (auto& t : pool) t.join();
    volatile float sink = scores[agents - 1]; (void)sink;
}

// 7. AssetStreaming: memory-bandwidth-oriented block copy
inline void kernelAssetStreaming(std::size_t bytes) {
    std::vector<std::uint8_t> src(bytes, 0x5A), dst(bytes, 0);
    std::memcpy(dst.data(), src.data(), bytes);
    volatile std::uint8_t sink = dst[bytes - 1]; (void)sink;
}

// 8. Audio: small periodic DSP mix buffer sensitive to jitter/p99
inline void kernelAudio(int frames) {
    std::vector<float> mix(static_cast<std::size_t>(frames), 0.0f);
    for (int i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / 48000.0f;
        mix[static_cast<std::size_t>(i)] =
            0.5f * std::sin(t * 440.0f * 6.28318f) +
            0.25f * std::sin(t * 880.0f * 6.28318f);
    }
    volatile float sink = mix[frames - 1]; (void)sink;
}

inline GameKernelReport runOneGameKernel(GameKernelId id, int maxWorkers, bool quick) {
    GameKernelReport rep{};
    rep.kernel_id = static_cast<std::uint8_t>(id);
    const int reps = quick ? 4 : 10;
    const int w = std::max(1, maxWorkers);
    std::vector<double> timesUs;
    timesUs.reserve(static_cast<std::size_t>(reps));
    double opsPerRun = 1.0;

    switch (id) {
        case GameKernelId::MainThread:
        case GameKernelId::RenderSubmission:
        case GameKernelId::Audio:
            rep.workers_used = 1;
            break;
        case GameKernelId::AssetStreaming:
            rep.workers_used = 1;
            break;
        default:
            rep.workers_used = static_cast<std::uint16_t>(w);
            break;
    }

    for (int r = 0; r < reps; ++r) {
        const auto t0 = std::chrono::steady_clock::now();
        switch (id) {
            case GameKernelId::MainThread:
                kernelMainThread(quick ? 100 : 300);
                opsPerRun = static_cast<double>(quick ? 100 : 300) * 64.0;
                break;
            case GameKernelId::RenderSubmission:
                kernelRenderSubmission(quick ? 12 : 40);
                opsPerRun = static_cast<double>(quick ? 12 : 40) * 256.0;
                break;
            case GameKernelId::JobSystem:
                kernelJobSystem(w, quick ? 2000 : 8000);
                opsPerRun = static_cast<double>(quick ? 2000 : 8000);
                break;
            case GameKernelId::Physics:
                kernelPhysics(w, quick ? 1024 : 4096);
                opsPerRun = static_cast<double>(quick ? 1024 : 4096) * 16.0;
                break;
            case GameKernelId::Animation:
                kernelAnimation(w, quick ? 512 : 2048);
                opsPerRun = static_cast<double>(quick ? 512 : 2048) * 16.0;
                break;
            case GameKernelId::AI:
                kernelAI(w, quick ? 1024 : 4096);
                opsPerRun = static_cast<double>(quick ? 1024 : 4096) * 20.0;
                break;
            case GameKernelId::AssetStreaming:
                kernelAssetStreaming(quick ? (1u * 1024u * 1024u) : (4u * 1024u * 1024u));
                opsPerRun = static_cast<double>(quick ? 1048576 : 4194304);
                break;
            case GameKernelId::Audio:
                kernelAudio(quick ? 512 : 2048);
                opsPerRun = static_cast<double>(quick ? 512 : 2048);
                break;
            case GameKernelId::MixedWorkload: {
                // Concurrent mix: MainThread + Physics + AI + Streaming + Audio
                std::thread tPhys([&]() { kernelPhysics(std::max(1, w / 2), quick ? 512 : 2048); });
                std::thread tAI([&]() { kernelAI(std::max(1, w / 2), quick ? 512 : 2048); });
                std::thread tStream([&]() { kernelAssetStreaming(quick ? (512u * 1024u) : (2u * 1024u * 1024u)); });
                std::thread tAudio([&]() { kernelAudio(quick ? 256 : 1024); });
                kernelMainThread(quick ? 60 : 180);
                tPhys.join(); tAI.join(); tStream.join(); tAudio.join();
                opsPerRun = static_cast<double>(quick ? 4096 : 16384);
                break;
            }
        }
        const auto t1 = std::chrono::steady_clock::now();
        timesUs.push_back(std::max(1.0, std::chrono::duration<double, std::micro>(t1 - t0).count()));
    }
    fillPercentiles(timesUs, rep);
    rep.throughput_mops = opsPerRun / std::max(1.0, rep.p50_us);
    return rep;
}

} // namespace shadercpu

#endif
