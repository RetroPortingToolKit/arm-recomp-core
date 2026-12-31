// SPDX-License-Identifier: MIT
// runner.h - runs generated functions, and everything between them.
//
// A runner belongs to one CPU. It enters a body by table, steps the reference
// interpreter where no body can run, and goes back to a body at the next entry.
// The same loop serves the outermost run, an interrupt, an exception and a call
// to unknown code. A nested one has a stop: where the code that it interrupts
// goes on, with the stack pointer and mode of that code. It ends when the CPU is
// there again. An exception that returns to any other place has switched threads;
// then all host frames are dropped, and the outermost loop goes on there.
//
// While bodies run, the four flags live in the context and the program counter
// is the value that is handed on. Before the host is called, both are put into
// the CPU state.
#pragma once

#include <array>
#include <cstdint>
#include <exception>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "arm_recomp/cost_policy.hpp"
#include "function_abi.h"
#include "reference.h"
#include "runtime_arm_types.h"

namespace arm_function {

// What the consumer supplies. Addresses of code have bit 0 set for Thumb.
//
// Every function may throw. No exception crosses a generated frame: the runner
// keeps it, drops its frames with the state complete after the current
// instruction, calls nothing here any more, and throws again from run(). The
// engine must let it pass before it runs any other piece of its schedule.
//
// Fuel. Any of these may change what is left, for instance when a write to a
// device brings the next event nearer; use Runner::set_remaining. The body goes on
// with the new value, also when due() then says that there is nothing to do.
class FunctionHost : public armv4t::Bus {
public:
    enum class Trap { Swi, Undefined };

    // Nothing is left of the fuel, or somebody raised attention and due()
    // agreed. The state is complete and pc is the next instruction. Sets new
    // fuel, enters one interrupt and runs it with Runner::call, may ask to leave.
    // Returns where to go on. When call gave FN_LEAVE it returns that at once.
    //
    // The runner takes only the address from the result. Whether it is Thumb code
    // is in the status register: an exception returns to Thumb code at an even
    // address. The same holds for trap.
    virtual uint32_t service(uint32_t pc) = 0;
    // Attention is raised. True when the CPU must stop here: a stop or halt, DMA
    // that holds the bus, the end of the slice, or an interrupt that is pending
    // and not masked. It must change nothing but the fuel, and none of the
    // engine's own signals to unwind. It is asked again when call has come back
    // inside service, because the end of a handler can let the next one in; so
    // service enters one at a time.
    virtual bool due() { return true; }
    // Returns the address to go on at: next when the trap is dealt with, else
    // the handler, which comes back to next.
    virtual uint32_t trap(Trap trap, uint32_t pc, uint32_t next) = 0;
    // From now on this 4 KB page holds bound code. It must have no write entry
    // in the page table, and every write to it must reach Runner::wrote.
    virtual void code_page(uint32_t /*page*/) {}
    // A hooked function is about to start. Returns pc to run it, or where to go
    // on instead, as BX takes it: bit 0 says Thumb.
    virtual uint32_t hook(uint32_t pc) { return pc; }
    // The CPU has come to a place that the host asked for with Runner::place, by a
    // call, a return, a jump that leaves a function, or after a stop. True when the
    // host has done the guest's work from there; next is then where to go on, as BX
    // takes it. That may be the same place: it is asked again after the due service,
    // which is how it waits. The state is complete before and must be after.
    virtual bool stand_in(uint32_t /*pc*/, uint32_t& /*next*/) { return false; }
    // One instruction is about to run in the reference interpreter: as a single
    // step that a body asked for and paid, or because no body runs.
    virtual void interpreting(uint32_t /*pc*/, bool /*asked*/) {}
    // No body runs at pc, so the interpreter takes over until one does. Told
    // before the first instruction of each such stretch, and again where a jump
    // or call inside it leads to code with another reason. All registers but the
    // program counter are complete.
    enum class Missing {
        Unknown,        // no function has this address
        Inside,         // one has, but no entry there
        Changed         // its bytes are not those that the function was made from
    };
    virtual void missing(uint32_t /*pc*/, Missing /*why*/) {}
};

// Where a CPU is, with what tells two visits of one address apart.
struct Stop {
    uint32_t pc = FN_NOWHERE;       // bit 0: Thumb, from the status register
    uint32_t sp = 0, mode = 0;
    bool operator==(const Stop&) const = default;
};

// Why all host frames were dropped.
enum class Leave : uint8_t { None, Asked, Changed, Switched, Deep };

struct RunnerCounters {
    uint64_t entered[5] = {};               // bodies entered by table, by FN_ENTRY_*
    uint64_t polls = 0, attends = 0, services = 0, calls = 0, jumps = 0, nested = 0;
    uint64_t missed = 0, resumed = 0;       // instructions interpreted: no body, and up to the next entry of one
    uint64_t checked = 0, different = 0;    // functions compared with memory
    // Why host frames were dropped: code changed, another thread, no more
    // nesting, and the consumer asked. A function that runs further up may be the
    // one that changed, so nobody goes on in the middle.
    uint64_t left_changed = 0, left_switched = 0, left_deep = 0, left_asked = 0;
    std::array<uint64_t, 128> steps{};      // single steps asked for by bodies, by armv4t::IrOp
    std::unordered_map<uint32_t, uint64_t> misses, resumes;     // by address
};

class Runner {
public:
    Runner(Arch arch, ArmCpuState& cpu, const FnPage* pages, FunctionHost& host, const FnBundle& bundle,
           const arm_recomp::CostPolicy& cost = arm_recomp::CostPolicy::constant(), int depth = 256);
    // Each level of depth is one body, or one runner with its body. tools/
    // check_functions.py reports the largest host frames; context.depth may be
    // set before any run().
    Runner(const Runner&) = delete;
    Runner& operator=(const Runner&) = delete;

