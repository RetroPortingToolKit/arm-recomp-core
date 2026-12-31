// SPDX-License-Identifier: MIT
// reference.h - one instruction in the reference interpreter, by architecture.
#pragma once

#include <bit>

#include "arm_decode.h"
#include "flow.h"
#include "interpreter.h"
#include "thumb_decode.h"

namespace arm_function {

inline armv4t::Instr fetch(armv4t::Bus& bus, uint32_t pc, bool thumb) {
    return thumb ? armv4t::ThumbDecoder::decode(bus.read16(pc), pc) : armv4t::ArmDecoder::decode(bus.read32(pc), pc);
}

inline bool loads_pc(const armv4t::Instr& i) {
    return (i.op == armv4t::IrOp::LDR && i.rd == 15) ||
           (i.op == armv4t::IrOp::LDM && ((i.block.reg_list >> 15 & 1) || !i.block.reg_list));
}

// Where a branch to `pc` goes. An ARM instruction is at a multiple of 4 whatever
// the low bits of the value were (ARM DDI 0100, A2.4.3).
inline uint32_t aligned(uint32_t pc) { return pc & 1u ? pc : pc & ~3u; }

// LDM with S and the program counter returns from an exception. Its base belongs
// to the mode that it leaves, so it is written back there (A4.1.22: the status
// register changes after the addressing mode is done). The interpreter writes it
// back after the change of banks, to the register of the other mode. Here it
// does not write back at all, and what it should have done follows.
inline armv4t::Interpreter::Result return_and_write_back(armv4t::PackedCpuStateView& cpu, armv4t::Bus& bus, armv4t::Instr i) {
    const uint32_t size = 4u * uint32_t(std::popcount(uint32_t(i.block.reg_list))), old = cpu.cpsr.mode;
    const uint32_t base = cpu.R[i.block.rn] + (i.block.add ? size : 0u - size);
    i.block.writeback = false;
    const auto result = armv4t::Interpreter::step(cpu, bus, i);
    if (result != armv4t::Interpreter::Result::Branched) return result;
    auto bank = [](uint32_t mode) -> uint32_t {
        return mode == 0x11 ? ARM_BANK_FIQ : mode == 0x12 ? ARM_BANK_IRQ : mode == 0x13 ? ARM_BANK_SUPERVISOR
             : mode == 0x17 ? ARM_BANK_ABORT : mode == 0x1b ? ARM_BANK_UNDEFINED : ARM_BANK_USER;
    };
    const uint32_t from = bank(old), to = bank(cpu.cpsr.mode);
    if (from != to && i.block.rn == 13) cpu.banked_sp[from] = base;
    else if (from != to && i.block.rn == 14) cpu.banked_lr[from] = base;
    else cpu.R[i.block.rn] = base;
    return result;
}

// The interpreter runs the union of the architectures. On ARMv4T a value loaded
// into the program counter does not choose the instruction set (A4.1.20 and
// A4.1.23): it stays as it is. The interpreter also keeps low bits of an ARM
// program counter that the processor does not have.
inline armv4t::Interpreter::Result reference_step(Arch arch, armv4t::PackedCpuStateView& cpu, armv4t::Bus& bus,
                                                  const armv4t::Instr& i) {
    const bool thumb = cpu.thumb, saved = i.op == armv4t::IrOp::LDM && i.block.s_bit;
    const bool returns = saved && i.block.load && i.block.writeback && (i.block.reg_list >> 15 & 1) &&
                         !(i.block.reg_list >> i.block.rn & 1) && cpu.cpsr.mode != 0x10u && cpu.cpsr.mode != 0x1fu;
    const auto result = returns ? return_and_write_back(cpu, bus, i) : armv4t::Interpreter::step(cpu, bus, i);
    if (arch == Arch::V4T && result == armv4t::Interpreter::Result::Branched && loads_pc(i) && !saved)
        cpu.cpsr.t = cpu.thumb = thumb;
    cpu.R[15] &= cpu.cpsr.t ? ~1u : ~3u;
    return result;
}

}  // namespace arm_function
