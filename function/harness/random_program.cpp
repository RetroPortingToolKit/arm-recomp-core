// SPDX-License-Identifier: MIT
#include "random_program.h"

#include <algorithm>

#include "arm_decode.h"
#include "thumb_decode.h"

namespace arm_function {
namespace {

struct Random {
    uint64_t state;
    uint32_t next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return uint32_t(state >> 33);
    }
    uint32_t below(uint32_t n) { return uint32_t(uint64_t(next() & 0x7fffffffu) * n >> 31); }
    bool one_in(uint32_t n) { return below(n) == 0; }
};

class Maker {
public:
    Maker(Arch arch, uint64_t seed, uint32_t base) : v5_(arch == Arch::V5TE), random_{seed * 2 + 1}, base_(base) {}

    // Functions call each other, so the addresses come first: each pass writes
    // the same shapes, and the second one knows where everything is.
    void make(unsigned count, uint64_t seed) {
        for (int pass = 0; pass < 2; ++pass) {
            random_.state = seed * 2 + 1;
            bytes_.clear();
            known_ = starts_;
            starts_.clear();
            for (unsigned k = 0; k < count; ++k) {
                while (bytes_.size() & 3) half(0x46c0);
                const bool thumb = random_.one_in(2);
                starts_.push_back(at() | (thumb ? 1u : 0u));
                thumb ? thumb_function() : arm_function_();
            }
        }
    }
    std::vector<uint8_t> bytes_;
    std::vector<Entry> starts_;

private:
    uint32_t at() const { return base_ + uint32_t(bytes_.size()); }
    void half(uint32_t v) { bytes_.push_back(uint8_t(v)); bytes_.push_back(uint8_t(v >> 8)); }
    void word(uint32_t v) { half(v & 0xffffu); half(v >> 16); }
    void patch(uint32_t address, uint32_t v, unsigned size) {
        for (unsigned k = 0; k < size; ++k) bytes_[address - base_ + k] = uint8_t(v >> 8 * k);
    }
    uint32_t get(uint32_t address, unsigned size) const {
        uint32_t v = 0;
        for (unsigned k = 0; k < size; ++k) v |= uint32_t(bytes_[address - base_ + k]) << 8 * k;
        return v;
    }
    Entry some_function(bool thumb) {
        for (int k = 0; k < 40 && !known_.empty(); ++k) {
            const Entry e = known_[random_.below(uint32_t(known_.size()))];
            if ((e & 1u) == uint32_t(thumb)) return e;
        }
        return thumb ? at() | 1u : at();
    }

    uint32_t low() { return random_.below(8); }
    // Mostly not the stack pointer and link register, or no trial gets far.
    uint32_t to() { return random_.one_in(24) ? 13 + random_.below(2) : random_.below(13); }
    uint32_t from() { return random_.one_in(24) ? 15 : random_.one_in(8) ? 13 + random_.below(2) : random_.below(13); }
    uint32_t when() { return random_.one_in(3) ? random_.below(14) : 14; }

    // ---- ARM ------------------------------------------------------------------

