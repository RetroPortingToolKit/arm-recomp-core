/* SPDX-License-Identifier: MIT */
/* ==== fn_000.c */
/* Generated. Do not edit: change the generator. */
#include "function_abi.h"

uint32_t FN_ABI fn_main_00000000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000018(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000038(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000040(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);

/* main 00000000 Thumb */
uint32_t FN_ABI fn_main_00000000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r1, r4, r13, r14;
    uint64_t site;
    uint32_t a_00000002, b_00000002, a_0000000E, b_0000000E;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[0u] != 0u)) return fn_enter(r, cx, mem, 0u);
E_00000000:;
    if (FN_UNLIKELY((cx->fuel -= 3) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000001u, 3u);
        if (t != 0x00000001u) return t;
    }
    r0 = r[0]; r4 = r[4]; r13 = r[13]; r14 = r[14];
    {
        const uint32_t a = (r13 - 8u) & ~3u;
        const uintptr_t p = FN_WRITE_PAGE(a);
        r13 -= 8u;
        if (FN_LIKELY(FN_SPAN(p, a, 8u))) {
            FN_WR32(p, a, r4); FN_WR32_AT(p, a, 4u, r14);
        } else {
            r[4] = r4; r[14] = r14;
            if (FN_UNLIKELY(fn_store_many(r, cx, a, 0x4010u, 0x0000000100000002ull))) {
                r[13] = r13;
                site = 0x0000000300000002ull;
                goto attend;
            }
        }
    }
    a_00000002 = r0; b_00000002 = 0u;
    r4 = a_00000002 + b_00000002;
    if (a_00000002 + b_00000002 == 0u) {
        cx->flag_a = a_00000002; cx->flag_b = b_00000002; FN_KINDS(FN_ADD, FN_ADD, FN_ADD);
        goto L_00000012;
    }
    cx->flag_a = a_00000002; cx->flag_b = b_00000002; FN_KINDS(FN_ADD, FN_ADD, FN_ADD);
L_00000006:;
    cx->fuel -= 3;
P_00000006:;
    {
        const uint32_t a = r4 + 0x8u;
        const uintptr_t p = FN_READ_PAGE(a);
        if (FN_LIKELY(FN_DIRECT(p, a, 4u))) r0 = FN_RD32(p, a);
        else {
            const uint64_t q = fn_load_slow(cx, a, FN_U32, 0x0000000700000002ull);
            r0 = (uint32_t)q;
            if (FN_UNLIKELY(q >> 32)) {
                r[0] = r0; r[4] = r4; r[13] = r13;
                site = 0x0000000900000002ull;
                goto attend;
            }
        }
    }
    r14 = 0x0000000Du;
    r[0] = r0; r[4] = r4; r[13] = r13; r[14] = r14;
    FN_CALL(0x00000019u, fn_main_00000018(r, cx, mem, 0u));
    if (FN_UNLIKELY(t != 0x0000000Du)) return t;
E_0000000C:;
    if (FN_UNLIKELY((cx->fuel -= 3) < 0)) {
        t = fn_poll(r, cx, mem, 0x0000000Du, 3u);
        if (t != 0x0000000Du) return t;
    }
    r4 = r[4]; r13 = r[13];
    {
        const uint32_t a = r4;
        const uintptr_t p = FN_READ_PAGE(a);
        if (FN_LIKELY(FN_DIRECT(p, a, 4u))) r4 = FN_RD32(p, a);
        else {
            const uint64_t q = fn_load_slow(cx, a, FN_U32, 0x0000000D00000002ull);
            r4 = (uint32_t)q;
            if (FN_UNLIKELY(q >> 32)) {
                r[4] = r4;
                site = 0x0000000F00000002ull;
                goto attend;
            }
        }
    }
    a_0000000E = r4; b_0000000E = 0u;
    if (a_0000000E != b_0000000E) {
        cx->flag_a = a_0000000E; cx->flag_b = b_0000000E; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
        if (FN_UNLIKELY((cx->fuel -= 3) < 0)) {
            r[4] = r4;
            t = fn_poll(r, cx, mem, 0x00000007u, 3u);
            if (t != 0x00000007u) return t;
            r4 = r[4]; r13 = r[13];
        }
        goto P_00000006;
    }
    cx->flag_a = a_0000000E; cx->flag_b = b_0000000E; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
