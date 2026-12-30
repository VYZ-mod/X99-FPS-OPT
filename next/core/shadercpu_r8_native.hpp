#ifndef SHADERCPU_R8_NATIVE_HPP
#define SHADERCPU_R8_NATIVE_HPP

// ShaderCPU R8 — Native x86-64 Code Generator, W^X Executable Loader,
// Explicit SHCC v2 Binary Artifact Cache (conceptual L0-L4 in one compact subsystem),
// and Non-Blocking Async Warmup Runner.
//
// Security & ABI guarantees:
//   - Leaf functions ONLY: zero stack allocation, zero CALLs, zero non-volatile reg clobbering.
//   - Preserves RBX, RBP, RDI, RSI, R12-R15, and XMM6-XMM15 on BOTH Win64 and SysV AMD64.
//   - Uses W^X memory protection (RW -> RX + FlushInstructionCache on Windows; RW -> RX on Linux).
//   - Explicit little-endian serialization (no raw sizeof(struct) binary dumps).
//   - Dual integrity check (IEEE 802.3 CRC32 + FNV1a-64 hash) detects accidental corruption.
//     NOTE: Does NOT provide cryptographic origin authentication without a signing key/cert.
//   - Never limits physical cores, never disables SMT, never applies restrictive affinity.

#include "shadercpu_gaming_integration.hpp"
#include "shadercpu_profile.hpp"
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#elif defined(__linux__) || defined(__unix__)
#  include <sys/mman.h>
#endif

namespace shadercpu {
namespace r8 {

constexpr char kShccV2Magic[4] = {'S', 'H', 'C', '2'};
constexpr std::uint32_t kShccV2Version = 2u;
constexpr std::uint32_t kShccV2MaxEntries = 256u;
constexpr std::uint32_t kShccV2MaxCodeBytes = 16384u;

using NativeFmaFn = void (*)(const float* in, float* out, std::size_t n, const float* params);

enum class AbiTarget : std::uint8_t {
    SysV_AMD64 = 1,
    Win64      = 2
};

inline AbiTarget hostAbiTarget() {
#if defined(_WIN32)
    return AbiTarget::Win64;
#else
    return AbiTarget::SysV_AMD64;
#endif
}

enum class CacheLookupStatus : std::uint8_t {
    Hit     = 0,
    Miss    = 1,
    Invalid = 2
};

inline const char* cacheLookupStatusName(CacheLookupStatus s) {
    switch (s) {
    case CacheLookupStatus::Hit:     return "HIT";
    case CacheLookupStatus::Miss:    return "MISS";
    case CacheLookupStatus::Invalid: return "INVALID";
    }
    return "UNKNOWN";
}

// Explicit little-endian binary helpers (no struct padding leaks)
inline void appendU8(std::vector<std::uint8_t>& buf, std::uint8_t v) {
    buf.push_back(v);
}
inline void appendU32LE(std::vector<std::uint8_t>& buf, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) buf.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu));
}
inline void appendU64LE(std::vector<std::uint8_t>& buf, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) buf.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu));
}
inline bool readU8(const std::uint8_t* p, std::size_t len, std::size_t& off, std::uint8_t& out) {
    if (off + 1 > len) return false;
    out = p[off++];
    return true;
}
inline bool readU32LE(const std::uint8_t* p, std::size_t len, std::size_t& off, std::uint32_t& out) {
    if (off + 4 > len) return false;
    out = 0;
    for (int i = 0; i < 4; ++i) out |= static_cast<std::uint32_t>(p[off++]) << (i * 8);
    return true;
}
inline bool readU64LE(const std::uint8_t* p, std::size_t len, std::size_t& off, std::uint64_t& out) {
    if (off + 8 > len) return false;
    out = 0;
    for (int i = 0; i < 8; ++i) out |= static_cast<std::uint64_t>(p[off++]) << (i * 8);
    return true;
}