    uint32_t operand() {
        if (random_.one_in(2)) return 1u << 25 | (random_.one_in(2) ? random_.below(256) : random_.below(0x1000));
        const uint32_t type = random_.below(4) << 5, rm = from();
        if (random_.one_in(4)) return random_.below(13) << 8 | type | 1u << 4 | rm;
        return (random_.one_in(3) ? 0 : random_.below(32)) << 7 | type | rm;
    }
    uint32_t arm_word() {
        const uint32_t c = when() << 28, r = random_.next();
        switch (random_.below(20)) {
            case 0: case 1: case 2: case 3: case 4: case 5: {
                const uint32_t op = random_.below(16);
                const bool test = op >= 8 && op < 12;
                return c | op << 21 | (test || random_.one_in(3) ? 1u << 20 : 0) | from() << 16 | (test ? 0 : to() << 12) | operand();
            }
            case 6: return c | random_.below(4) << 20 | to() << 16 | random_.below(13) << 12 | random_.below(13) << 8 | 0x90 | random_.below(13);
            case 7: return c | 1u << 23 | random_.below(8) << 20 | to() << 16 | to() << 12 | random_.below(13) << 8 | 0x90 | random_.below(13);
            case 8:
                if (!v5_) return c | 0x03a00000u | to() << 12 | (r & 0xfffu);
                switch (random_.below(3)) {
                    case 0: return c | 0x016f0f10u | to() << 12 | random_.below(13);
                    case 1: return c | 0x01000050u | random_.below(4) << 21 | random_.below(13) << 16 | to() << 12 | random_.below(13);
                    default: return c | 0x01000080u | random_.below(4) << 21 | to() << 16 | random_.below(13) << 12 |
                                    random_.below(13) << 8 | random_.below(4) << 5 | random_.below(13);
                }
            case 9: case 10: case 11: case 12: {
                const uint32_t offset = random_.one_in(3)
                    ? 1u << 25 | (random_.one_in(2) ? 0 : random_.below(32)) << 7 | random_.below(4) << 5 | random_.below(15)
                    : random_.one_in(2) ? random_.below(64) << 2 : random_.below(0x1000);
                return c | 1u << 26 | random_.below(32) << 20 | from() << 16 | to() << 12 | offset;
            }
            case 13: case 14: {
                const uint32_t kind = 1 + random_.below(3), load = kind == 1 || !v5_ ? random_.below(2) : random_.below(3) != 0;
                const uint32_t w = kind != 1 && !v5_ ? 1u : load;
                const uint32_t offset = random_.one_in(3) ? random_.below(15) : 1u << 22 | random_.below(16) << 8 | random_.below(16);
                return c | random_.below(16) << 21 | w << 20 | (offset & 0x400f0fu) | 0x90 | kind << 5 | from() << 16 | to() << 12;
            }
            case 15: case 16: {
                const uint32_t list = random_.one_in(3) ? r & 0x5fffu : (r & r >> 8) & 0x1fffu;
                return c | 1u << 27 | random_.below(4) << 23 | (random_.one_in(16) ? 1u << 22 : 0) | random_.below(4) << 20 |
                       (random_.one_in(2) ? 13 : random_.below(13)) << 16 | (list ? list : 1u);
            }
            case 17: return c | 0x01000090u | random_.below(2) << 22 | random_.below(13) << 16 | to() << 12 | random_.below(13);
            case 18:
                switch (random_.below(5)) {
                    case 0: return c | 0x010f0000u | random_.below(2) << 22 | to() << 12;
                    case 1: return c | 0x0128f000u | random_.below(13);
                    case 2: {       // MSR CPSR_c: the interrupt masks, and modes with registers of their own
                        constexpr uint32_t modes[] = {0x1f, 0x1f, 0x13, 0x12, 0x11, 0x17};
                        return c | 0x0321f000u | modes[random_.below(6)] | (r & 0xc0u);
                    }
                    case 3: return c | 0x0120f000u | random_.below(2) << 22 | random_.below(16) << 16 | random_.below(13);
                    default: return c | 0x0e000010u | (r & 0x00ef0fefu) | to() << 12;
                }
            default: return v5_ && random_.one_in(3) ? 0xf5d0f000u | random_.below(13) << 16 | (r & 0xfffu)
                                                     : c | 0x059f0000u | to() << 12 | random_.below(64) << 2;
        }
    }
    void arm_plain() {
        for (;;) {
            const uint32_t w = arm_word();
            const auto i = armv4t::ArmDecoder::decode(w, at());
            if (i.is_undefined || i.is_branch || i.is_pc_writing || i.op == armv4t::IrOp::SWI) continue;
            word(w);
            return;
        }
    }
    void arm_branch(uint32_t c, uint32_t link, uint32_t target) {
        word(c << 28 | 5u << 25 | link << 24 | ((target - at() - 8) >> 2 & 0xffffffu));
    }

    struct Fix { uint32_t at; unsigned block; int kind; };

