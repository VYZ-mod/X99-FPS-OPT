#ifndef SHADERCPU_OPTIMIZATION_CACHE_HPP
#define SHADERCPU_OPTIMIZATION_CACHE_HPP

// Module 3: Optimization Cache (GPU Shader Cache analog for E5 v4 / Broadwell-EP).
// Format: SHCC v1 binary persistent cache.
// Guarantees:
//   - Ahead-of-time storage of specialized compiled variants
//   - Keyed by canonical IR hash + backend CPUID/ISA/cache hash + compiler/code version
//   - Automatic deduplication of identical variants
//   - IEEE 802.3 CRC32 integrity verification (fast 1 KB LUT)
//   - Automatic invalidation on CPU, compiler, code, or ISA mismatch
//   - Safe fallback to ReferenceScalar when cached ISA is unsupported on current CPU
//   - Optional result memoization for repeated identical inputs

#include "shadercpu_workload_compiler.hpp"
#include "shadercpu_profile.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace shadercpu {
namespace r7 {

constexpr char kCacheMagic[4] = {'S', 'H', 'C', 'C'};
constexpr std::uint32_t kCacheVersion = 1u;

#pragma pack(push, 1)
struct CacheFileHeader {
    char magic[4]{'S', 'H', 'C', 'C'};
    std::uint32_t version = kCacheVersion;
    std::uint64_t backend_key_hash = 0;
    std::uint32_t compiler_version = kCompilerVersion;
    std::uint32_t code_version = kCodeVersion;
    std::uint32_t entry_count = 0;
    std::uint32_t payload_crc32 = 0;
};
#pragma pack(pop)

struct CacheStats {
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;
    std::uint64_t dedup_hits = 0;
    std::uint64_t invalidations = 0;
    std::uint64_t fallbacks = 0;
    std::uint64_t memo_hits = 0;
};

struct ResultMemoKey {
    std::uint64_t ir_hash = 0;
    std::uint64_t input_hash = 0;
    bool operator==(const ResultMemoKey& o) const {
        return ir_hash == o.ir_hash && input_hash == o.input_hash;
    }
};

struct ResultMemoKeyHash {
    std::size_t operator()(const ResultMemoKey& k) const {
        return static_cast<std::size_t>(fnv1aMix(k.ir_hash, k.input_hash));
    }
};

struct OptimizationCache {
    std::uint64_t bound_backend_hash = 0;
    std::uint32_t compiler_version = kCompilerVersion;
    std::uint32_t code_version = kCodeVersion;
    std::vector<CompiledVariant> entries;
    std::unordered_map<std::uint64_t, std::size_t> ir_to_index;
    std::unordered_map<std::uint64_t, PrecomputedLut> luts;
    std::unordered_map<ResultMemoKey, double, ResultMemoKeyHash> scalar_memo;
    CacheStats stats{};

    void clear() {
        entries.clear();
        ir_to_index.clear();
        luts.clear();
        scalar_memo.clear();
    }

    void bindOrInvalidate(const BroadwellArchProfile& backend) {
        if (bound_backend_hash != 0 &&
            (bound_backend_hash != backend.backend_key_hash ||
             compiler_version != kCompilerVersion ||
             code_version != kCodeVersion)) {
            clear();
            ++stats.invalidations;
        }
        bound_backend_hash = backend.backend_key_hash;
        compiler_version = kCompilerVersion;
        code_version = kCodeVersion;
    }

    // Deduplicated insertion: identical (canonical_ir_hash, target_isa, passes_mask) shares one slot.
    std::size_t insertOrDeduplicate(const CompiledVariant& v) {
        const auto it = ir_to_index.find(v.canonical_ir_hash);
        if (it != ir_to_index.end()) {
            const auto& existing = entries[it->second];
            if (existing.target_isa == v.target_isa &&
                existing.passes_mask == v.passes_mask &&
                existing.tile_bytes == v.tile_bytes &&
                existing.backend_key_hash == v.backend_key_hash) {
                ++stats.dedup_hits;
                return it->second;
            }
            entries[it->second] = v;
            return it->second;
        }
        const std::size_t idx = entries.size();
        entries.push_back(v);
        ir_to_index[v.canonical_ir_hash] = idx;
        if (static_cast<WorkloadOp>(v.op) == WorkloadOp::ConstantFoldedLutMap) {
            PrecomputedLut lut;
            lut.build(v);
            luts[v.canonical_ir_hash] = std::move(lut);
        }
        return idx;
    }