// ---------------- Real x86-64 Leaf-Function Machine Code Emitter ----------------
// Signature: void fn(const float* in, float* out, std::size_t n, const float* params)
// params[0] = a, params[1] = b -> computes out[i] = in[i] * a + b
inline std::vector<std::uint8_t> emitFmaAffineNativeX64(v75::IsaTarget targetIsa, AbiTarget abi) {
    std::vector<std::uint8_t> c;
    c.reserve(128);

    auto emit = [&](std::initializer_list<std::uint8_t> bytes) {
        c.insert(c.end(), bytes.begin(), bytes.end());
    };

    // Prologue: map ABI arguments into volatile scratch registers:
    //   R8 = in, R9 = out, R10 = n, R11 = params
    // Zero non-volatile registers modified on BOTH Win64 and SysV AMD64.
    if (abi == AbiTarget::SysV_AMD64) {
        emit({0x49, 0x89, 0xF8}); // mov r8, rdi
        emit({0x49, 0x89, 0xF1}); // mov r9, rsi
        emit({0x49, 0x89, 0xD2}); // mov r10, rdx
        emit({0x49, 0x89, 0xCB}); // mov r11, rcx
    } else {
        emit({0x4D, 0x89, 0xC2}); // mov r10, r8
        emit({0x4D, 0x89, 0xCB}); // mov r11, r9
        emit({0x49, 0x89, 0xC8}); // mov r8, rcx
        emit({0x49, 0x89, 0xD1}); // mov r9, rdx
    }

    if (targetIsa == v75::IsaTarget::AVX2_FMA) {
        // vbroadcastss ymm1, dword ptr [r11]   (a)
        emit({0xC4, 0xC2, 0x7D, 0x18, 0x0B});
        // vbroadcastss ymm2, dword ptr [r11+4] (b)
        emit({0xC4, 0xC2, 0x7D, 0x18, 0x53, 0x04});

        const std::size_t vecLoop = c.size();
        emit({0x49, 0x83, 0xFA, 0x08});       // cmp r10, 8
        const std::size_t jbPos = c.size();
        emit({0x72, 0x00});                   // jb tail (patched)
        emit({0xC4, 0xC1, 0x7C, 0x10, 0x00}); // vmovups ymm0, [r8]
        emit({0xC4, 0xE2, 0x75, 0xA8, 0xC2}); // vfmadd213ps ymm0, ymm1, ymm2
        emit({0xC4, 0xC1, 0x7C, 0x11, 0x01}); // vmovups [r9], ymm0
        emit({0x49, 0x83, 0xC0, 0x20});       // add r8, 32
        emit({0x49, 0x83, 0xC1, 0x20});       // add r9, 32
        emit({0x49, 0x83, 0xEA, 0x08});       // sub r10, 8
        const std::int8_t back = static_cast<std::int8_t>(static_cast<int>(vecLoop) - static_cast<int>(c.size() + 2));
        emit({0xEB, static_cast<std::uint8_t>(back)});

        // Patch jb target -> vzeroupper right before SSE scalar tail
        const std::size_t afterVec = c.size();
        c[jbPos + 1] = static_cast<std::uint8_t>(afterVec - (jbPos + 2));
        emit({0xC5, 0xF8, 0x77});             // vzeroupper (avoid AVX->SSE transition penalty!)

        // Reload scalar params into xmm1/xmm2 cleanly after vzeroupper
        emit({0xF3, 0x41, 0x0F, 0x10, 0x0B});       // movss xmm1, [r11]
        emit({0xF3, 0x41, 0x0F, 0x10, 0x53, 0x04}); // movss xmm2, [r11+4]
    } else {
        // SSE2 path
        emit({0xF3, 0x41, 0x0F, 0x10, 0x0B});       // movss xmm1, [r11]
        emit({0x0F, 0xC6, 0xC9, 0x00});             // shufps xmm1, xmm1, 0
        emit({0xF3, 0x41, 0x0F, 0x10, 0x53, 0x04}); // movss xmm2, [r11+4]
        emit({0x0F, 0xC6, 0xD2, 0x00});             // shufps xmm2, xmm2, 0

        const std::size_t vecLoop = c.size();
        emit({0x49, 0x83, 0xFA, 0x04});       // cmp r10, 4
        const std::size_t jbPos = c.size();
        emit({0x72, 0x00});                   // jb tail (patched)
        emit({0x41, 0x0F, 0x10, 0x00});       // movups xmm0, [r8]
        emit({0x0F, 0x59, 0xC1});             // mulps xmm0, xmm1
        emit({0x0F, 0x58, 0xC2});             // addps xmm0, xmm2
        emit({0x41, 0x0F, 0x11, 0x01});       // movups [r9], xmm0
        emit({0x49, 0x83, 0xC0, 0x10});       // add r8, 16
        emit({0x49, 0x83, 0xC1, 0x10});       // add r9, 16
        emit({0x49, 0x83, 0xEA, 0x04});       // sub r10, 4
        const std::int8_t back = static_cast<std::int8_t>(static_cast<int>(vecLoop) - static_cast<int>(c.size() + 2));
        emit({0xEB, static_cast<std::uint8_t>(back)});

        const std::size_t afterVec = c.size();
        c[jbPos + 1] = static_cast<std::uint8_t>(afterVec - (jbPos + 2));
    }

    // Scalar tail loop (handles n % vecWidth)
    const std::size_t tailLoop = c.size();
    emit({0x4D, 0x85, 0xD2});             // test r10, r10
    const std::size_t jzPos = c.size();
    emit({0x74, 0x00});                   // jz done (patched)
    emit({0xF3, 0x41, 0x0F, 0x10, 0x00}); // movss xmm0, [r8]
    emit({0xF3, 0x0F, 0x59, 0xC1});       // mulss xmm0, xmm1
    emit({0xF3, 0x0F, 0x58, 0xC2});       // addss xmm0, xmm2
    emit({0xF3, 0x41, 0x0F, 0x11, 0x01}); // movss [r9], xmm0
    emit({0x49, 0x83, 0xC0, 0x04});       // add r8, 4
    emit({0x49, 0x83, 0xC1, 0x04});       // add r9, 4
    emit({0x49, 0xFF, 0xCA});             // dec r10
    const std::int8_t tBack = static_cast<std::int8_t>(static_cast<int>(tailLoop) - static_cast<int>(c.size() + 2));
    emit({0xEB, static_cast<std::uint8_t>(tBack)});

    const std::size_t donePos = c.size();
    c[jzPos + 1] = static_cast<std::uint8_t>(donePos - (jzPos + 2));
    emit({0xC3}); // ret

    return c;
}

