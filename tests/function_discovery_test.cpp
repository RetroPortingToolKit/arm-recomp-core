// SPDX-License-Identifier: MIT
// Function discovery on small images, one for each way that code hides from a
// plain walk, and for the things that look like code and are not.
#include "discovery.h"

#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <sstream>
#include <string>

using namespace arm_function;

namespace {

struct Word { uint32_t bits; int size; };

std::vector<uint8_t> image(std::initializer_list<Word> words) {
    std::vector<uint8_t> bytes;
    for (const Word& w : words)
        for (int k = 0; k < w.size; ++k) bytes.push_back(uint8_t(w.bits >> 8 * k));
    return bytes;
}

// Each image is one way that compilers and people write code. The listing is the
// source: assemble it at the given address to get the words.

// at 0x1000
const std::vector<uint8_t> calls = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xe1a04000, 4},   // 1004: mov r4, r0
    {0xeb000002, 4},   // 1008: bl 1018
    {0x18bd8010, 4},   // 100c: popne {r4, pc}
    {0xeb001ffa, 4},   // 1010: bl 9000
    {0xe8bd8010, 4},   // 1014: pop {r4, pc}
    {0xe3500000, 4},   // 1018: cmp r0, #0
    {0xe12fff1e, 4},   // 101c: bx lr
});

// at 0x9000
const std::vector<uint8_t> callee = image({
    {0xe3a00001, 4},   // 9000: mov r0, #1
    {0xe12fff1e, 4},   // 9004: bx lr
    {0x00000000, 4},   // 9008: .word 0x00000000
    {0xe92d4010, 4},   // 900c: push {r4, lr}
    {0xe8bd8010, 4},   // 9010: pop {r4, pc}
});

// at 0x1000
const std::vector<uint8_t> arm_switches = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xe3510002, 4},   // 1004: cmp r1, #2
    {0xe1a04000, 4},   // 1008: mov r4, r0
    {0xe5942000, 4},   // 100c: ldr r2, [r4]
    {0x908ff101, 4},   // 1010: addls pc, pc, r1, lsl #2
    {0xea000010, 4},   // 1014: b 105c
    {0xea000001, 4},   // 1018: b 1024
    {0xea000002, 4},   // 101c: b 102c
    {0xea000003, 4},   // 1020: b 1034
    {0xe3a00001, 4},   // 1024: mov r0, #1
    {0xea00000b, 4},   // 1028: b 105c
    {0xe3a00002, 4},   // 102c: mov r0, #2
    {0xea000009, 4},   // 1030: b 105c
    {0xe1d210b0, 4},   // 1034: ldrh r1, [r2]
    {0xe3510062, 4},   // 1038: cmp r1, #98
    {0xca000006, 4},   // 103c: bgt 105c
    {0xe2513060, 4},   // 1040: subs r3, r1, #96
    {0x508ff103, 4},   // 1044: addpl pc, pc, r3, lsl #2
    {0xea000003, 4},   // 1048: b 105c
    {0xeafffff4, 4},   // 104c: b 1024
    {0xeafffff5, 4},   // 1050: b 102c
    {0xeaffffff, 4},   // 1054: b 1058
    {0xe3a00004, 4},   // 1058: mov r0, #4
    {0xe8bd4010, 4},   // 105c: pop {r4, lr}
    {0xe12fff1e, 4},   // 1060: bx lr
    {0xe1a00000, 4},   // 1064: .word 0xe1a00000
});

// at 0x1000
const std::vector<uint8_t> table_jump = image({
    {0xe3500003, 4},   // 1000: cmp r0, #3
    {0x379ff100, 4},   // 1004: ldrcc pc, [pc, r0, lsl #2]
    {0xe12fff1e, 4},   // 1008: bx lr
    {0x00001018, 4},   // 100c: .word 0x00001018
    {0x00001020, 4},   // 1010: .word 0x00001020
    {0x00001028, 4},   // 1014: .word 0x00001028
    {0xe3a00001, 4},   // 1018: mov r0, #1
    {0xe12fff1e, 4},   // 101c: bx lr
    {0xe3a00002, 4},   // 1020: mov r0, #2
    {0xe12fff1e, 4},   // 1024: bx lr
    {0xe3a00003, 4},   // 1028: mov r0, #3
    {0xe12fff1e, 4},   // 102c: bx lr
});

