/* SPDX-License-Identifier: MIT */
/* ==== fn_000.c */
/* Generated. Do not edit: change the generator. */
#include "function_abi.h"

uint32_t FN_ABI fn_main_00000000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_0000000C(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000024(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000040(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000068(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_0000007C(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000098(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_overlay_a_00001000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_overlay_b_00001000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);

/* main 00000000 ARM */
uint32_t FN_ABI fn_main_00000000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r1, r2, r14;
    uint64_t site;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[0u] != 0u)) return fn_enter(r, cx, mem, 0u);
E_00000000:;
    if (FN_UNLIKELY((cx->fuel -= 3) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000000u, 3u);
        if (t != 0x00000000u) return t;
    }
    r0 = r[0]; r1 = r[1]; r14 = r[14];
    {
        const uint32_t a = r0 + 0x4u;
        const uintptr_t p = FN_READ_PAGE(a);
        if (FN_LIKELY(FN_DIRECT(p, a, 4u))) r2 = FN_RD32(p, a);
        else {
            const uint64_t q = fn_load_slow(cx, a, FN_U32, 0x0000000000000002ull);
            r2 = (uint32_t)q;
            if (FN_UNLIKELY(q >> 32)) {
                r[2] = r2;
                site = 0x0000000400000002ull;
                goto attend;
            }
        }
    }
    r0 = r2 + (r1 << 2u);
    t = r14;
    r[0] = r0; r[2] = r2;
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
    default: return fn_lost(cx, 0u, entry);
    }
}

/* main 0000000C ARM */
uint32_t FN_ABI fn_main_0000000C(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r1, r2, r14;
    uint64_t site;
    uint32_t a_0000000C, b_0000000C, a_00000018, b_00000018;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[1u] != 0u)) return fn_enter(r, cx, mem, 1u);
E_0000000C:;
    if (FN_UNLIKELY((cx->fuel -= 2) < 0)) {
        t = fn_poll(r, cx, mem, 0x0000000Cu, 2u);
        if (t != 0x0000000Cu) return t;
    }
    r0 = r[0]; r1 = r[1]; r2 = r[2]; r14 = r[14];
    a_0000000C = r2; b_0000000C = 0u;
    if (a_0000000C == b_0000000C) {
        t = r14;
        cx->flag_a = a_0000000C; cx->flag_b = b_0000000C; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
        return t;
    }
    cx->flag_a = a_0000000C; cx->flag_b = b_0000000C; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
L_00000014:;
    cx->fuel -= 3;
P_00000014:;
    {
        const uint32_t a = r0;
        r0 = r0 + 0x1u;
        const uintptr_t p = FN_WRITE_PAGE(a);
        if (FN_LIKELY(FN_DIRECT(p, a, 1u))) FN_WR8(p, a, r1);
        else if (FN_UNLIKELY(fn_store_slow(cx, a, FN_U8, r1, 0x0000001400000002ull))) {
            r[0] = r0; r[2] = r2;
            site = 0x0000001800000002ull;
            goto attend;
        }
    }
    a_00000018 = r2; b_00000018 = 1u;
    r2 = a_00000018 - b_00000018;
    if (a_00000018 != b_00000018) {
        cx->flag_a = a_00000018; cx->flag_b = b_00000018; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
        if (FN_UNLIKELY((cx->fuel -= 3) < 0)) {
            r[0] = r0; r[2] = r2;
            t = fn_poll(r, cx, mem, 0x00000014u, 3u);
            if (t != 0x00000014u) return t;
            r0 = r[0]; r1 = r[1]; r2 = r[2]; r14 = r[14];
        }
        goto P_00000014;
    }
    cx->fuel -= 1;
    t = r14;
    r[0] = r0; r[2] = r2; cx->flag_a = a_00000018; cx->flag_b = b_00000018; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
    return t;
attend:;
    t = fn_attend(r, cx, mem, site, 1u);
    entry = cx->again;
    if (entry == 0u) return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_0000000C;
    }
    case 2u: {
        r0 = r[0]; r1 = r[1]; r2 = r[2]; r14 = r[14];
        goto L_00000014;
    }
    default: return fn_lost(cx, 1u, entry);
    }
}

/* main 00000024 ARM */
uint32_t FN_ABI fn_main_00000024(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r4, r13, r14;
    uint64_t site;
    uint32_t a_00000030, b_00000030;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[2u] != 0u)) return fn_enter(r, cx, mem, 2u);
