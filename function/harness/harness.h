// SPDX-License-Identifier: MIT
// harness.h - generated functions against the reference interpreter.
//
// Every function runs from every entry, in a sparse 4 GB memory, with random
// registers, flags, modes and fuel. The interpreter runs the same instructions
// in a memory of its own. Whenever control leaves generated code, and at the
// end, both must agree on every register, the flags, the program counter, the
// cycles, and the stores in their order. Meanwhile the harness does what an engine and a
// guest do to running code: it takes interrupts, switches threads, changes
// registers and memory, maps and unmaps pages, and patches code. When there is a
// reason to stop, nothing may run between the reason and the stop.
#pragma once

#include <cstdint>
#include <iosfwd>
#include <map>
#include <string>
#include <vector>

#include "cost_policies.h"
#include "discovery.h"
#include "function_abi.h"

namespace arm_function {

struct HarnessOptions {
    uint64_t seed = 1;
    unsigned trials = 8;            // from each entry
    unsigned instructions = 256;    // of each trial, about
    unsigned threads = 1;
    unsigned failures = 20;         // stop after so many
    std::vector<uint32_t> functions;    // only these, by number; none means all
    NamedCost cost;                 // what the functions were emitted with
    bool stores_logged = true;      // the bodies were built with store_log.h
    uint32_t only = 0;              // trace this one trial, when not 0: an entry
    unsigned only_trial = 0;
    std::vector<std::pair<std::string, uint32_t>> count;    // only count these: program and start
};

// How many host instructions the bodies take. Each function runs from its start
// as a build would run it: pages mapped, long fuel, nobody interferes. The host
// CPU steps one instruction at a time, so this is not for whole programs.
struct HostCount {
    std::string program;
    uint32_t start = 0, instructions = 0;
    uint64_t guest = 0;         // instructions run by bodies, not counting single steps
    uint64_t host = 0;          // instructions run in the text of generated files
};
bool can_count_host_instructions();

// How control went between functions. Results do not show whether a call was a
// host call or a search in the table, only how long it took. Counted when the
// bodies were built with store_log.h.
struct Dispatch {
    uint64_t calls = 0;             // from bodies
    uint64_t calls_by_table = 0;    // of these, through fn_call
    uint64_t came_back = 0;         // to the instruction after the call
    uint64_t jumps = 0, jumps_by_table = 0;     // to other functions; those through fn_jump
};

struct HarnessProgram {
    std::string name;
    uint64_t functions = 0, entries = 0, trials = 0;
    uint64_t compared = 0;                  // instructions
    uint64_t native = 0;                    // of these, run by bodies: not interpreted, and no single steps
    uint64_t instructions = 0, covered = 0; // in bodies, and those that ran there at least once
    Dispatch dispatch;
};

struct HarnessReport {
    std::vector<HarnessProgram> programs;
    std::map<std::string, uint64_t> native;     // instructions run by bodies, by operation
    std::map<std::string, uint64_t> events;     // what happened, by name
    std::vector<HostCount> host;
    std::vector<std::string> failures;
};

HarnessReport run_harness(Arch arch, const FnBundle& bundle, const std::vector<Program>& programs, const HarnessOptions& options);
void write_report(std::ostream& out, const HarnessReport& report);

}  // namespace arm_function