    // Runs until the host asks to leave. The state is complete afterwards.
    void run();
    // The CPU as it is now, about to go on at pc. In service, taken before an
    // interrupt is entered, this is what its handler comes back to; the entry
    // changes the stack pointer and the mode.
    Stop stop_at(uint32_t pc) const { return {on(pc), cpu_.R[13], mode()}; }
    // From service: an interrupt has been entered and its handler is at pc. Runs
    // until the CPU is at stop. Returns what service must return then.
    uint32_t call(uint32_t pc, const Stop& stop);
    void leave() { leave_ = true; context.attention = 1; }

    // The bytes there may have changed. Called after the change.
    void wrote(uint32_t address, uint32_t bytes);
    // The same for all of memory: another mapping, or a loaded state. Asks again
    // for the pages of bound code.
    void wrote_all();
    // Whether a function that may run has bytes on this page.
    bool runs(uint32_t page) const;
    // Forget what is known about the functions on this page: each is compared
    // again before it runs, and code_page is called again. For a page that has
    // become the target of writes, so that they need no comparison each. When
    // runs() was true, frames of its functions may be open, so it is allowed only
    // after a change, which drops them all.
    void release(uint32_t page);
    void hook(uint32_t pc, bool on);
    // Ask FunctionHost::stand_in at this address, whether or not a function starts
    // there. A body that runs over the address does not ask.
    void place(uint32_t pc, bool on);

    // Fuel left after the instruction that the host is being called for.
    // context.site names it; 0 is an access that no instruction makes.
    int32_t remaining() const { return context.fuel + int32_t(FN_SITE_REST(context.site)); }
    // The body has paid for the rest of its block, which a new amount must cover.
    void set_remaining(int32_t fuel) { context.fuel = fuel - int32_t(FN_SITE_REST(context.site)); }

    // Whether the host is being asked for bytes of code, to compare them.
    bool checking() const { return checking_; }

    // False: the interpreter runs everything, for a host that must see each
    // instruction. May change only before run().
    bool native = true;
    // When set, called before the runner enters a body.
    void (*watch)(void* owner, uint32_t function) = nullptr;
    FnContext context{};
    void* owner = nullptr;          // for the consumer
    RunnerCounters counters;