E_00000024:;
    if (FN_UNLIKELY((cx->fuel -= 3) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000024u, 3u);
        if (t != 0x00000024u) return t;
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
            if (FN_UNLIKELY(fn_store_many(r, cx, a, 0x4010u, 0x0000002400000002ull))) {
                r[13] = r13;
                site = 0x0000002800000002ull;
                goto attend;
            }
        }
    }
    r4 = r0;
    r14 = 0x00000030u;
    r[4] = r4; r[13] = r13; r[14] = r14;
    FN_CALL(0x00000000u, fn_main_00000000(r, cx, mem, 0u));
    if (FN_UNLIKELY(t != 0x00000030u)) return t;
E_00000030:;
    if (FN_UNLIKELY((cx->fuel -= 2) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000030u, 2u);
        if (t != 0x00000030u) return t;
    }
    r0 = r[0]; r4 = r[4]; r13 = r[13];
    a_00000030 = r0; b_00000030 = r4;
    if (!((int32_t)a_00000030 > (int32_t)b_00000030)) {
        cx->flag_a = a_00000030; cx->flag_b = b_00000030; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
        goto L_00000038;
    }
    r14 = 0x00000038u;
    r[14] = r14; cx->flag_a = a_00000030; cx->flag_b = b_00000030; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
    FN_CALL(0x0000000Cu, fn_main_0000000C(r, cx, mem, 0u));
    if (FN_UNLIKELY(t != 0x00000038u)) return t;
E_00000038:;
    if (FN_UNLIKELY((cx->fuel -= 2) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000038u, 2u);
        if (t != 0x00000038u) return t;
    }
    r4 = r[4]; r13 = r[13];
    goto P_00000038;
L_00000038:;
    cx->fuel -= 2;
P_00000038:;
    {
        const uint32_t a = r4 + 0x6u;
        const uintptr_t p = FN_READ_PAGE(a);
        if (FN_LIKELY(FN_DIRECT(p, a, 2u))) r0 = FN_RD16(p, a);
        else {
            const uint64_t q = fn_load_slow(cx, a, FN_U16, 0x0000003800000001ull);
            r0 = (uint32_t)q;
            if (FN_UNLIKELY(q >> 32)) {
                r[0] = r0;
                site = 0x0000003C00000001ull;
                goto attend;
            }
        }
    }
    {
        const uint32_t a = r13 & ~3u;
        const uintptr_t p = FN_READ_PAGE(a);
        r13 += 8u;
        if (FN_LIKELY(FN_SPAN(p, a, 8u))) {
            r4 = FN_RD32(p, a); t = FN_RD32_AT(p, a, 4u);
        } else {
            const uint32_t q = fn_load_many(r, cx, a, 0x8010u, 0x0000003C00000000ull);
            r4 = r[4]; t = r[15];
            if (FN_UNLIKELY(q)) {
                r[0] = r0; r[4] = r4; r[13] = r13;
                site = (uint64_t)t << 32;
                goto attend;
            }
        }
    }
    r[0] = r0; r[4] = r4; r[13] = r13;
    return t;
attend:;
    t = fn_attend(r, cx, mem, site, 2u);
    entry = cx->again;
    if (entry == 0u) return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_00000024;
    }
    case 2u: {
        goto E_00000030;
    }
    case 3u: {
        goto E_00000038;
    }
    default: return fn_lost(cx, 2u, entry);
    }
}

/* main 00000040 ARM */
uint32_t FN_ABI fn_main_00000040(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r1, r14;
    uint64_t site;
    uint32_t a_00000040, b_00000040;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[3u] != 0u)) return fn_enter(r, cx, mem, 3u);
E_00000040:;
    if (FN_UNLIKELY((cx->fuel -= 2) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000040u, 2u);
        if (t != 0x00000040u) return t;
    }
    r0 = r[0]; r14 = r[14];
    a_00000040 = r0; b_00000040 = 2u;
    if (a_00000040 <= b_00000040) {
        t = (0x0000004Cu + (r0 << 2u)) & ~3u;
        switch (fn_ror(t - 0x0000004Cu, 2u)) {
        case 0u: {
            goto L_0000004C;
        }
        case 1u: {
            goto L_00000050;
        }
        case 2u: {
            goto L_00000054;
        }
        default: break;
        }
        cx->flag_a = a_00000040; cx->flag_b = b_00000040; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
        return fn_jump(r, cx, mem, t);
    }
    cx->fuel -= 1;
    cx->flag_a = a_00000040; cx->flag_b = b_00000040; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
    FN_TAIL(0x00000000u, fn_main_00000000(r, cx, mem, 0u));