// at 0x1000
const std::vector<uint8_t> thumb_switches = image({
    {0xb570, 2},   // 1000: push {r4, r5, r6, lr}
    {0x000d, 2},   // 1002: movs r5, r1
    {0x2d02, 2},   // 1004: cmp r5, #2
    {0xd81c, 2},   // 1006: bhi.n 1042
    {0x1969, 2},   // 1008: adds r1, r5, r5
    {0x4479, 2},   // 100a: add r1, pc
    {0x8889, 2},   // 100c: ldrh r1, [r1, #4]
    {0x4479, 2},   // 100e: add r1, pc
    {0x4708, 2},   // 1010: bx r1
    {0x0007, 2},   // 1012: .short 0x0007
    {0x000f000b, 4},   // 1014: .word 0x000f000b
    {0x2001, 2},   // 1018: movs r0, #1
    {0xe002, 2},   // 101a: b.n 1022
    {0x2002, 2},   // 101c: movs r0, #2
    {0xe000, 2},   // 101e: b.n 1022
    {0x2003, 2},   // 1020: movs r0, #3
    {0x2600, 2},   // 1022: movs r6, #0
    {0x2e01, 2},   // 1024: cmp r6, #1
    {0xd809, 2},   // 1026: bhi.n 103c
    {0x19b0, 2},   // 1028: adds r0, r6, r6
    {0x4478, 2},   // 102a: add r0, pc
    {0x8880, 2},   // 102c: ldrh r0, [r0, #4]
    {0x4478, 2},   // 102e: add r0, pc
    {0x4700, 2},   // 1030: bx r0
    {0x0005, 2},   // 1032: .short 0x0005
    {0x0009, 2},   // 1034: .short 0x0009
    {0x2201, 2},   // 1036: movs r2, #1
    {0xe000, 2},   // 1038: b.n 103c
    {0x2202, 2},   // 103a: movs r2, #2
    {0x3601, 2},   // 103c: adds r6, #1
    {0x2e03, 2},   // 103e: cmp r6, #3
    {0xdbf0, 2},   // 1040: blt.n 1024
    {0xbc70, 2},   // 1042: pop {r4, r5, r6}
    {0xbc08, 2},   // 1044: pop {r3}
    {0x4718, 2},   // 1046: bx r3
});

// at 0x1000
const std::vector<uint8_t> unrolled = image({
    {0xe3a02000, 4},   // 1000: mov r2, #0
    {0xe261c005, 4},   // 1004: rsb ip, r1, #5
    {0xe08cc08c, 4},   // 1008: add ip, ip, ip, lsl #1
    {0xe08ff10c, 4},   // 100c: add pc, pc, ip, lsl #2
    {0xe1a0c00c, 4},   // 1010: mov ip, ip
    {0xe4903004, 4},   // 1014: ldr r3, [r0], #4
    {0xe02322e2, 4},   // 1018: eor r2, r3, r2, ror #5
    {0xe0822183, 4},   // 101c: add r2, r2, r3, lsl #3
    {0xe4903004, 4},   // 1020: ldr r3, [r0], #4
    {0xe02322e2, 4},   // 1024: eor r2, r3, r2, ror #5
    {0xe0822183, 4},   // 1028: add r2, r2, r3, lsl #3
    {0xe4903004, 4},   // 102c: ldr r3, [r0], #4
    {0xe02322e2, 4},   // 1030: eor r2, r3, r2, ror #5
    {0xe0822183, 4},   // 1034: add r2, r2, r3, lsl #3
    {0xe4903004, 4},   // 1038: ldr r3, [r0], #4
    {0xe02322e2, 4},   // 103c: eor r2, r3, r2, ror #5
    {0xe0822183, 4},   // 1040: add r2, r2, r3, lsl #3
    {0xe4903004, 4},   // 1044: ldr r3, [r0], #4
    {0xe02322e2, 4},   // 1048: eor r2, r3, r2, ror #5
    {0xe0822183, 4},   // 104c: add r2, r2, r3, lsl #3
    {0xe1a00002, 4},   // 1050: mov r0, r2
    {0xe12fff1e, 4},   // 1054: bx lr
});

// at 0x1000
const std::vector<uint8_t> resume = image({
    {0xe580e000, 4},   // 1000: str lr, [r0]
    {0xe28f1010, 4},   // 1004: add r1, pc, #16
    {0xe5801004, 4},   // 1008: str r1, [r0, #4]
    {0xe3a00000, 4},   // 100c: mov r0, #0
    {0xe12fff1e, 4},   // 1010: bx lr
    {0x00000000, 4},   // 1014: .word 0x00000000
    {0xe3a00001, 4},   // 1018: mov r0, #1
    {0xe3a02005, 4},   // 101c: mov r2, #5
    {0xe12fff1e, 4},   // 1020: bx lr
});

// at 0x1000
const std::vector<uint8_t> thumb_resume = image({
    {0xb500, 2},   // 1000: push {lr}
    {0xa102, 2},   // 1002: add r1, pc, #8
    {0x6041, 2},   // 1004: str r1, [r0, #4]
    {0x2000, 2},   // 1006: movs r0, #0
    {0xbc08, 2},   // 1008: pop {r3}
    {0x4718, 2},   // 100a: bx r3
    {0x2005, 2},   // 100c: movs r0, #5
    {0x2106, 2},   // 100e: movs r1, #6
    {0xbc08, 2},   // 1010: pop {r3}
    {0x4718, 2},   // 1012: bx r3
});

