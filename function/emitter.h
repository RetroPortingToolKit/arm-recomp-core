// SPDX-License-Identifier: MIT
// emitter.h - C for the functions that discovery found.
//
// Each guest function becomes one C function with the contract of
// function_abi.h, and each set of programs one FnBundle with the tables that a
// runner needs. The result depends only on the arguments.
//
// An instruction that the emitter does not state in C becomes a counted single
// step in the reference interpreter. Anything it cannot account for is an
// exception, never a silent gap.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "arm_recomp/cost_policy.hpp"
#include "discovery.h"

namespace arm_function {

struct EmitOptions {
    std::string prefix = "fn";                  // of every symbol and file
    // A block is paid as a whole, before it runs, from CostPolicy::cycles alone. A
    // cost that depends on addresses or operands cannot be stated here; the
    // functions of the policy that return C text are not asked.
    const arm_recomp::CostPolicy* cost = &arm_recomp::CostPolicy::constant();
    unsigned longest_path = 32;                 // most instructions between two safepoints
    unsigned instructions_per_file = 8000;
};

struct EmittedFile {
    std::string name, text;
};

struct EmitStats {                              // of one program
    std::string name;
    unsigned functions = 0, instructions = 0, polls = 0, longest_path = 0;
    unsigned without_code = 0;                  // entries where the program has no instruction
    unsigned entries[5] = {};                   // by FN_ENTRY_*
    std::map<std::string, unsigned> lowered, stepped;   // instructions by operation
};

struct Emission {
    std::vector<EmittedFile> files;             // one header, bodies, tables
    std::vector<EmitStats> stats;               // in the order of the programs
    std::string bundle;                         // symbol of the FnBundle
    unsigned path_limit = 0;                    // EmitOptions::longest_path
};

Emission emit_functions(Arch arch, const std::vector<Program>& programs, const std::vector<ProgramMap>& maps,
                        const EmitOptions& options = {});

// The hash of FnFunction: FNV-1a, 64 bits, over the bytes of its ranges.
constexpr uint64_t identity_start = 0xcbf29ce484222325ull;
constexpr uint64_t identity_add(uint64_t hash, uint8_t byte) { return (hash ^ byte) * 0x100000001b3ull; }

}  // namespace arm_function