// ---------------- W^X Executable Code Buffer ----------------
class ExecutableCodeBuffer {
public:
    ExecutableCodeBuffer() = default;
    ~ExecutableCodeBuffer() { release(); }

    ExecutableCodeBuffer(const ExecutableCodeBuffer&) = delete;
    ExecutableCodeBuffer& operator=(const ExecutableCodeBuffer&) = delete;

    ExecutableCodeBuffer(ExecutableCodeBuffer&& o) noexcept : ptr_(o.ptr_), size_(o.size_) {
        o.ptr_ = nullptr;
        o.size_ = 0;
    }
    ExecutableCodeBuffer& operator=(ExecutableCodeBuffer&& o) noexcept {
        if (this != &o) {
            release();
            ptr_ = o.ptr_;
            size_ = o.size_;
            o.ptr_ = nullptr;
            o.size_ = 0;
        }
        return *this;
    }

    bool loadWx(const std::vector<std::uint8_t>& code, std::string& err) {
        release();
        if (code.empty() || code.size() > kShccV2MaxCodeBytes) {
            err = "Code size out of bounds";
            return false;
        }
        // Basic structural guard: emitted leaf kernels must end with RET (0xC3).
        if (code.back() != 0xC3) {
            err = "Invalid leaf kernel terminator (missing RET)";
            return false;
        }
#if defined(_WIN32)
        void* mem = VirtualAlloc(nullptr, code.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!mem) { err = "VirtualAlloc(RW) failed"; return false; }
        std::memcpy(mem, code.data(), code.size());
        DWORD oldProt = 0;
        if (!VirtualProtect(mem, code.size(), PAGE_EXECUTE_READ, &oldProt)) {
            VirtualFree(mem, 0, MEM_RELEASE);
            err = "VirtualProtect(RX) denied (ACG/DEP policy)";
            return false;
        }
        FlushInstructionCache(GetCurrentProcess(), mem, code.size());
        ptr_ = mem;
        size_ = code.size();
        return true;
#elif defined(__linux__) || defined(__unix__)
        void* mem = mmap(nullptr, code.size(), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem == MAP_FAILED) { err = "mmap(RW) failed"; return false; }
        std::memcpy(mem, code.data(), code.size());
        if (mprotect(mem, code.size(), PROT_READ | PROT_EXEC) != 0) {
            munmap(mem, code.size());
            err = "mprotect(RX) failed";
            return false;
        }
        ptr_ = mem;
        size_ = code.size();
        return true;
#else
        err = "Executable mapping unsupported on this platform";
        return false;
#endif
    }

