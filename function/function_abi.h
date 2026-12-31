// SPDX-License-Identifier: MIT
// function_abi.h - the contract between generated guest functions and the code
// that runs them. Plain C, included by every generated file.
//
// One host function stands for one guest function:
//
//     next = fn_name(r, cx, mem, entry)
//
// It returns the guest address that runs next, with bit 0 set for Thumb. A
// caller compares that with its own return address and hands anything else to
// its own caller. So a return, a jump out of a call chain, a thread switch and
// missing code all leave by the same path.
//
//   r      the engine's own register array, r0..r15. There is no second copy.
//   cx     the rest of a CPU's state that generated code touches. One per CPU.
//   mem    for each 4 KB page of the guest, where the host keeps it.
//   entry  0 for a call. 1 starts the function too, but the caller has looked at
//          its code already. Above that, one of the function's other entries.
//
// Inside a body the registers are host variables. A boundary is every place
// where control leaves the body or may do so: a call, a return, a jump out, a
// safepoint, a single step. At a boundary the guest state is complete: each
// register and flag that the body changed is in r and cx, also those that no
// known code reads, because a patch may read them. The program counter is in
// the value that is handed over; r[15] is written only when nobody runs.
//
// Flags are three independent parts: N with Z, C, and V. Each is kept as the
// operands of the instruction that set it, or as one word (below). Nothing is
// computed until somebody asks.
#ifndef ARM_RECOMP_FUNCTION_ABI_H
#define ARM_RECOMP_FUNCTION_ABI_H

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FN_ABI_VERSION 2u

// ---- Host ---------------------------------------------------------------------

#if defined(__GNUC__) || defined(__clang__)
#define FN_LIKELY(x) __builtin_expect(!!(x), 1)
#define FN_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define FN_INLINE static inline __attribute__((always_inline, unused))
#define FN_OUTLINE __attribute__((noinline))
#else
#define FN_LIKELY(x) (x)
#define FN_UNLIKELY(x) (x)
#define FN_INLINE static inline
#define FN_OUTLINE
#endif

// The System V convention passes four arguments in registers and asks a body to
// save fewer registers than the Windows one. Bodies and the functions that they
// call use it wherever the compiler can. FN_PORTABLE_CALLS turns it off.
#if !defined(FN_ABI) && !defined(FN_PORTABLE_CALLS) && defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#define FN_ABI __attribute__((sysv_abi))
#elif !defined(FN_ABI)
#define FN_ABI
#endif

#if !defined(FN_PORTABLE_CALLS) && defined(__has_attribute)
#if __has_attribute(musttail)
#define FN_HAS_TAIL 1
#endif
#endif

// ---- State --------------------------------------------------------------------

// Results that are no guest address: ARM code is word aligned, and bit 0 set
// means Thumb.
#define FN_LEAVE 0xfffffffeu    // everybody returns to the outermost runner, which knows why; the state is whole
#define FN_NOWHERE 0xfffffffau  // no address

// Where the host keeps a page: host address less guest address, or 0. A page
// with a value is plain memory. An access to it has no effect but the data.
typedef struct FnPage {
    uintptr_t read, write;
} FnPage;

// How cx holds one part of the flags.
enum { FN_WORD, FN_SUB, FN_ADD };
enum { FN_KIND_NZ, FN_KIND_C, FN_KIND_V };

typedef struct FnContext {
    int32_t fuel;           // guest cycles left; generated code pays a block before it runs
    int32_t depth;          // host calls and runners that may still nest; the engine sets it for its host stack
    const uint8_t* code;    // for each function: 0 runs, anything else goes through fn_enter
    uint32_t attention;     // set by anybody who wants the CPU to stop after this instruction
    uint8_t kind[4];        // FN_WORD, or what flag_a and flag_b are the operands of
    uint32_t flag_a, flag_b;
    uint32_t overflow;      // V: bit 31
    uint64_t nz;            // Z: the low word is zero. N: bit 31 or bit 63
    uint64_t carry;         // C: bit 32
    uint32_t* status;       // the engine's status register; N, Z, C, V and T in it are stale while a body runs
    uint32_t again;         // from fn_attend: the entry where this body goes on, or 0
    uint64_t site;          // of the last access that went to the engine
    void* runner;
} FnContext;

