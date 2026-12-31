// SPDX-License-Identifier: MIT
// cost_policies.h - the costs that emitted functions are tested with, by name.
// They are for tests: none says what an instruction costs on a real machine.
#pragma once

#include <bit>
#include <stdexcept>
#include <string>

#include "arm_ir.h"
#include "arm_recomp/cost_policy.hpp"

namespace arm_function {

// Every instruction the same, whether its condition holds or not.
struct EvenCost : arm_recomp::CostPolicy {
    explicit EvenCost(uint32_t each) : each(each) {}
    uint32_t cycles(const armv4t::Instr&, bool) const override { return each; }
    const uint32_t each;
};

// The cost depends on the operation, on the instruction word, and on whether the
// condition holds; not to run is sometimes the dearer way. Each cost is at least
// one, so that a count of cycles says which instructions ran.
//
// Function bodies are charged by the block from cycles() alone. The rest of the
// interface is for generators that keep an account for each instruction, and a
// body that asked for it would lose what it says. So here it may not be called.
struct UnevenCost final : arm_recomp::CostPolicy {
    static constexpr uint32_t most = 9;
    uint32_t cycles(const armv4t::Instr& i, bool executed) const override {
        const uint32_t op = uint32_t(i.op), word = i.raw ^ i.raw >> 13;
        if (!executed) return 1 + (op + word) % 5;
        const bool block = i.op == armv4t::IrOp::LDM || i.op == armv4t::IrOp::STM;
        return 1 + (op * 3 + word) % 6 + (block ? uint32_t(std::popcount(uint32_t(i.block.reg_list))) % 4 : 0);
    }
    std::string open(const armv4t::Instr&, uint32_t, const std::string&) const override { no(); }
    std::string execute(const armv4t::Instr&, uint32_t, const std::string&) const override { no(); }
    std::string transfer(const armv4t::Instr&, uint32_t, const arm_recomp::CostTransfer&, const std::string&) const override { no(); }
    std::string multiply(const armv4t::Instr&, uint32_t, const std::string&) const override { no(); }
    std::string settle(const armv4t::Instr&, uint32_t, const std::string&) const override { no(); }
    std::string total(const armv4t::Instr&, uint32_t, arm_recomp::CostExit, const std::string&) const override { no(); }
    std::string unopened(const armv4t::Instr&, uint32_t, arm_recomp::CostExit, const std::string&) const override { no(); }

private:
    [[noreturn]] static void no() { throw std::logic_error("a function body has no account for an instruction"); }
};

struct NamedCost {
    const arm_recomp::CostPolicy* policy = &arm_recomp::CostPolicy::constant();
    uint32_t each = 1;          // of every instruction, or 0 when they differ
    uint32_t most = 1;
};

inline NamedCost named_cost(const std::string& name) {
    static const EvenCost two(2);
    static const UnevenCost uneven;
    if (name == "one") return {};
    if (name == "two") return {&two, 2, 2};
    if (name == "uneven") return {&uneven, 0, UnevenCost::most};
    throw std::runtime_error("no cost policy has the name " + name + "; there are one, two and uneven");
}

}  // namespace arm_function