L_00000012:;
    cx->fuel -= 3;
    {
        const uint32_t a = r13 & ~3u;
        const uintptr_t p = FN_READ_PAGE(a);
        r13 += 4u;
        if (FN_LIKELY(FN_SPAN(p, a, 4u))) {
            r4 = FN_RD32(p, a);
        } else {
            const uint32_t q = fn_load_many(r, cx, a, 0x10u, 0x0000001300000002ull);
            r4 = r[4];
            if (FN_UNLIKELY(q)) {
                r[4] = r4; r[13] = r13;
                site = 0x0000001500000002ull;
                goto attend;
            }
        }
    }
    {
        const uint32_t a = r13 & ~3u;
        const uintptr_t p = FN_READ_PAGE(a);
        r13 += 4u;
        if (FN_LIKELY(FN_SPAN(p, a, 4u))) {
            r1 = FN_RD32(p, a);
        } else {
            const uint32_t q = fn_load_many(r, cx, a, 0x2u, 0x0000001500000001ull);
            r1 = r[1];
            if (FN_UNLIKELY(q)) {
                r[1] = r1; r[4] = r4; r[13] = r13;
                site = 0x0000001700000001ull;
                goto attend;
            }
        }
    }
    t = r1;
    r[1] = r1; r[4] = r4; r[13] = r13;
    return t;
attend:;
    t = fn_attend(r, cx, mem, site, 0u);
    entry = cx->again;
    if (entry == 0u) return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_00000000;
    }
    case 2u: {
        r4 = r[4]; r13 = r[13];
        goto L_00000006;
    }
    case 3u: {
        goto E_0000000C;
    }
    default: return fn_lost(cx, 0u, entry);
    }
}

/* main 00000018 Thumb */
uint32_t FN_ABI fn_main_00000018(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r1, r14;
    uint64_t nz, c, site;
    uint32_t a_00000018, b_00000018, a_0000001C, b_0000001C;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[1u] != 0u)) return fn_enter(r, cx, mem, 1u);
E_00000018:;
    if (FN_UNLIKELY((cx->fuel -= 2) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000019u, 2u);
        if (t != 0x00000019u) return t;
    }
    r0 = r[0]; r1 = r[1]; r14 = r[14];
    a_00000018 = r0; b_00000018 = 1u;
    if (a_00000018 > b_00000018) {
        goto L_00000034;
    }
    cx->fuel -= 5;
    a_0000001C = r0; b_0000001C = r0;
    r0 = a_0000001C + b_0000001C;
    r0 = r0 + 0x00000022u;
    {
        const uint32_t a = r0 + 0x4u;
        const uintptr_t p = FN_READ_PAGE(a);
        if (FN_LIKELY(FN_DIRECT(p, a, 2u))) r0 = FN_RD16(p, a);
        else {
            const uint64_t q = fn_load_slow(cx, a, FN_U16, 0x0000002100000002ull);
            r0 = (uint32_t)q;
            if (FN_UNLIKELY(q >> 32)) {
                r[0] = r0; cx->flag_a = a_0000001C; cx->flag_b = b_0000001C; FN_KINDS(FN_ADD, FN_ADD, FN_ADD);
                site = 0x0000002300000002ull;
                goto attend;
            }
        }
    }
    r0 = r0 + 0x00000026u;
    t = r0;
    switch (fn_ror(t - 0x0000002Bu, 2u)) {
    case 0u: {
        goto L_0000002A;
    }
    case 1u: {
        goto L_0000002E;
    }
    default: break;
    }
    r[0] = r0; cx->flag_a = a_0000001C; cx->flag_b = b_0000001C; FN_KINDS(FN_ADD, FN_ADD, FN_ADD);
    return fn_jump(r, cx, mem, t);
