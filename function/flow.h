// SPDX-License-Identifier: MIT
// flow.h — what one instruction does to control flow and to known values.
//
// Function discovery follows code before anything runs. To do that it needs a
// little of the machine state: which registers hold a constant, the return
// address, a bounded index or a jump table element, and which states of the
// condition flags are possible. This file holds that state and its transfer
// function. It knows nothing about functions, images or consoles, and nothing
// about time: no cycle cost is used or produced.
#pragma once

#include <cstdint>
#include <vector>

#include "arm_ir.h"

namespace arm_function {

enum class Arch : uint8_t { V4T, V5TE };

// Read access to one program's bytes at their run address.
struct Bytes {
    uint32_t base = 0;
    const uint8_t* data = nullptr;
    uint32_t size = 0;
    bool in(uint32_t at, uint32_t n) const {
        return at >= base && uint64_t(at - base) + n <= size;
    }
    uint32_t u8(uint32_t at) const { return data[at - base]; }
    uint32_t u16(uint32_t at) const { return u8(at) | u8(at + 1) << 8; }
    uint32_t u32(uint32_t at) const { return u16(at) | u16(at + 2) << 16; }
};

// A value that is known well enough to follow.
struct Value {
    enum Kind : uint8_t {
        Any,      // nothing known
        Link,     // the return address the function was entered with
        Const,    // base
        Index,    // base + step * k, for k below count (count 0: no bound known)
        Element,  // sum + (what is stored at base + step * k) << shift
    };
    Kind kind = Any;
    uint8_t width = 0;      // Element: bytes per element
    uint8_t shift = 0;      // Element
    bool is_signed = false; // Element
    uint32_t base = 0, step = 0, count = 0, sum = 0;
    bool operator==(const Value&) const = default;
    static Value constant(uint32_t v) { Value r; r.kind = Const; r.base = v; return r; }
    static Value link() { Value r; r.kind = Link; return r; }
};

// Which of the sixteen states of NZCV pass a condition: bit k is state k.
uint16_t passing(armv4t::Cond cond);

struct State {
    Value reg[15];
    uint16_t flags = 0xffff;    // possible states of NZCV
    bool flags_known = false;   // set by this function, not left over from the caller
    uint16_t written = 0;       // registers that some path has given a meaning
    // The flags come from comparing this register with a constant.
    uint8_t compared = 0xff;
    uint32_t limit = 0;
    // Their sign is that of this register, the result of a subtraction.
    uint8_t signed_by = 0xff;
    bool sp_known = true;
    int32_t sp = 0;             // relative to the entry
    struct Slot { int32_t at; Value value; bool operator==(const Slot&) const = default; };
    std::vector<Slot> stack;    // sorted by address; only known values

    static State entry();
    bool join(const State& other);          // true when this one changed
    void compare_applies();                 // turn what the flags prove into a bound
};

enum class Kind : uint8_t {
    Plain,      // goes on to the next instruction
    Branch,     // to a known address, same instruction set
    Call,       // to a known address, comes back
    Jump,       // to a computed address, does not come back
    CallAny,    // to a computed address, comes back
    Return,     // to the address the function was entered with
    Exception,  // leaves the processor mode as well
    Trap,       // SWI: comes back
    Invalid,    // not an instruction of this architecture
};

struct Step {
    armv4t::Instr insn{};
    Kind kind = Kind::Plain;
    uint8_t size = 4;
    bool conditional = false;       // may also go on to the next instruction
    bool never = false;             // the flags rule it out: it only goes on
    bool odd = false;               // legal bits, but no compiler or assembler writes this
    uint32_t target = 0;            // Branch, Call: bit 0 is Thumb
    uint32_t back = 0;              // Call, CallAny: where it comes back; bit 0 is Thumb
    Value where;                    // Jump, CallAny: the computed address
    bool exchanges = false;         // bit 0 of the computed address chooses the instruction set
    uint32_t literal = 0;           // address of a literal it reads, or 0
    uint8_t literal_size = 0;
    uint32_t formed = 0;            // a constant that this instruction made
    bool has_formed = false;
    bool from_pc = false;           // it made the constant from the program counter
    std::vector<uint32_t> stored;   // constants written to memory or left for an exception return
    uint16_t reads = 0;             // registers whose value it uses (saving them is no use)
};

// Decode the instruction at pc and apply it to the state. Afterwards the state
// is the one the next instruction starts with, if the step gets there. Both
// halves of a Thumb BL or BLX are one step. For a step that leaves, taken is the
// state at the place it goes to.
Step apply(const Bytes& code, Arch arch, uint32_t pc, bool thumb, State& state, State& taken);

}  // namespace arm_function
