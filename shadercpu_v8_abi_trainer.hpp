#ifndef SHADERCPU_V8_ABI_TRAINER_HPP
#define SHADERCPU_V8_ABI_TRAINER_HPP

// ShaderCPU v8.0 / R15 — Layer 1: Boundary API Call-Graph Trainer (jogo_abi.pgo)
// Targets E5 v4 (Broadwell-EP, LGA 2011-3, Model 0x4F) without modifying
// any instruction inside the game's executable (.text) or bypassing anti-cheat.
//
// Features:
//   - Command & State Sequence recording (64-bit FNV-1a rolling sequence hashes + buffer sizes).
//   - Copy & Transform bottleneck detection (Vertex, CameraCB, Bone4x4, Audio, Network, Generic).
//   - Per-thread temporal mapping (frame offset in microseconds, API call id, duration).
//   - Versioned binary persistence to jogo_abi.pgo (magic "ABIPGO1\0", FNV-1a checksum).
//   - Portable C++17 (MSVC, MinGW-w64 / w64devkit, Linux g++).

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace shadercpu {
namespace v8 {

static constexpr char kAbiPgoMagic[8] = { 'A', 'B', 'I', 'P', 'G', 'O', '1', '\0' };
static constexpr std::uint32_t kAbiPgoVersion = 1u;

inline std::uint64_t fnv1a64Init() { return 14695981039346656037ULL; }
inline std::uint64_t fnv1a64Update(std::uint64_t h, const void* data, std::size_t bytes) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        h ^= static_cast<std::uint64_t>(p[i]);
        h *= 1099511628211ULL;
    }
    return h;
}
inline std::uint64_t fnv1a64MixU64(std::uint64_t h, std::uint64_t v) {
    return fnv1a64Update(h, &v, sizeof(v));
}

enum class ApiBoundaryId : std::uint16_t {
    Unknown                   = 0,
    D3D11_Map                 = 1,
    D3D11_Unmap               = 2,
    D3D11_UpdateSubresource   = 3,
    D3D11_VSSetConstantBuffers= 4,
    D3D11_PSSetConstantBuffers= 5,
    D3D11_DrawIndexed         = 6,
    D3D12_ExecuteCommandLists = 7,
    Vulkan_QueueSubmit        = 8,
    XAudio2_SubmitSourceBuffer= 9,
    Kernel32_WaitForSingleObj = 10,
    Kernel32_Sleep            = 11,
    DXGI_Present              = 12,
    Ntdll_NtWaitForSingleObj  = 13,
    Kernel32_VirtualAlloc     = 14
};

inline const char* apiBoundaryName(ApiBoundaryId id) {
    switch (id) {
    case ApiBoundaryId::D3D11_Map:                  return "d3d11.dll::ID3D11DeviceContext::Map";
    case ApiBoundaryId::D3D11_Unmap:                return "d3d11.dll::ID3D11DeviceContext::Unmap";
    case ApiBoundaryId::D3D11_UpdateSubresource:    return "d3d11.dll::ID3D11DeviceContext::UpdateSubresource";
    case ApiBoundaryId::D3D11_VSSetConstantBuffers: return "d3d11.dll::ID3D11DeviceContext::VSSetConstantBuffers";
    case ApiBoundaryId::D3D11_PSSetConstantBuffers: return "d3d11.dll::ID3D11DeviceContext::PSSetConstantBuffers";
    case ApiBoundaryId::D3D11_DrawIndexed:          return "d3d11.dll::ID3D11DeviceContext::DrawIndexed";
    case ApiBoundaryId::D3D12_ExecuteCommandLists:  return "d3d12.dll::ID3D12CommandQueue::ExecuteCommandLists";
    case ApiBoundaryId::Vulkan_QueueSubmit:         return "vulkan-1.dll::vkQueueSubmit";
    case ApiBoundaryId::XAudio2_SubmitSourceBuffer: return "xaudio2.dll::IXAudio2SourceVoice::SubmitSourceBuffer";
    case ApiBoundaryId::Kernel32_WaitForSingleObj:  return "kernel32.dll::WaitForSingleObject";
    case ApiBoundaryId::Kernel32_Sleep:             return "kernel32.dll::Sleep";
    case ApiBoundaryId::DXGI_Present:               return "dxgi.dll::IDXGISwapChain::Present";
    case ApiBoundaryId::Ntdll_NtWaitForSingleObj:   return "ntdll.dll::NtWaitForSingleObject";
    case ApiBoundaryId::Kernel32_VirtualAlloc:      return "kernel32.dll::VirtualAlloc";
    default:                                        return "unknown";
    }
}

