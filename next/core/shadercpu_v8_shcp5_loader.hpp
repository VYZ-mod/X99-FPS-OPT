#ifndef SHADERCPU_V8_SHCP5_LOADER_HPP
#define SHADERCPU_V8_SHCP5_LOADER_HPP

// ShaderCPU v8.0 / R15 — Layer 3: Instant SHCP_V5 Loader & Left-Ring (R2PCIe) L3 Warmer
//   - Maps jogo_broadwell.shcp5 into 64-byte aligned executable memory with strict W^X:
//       Windows: VirtualAlloc(PAGE_READWRITE) -> copy -> VirtualProtect(PAGE_EXECUTE_READ)
//       Linux:   mmap(PROT_READ|PROT_WRITE)   -> copy -> mprotect(PROT_READ|PROT_EXEC)
//   - Warms every 64-byte cache line into the L3 slice of the Left Ring (R2PCIe) core mask
//     produced by the D3D12 Fence probe (X99_R2PCIE_MAP.txt).
//   - O(1) open-addressing 64-bit hash table for direct jump/dispatch to pre-compiled
//     Broadwell-EP thunks and spin-yield routines.

#include "shadercpu_v8_aot_builder.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <sys/mman.h>
#  include <unistd.h>
#endif

#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
#  include <xmmintrin.h>
#endif

namespace shadercpu {
namespace v8 {

class Shcp5RuntimeLoader {
public:
    using ThunkFn = std::uint32_t(*)();

    Shcp5RuntimeLoader() = default;
    ~Shcp5RuntimeLoader() { unload(); }

    Shcp5RuntimeLoader(const Shcp5RuntimeLoader&) = delete;
    Shcp5RuntimeLoader& operator=(const Shcp5RuntimeLoader&) = delete;

    bool loadFromFile(const std::string& path, std::string& errOut, std::uint64_t leftRingAffinityMask = 0) {
        Shcp5Bundle bundle;
        if (!loadShcp5File(path, bundle, errOut)) return false;
        return loadBundle(bundle, errOut, leftRingAffinityMask);
    }

    bool loadBundle(const Shcp5Bundle& bundle, std::string& errOut, std::uint64_t leftRingAffinityMask = 0) {
        unload();
        if (bundle.code.empty()) {
            errOut = "SHCP_V5 code blob is empty";
            return false;
        }
        // Validate every entry stays inside code bounds and is 32B DSB-aligned.
        for (const auto& e : bundle.entries) {
            if ((e.code_offset % kDsbAlignBytes) != 0u ||
                static_cast<std::size_t>(e.code_offset) + e.code_size > bundle.code.size()) {
                errOut = "SHCP_V5 entry alignment or bounds check failed";
                return false;
            }
        }

        const std::size_t allocBytes = ((bundle.code.size() + 4095u) / 4096u) * 4096u;
        void* mem = nullptr;
#ifdef _WIN32
        mem = VirtualAlloc(nullptr, allocBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!mem) { errOut = "VirtualAlloc(PAGE_READWRITE) failed for SHCP_V5"; return false; }
        std::memcpy(mem, bundle.code.data(), bundle.code.size());
        DWORD oldProt = 0;
        if (!VirtualProtect(mem, allocBytes, PAGE_EXECUTE_READ, &oldProt)) {
            VirtualFree(mem, 0, MEM_RELEASE);
            errOut = "VirtualProtect(PAGE_EXECUTE_READ) failed for SHCP_V5";
            return false;
        }
        FlushInstructionCache(GetCurrentProcess(), mem, bundle.code.size());
#else
        mem = mmap(nullptr, allocBytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem == MAP_FAILED) { errOut = "mmap(RW) failed for SHCP_V5"; return false; }
        std::memcpy(mem, bundle.code.data(), bundle.code.size());
        if (mprotect(mem, allocBytes, PROT_READ | PROT_EXEC) != 0) {
            munmap(mem, allocBytes);
            errOut = "mprotect(RX) failed for SHCP_V5";
            return false;
        }
#endif
        execBase_ = static_cast<std::uint8_t*>(mem);
        allocSize_ = allocBytes;
        codeSize_ = bundle.code.size();
        header_ = bundle.header;
        entries_ = bundle.entries;

        buildHashTable();
        warmIntoLeftRingL3(leftRingAffinityMask);
        loaded_ = true;
        return true;
    }