L_0000004C:;
    cx->fuel -= 1;
    goto L_00000058;
L_00000050:;
    cx->fuel -= 1;
    goto L_00000060;
L_00000054:;
    cx->fuel -= 1;
    goto L_00000058;
L_00000058:;
    cx->fuel -= 2;
    r0 = ~0u;
    t = r14;
    r[0] = r0; cx->flag_a = a_00000040; cx->flag_b = b_00000040; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
    return t;
L_00000060:;
    cx->fuel -= 2;
    r1 = 0x02001000u;
    {
        const uint32_t a = r1 + (r0 << 2u);
        const uintptr_t p = FN_READ_PAGE(a);
        if (FN_LIKELY(FN_DIRECT(p, a, 4u))) t = FN_RD32(p, a);
        else {
            const uint64_t q = fn_load_slow(cx, a, FN_U32, 0x0000006400000000ull);
            t = (uint32_t)q;
            if (FN_UNLIKELY(q >> 32)) {
                r[1] = r1; cx->flag_a = a_00000040; cx->flag_b = b_00000040; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
                site = (uint64_t)t << 32;
                goto attend;
            }
        }
    }
    r[1] = r1; cx->flag_a = a_00000040; cx->flag_b = b_00000040; FN_KINDS(FN_SUB, FN_SUB, FN_SUB);
    return fn_jump(r, cx, mem, t);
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

/* main 00000068 ARM */
uint32_t FN_ABI fn_main_00000068(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r1, r2, r3, r14;
    uint64_t nz, c, site;
    uint32_t a_00000068, b_00000068;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[4u] != 0u)) return fn_enter(r, cx, mem, 4u);
E_00000068:;
    if (FN_UNLIKELY((cx->fuel -= 5) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000068u, 5u);
        if (t != 0x00000068u) return t;
    }
    r0 = r[0]; r1 = r[1]; r2 = r[2]; r3 = r[3]; r14 = r[14];
    a_00000068 = r0; b_00000068 = r2;
    r0 = a_00000068 + b_00000068;
    {
        const uint32_t a = r3;
        const uintptr_t p = FN_WRITE_PAGE(a);
        if (FN_LIKELY(FN_DIRECT(p, a, 4u))) FN_WR32(p, a, r0);
        else if (FN_UNLIKELY(fn_store_slow(cx, a, FN_U32, r0, 0x0000006C00000003ull))) {
            r[0] = r0; cx->flag_a = a_00000068; cx->flag_b = b_00000068; FN_KINDS(FN_ADD, FN_ADD, FN_ADD);
            site = 0x0000007000000003ull;
            goto attend;
        }
    }
    r1 = r1 + 0u + FN_C(FN_ADD_CARRY(a_00000068, b_00000068));
    {
        const uint32_t s = (r1 >> 1u);
        c = (uint64_t)r1 << 32u;
        nz = s;
        r1 = s;
    }
    t = r14;
    r[0] = r0; r[1] = r1; cx->nz = nz; cx->carry = c; cx->flag_a = a_00000068; cx->flag_b = b_00000068; FN_KINDS(FN_WORD, FN_WORD, FN_ADD);
    return t;
attend:;
    t = fn_attend(r, cx, mem, site, 4u);
    entry = cx->again;
    if (entry == 0u) return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_00000068;
    }
    default: return fn_lost(cx, 4u, entry);
    }
}

/* main 0000007C ARM */
uint32_t FN_ABI fn_main_0000007C(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r1, v;
    uint64_t nz, c;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[5u] != 0u)) return fn_enter(r, cx, mem, 5u);
E_0000007C:;
    if (FN_UNLIKELY((cx->fuel -= 3) < 0)) {
        t = fn_poll(r, cx, mem, 0x0000007Cu, 3u);
        if (t != 0x0000007Cu) return t;
    }
    nz = fn_nz(cx); c = fn_carry(cx); v = fn_overflow(cx);
    r0 = (*cx->status & FN_STATUS_KEPT) | FN_N(nz) << 31 | (uint32_t)((uint32_t)nz == 0u) << 30 | FN_C(c) << 29 | (v) >> 31 << 28;
    r1 = r0 | 0x80u;
    r[0] = r0; r[1] = r1;
    t = fn_set_status(r, cx, mem, r1, 1u, 0x00000088u);
    if (FN_UNLIKELY(t != 0x00000088u)) return t;