// at 0x1000
const std::vector<uint8_t> displaced_away = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xeb000004, 4},   // 1004: bl 101c
    {0xe8bd8010, 4},   // 1008: pop {r4, pc}
    {0xe52de004, 4},   // 100c: push {lr}
    {0xe59fe000, 4},   // 1010: ldr lr, [pc, #0]
    {0xe12fff10, 4},   // 1014: bx r0
    {0x00001020, 4},   // 1018: .word 0x00001020
    {0xe92d4000, 4},   // 101c: push {lr}
    {0xe3a00000, 4},   // 1020: mov r0, #0
    {0xe49df004, 4},   // 1024: pop {pc}
});

// at 0x1000
const std::vector<uint8_t> displaced = image({
    {0xe52de004, 4},   // 1000: push {lr}
    {0xe3a01301, 4},   // 1004: mov r1, #67108864
    {0xe7910100, 4},   // 1008: ldr r0, [r1, r0, lsl #2]
    {0xe51fe000, 4},   // 100c: ldr lr, [pc, #-0]
    {0xe12fff10, 4},   // 1010: bx r0
    {0x0000101c, 4},   // 1014: .word 0x0000101c
    {0x00000000, 4},   // 1018: .word 0x00000000
    {0xe3a00000, 4},   // 101c: mov r0, #0
    {0xe49df004, 4},   // 1020: pop {pc}
});

// at 0x1000
const std::vector<uint8_t> hand_link = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xe5903000, 4},   // 1004: ldr r3, [r0]
    {0xe3530000, 4},   // 1008: cmp r3, #0
    {0x11a0e00f, 4},   // 100c: movne lr, pc
    {0x112fff13, 4},   // 1010: bxne r3
    {0xe1a0e00f, 4},   // 1014: mov lr, pc
    {0xe12fff13, 4},   // 1018: bx r3
    {0xe3a00007, 4},   // 101c: mov r0, #7
    {0xe8bd4010, 4},   // 1020: pop {r4, lr}
    {0xe12fff1e, 4},   // 1024: bx lr
});

// at 0x1000
const std::vector<uint8_t> mixed = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xfa000000, 4},   // 1004: blx 100c
    {0xe8bd8010, 4},   // 1008: pop {r4, pc}
    {0xb500, 2},   // 100c: push {lr}
    {0xf000, 2},   // 100e: blx 1020
    {0xe808, 2},
    {0xf000, 2},   // 1012: bl 101a
    {0xf802, 2},
    {0xbc08, 2},   // 1016: pop {r3}
    {0x4718, 2},   // 1018: bx r3
    {0x2003, 2},   // 101a: movs r0, #3
    {0x4770, 2},   // 101c: bx lr
    {0x46c0, 2},   // 101e: nop
    {0xe3a00001, 4},   // 1020: mov r0, #1
    {0xe12fff1e, 4},   // 1024: bx lr
});

// at 0x1000
const std::vector<uint8_t> no_return = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xe3500000, 4},   // 1004: cmp r0, #0
    {0x0a000001, 4},   // 1008: beq 1014
    {0xe3a00000, 4},   // 100c: mov r0, #0
    {0xe8bd8010, 4},   // 1010: pop {r4, pc}
    {0xe59f0004, 4},   // 1014: ldr r0, [pc, #4]
    {0xeb000001, 4},   // 1018: bl 1024
    {0xe3a00001, 4},   // 101c: .word 0xe3a00001
    {0x02001000, 4},   // 1020: .word 0x02001000
    {0xeafffffe, 4},   // 1024: b 1024
});

// at 0x1000
const std::vector<uint8_t> data = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xe59f0010, 4},   // 1004: ldr r0, [pc, #16]
    {0xe59f1010, 4},   // 1008: ldr r1, [pc, #16]
    {0xeb000000, 4},   // 100c: bl 1014
    {0xe8bd8010, 4},   // 1010: pop {r4, pc}
    {0xe5900000, 4},   // 1014: ldr r0, [r0]
    {0xe12fff1e, 4},   // 1018: bx lr
    {0x00001024, 4},   // 101c: .word 0x00001024
    {0x00001011, 4},   // 1020: .word 0x00001011
    {0x908ff100, 4},   // 1024: .word 0x908ff100
    {0xea000001, 4},   // 1028: .word 0xea000001
    {0xea000002, 4},   // 102c: .word 0xea000002
    {0x00000010, 4},   // 1030: .word 0x00000010
    {0x3f800000, 4},   // 1034: .word 0x3f800000
    {0xffffffff, 4},   // 1038: .word 0xffffffff
    {0x00001024, 4},   // 103c: .word 0x00001024
});