L_0000002A:;
    cx->fuel -= 2;
    {
        const uint32_t s = (r1 >> 3u);
        c = (uint64_t)r1 << 30u;
        nz = s;
        r0 = s;
    }
    t = r14;
    r[0] = r0; cx->nz = nz; cx->carry = c; cx->flag_a = a_0000001C; cx->flag_b = b_0000001C; FN_KINDS(FN_WORD, FN_WORD, FN_ADD);
    return t;
L_0000002E:;
    cx->fuel -= 2;
    r0 = r0 * r1;
    nz = r0;
    t = r14;
    r[0] = r0; cx->nz = nz; cx->flag_a = a_0000001C; cx->flag_b = b_0000001C; FN_KINDS(FN_WORD, FN_ADD, FN_ADD);
    return t;
L_00000034:;
    cx->fuel -= 1;
    t = 0x00000038u;
    if (t == 0x00000038u) {
        cx->flag_a = a_00000018; cx->flag_b = b_00000018; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
        FN_TAIL(0x00000038u, fn_main_00000038(r, cx, mem, 0u));
    }
    cx->flag_a = a_00000018; cx->flag_b = b_00000018; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
    return fn_jump(r, cx, mem, t);
attend:;
    t = fn_attend(r, cx, mem, site, 1u);
    entry = cx->again;
    if (entry == 0u) return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_00000018;
    }
    default: return fn_lost(cx, 1u, entry);
    }
}

/* main 00000038 ARM */
uint32_t FN_ABI fn_main_00000038(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r14;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[2u] != 0u)) return fn_enter(r, cx, mem, 2u);
E_00000038:;
    if (FN_UNLIKELY((cx->fuel -= 2) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000038u, 2u);
        if (t != 0x00000038u) return t;
    }
    r14 = r[14];
    r0 = 0u;
    t = r14;
    r[0] = r0;
    return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_00000038;
    }
    default: return fn_lost(cx, 2u, entry);
    }
}

/* main 00000040 ARM */
uint32_t FN_ABI fn_main_00000040(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r1, r4, r5, r13, r14;
    uint64_t site;
    uint32_t a_00000048, b_00000048;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[3u] != 0u)) return fn_enter(r, cx, mem, 3u);
E_00000040:;
    if (FN_UNLIKELY((cx->fuel -= 7) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000040u, 7u);
        if (t != 0x00000040u) return t;
    }
    r0 = r[0]; r1 = r[1]; r4 = r[4]; r5 = r[5]; r13 = r[13]; r14 = r[14];
    {
        const uint32_t a = (r13 - 12u) & ~3u;
        const uintptr_t p = FN_WRITE_PAGE(a);
        r13 -= 12u;
        if (FN_LIKELY(FN_SPAN(p, a, 12u))) {
            FN_WR32(p, a, r4); FN_WR32_AT(p, a, 4u, r5); FN_WR32_AT(p, a, 8u, r14);
        } else {
            r[4] = r4; r[5] = r5; r[14] = r14;
            if (FN_UNLIKELY(fn_store_many(r, cx, a, 0x4030u, 0x0000004000000006ull))) {
                r[13] = r13;
                site = 0x0000004400000006ull;
                goto attend;
            }
        }
    }
    {
        const uint32_t a = r0 & ~3u;
        const uintptr_t p = FN_READ_PAGE(a);
        r0 += 8u;
        if (FN_LIKELY(FN_SPAN(p, a, 8u))) {
            r4 = FN_RD32(p, a); r5 = FN_RD32_AT(p, a, 4u);
        } else {
            const uint32_t q = fn_load_many(r, cx, a, 0x30u, 0x0000004400000005ull);
            r4 = r[4]; r5 = r[5];
            if (FN_UNLIKELY(q)) {
                r[0] = r0; r[4] = r4; r[5] = r5; r[13] = r13;
                site = 0x0000004800000005ull;
                goto attend;
            }
        }
    }
    a_00000048 = r4; b_00000048 = r5;
    r4 = a_00000048 - b_00000048;
    if (a_00000048 != b_00000048) {
        r0 = r4 * r5 + r0;
    }
    {
        const uint32_t a = r0, y = r4;
        const uintptr_t p = FN_READ_PAGE(a), o = FN_WRITE_PAGE(a);
        if (FN_LIKELY(p != 0u && FN_DIRECT(o, a, 4u))) { r5 = FN_RD32(p, a); FN_WR32(o, a, y); }
        else {
            const uint64_t q = fn_load_slow(cx, a, FN_U32, 0x0000005000000002ull);
            const uint32_t s = fn_store_slow(cx, a, FN_U32, y, 0x0000005000000002ull);
            r5 = (uint32_t)q;
            if (FN_UNLIKELY((uint32_t)(q >> 32) | s)) {
                r[0] = r0; r[4] = r4; r[5] = r5; r[13] = r13; cx->flag_a = a_00000048; cx->flag_b = b_00000048; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
                site = 0x0000005400000002ull;
                goto attend;
            }
        }
    }
    {
        const uint64_t s = (uint64_t)r0 * r1;
        r4 = (uint32_t)s; r5 = (uint32_t)(s >> 32);
    }
    {
        const uint32_t a = r13 & ~3u;
        const uintptr_t p = FN_READ_PAGE(a);
        r13 += 12u;
        if (FN_LIKELY(FN_SPAN(p, a, 12u))) {
            r4 = FN_RD32(p, a); r5 = FN_RD32_AT(p, a, 4u); t = FN_RD32_AT(p, a, 8u) & ~3u;
        } else {
            const uint32_t q = fn_load_many(r, cx, a, 0x8030u, 0x0000005800000000ull);
            r4 = r[4]; r5 = r[5]; t = r[15] & ~3u;
            if (FN_UNLIKELY(q)) {
                r[0] = r0; r[4] = r4; r[5] = r5; r[13] = r13; cx->flag_a = a_00000048; cx->flag_b = b_00000048; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
                site = (uint64_t)t << 32;
                goto attend;
            }
        }
    }
    r[0] = r0; r[4] = r4; r[5] = r5; r[13] = r13; cx->flag_a = a_00000048; cx->flag_b = b_00000048; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
    return t;