typedef uint32_t (FN_ABI *FnBody)(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry);

// ---- Generated tables ---------------------------------------------------------

enum {
    FN_ENTRY_START,         // the function itself
    FN_ENTRY_BACK,          // where a call, an exception or a single step comes back
    FN_ENTRY_LOOP,          // the head of a loop
    FN_ENTRY_POLL,          // a safepoint that bounds a long path
    FN_ENTRY_RESUME         // an address that a thread or a handler returns to
};

typedef struct FnRange { uint32_t first, end; } FnRange;

// Entries are sorted by address. Those of programs that share addresses stand
// next to each other.
typedef struct FnEntry {
    uint32_t pc;            // bit 0: Thumb
    uint32_t function;
    uint32_t index;         // the body's entry argument
    uint32_t kind;
} FnEntry;

// A function is what its bytes say: the ranges are its instructions and every
// constant and table that went into the body, and the hash covers them.
typedef struct FnFunction {
    uint32_t start;         // bit 0: Thumb
    uint32_t program;
    uint32_t instructions;
    uint32_t range, ranges;
    uint64_t hash;
    FnBody body;
} FnFunction;

typedef struct FnProgram {
    const char* name;
    uint32_t base, size;
} FnProgram;

typedef struct FnBundle {
    uint32_t version, arch;         // 4: ARMv4T, 5: ARMv5TE
    uint32_t longest_path;          // most instructions between two safepoints
    uint32_t programs, functions, entries, ranges;
    const FnProgram* program;
    const FnFunction* function;
    const FnEntry* entry;
    const FnRange* range;
} FnBundle;

// ---- What generated code calls ---------------------------------------------------

// A site is the address of the instruction (bit 0: Thumb) in the high word, and
// what the block has paid for the instructions after it in the low word.
#define FN_SITE_PC(site) ((uint32_t)((site) >> 32))
#define FN_SITE_REST(site) ((uint32_t)(site))

enum { FN_U8, FN_U16, FN_U32, FN_S8, FN_S16 };

// Accesses to anything that is no plain memory, and to odd addresses. A result
// other than 0 in the high word of a load, or from the others, asks the body to
// leave after this instruction: it publishes and calls fn_attend. A body holds no
// copy of the fuel, so the engine may change it in any of these calls.
uint64_t FN_ABI fn_load_slow(FnContext* cx, uint32_t address, uint32_t type, uint64_t site);
uint32_t FN_ABI fn_store_slow(FnContext* cx, uint32_t address, uint32_t type, uint32_t value, uint64_t site);
// Registers of a list, lowest first, between r and memory.
uint32_t FN_ABI fn_load_many(uint32_t* r, FnContext* cx, uint32_t address, uint32_t list, uint64_t site);
uint32_t FN_ABI fn_store_many(uint32_t* r, FnContext* cx, uint32_t address, uint32_t list, uint64_t site);

