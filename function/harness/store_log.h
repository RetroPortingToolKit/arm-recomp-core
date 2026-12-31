/* SPDX-License-Identifier: MIT */
/* store_log.h - lets the harness see what a body does on its own: the stores that
   it makes directly, and how it gets to other functions. Named by
   FN_CONSUMER_HEADER when generated code is built for the harness. */
#ifndef ARM_RECOMP_FUNCTION_STORE_LOG_H
#define ARM_RECOMP_FUNCTION_STORE_LOG_H
#ifdef __cplusplus
extern "C" {
#endif
void FN_ABI fn_harness_stored(FnContext* cx, uint32_t address, uint32_t bytes, uint32_t value);
enum { FN_HARNESS_CALLED, FN_HARNESS_CAME_BACK, FN_HARNESS_JUMPED };
void FN_ABI fn_harness_went(FnContext* cx, uint32_t how);
/* Through the table. known: the text has the address, not a register. */
void FN_ABI fn_harness_looked_up(FnContext* cx, uint32_t target, uint32_t jump, uint32_t known);
#ifdef __cplusplus
}
#endif
#define FN_STORED(cx, mem, address, bytes, value) fn_harness_stored(cx, address, bytes, value)

/* The same calls and jumps as in function_abi.h, counted. Only for generated
   code: the runner defines two of these names. A call has put the address where
   it comes back into r14. */
#if !defined(__cplusplus)
#if defined(__GNUC__)
#define FN_HARNESS_KNOWN(target) ((uint32_t)__builtin_constant_p(target))
#else
#define FN_HARNESS_KNOWN(target) 0u
#endif
#define FN_COUNTED_CALL(target, call) \
    do { \
        if (FN_UNLIKELY(--cx->depth < 0)) { ++cx->depth; return fn_deep(r, cx, mem, (target)); } \
        t = (call); \
        ++cx->depth; \
    } while (0)
#undef FN_CALL
#define FN_CALL(target, call) \
    do { \
        const uint32_t fn_back = r[14]; \
        fn_harness_went(cx, FN_HARNESS_CALLED); \
        FN_COUNTED_CALL(target, call); \
        if (t == fn_back) fn_harness_went(cx, FN_HARNESS_CAME_BACK); \
    } while (0)
#undef FN_TAIL
#if defined(FN_HAS_TAIL)
#define FN_TAIL(target, call) \
    do { fn_harness_went(cx, FN_HARNESS_JUMPED); __attribute__((musttail)) return call; } while (0)
#else
#define FN_TAIL(target, call) \
    do { fn_harness_went(cx, FN_HARNESS_JUMPED); FN_COUNTED_CALL(target, call); return t; } while (0)
#endif
#define fn_call(r, cx, mem, target) (fn_harness_looked_up(cx, target, 0u, FN_HARNESS_KNOWN(target)), fn_call(r, cx, mem, target))
#define fn_jump(r, cx, mem, target) \
    (fn_harness_went(cx, FN_HARNESS_JUMPED), fn_harness_looked_up(cx, target, 1u, FN_HARNESS_KNOWN(target)), fn_jump(r, cx, mem, target))
#endif
#endif