attend:;
    t = fn_attend(r, cx, mem, site, 3u);
    entry = cx->again;
    if (entry == 0u) return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_00000040;
    }
    default: return fn_lost(cx, 3u, entry);
    }
}
/* ==== fn_table.c */
/* Generated. Do not edit: change the generator. */
#include "fn_functions.h"

uint32_t FN_ABI fn_main_00000000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000018(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000038(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000040(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);

static const FnProgram programs[] = {
    {"main", 0x00000000u, 92u},
};

static const FnRange ranges[] = {
    {0x00000000u, 0x00000018u},
    {0x00000018u, 0x00000026u},
    {0x0000002Au, 0x00000032u},
    {0x00000034u, 0x00000036u},
    {0x00000038u, 0x00000040u},
    {0x00000040u, 0x0000005Cu},
};

static const FnFunction functions[] = {
    {0x00000001u, 0u, 12u, 0u, 1u, 0x34C2183A2D2C2910ull, fn_main_00000000},
    {0x00000019u, 0u, 12u, 1u, 3u, 0x7E29073B4166D5B2ull, fn_main_00000018},
    {0x00000038u, 0u, 2u, 4u, 1u, 0x85F5D37A53BF20C7ull, fn_main_00000038},
    {0x00000040u, 0u, 7u, 5u, 1u, 0xBB6BAA44F7782B29ull, fn_main_00000040},
};

static const FnEntry entries[] = {
    {0x00000001u, 0u, 1u, 0u},
    {0x00000007u, 0u, 2u, 2u},
    {0x0000000Du, 0u, 3u, 1u},
    {0x00000019u, 1u, 1u, 0u},
    {0x00000038u, 2u, 1u, 0u},
    {0x00000040u, 3u, 1u, 0u},
};

const FnBundle fn_bundle = {
    FN_ABI_VERSION, 4u, 9u, 1u, 4u, 6u, 6u,
    programs, functions, entries, ranges
};
/* ==== fn_functions.h */
/* Generated. Do not edit: change the generator. */
#pragma once
#include "function_abi.h"

#ifdef __cplusplus
extern "C" {
#endif
extern const FnBundle fn_bundle;
#ifdef __cplusplus
}
#endif