// For all of these the state is complete, and the result is the next address.
// A safepoint whose block was paid but cannot be covered. The result pc: go on.
uint32_t FN_ABI fn_poll(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t pc, uint32_t cost);
// After an access that asked for it. site is where the CPU goes on: the next
// instruction, or what a load into the program counter has loaded.
uint32_t FN_ABI fn_attend(uint32_t* r, FnContext* cx, const FnPage* mem, uint64_t site, uint32_t function);
// A call to a function whose code byte is not 0.
uint32_t FN_ABI fn_enter(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t function);
// A call and a jump to an address that the generator could not tie to a body.
uint32_t FN_ABI fn_call(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t target);
uint32_t FN_ABI fn_jump(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t target);
// One instruction in the reference interpreter.
uint32_t FN_ABI fn_step(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t pc);
uint32_t FN_ABI fn_swi(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t pc, uint32_t next);
// MSR to the status register beyond the flags; mask as in the instruction.
uint32_t FN_ABI fn_set_status(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t value, uint32_t mask, uint32_t next);
// MCR, MRC and CDP. what: FN_COPROCESSOR.
uint32_t FN_ABI fn_coprocessor(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t what, uint32_t next);
enum { FN_MCR, FN_MRC, FN_CDP };
#define FN_COPROCESSOR(op, cp, op1, crn, crm, op2, rd) \
    ((uint32_t)(op) << 28 | (uint32_t)(cp) << 20 | (uint32_t)(op1) << 16 | (uint32_t)(crn) << 12 | \
     (uint32_t)(crm) << 8 | (uint32_t)(op2) << 4 | (uint32_t)(rd))
// No more calls may nest. Everybody leaves, and the outermost runner goes on at
// the target. The nearest one would be as deep as this, and so would every call
// that it makes.
uint32_t FN_ABI fn_deep(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t target);
// An entry number that the body does not have.
uint32_t FN_ABI fn_lost(FnContext* cx, uint32_t function, uint32_t entry);

// ---- Calls --------------------------------------------------------------------

// The state is complete here, so leaving in place of the call loses nothing.
#define FN_CALL(target, call) \
    do { \
        if (FN_UNLIKELY(--cx->depth < 0)) { ++cx->depth; return fn_deep(r, cx, mem, (target)); } \
        t = (call); \
        ++cx->depth; \
    } while (0)

// A jump to another function takes no host stack where the compiler promises
// that. Elsewhere it counts like a call.
#if defined(FN_HAS_TAIL)
#define FN_TAIL(target, call) __attribute__((musttail)) return call
#else
#define FN_TAIL(target, call) do { FN_CALL(target, call); return t; } while (0)
#endif

// ---- Memory -------------------------------------------------------------------

// A consumer that must know about stores which its pages take directly defines
// FN_STORED in the header that FN_CONSUMER_HEADER names. It must have no effect
// on guest state.
#if defined(FN_CONSUMER_HEADER)
#include FN_CONSUMER_HEADER
#endif
#if !defined(FN_STORED)
#define FN_STORED(cx, mem, address, bytes, value) ((void)0)
#endif

#define FN_READ_PAGE(a) (mem[(a) >> 12].read)
#define FN_WRITE_PAGE(a) (mem[(a) >> 12].write)
// One value of n bytes. An aligned one never crosses a page.
#define FN_DIRECT(p, a, n) ((p) != 0u && ((a) & ((n) - 1u)) == 0u)
// Several words from an aligned address on.
#define FN_SPAN(p, a, n) ((p) != 0u && ((a) & 4095u) <= 4096u - (n))

#if !defined(FN_PORTABLE_MEMORY) && !((defined(__GNUC__) || defined(__clang__)) && \
    defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define FN_PORTABLE_MEMORY 1
#endif