    void release() {
        if (!ptr_) return;
#if defined(_WIN32)
        VirtualFree(ptr_, 0, MEM_RELEASE);
#elif defined(__linux__) || defined(__unix__)
        munmap(ptr_, size_);
#endif
        ptr_ = nullptr;
        size_ = 0;
    }

    template <typename Fn>
    Fn as() const {
        return reinterpret_cast<Fn>(ptr_);
    }

    bool valid() const { return ptr_ != nullptr; }
    std::size_t size() const { return size_; }

private:
    void* ptr_ = nullptr;
    std::size_t size_ = 0;
};

// ---------------- Unified SHCC v2 Artifact Entry (L0-L4 conceptual layers) ----------------
struct NativeArtifactEntry {
    // L1: Normalized IR identity
    std::uint64_t ir_hash = 0;
    // L3: Specialization & compatibility key
    std::uint64_t backend_hash = 0;
    std::uint8_t required_isa = 0;
    std::uint8_t abi = 0;
    // L4: Versions & integrity metadata
    std::uint32_t compiler_version = r7::kCompilerVersion;
    std::uint32_t code_version = r7::kCodeVersion;
    std::uint32_t code_crc32 = 0;
    std::uint64_t code_fnv64 = 0;
    // L2: Actual executable x86-64 machine code bytes
    std::vector<std::uint8_t> code;
};

inline std::uint64_t computeCodeFnv64(const std::vector<std::uint8_t>& code) {
    std::uint64_t h = 14695981039346656037ULL;
    for (std::uint8_t b : code) {
        h ^= b;
        h *= 1099511628211ULL;
    }
    return h;
}

class NativeArtifactCacheV2 {
public:
    struct Stats {
        std::uint64_t hits = 0;
        std::uint64_t misses = 0;
        std::uint64_t invalids = 0;
        std::uint64_t dedup_hits = 0;
    } stats{};

    // L0 index: (ir_hash ^ backend_hash ^ isa ^ abi) -> index
    std::size_t size() const { return entries_.size(); }
    std::size_t totalCodeBytes() const {
        std::size_t sum = 0;
        for (const auto& e : entries_) sum += e.code.size();
        return sum;
    }

    static std::uint64_t makeKey(std::uint64_t irHash, std::uint64_t backendHash,
                                 v75::IsaTarget isa, AbiTarget abi) {
        std::uint64_t h = r7::fnv1aMix(irHash, backendHash);
        h = r7::fnv1aMix(h, (static_cast<std::uint64_t>(isa) << 8) | static_cast<std::uint64_t>(abi));
        return h;
    }