    void arm_function_() {
        const bool framed = random_.below(4) != 0;
        const unsigned blocks = 1 + random_.below(8);
        std::vector<uint32_t> where;
        std::vector<Fix> fixes;
        if (framed) word(0xe92d40f0u);
        const uint32_t leave = framed ? 0x08bd80f0u : 0x012fff1eu;
        for (unsigned b = 0; b < blocks; ++b) {
            where.push_back(at());
            for (unsigned n = random_.one_in(8) ? 30 + random_.below(30) : random_.below(12); n--;) arm_plain();
            const uint32_t c = random_.one_in(2) ? random_.below(14) : 14;
            auto to_block = [&](uint32_t cond, unsigned target) { fixes.push_back({at(), target, 0}); word(cond << 28 | 5u << 25); };
            switch (random_.below(14)) {
                case 0: case 1: case 2: to_block(random_.below(14), random_.below(blocks)); break;
                case 3: word(0xe2500001u | random_.below(8) * 0x11000u); to_block(1, random_.below(b + 1)); break;
                case 4: case 5: if (framed) arm_branch(c, 1, some_function(false)); break;
                case 6:
                    if (framed && v5_ && random_.one_in(2)) {
                        const uint32_t to = some_function(true) & ~1u, off = to - at() - 8;
                        word(0xfa000000u | (off >> 1 & 1u) << 24 | (off >> 2 & 0xffffffu));
                    } else if (framed && v5_) word(c << 28 | 0x012fff30u | random_.below(13));
                    break;
                case 7: if (framed) { word(0xe1a0e00fu); word(0xe12fff10u | random_.below(13)); } break;    // mov lr, pc; bx
                case 8: word(random_.below(14) << 28 | leave); break;
                case 9: word(c << 28 | 0x0f000000u | random_.below(0x1000)); break;
                case 10: case 11: {
                    const unsigned cases = 2 + random_.below(5), r = random_.below(13);
                    word(0xe3500000u | r << 16 | (cases - 1));
                    word(0x908ff100u | r);
                    for (unsigned k = 0; k <= cases; ++k) to_block(14, random_.below(blocks));
                    break;
                }
                case 12: if (random_.one_in(4)) word(0xe7f000f0u); break;
                default: break;
            }
        }
        switch (random_.below(framed ? 3 : 4)) {
            case 0: if (framed) { word(0xe8bd40f0u); word(0xe12fff1eu); } else word(0xe1a0f00eu); break;
            case 1: if (framed) word(0xe8bd40f0u); arm_branch(14, 0, some_function(false)); break;
            default: word(14u << 28 | leave); break;
        }
        for (const Fix& f : fixes) patch(f.at, get(f.at, 4) | ((where[f.block] - f.at - 8) >> 2 & 0xffffffu), 4);
        for (unsigned n = random_.below(16); n--;) word(random_.next() * 2);
    }

    // ---- Thumb ------------------------------------------------------------------

    void thumb_plain() {
        for (;;) {
            const uint32_t h = random_.next() & 0xffffu;
            const auto i = armv4t::ThumbDecoder::decode(uint16_t(h), at());
            if (i.is_undefined || i.is_branch || i.is_pc_writing || i.op == armv4t::IrOp::SWI) continue;
            const bool high = (h & 0xfc00u) == 0x4400u && ((h & 7u) | (h >> 4 & 8u)) >= 13;
            const bool stack = (h & 0xff00u) == 0xb000u || (h & 0xf600u) == 0xb400u;
            if ((high || stack) && !random_.one_in(12)) continue;
            half(h);
            return;
        }
    }
    void thumb_call(Entry to) {
        const uint32_t off = (to & ~1u) - at() - 4;
        if (to & 1u) { half(0xf000u | (off >> 12 & 0x7ffu)); half(0xf800u | (off >> 1 & 0x7ffu)); return; }
        const uint32_t aligned = off + (at() & 2u);     // the target of BLX is a multiple of 4
        half(0xf000u | (aligned >> 12 & 0x7ffu));
        half(0xe800u | (aligned >> 1 & 0x7feu));
    }

