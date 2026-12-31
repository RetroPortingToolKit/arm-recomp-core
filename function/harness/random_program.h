// SPDX-License-Identifier: MIT
// random_program.h - programs that no compiler wrote, for the harness.
#pragma once

#include <cstdint>
#include <vector>

#include "discovery.h"

namespace arm_function {

// Programs with functions of every instruction class of the architecture, in ARM
// and Thumb code: random instructions between calls, loops, switches, tail
// calls, hand-made calls, traps and returns. Among them is one with exception
// vectors at address 0.
std::vector<Program> random_programs(Arch arch, uint64_t seed, unsigned functions);

}  // namespace arm_function