E_00000088:;
    if (FN_UNLIKELY((cx->fuel -= 1) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000088u, 1u);
        if (t != 0x00000088u) return t;
    }
    t = fn_swi(r, cx, mem, 0x00000088u, 0x0000008Cu);
    if (FN_UNLIKELY(t != 0x0000008Cu)) return t;
E_0000008C:;
    if (FN_UNLIKELY((cx->fuel -= 1) < 0)) {
        t = fn_poll(r, cx, mem, 0x0000008Cu, 1u);
        if (t != 0x0000008Cu) return t;
    }
    t = fn_coprocessor(r, cx, mem, FN_COPROCESSOR(FN_MCR, 15, 0, 7, 0, 4, 0), 0x00000090u);
    if (FN_UNLIKELY(t != 0x00000090u)) return t;
E_00000090:;
    if (FN_UNLIKELY((cx->fuel -= 1) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000090u, 1u);
        if (t != 0x00000090u) return t;
    }
    t = fn_step(r, cx, mem, 0x00000090u);
    if (FN_UNLIKELY(t != 0x00000094u)) return t;
E_00000094:;
    if (FN_UNLIKELY((cx->fuel -= 1) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000094u, 1u);
        if (t != 0x00000094u) return t;
    }
    t = fn_step(r, cx, mem, 0x00000094u);
    if (FN_UNLIKELY(t != 0x00000098u)) return t;
    return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_0000007C;
    }
    case 2u: {
        goto E_00000088;
    }
    case 3u: {
        goto E_0000008C;
    }
    case 4u: {
        goto E_00000090;
    }
    case 5u: {
        goto E_00000094;
    }
    default: return fn_lost(cx, 5u, entry);
    }
}

/* main 00000098 ARM */
uint32_t FN_ABI fn_main_00000098(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r3, r13, r14;
    uint64_t site;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[6u] != 0u)) return fn_enter(r, cx, mem, 6u);
E_00000098:;
    if (FN_UNLIKELY((cx->fuel -= 2) < 0)) {
        t = fn_poll(r, cx, mem, 0x00000098u, 2u);
        if (t != 0x00000098u) return t;
    }
    r3 = r[3]; r13 = r[13]; r14 = r[14];
    {
        const uint32_t a = (r13 - 8u) & ~3u;
        const uintptr_t p = FN_WRITE_PAGE(a);
        r13 -= 8u;
        if (FN_LIKELY(FN_SPAN(p, a, 8u))) {
            FN_WR32(p, a, r3); FN_WR32_AT(p, a, 4u, r14);
        } else {
            r[3] = r3; r[14] = r14;
            if (FN_UNLIKELY(fn_store_many(r, cx, a, 0x4008u, 0x0000009800000001ull))) {
                r[13] = r13;
                site = 0x0000009C00000001ull;
                goto attend;
            }
        }
    }
    r14 = 0x000000A0u;
    r[13] = r13; r[14] = r14;
    FN_CALL(0x00001000u, cx->code[7u] == 0u ? fn_overlay_a_00001000(r, cx, mem, 0u) : cx->code[8u] == 0u ? fn_overlay_b_00001000(r, cx, mem, 0u) : fn_call(r, cx, mem, 0x00001000u));
    if (FN_UNLIKELY(t != 0x000000A0u)) return t;
E_000000A0:;
    if (FN_UNLIKELY((cx->fuel -= 2) < 0)) {
        t = fn_poll(r, cx, mem, 0x000000A0u, 2u);
        if (t != 0x000000A0u) return t;
    }
    r13 = r[13];
    {
        const uint32_t a = r13 & ~3u;
        const uintptr_t p = FN_READ_PAGE(a);
        r13 += 8u;
        if (FN_LIKELY(FN_SPAN(p, a, 8u))) {
            r3 = FN_RD32(p, a); r14 = FN_RD32_AT(p, a, 4u);
        } else {
            const uint32_t q = fn_load_many(r, cx, a, 0x4008u, 0x000000A000000001ull);
            r3 = r[3]; r14 = r[14];
            if (FN_UNLIKELY(q)) {
                r[3] = r3; r[13] = r13; r[14] = r14;
                site = 0x000000A400000001ull;
                goto attend;
            }
        }
    }
    r[3] = r3; r[13] = r13; r[14] = r14;
    if (cx->code[7u] == 0u) FN_TAIL(0x00001000u, fn_overlay_a_00001000(r, cx, mem, 0u));
    if (cx->code[8u] == 0u) FN_TAIL(0x00001000u, fn_overlay_b_00001000(r, cx, mem, 0u));
    return fn_jump(r, cx, mem, 0x00001000u);
