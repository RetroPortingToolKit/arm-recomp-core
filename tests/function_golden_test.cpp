// SPDX-License-Identifier: MIT
// The C that the emitter writes for small programs, against files kept in
// tests/golden. A change of the emitted shape shows up here first; look at the
// difference, and write the files again with --write when it is meant.
#include "emitter.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>

using namespace arm_function;

namespace {

struct Word { uint32_t bits; int size; };

Program program(const char* name, uint32_t base, std::initializer_list<Word> words, std::vector<Entry> roots) {
    Program p;
    p.name = name;
    p.base = base;
    p.roots = std::move(roots);
    for (const Word& w : words)
        for (int k = 0; k < w.size; ++k) p.bytes.push_back(uint8_t(w.bits >> 8 * k));
    return p;
}

const std::vector<Program> for_v5te{program("main", 0, {
    {0xe5902004, 4},   // 0: ldr r2, [r0, #4]
    {0xe0820101, 4},   // 4: add r0, r2, r1, lsl #2
    {0xe12fff1e, 4},   // 8: bx lr
    {0xe3520000, 4},   // c: cmp r2, #0
    {0x012fff1e, 4},   // 10: bxeq lr
    {0xe4c01001, 4},   // 14: strb r1, [r0], #1
    {0xe2522001, 4},   // 18: subs r2, r2, #1
    {0x1afffffc, 4},   // 1c: bne 14
    {0xe12fff1e, 4},   // 20: bx lr
    {0xe92d4010, 4},   // 24: push {r4, lr}
    {0xe1a04000, 4},   // 28: mov r4, r0
    {0xebfffff3, 4},   // 2c: bl 0
    {0xe1500004, 4},   // 30: cmp r0, r4
    {0xcbfffff4, 4},   // 34: blgt c
    {0xe1d400b6, 4},   // 38: ldrh r0, [r4, #6]
    {0xe8bd8010, 4},   // 3c: pop {r4, pc}
    {0xe3500002, 4},   // 40: cmp r0, #2
    {0x908ff100, 4},   // 44: addls pc, pc, r0, lsl #2
    {0xeaffffec, 4},   // 48: b 0
    {0xea000001, 4},   // 4c: b 58
    {0xea000002, 4},   // 50: b 60
    {0xeaffffff, 4},   // 54: b 58
    {0xe3e00000, 4},   // 58: mvn r0, #0
    {0xe12fff1e, 4},   // 5c: bx lr
    {0xe59f1040, 4},   // 60: ldr r1, [pc, #64]
    {0xe791f100, 4},   // 64: ldr pc, [r1, r0, lsl #2]
    {0xe0900002, 4},   // 68: adds r0, r0, r2
    {0xe5830000, 4},   // 6c: str r0, [r3]
    {0xe2a11000, 4},   // 70: adc r1, r1, #0
    {0xe1b010a1, 4},   // 74: lsrs r1, r1, #1
    {0xe12fff1e, 4},   // 78: bx lr
    {0xe10f0000, 4},   // 7c: mrs r0, CPSR
    {0xe3801080, 4},   // 80: orr r1, r0, #128
    {0xe121f001, 4},   // 84: msr CPSR_c, r1
    {0xef040000, 4},   // 88: svc 0x00040000
    {0xee070f90, 4},   // 8c: mcr 15, 0, r0, cr7, cr0, {4}
    {0xe14f2000, 4},   // 90: mrs r2, SPSR
    {0xe1b0f00e, 4},   // 94: movs pc, lr
    {0xe92d4008, 4},   // 98: push {r3, lr}
    {0xeb0003d7, 4},   // 9c: bl 1000
    {0xe8bd4008, 4},   // a0: pop {r3, lr}
    {0xea0003d5, 4},   // a4: b 1000
    {0x02001000, 4},   // a8: .word 0x02001000
}, {0x0, 0xc, 0x24, 0x40, 0x68, 0x7c, 0x98}),
program("overlay a", 0x1000, {
    {0xe3a00001, 4},   // 1000: mov r0, #1
    {0xe12fff1e, 4},   // 1004: bx lr
}, {0x1000}),
program("overlay b", 0x1000, {
    {0xe3a00002, 4},   // 1000: mov r0, #2
    {0xe12fff1e, 4},   // 1004: bx lr
}, {0x1000}),
program("thumb", 0x2000, {
    {0xb510, 2},   // 2000: push {r4, lr}
    {0x6804, 2},   // 2002: ldr r4, [r0]
    {0xf7fd, 2},   // 2004: blx 0
    {0xeffc, 2},   // 2006: ...
    {0xbd10, 2},   // 2008: pop {r4, pc}
}, {0x2001})};

const std::vector<Program> for_v4t{program("main", 0, {
    {0xb510, 2},   // 0: push {r4, lr}
    {0x1c04, 2},   // 2: adds r4, r0, #0
    {0xd005, 2},   // 4: beq.n 12
    {0x68a0, 2},   // 6: ldr r0, [r4, #8]
    {0xf000, 2},   // 8: bl 18
    {0xf806, 2},   // a: ...
    {0x6824, 2},   // c: ldr r4, [r4, #0]
    {0x2c00, 2},   // e: cmp r4, #0
    {0xd1f9, 2},   // 10: bne.n 6
    {0xbc10, 2},   // 12: pop {r4}
    {0xbc02, 2},   // 14: pop {r1}
    {0x4708, 2},   // 16: bx r1
    {0x2801, 2},   // 18: cmp r0, #1
    {0xd80b, 2},   // 1a: bhi 34
    {0x1800, 2},   // 1c: adds r0, r0, r0
    {0x4478, 2},   // 1e: add r0, pc
    {0x8880, 2},   // 20: ldrh r0, [r0, #4]
    {0x4478, 2},   // 22: add r0, pc
    {0x4700, 2},   // 24: bx r0
    {0x0005, 2},   // 26: .short 0x0005
    {0x0009, 2},   // 28: .short 0x0009
    {0x08c8, 2},   // 2a: lsrs r0, r1, #3
    {0x4770, 2},   // 2c: bx lr
    {0x4348, 2},   // 2e: muls r0, r1
    {0x4770, 2},   // 30: bx lr
    {0x46c0, 2},   // 32: nop
    {0x4778, 2},   // 34: bx pc
    {0x46c0, 2},   // 36: nop
    {0xe3a00000, 4},   // 38: mov r0, #0
    {0xe12fff1e, 4},   // 3c: bx lr
    {0xe92d4030, 4},   // 40: push {r4, r5, lr}
    {0xe8b00030, 4},   // 44: ldm r0!, {r4, r5}
    {0xe0754004, 4},   // 48: rsbs r4, r5, r4
    {0x10200594, 4},   // 4c: mlane r0, r4, r5, r0
    {0xe1005094, 4},   // 50: swp r5, r4, [r0]
    {0xe0854190, 4},   // 54: umull r4, r5, r0, r1
    {0xe8bd8030, 4},   // 58: pop {r4, r5, pc}
}, {0x1, 0x19, 0x40})};

int check(const char* name, Arch arch, const std::vector<Program>& programs, const std::filesystem::path& golden, bool write) {
    const Emission emission = emit_functions(arch, programs, discover(arch, programs));
    std::string text = "/* SPDX-License-Identifier: MIT */\n";
    for (const EmittedFile& f : emission.files) text += "/* ==== " + f.name + " */\n" + f.text;
    const auto path = golden / name;
    if (write) {
        std::ofstream(path, std::ios::binary) << text;
        return 0;
    }
    std::ifstream in(path, std::ios::binary);
    const std::string want((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text == want) return 0;
    size_t at = 0, line = 1;
    while (at < text.size() && at < want.size() && text[at] == want[at]) line += text[at++] == '\n';
    const auto show = [&](const std::string& s) {
        const size_t from = s.rfind('\n', at ? at - 1 : 0) + 1;
        return from < s.size() ? s.substr(from, s.find('\n', from) - from) : std::string("(end)");
    };
    std::fprintf(stderr, "%s:%zu differs\n  golden:  %s\n  emitted: %s\n", name, line, show(want).c_str(), show(text).c_str());
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const bool write = argc > 2 && !std::strcmp(argv[2], "--write");
    const int bad = check("armv5te.c", Arch::V5TE, for_v5te, argv[1], write) + check("armv4t.c", Arch::V4T, for_v4t, argv[1], write);
    if (!bad) std::puts(write ? "written" : "emitted as before");
    return bad;
}