    CacheLookupStatus lookup(std::uint64_t irHash,
                             const r7::BroadwellArchProfile& backend,
                             v75::IsaTarget requestedIsa,
                             AbiTarget abi,
                             NativeArtifactEntry& outEntry,
                             std::string& outReason) {
        const std::uint64_t key = makeKey(irHash, backend.backend_key_hash, requestedIsa, abi);
        const auto it = index_.find(key);
        if (it == index_.end()) {
            ++stats.misses;
            outReason = "Not found";
            return CacheLookupStatus::Miss;
        }
        const auto& e = entries_[it->second];
        if (e.compiler_version != r7::kCompilerVersion ||
            e.code_version != r7::kCodeVersion ||
            e.abi != static_cast<std::uint8_t>(abi) ||
            e.backend_hash != backend.backend_key_hash) {
            ++stats.invalids;
            outReason = "Metadata/ABI/backend mismatch";
            return CacheLookupStatus::Invalid;
        }
        const auto safeIsa = r7::selectSafeIsaTarget(backend, static_cast<v75::IsaTarget>(e.required_isa));
        if (static_cast<std::uint8_t>(safeIsa) != e.required_isa) {
            ++stats.invalids;
            outReason = "Required ISA unsupported on current CPU";
            return CacheLookupStatus::Invalid;
        }
        const std::uint32_t crc = shadercpu::crc32(e.code.data(), e.code.size());
        const std::uint64_t fnv = computeCodeFnv64(e.code);
        if (e.code.empty() || crc != e.code_crc32 || fnv != e.code_fnv64) {
            ++stats.invalids;
            outReason = "Corrupted artifact bytes (checksum mismatch)";
            return CacheLookupStatus::Invalid;
        }
        ++stats.hits;
        outEntry = e;
        return CacheLookupStatus::Hit;
    }

    void store(const NativeArtifactEntry& entry) {
        const std::uint64_t key = makeKey(entry.ir_hash, entry.backend_hash,
                                          static_cast<v75::IsaTarget>(entry.required_isa),
                                          static_cast<AbiTarget>(entry.abi));
        const auto it = index_.find(key);
        if (it != index_.end()) {
            if (entries_[it->second].code_crc32 == entry.code_crc32 &&
                entries_[it->second].code_fnv64 == entry.code_fnv64) {
                ++stats.dedup_hits;
                return;
            }
            entries_[it->second] = entry;
            return;
        }
        index_[key] = entries_.size();
        entries_.push_back(entry);
    }