attend:;
    t = fn_attend(r, cx, mem, site, 6u);
    entry = cx->again;
    if (entry == 0u) return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_00000098;
    }
    case 2u: {
        goto E_000000A0;
    }
    default: return fn_lost(cx, 6u, entry);
    }
}
/* ==== fn_001.c */
/* Generated. Do not edit: change the generator. */
#include "function_abi.h"

uint32_t FN_ABI fn_overlay_a_00001000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);

/* overlay a 00001000 ARM */
uint32_t FN_ABI fn_overlay_a_00001000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r14;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[7u] != 0u)) return fn_enter(r, cx, mem, 7u);
E_00001000:;
    if (FN_UNLIKELY((cx->fuel -= 2) < 0)) {
        t = fn_poll(r, cx, mem, 0x00001000u, 2u);
        if (t != 0x00001000u) return t;
    }
    r14 = r[14];
    r0 = 1u;
    t = r14;
    r[0] = r0;
    return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_00001000;
    }
    default: return fn_lost(cx, 7u, entry);
    }
}
/* ==== fn_002.c */
/* Generated. Do not edit: change the generator. */
#include "function_abi.h"

uint32_t FN_ABI fn_overlay_b_00001000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);

/* overlay b 00001000 ARM */
uint32_t FN_ABI fn_overlay_b_00001000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r14;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[8u] != 0u)) return fn_enter(r, cx, mem, 8u);
E_00001000:;
    if (FN_UNLIKELY((cx->fuel -= 2) < 0)) {
        t = fn_poll(r, cx, mem, 0x00001000u, 2u);
        if (t != 0x00001000u) return t;
    }
    r14 = r[14];
    r0 = 2u;
    t = r14;
    r[0] = r0;
    return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_00001000;
    }
    default: return fn_lost(cx, 8u, entry);
    }
}
/* ==== fn_003.c */
/* Generated. Do not edit: change the generator. */
#include "function_abi.h"

uint32_t FN_ABI fn_main_00000000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_thumb_00002000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);

/* thumb 00002000 Thumb */
uint32_t FN_ABI fn_thumb_00002000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r4, r13, r14;
    uint64_t site;
    if (FN_UNLIKELY(entry != 0u)) goto enter;
    if (FN_UNLIKELY(cx->code[9u] != 0u)) return fn_enter(r, cx, mem, 9u);
E_00002000:;
    if (FN_UNLIKELY((cx->fuel -= 4) < 0)) {
        t = fn_poll(r, cx, mem, 0x00002001u, 4u);
        if (t != 0x00002001u) return t;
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
            if (FN_UNLIKELY(fn_store_many(r, cx, a, 0x4010u, 0x0000200100000003ull))) {
                r[13] = r13;
                site = 0x0000200300000003ull;
                goto attend;
            }
        }
    }
    {
        const uint32_t a = r0;
        const uintptr_t p = FN_READ_PAGE(a);
        if (FN_LIKELY(FN_DIRECT(p, a, 4u))) r4 = FN_RD32(p, a);
        else {
            const uint64_t q = fn_load_slow(cx, a, FN_U32, 0x0000200300000002ull);
            r4 = (uint32_t)q;
            if (FN_UNLIKELY(q >> 32)) {
                r[4] = r4; r[13] = r13;
                site = 0x0000200500000002ull;
                goto attend;
            }
        }
    }
    r14 = 0x00002009u;
    r[4] = r4; r[13] = r13; r[14] = r14;
    FN_CALL(0x00000000u, fn_main_00000000(r, cx, mem, 0u));
    if (FN_UNLIKELY(t != 0x00002009u)) return t;
E_00002008:;
    if (FN_UNLIKELY((cx->fuel -= 1) < 0)) {
        t = fn_poll(r, cx, mem, 0x00002009u, 1u);
        if (t != 0x00002009u) return t;
    }
    r13 = r[13];
    {
        const uint32_t a = r13 & ~3u;
        const uintptr_t p = FN_READ_PAGE(a);
        r13 += 8u;
        if (FN_LIKELY(FN_SPAN(p, a, 8u))) {
            r4 = FN_RD32(p, a); t = FN_RD32_AT(p, a, 4u);
        } else {
            const uint32_t q = fn_load_many(r, cx, a, 0x8010u, 0x0000200900000000ull);
            r4 = r[4]; t = r[15];
            if (FN_UNLIKELY(q)) {
                r[4] = r4; r[13] = r13;
                site = (uint64_t)t << 32;
                goto attend;
            }
        }
    }
    r[4] = r4; r[13] = r13;
    return t;
