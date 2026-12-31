// SPDX-License-Identifier: MIT
// The rules between the runner and its host, one by one, with bodies written by
// hand. The harness covers the same rules at random.
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <stdexcept>
#include <vector>

#include "emitter.h"
#include "interpreter.h"
#include "runner.h"

using namespace arm_function;

namespace {

int failed = 0;
void check(bool good, const char* what) {
    if (good) return;
    ++failed;
    std::printf("FAILED %s\n", what);
}

struct Machine final : FunctionHost {
    static constexpr uint32_t size = 0x8000;
    explicit Machine(const FnBundle& bundle) : pages(1u << 20), runner(Arch::V5TE, cpu, pages.data(), *this, bundle), ram(size) {
        cpu.cpsr = 0x1f;
        cpu.R[13] = 0x7000;
        cpu.banked_sp[ARM_BANK_IRQ] = 0x6000;
        cpu.banked_sp[ARM_BANK_SUPERVISOR] = 0x5000;
    }
    uint8_t read8(uint32_t a) override { return uint8_t(get(a, 1)); }
    uint16_t read16(uint32_t a) override { return uint16_t(get(a, 2)); }
    uint32_t read32(uint32_t a) override { return get(a, 4); }
    void write8(uint32_t a, uint8_t v) override { put(a, 1, v); }
    void write16(uint32_t a, uint16_t v) override { put(a, 2, v); }
    void write32(uint32_t a, uint32_t v) override { put(a, 4, v); }
    uint32_t get(uint32_t a, unsigned n) {
        if (a >= size && on_device) return on_device(a);
        uint32_t v = 0;
        std::memcpy(&v, &ram.at(a), n);
        return v;
    }
    void put(uint32_t a, unsigned n, uint32_t v) {
        if (a >= size && on_device) { on_device(a); return; }
        std::memcpy(&ram.at(a), &v, n);
    }
    void code(uint32_t at, std::initializer_list<uint32_t> words) { for (uint32_t w : words) { put(at, 4, w); at += 4; } }

    uint32_t service(uint32_t pc) override {
        ++services;
        if (on_service) return on_service(pc);
        runner.leave();
        return pc;
    }
    bool due() override { return on_due ? on_due() : pending && !(cpu.cpsr & CPSR_I_BIT); }
    uint32_t trap(Trap, uint32_t, uint32_t next) override {
        armv4t::PackedCpuStateView view(cpu);
        armv4t::Interpreter::enter_swi(view, next & ~1u, next & 1u);
        view.publish_control();
        return 8;
    }
    void code_page(uint32_t page) override { bound.insert(page); }
    uint32_t hook(uint32_t pc) override { return on_hook ? on_hook(pc) : pc; }
    bool stand_in(uint32_t pc, uint32_t& next) override { return on_place && on_place(pc, next); }
    void missing(uint32_t pc, Missing why) override { missed.push_back({pc, why}); }

    // Takes one interrupt, as an engine does: the banks change before the
    // handler runs. The address of Thumb code comes back without bit 0.
    uint32_t interrupt(uint32_t pc) {
        const Stop stop = runner.stop_at(pc);
        --pending;
        ++taken;
        armv4t::PackedCpuStateView view(cpu);
        armv4t::Interpreter::enter_irq(view, pc & ~1u);
        view.publish_control();
        const uint32_t next = runner.call(0x18, stop);
        return next == FN_LEAVE ? next : next & ~1u;
    }

