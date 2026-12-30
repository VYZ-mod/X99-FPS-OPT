#include "../core/shadercpu_v8_abi_trainer.hpp"
#include "../core/shadercpu_v8_aot_builder.hpp"
#include "../core/shadercpu_v8_shcp5_loader.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

int main() {
    using namespace shadercpu::v8;

    // 1. Train & save jogo_abi.pgo
    AbiBoundaryTrainer trainer;
    trainer.reset(0x06u, 0x4Fu); // Broadwell-EP
    trainer.recordApiCall(ApiBoundaryId::D3D11_Map, 256u, 4u, 400ULL, 10u, 1000u, 3u);
    trainer.recordApiCall(ApiBoundaryId::D3D11_Map, 256u, 4u, 410ULL, 10u, 1050u, 3u);
    trainer.recordApiCall(ApiBoundaryId::D3D11_UpdateSubresource, 1024u, 0u, 850ULL, 10u, 1400u, 5u);
    trainer.recordApiCall(ApiBoundaryId::D3D11_VSSetConstantBuffers, 256u, 0u, 220ULL, 10u, 1700u, 2u);
    trainer.recordApiCall(ApiBoundaryId::Kernel32_WaitForSingleObj, 0u, 0u, 900ULL, 11u, 14500u, 15u);
    trainer.recordApiCall(ApiBoundaryId::DXGI_Present, 0u, 0u, 1600ULL, 10u, 16600u, 20u);
    trainer.recordBufferCopy(BufferBottleneckKind::BoneMatrices4x4, 16384u, true, 4000ULL);
    trainer.recordBufferCopy(BufferBottleneckKind::VertexDynamic, 131072u, true, 28000ULL);

    const AbiPgoProfile prof = trainer.finalize(600u);
    assert(prof.total_calls == 6u);
    assert(prof.total_frames == 1u);
    assert(prof.sequences.size() == 5u);
    assert(prof.bottlenecks.size() == 2u);
    assert(!prof.thread_timings.empty());

    const std::string pgoPath = "/tmp/test_jogo_abi.pgo";
    const std::string shcp5Path = "/tmp/test_jogo_broadwell.shcp5";
    std::string err;
    assert(saveAbiPgoFile(pgoPath, prof, err));

    AbiPgoProfile reloaded;
    assert(loadAbiPgoFile(pgoPath, reloaded, err));
    assert(reloaded.sequences.size() == prof.sequences.size());
    assert(reloaded.bottlenecks.size() == prof.bottlenecks.size());
    assert(reloaded.cpu_model == 0x4Fu);

    // 2. Compile offline Broadwell-EP SHCP_V5 bundle
    const Shcp5Bundle bundle = buildShcp5FromAbiPgo(reloaded);
    assert(bundle.header.version == kShcp5Version);
    assert(bundle.header.dsb_align == 32u);
    assert(bundle.header.cache_line_align == 64u);
    assert(bundle.header.fma_latency_cycles == 5u);
    assert((bundle.code.size() % 64u) == 0u);
    for (const auto& e : bundle.entries) {
        assert((e.code_offset % 32u) == 0u);
    }
    assert(saveShcp5File(shcp5Path, bundle, err));

    // 3. Load into W^X executable memory, warm cache lines, and execute real x86-64 stubs
    Shcp5RuntimeLoader loader;
    assert(loader.loadFromFile(shcp5Path, err, 0x1u));
    assert(loader.isLoaded());
    assert(loader.warmedBytes() == bundle.code.size());

    bool sawThunk = false, sawNt = false, sawFma = false, sawSpin = false;
    for (const auto& e : bundle.entries) {
        std::uint32_t out = 0;
        assert(loader.executeByHash(e.hash64, out));
        const auto kind = static_cast<Shcp5EntryKind>(e.kind);
        if (kind == Shcp5EntryKind::StagingThunk) {
            assert(out == e.buffer_bytes);
            sawThunk = true;
        } else if (kind == Shcp5EntryKind::StreamCopyNtKernel) {
            assert(out == 1u);
            sawNt = true;
        } else if (kind == Shcp5EntryKind::SkinMatrixFmaKernel) {
            assert(out == 5u);
            sawFma = true;
        } else if (kind == Shcp5EntryKind::SpinYieldRoutine) {
            assert(out == e.pause_iters);
            sawSpin = true;
        }
    }
    assert(sawThunk && sawNt && sawFma && sawSpin);

    // 4. Test non-temporal streaming copy (128 KB aligned)
    const std::size_t nBytes = 128u * 1024u;
    alignas(32) static std::uint8_t src[nBytes];
    alignas(32) static std::uint8_t dst[nBytes];
    for (std::size_t i = 0; i < nBytes; ++i) src[i] = static_cast<std::uint8_t>((i * 37u + 13u) & 0xFFu);
    std::memset(dst, 0, nBytes);
    streamCopyNonTemporal(dst, src, nBytes);
    assert(std::memcmp(dst, src, nBytes) == 0);

    // 5. Test 4x4 matrix skinning (AVX2/FMA3 or scalar fallback)
    std::vector<float> mA(32u, 2.0f), mB(32u, 6.0f), mOut(32u, 0.0f);
    skinMatrices4x4Broadwell(mOut.data(), mA.data(), mB.data(), 0.25f, 2u);
    for (float v : mOut) {
        assert(std::fabs(v - 5.0f) < 1e-5f);
    }

    // 6. Test hybrid spin-yield
    int tries = 0;
    const bool ready = hybridSpinYield(32u, [&]() { return ++tries >= 5; });
    assert(ready && tries == 5);

    std::remove(pgoPath.c_str());
    std::remove(shcp5Path.c_str());
    std::puts("PASS: v8 ABI PGO + Broadwell-EP SHCP_V5 (DSB 32B / VMOVNTDQ / FMA3 5c / Spin-Yield / W^X Loader)");
    return 0;
}