// at 0x1000
const std::vector<uint8_t> withdrawn = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xe8bd8010, 4},   // 1004: pop {r4, pc}
    {0x00001028, 4},   // 1008: .word 0x00001028
    {0xe92d4010, 4},   // 100c: push {r4, lr}
    {0xe28f0000, 4},   // 1010: add r0, pc, #0
    {0xe8bd8010, 4},   // 1014: pop {r4, pc}
    {0xe92d4010, 4},   // 1018: push {r4, lr}
    {0xe59f0004, 4},   // 101c: ldr r0, [pc, #4]
    {0xe59f1004, 4},   // 1020: ldr r1, [pc, #4]
    {0xe8bd8010, 4},   // 1024: pop {r4, pc}
    {0xe3a00001, 4},   // 1028: .word 0xe3a00001
    {0xe12fff1e, 4},   // 102c: .word 0xe12fff1e
    {0xe12fff1e, 4},   // 1030: bx lr
});

// at 0x1000
const std::vector<uint8_t> inner_pointer = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xe1a04000, 4},   // 1004: mov r4, r0
    {0xe3a00001, 4},   // 1008: mov r0, #1
    {0xe3540000, 4},   // 100c: cmp r4, #0
    {0x08bd8010, 4},   // 1010: popeq {r4, pc}
    {0xe92d4010, 4},   // 1014: push {r4, lr}
    {0xe8bd4010, 4},   // 1018: pop {r4, lr}
    {0xe8bd8010, 4},   // 101c: pop {r4, pc}
    {0x00001008, 4},   // 1020: .word 0x00001008
    {0x00001014, 4},   // 1024: .word 0x00001014
    {0x0000100b, 4},   // 1028: .word 0x0000100b
});

// at 0x1000
const std::vector<uint8_t> after_stop = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xeb000002, 4},   // 1004: bl 1014
    {0xe92d4010, 4},   // 1008: push {r4, lr}
    {0xe3a00002, 4},   // 100c: mov r0, #2
    {0xe8bd8010, 4},   // 1010: pop {r4, pc}
    {0xe5911000, 4},   // 1014: ldr r1, [r1]
    {0xe12fff1e, 4},   // 1018: bx lr
    {0x00001008, 4},   // 101c: .word 0x00001008
});

// at 0x1000
const std::vector<uint8_t> shared_tail = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xeb000005, 4},   // 1004: bl 1020
    {0xeb000000, 4},   // 1008: bl 1010
    {0xe8bd8010, 4},   // 100c: pop {r4, pc}
    {0xe3a00001, 4},   // 1010: mov r0, #1
    {0xe3a01002, 4},   // 1014: mov r1, #2
    {0xe0800001, 4},   // 1018: add r0, r0, r1
    {0xe12fff1e, 4},   // 101c: bx lr
    {0xe3a00003, 4},   // 1020: mov r0, #3
    {0xe3a01004, 4},   // 1024: mov r1, #4
    {0xeafffffa, 4},   // 1028: b 1018
});

// at 0x1000
const std::vector<uint8_t> gap = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xeb000007, 4},   // 1004: bl 1028
    {0xe8bd8010, 4},   // 1008: pop {r4, pc}
    {0x12345678, 4},   // 100c: .word 0x12345678
    {0xe92d4010, 4},   // 1010: push {r4, lr}
    {0xe3a00004, 4},   // 1014: mov r0, #4
    {0xe8bd8010, 4},   // 1018: pop {r4, pc}
    {0xe3500000, 4},   // 101c: cmp r0, #0
    {0x03a00005, 4},   // 1020: moveq r0, #5
    {0xe12fff1e, 4},   // 1024: bx lr
    {0xe3a00001, 4},   // 1028: mov r0, #1
    {0xe12fff1e, 4},   // 102c: bx lr
});

// at 0x1000
const std::vector<uint8_t> leaves = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xe8bd8010, 4},   // 1004: pop {r4, pc}
    {0x00001010, 4},   // 1008: .word 0x00001010
    {0x0000102c, 4},   // 100c: .word 0x0000102c
    {0xe5901000, 4},   // 1010: ldr r1, [r0]
    {0xe3a02000, 4},   // 1014: mov r2, #0
    {0xe5802000, 4},   // 1018: str r2, [r0]
    {0xe3a0ca09, 4},   // 101c: mov ip, #36864
    {0xe2810004, 4},   // 1020: add r0, r1, #4
    {0xe12fff1c, 4},   // 1024: bx ip
    {0xe10f0000, 4},   // 1028: mrs r0, CPSR
    {0xe3800080, 4},   // 102c: orr r0, r0, #128
    {0xe121f000, 4},   // 1030: msr CPSR_c, r0
    {0xeafffffe, 4},   // 1034: b 1034
});

