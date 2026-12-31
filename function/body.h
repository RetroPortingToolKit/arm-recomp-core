// SPDX-License-Identifier: MIT
// body.h - one guest function as one C function.
//
// Internal to the emitter. A body is built from the bytes and the function map:
// instructions, blocks, the places where it can be entered, what every point
// must know about registers and flags, and then the text.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "arm_recomp/cost_policy.hpp"
#include "discovery.h"

namespace arm_function {

// A function that a call or jump can go to directly.
struct Callee {
    uint32_t number = 0;
    std::string symbol;
};

struct EmittedEntry {
    uint32_t pc = 0;        // bit 0: Thumb
    uint32_t index = 0;
    uint32_t kind = 0;      // FN_ENTRY_*
};

struct EmittedBody {
    std::string text;
    std::vector<EmittedEntry> entries;
    std::vector<Range> identity;                // every byte that the text depends on
    std::vector<Callee> callees;
    unsigned instructions = 0;
    unsigned longest_path = 0;                  // most instructions between two safepoints
    unsigned polls = 0;                         // safepoints added to bound a path
    std::map<std::string, unsigned> lowered;    // instructions by operation
    std::map<std::string, unsigned> stepped;    // those that the reference interpreter runs
};

struct BodyInput {
    Arch arch = Arch::V5TE;
    Bytes bytes;
    const Function* function = nullptr;
    uint32_t number = 0;
    std::string symbol;
    std::string title;                                          // for the comment above the body
    const arm_recomp::CostPolicy* cost = nullptr;
    unsigned longest_path = 32;
    std::function<std::vector<Callee>(Entry)> functions_at;     // functions that start there
};

// Throws std::runtime_error when the map and the bytes do not agree, or when a
// place where control comes back would have no entry.
EmittedBody emit_body(const BodyInput& input);

}  // namespace arm_function