    ArmCpuState cpu{};
    std::vector<FnPage> pages;
    Runner runner;
    std::vector<uint8_t> ram;
    std::function<uint32_t(uint32_t)> on_service, on_device, on_hook;
    std::function<bool()> on_due;
    std::function<bool(uint32_t, uint32_t&)> on_place;
    std::set<uint32_t> bound;
    std::vector<std::pair<uint32_t, Missing>> missed;
    int services = 0, pending = 0, taken = 0;
};

constexpr FnBundle nothing{FN_ABI_VERSION, 5, 32, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr};

void interrupts() {
    for (const bool thumb : {false, true}) {
        Machine m(nothing);
        m.code(0x18, {0xe25ef004});                                             // subs pc, lr, #4
        if (thumb) m.code(0x100, {0x30013001, 0xe7fce7fd});                     // adds r0, #1 twice; b
        else m.code(0x100, {0xe2800001, 0xe2800001, 0xeafffffc});               // add r0, r0, #1 twice; b
        m.cpu.R[15] = 0x100;
        if (thumb) m.cpu.cpsr |= CPSR_T_BIT;
        std::vector<uint32_t> at, seen;
        m.on_service = [&](uint32_t pc) {
            at.push_back(pc);
            if (m.pending && !(m.cpu.cpsr & CPSR_I_BIT)) { seen.push_back(m.cpu.R[0]); return m.interrupt(pc); }
            if (m.taken) { m.runner.leave(); return pc; }
            m.pending = 2;
            m.runner.context.fuel = 4;
            m.runner.context.attention = 1;
            return pc;
        };
        m.runner.context.fuel = 1;
        m.runner.run();
        const auto& c = m.runner.counters;
        check(m.taken == 2, "the second interrupt follows the first");
        check(seen == std::vector<uint32_t>{1, 1} && m.cpu.R[0] == 2, "nothing runs between two interrupts that wait");
        check(c.nested == 2 && c.left_switched == 0, "a handler comes back to its stop, with the banks changed before");
        check(at[0] == (thumb ? 0x103u : 0x104u), "Thumb state is in the address");
        check(bool(m.cpu.cpsr & CPSR_T_BIT) == thumb && m.cpu.R[13] == 0x7000, "the state of the interrupted code");
    }
    // The same address, but the handler gave the thread another stack.
    Machine m(nothing);
    m.code(0x18, {0xe25ef004});
    m.code(0x100, {0xe2800001, 0xeafffffd});
    m.cpu.R[15] = 0x100;
    m.pending = 1;
    m.on_service = [&](uint32_t pc) {
        if (!m.pending) { m.runner.leave(); return pc; }
        const Stop stop = m.runner.stop_at(pc);
        m.pending = 0;
        m.runner.context.fuel = 3;
        armv4t::PackedCpuStateView view(m.cpu);
        armv4t::Interpreter::enter_irq(view, pc);
        view.publish_control();
        m.cpu.banked_sp[ARM_BANK_USER] = 0x6800;
        const uint32_t next = m.runner.call(0x18, stop);
        check(next == FN_LEAVE, "service is told that its frames are gone");
        return next;
    };
    m.runner.run();
    check(m.runner.counters.left_switched == 1 && m.cpu.R[13] == 0x6800, "another thread at the same address is no return");
}

// Attention comes again when a mask is cleared, and when a handler has ended,
// whatever the reason was that the host could not do its work inside it.
void asked_again() {
    for (const uint32_t mask : {CPSR_I_BIT, CPSR_F_BIT}) {
        Machine m(nothing);
        m.code(0x100, {0xe121f000, 0xe2811001, 0xeafffffd});    // msr cpsr_c, r0; add r1, r1, #1; b
        m.cpu.R[15] = 0x100;
        m.cpu.cpsr |= CPSR_I_BIT | CPSR_F_BIT;
        m.cpu.R[0] = m.cpu.cpsr & ~mask;
        m.on_due = [&] { return !(m.cpu.cpsr & mask); };
        m.runner.context.fuel = 9;
        m.runner.run();
        check(m.services == 1 && m.cpu.R[1] == 0, mask == CPSR_I_BIT ? "I is cleared" : "F is cleared");
    }
    Machine m(nothing);
    m.code(0x18, {0xe25ef004});
    m.code(0x100, {0xe2800001, 0xeafffffd});
    m.cpu.R[15] = 0x100;
    m.cpu.cpsr |= CPSR_I_BIT | CPSR_F_BIT;                      // so that the end of the handler clears no mask
    bool inside = false;
    m.on_due = [&] { return !inside; };
    m.on_service = [&](uint32_t pc) {
        if (m.taken) { m.runner.leave(); return pc; }
        m.runner.context.fuel = 9;
        inside = true;
        const uint32_t next = m.interrupt(pc);
        inside = false;
        return next;
    };
    m.runner.run();
    check(m.services == 2 && m.cpu.R[0] == 0, "the host is asked again after a handler");
}

void exception_return_writes_back() {
    Machine m(nothing);
    m.code(0x08, {0xe92d4001, 0xe8fd8001});     // push {r0, lr}; ldm sp!, {r0, pc}^
    m.code(0x100, {0xef000000, 0xe2811001});    // swi 0; add r1, r1, #1
    m.cpu.R[15] = 0x100;
    m.runner.context.fuel = 4;
    m.runner.run();
    check(m.cpu.R[1] == 1 && m.cpu.R[13] == 0x7000, "the stack pointer of the code that called");
    check(m.cpu.banked_sp[ARM_BANK_SUPERVISOR] == 0x5000, "the base of LDM with S is written back to the mode it leaves");
    check(m.runner.counters.left_switched == 0, "a handler that returns with LDM comes back to its stop");
}

void failures() {
    Machine m(nothing);
    m.code(0x100, {0xe5910000, 0xe2822001});    // ldr r0, [r1]; add r2, r2, #1
    m.cpu.R[15] = 0x100;
    m.cpu.R[1] = 0x9000;
    m.runner.context.fuel = 5;
    m.on_device = [&](uint32_t) -> uint32_t { throw std::runtime_error("device"); };
    bool caught = false;
    try { m.runner.run(); } catch (const std::runtime_error&) { caught = true; }
    check(caught, "a failure comes out of run");
    check(m.services == 0 && m.cpu.R[2] == 0, "the host is not called after a failure");
}

// ---- Bodies ---------------------------------------------------------------------

uint32_t FN_ABI calls_itself(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t) {
    ++r[0];
    if (--cx->fuel <= 0) return fn_poll(r, cx, mem, 0x1000, 1);
    uint32_t t;
    FN_CALL(0x1000u, calls_itself(r, cx, mem, 0));
    return t;
}
// MSR CPSR_c, r0 as a body does it.
uint32_t FN_ABI sets_status(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t) {
    return fn_set_status(r, cx, mem, r[0], 1, 0x1004);
}
// Calls itself through the table, as a call to another program.
uint32_t FN_ABI calls_by_table(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t) {
    ++r[0];
    if (--cx->fuel <= 0) return fn_poll(r, cx, mem, 0x1000, 1);
    return fn_call(r, cx, mem, 0x1000);
}
// Loads from a device until the fuel is used up.
uint32_t FN_ABI loads(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t) {
    while ((cx->fuel -= 4) >= 0) {
        ++r[0];
        if (fn_load_slow(cx, 0x9000, FN_U32, (uint64_t)0x1000 << 32 | 3) >> 32) return fn_attend(r, cx, mem, (uint64_t)0x1004 << 32 | 3, 0);
    }
    return fn_poll(r, cx, mem, 0x1000, 4);
}
// Rounds of four, and goes on after the poll as an emitted body does.
uint32_t FN_ABI polls(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t) {
    for (;; ++r[0]) {
        if ((cx->fuel -= 4) >= 0) continue;
        const uint32_t t = fn_poll(r, cx, mem, 0x1000, 4);
        if (t != 0x1000) return t;
    }
}

// One slow access, and then a count of what ran after it.
uint32_t FN_ABI one_access(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t) {
    constexpr uint64_t site = (uint64_t)0x1000 << 32 | 3, after = (uint64_t)0x1004 << 32 | 3;
    if ((cx->fuel -= 4) < 0) return fn_poll(r, cx, mem, 0x1000, 4);
    const bool stop = r[8] == 0 ? fn_load_slow(cx, 0x9000, FN_U32, site) >> 32 != 0
                    : r[8] == 1 ? fn_store_slow(cx, 0x9000, FN_U16, 7, site) != 0
                    : r[8] == 2 ? fn_load_many(r, cx, 0x9000, 0x06, site) != 0
                                : fn_store_many(r, cx, 0x9000, 0x06, site) != 0;
    if (stop) return fn_attend(r, cx, mem, after, 0);
    ++r[0];
    return fn_attend(r, cx, mem, (uint64_t)0x1010 << 32, 0);
}

// An access, and back over a jump to an entry that asks for nothing itself.
uint32_t FN_ABI goes_on(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t) {
    constexpr uint64_t site = (uint64_t)0x1000 << 32 | 4, after = (uint64_t)0x1004 << 32 | 4;
    cx->fuel -= 8;
    if (!(fn_load_slow(cx, 0x9000, FN_U32, site) >> 32)) return 0x1010;
    const uint32_t t = fn_attend(r, cx, mem, after, 0);
    if (!cx->again) return t;
    r[0] = (uint32_t)cx->fuel;
    return 0x1010;
}

// Jumps to a place in its middle, where it pays and does not look at the fuel.
uint32_t FN_ABI jumps_to_its_middle(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t) {
    ++r[0];
    cx->fuel -= 4;
    return fn_jump(r, cx, mem, 0x1004);
}

struct One {
    One(Machine*& m, FnBody body, std::vector<FnRange> pieces, std::initializer_list<uint32_t> words,
        const FnEntry& where = {0x1000, 0, 1, FN_ENTRY_START}) : range(std::move(pieces)), entry(where) {
        std::vector<uint8_t> bytes;
        for (uint32_t w : words) for (int k = 0; k < 4; ++k) bytes.push_back(uint8_t(w >> 8 * k));
        uint64_t hash = identity_start;
        for (uint8_t b : bytes) hash = identity_add(hash, b);
        function = {0x1000, 0, 2, 0, uint32_t(range.size()), hash, body};
        bundle = {FN_ABI_VERSION, 5, 32, 1, 1, 1, uint32_t(range.size()), &program, &function, &entry, range.data()};
        m = new Machine(bundle);
        size_t at = 0;
        for (const FnRange& r : range) for (uint32_t a = r.first; a < r.end; ++a) m->ram[a] = bytes[at++];
        m->cpu.R[15] = entry.pc;
    }
    std::vector<FnRange> range;
    FnProgram program{"one", 0x1000, 0x3000};
    FnFunction function;
    FnEntry entry;
    FnBundle bundle;
};

void depth() {
    for (const FnBody body : {FnBody(calls_itself), FnBody(calls_by_table)}) {
        Machine* m;
        One one(m, body, {{0x1000, 0x1008}}, {0xe2800001, 0xebfffffd});
        m->runner.context.depth = 8;
        m->runner.context.fuel = 100;
        m->runner.run();
        // Nine bodies on the stack each time: one from the loop and eight calls.
        check(m->runner.counters.left_deep == 11, "at the limit all frames go, so the next one is eight calls away");
        check(m->cpu.R[0] == 100, "and nothing is lost");
        delete m;
    }
}

void status() {
    for (const uint32_t mask : {CPSR_I_BIT, CPSR_F_BIT}) {
        Machine* m;
        One one(m, sets_status, {{0x1000, 0x1008}}, {0xe121f000, 0xeafffffe});
        m->cpu.cpsr |= CPSR_I_BIT | CPSR_F_BIT;
        m->cpu.R[0] = m->cpu.cpsr & ~mask;
        m->on_due = [&] { return !(m->cpu.cpsr & mask); };
        m->runner.context.fuel = 9;
        m->runner.run();
        check(m->runner.remaining() == 9 && m->cpu.R[15] == 0x1004, "a body that clears a mask is asked at once");
        delete m;
    }
}

// A device that raises attention stops the body after the instruction of the
// access, whichever kind of access it was, and only when the host says so.
void access_and_attention() {
    constexpr const char* what[] = {"after a load", "after a store", "after a load of many registers", "after a store of many registers"};
    for (uint32_t kind = 0; kind < 4; ++kind)
        for (const bool due : {true, false}) {
            Machine* m;
            One one(m, one_access, {{0x1000, 0x1010}}, {0xe5910000, 0xe2800001, 0xe1a00000, 0xe1a00000});
            m->cpu.R[8] = kind;
            m->runner.context.fuel = 9;
            unsigned asked = 0, accesses = 0;
            m->on_device = [&](uint32_t) -> uint32_t { ++accesses; m->runner.context.attention = 1; return 0; };
            m->on_due = [&] { ++asked; return due; };
            uint32_t at = 0;
            m->on_service = [&](uint32_t pc) { at = pc; m->runner.leave(); return pc; };
            m->runner.run();
            check(accesses == (kind < 2 ? 1u : 2u), "each word is one access");
            check(asked == 1, "the host is asked once, when the whole instruction is done");
            check(at == (due ? 0x1004u : 0x1010u) && m->cpu.R[0] == (due ? 0u : 1u), what[kind]);
            check(m->runner.remaining() == (due ? 8 : 5), "and what was not run is not paid");
            delete m;
        }
}

// A handler goes back to another thread, which lets in the interrupt that the
// handler kept waiting.
void another_thread_lets_in() {
    Machine m(nothing);
    m.code(0x18, {0xe25ef004});
    m.code(0x100, {0xe2800001, 0xeafffffd});
    m.cpu.R[15] = 0x100;
    m.on_due = [&] { return !(m.cpu.cpsr & CPSR_I_BIT); };
    m.on_service = [&](uint32_t pc) {
        if (m.taken) { m.runner.leave(); return pc; }
        m.runner.context.fuel = 9;
        const Stop stop = m.runner.stop_at(pc);
        ++m.taken;
        armv4t::PackedCpuStateView view(m.cpu);
        armv4t::Interpreter::enter_irq(view, pc);
        view.publish_control();
        m.cpu.banked_sp[ARM_BANK_USER] = 0x6800;
        return m.runner.call(0x18, stop);
    };
    m.runner.run();
    check(m.runner.counters.left_switched == 1, "the frames of the first thread are dropped");
    check(m.services == 2 && m.cpu.R[0] == 0 && m.runner.context.fuel == 8, "and the host is asked before the other one runs");
}

void fuel() {
    Machine* m;
    One one(m, loads, {{0x1000, 0x1008}}, {0xe5910000, 0xeafffffd});
    m->runner.context.fuel = 1000;
    int reads = 0;
    m->on_device = [&](uint32_t) -> uint32_t {
        if (++reads == 3) m->runner.set_remaining(11);      // three are paid; eight are two more rounds
        return 0;
    };
    m->runner.run();
    check(m->cpu.R[0] == 5, "a body goes on with the fuel that a device leaves it");
    delete m;
}

void fuel_at_an_entry() {
    Machine* m;
    One one(m, goes_on, {{0x1000, 0x1008}}, {0xe5910000, 0xeafffffd});
    m->code(0x1010, {0xeafffffe});
    m->runner.context.fuel = 5 * 8;
    m->on_device = [&](uint32_t) -> uint32_t { m->runner.set_remaining(1); m->runner.context.attention = 1; return 0; };
    m->on_due = [] { return true; };
    std::vector<uint32_t> at;
    m->on_service = [&](uint32_t pc) {
        at.push_back(pc);
        if (at.size() == 2) m->runner.context.fuel = 77;
        if (at.size() == 3) m->runner.leave();
        return pc;
    };
    m->runner.run();
    check(at.size() == 3 && at[0] == 0x1004 && at[1] == 0x1000 && m->cpu.R[0] == 77,
          "a body does not go on at an entry without fuel");
    delete m;
}

uint32_t FN_ABI counts(uint32_t* r, FnContext*, const FnPage*, uint32_t) { ++r[0]; return r[14]; }

// A hook that raises attention, with frames that stay and with frames that go.
void hooks() {
    for (const bool leaves : {false, true}) {
        Machine* m;
        One one(m, counts, {{0x1000, 0x1008}}, {0xe2800001, 0xe12fff1e});
        m->code(0x100, {0xe1a0e00f, 0xe3a0fa01, 0xe2522001, 0x1afffffb, 0xeafffffe});  // three times: mov lr, pc; mov pc, #0x1000
        m->cpu.R[15] = 0x100;
        m->cpu.R[2] = 3;
        m->runner.hook(0x1000, true);
        m->runner.context.fuel = 100;
        int hooked = 0, seen = 0;
        m->on_hook = [&](uint32_t pc) { ++hooked; m->runner.context.attention = 1; return pc; };
        m->on_due = [] { return true; };
        m->on_service = [&](uint32_t pc) {
            if ((leaves && std::exchange(seen, hooked) != hooked) || m->runner.context.fuel <= 0) m->runner.leave();
            return pc;
        };
        for (int k = 0; k < 9 && m->runner.context.fuel > 0; ++k) m->runner.run();
        check(m->cpu.R[0] == 3 && hooked == 3, "a hook is called once for each start");
        delete m;
    }
}

// The host does the work of a function: of all calls, or not of the second. It goes
// on in guest code and comes back at an address where nothing starts, and waits there
// for two services.
void places() {
    for (const bool declines : {false, true}) {
        Machine* m;
        One one(m, counts, {{0x1000, 0x1008}}, {0xe2800001, 0xe12fff1e});
        m->code(0x100, {0xe1a0e00f, 0xe3a0fa01, 0xe2522001, 0x1afffffb, 0xeafffffe});  // three times: mov lr, pc; mov pc, #0x1000
        m->code(0x200, {0xe2833001, 0xe3a0fc03});       // add r3, r3, #1; mov pc, #0x300
        m->cpu.R[15] = 0x100;
        m->cpu.R[2] = 3;
        m->runner.place(0x1000, true);
        m->runner.place(0x300, true);
        m->runner.context.fuel = 1000;
        int asked = 0, services = 0, waits = 0;
        bool complete = true;
        m->on_due = [] { return true; };
        m->on_service = [&](uint32_t pc) {
            if (++services > 90 || !m->cpu.R[2]) m->runner.leave();
            return pc;
        };
        m->on_place = [&](uint32_t pc, uint32_t& next) {
            complete &= m->cpu.R[15] == pc;
            if (pc == 0x1000) {
                if (++asked == 2 && declines) return false;
                next = 0x200;
                return true;
            }
            if (++waits % 3) { m->runner.context.attention = 1; next = pc; return true; }
            m->cpu.R[0] += 10;
            next = m->cpu.R[14];
            if (m->cpu.R[2] == 1) m->runner.leave();
            return true;
        };
        m->runner.run();
        const uint32_t done = declines ? 2 : 3;
        check(asked == 3 && m->cpu.R[3] == done && m->cpu.R[0] == 10 * done + (declines ? 1 : 0),
              "the host stands in for a function, and the body runs when it does not");
        check(waits == int(3 * done) && services >= int(2 * done) && complete, "it waits at a place without a function");
        m->runner.place(0x1000, false);
        check(m->runner.context.code[0] != 3, "a function without a place is open again");
        delete m;
    }
}

// The same from a body, whose frame waits for the host's work.
uint32_t FN_ABI calls_a_place(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t) {
    r[4] = r[14];
    r[14] = 0x1004;
    const uint32_t t = fn_call(r, cx, mem, 0x1000 + r[5]);
    if (t != 0x1004) return t;
    ++r[0];
    return r[4];
}
void place_of_a_body() {
    for (const uint32_t at : {0x1000u, 0x2000u}) {      // itself, and where nothing is
        Machine* m;
        One one(m, calls_a_place, {{0x1000, 0x1008}}, {0xe1a00000, 0xe1a00000});
        m->code(0x100, {0xeafffffe});
        m->cpu.R[14] = 0x100;
        m->cpu.R[15] = 0x1000;
        m->cpu.R[5] = at - 0x1000;
        m->runner.place(at, true);
        m->runner.context.fuel = 50;
        int asked = 0;
        m->on_place = [&](uint32_t, uint32_t& next) {
            if (++asked == 1 && at == 0x1000) return false;     // the first start is the guest's
            next = m->cpu.R[14];
            return true;
        };
        m->runner.run();
        check(m->cpu.R[0] == 1 && asked == (at == 0x1000 ? 2 : 1) && m->runner.counters.left_switched == 0,
              "a body calls what the host stands in for");
        delete m;
    }
}

// A handler that uses up the fuel: the host is asked again before the body that
// waits runs its next path.
void fuel_of_a_handler() {
    for (const int32_t left : {2, 3}) {
        Machine* m;
        One one(m, polls, {{0x1000, 0x1008}}, {0xe5910000, 0xeafffffd});
        m->code(0x18, {0xe1a00000, 0xe25ef004});        // nop; subs pc, lr, #4
        m->runner.context.fuel = 8;
        std::vector<int> rounds;
        m->on_service = [&](uint32_t pc) {
            rounds.push_back(int(m->cpu.R[0]));
            if (m->taken) { m->runner.leave(); return pc; }
            m->runner.context.fuel = left;
            ++m->pending;
            return m->interrupt(pc);
        };
        m->runner.run();
        check(m->taken == 1 && rounds.size() == 2, "one service raises the interrupt, one ends the run");
        check(rounds.back() - rounds.front() == (left > 2 ? 1 : 0), "a body does not go on when a handler has used up the fuel");
        delete m;
    }
}

void fuel_of_a_jump() {
    Machine* m;
    One one(m, jumps_to_its_middle, {{0x1000, 0x1008}}, {0xe1a00000, 0xeafffffd}, {0x1004, 0, 2, FN_ENTRY_LOOP});
    m->runner.context.fuel = 8;
    m->runner.run();
    check(m->services == 1 && m->cpu.R[0] == 2 && m->cpu.R[15] == 0x1004, "a jump into a body asks when the fuel is used up");
    delete m;
}

void identity() {
    // The constant of the function is two pages on.
    Machine* m;
    One one(m, loads, {{0x1000, 0x1008}, {0x3000, 0x3004}}, {0xe5910000, 0xeafffffd, 0x12345678});
    m->code(0x100, {0xe1a00000, 0xe3a0fa01});       // nop; mov pc, #0x1000
    m->cpu.R[15] = 0x100;
    check(m->bound.empty(), "no page is bound before the function is entered");
    m->runner.context.fuel = 1000;
    int reads = 0;
    m->on_device = [&](uint32_t) -> uint32_t {
        if (reads == 0) check(m->bound == std::set<uint32_t>{1, 3}, "the pages of its constants are bound with it");
        if (++reads == 2) { m->ram[0x3000] ^= 1; m->runner.wrote(0x3000, 4); }
        if (reads > 2) m->runner.leave();
        return 0;
    };
    m->runner.run();
    check(m->runner.counters.left_changed == 1, "a changed constant drops all frames");
    check(m->runner.counters.entered[FN_ENTRY_START] == 1, "and the function does not run again");
    delete m;
}

// A page that gives way to writes, and the reasons why no body runs.
void pages() {
    using Missing = FunctionHost::Missing;
    Machine* m;
    One one(m, loads, {{0x1000, 0x1008}}, {0xe5910000, 0xeafffffd});
    m->code(0x100, {0xe1a00000, 0xe3a0fa01});           // nop; mov pc, #0x1000
    m->cpu.R[15] = 0x100;
    m->runner.context.fuel = 1000;
    m->cpu.R[1] = 0x9000;
    check(!m->runner.runs(1), "nothing runs on a page that was never entered");
    int reads = 0;
    m->on_device = [&](uint32_t) -> uint32_t {
        ++reads;
        if (reads == 1) check(m->runner.runs(1) && !m->runner.runs(0), "the page of a function that runs");
        if (reads == 2) {
            m->ram[0x1000] ^= 1;                        // ldr r0, [r1] becomes [r1, #1]
            m->runner.wrote(0x1000, 0x1000);
            check(!m->runner.runs(1), "nor on one whose functions all differ");
            m->runner.release(1);
            m->bound.clear();
            m->runner.wrote(0x1000, 0x1000);
        }
        if (reads == 3) {
            check(m->bound == std::set<uint32_t>{1}, "a released page is asked for again");
            check(m->runner.counters.entered[FN_ENTRY_START] == 1, "changed code is interpreted");
            m->ram[0x1000] ^= 1;
            m->runner.wrote(0x1000, 4);
        }
        if (reads == 5) m->runner.leave();
        return 0;
    };
    m->runner.run();
    const auto& c = m->runner.counters;
    check(c.left_changed == 1, "a released page causes no second leave");
    check(c.entered[FN_ENTRY_START] == 2 && m->runner.runs(1), "restored bytes run in their body again");
    check(m->missed == std::vector<std::pair<uint32_t, Missing>>{{0x100, Missing::Unknown}, {0x1004, Missing::Inside}, {0x1000, Missing::Changed}},
          "each stretch without a body, once for each reason");
    delete m;
    One other(m, loads, {{0x1000, 0x1008}}, {0xe5910000, 0xeafffffd});
    m->ram[0x1000] ^= 1;
    m->cpu.R[1] = 0x9000;
    m->on_device = [&](uint32_t) -> uint32_t { m->runner.leave(); return 0; };
    m->runner.context.fuel = 9;
    m->runner.run();
    check(m->missed == std::vector<std::pair<uint32_t, Missing>>{{0x1000, Missing::Changed}}, "changed code is a reason of its own");
    delete m;
    One same(m, loads, {{0x1000, 0x1008}}, {0xe5910000, 0xeafffffd});
    m->cpu.R[1] = 0x9000;
    m->on_device = [&](uint32_t) -> uint32_t { m->runner.leave(); return 0; };
    m->runner.context.fuel = 9;
    m->runner.native = false;
    m->runner.run();
    check(!m->runner.counters.entered[FN_ENTRY_START] && m->runner.counters.missed == 1, "no body runs when the host wants none");
    delete m;
}

}  // namespace

int main() {
    interrupts();
    asked_again();
    exception_return_writes_back();
    failures();
    depth();
    status();
    access_and_attention();
    another_thread_lets_in();
    fuel();
    fuel_at_an_entry();
    hooks();
    places();
    place_of_a_body();
    fuel_of_a_handler();
    fuel_of_a_jump();
    identity();
    pages();
    if (!failed) std::printf("the runner keeps its rules\n");
    return failed != 0;
}