// at 0x0
const std::vector<uint8_t> vectors = image({
    {0xea000006, 4},   // 0: b 20
    {0xeafffffe, 4},   // 4: b 4
    {0xea000006, 4},   // 8: b 28
    {0xeafffffc, 4},   // c: b 4
    {0xeafffffb, 4},   // 10: b 4
    {0xeafffffa, 4},   // 14: b 4
    {0xeafffff9, 4},   // 18: b 4
    {0xeafffff8, 4},   // 1c: b 4
    {0xe3a05040, 4},   // 20: mov r5, #64
    {0xeafffffe, 4},   // 24: b 24
    {0xe52de008, 4},   // 28: str lr, [sp, #-8]!
    {0xe58d4004, 4},   // 2c: str r4, [sp, #4]
    {0xe51e4004, 4},   // 30: ldr r4, [lr, #-4]
    {0xe3c444ff, 4},   // 34: bic r4, r4, #-16777216
    {0xe3540001, 4},   // 38: cmp r4, #1
    {0x908f4104, 4},   // 3c: addls r4, pc, r4, lsl #2
    {0x95944014, 4},   // 40: ldrls r4, [r4, #20]
    {0x91a0e00f, 4},   // 44: movls lr, pc
    {0x912fff14, 4},   // 48: bxls r4
    {0xe59d4004, 4},   // 4c: ldr r4, [sp, #4]
    {0xe49de008, 4},   // 50: ldr lr, [sp], #8
    {0xe1b0f00e, 4},   // 54: movs pc, lr
    {0x00000060, 4},   // 58: .word 0x00000060
    {0x00000068, 4},   // 5c: .word 0x00000068
    {0xe3a00001, 4},   // 60: mov r0, #1
    {0xe12fff1e, 4},   // 64: bx lr
    {0xe3a00002, 4},   // 68: mov r0, #2
    {0xe12fff1e, 4},   // 6c: bx lr
});

// at 0x1000
const std::vector<uint8_t> second_case = image({
    {0xb510, 2},   // 1000: push {r4, lr}
    {0x2401, 2},   // 1002: movs r4, #1
    {0x2c02, 2},   // 1004: cmp r4, #2
    {0xd80d, 2},   // 1006: bhi.n 1024
    {0x1920, 2},   // 1008: adds r0, r4, r4
    {0x4478, 2},   // 100a: add r0, pc
    {0x8880, 2},   // 100c: ldrh r0, [r0, #4]
    {0x4478, 2},   // 100e: add r0, pc
    {0x4700, 2},   // 1010: bx r0
    {0x0007, 2},   // 1012: .short 0x0007
    {0x000b, 2},   // 1014: .short 0x000b
    {0x000f, 2},   // 1016: .short 0x000f
    {0x2401, 2},   // 1018: movs r4, #1
    {0xe7f3, 2},   // 101a: b.n 1004
    {0x2402, 2},   // 101c: movs r4, #2
    {0xe7f1, 2},   // 101e: b.n 1004
    {0x2403, 2},   // 1020: movs r4, #3
    {0xe7ef, 2},   // 1022: b.n 1004
    {0xbd10, 2},   // 1024: pop {r4, pc}
});

// at 0x1000
const std::vector<uint8_t> no_first_case = image({
    {0xb510, 2},   // 1000: push {r4, lr}
    {0x2400, 2},   // 1002: movs r4, #0
    {0x1c21, 2},   // 1004: adds r1, r4, #0
    {0x3904, 2},   // 1006: subs r1, #4
    {0x2901, 2},   // 1008: cmp r1, #1
    {0xd80b, 2},   // 100a: bhi.n 1024
    {0x1849, 2},   // 100c: adds r1, r1, r1
    {0x4479, 2},   // 100e: add r1, pc
    {0x8889, 2},   // 1010: ldrh r1, [r1, #4]
    {0x4479, 2},   // 1012: add r1, pc
    {0x4708, 2},   // 1014: bx r1
    {0x0005, 2},   // 1016: .short 0x0005
    {0x0009, 2},   // 1018: .short 0x0009
    {0x2001, 2},   // 101a: movs r0, #1
    {0xe000, 2},   // 101c: b.n 1020
    {0x2002, 2},   // 101e: movs r0, #2
    {0x3401, 2},   // 1020: adds r4, #1
    {0xe7ef, 2},   // 1022: b.n 1004
    {0xbd10, 2},   // 1024: pop {r4, pc}
});

// at 0x1000
const std::vector<uint8_t> stops = image({
    {0xe3500000, 4},   // 1000: cmp r0, #0
    {0x1a000000, 4},   // 1004: bne 100c
    {0xe7f000f0, 4},   // 1008: udf #0
    {0xe92d4010, 4},   // 100c: push {r4, lr}
    {0xeb000000, 4},   // 1010: bl 1018
    {0xe8bd8010, 4},   // 1014: pop {r4, pc}
    {0xe7ffffff, 4},   // 1018: udf #65535
    {0xe12fff1e, 4},   // 101c: bx lr
    {0xe7ffdeff, 4},   // 1020: .word 0xe7ffdeff
    {0xe12fff1e, 4},   // 1024: bx lr
});

