#include "../core/shadercpu_r16_inline_hook.hpp"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

int main() {
    using namespace shadercpu::r16;

    // 1. Standard Windows x64 prologue:
    //    48 89 5C 24 08  (mov [rsp+8], rbx)     -> 5 bytes
    //    48 89 74 24 10  (mov [rsp+16], rsi)    -> 5 bytes
    //    57              (push rdi)             -> 1 byte
    //    48 83 EC 20     (sub rsp, 0x20)        -> 4 bytes  (total = 15 >= 14)
    static const std::uint8_t kWin64Prologue[] = {
        0x48, 0x89, 0x5C, 0x24, 0x08,
        0x48, 0x89, 0x74, 0x24, 0x10,
        0x57,
        0x48, 0x83, 0xEC, 0x20
    };
    assert(decodeSafePrologueInsnLen(kWin64Prologue) == 5u);
    assert(decodeSafePrologueInsnLen(kWin64Prologue + 5) == 5u);
    assert(decodeSafePrologueInsnLen(kWin64Prologue + 10) == 1u);
    assert(decodeSafePrologueInsnLen(kWin64Prologue + 11) == 4u);
    assert(computeSafeStolenLength(kWin64Prologue, 14u) == 15u);

    // 2. RIP-relative instruction MUST be rejected safely (returns 0 -> falls back to IAT)
    static const std::uint8_t kRipRel[] = { 0x48, 0x8B, 0x05, 0x10, 0x00, 0x00, 0x00 };
    assert(decodeSafePrologueInsnLen(kRipRel) == 0u);
    assert(computeSafeStolenLength(kRipRel, 14u) == 0u);

    // 3. 14-byte absolute indirect jump encoding check
    std::uint8_t jmp[14]{};
    const std::uintptr_t fakeAddr = 0x00007FF812345678ULL;
    writeAbsJmp64(jmp, fakeAddr);
    assert(jmp[0] == 0xFF && jmp[1] == 0x25);
    assert(jmp[2] == 0 && jmp[3] == 0 && jmp[4] == 0 && jmp[5] == 0);
    std::uint64_t decoded = 0;
    std::memcpy(&decoded, jmp + 6, sizeof(decoded));
    assert(decoded == fakeAddr);

    std::puts("PASS: R16.2 Inline Hook Engine (x64 prologue decoder / RIP-rel safety / 14B abs JMP)");
    return 0;
}
