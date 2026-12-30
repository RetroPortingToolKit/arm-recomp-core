// The internal cycles of a multiply. Built once for each arm_ir.cpp.
// `--exhaustive` compares every operand with the reference (about a minute).
#include "arm_ir.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct Row {
    uint32_t rs, m_signed, m_unsigned;
};

// ARM DDI 0210C, 6.20, notes to Table 6-23. The unsigned column drops
// "or all one" (GBATEK, UMULL and UMLAL).
constexpr Row kRows[] = {
    {0x00000000u, 1, 1}, {0x0000007Fu, 1, 1}, {0x000000FFu, 1, 1},
    {0x00000100u, 2, 2}, {0x0000FFFFu, 2, 2}, {0x00010000u, 3, 3},
    {0x00FFFFFFu, 3, 3}, {0x01000000u, 4, 4}, {0x7FFFFFFFu, 4, 4},
    {0x80000000u, 4, 4}, {0xFFFFFFFFu, 1, 4}, {0xFFFFFF00u, 1, 4},
    {0xFFFFFEFFu, 2, 4}, {0xFFFF0000u, 2, 4}, {0xFFFEFFFFu, 3, 4},
    {0xFF000000u, 3, 4}, {0xFEFFFFFFu, 4, 4},
};

// The manual's wording taken bit by bit: starting at bit 31, count the bits
// that are equal. Bits [31:8] are 24 bits, [31:16] are 16, [31:24] are 8.
uint32_t reference(uint32_t rs, bool ones_count) {
    const uint32_t first = (rs >> 31) & 1u;
    if (first == 1u && !ones_count) return 4;
    uint32_t equal = 1;
    while (equal < 32 && ((rs >> (31u - equal)) & 1u) == first) ++equal;
    if (equal >= 24) return 1;
    if (equal >= 16) return 2;
    if (equal >= 8) return 3;
    return 4;
}

unsigned long long checked = 0;

void expect(uint32_t rs, bool ones_count, uint32_t extra, uint32_t want) {
    ++checked;
    const uint32_t got = armv4t::mul_wait_cycles(rs, ones_count, extra);
    if (got == want) return;
    std::fprintf(stderr, "FAIL: rs=%08X signed=%d extra=%u: got %u, want %u\n",
                 rs, ones_count, extra, got, want);
    std::exit(1);
}

void against_reference(uint32_t rs) {
    expect(rs, true, 0, reference(rs, true));
    expect(rs, false, 0, reference(rs, false));
}

}  // namespace

int main(int argc, char** argv) {
    static_assert(noexcept(armv4t::mul_wait_cycles(0u, true, 0u)));
    for (const Row& row : kRows) {
        for (uint32_t extra = 0; extra <= 2; ++extra) {
            expect(row.rs, true, extra, row.m_signed + extra);
            expect(row.rs, false, extra, row.m_unsigned + extra);
        }
        // The reference has to agree with the table as well.
        expect(row.rs, true, 0, reference(row.rs, true));
        expect(row.rs, false, 0, reference(row.rs, false));
    }

    if (argc > 1 && std::strcmp(argv[1], "--exhaustive") == 0) {
        uint32_t rs = 0;
        do {
            against_reference(rs);
        } while (++rs != 0);
    } else {
        // Every upper half with lower halves on both sides of each byte edge,
        // and every lower half under the upper halves that end early.
        for (uint32_t half = 0; half <= 0xFFFFu; ++half) {
            for (uint32_t low : {0x0000u, 0x0001u, 0x00FFu, 0x0100u, 0x7FFFu,
                                 0x8000u, 0xFEFFu, 0xFF00u, 0xFFFFu})
                against_reference(half << 16 | low);
            for (uint32_t high : {0x0000u, 0x00FFu, 0xFF00u, 0xFFFFu})
                against_reference(high << 16 | half);
        }
    }
    std::printf("%llu multiply waits checked\n", checked);
    return 0;
}