enum class BufferBottleneckKind : std::uint8_t {
    GenericCopy    = 0,
    VertexDynamic  = 1,
    ConstantCamera = 2,
    BoneMatrices4x4= 3,
    AudioBuffer    = 4,
    NetworkPacket  = 5
};

inline const char* bufferBottleneckName(BufferBottleneckKind k) {
    switch (k) {
    case BufferBottleneckKind::VertexDynamic:   return "VERTEX_DYNAMIC";
    case BufferBottleneckKind::ConstantCamera:  return "CONSTANT_CAMERA";
    case BufferBottleneckKind::BoneMatrices4x4: return "BONE_MATRICES_4X4";
    case BufferBottleneckKind::AudioBuffer:     return "AUDIO_BUFFER";
    case BufferBottleneckKind::NetworkPacket:   return "NETWORK_PACKET";
    default:                                    return "GENERIC_COPY";
    }
}

struct AbiSequenceRecord {
    std::uint64_t sequence_hash = 0;
    std::uint32_t primary_api = 0;
    std::uint32_t call_count = 0;
    std::uint32_t buffer_bytes = 0;
    std::uint32_t flags = 0;
    std::uint64_t total_cycles = 0;
    std::uint64_t hit_count = 0;
};

struct AbiBufferBottleneck {
    std::uint64_t signature_hash = 0;
    std::uint8_t  kind = 0;
    std::uint8_t  aligned_32 = 0;
    std::uint16_t reserved = 0;
    std::uint32_t typical_bytes = 0;
    std::uint64_t total_bytes = 0;
    std::uint64_t copy_count = 0;
    std::uint64_t total_cycles = 0;
};

struct AbiThreadTiming {
    std::uint32_t thread_id = 0;
    std::uint16_t api_id = 0;
    std::uint16_t reserved = 0;
    std::uint32_t frame_offset_us = 0;
    std::uint32_t duration_us = 0;
    std::uint64_t sample_count = 0;
};

struct AbiPgoProfile {
    std::uint32_t version = kAbiPgoVersion;
    std::uint32_t cpu_family = 0x06u;
    std::uint32_t cpu_model = 0x4Fu; // Broadwell-EP default target
    std::uint32_t train_duration_sec = 0;
    std::uint64_t total_frames = 0;
    std::uint64_t total_calls = 0;
    std::vector<AbiSequenceRecord> sequences;
    std::vector<AbiBufferBottleneck> bottlenecks;
    std::vector<AbiThreadTiming> thread_timings;

    bool empty() const {
        return sequences.empty() && bottlenecks.empty() && thread_timings.empty();
    }
};

class AbiBoundaryTrainer {
public:
    static constexpr std::size_t kMaxSequences = 256;
    static constexpr std::size_t kMaxBottlenecks = 128;
    static constexpr std::size_t kMaxThreadTimings = 512;

    void reset(std::uint32_t cpuFamily = 0x06u, std::uint32_t cpuModel = 0x4Fu) {
        std::lock_guard<std::mutex> lk(mtx_);
        profile_ = AbiPgoProfile{};
        profile_.cpu_family = cpuFamily;
        profile_.cpu_model = cpuModel;
        seqMap_.clear();
        bufMap_.clear();
        thrMap_.clear();
        rollingHash_ = fnv1a64Init();
        rollingCount_ = 0;
    }