#if !defined(FN_PORTABLE_MEMORY)
typedef uint16_t __attribute__((may_alias)) fn_half;
typedef uint32_t __attribute__((may_alias)) fn_word;
#define FN_RD8(p, a) ((uint32_t)*(const uint8_t*)((p) + (a)))
#define FN_RD16(p, a) ((uint32_t)*(const fn_half*)((p) + (a)))
#define FN_RD32(p, a) (*(const fn_word*)((p) + (a)))
#define FN_PUT8(p, a, v) ((void)(*(uint8_t*)((p) + (a)) = (uint8_t)(v)))
#define FN_PUT16(p, a, v) ((void)(*(fn_half*)((p) + (a)) = (uint16_t)(v)))
#define FN_PUT32(p, a, v) ((void)(*(fn_word*)((p) + (a)) = (v)))
#else
FN_INLINE uint32_t fn_get(uintptr_t at, uint32_t bytes) {
    const uint8_t* from = (const uint8_t*)at;
    uint32_t value = 0u, k;
    for (k = 0u; k < bytes; ++k) value |= (uint32_t)from[k] << 8u * k;
    return value;
}
FN_INLINE void fn_put(uintptr_t at, uint32_t bytes, uint32_t value) {
    uint8_t* to = (uint8_t*)at;
    uint32_t k;
    for (k = 0u; k < bytes; ++k) to[k] = (uint8_t)(value >> 8u * k);
}
#define FN_RD8(p, a) fn_get((p) + (a), 1u)
#define FN_RD16(p, a) fn_get((p) + (a), 2u)
#define FN_RD32(p, a) fn_get((p) + (a), 4u)
#define FN_PUT8(p, a, v) fn_put((p) + (a), 1u, (v))
#define FN_PUT16(p, a, v) fn_put((p) + (a), 2u, (v))
#define FN_PUT32(p, a, v) fn_put((p) + (a), 4u, (v))
#endif
#define FN_WR8(p, a, v) do { FN_PUT8(p, a, v); FN_STORED(cx, mem, a, 1u, (v) & 0xffu); } while (0)
#define FN_WR16(p, a, v) do { FN_PUT16(p, a, v); FN_STORED(cx, mem, a, 2u, (v) & 0xffffu); } while (0)
#define FN_WR32(p, a, v) do { FN_PUT32(p, a, v); FN_STORED(cx, mem, a, 4u, v); } while (0)
// One of the words of a span: no carry from the offset can leave the page.
#define FN_RD32_AT(p, a, offset) FN_RD32((p) + (offset), a)
#define FN_WR32_AT(p, a, offset, v) \
    do { FN_PUT32((p) + (offset), a, v); FN_STORED(cx, mem, (a) + (offset), 4u, v); } while (0)

// ---- Flags --------------------------------------------------------------------

#define FN_STATUS_Q (1u << 27)
// Q, I, F and the mode: what the status register itself holds while a body runs.
#define FN_STATUS_KEPT 0x080000dfu

#define FN_SUB_CARRY(a, b) ((uint64_t)(uint32_t)(a) + ((uint64_t)1 << 32) - (uint32_t)(b))
#define FN_ADD_CARRY(a, b) ((uint64_t)(uint32_t)(a) + (uint32_t)(b))
#define FN_SUB_OVERFLOW(a, b) (((a) ^ (b)) & ((a) ^ ((a) - (b))))
#define FN_ADD_OVERFLOW(a, b) (~((a) ^ (b)) & ((a) ^ ((a) + (b))))
#define FN_C(word) ((uint32_t)((word) >> 32) & 1u)
#define FN_N(word) (((uint32_t)((word) >> 32) | (uint32_t)(word)) >> 31)
// From a status register value.
#define FN_NZ_OF(s) ((uint64_t)((s) & 0x80000000u) << 32 | (~(s) & 0x40000000u))
#define FN_CARRY_OF(s) ((uint64_t)((s) & 0x20000000u) << 3)
#define FN_OVERFLOW_OF(s) ((s) << 3)
#define FN_KINDS(nz, c, v) (cx->kind[0] = (nz), cx->kind[1] = (c), cx->kind[2] = (v), cx->kind[3] = 0u)