attend:;
    t = fn_attend(r, cx, mem, site, 9u);
    entry = cx->again;
    if (entry == 0u) return t;
enter:;
    switch (entry) {
    case 1u: {
        goto E_00002000;
    }
    case 2u: {
        goto E_00002008;
    }
    default: return fn_lost(cx, 9u, entry);
    }
}
/* ==== fn_table.c */
/* Generated. Do not edit: change the generator. */
#include "fn_functions.h"

uint32_t FN_ABI fn_main_00000000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_0000000C(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000024(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000040(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000068(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_0000007C(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_main_00000098(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_overlay_a_00001000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_overlay_b_00001000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);
uint32_t FN_ABI fn_thumb_00002000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);

static const FnProgram programs[] = {
    {"main", 0x00000000u, 172u},
    {"overlay a", 0x00001000u, 8u},
    {"overlay b", 0x00001000u, 8u},
    {"thumb", 0x00002000u, 10u},
};

static const FnRange ranges[] = {
    {0x00000000u, 0x0000000Cu},
    {0x0000000Cu, 0x00000024u},
    {0x00000024u, 0x00000040u},
    {0x00000040u, 0x00000068u},
    {0x000000A8u, 0x000000ACu},
    {0x00000068u, 0x0000007Cu},
    {0x0000007Cu, 0x00000098u},
    {0x00000098u, 0x000000A8u},
    {0x00001000u, 0x00001008u},
    {0x00001000u, 0x00001008u},
    {0x00002000u, 0x0000200Au},
};

static const FnFunction functions[] = {
    {0x00000000u, 0u, 3u, 0u, 1u, 0x08DD5E5EAF932B11ull, fn_main_00000000},
    {0x0000000Cu, 0u, 6u, 1u, 1u, 0x88C4618A90460D9Eull, fn_main_0000000C},
    {0x00000024u, 0u, 7u, 2u, 1u, 0x1E6A68AE3E3D2B68ull, fn_main_00000024},
    {0x00000040u, 0u, 10u, 3u, 2u, 0x97559A9B9E82A091ull, fn_main_00000040},
    {0x00000068u, 0u, 5u, 5u, 1u, 0x2945448F2E3EE7D1ull, fn_main_00000068},
    {0x0000007Cu, 0u, 7u, 6u, 1u, 0x3C967A72D63A85B3ull, fn_main_0000007C},
    {0x00000098u, 0u, 4u, 7u, 1u, 0x646B91D4B3B763D7ull, fn_main_00000098},
    {0x00001000u, 1u, 2u, 8u, 1u, 0x640A498BA708B8D2ull, fn_overlay_a_00001000},
    {0x00001000u, 2u, 2u, 9u, 1u, 0x6C73FB64E05A6279ull, fn_overlay_b_00001000},
    {0x00002001u, 3u, 5u, 10u, 1u, 0x2CA80C74AB23A7E4ull, fn_thumb_00002000},
};

static const FnEntry entries[] = {
    {0x00000000u, 0u, 1u, 0u},
    {0x0000000Cu, 1u, 1u, 0u},
    {0x00000014u, 1u, 2u, 2u},
    {0x00000024u, 2u, 1u, 0u},
    {0x00000030u, 2u, 2u, 1u},
    {0x00000038u, 2u, 3u, 1u},
    {0x00000040u, 3u, 1u, 0u},
    {0x00000068u, 4u, 1u, 0u},
    {0x0000007Cu, 5u, 1u, 0u},
    {0x00000088u, 5u, 2u, 1u},
    {0x0000008Cu, 5u, 3u, 1u},
    {0x00000090u, 5u, 4u, 1u},
    {0x00000094u, 5u, 5u, 1u},
    {0x00000098u, 6u, 1u, 0u},
    {0x000000A0u, 6u, 2u, 1u},
    {0x00001000u, 7u, 1u, 0u},
    {0x00001000u, 8u, 1u, 0u},
    {0x00002001u, 9u, 1u, 0u},
    {0x00002009u, 9u, 2u, 1u},
};

const FnBundle fn_bundle = {
    FN_ABI_VERSION, 5u, 6u, 4u, 10u, 19u, 11u,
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