// at 0x1000
const std::vector<uint8_t> resumed_jump = image({
    {0xe92d4010, 4},   // 1000: push {r4, lr}
    {0xe28f800c, 4},   // 1004: add r8, pc, #12
    {0xe7988100, 4},   // 1008: ldr r8, [r8, r0, lsl #2]
    {0xe1a0e00f, 4},   // 100c: mov lr, pc
    {0xe1a0f008, 4},   // 1010: mov pc, r8
    {0xe8bd8010, 4},   // 1014: pop {r4, pc}
    {0x00001020, 4},   // 1018: .word 0x00001020
    {0x00001028, 4},   // 101c: .word 0x00001028
    {0xe581e000, 4},   // 1020: str lr, [r1]
    {0xe12fff1e, 4},   // 1024: bx lr
    {0xe3a00001, 4},   // 1028: mov r0, #1
    {0xe12fff1e, 4},   // 102c: bx lr
});
const char* test = "";
int failures = 0;

void require(bool ok, const std::string& what) {
    if (ok) return;
    std::printf("%s: %s\n", test, what.c_str());
    ++failures;
}

ProgramMap one(const std::vector<uint8_t>& bytes, std::vector<Entry> roots, uint32_t base = 0x1000,
               Arch arch = Arch::V5TE) {
    return discover(arch, {{"image", base, bytes, std::move(roots), {}}})[0];
}

std::string text(const std::vector<Entry>& list) {
    std::ostringstream out;
    out << std::hex;
    for (Entry e : list) out << e << ' ';
    return out.str();
}

void starts(const ProgramMap& map, const std::vector<Entry>& expected) {
    std::vector<Entry> got;
    for (const Function& f : map.functions) got.push_back(f.start);
    require(got == expected, "functions " + text(got) + "instead of " + text(expected));
}

const Function& at(const ProgramMap& map, Entry start) {
    static const Function none;
    for (const Function& f : map.functions) if (f.start == start) return f;
    require(false, "no function at " + text({start}));
    return none;
}

void code(const Function& f, const std::vector<Range>& expected) {
    std::string got;
    for (const Range& r : f.code) got += text({r.first, r.second}) + "; ";
    require(f.code == expected, "code of " + text({f.start}) + "is " + got);
}

void run(const char* name, void (*body)()) { test = name; body(); }

}  // namespace