    // Entry points of generated code; see function_abi.h. None may be inlined
    // into its caller: a function with the calling convention of FN_ABI cannot
    // hold a try block on every host.
    FN_OUTLINE uint64_t load(uint32_t address, uint32_t type, uint64_t site);
    FN_OUTLINE uint32_t store(uint32_t address, uint32_t type, uint32_t value, uint64_t site);
    FN_OUTLINE uint32_t load_many(uint32_t address, uint32_t list, uint64_t site);
    FN_OUTLINE uint32_t store_many(uint32_t address, uint32_t list, uint64_t site);
    FN_OUTLINE uint32_t poll(uint32_t pc, uint32_t cost);
    FN_OUTLINE uint32_t attend(uint64_t site, uint32_t function);
    FN_OUTLINE uint32_t attend(uint64_t site, uint32_t function, uint32_t& again);
    FN_OUTLINE uint32_t enter(uint32_t pc);
    FN_OUTLINE uint32_t step(uint32_t pc, bool pay);
    FN_OUTLINE uint32_t trap(FunctionHost::Trap trap, uint32_t pc, uint32_t next);
    FN_OUTLINE uint32_t set_status(uint32_t value, uint32_t mask, uint32_t next);
    FN_OUTLINE uint32_t coprocessor(uint32_t what, uint32_t next);
    FN_OUTLINE uint32_t deep(uint32_t target) { return drop(target, Leave::Deep); }
    FN_OUTLINE uint32_t lost(uint32_t function, uint32_t entry);
    uint32_t start_of(uint32_t function) const { return bundle_.function[function].start; }

private:
    enum : uint8_t { Same, Unchecked, Different, Hooked };
    // The nested loops, innermost first.
    struct Frame { Stop stop; const Frame* outer; };
    bool at(const Stop& stop, uint32_t pc) const { return stop == Stop{pc, cpu_.R[13], mode()}; }
    // An address that the host gives, in the instruction set of the CPU.
    uint32_t on(uint32_t pc) const { return cpu_.cpsr & CPSR_T_BIT ? pc | 1u : pc & ~3u; }
    uint32_t from_host(uint32_t pc) const { return left_ == Leave::None ? on(pc) : FN_LEAVE; }

    template <class F> uint32_t guarded(F&& f, uint32_t otherwise);
    void complete(uint32_t pc);
    void take_flags();
    uint32_t here() const { return cpu_.R[15] | (cpu_.cpsr >> 5 & 1u); }
    uint32_t mode() const { return cpu_.cpsr & 31u; }
    uint32_t drop(uint32_t pc, Leave why);
    uint32_t service(uint32_t pc);
    uint32_t settle(uint32_t pc);
    bool asked();
    uint32_t loop(uint32_t pc);
    uint32_t nested(uint32_t pc, const Stop& stop);
    uint32_t body(const FnEntry& entry);
    const FnEntry* find(uint32_t pc);
    bool usable(uint32_t function);
    bool matches(uint32_t function);
    void set(uint32_t function, uint8_t state);
    bool holds(uint32_t function, uint32_t pc) const;
    uint8_t byte(uint32_t address);
    FunctionHost::Missing why(uint32_t pc) const;
    bool stood_in(uint32_t pc, uint32_t& next);

    const Arch arch_;
    ArmCpuState& cpu_;
    const FnPage* const pages_;
    FunctionHost& host_;
    const FnBundle& bundle_;
    const arm_recomp::CostPolicy& cost_;

    std::vector<uint32_t> table_;                           // hash of an address to its first entry
    uint32_t mask_ = 0;
    std::vector<uint8_t> code_, state_, hooked_, placed_;
    std::unordered_set<uint32_t> places_;
    std::vector<Stop> told_;        // starts whose hook ran before the frames went
    std::vector<std::vector<uint8_t>> snapshot_;
    std::unordered_map<uint32_t, std::vector<uint32_t>> on_page_;  // functions by page
    std::unordered_map<uint32_t, bool> bound_;

    armv4t::Instr last_{};          // the instruction of the last step
    const Frame* frame_ = nullptr;
    bool called_ = false;           // an interrupt ran in service
    bool leave_ = false;            // the host asked
    bool checking_ = false;
    bool changed_ = false;          // code of a bound function
    Leave left_ = Leave::None;      // else everybody returns to run()
    bool returned_ = false;         // from an exception, to the innermost stop
    std::exception_ptr failure_;
};

}  // namespace arm_function
