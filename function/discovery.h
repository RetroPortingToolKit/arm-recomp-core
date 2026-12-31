// SPDX-License-Identifier: MIT
// discovery.h — find the functions of a set of ARM/Thumb programs before any
// of them runs.
//
// The caller describes the programs: bytes, the address they run at, and the
// entries it knows. Programs are discovered together, because code in one calls
// code in another. Programs that share addresses (overlays) are alternatives.
//
// Entries come from evidence of different strength. What is reached from a given
// entry by calls and jumps is proven. A constant that looks like a code address
// is a guess: it is followed on trial, kept when what it reaches is sound code,
// and withdrawn when stronger evidence contradicts it.
//
// The library reads bytes and returns addresses. It has no console, title or
// cost knowledge.
#pragma once

#include <cstdint>
#include <iosfwd>
#include <string>
#include <utility>
#include <vector>

#include "flow.h"

namespace arm_function {

// An address with the instruction set in bit 0 (1 is Thumb), as BX takes it.
using Entry = uint32_t;
using Range = std::pair<uint32_t, uint32_t>;    // first byte, end

struct Program {
    std::string name;
    uint32_t base = 0;
    std::vector<uint8_t> bytes;
    std::vector<Entry> roots;           // known entries
    std::vector<Range> elsewhere;       // bytes that run at another address, as another program
};

enum class Evidence : uint8_t {
    Proven,             // a given entry, or reached from one by calls and jumps
    FormedPrologue,     // a constant made by known code, at a function prologue
    StoredPrologue,     // a word outside known code, at a function prologue
    SharedAddress,      // a call into an address range that several programs use
    Formed,             // a constant made by known code
    Stored,             // a word outside known code
    GapPrologue,        // unclaimed bytes that start with a prologue
    Gap,                // unclaimed bytes that are a sound function
};
const char* evidence_text(Evidence evidence);

// An instruction that sends control somewhere its own bits do not say.
struct Site {
    uint32_t at = 0;
    Kind kind = Kind::Jump;             // Jump, Return, Exception, Call or CallAny
    Entry back = 0;                     // Call, CallAny: where it comes back
    std::vector<Entry> targets;         // the places a computed jump or call can go, as far as known
};

struct Function {
    Entry start = 0;
    Evidence evidence = Evidence::Proven;
    std::vector<Range> code;            // instructions, sorted, not touching
    std::vector<uint32_t> pairs;        // Thumb BL and BLX: two halfwords that are one instruction
    std::vector<uint32_t> entries;      // other places it is entered: saved resume addresses
    std::vector<Range> literals;
    std::vector<Range> tables;          // jump tables
    std::vector<Entry> calls;
    std::vector<Entry> leads;           // functions it jumps or runs into
    std::vector<Site> sites;            // computed jumps, returns, and calls made by hand
    std::vector<uint32_t> cuts;         // calls after which there is no code: the callee does not return
    std::vector<uint32_t> unresolved;   // computed jumps with unknown targets
    std::vector<uint32_t> faults;       // where a proven function leaves sound code
    bool returns = true;
};

struct ProgramMap {
    std::string name;
    uint32_t base = 0, size = 0;
    std::vector<Function> functions;    // sorted by start
    unsigned tried = 0;                 // guesses followed
    unsigned refused = 0;               // guesses that failed the trial
    unsigned withdrawn = 0;             // guesses accepted first and contradicted later
    std::vector<uint32_t> conflicts;    // proven code that disagrees with other proven code or its data
};

std::vector<ProgramMap> discover(Arch arch, const std::vector<Program>& programs);

// The map as JSON: addresses only, no program bytes.
void write_map(std::ostream& out, Arch arch, const std::vector<ProgramMap>& maps);

}  // namespace arm_function