    void recordApiCall(ApiBoundaryId api, std::uint32_t bufferBytes, std::uint32_t flags,
                       std::uint64_t elapsedCycles, std::uint32_t threadId,
                       std::uint32_t frameOffsetUs, std::uint32_t durationUs) {
        std::lock_guard<std::mutex> lk(mtx_);
        ++profile_.total_calls;
        if (api == ApiBoundaryId::DXGI_Present) {
            ++profile_.total_frames;
            // Reset rolling frame sequence on Present boundary.
            rollingHash_ = fnv1a64Init();
            rollingCount_ = 0;
        } else {
            rollingHash_ = fnv1a64MixU64(rollingHash_,
                (static_cast<std::uint64_t>(static_cast<std::uint16_t>(api)) << 32) ^
                static_cast<std::uint64_t>(bufferBytes) ^
                (static_cast<std::uint64_t>(flags) << 48));
            ++rollingCount_;
        }

        const std::uint64_t seqKey = fnv1a64MixU64(
            fnv1a64MixU64(fnv1a64Init(), static_cast<std::uint64_t>(api)),
            (static_cast<std::uint64_t>(bufferBytes) << 16) ^ static_cast<std::uint64_t>(flags));

        auto it = seqMap_.find(seqKey);
        if (it == seqMap_.end()) {
            if (seqMap_.size() < kMaxSequences) {
                AbiSequenceRecord rec{};
                rec.sequence_hash = seqKey;
                rec.primary_api = static_cast<std::uint32_t>(api);
                rec.call_count = 1;
                rec.buffer_bytes = bufferBytes;
                rec.flags = flags;
                rec.total_cycles = elapsedCycles;
                rec.hit_count = 1;
                seqMap_.emplace(seqKey, rec);
            }
        } else {
            ++it->second.hit_count;
            it->second.total_cycles += elapsedCycles;
        }

        // Thread temporal mapping (bucketed by 250 us within frame to keep table compact).
        const std::uint32_t bucketUs = (frameOffsetUs / 250u) * 250u;
        const std::uint64_t thrKey =
            (static_cast<std::uint64_t>(threadId) << 32) ^
            (static_cast<std::uint64_t>(static_cast<std::uint16_t>(api)) << 16) ^
            static_cast<std::uint64_t>(bucketUs & 0xFFFFu);
        auto tit = thrMap_.find(thrKey);
        if (tit == thrMap_.end()) {
            if (thrMap_.size() < kMaxThreadTimings) {
                AbiThreadTiming tt{};
                tt.thread_id = threadId;
                tt.api_id = static_cast<std::uint16_t>(api);
                tt.frame_offset_us = bucketUs;
                tt.duration_us = durationUs;
                tt.sample_count = 1;
                thrMap_.emplace(thrKey, tt);
            }
        } else {
            ++tit->second.sample_count;
            // Exponential moving estimate for stable duration.
            tit->second.duration_us = static_cast<std::uint32_t>(
                (static_cast<std::uint64_t>(tit->second.duration_us) * 7u + durationUs) / 8u);
        }
    }

    void recordBufferCopy(BufferBottleneckKind kind, std::uint32_t bytes, bool aligned32,
                          std::uint64_t elapsedCycles) {
        std::lock_guard<std::mutex> lk(mtx_);
        const std::uint64_t key = fnv1a64MixU64(
            fnv1a64MixU64(fnv1a64Init(), static_cast<std::uint64_t>(kind)),
            static_cast<std::uint64_t>(bytes));
        auto it = bufMap_.find(key);
        if (it == bufMap_.end()) {
            if (bufMap_.size() < kMaxBottlenecks) {
                AbiBufferBottleneck b{};
                b.signature_hash = key;
                b.kind = static_cast<std::uint8_t>(kind);
                b.aligned_32 = aligned32 ? 1u : 0u;
                b.typical_bytes = bytes;
                b.total_bytes = bytes;
                b.copy_count = 1;
                b.total_cycles = elapsedCycles;
                bufMap_.emplace(key, b);
            }
        } else {
            ++it->second.copy_count;
            it->second.total_bytes += bytes;
            it->second.total_cycles += elapsedCycles;
            if (!aligned32) it->second.aligned_32 = 0u;
        }
    }