    void thumb_function() {
        const bool framed = random_.below(4) != 0;
        const unsigned blocks = 1 + random_.below(8);
        std::vector<uint32_t> where;
        std::vector<Fix> fixes;
        if (framed) half(0xb5f0);
        for (unsigned b = 0; b < blocks; ++b) {
            where.push_back(at());
            for (unsigned n = random_.one_in(8) ? 30 + random_.below(30) : random_.below(12); n--;) thumb_plain();
            auto to_block = [&](uint32_t cond) { fixes.push_back({at(), random_.below(blocks), 1}); half(0xd000u | cond << 8); };
            switch (random_.below(14)) {
                case 0: case 1: case 2: to_block(random_.below(14)); break;
                case 3: half(0x3801u | low() << 8); fixes.push_back({at(), random_.below(b + 1), 1}); half(0xd100u); break;
                case 4: case 5: if (framed) thumb_call(some_function(true)); break;
                case 6: if (framed && v5_) { if (random_.one_in(2)) thumb_call(some_function(false)); else half(0x4780u | random_.below(13) << 3); } break;
                case 7: fixes.push_back({at(), random_.below(blocks), 2}); half(0xe000u); break;
                case 8:
                    half(0xd001u | random_.below(14) << 8);     // over the return
                    if (framed && v5_) { half(0xbdf0u); half(0x46c0u); }
                    else if (framed) { half(0xbcf0u); half(0xbd00u); }
                    else { half(0x4770u); half(0x46c0u); }
                    break;
                case 9: half(0xdf00u | random_.below(256)); break;
                case 10: case 11: {
                    const unsigned cases = 2 + random_.below(5), n = low(), d = low();
                    half(0x2800u | n << 8 | (cases - 1));
                    to_block(8);
                    half(0x1800u | n << 6 | n << 3 | d);
                    half(0x4478u | d);
                    half(0x8880u | d << 3 | d);
                    half(0x4478u | d);
                    half(0x4700u | d << 3);
                    const uint32_t table = at();
                    for (unsigned k = 0; k < cases; ++k) { fixes.push_back({at(), random_.below(blocks), int(table)}); half(0); }
                    break;
                }
                default: break;
            }
        }
        if (framed && v5_) half(0xbdf0u);
        else if (framed) { half(0xbcf0u); half(0xbc08u); half(0x4718u); }
        else half(0x4770u);
        for (const Fix& f : fixes) {
            const int32_t off = int32_t(where[f.block] - f.at - 4) >> 1;
            uint32_t v = get(f.at, 2);
            if (f.kind == 1) {
                // Too far for a conditional branch: to itself, which is a loop too.
                v |= uint32_t(off >= -128 && off < 128 ? off : -2) & 0xffu;
            } else if (f.kind == 2) v |= uint32_t(off) & 0x7ffu;
            else v = ((where[f.block] - uint32_t(f.kind)) | 1u) & 0xffffu;
            patch(f.at, v, 2);
        }
        while (bytes_.size() & 3) half(0x46c0);
        for (unsigned n = random_.below(16); n--;) word(random_.next() * 2);
    }

    const bool v5_;
    Random random_;
    const uint32_t base_;
    std::vector<Entry> known_;
};

}  // namespace