int main() {
    run("calls across programs prove functions", [] {
        // The callee has no root and no pointer to it. What nobody calls is a guess.
        const auto maps = discover(Arch::V5TE, {{"a", 0x1000, calls, {0x1000}, {}}, {"b", 0x9000, callee, {}, {}}});
        starts(maps[0], {0x1000, 0x1018});
        starts(maps[1], {0x9000});
        require(at(maps[1], 0x9000).evidence == Evidence::Proven, "a call from another program is no guess");
        require(at(maps[0], 0x1000).evidence == Evidence::Proven, "a root is no guess");
    });
    run("ARM switches", [] {
        // The compare stands apart from the jump; the second has a first case that is not zero.
        const auto map = one(arm_switches, {0x1000});
        starts(map, {0x1000});
        code(at(map, 0x1000), {{0x1000, 0x1064}});
        require(at(map, 0x1000).unresolved.empty(), "unresolved");
        const auto& sites = at(map, 0x1000).sites;
        require(sites.size() == 3 && sites[0].targets == std::vector<Entry>{0x1018, 0x101c, 0x1020} &&
                sites[1].targets.size() == 3 && sites[2].kind == Kind::Return, "sites");
    });
    run("a table of addresses", [] {
        const auto map = one(table_jump, {0x1000});
        code(at(map, 0x1000), {{0x1000, 0x100c}, {0x1018, 0x1030}});
        require(at(map, 0x1000).tables == std::vector<Range>{{0x100c, 0x1018}}, "table");
    });
    run("Thumb switches", [] {
        // Registers other than r0, and a switch in a loop whose index starts as a constant.
        const auto map = one(thumb_switches, {0x1001});
        starts(map, {0x1001});
        const Function& f = at(map, 0x1001);
        require(f.tables == std::vector<Range>{{0x1012, 0x1018}, {0x1032, 0x1036}}, "tables");
        code(f, {{0x1000, 0x1012}, {0x1018, 0x1032}, {0x1036, 0x1048}});
    });
    run("a switch that starts at its second case", [] {
        const auto map = one(second_case, {0x1001});
        const Function& f = at(map, 0x1001);
        code(f, {{0x1000, 0x1012}, {0x1018, 0x1026}});
        require(f.tables == std::vector<Range>{{0x1012, 0x1018}}, "table");
        require(f.unresolved.empty() && f.sites.size() == 2 && f.sites[0].targets.size() == 3, "targets");
    });
    run("a switch with no case for the first round", [] {
        // The constant is below the first case, so it says nothing about the table.
        const auto map = one(no_first_case, {0x1001});
        const Function& f = at(map, 0x1001);
        code(f, {{0x1000, 0x1016}, {0x101a, 0x1026}});
        require(f.tables == std::vector<Range>{{0x1016, 0x101a}} && f.faults.empty() && f.unresolved.empty(), "table");
    });
    run("instructions that stop a program", [] {
        // Found from a pointer: a call to one does not make the caller unsound.
        // Two pointers: the second leads to one of them, which is no function.
        const auto map = discover(Arch::V5TE, {{"a", 0x1000, stops, {}, {}},
                                               {"b", 0x9000, image({{0x1000, 4}, {0x1020, 4}}), {}, {}}})[0];
        starts(map, {0x1000, 0x1018});
        code(at(map, 0x1000), {{0x1000, 0x1018}});
        code(at(map, 0x1018), {{0x1018, 0x1020}});
        require(at(map, 0x1000).faults.empty() && at(map, 0x1018).returns, "sound");
    });
    run("a table jump that is a resume point too", [] {
        // Entered at the jump, nothing is known about the register. The cases stay.
        const auto map = one(resumed_jump, {0x1000});
        const Function& f = at(map, 0x1000);
        code(f, {{0x1000, 0x1014}, {0x1020, 0x1030}});
        require(f.entries == std::vector<uint32_t>{0x1010}, "entries");
        require(!f.sites.empty() && f.sites[0].at == 0x1010 &&
                f.sites[0].targets == std::vector<Entry>{0x1020, 0x1028}, "targets");
    });
    run("a jump into an unrolled loop", [] {
        const auto map = one(unrolled, {0x1000});
        const Function& f = at(map, 0x1000);
        code(f, {{0x1000, 0x1010}, {0x1014, 0x1058}});
        require(f.unresolved.empty(), "unresolved");
        require(!f.sites.empty() && f.sites[0].targets == std::vector<Entry>{0x1014, 0x1020, 0x102c, 0x1038, 0x1044, 0x1050}, "rows and their end");
    });
    run("a saved resume address", [] {
        // The address is stored, and an exception return goes four bytes before it.
        const auto map = one(resume, {0x1000});
        starts(map, {0x1000});
        require(at(map, 0x1000).entries == std::vector<uint32_t>{0x1018, 0x101c}, "entries " + text(at(map, 0x1000).entries));
        code(at(map, 0x1000), {{0x1000, 0x1014}, {0x1018, 0x1024}});
        const auto thumb = one(thumb_resume, {0x1001});
        starts(thumb, {0x1001});
        require(at(thumb, 0x1001).entries == std::vector<uint32_t>{0x1008, 0x100c}, "Thumb entries " + text(at(thumb, 0x1001).entries));
        code(at(thumb, 0x1001), {{0x1000, 0x1014}});
    });
    run("a call that comes back somewhere else", [] {
        const auto map = one(displaced, {0x1000});
        code(at(map, 0x1000), {{0x1000, 0x1014}, {0x101c, 0x1024}});
        const Site& site = at(map, 0x1000).sites.at(0);
        require(site.at == 0x1010 && site.kind == Kind::CallAny && site.back == 0x101c, "site");
    });
    run("a call that comes back in another function", [] {
        const auto map = one(displaced_away, {0x1000, 0x100c});
        starts(map, {0x1000, 0x100c, 0x101c, 0x1020});
        require(at(map, 0x100c).leads == std::vector<Entry>{0x1020}, "leads " + text(at(map, 0x100c).leads));
        require(map.conflicts.empty(), "conflicts");
    });
    run("calls made by hand", [] {
        for (Arch arch : {Arch::V4T, Arch::V5TE}) {
            const auto map = one(hand_link, {0x1000}, 0x1000, arch);
            code(at(map, 0x1000), {{0x1000, 0x1028}});
            require(at(map, 0x1000).unresolved.empty(), "unresolved");
        }
    });
    run("ARM and Thumb together", [] {
        const auto map = one(mixed, {0x1000});
        starts(map, {0x1000, 0x100d, 0x101b, 0x1020});
        require(at(map, 0x100d).pairs == std::vector<uint32_t>{0x100e, 0x1012}, "pairs");
        require(map.conflicts.empty(), "conflicts");
        // ARMv4T has no BLX: a proven function stops there, and nothing is made up.
        const auto old = one(mixed, {0x1000}, 0x1000, Arch::V4T);
        require(at(old, 0x1000).faults == std::vector<uint32_t>{0x1004}, "BLX on ARMv4T");
    });
    run("a call that does not return", [] {
        // The words behind it are data, although they decode.
        const auto map = one(no_return, {0x1000});
        code(at(map, 0x1000), {{0x1000, 0x101c}});
        require(!at(map, 0x1024).returns, "an endless loop returns");
    });
    run("data that looks like code", [] {
        // Pointers to a row of switch words and to an odd address inside code.
        const auto map = one(data, {0x1000});
        starts(map, {0x1000, 0x1014});
        require(map.refused > 0, "no guess was tried");
    });
    run("a withdrawn guess", [] {
        // The pointer leads to words that make a sound leaf. Later a function turns
        // up that reads them as its literals.
        const auto map = one(withdrawn, {0x1000});
        require(map.withdrawn == 1, "withdrawn " + std::to_string(map.withdrawn));
        const Function& f = at(map, 0x1018);
        require(f.literals == std::vector<Range>{{0x1028, 0x1030}}, "literals");
        for (const Function& g : map.functions) require(g.start != 0x1028, "the guess is still there");
    });
    run("pointers into a function", [] {
        // Plain code runs into these places, even where one looks like a prologue.
        const auto map = one(inner_pointer, {0x1000});
        starts(map, {0x1000});
        code(at(map, 0x1000), {{0x1000, 0x1020}});
    });
    run("a pointer behind a call that may stop", [] {
        // Here the prologue is one: only a call comes before it.
        const auto map = one(after_stop, {0x1000});
        starts(map, {0x1000, 0x1008, 0x1014});
        code(at(map, 0x1000), {{0x1000, 0x1008}});
        require(at(map, 0x1000).leads == std::vector<Entry>{0x1008}, "leads");
    });
    run("a shared tail", [] {
        const auto map = one(shared_tail, {0x1000});
        starts(map, {0x1000, 0x1010, 0x1018, 0x1020});
        require(at(map, 0x1010).leads == std::vector<Entry>{0x1018}, "runs on");
        require(at(map, 0x1020).leads == std::vector<Entry>{0x1018}, "jumps in");
        require(map.conflicts.empty(), "conflicts");
    });
    run("functions that nothing mentions", [] {
        const auto map = one(gap, {0x1000});
        starts(map, {0x1000, 0x1010, 0x101c, 0x1028});
        require(at(map, 0x1010).evidence == Evidence::GapPrologue, "prologue");
        require(at(map, 0x101c).evidence == Evidence::Gap, "leaf");
    });
    run("leaves that do not return", [] {
        // One goes on into a function of another program, one stops the machine.
        const auto maps = discover(Arch::V5TE, {{"a", 0x1000, leaves, {0x1000}, {}}, {"b", 0x9000, callee, {}, {}}});
        starts(maps[0], {0x1000, 0x1010, 0x102c});
        require(at(maps[1], 0x9000).evidence == Evidence::Stored, "as sure as what leads to it");
    });
    run("exception vectors", [] {
        std::vector<Entry> roots;
        for (Entry v = 0; v < 0x20; v += 4) roots.push_back(v);
        const auto map = one(vectors, roots, 0, Arch::V4T);
        at(map, 0x60);      // both services, found by the words of the table
        at(map, 0x68);
        code(at(map, 0), {{0, 4}, {0x20, 0x28}});
        code(at(map, 8), {{8, 0xc}, {0x28, 0x58}});     // on after the call made by hand
        require(map.conflicts.empty(), "conflicts");
    });
    run("a copied program", [] {
        // The bytes lie in the first program and run as the second. The call finds
        // them there, and the first program has no functions in them.
        std::vector<uint8_t> whole = calls;
        const uint32_t from = 0x1000 + uint32_t(whole.size());
        whole.insert(whole.end(), callee.begin(), callee.end());
        const uint32_t end = 0x1000 + uint32_t(whole.size());
        const auto maps = discover(Arch::V5TE, {{"a", 0x1000, whole, {0x1000}, {{from, end}}}, {"b", 0x9000, callee, {}, {}}});
        starts(maps[0], {0x1000, 0x1018});
        starts(maps[1], {0x9000});
    });
    run("overlays at one address", [] {
        // The call can mean either. It is sound in one of them only.
        std::vector<uint8_t> other(callee.size(), 0xff);
        const auto maps = discover(Arch::V5TE, {{"a", 0x1000, calls, {0x1000}, {}},
                                                {"b", 0x9000, callee, {}, {}}, {"c", 0x9000, other, {}, {}}});
        require(at(maps[1], 0x9000).evidence == Evidence::SharedAddress, "evidence");
        starts(maps[2], {});
    });
    run("the same result every time", [] {
        std::ostringstream a, b;
        write_map(a, Arch::V5TE, {one(withdrawn, {0x1000})});
        write_map(b, Arch::V5TE, {one(withdrawn, {0x1000})});
        require(a.str() == b.str() && a.str().find("\"00001000\"") != std::string::npos, "map");
    });
    if (failures) return 1;
    std::puts("function discovery: all passed");
}