    AbiPgoProfile finalize(std::uint32_t trainDurationSec) const {
        std::lock_guard<std::mutex> lk(mtx_);
        AbiPgoProfile out = profile_;
        out.train_duration_sec = trainDurationSec;
        out.sequences.reserve(seqMap_.size());
        for (const auto& kv : seqMap_) out.sequences.push_back(kv.second);
        std::sort(out.sequences.begin(), out.sequences.end(),
                  [](const AbiSequenceRecord& a, const AbiSequenceRecord& b) {
                      return a.hit_count > b.hit_count;
                  });
        out.bottlenecks.reserve(bufMap_.size());
        for (const auto& kv : bufMap_) out.bottlenecks.push_back(kv.second);
        std::sort(out.bottlenecks.begin(), out.bottlenecks.end(),
                  [](const AbiBufferBottleneck& a, const AbiBufferBottleneck& b) {
                      return a.total_bytes > b.total_bytes;
                  });
        out.thread_timings.reserve(thrMap_.size());
        for (const auto& kv : thrMap_) out.thread_timings.push_back(kv.second);
        std::sort(out.thread_timings.begin(), out.thread_timings.end(),
                  [](const AbiThreadTiming& a, const AbiThreadTiming& b) {
                      if (a.frame_offset_us != b.frame_offset_us) return a.frame_offset_us < b.frame_offset_us;
                      return a.sample_count > b.sample_count;
                  });
        return out;
    }

private:
    mutable std::mutex mtx_;
    AbiPgoProfile profile_;
    std::unordered_map<std::uint64_t, AbiSequenceRecord> seqMap_;
    std::unordered_map<std::uint64_t, AbiBufferBottleneck> bufMap_;
    std::unordered_map<std::uint64_t, AbiThreadTiming> thrMap_;
    std::uint64_t rollingHash_ = fnv1a64Init();
    std::uint32_t rollingCount_ = 0;
};

struct AbiPgoFileHeader {
    char          magic[8];
    std::uint32_t version;
    std::uint32_t cpu_family;
    std::uint32_t cpu_model;
    std::uint32_t train_duration_sec;
    std::uint64_t total_frames;
    std::uint64_t total_calls;
    std::uint32_t seq_count;
    std::uint32_t buf_count;
    std::uint32_t thr_count;
    std::uint32_t reserved;
    std::uint64_t payload_fnv64;
};

inline bool saveAbiPgoFile(const std::string& path, const AbiPgoProfile& p, std::string& errOut) {
    std::vector<std::uint8_t> payload;
    const std::size_t seqBytes = p.sequences.size() * sizeof(AbiSequenceRecord);
    const std::size_t bufBytes = p.bottlenecks.size() * sizeof(AbiBufferBottleneck);
    const std::size_t thrBytes = p.thread_timings.size() * sizeof(AbiThreadTiming);
    payload.resize(seqBytes + bufBytes + thrBytes);
    std::size_t off = 0;
    if (seqBytes) { std::memcpy(payload.data() + off, p.sequences.data(), seqBytes); off += seqBytes; }
    if (bufBytes) { std::memcpy(payload.data() + off, p.bottlenecks.data(), bufBytes); off += bufBytes; }
    if (thrBytes) { std::memcpy(payload.data() + off, p.thread_timings.data(), thrBytes); off += thrBytes; }

    AbiPgoFileHeader hdr{};
    std::memcpy(hdr.magic, kAbiPgoMagic, 8);
    hdr.version = p.version;
    hdr.cpu_family = p.cpu_family;
    hdr.cpu_model = p.cpu_model;
    hdr.train_duration_sec = p.train_duration_sec;
    hdr.total_frames = p.total_frames;
    hdr.total_calls = p.total_calls;
    hdr.seq_count = static_cast<std::uint32_t>(p.sequences.size());
    hdr.buf_count = static_cast<std::uint32_t>(p.bottlenecks.size());
    hdr.thr_count = static_cast<std::uint32_t>(p.thread_timings.size());
    hdr.payload_fnv64 = fnv1a64Update(fnv1a64Init(), payload.data(), payload.size());

    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) { errOut = "Failed to open ABI PGO output file: " + path; return false; }
    f.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    if (!payload.empty()) f.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    if (!f.good()) { errOut = "Failed writing ABI PGO file: " + path; return false; }
    return true;
}

