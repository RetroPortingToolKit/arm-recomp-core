// SPDX-License-Identifier: MIT
// host_steps.h - counts the instructions that this thread runs in one range of
// host code, by stepping the CPU there. Outside the range the CPU runs freely: a
// call out of the range sets a breakpoint where it returns. Only for x86-64
// Windows; elsewhere can() is false and nothing counts.
#pragma once

#include <cstdint>

#if defined(_WIN64) && defined(__x86_64__) && defined(__GNUC__)
#define FN_HOST_STEPS 1
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <x86intrin.h>
#endif

namespace arm_function::host_steps {

#if defined(FN_HOST_STEPS)

// One thread at a time. The handler must not allocate or lock, so no
// thread_local, which this compiler emulates.
struct State {
    uintptr_t first = 0, end = 0;
    uint64_t count = 0;
    bool arriving = false;              // stepping towards the range
    uintptr_t returns[1024];            // where calls out of the range come back
    unsigned depth = 0;
    bool lost = false;                  // more calls than that
};
inline State state;
constexpr DWORD64 trap_flag = 0x100u;

inline LONG CALLBACK stepped(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT& c = *e->ContextRecord;
    State& s = state;
    auto wait = [&] {                   // run freely until the last call comes back
        c.EFlags &= ~trap_flag;
        c.Dr0 = s.depth ? s.returns[s.depth - 1] : 0;
        c.Dr7 = (c.Dr7 & ~DWORD64(0xf0003u)) | (s.depth ? 1u : 0u);
    };
    if (c.Rip >= s.first && c.Rip < s.end) {
        if (s.depth && !s.arriving && c.Dr7 & 1u && c.Rip == s.returns[s.depth - 1]) --s.depth;
        c.Dr7 &= ~DWORD64(0xf0003u);
        s.arriving = false;
        ++s.count;
        c.EFlags |= trap_flag;
    } else if (s.arriving) {
        c.EFlags |= trap_flag;
    } else {
        const uintptr_t back = *reinterpret_cast<const uintptr_t*>(c.Rsp);
        if (back >= s.first && back < s.end) {
            if (s.depth < 1024) s.returns[s.depth++] = back;
            else s.lost = true;
        }
        wait();
    }
    c.Dr6 = 0;
    c.ContextFlags |= CONTEXT_DEBUG_REGISTERS;
    return EXCEPTION_CONTINUE_EXECUTION;
}
inline bool can() { return true; }
// All code from the first of these functions to the end of the last. The next
// one after the range says where that is.
inline void range(uintptr_t first, uintptr_t end) {
    state.first = first;
    state.end = end;
    static void* const handler = AddVectoredExceptionHandler(1, stepped);
    (void)handler;
}
inline void start() { state.count = 0; state.depth = 0; state.lost = false; }
// A function in the range is about to be called.
inline void arrive() {
    state.arriving = true;
    __writeeflags(__readeflags() | trap_flag);
}
inline uint64_t count() { return state.lost ? 0 : state.count; }

#else

inline bool can() { return false; }
inline void range(uintptr_t, uintptr_t) {}
inline void start() {}
inline void arrive() {}
inline uint64_t count() { return 0; }

#endif

}  // namespace arm_function::host_steps
