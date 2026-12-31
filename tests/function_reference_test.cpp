// SPDX-License-Identifier: MIT
// What reference.h corrects in the interpreter, against values worked out by hand
// from ARM DDI 0100. The runner and the harness share that file, so the harness
// cannot tell when it is wrong.
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "reference.h"

using namespace arm_function;

namespace {

int failed = 0;
void same(uint32_t is, uint32_t should, const char* what) {
    if (is == should) return;
    ++failed;
    std::printf("FAILED %s: %08x, not %08x\n", what, is, should);
}

constexpr uint32_t user = 0x10, irq = 0x12, supervisor = 0x13, system = 0x1f, T = CPSR_T_BIT, I = CPSR_I_BIT;

struct Machine final : armv4t::Bus {
    Machine() : ram(0x1000) {
        for (uint32_t r = 0; r < 15; ++r) cpu.R[r] = 0x1100 + r;
        cpu.cpsr = system;
    }
    uint8_t read8(uint32_t a) override { return ram.at(a); }
    uint16_t read16(uint32_t a) override { uint16_t v; std::memcpy(&v, &ram.at(a), 2); return v; }
    uint32_t read32(uint32_t a) override { uint32_t v; std::memcpy(&v, &ram.at(a), 4); return v; }
    void write8(uint32_t a, uint8_t v) override { ram.at(a) = v; }
    void write16(uint32_t a, uint16_t v) override { std::memcpy(&ram.at(a), &v, 2); }
    void write32(uint32_t a, uint32_t v) override { std::memcpy(&ram.at(a), &v, 4); }
    void words(uint32_t a, std::initializer_list<uint32_t> all) { for (uint32_t v : all) { write32(a, v); a += 4; } }
    void run(Arch arch, uint32_t instruction) {
        constexpr uint32_t at = 0x800;
        cpu.R[15] = at;
        write32(at, instruction);
        armv4t::PackedCpuStateView view(cpu);
        const auto i = fetch(*this, at, view.thumb);
        reference_step(arch, view, *this, i);
        view.publish_control();
    }
    ArmCpuState cpu{};
    std::vector<uint8_t> ram;
};

// LDM with S and the program counter: the base is written back to the mode that
// the instruction leaves, then the status register changes (A4.1.22, A5.4).
void exception_return() {
    for (const Arch arch : {Arch::V4T, Arch::V5TE}) {
        const auto handler = [&](uint32_t saved) {
            Machine m;
            m.cpu.cpsr = irq | I;
            m.cpu.R[13] = 0x100;
            m.cpu.R[14] = 0x110;
            m.cpu.R[4] = 0x120;
            m.cpu.banked_spsr[ARM_BANK_IRQ] = saved;
            m.cpu.banked_sp[ARM_BANK_USER] = 0x7000;
            m.cpu.banked_lr[ARM_BANK_USER] = 0x7004;
            m.cpu.banked_sp[ARM_BANK_SUPERVISOR] = 0x8000;
            m.cpu.banked_lr[ARM_BANK_SUPERVISOR] = 0x8004;
            m.words(0xf8, {0x11, 0x12, 0x21, 0x200, 0x31, 0x300, 0x41, 0x400, 0x51, 0x500});
            return m;
        };
        Machine m = handler(user | CPSR_N_BIT);
        m.run(arch, 0xe8fd8001);                                // ldm sp!, {r0, pc}^
        same(m.cpu.banked_sp[ARM_BANK_IRQ], 0x108, "the stack pointer of the handler moves");
        same(m.cpu.R[13], 0x7000, "the stack pointer of the code it interrupted does not");
        same(m.cpu.R[14], 0x7004, "nor its link register");
        same(m.cpu.R[0], 0x21, "the first register");
        same(m.cpu.R[15], 0x200, "the program counter");
        same(m.cpu.cpsr, user | CPSR_N_BIT, "the status is the saved one");

        m = handler(supervisor);
        m.run(arch, 0xe97d8001);                                // ldmdb sp!, {r0, pc}^
        same(m.cpu.banked_sp[ARM_BANK_IRQ], 0xf8, "downwards");
        same(m.cpu.R[13], 0x8000, "to Supervisor mode, which has its own stack pointer");
        same(m.cpu.R[0], 0x11, "the first register, downwards");

        m = handler(system);
        m.run(arch, 0xe8fe8001);                                // ldm lr!, {r0, pc}^
        same(m.cpu.banked_lr[ARM_BANK_IRQ], 0x118, "with the link register as base");
        same(m.cpu.R[14], 0x7004, "and the other one stays");
        same(m.cpu.banked_sp[ARM_BANK_IRQ], 0x100, "and the stack pointer stays");

        m = handler(system);
        m.run(arch, 0xe8f48001);                                // ldm r4!, {r0, pc}^
        same(m.cpu.R[4], 0x128, "a base that all modes share");

        m = handler(irq);
        m.run(arch, 0xe8fd8001);
        same(m.cpu.R[13], 0x108, "to the same mode");

        m = handler(system);
        m.run(arch, 0xe8dd8001);                                // ldm sp, {r0, pc}^
        same(m.cpu.banked_sp[ARM_BANK_IRQ], 0x100, "without write-back");

        // The saved status chooses the instruction set, and not the loaded value.
        m = handler(user | T);
        m.run(arch, 0xe8fd8001);
        same(m.cpu.cpsr, user | T, "to Thumb state");
        same(m.cpu.R[15], 0x200, "at an even address");
        m = handler(user);
        m.write32(0x104, 0x203);
        m.run(arch, 0xe8fd8001);
        same(m.cpu.cpsr, user, "to ARM state, though bit 0 is set");
        same(m.cpu.R[15], 0x200, "at a multiple of 4");

        m = handler(user);
        m.run(arch, 0x08fd8001);                                // ldmeq, and Z is clear
        same(m.cpu.R[13], 0x100, "when the condition does not hold, nothing");
        same(m.cpu.cpsr, irq | I, "when the condition does not hold, the mode stays");
    }
}

// Bit 0 of a loaded program counter chooses the instruction set from ARMv5T on
// (A4.1.20, A4.1.23). Before, the state stays as it is.
void loaded_program_counter() {
    struct Case { const char* what; uint32_t instruction; bool thumb; uint32_t value, on_v4, state_v4, on_v5, state_v5; };
    constexpr Case all[] = {
        {"ldr pc, odd", 0xe590f000, false, 0x203, 0x200, 0, 0x202, T},
        {"ldr pc, even", 0xe590f000, false, 0x204, 0x204, 0, 0x204, 0},
        {"ldr pc, half", 0xe590f000, false, 0x202, 0x200, 0, 0x200, 0},
        {"ldm pc, odd", 0xe8908000, false, 0x203, 0x200, 0, 0x202, T},
        {"ldm pc, even", 0xe8908000, false, 0x204, 0x204, 0, 0x204, 0},
        {"ldm without a register, odd", 0xe8900000, false, 0x203, 0x200, 0, 0x202, T},
        {"pop pc, even", 0x0000bd00, true, 0x204, 0x204, T, 0x204, 0},
        {"pop pc, odd", 0x0000bd00, true, 0x203, 0x202, T, 0x202, T},
    };
    for (const Case& c : all)
        for (const Arch arch : {Arch::V4T, Arch::V5TE}) {
            Machine m;
            m.cpu.R[0] = m.cpu.R[13] = 0x100;
            if (c.thumb) m.cpu.cpsr |= T;
            m.write32(0x100, c.value);
            m.run(arch, c.instruction);
            same(m.cpu.R[15], arch == Arch::V4T ? c.on_v4 : c.on_v5, c.what);
            same(m.cpu.cpsr & T, arch == Arch::V4T ? c.state_v4 : c.state_v5, c.what);
        }
}

// The program counter has no low bits that an instruction cannot have (A2.4.3).
// Where the manual calls the result unpredictable, this is what we settle on.
void low_bits() {
    struct Case { const char* what; uint32_t instruction; bool thumb; uint32_t value, to, state; };
    constexpr Case all[] = {
        {"mov pc, r0", 0xe1a0f000, false, 0x203, 0x200, 0},
        {"add pc, r0, #0", 0xe280f000, false, 0x202, 0x200, 0},
        {"bx r0, half", 0xe12fff10, false, 0x202, 0x200, 0},
        {"bx r0, odd", 0xe12fff10, false, 0x203, 0x202, T},
        {"mov pc, r0 in Thumb state", 0x00004687, true, 0x203, 0x202, T},
        {"bx r0 in Thumb state", 0x00004700, true, 0x202, 0x200, 0},
    };
    for (const Case& c : all)
        for (const Arch arch : {Arch::V4T, Arch::V5TE}) {
            Machine m;
            m.cpu.R[0] = c.value;
            if (c.thumb) m.cpu.cpsr |= T;
            m.run(arch, c.instruction);
            same(m.cpu.R[15], c.to, c.what);
            same(m.cpu.cpsr & T, c.state, c.what);
        }
}

}  // namespace

int main() {
    exception_return();
    loaded_program_counter();
    low_bits();
    if (!failed) std::printf("the reference follows the manual\n");
    return failed != 0;
}