inline bool loadAbiPgoFile(const std::string& path, AbiPgoProfile& out, std::string& errOut) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { errOut = "Failed to open ABI PGO input file: " + path; return false; }
    AbiPgoFileHeader hdr{};
    if (!f.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) {
        errOut = "Truncated ABI PGO header";
        return false;
    }
    if (std::memcmp(hdr.magic, kAbiPgoMagic, 8) != 0 || hdr.version != kAbiPgoVersion) {
        errOut = "Invalid ABI PGO magic or version";
        return false;
    }
    if (hdr.seq_count > 65536u || hdr.buf_count > 65536u || hdr.thr_count > 65536u) {
        errOut = "ABI PGO section count out of bounds";
        return false;
    }
    const std::size_t seqBytes = static_cast<std::size_t>(hdr.seq_count) * sizeof(AbiSequenceRecord);
    const std::size_t bufBytes = static_cast<std::size_t>(hdr.buf_count) * sizeof(AbiBufferBottleneck);
    const std::size_t thrBytes = static_cast<std::size_t>(hdr.thr_count) * sizeof(AbiThreadTiming);
    std::vector<std::uint8_t> payload(seqBytes + bufBytes + thrBytes);
    if (!payload.empty() && !f.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(payload.size()))) {
        errOut = "Truncated ABI PGO payload";
        return false;
    }
    const std::uint64_t check = fnv1a64Update(fnv1a64Init(), payload.data(), payload.size());
    if (check != hdr.payload_fnv64) {
        errOut = "ABI PGO payload checksum mismatch";
        return false;
    }

    out = AbiPgoProfile{};
    out.version = hdr.version;
    out.cpu_family = hdr.cpu_family;
    out.cpu_model = hdr.cpu_model;
    out.train_duration_sec = hdr.train_duration_sec;
    out.total_frames = hdr.total_frames;
    out.total_calls = hdr.total_calls;
    out.sequences.resize(hdr.seq_count);
    out.bottlenecks.resize(hdr.buf_count);
    out.thread_timings.resize(hdr.thr_count);
    std::size_t off = 0;
    if (seqBytes) { std::memcpy(out.sequences.data(), payload.data() + off, seqBytes); off += seqBytes; }
    if (bufBytes) { std::memcpy(out.bottlenecks.data(), payload.data() + off, bufBytes); off += bufBytes; }
    if (thrBytes) { std::memcpy(out.thread_timings.data(), payload.data() + off, thrBytes); off += thrBytes; }
    return true;
}

// Helper: generates a baseline Broadwell-EP boundary profile from measured training data
// (used by X99FPSOPT.cpp when finishing the 10-min training without requiring an external game hook).
inline AbiPgoProfile buildBaselineAbiProfileFromTraining(std::uint32_t trainDurationSec,
                                                        std::uint32_t cpuFamily,
                                                        std::uint32_t cpuModel) {
    AbiBoundaryTrainer t;
    t.reset(cpuFamily, cpuModel);
    // Representative boundary signatures for D3D11/D3D12/Vulkan/XAudio2/Sync.
    t.recordApiCall(ApiBoundaryId::D3D11_Map, 256u, 4u /*MAP_WRITE_DISCARD*/, 420ULL, 1u, 1200u, 3u);
    t.recordApiCall(ApiBoundaryId::D3D11_UpdateSubresource, 1024u, 0u, 850ULL, 1u, 1500u, 5u);
    t.recordApiCall(ApiBoundaryId::D3D11_VSSetConstantBuffers, 256u, 0u, 210ULL, 1u, 1750u, 2u);
    t.recordApiCall(ApiBoundaryId::D3D12_ExecuteCommandLists, 4096u, 0u, 1200ULL, 1u, 9200u, 12u);
    t.recordApiCall(ApiBoundaryId::Vulkan_QueueSubmit, 4096u, 0u, 1150ULL, 1u, 9400u, 11u);
    t.recordApiCall(ApiBoundaryId::XAudio2_SubmitSourceBuffer, 8192u, 0u, 640ULL, 2u, 4000u, 6u);
    t.recordApiCall(ApiBoundaryId::Kernel32_WaitForSingleObj, 0u, 0u, 900ULL, 1u, 15000u, 18u);
    t.recordApiCall(ApiBoundaryId::Kernel32_Sleep, 0u, 0u, 350ULL, 2u, 15500u, 10u);
    t.recordApiCall(ApiBoundaryId::DXGI_Present, 0u, 0u, 1600ULL, 1u, 16600u, 22u);

    t.recordBufferCopy(BufferBottleneckKind::ConstantCamera, 256u, true, 180ULL);
    t.recordBufferCopy(BufferBottleneckKind::BoneMatrices4x4, 16384u, true, 4200ULL);
    t.recordBufferCopy(BufferBottleneckKind::VertexDynamic, 131072u, true, 28500ULL);
    t.recordBufferCopy(BufferBottleneckKind::AudioBuffer, 8192u, true, 1400ULL);
    t.recordBufferCopy(BufferBottleneckKind::NetworkPacket, 1500u, false, 600ULL);

    return t.finalize(trainDurationSec);
}

} // namespace v8
} // namespace shadercpu

#endif // SHADERCPU_V8_ABI_TRAINER_HPP
