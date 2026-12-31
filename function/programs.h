// SPDX-License-Identifier: MIT
// programs.h - programs and emitted functions in files, for the tools around the
// emitter.
#pragma once

#include <string>
#include <vector>

#include "discovery.h"
#include "emitter.h"

namespace arm_function {

struct ProgramFile {
    Arch arch = Arch::V5TE;
    std::vector<Program> programs;
};

// All that discovery and the emitter start from, so that an emission can be made
// again from its file.
void write_programs(const std::string& path, Arch arch, const std::vector<Program>& programs);
ProgramFile read_programs(const std::string& path);     // throws std::runtime_error

// Writes the files of an emission into a directory, and with them PREFIX.programs
// and PREFIX.json: the names of the files and what is in them, for
// harness/CMakeLists.txt and tools/check_functions.py.
void write_emission(const std::string& directory, const std::string& prefix, Arch arch, const std::vector<Program>& programs,
                    const Emission& emission);

}  // namespace arm_function