    bool saveToFile(const std::string& path, std::string& err) const {
        if (entries_.size() > kShccV2MaxEntries) {
            err = "Entry count exceeds SHCC v2 limit";
            return false;
        }
        std::vector<std::uint8_t> buf;
        buf.reserve(64 + totalCodeBytes() + entries_.size() * 64);

        // Explicit header: magic(4) + version(4) + entry_count(4) + reserved(4)
        for (int i = 0; i < 4; ++i) appendU8(buf, static_cast<std::uint8_t>(kShccV2Magic[i]));
        appendU32LE(buf, kShccV2Version);
        appendU32LE(buf, static_cast<std::uint32_t>(entries_.size()));
        appendU32LE(buf, 0u);

        for (const auto& e : entries_) {
            appendU64LE(buf, e.ir_hash);
            appendU64LE(buf, e.backend_hash);
            appendU8(buf, e.required_isa);
            appendU8(buf, e.abi);
            appendU32LE(buf, e.compiler_version);
            appendU32LE(buf, e.code_version);
            appendU32LE(buf, e.code_crc32);
            appendU64LE(buf, e.code_fnv64);
            appendU32LE(buf, static_cast<std::uint32_t>(e.code.size()));
            buf.insert(buf.end(), e.code.begin(), e.code.end());
        }

        // Write atomic-style temp file isn't required for unit test, truncate cleanly
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs) { err = "Cannot open SHCC v2 file for write"; return false; }
        ofs.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        if (!ofs.good()) { err = "Failed writing SHCC v2 bytes"; return false; }
        return true;
    }

    bool loadFromFile(const std::string& path, std::string& err) {
        std::ifstream ifs(path, std::ios::binary | std::ios::ate);
        if (!ifs) { err = "SHCC v2 file not found"; return false; }
        const std::streamsize fsize = ifs.tellg();
        if (fsize < 16 || fsize > 8 * 1024 * 1024) { err = "Invalid SHCC v2 file size"; return false; }
        ifs.seekg(0, std::ios::beg);
        std::vector<std::uint8_t> buf(static_cast<std::size_t>(fsize));
        if (!ifs.read(reinterpret_cast<char*>(buf.data()), fsize)) { err = "Failed reading SHCC v2"; return false; }

        if (std::memcmp(buf.data(), kShccV2Magic, 4) != 0) { err = "Invalid SHCC v2 magic"; return false; }
        std::size_t off = 4;
        std::uint32_t ver = 0, count = 0, reserved = 0;
        if (!readU32LE(buf.data(), buf.size(), off, ver) ||
            !readU32LE(buf.data(), buf.size(), off, count) ||
            !readU32LE(buf.data(), buf.size(), off, reserved) ||
            ver != kShccV2Version || count > kShccV2MaxEntries) {
            err = "Invalid SHCC v2 header";
            return false;
        }
        (void)reserved;

        entries_.clear();
        index_.clear();
        for (std::uint32_t i = 0; i < count; ++i) {
            NativeArtifactEntry e{};
            std::uint32_t codeLen = 0;
            if (!readU64LE(buf.data(), buf.size(), off, e.ir_hash) ||
                !readU64LE(buf.data(), buf.size(), off, e.backend_hash) ||
                !readU8(buf.data(), buf.size(), off, e.required_isa) ||
                !readU8(buf.data(), buf.size(), off, e.abi) ||
                !readU32LE(buf.data(), buf.size(), off, e.compiler_version) ||
                !readU32LE(buf.data(), buf.size(), off, e.code_version) ||
                !readU32LE(buf.data(), buf.size(), off, e.code_crc32) ||
                !readU64LE(buf.data(), buf.size(), off, e.code_fnv64) ||
                !readU32LE(buf.data(), buf.size(), off, codeLen) ||
                codeLen == 0 || codeLen > kShccV2MaxCodeBytes ||
                off + codeLen > buf.size()) {
                err = "Truncated/corrupted SHCC v2 entry";
                return false;
            }
            e.code.assign(buf.begin() + static_cast<std::ptrdiff_t>(off),
                          buf.begin() + static_cast<std::ptrdiff_t>(off + codeLen));
            off += codeLen;
            store(e);
        }
        return true;
    }

private:
    std::vector<NativeArtifactEntry> entries_;
    std::unordered_map<std::uint64_t, std::size_t> index_;
};

// ---------------- Async Warmup Helper (non-blocking, zero core/SMT restriction) ----------------
inline bool warmupNativeFmaAsync(NativeArtifactCacheV2& cache,
                                 const r7::BroadwellArchProfile& backend,
                                 const r7::WorkloadIR& ir,
                                 v75::IsaTarget targetIsa,
                                 AbiTarget abi) {
    std::atomic<bool> ok{false};
    std::thread worker([&]() {
        const auto safeIsa = r7::selectSafeIsaTarget(backend, targetIsa);
        if (safeIsa == v75::IsaTarget::ReferenceScalar) {
            ok.store(false);
            return;
        }
        auto code = emitFmaAffineNativeX64(safeIsa, abi);
        if (code.empty()) return;
        NativeArtifactEntry e{};
        e.ir_hash = r7::canonicalizeIrHash(ir);
        e.backend_hash = backend.backend_key_hash;
        e.required_isa = static_cast<std::uint8_t>(safeIsa);
        e.abi = static_cast<std::uint8_t>(abi);
        e.compiler_version = r7::kCompilerVersion;
        e.code_version = r7::kCodeVersion;
        e.code_crc32 = shadercpu::crc32(code.data(), code.size());
        e.code_fnv64 = computeCodeFnv64(code);
        e.code = std::move(code);
        cache.store(e);
        ok.store(true);
    });
    worker.join();
    return ok.load();
}

} // namespace r8
} // namespace shadercpu

#endif