std::vector<Program> random_programs(Arch arch, uint64_t seed, unsigned functions) {
    std::vector<Program> out;
    // Exception vectors, and handlers that return as handlers do.
    Program vectors;
    vectors.name = "vectors";
    auto put = [&](uint32_t w) { for (int k = 0; k < 4; ++k) vectors.bytes.push_back(uint8_t(w >> 8 * k)); };
    for (uint32_t k = 0; k < 8; ++k) put(0xea000000u | (k == 6 ? (0x40u - 0x18u - 8u) >> 2 : (0x20u - 4u * k - 8u) >> 2 & 0xffffffu));
    put(0xe92d500fu);   // 20: push {r0-r3, r12, lr}
    put(0xe3a00001u);   // 24: mov r0, #1
    put(0xe0800001u);   // 28: add r0, r0, r1
    put(0xe8fd900fu);   // 2c: ldm sp!, {r0-r3, r12, pc}^
    for (int k = 0; k < 4; ++k) put(0xe1a00000u);
    put(0xe92d500fu);   // 40: push {r0-r3, r12, lr}
    put(0xe59f0010u);   // 44: ldr r0, [pc, #16]
    put(0xe59fe010u);   // 48: ldr lr, [pc, #16]
    put(0xe12fff10u);   // 4c: bx r0
    put(0xe8bd500fu);   // 50: pop {r0-r3, r12, lr}
    put(0xe25ef004u);   // 54: subs pc, lr, #4
    put(0xe1a00000u);   // 58: nop
    put(0x00000064u);   // 5c: the handler proper
    put(0x00000050u);   // 60: and where it returns
    put(0xe3500000u);   // 64: cmp r0, #0
    put(0x12811001u);   // 68: addne r1, r1, #1
    put(0xe12fff1eu);   // 6c: bx lr
    vectors.roots = {0, 8, 0x18};
    out.push_back(std::move(vectors));
    // Two programs share their addresses, as overlays do. The first program calls
    // neither by name; it gets there with addresses in registers.
    const uint32_t bases[] = {0x02000000u, 0x02100000u, 0x02100000u};
    const char* names[] = {"plain", "overlay a", "overlay b"};
    const unsigned sizes[] = {functions, functions / 3, functions / 6};     // the second overlay ends before the first
    for (int k = 0; k < 3; ++k) {
        Maker maker(arch, seed + unsigned(k), bases[k]);
        maker.make(sizes[k], seed * 7919 + unsigned(k));
        Program p;
        p.name = names[k];
        p.base = bases[k];
        p.bytes = std::move(maker.bytes_);
        p.roots = maker.starts_;
        out.push_back(std::move(p));
    }
    // Two small overlays with functions at the same addresses, and a program that
    // calls overlays by name: where both of two have a function, and where only
    // one of them has. Each address is called and jumped to.
    std::vector<uint32_t> to;
    for (uint32_t k = 0; k < 2; ++k) {
        Program twin;
        twin.name = k ? "twin b" : "twin a";
        twin.base = 0x02200000u;
        for (uint32_t n = 0; n < 4; ++n) {
            const uint32_t at = twin.base + uint32_t(twin.bytes.size());
            twin.roots.push_back(at);
            if (!k) to.push_back(at);
            for (uint32_t w : {0xe2800001u + n * 2 + k,     // add r0, r0, #1 and so on
                               0xe0201002u,                 // eor r1, r0, r2
                               0xe12fff1eu})                // bx lr
                for (int b = 0; b < 4; ++b) twin.bytes.push_back(uint8_t(w >> 8 * b));
        }
        out.push_back(std::move(twin));
    }
    Program caller;
    caller.name = "caller";
    caller.base = 0x02300000u;
    for (const Program* p : {&out[2], &out[3]})
        for (size_t k = 0, taken = 0; k < p->roots.size() && taken < 8; ++k)
            if (!(p->roots[k] & 1u) && std::find(to.begin(), to.end(), p->roots[k]) == to.end()) { to.push_back(p->roots[k]); ++taken; }
    const auto word = [&](uint32_t w) { for (int b = 0; b < 4; ++b) caller.bytes.push_back(uint8_t(w >> 8 * b)); };
    const auto branch = [&](uint32_t op, uint32_t target) {
        word(op | ((target - (caller.base + uint32_t(caller.bytes.size())) - 8) >> 2 & 0xffffffu));
    };
    for (uint32_t target : to) {
        caller.roots.push_back(caller.base + uint32_t(caller.bytes.size()));
        word(0xe92d4010u);          // push {r4, lr}
        branch(0xeb000000u, target);
        word(0xe2844001u);          // add r4, r4, #1
        branch(0xeb000000u, target);
        branch(0xeb000000u, to[0]);
        word(0xe8bd4010u);          // pop {r4, lr}
        word(0xe12fff1eu);          // bx lr
        // The first way to a function goes through the table, which checks its bytes.
        caller.roots.push_back(caller.base + uint32_t(caller.bytes.size()));
        word(0xe92d4010u);          // push {r4, lr}
        branch(0xeb000000u, target);
        word(0xe8bd4010u);          // pop {r4, lr}
        branch(0xea000000u, target);
    }
    out.push_back(std::move(caller));
    return out;
}

}  // namespace arm_function