    void unload() {
        if (execBase_) {
#ifdef _WIN32
            VirtualFree(execBase_, 0, MEM_RELEASE);
#else
            munmap(execBase_, allocSize_);
#endif
            execBase_ = nullptr;
        }
        allocSize_ = 0;
        codeSize_ = 0;
        entries_.clear();
        hashTable_.clear();
        loaded_ = false;
        warmedBytes_ = 0;
    }

    bool isLoaded() const { return loaded_; }
    const Shcp5FileHeader& header() const { return header_; }
    std::size_t warmedBytes() const { return warmedBytes_; }
    std::size_t entryCount() const { return entries_.size(); }
    std::uint64_t lastWarmAffinityMask() const { return lastWarmMask_; }

    const Shcp5DispatchEntry* findByHash(std::uint64_t hash64) const {
        if (!loaded_ || hashTable_.empty()) return nullptr;
        const std::size_t mask = hashTable_.size() - 1u;
        std::size_t idx = static_cast<std::size_t>(hash64) & mask;
        for (std::size_t probe = 0; probe < hashTable_.size(); ++probe) {
            const std::uint32_t slot = hashTable_[idx];
            if (slot == kEmptySlot) return nullptr;
            if (entries_[slot].hash64 == hash64) return &entries_[slot];
            idx = (idx + 1u) & mask;
        }
        return nullptr;
    }

    // Direct jump/call to the pre-compiled Broadwell-EP thunk/routine matching hash64.
    bool executeByHash(std::uint64_t hash64, std::uint32_t& outResult) const {
        const Shcp5DispatchEntry* e = findByHash(hash64);
        if (!e || !execBase_) return false;
#if defined(__x86_64__) || defined(_M_X64)
        auto fn = reinterpret_cast<ThunkFn>(execBase_ + e->code_offset);
        outResult = fn();
        return true;
#else
        outResult = (e->kind == static_cast<std::uint16_t>(Shcp5EntryKind::StagingThunk))
            ? e->buffer_bytes
            : e->pause_iters;
        return true;
#endif
    }

    void warmIntoLeftRingL3(std::uint64_t leftRingAffinityMask) {
        if (!execBase_ || codeSize_ == 0) return;
        lastWarmMask_ = leftRingAffinityMask;
#ifdef _WIN32
        DWORD_PTR prevMask = 0;
        const bool pinned = (leftRingAffinityMask != 0u) &&
            ((prevMask = SetThreadAffinityMask(GetCurrentThread(),
                                               static_cast<DWORD_PTR>(leftRingAffinityMask))) != 0);
#endif
        volatile std::uint8_t sink = 0;
        for (std::size_t off = 0; off < codeSize_; off += kCacheLineBytes) {
            const std::uint8_t* line = execBase_ + off;
#if (defined(__x86_64__) || defined(_M_X64)) && !defined(SHADERCPU_PORTABLE_SCALAR) && !defined(SHADERCPU_NO_SSE_INTRINSICS)
            _mm_prefetch(reinterpret_cast<const char*>(line), _MM_HINT_T0);
#endif
            sink = static_cast<std::uint8_t>(sink ^ *line);
        }
        (void)sink;
        warmedBytes_ = codeSize_;
#ifdef _WIN32
        if (pinned) SetThreadAffinityMask(GetCurrentThread(), prevMask);
#endif
    }

private:
    static constexpr std::uint32_t kEmptySlot = 0xFFFFFFFFu;

    void buildHashTable() {
        std::size_t cap = 16u;
        while (cap < entries_.size() * 2u) cap <<= 1u;
        hashTable_.assign(cap, kEmptySlot);
        const std::size_t mask = cap - 1u;
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(entries_.size()); ++i) {
            std::size_t idx = static_cast<std::size_t>(entries_[i].hash64) & mask;
            while (hashTable_[idx] != kEmptySlot) idx = (idx + 1u) & mask;
            hashTable_[idx] = i;
        }
    }

    std::uint8_t* execBase_ = nullptr;
    std::size_t allocSize_ = 0;
    std::size_t codeSize_ = 0;
    std::size_t warmedBytes_ = 0;
    std::uint64_t lastWarmMask_ = 0;
    bool loaded_ = false;
    Shcp5FileHeader header_{};
    std::vector<Shcp5DispatchEntry> entries_;
    std::vector<std::uint32_t> hashTable_;
};

} // namespace v8
} // namespace shadercpu

#endif // SHADERCPU_V8_SHCP5_LOADER_HPP