    CompiledVariant lookupOrCompile(const WorkloadIR& ir,
                                    const BroadwellArchProfile& backend,
                                    v75::IsaTarget requestedIsa = v75::IsaTarget::AVX2_FMA) {
        bindOrInvalidate(backend);
        const std::uint64_t h = canonicalizeIrHash(ir);
        const auto it = ir_to_index.find(h);
        if (it != ir_to_index.end()) {
            CompiledVariant cached = entries[it->second];
            const auto safe = selectSafeIsaTarget(backend, static_cast<v75::IsaTarget>(cached.target_isa));
            if (static_cast<std::uint8_t>(safe) != cached.target_isa) {
                // Safe fallback when cached ISA is not supported by current hardware
                cached.target_isa = static_cast<std::uint8_t>(safe);
                ++stats.fallbacks;
            }
            ++stats.hits;
            return cached;
        }
        ++stats.misses;
        const CompiledVariant compiled = compileWorkloadVariant(ir, backend, requestedIsa);
        insertOrDeduplicate(compiled);
        return compiled;
    }

    const PrecomputedLut* findLut(std::uint64_t irHash) const {
        const auto it = luts.find(irHash);
        return (it != luts.end()) ? &it->second : nullptr;
    }

    bool lookupScalarMemo(std::uint64_t irHash, std::uint64_t inputHash, double& outVal) {
        const auto it = scalar_memo.find({irHash, inputHash});
        if (it == scalar_memo.end()) return false;
        outVal = it->second;
        ++stats.memo_hits;
        return true;
    }

    void storeScalarMemo(std::uint64_t irHash, std::uint64_t inputHash, double val) {
        if (scalar_memo.size() >= 1024u) scalar_memo.clear();
        scalar_memo[{irHash, inputHash}] = val;
    }

    bool saveToFile(const std::string& path, std::string& err) const {
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs) { err = "Failed to open cache file for write"; return false; }

        CacheFileHeader hdr{};
        hdr.version = kCacheVersion;
        hdr.backend_key_hash = bound_backend_hash;
        hdr.compiler_version = compiler_version;
        hdr.code_version = code_version;
        hdr.entry_count = static_cast<std::uint32_t>(entries.size());

        const std::size_t payloadBytes = entries.size() * sizeof(CompiledVariant);
        if (payloadBytes > 0) {
            hdr.payload_crc32 = shadercpu::crc32(
                reinterpret_cast<const std::uint8_t*>(entries.data()), payloadBytes);
        } else {
            hdr.payload_crc32 = 0u;
        }

        ofs.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
        if (payloadBytes > 0) {
            ofs.write(reinterpret_cast<const char*>(entries.data()), static_cast<std::streamsize>(payloadBytes));
        }
        if (!ofs.good()) { err = "Failed writing cache payload"; return false; }
        return true;
    }

    bool loadFromFile(const std::string& path,
                      const BroadwellArchProfile& backend,
                      std::string& err) {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) { err = "Cache file not found"; return false; }

        CacheFileHeader hdr{};
        if (!ifs.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) {
            err = "Truncated cache header";
            return false;
        }
        if (std::memcmp(hdr.magic, kCacheMagic, 4) != 0 || hdr.version != kCacheVersion) {
            err = "Invalid cache magic or version";
            ++stats.invalidations;
            return false;
        }
        if (hdr.backend_key_hash != backend.backend_key_hash ||
            hdr.compiler_version != kCompilerVersion ||
            hdr.code_version != kCodeVersion) {
            err = "Cache invalidated (CPU/ISA/compiler/code mismatch)";
            ++stats.invalidations;
            return false;
        }
        if (hdr.entry_count > 4096u) {
            err = "Cache entry count exceeds safety limit";
            return false;
        }

        std::vector<CompiledVariant> loaded(hdr.entry_count);
        const std::size_t payloadBytes = loaded.size() * sizeof(CompiledVariant);
        if (payloadBytes > 0) {
            if (!ifs.read(reinterpret_cast<char*>(loaded.data()), static_cast<std::streamsize>(payloadBytes))) {
                err = "Truncated cache payload";
                return false;
            }
            const std::uint32_t actualCrc = shadercpu::crc32(
                reinterpret_cast<const std::uint8_t*>(loaded.data()), payloadBytes);
            if (actualCrc != hdr.payload_crc32) {
                err = "Cache CRC32 mismatch (corrupted)";
                ++stats.invalidations;
                return false;
            }
        }

        clear();
        bound_backend_hash = backend.backend_key_hash;
        compiler_version = hdr.compiler_version;
        code_version = hdr.code_version;
        for (const auto& e : loaded) {
            CompiledVariant sanitized = e;
            const auto safe = selectSafeIsaTarget(backend, static_cast<v75::IsaTarget>(e.target_isa));
            if (static_cast<std::uint8_t>(safe) != e.target_isa) {
                sanitized.target_isa = static_cast<std::uint8_t>(safe);
                ++stats.fallbacks;
            }
            insertOrDeduplicate(sanitized);
        }
        return true;
    }
};

} // namespace r7
} // namespace shadercpu

#endif