FN_INLINE uint64_t fn_nz(const FnContext* cx) {
    if (cx->kind[FN_KIND_NZ] == FN_WORD) return cx->nz;
    return cx->kind[FN_KIND_NZ] == FN_SUB ? cx->flag_a - cx->flag_b : cx->flag_a + cx->flag_b;
}
FN_INLINE uint64_t fn_carry(const FnContext* cx) {
    if (cx->kind[FN_KIND_C] == FN_WORD) return cx->carry;
    return cx->kind[FN_KIND_C] == FN_SUB ? FN_SUB_CARRY(cx->flag_a, cx->flag_b) : FN_ADD_CARRY(cx->flag_a, cx->flag_b);
}
FN_INLINE uint32_t fn_overflow(const FnContext* cx) {
    if (cx->kind[FN_KIND_V] == FN_WORD) return cx->overflow;
    return cx->kind[FN_KIND_V] == FN_SUB ? FN_SUB_OVERFLOW(cx->flag_a, cx->flag_b) : FN_ADD_OVERFLOW(cx->flag_a, cx->flag_b);
}
// The four flags as they stand in a status register.
FN_INLINE uint32_t fn_flags(const FnContext* cx) {
    const uint64_t nz = fn_nz(cx);
    return FN_N(nz) << 31 | (uint32_t)((uint32_t)nz == 0u) << 30 | FN_C(fn_carry(cx)) << 29 | fn_overflow(cx) >> 31 << 28;
}

// ---- Arithmetic ---------------------------------------------------------------

FN_INLINE uint32_t fn_ror(uint32_t v, uint32_t n) { n &= 31u; return n ? v >> n | v << (32u - n) : v; }
FN_INLINE uint32_t fn_asr(uint32_t v, uint32_t n) {     // n: 0 to 31
#if defined(__GNUC__) || defined(__clang__)
    return (uint32_t)((int32_t)v >> n);
#else
    return n && v >> 31 ? v >> n | 0xffffffffu << (32u - n) : v >> n;
#endif
}
// Shifts by the low byte of a register, and the carry word that they leave; k is
// the carry word before.
FN_INLINE uint32_t fn_lsl_by(uint32_t v, uint32_t n) { return n < 32u ? v << n : 0u; }
FN_INLINE uint32_t fn_lsr_by(uint32_t v, uint32_t n) { return n < 32u ? v >> n : 0u; }
FN_INLINE uint32_t fn_asr_by(uint32_t v, uint32_t n) { return fn_asr(v, n < 32u ? n : 31u); }
FN_INLINE uint64_t fn_lsl_carry(uint32_t v, uint32_t n, uint64_t k) { return !n ? k : n <= 32u ? (uint64_t)v << n : 0u; }
FN_INLINE uint64_t fn_lsr_carry(uint32_t v, uint32_t n, uint64_t k) { return !n ? k : n <= 32u ? (uint64_t)v << (33u - n) : 0u; }
FN_INLINE uint64_t fn_asr_carry(uint32_t v, uint32_t n, uint64_t k) { return !n ? k : (uint64_t)v << (n <= 32u ? 33u - n : 1u); }
FN_INLINE uint64_t fn_ror_carry(uint32_t v, uint32_t n, uint64_t k) { return !n ? k : (uint64_t)v << (32u - ((n - 1u) & 31u)); }

FN_INLINE uint32_t fn_clz(uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return v ? (uint32_t)__builtin_clz(v) : 32u;
#else
    uint32_t n = 32u;
    for (; v; v >>= 1) --n;
    return n;
#endif
}
#define FN_LOW(v) ((int32_t)(int16_t)(uint16_t)(v))
#define FN_HIGH(v) ((int32_t)(int16_t)(uint16_t)((v) >> 16))
// Saturation is rare, and Q is in the status register itself.
FN_INLINE int32_t fn_saturate(FnContext* cx, int64_t v) {
    if (FN_UNLIKELY(v != (int32_t)v)) { *cx->status |= FN_STATUS_Q; return v < 0 ? INT32_MIN : INT32_MAX; }
    return (int32_t)v;
}
FN_INLINE uint32_t fn_sticky(FnContext* cx, int64_t v) {
    if (FN_UNLIKELY(v != (int32_t)v)) *cx->status |= FN_STATUS_Q;
    return (uint32_t)v;
}

#ifdef __cplusplus
}
#endif
#endif
