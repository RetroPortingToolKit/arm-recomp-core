// SPDX-License-Identifier: MIT
#include "harness.h"

#include <algorithm>
#include <bit>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <ostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_map>

#include "host_steps.h"
#include "runner.h"
#if !defined(FN_CONSUMER_HEADER)
#include "store_log.h"
#endif

namespace arm_function {
namespace {

constexpr uint32_t outside = 0x0dea0000u;       // the return address of a trial
constexpr uint32_t longest_grant = 80;

uint64_t mix(uint64_t x) {                      // splitmix64
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ x >> 30) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ x >> 27) * 0x94d049bb133111ebull;
    return x ^ x >> 31;
}
struct Random {
    uint64_t state = 0;
    uint32_t next() { state += 0x9e3779b97f4a7c15ull; return uint32_t(mix(state) >> 16); }
    uint32_t below(uint32_t n) { return uint32_t(uint64_t(next()) * n >> 32); }
    bool one_in(uint32_t n) { return below(n) == 0; }
};

struct Page {
    alignas(8) uint8_t mine[4096];          // of the generated functions
    alignas(8) uint8_t reference[4096];
    bool program = false, bound = false, touched = false;
    uint64_t trial = 0;                     // that filled it, when it holds no program
};

struct Stored {
    uint32_t address, bytes, value;
    bool operator==(const Stored&) const = default;
};
struct Undo { uint32_t address; uint8_t old; };
// Time is in cycles, and is that when an instruction has ended. Every instruction
// takes some, so a time names one.
struct Moment { int64_t time; uint32_t pc; };
struct Handler { int64_t from, to; };           // an interrupt that the harness raised

class Worker final : public FunctionHost {
public:
    Worker(Arch arch, const FnBundle& bundle, const std::vector<Program>& programs, const HarnessOptions& options)
        : arch_(arch), bundle_(bundle), programs_(programs), options_(options), table_(size_t(1) << 20), pages_(size_t(1) << 20),
          cost_(*options.cost.policy), runner_(arch, cpu_, table_.data(), *this, bundle, cost_), reference_bus_(*this) {
        runner_.owner = this;
        runner_.watch = entering;
        report.programs.resize(programs.size());
        covered_.resize(programs.size());
        for (size_t p = 0; p < programs.size(); ++p) covered_[p].resize(programs[p].bytes.size() / 2 + 1);
        for (uint32_t k = 0; k < bundle.functions; ++k) starts_.push_back(bundle.function[k].start);
        Random r{mix(options.seed)};
        for (uint32_t& page : pool_) page = 0x02800u + r.below(0x5000);
        for (uint32_t k = 1; k < pool_size; k += 2) if (r.one_in(2)) pool_[k] = pool_[k - 1] + 1;
        for (size_t k = 0; k < contents_.size(); ++k) {
            bias_ = k < alike * 1024 ? Bias::Alike : Bias::None;
            if (k % 1024 == 0) for (uint32_t& w : few_) w = edge(r);
            contents_[k] = value(r);
        }
        for (uint32_t n = 0; n < bundle.functions; ++n)
            for (uint32_t k = 0; k < bundle.function[n].ranges; ++k) {
                const FnRange& at = bundle.range[bundle.function[n].range + k];
                for (uint32_t page = at.first >> 12; page <= (at.end - 1) >> 12; ++page)
                    if (auto& on = functions_on_[page]; on.empty() || on.back() != n) on.push_back(n);
            }
    }


    // Puts a program and those that can be there with it in place.
    void place(size_t program) {
        unbind();
        filling_ = options_.seed;       // the rest of a page with a program in it is always the same
        bias_ = Bias::None;
        for (uint32_t page : used_) release(page);
        used_.clear();
        placed_.clear();
        std::vector<size_t> order{program};
        for (size_t p = 0; p < programs_.size(); ++p) if (p != program) order.push_back(p);
        for (size_t p : order) {
            const uint64_t first = programs_[p].base, end = first + programs_[p].bytes.size();
            const bool free = std::none_of(placed_.begin(), placed_.end(), [&](size_t o) {
                return first < programs_[o].base + programs_[o].bytes.size() && programs_[o].base < end;
            });
            if (free) placed_.push_back(p);
        }
        for (size_t p : placed_)
            for (size_t k = 0; k < programs_[p].bytes.size(); ++k) {
                const uint32_t at = programs_[p].base + uint32_t(k);
                Page& page = page_of(at);
                page.program = true;
                page.mine[at & 4095u] = page.reference[at & 4095u] = programs_[p].bytes[k];
            }
        touched_.clear();
        for (uint32_t n : used_) pages_[n]->touched = false;
    }
    void unbind() {
        for (uint32_t n : bound_) pages_[n]->bound = false;
        bound_.clear();
        runner_.wrote_all();
        runner_.context.attention = 0;
    }

    void trial(size_t program, uint32_t function, uint32_t entry, unsigned number) {
        if (options_.only && (entry != options_.only || number != options_.only_trial)) return;
        HarnessProgram& into = report.programs[program];
        ++into.trials;
        function_ = function;
        random_.state = mix(mix(options_.seed * 1000003u + function) ^ (uint64_t(entry) << 16) ^ number);
        dispatch_ = &into.dispatch;
        begin(entry);
        native_here_ = 0;
        try {
            runner_.run();
            leaves(time());
            if (why_.empty() && !leaving_) fail("the run ended, and nobody had asked");
            sync("the end");
            if (why_.empty()) compare_memory();
        } catch (const std::exception& e) {
            why_ = std::string("exception: ") + e.what();
        }
        into.compared += done_;
        into.native += native_here_;
        if (!why_.empty()) {
            std::ostringstream text;
            text << programs_[program].name << " function " << std::hex << bundle_.function[function].start << " entry " << entry
                 << std::dec << " trial " << number << ": after " << done_ << " instructions, " << why_;
            report.failures.push_back(text.str());
        }
        end();
    }

    // One function, for the count of host instructions.
    HostCount count(size_t program, uint32_t function, uint32_t first, uint32_t trials) {
        if (!options_.cost.each) throw std::runtime_error("only instructions of equal cost can be counted");
        HostCount to;
        to.program = programs_[program].name;
        to.start = bundle_.function[function].start;
        to.instructions = bundle_.function[function].instructions;
        function_ = function;
        quiet_ = true;
        runner_.watch = [](void*, uint32_t) { host_steps::arrive(); };
        host_steps::start();
        for (uint32_t n = 0; n < trials; ++n) {
            random_.state = mix(mix(options_.seed * 1000003u + function) ^ (first + n));
            begin(to.start);
            runner_.context.depth = 64;
            runner_.context.fuel = int32_t(granted_ = options_.instructions * options_.cost.each);
            for (uint32_t p : pool_) if (Page& page = page_of(p << 12); !page.bound)
                table_[p].read = table_[p].write = uintptr_t(page.mine) - (uintptr_t(p) << 12);
            auto stepped = [&] {
                uint64_t all = runner_.counters.missed + runner_.counters.resumed;
                for (uint64_t k : runner_.counters.steps) all += k;
                return all;
            };
            const uint64_t before = stepped();
            runner_.run();
            const uint64_t ran = uint64_t(time()) / options_.cost.each;
            to.guest += ran - std::min(ran, stepped() - before);
            end();
        }
        to.host = host_steps::count();
        runner_.watch = entering;
        quiet_ = false;
        return to;
    }

    void summary() {
        for (size_t p = 0; p < programs_.size(); ++p)
            for (bool b : covered_[p]) report.programs[p].covered += b;
        for (size_t k = 0; k < native_.size(); ++k)
            if (native_[k]) report.native[armv4t::ir_op_name(armv4t::IrOp(k))] += native_[k];
        const RunnerCounters& c = runner_.counters;
        auto& e = report.events;
        e["bodies entered at a start"] += c.entered[0];
        e["bodies entered where a call comes back"] += c.entered[1];
        e["bodies entered at a loop"] += c.entered[2];
        e["bodies entered at a poll"] += c.entered[3];
        e["bodies entered at a resume address"] += c.entered[4];
        e["polls"] += c.polls;
        e["attention"] += c.attends;
        e["services"] += c.services;
        e["nested runs"] += c.nested;
        e["interpreted without a body"] += c.missed;
        e["interpreted up to the next entry"] += c.resumed;
        e["functions found different"] += c.different;
        e["frames dropped: code changed"] += c.left_changed;
        e["frames dropped: another thread"] += c.left_switched;
        e["frames dropped: too deep"] += c.left_deep;
        for (uint64_t n : c.steps) e["single steps"] += n;
    }
    std::vector<std::vector<bool>>& covered() { return covered_; }

    void stored(uint32_t address, uint32_t bytes, uint32_t value) {
        mine_.push_back({address, bytes, value});
        if (mine_.size() > runaway) run_away();
    }

    void went(uint32_t how) {
        if (!dispatch_) return;
        Dispatch& d = *dispatch_;
        switch (how) {
            case FN_HARNESS_CALLED: ++d.calls; break;
            case FN_HARNESS_CAME_BACK: ++d.came_back; break;
            default: ++d.jumps; break;
        }
    }
    void looked_up(uint32_t target, bool jump, bool known) {
        if (dispatch_) ++(jump ? dispatch_->jumps_by_table : dispatch_->calls_by_table);
        if (!known) return;
        // The body could have gone there itself, unless too many functions have
        // that address to test them one by one.
        unsigned all = 0, usable = 0;
        if (const auto on = functions_on_.find(target >> 12); on != functions_on_.end())
            for (uint32_t n : on->second)
                if (bundle_.function[n].start == target) { ++all; usable += runner_.context.code[n] == 0; }
        needless_ |= usable && all <= 4;        // sync says so: with fail() here GCC 15.2 breaks down
    }

    HarnessReport report;

    // ---- What generated code and the runner see ---------------------------------

    uint8_t read8(uint32_t a) override { return uint8_t(read(a, 1)); }
    uint16_t read16(uint32_t a) override { return uint16_t(read(a, 2)); }
    uint32_t read32(uint32_t a) override { return read(a, 4); }
    void write8(uint32_t a, uint8_t v) override { write(a, 1, v); }
    void write16(uint32_t a, uint16_t v) override { write(a, 2, v); }
    void write32(uint32_t a, uint32_t v) override { write(a, 4, v); }
    uint32_t coproc_read(uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2) override {
        disturb();
        return coprocessor_value(cp, op1, crn, crm, op2);
    }
    void coproc_write(uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2, uint32_t value) override {
        disturb();
        stored(cp << 16 | op1 << 12 | crn << 8 | crm << 4 | op2, 0, value);
    }
    void interpreting(uint32_t pc, bool asked) override {
        if (options_.only) std::fprintf(stderr, "%s %08x\n", asked ? "step" : "interpret", pc);
        if (quiet_) { if (!asked) leave(); return; }
        // A single step is paid with its block, before it runs.
        arrive(asked ? time() - int64_t(cost_at(pc)) : time());
        if (asked) stepped_.push_back({time(), pc});
        else interpreted_.push_back(time());
        if ((pc & ~1u) == outside) leave();
    }
    void code_page(uint32_t page) override {
        page_of(page << 12).bound = true;
        bound_.push_back(page);
        table_[page].write = 0;
    }
    bool due() override {
        if (quiet_) return false;
        const int64_t now = time_of_access();
        arrive(now, true);
        asked_.push_back(now);
        raised_ = -1;
        if (random_.one_in(8)) hurry();
        // One instruction may ask more than once (SWP), and one yes is enough.
        // A yes also holds until the service: dropped frames ask again.
        if (must_ < 0 && !random_.one_in(8)) must_ = now;
        return must_ >= 0;
    }

    uint32_t trap(Trap, uint32_t pc, uint32_t next) override {
        if (quiet_) { leave(); return next; }
        arrive(time());
        sync("a trap");
        if (!why_.empty()) { leave(); return next; }
        stops_.push_back({next, cpu_.R[13], cpu_.cpsr & 31u});
        if (!trapped_) { fail("the reference ran no trap here"); return next; }
        trapped_ = false;
        ++report.events[inline_traps_ ? "traps dealt with by the host" : "traps taken by the guest"];
        take_trap(reference_, pc, next);
        take_trap(cpu_, pc, next);
        return cpu_.R[15];      // bit 0 says nothing
    }

    uint32_t service(uint32_t pc) override {
        if (quiet_) { leave(); return pc; }
        arrive(time(), true);
        if (must_ >= 0) ++report.events["stops on time"];
        else if (runner_.context.fuel > 0 && runner_.counters.polls == polls_) fail("a service for no reason");
        polls_ = runner_.counters.polls;
        raised_ = must_ = empty_ = -1;
        asked_.push_back(time());
        sync("a service");
        // One more than the longest path: after a stop the runner may have to do one
        // instruction to reach an entry.
        if (runner_.context.fuel < std::min(granted_fuel_, 0) - int32_t((bundle_.longest_path + 1) * options_.cost.most))
            fail("a path without a safepoint is too long: " + std::to_string(runner_.context.fuel));
        if (!why_.empty() || done_ >= options_.instructions) { leave(); return pc; }
        grant();
        switch (random_.below(24)) {
            case 0:
                if (cpu_.cpsr & CPSR_I_BIT) break;
                ++report.events["interrupts"];
                return interrupt(pc);
            case 1: {
                ++report.events["thread switches by the host"];
                const FnEntry& e = bundle_.entry[random_.below(bundle_.entries)];
                const uint32_t status = cpu_.cpsr;
                randomize(cpu_, e.pc);
                cpu_.cpsr = (cpu_.cpsr & ~31u) | (status & 31u);
                reference_ = cpu_;
                return e.pc;
            }
            case 2: case 3:
                ++report.events["registers changed by the host"];
                for (unsigned n = 1 + random_.below(4); n--;) cpu_.R[random_.below(15)] = value();
                cpu_.cpsr = (cpu_.cpsr & 0x0fffffffu) | random_.next() << 28;
                reference_ = cpu_;
                call_may_wait();
                break;
            case 4: case 5:
                ++report.events["memory written by the host"];
                for (unsigned n = 1 + random_.below(8); n--;) poke(value() & ~3u, value());
                break;
            case 6:
                if (patches_) patch();
                break;
            case 7:
                for (uint32_t page : touched_) if (random_.one_in(4)) table_[page] = {};
                break;
            case 8: {
                const FnFunction& f = bundle_.function[random_.one_in(3) ? random_.below(bundle_.functions) : function_];
                const bool on = hooks_.insert(f.start).second;
                if (!on) hooks_.erase(f.start);
                runner_.hook(f.start, on);
                break;
            }
            default: break;
        }
        return pc;
    }

    uint32_t hook(uint32_t pc) override {
        arrive(time());
        sync("a hook");
        if (!why_.empty()) { leave(); return pc; }
        ++report.events["hooks"];
        if (!hooks_.contains(pc)) fail("no hook was asked for here");
        if (random_.one_in(3)) return pc;
        cpu_.R[0] = reference_.R[0] = value();
        if (random_.one_in(2)) return pc;
        reference_.R[15] = cpu_.R[14] & ~3u;        // done; back to the caller
        reference_.cpsr &= ~CPSR_T_BIT;
        return cpu_.R[14] & ~3u;
    }

private:
    // A loop without a safepoint. Nothing can stop it from here.
    [[noreturn]] void run_away() const {
        std::fprintf(stderr, "a body never comes to a safepoint; the trial is of function %08x\n", unsigned(bundle_.function[function_].start));
        std::_Exit(3);
    }

    // Enters one, and lets the handler run. What it comes back to may not be what
    // was interrupted: another thread with its own stack, mode and instruction
    // set, or the same address in another thread.
    uint32_t interrupt(uint32_t pc) {
        const Stop stop = runner_.stop_at(pc);
        take_interrupt(reference_, pc);
        take_interrupt(cpu_, pc);
        if (random_.one_in(4)) {
            const bool same = random_.one_in(3);
            const uint32_t to = same ? pc : bundle_.entry[random_.below(bundle_.entries)].pc;
            const uint32_t mode = random_.one_in(2) ? stop.mode : random_.one_in(2) ? 0x1fu : 0x13u;
            const uint32_t sp = (pool_[random_.below(pool_size)] << 12) + (random_.below(1025) << 2);
            ++report.events[same ? "handlers that return to the same place in another thread" : "handlers that switch threads"];
            for (ArmCpuState* cpu : {&cpu_, &reference_}) {
                cpu->R[14] = (to & ~1u) + 4;
                cpu->banked_spsr[ARM_BANK_IRQ] = (cpu->banked_spsr[ARM_BANK_IRQ] & ~0x3fu) | mode | (to & 1u) << 5;
                cpu->banked_sp[mode == 0x13u ? ARM_BANK_SUPERVISOR : ARM_BANK_USER] = sp;
            }
        }
        const uint64_t before = runner_.counters.nested, left = all_leaves();
        const size_t me = handlers_.size();
        handlers_.push_back({time(), INT64_MAX});
        stops_.push_back(stop);
        ++nested_;
        const uint32_t next = runner_.call(cpu_.R[15], stop);
        handlers_[me].to = time();
        if (all_leaves() - left != (next == FN_LEAVE ? 1u : 0u)) fail("the frames of a handler went without a reason, or stayed with one");
        if (next != FN_LEAVE && !(runner_.stop_at(next) == stop)) fail("an interrupt came back to another place");
        if (runner_.counters.nested == before && next != FN_LEAVE) fail("no handler ran");
        // The next one may have waited for the end of this one.
        if (next != FN_LEAVE) to_ask_.push_back(time());
        if (next != FN_LEAVE && runner_.context.fuel <= 0) empty_ = time();
        // A failure or a leave ends service at once.
        return next;
    }

    // The same memory, as the reference sees it.
    struct ReferenceBus final : armv4t::Bus {
        explicit ReferenceBus(Worker& w) : w(w) {}
        uint8_t read8(uint32_t a) override { return uint8_t(get(a, 1)); }
        uint16_t read16(uint32_t a) override { return uint16_t(get(a, 2)); }
        uint32_t read32(uint32_t a) override { return get(a, 4); }
        void write8(uint32_t a, uint8_t v) override { put(a, 1, v); }
        void write16(uint32_t a, uint16_t v) override { put(a, 2, v); }
        void write32(uint32_t a, uint32_t v) override { put(a, 4, v); }
        uint32_t coproc_read(uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2) override {
            return coprocessor_value(cp, op1, crn, crm, op2);
        }
        void coproc_write(uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2, uint32_t value) override {
            w.theirs_.push_back({cp << 16 | op1 << 12 | crn << 8 | crm << 4 | op2, 0, value});
        }
        uint32_t get(uint32_t a, uint32_t n) {
            uint32_t v = 0;
            std::memcpy(&v, w.page_of(a).reference + (a & 4095u), n);
            return v;
        }
        void put(uint32_t a, uint32_t n, uint32_t v) {
            w.theirs_.push_back({a, n, v});
            w.put_reference(a, n, v);
        }
        Worker& w;
    };

    static uint32_t coprocessor_value(uint32_t cp, uint32_t op1, uint32_t crn, uint32_t crm, uint32_t op2) {
        return uint32_t(mix(cp << 16 | op1 << 12 | crn << 8 | crm << 4 | op2));
    }
    uint32_t here() const { return cpu_.R[15] | (cpu_.cpsr >> 5 & 1u); }
    void fail(const std::string& why) { if (why_.empty()) why_ = why; }
    void leave() { leaving_ = true; runner_.leave(); }

    // ---- Reasons to stop ---------------------------------------------------------

    int64_t time() const { return granted_ - runner_.context.fuel; }
    // In an access, when the block may have paid for instructions after this one.
    int64_t time_of_access() const { return granted_ - runner_.remaining(); }
    uint64_t all_leaves() const {
        const RunnerCounters& c = runner_.counters;
        return c.left_asked + c.left_changed + c.left_switched + c.left_deep;
    }
    // Host frames were dropped since the host was last here: was that right?
    void leaves(int64_t now) {
        const RunnerCounters& c = runner_.counters;
        if (all_leaves() == left_) return;
        // The run ends with one of its own.
        if (all_leaves() - left_ > 1u + (leaving_ && c.left_asked != left_asked_))
            fail("host frames were dropped twice, and the host saw it once");
        if (c.left_asked != left_asked_ && !leaving_) fail("a leave says that the host asked");
        if (c.left_changed != left_changed_) {
            if (change_ != now) fail("a leave says that code has changed");
            change_ = -1;
            change_sure_ = false;
        }
        if (c.left_switched != left_switched_) switched_.push_back(now);
        // An instruction adds two levels at most: a call, and the search when that
        // function may not run. An interrupt adds one.
        if (c.left_deep != left_deep_ && 2 * (now - left_at_) + nested_ + 1 < depth_) fail("a leave says that calls nest too deep");
        left_ = all_leaves();
        left_asked_ = c.left_asked; left_changed_ = c.left_changed; left_switched_ = c.left_switched; left_deep_ = c.left_deep;
        left_at_ = now;
        nested_ = 0;
    }
    // The host has control. Nothing may have run since there was a reason to stop,
    // and unless this is the stop, there may be no reason left.
    void arrive(int64_t now, bool stops = false) {
        leaves(now);
        const auto late = [&](int64_t since) { return since >= 0 && (since != now || !stops); };
        if (late(raised_)) fail("attention was raised " + std::to_string(now - raised_) + " cycles ago, and nobody has asked for it");
        if (late(must_)) fail("the CPU had to stop " + std::to_string(now - must_) + " cycles ago");
        if (empty_ >= 0 && empty_ != now) fail("a handler used up the fuel " + std::to_string(now - empty_) + " cycles ago, and nobody has asked for more");
        if (change_ >= 0 && change_sure_) fail("code changed " + std::to_string(now - change_) + " cycles ago, and host frames stayed");
        change_ = -1;
        change_sure_ = false;
    }
    // Written bytes, already in memory: does a function that may be running have them?
    void code_written(uint32_t a, uint32_t n, int64_t now) {
        const auto on = functions_on_.find(a >> 12);
        if (on == functions_on_.end()) return;
        for (uint32_t number : on->second) {
            const FnFunction& f = bundle_.function[number];
            const Program& p = programs_[f.program];
            for (uint32_t k = 0; k < f.ranges; ++k) {
                const FnRange& r = bundle_.range[f.range + k];
                if (r.first >= a + n || a >= r.end) continue;
                for (uint32_t at = std::max(a, r.first); at < std::min(a + n, r.end); ++at) {
                    if (pages_[at >> 12]->mine[at & 4095u] == p.bytes[at - p.base]) continue;
                    change_ = now;
                    if (runner_.context.code[number] == 0) change_sure_ = true;
                }
            }
        }
    }
    uint32_t cost_at(uint32_t pc) {
        const uint32_t word = reference_word(pc & ~3u);
        const bool thumb = pc & 1u;
        return cost_.cycles(thumb ? armv4t::ThumbDecoder::decode(uint16_t(word >> (pc & 2u) * 8), pc & ~1u)
                                  : armv4t::ArmDecoder::decode(word, pc), true);
    }
    uint32_t reference_word(uint32_t a) { uint32_t v; std::memcpy(&v, page_of(a).mine + (a & 4095u), 4); return v; }

    // ---- Memory --------------------------------------------------------------------

    Page& page_of(uint32_t address) {
        const uint32_t n = address >> 12;
        const bool made = !pages_[n];
        if (made) {
            pages_[n] = std::make_unique<Page>();
            used_.push_back(n);
        }
        Page& p = *pages_[n];
        if (made || (!p.program && p.trial != trial_)) {
            // Other contents in each trial, or a branch on a loaded value goes one way for good.
            const uint64_t m = mix(filling_ ^ (uint64_t(n) << 32));
            const uint32_t* const from = &contents_[m / 2 % (bias_ == Bias::Alike && m & 1u ? alike : contents) * 1024];
            std::memcpy(p.mine, from, 4096);
            std::memcpy(p.reference, from, 4096);
            p.trial = trial_;
        }
        if (!p.touched) { p.touched = true; touched_.push_back(n); }
        return p;
    }
    void release(uint32_t n) { pages_[n].reset(); table_[n] = {}; }
    void put_reference(uint32_t a, uint32_t n, uint32_t v) {
        Page& p = page_of(a);
        for (uint32_t k = 0; k < n; ++k) {
            undo_.push_back({a + k, p.reference[(a & 4095u) + k]});
            p.reference[(a & 4095u) + k] = uint8_t(v >> 8 * k);
        }
    }

    // The same flags in another form, as a body may find them after others ran.
    static void entering(void* owner, uint32_t) {
        Worker& w = *static_cast<Worker*>(owner);
        w.arrive(w.time());
        w.disguise();
    }
    void disguise() {
        Random& random = random_;
        FnContext& cx = runner_.context;
        if (cx.kind[FN_KIND_NZ] | cx.kind[FN_KIND_C] | cx.kind[FN_KIND_V] || random.one_in(4)) return;
        FnContext other = cx;
        other.flag_a = value();
        other.flag_b = random.one_in(4) ? other.flag_a : value();
        const uint8_t kind = random.one_in(2) ? FN_SUB : FN_ADD;
        for (uint8_t& k : other.kind) k = kind;
        const uint32_t differ = fn_flags(&cx) ^ fn_flags(&other);
        if (!(differ & 0xc0000000u)) other.nz = random.next();
        else other.kind[FN_KIND_NZ] = FN_WORD;
        if (!(differ & 0x20000000u)) other.carry = uint64_t(random.next()) << 32;
        else other.kind[FN_KIND_C] = FN_WORD;
        if (!(differ & 0x10000000u)) other.overflow = random.next();
        else other.kind[FN_KIND_V] = FN_WORD;
        other.kind[3] = 0;
        cx = other;
    }
    void disturb() {
        if (quiet_) return;
        if (random_.one_in(12)) {
            runner_.context.attention = 1;
            if (runner_.context.site) raised_ = time_of_access();   // else it reads an instruction, which then runs
        }
        if (random_.one_in(16)) hurry();
    }
    // The next event comes nearer or moves away.
    void hurry() {
        ++report.events["fuel replaced during an access"];
        const int32_t old = runner_.remaining(), now = int32_t(random_.below(longest_grant));
        runner_.set_remaining(now);
        granted_ += uint64_t(int64_t(now) - old);
        granted_fuel_ = runner_.context.fuel;
        if (granted_fuel_ > 0) empty_ = -1;
    }
    // An access that a body could not make itself. The engine may map the page.
    Page& visit(uint32_t a) {
        Page& p = page_of(a);
        if (runner_.checking()) return p;
        const uint32_t n = a >> 12;
        if (runner_.context.site && !quiet_)
            for (int64_t since : {raised_, must_, change_sure_ ? change_ : -1})
                if (since >= 0 && since != time_of_access()) fail("an access after the CPU had to stop, at time " + std::to_string(since));
        if (quiet_ || random_.one_in(2)) table_[n].read = uintptr_t(p.mine) - (uintptr_t(n) << 12);
        if ((quiet_ || random_.one_in(2)) && !p.bound) table_[n].write = uintptr_t(p.mine) - (uintptr_t(n) << 12);
        disturb();
        if (options_.only) std::fprintf(stderr, "access %08x by %08x\n", a, FN_SITE_PC(runner_.context.site));
        if (visits_.size() > runaway) run_away();
        if (runner_.context.site) visits_.push_back({time_of_access(), FN_SITE_PC(runner_.context.site)});
        return p;
    }
    uint32_t read(uint32_t a, uint32_t n) {
        uint32_t v = 0;
        std::memcpy(&v, visit(a).mine + (a & 4095u), n);
        return v;
    }
    void write(uint32_t a, uint32_t n, uint32_t v) {
        Page& p = visit(a);
        std::memcpy(p.mine + (a & 4095u), &v, n);
        stored(a, n, v);
        if (!p.bound) return;
        if (!quiet_) code_written(a, n, time_of_access());
        runner_.wrote(a, n);
    }
    void poke(uint32_t a, uint32_t v) {    // a write that no instruction made
        Page& p = page_of(a);
        put_reference(a, 4, v);
        std::memcpy(p.mine + (a & 4095u), &v, 4);
        if (!p.bound) return;
        code_written(a, 4, time());
        runner_.wrote(a, 4);
    }
    void patch() {
        ++report.events["code patches"];
        const FnFunction& f = bundle_.function[random_.one_in(3) ? random_.below(bundle_.functions) : function_];
        const FnRange& r = bundle_.range[f.range + random_.below(f.ranges)];
        const uint32_t at = r.first + random_.below(r.end - r.first), old = reference_bus_.get(at & ~3u, 4);
        poke(at & ~3u, random_.one_in(2) ? old ^ 1u << random_.below(32) : random_.next());
    }

    // ---- A trial ----------------------------------------------------------------------

    // Values that programs like: addresses, small numbers, edges, functions.
    // An immediate of the function or the value of a register, or minus that: what it compares with.
    uint32_t familiar(Random& r) { return r.one_in(4) ? 0u - known(r) : known(r); }
    uint32_t known(Random& r) {
        if (r.one_in(3)) return cpu_.R[r.below(15)];
        const FnFunction& f = bundle_.function[function_];
        const FnRange& range = bundle_.range[f.range + r.below(f.ranges)];
        const uint32_t at = range.first + r.below(range.end - range.first);
        if (f.start & 1u) return reference_bus_.get(at & ~1u, 2) & 255u;
        const uint32_t word = reference_bus_.get(at & ~3u, 4);
        return std::rotr(word & 255u, int(word >> 8 & 15u) * 2);
    }

    uint32_t value() { return random_.one_in(8) ? familiar(random_) : value(random_); }
    uint32_t value(Random& r) const {
        const uint32_t page = pool_[r.below(pool_size)] << 12;
        if (bias_ == Bias::PageEnds && r.one_in(2)) return page + 4096u - (r.one_in(4) ? r.below(24) : r.below(16) << 2);
        if (bias_ == Bias::Alike && !r.one_in(4)) return few_[r.below(4)];
        switch (r.below(16)) {
            case 0: case 1: case 2: case 3: return page + (r.below(1024) << 2);
            case 4: case 5: return page + 4096u - (r.below(20) << 2);
            case 6: return page + r.below(4096);
            case 7: case 8: case 9: return r.below(40);
            case 10: return 0u - r.below(40);
            case 11: return edge(r);
            case 12: return r.next();
            case 13: return starts_[r.below(uint32_t(starts_.size()))];
            case 14: return 1u << r.below(32);
            default: return r.below(0x10000);
        }
    }

    static uint32_t edge(Random& r) {
        constexpr uint32_t edges[] = {0, 1, 0x7fffffffu, 0x80000000u, 0xffffffffu, 0x80000001u};
        return edges[r.below(6)];
    }
    // A value that meets a constant of the function: one for which a comparison with
    // it, a sum or a difference comes out as nothing, or misses that by one.
    uint32_t edge_of_code() {
        const FnFunction& f = bundle_.function[function_];
        const Program& p = programs_[f.program];
        const FnRange& r = bundle_.range[f.range + random_.below(f.ranges)];
        const uint32_t size = f.start & 1u ? 2 : 4, count = (r.end - r.first) / size, first = random_.below(count + !count);
        for (uint32_t k = 0; k < std::min(count, 16u); ++k) {
            const uint32_t at = r.first + (first + k) % count * size;
            uint32_t word = 0;
            std::memcpy(&word, &p.bytes[at - p.base], size);
            const auto i = size == 2 ? armv4t::ThumbDecoder::decode(uint16_t(word), at) : armv4t::ArmDecoder::decode(word, at);
            if (i.op == armv4t::IrOp::Undefined || i.op > armv4t::IrOp::MVN || i.op2.kind != armv4t::Op2::Kind::Imm) continue;
            const uint32_t v = random_.one_in(2) ? i.op2.imm_value : 0u - i.op2.imm_value;
            return v + (random_.one_in(3) ? random_.below(3) - 1u : 0u);
        }
        return edge(random_);
    }
    uint32_t stack() {
        const uint32_t page = pool_[random_.below(pool_size)] << 12;
        if (bias_ == Bias::PageEnds) return page + 4096u + (random_.below(24) << 2) - 48u;
        return page + (random_.below(1025) << 2);
    }

    void randomize(ArmCpuState& cpu, uint32_t pc) {
        for (uint32_t& r : cpu.R) r = value(random_);   // not what the trial before left
        for (uint32_t& r : cpu.R) if (random_.one_in(6)) r = familiar(random_);
        cpu.R[13] = stack();
        cpu.R[14] = random_.one_in(4) ? value() : outside;
        cpu.R[15] = pc & ~1u;
        constexpr uint32_t modes[] = {0x1f, 0x1f, 0x1f, 0x1f, 0x13, 0x12, 0x10, 0x11};
        cpu.cpsr = random_.next() << 28 | (random_.next() & 0x080000c0u) | modes[random_.below(8)] | (pc & 1u) << 5;
        for (unsigned k = 0; k < ARM_BANK_COUNT; ++k) {
            cpu.banked_sp[k] = stack();
            cpu.banked_lr[k] = value();
            cpu.banked_spsr[k] = random_.next() << 28 | (random_.next() & 0x080000e0u) | modes[random_.below(8)];
        }
        for (unsigned k = 0; k < 5; ++k) { cpu.r8_12_user[k] = value(); cpu.r8_12_fiq[k] = value(); }
    }

    void grant() {
        const uint32_t more = random_.one_in(4) ? random_.below(4) : random_.one_in(3) ? 1 + random_.below(12) : 10 + random_.below(longest_grant - 9);
        granted_ += more;
        runner_.context.fuel += int32_t(more);
        granted_fuel_ = runner_.context.fuel;
    }

    void begin(uint32_t entry) {
        why_.clear();
        mine_.clear();
        theirs_.clear();
        visits_.clear();
        interpreted_.clear();
        stepped_.clear();
        path_.clear();
        undo_.clear();
        handlers_.clear();
        stops_.clear();
        switched_.clear();
        asked_.clear();
        to_ask_.clear();
        next_visit_ = next_interpreted_ = next_stepped_ = next_switched_ = next_to_ask_ = 0;
        granted_ = spent_ = left_at_ = 0;
        done_ = 0;
        raised_ = must_ = empty_ = change_ = -1;
        change_sure_ = leaving_ = needless_ = false;
        nested_ = 0;
        ++trial_;
        filling_ = random_.state;
        bias_ = random_.one_in(4) ? Bias::PageEnds : random_.one_in(3) ? Bias::Alike : Bias::None;
        few_[0] = edge(random_);
        few_[1] = edge(random_) + (random_.one_in(4) ? random_.below(3) - 1u : 0u);
        few_[2] = 0u - random_.below(2) + random_.below(3);
        few_[3] = edge_of_code();
        trapped_ = false;
        inline_traps_ = random_.one_in(2);
        patches_ = random_.one_in(4);
        if (!quiet_) unbind();      // a trial is the same whatever ran before
        randomize(cpu_, entry);
        reference_ = cpu_;
        FnContext& cx = runner_.context;
        cx.fuel = 0;
        cx.site = 0;
        cx.depth = depth_ = random_.one_in(4) ? int32_t(random_.below(4)) : 64;
        grant();
        for (uint32_t n : pool_) if (random_.one_in(2)) {
            Page& p = page_of(n << 12);
            if (p.bound) continue;
            table_[n].read = table_[n].write = uintptr_t(p.mine) - (uintptr_t(n) << 12);
        }
        if (patches_ && random_.one_in(4)) patch();
        for (uint32_t pc : hooks_) runner_.hook(pc, false);
        hooks_.clear();
        change_ = -1;
        change_sure_ = false;
        polls_ = runner_.counters.polls;
        left_ = all_leaves();
        const RunnerCounters& c = runner_.counters;
        left_asked_ = c.left_asked; left_changed_ = c.left_changed; left_switched_ = c.left_switched; left_deep_ = c.left_deep;
    }

    void end() {
        // Pages of programs become as they were. The others are filled anew.
        for (size_t k = undo_.size(); k-- > 0;)
            if (Page& p = *pages_[undo_[k].address >> 12]; p.program) p.reference[undo_[k].address & 4095u] = undo_[k].old;
        std::vector<uint32_t> changed;
        for (uint32_t n : touched_) {
            Page& p = *pages_[n];
            if (!p.program || !std::memcmp(p.mine, p.reference, 4096)) continue;
            std::memcpy(p.mine, p.reference, 4096);
            if (p.bound) changed.push_back(n);
        }
        for (uint32_t n : changed) runner_.wrote(n << 12, 4096);    // which reads, so it touches pages too
        for (uint32_t n : touched_) { pages_[n]->touched = false; table_[n] = {}; }
        touched_.clear();
        if (used_.size() < 6000) return;
        std::erase_if(used_, [&](uint32_t n) {
            if (pages_[n]->program || pages_[n]->bound) return false;
            release(n);
            return true;
        });
    }

    void compare_memory() {
        for (uint32_t n : touched_) {
            const Page& p = *pages_[n];
            if (!std::memcmp(p.mine, p.reference, 4096)) continue;
            uint32_t at = 0;
            while (p.mine[at] == p.reference[at]) ++at;
            std::ostringstream text;
            text << "memory differs at " << std::hex << (n << 12) + at;
            return fail(text.str());
        }
    }

    void take_trap(ArmCpuState& cpu, uint32_t pc, uint32_t next) {
        if (inline_traps_) {
            const uint64_t m = mix(uint64_t(pc) << 32 | cpu.R[0]);
            cpu.R[0] = uint32_t(m);
            cpu.R[1] ^= uint32_t(m >> 32);
            cpu.R[15] = next & ~1u;
            return;
        }
        armv4t::PackedCpuStateView view(cpu);
        armv4t::Interpreter::enter_swi(view, next & ~1u, next & 1u);
        view.publish_control();
        cpu.R[15] = vector() + 8;
    }
    void take_interrupt(ArmCpuState& cpu, uint32_t pc) {
        armv4t::PackedCpuStateView view(cpu);
        armv4t::Interpreter::enter_irq(view, pc & ~1u);
        view.publish_control();
        cpu.R[15] = vector() + 0x18;
    }
    uint32_t vector() const {
        for (size_t p : placed_) if (programs_[p].base == 0xffff0000u) return 0xffff0000u;
        return 0;
    }

    // Brings the reference to where the generated code is, and compares.
    void sync(const char* where) {
        if (!why_.empty()) return;
        if (needless_) return fail("a call or jump to a known function went through the table");
        const int64_t until = time();
        if (options_.only) std::fprintf(stderr, "%s: at %08x, %lld cycles\n", where, here(), (long long)until);
        if (until < spent_) return fail("the generated code went back by " + std::to_string(spent_ - until));
        // The host itself may have led to a place that waits further out.
        for (; next_switched_ < switched_.size() && switched_[next_switched_] == spent_; ++next_switched_)
            if (!awaited()) fail("a leave says that the thread was switched, at a place where nobody waits");
        while (spent_ < until) {
            if (trapped_) return fail(std::string("the reference took a trap before ") + where);
            const uint32_t pc = reference_.R[15];
            armv4t::PackedCpuStateView view(reference_);
            const armv4t::Instr i = fetch(reference_bus_, pc, view.thumb);
            const uint32_t mode = reference_.cpsr & 31u, masks = reference_.cpsr & (CPSR_I_BIT | CPSR_F_BIT);
            const int64_t began = spent_;
            spent_ += cost_.cycles(i, armv4t::Interpreter::cond_passes(i.cond, view.cpsr));
            const auto result = reference_step(arch_, view, reference_bus_, i);
            view.publish_control();
            if (options_.only) std::fprintf(stderr, "  %08x %s\n", pc, armv4t::ir_op_name(i.op));
            trapped_ = result != armv4t::Interpreter::Result::Normal && result != armv4t::Interpreter::Result::Branched;
            path_.push_back({spent_, pc});
            if (masks & ~reference_.cpsr) to_ask_.push_back(spent_);
            went_on(i, result == armv4t::Interpreter::Result::Branched, mode != 0x10u && mode != 0x1fu);
            const bool stepped = next_stepped_ < stepped_.size() && stepped_[next_stepped_].time == spent_;
            if (stepped) {
                if ((stepped_[next_stepped_].pc & ~1u) != pc) return fail("a single step of another instruction");
                ++next_stepped_;
            }
            if (next_interpreted_ < interpreted_.size() && interpreted_[next_interpreted_] == began) ++next_interpreted_;
            else {
                if (!stepped) { ++native_[size_t(i.op)]; ++native_here_; }
                for (size_t p : placed_)
                    if (pc - programs_[p].base < programs_[p].bytes.size()) covered_[p][(pc - programs_[p].base) / 2] = true;
            }
            ++done_;
        }
        if (spent_ != until) return fail("the charge is wrong: " + std::to_string(until) + " cycles, where instructions end at " +
                                         std::to_string(path_.back().time));
        // An interrupt may have waited for its mask. After the last instruction so
        // far there is still time to ask.
        for (; next_to_ask_ < to_ask_.size() && to_ask_[next_to_ask_] < until; ++next_to_ask_)
            if (!std::binary_search(asked_.begin(), asked_.end(), to_ask_[next_to_ask_]))
                return fail("interrupts were let in " + std::to_string(until - to_ask_[next_to_ask_]) + " cycles ago, and nobody asked for one");
        if (next_stepped_ != stepped_.size() || next_interpreted_ != interpreted_.size() || next_switched_ != switched_.size())
            return fail("something happened at a time when no instruction ended");
        std::ostringstream text;
        text << std::hex;
        for (; next_visit_ < visits_.size(); ++next_visit_) {
            const Moment& v = visits_[next_visit_];
            const auto at = std::lower_bound(path_.begin(), path_.end(), v.time, [](const Moment& m, int64_t t) { return m.time < t; });
            if (at == path_.end() || at->time != v.time || at->pc != (v.pc & ~1u))
                text << " an access says it is at " << v.pc << " at time " << std::dec << v.time << std::hex << ", the reference was at "
                     << (at == path_.end() ? 0u : at->pc);
        }
        for (unsigned r = 0; r < 16; ++r)
            if (cpu_.R[r] != reference_.R[r]) text << " r" << std::dec << r << std::hex << "=" << cpu_.R[r] << " not " << reference_.R[r];
        if (cpu_.cpsr != reference_.cpsr) text << " status=" << cpu_.cpsr << " not " << reference_.cpsr;
        if (std::memcmp(&cpu_.banked_sp, &reference_.banked_sp, sizeof(ArmCpuState) - offsetof(ArmCpuState, banked_sp)))
            text << " banked registers differ";
        if (options_.stores_logged && mine_ != theirs_) {
            size_t k = 0;
            while (k < mine_.size() && k < theirs_.size() && mine_[k] == theirs_[k]) ++k;
            text << " store " << k << " of " << mine_.size() << "/" << theirs_.size() << " differs";
            if (k < mine_.size()) text << ", made " << mine_[k].address << ":" << mine_[k].bytes << "=" << mine_[k].value;
            if (k < theirs_.size()) text << ", expected " << theirs_[k].address << ":" << theirs_[k].bytes << "=" << theirs_[k].value;
        }
        mine_.clear();
        theirs_.clear();
        if (text.str().empty()) return;
        text << "; last at";
        for (size_t k = path_.size() < 6 ? 0 : path_.size() - 6; k < path_.size(); ++k) text << " " << path_[k].pc;
        fail(std::string("at ") + where + text.str());
    }
    // Does a host frame wait for the place where the reference is, as far as the
    // reference can know?
    bool awaited() const {
        const Stop now{reference_.R[15] | (reference_.cpsr >> 5 & 1u), reference_.R[13], reference_.cpsr & 31u};
        return std::find(stops_.begin(), stops_.end(), now) != stops_.end();
    }
    // A search for a function may start after any instruction, also where one
    // function runs into the next. It waits for the address in r14.
    void call_may_wait() {
        const Stop stop{aligned(reference_.R[14]), reference_.R[13], reference_.cpsr & 31u};
        if (stops_.empty() || !(stops_.back() == stop)) stops_.push_back(stop);
    }
    // Where an exception returns to a place that no host frame can wait for, the
    // frames must have been dropped, and only there.
    void went_on(const armv4t::Instr& i, bool branched, bool privileged) {
        const bool returns = branched && privileged && ((i.op == armv4t::IrOp::LDM && i.block.s_bit) ||
                                            (i.set_flags && i.rd == 15 && i.op != armv4t::IrOp::LDM));
        const bool dropped = next_switched_ < switched_.size() && switched_[next_switched_] == spent_;
        if (dropped) ++next_switched_;
        if (returns || dropped) {
            const bool awaited = this->awaited();
            const bool handling = std::any_of(handlers_.begin(), handlers_.end(), [&](const Handler& h) { return h.from < spent_ && spent_ <= h.to; });
            if (dropped && !returns && !awaited) fail("a leave says that the thread was switched");
            if (!dropped && handling && !awaited) fail("a thread was switched, and host frames stayed");
            if (dropped) ++report.events["thread switches that the reference saw too"];
        }
        call_may_wait();
    }

    enum class Bias { None, PageEnds, Alike };
    static constexpr uint32_t pool_size = 48;
    static constexpr size_t runaway = 1u << 20;
    static constexpr size_t contents = 128;     // of pages
    static constexpr size_t alike = 32;         // so many of them hold only a few values
    std::vector<uint32_t> bound_;
    bool quiet_ = false;
    std::set<uint32_t> hooks_;
    const Arch arch_;
    const FnBundle& bundle_;
    const std::vector<Program>& programs_;
    const HarnessOptions& options_;
    std::vector<FnPage> table_;
    std::vector<std::unique_ptr<Page>> pages_;
    std::vector<uint32_t> used_, touched_, starts_;
    uint32_t pool_[pool_size] = {};
    std::vector<uint32_t> contents_ = std::vector<uint32_t>(contents * 1024);
    std::unordered_map<uint32_t, std::vector<uint32_t>> functions_on_;     // by page
    Bias bias_ = Bias::None;
    uint32_t few_[4] = {};
    uint64_t trial_ = 0, filling_ = 0;
    std::vector<size_t> placed_;
    const arm_recomp::CostPolicy& cost_;
    ArmCpuState cpu_{}, reference_{};
    Runner runner_;
    ReferenceBus reference_bus_;
    Random random_;

    std::string why_;
    std::vector<Stored> mine_, theirs_;
    std::vector<Moment> visits_, stepped_, path_;   // path_: of the reference
    std::vector<int64_t> interpreted_, switched_;   // when each began; when frames were dropped for another thread
    std::vector<int64_t> asked_, to_ask_;       // when the host was asked to stop; when it had to be, for an interrupt
    std::vector<Handler> handlers_;
    std::vector<Stop> stops_;                   // where a host frame may wait
    std::vector<Undo> undo_;
    size_t next_visit_ = 0, next_interpreted_ = 0, next_stepped_ = 0, next_switched_ = 0, next_to_ask_ = 0;
    int64_t granted_ = 0;                       // cycles
    int64_t spent_ = 0;                         // by the reference
    int64_t raised_ = -1;                       // when attention was raised and nobody has asked yet
    int64_t must_ = -1;                         // when due() said to stop
    int64_t empty_ = -1;                        // when a handler ended and left no fuel for the code that waited
    int64_t change_ = -1;                       // when code of a bound function changed
    bool change_sure_ = false, leaving_ = false, needless_ = false;
    uint64_t left_ = 0, left_asked_ = 0, left_changed_ = 0, left_switched_ = 0, left_deep_ = 0, polls_ = 0, native_here_ = 0;
    int64_t left_at_ = 0;                       // when host frames were dropped last
    int32_t depth_ = 0, nested_ = 0;
    Dispatch* dispatch_ = nullptr;
    int32_t granted_fuel_ = 0;                  // what there was when the code went on
    uint64_t done_ = 0;                         // instructions that the reference ran
    uint32_t function_ = 0;
    bool trapped_ = false, inline_traps_ = false, patches_ = false;
    std::array<uint64_t, 128> native_{};
    std::vector<std::vector<bool>> covered_;
};

}  // namespace

HarnessReport run_harness(Arch arch, const FnBundle& bundle, const std::vector<Program>& programs, const HarnessOptions& options) {
    std::vector<std::vector<uint32_t>> entries(bundle.functions);
    for (uint32_t k = 0; k < bundle.entries; ++k) entries[bundle.entry[k].function].push_back(bundle.entry[k].pc);
    HarnessReport all;
    all.programs.resize(programs.size());
    for (uint32_t n = 0; n < bundle.functions; ++n) {
        HarnessProgram& p = all.programs[bundle.function[n].program];
        ++p.functions;
        p.entries += entries[n].size();
        p.instructions += bundle.function[n].instructions;
    }
    if (!options.count.empty()) {
        if (!host_steps::can()) throw std::runtime_error("this host cannot count its instructions");
        // Files come in the order of the bundle. Of the last function only the
        // start is known, so a page stands for its size.
        uintptr_t first = UINTPTR_MAX, last = 0;
        for (uint32_t n = 0; n < bundle.functions; ++n) {
            first = std::min(first, uintptr_t(bundle.function[n].body));
            last = std::max(last, uintptr_t(bundle.function[n].body));
        }
        host_steps::range(first, last + 4096);
        const auto worker = std::make_unique<Worker>(arch, bundle, programs, options);
        size_t placed = SIZE_MAX;
        for (uint32_t n = 0; n < bundle.functions; ++n) {
            const FnFunction& f = bundle.function[n];
            if (std::find(options.count.begin(), options.count.end(), std::pair(programs[f.program].name, f.start)) == options.count.end()) continue;
            if (placed != f.program) { worker->place(f.program); placed = f.program; }
            all.host.push_back(worker->count(f.program, n, 0, options.trials));
        }
        return all;
    }
    std::vector<std::vector<bool>> covered(programs.size());
    std::mutex lock;
    std::atomic<uint32_t> next{0};
    std::atomic<unsigned> failed{0};
    auto work = [&] {
        auto worker = std::make_unique<Worker>(arch, bundle, programs, options);
        size_t placed = SIZE_MAX;
        for (uint32_t n; (n = next.fetch_add(1)) < bundle.functions && failed < options.failures;) {
            const FnFunction& f = bundle.function[n];
            if (!options.functions.empty() && std::find(options.functions.begin(), options.functions.end(), n) == options.functions.end()) continue;
            if (placed != f.program) { worker->place(f.program); placed = f.program; }
            const size_t before = worker->report.failures.size();
            for (uint32_t pc : entries[n])
                for (unsigned t = 0; t < options.trials && worker->report.failures.size() == before; ++t) worker->trial(f.program, n, pc, t);
            // Anywhere else control arrives by interpreting.
            for (unsigned t = 0; t < options.trials && worker->report.failures.size() == before; ++t) {
                const FnRange& r = bundle.range[f.range + t % f.ranges];
                const uint32_t step = f.start & 1u ? 2 : 4;
                const uint32_t at = r.first + uint32_t(mix(uint64_t(n) << 32 | t) % ((r.end - r.first) / step)) * step;
                worker->trial(f.program, n, at | (f.start & 1u), t);
            }
            failed += unsigned(worker->report.failures.size() - before);
        }
        worker->summary();
        const std::lock_guard<std::mutex> hold(lock);
        for (size_t p = 0; p < programs.size(); ++p) {
            HarnessProgram& to = all.programs[p];
            const HarnessProgram& from = worker->report.programs[p];
            to.trials += from.trials;
            to.compared += from.compared;
            to.native += from.native;
            to.dispatch.calls += from.dispatch.calls;
            to.dispatch.calls_by_table += from.dispatch.calls_by_table;
            to.dispatch.came_back += from.dispatch.came_back;
            to.dispatch.jumps += from.dispatch.jumps;
            to.dispatch.jumps_by_table += from.dispatch.jumps_by_table;
            covered[p].resize(worker->covered()[p].size());
            for (size_t k = 0; k < covered[p].size(); ++k) if (worker->covered()[p][k]) covered[p][k] = true;
        }
        for (const auto& [name, n] : worker->report.native) all.native[name] += n;
        for (const auto& [name, n] : worker->report.events) all.events[name] += n;
        all.failures.insert(all.failures.end(), worker->report.failures.begin(), worker->report.failures.end());
    };
    std::vector<std::thread> threads;
    for (unsigned k = 1; k < options.threads; ++k) threads.emplace_back(work);
    work();
    for (std::thread& t : threads) t.join();
    for (size_t p = 0; p < programs.size(); ++p) {
        all.programs[p].name = programs[p].name;
        for (bool b : covered[p]) all.programs[p].covered += b;
    }
    return all;
}

bool can_count_host_instructions() { return host_steps::can(); }

void write_report(std::ostream& out, const HarnessReport& report) {
    auto list = [&](const char* name, const std::map<std::string, uint64_t>& values) {
        out << "\"" << name << "\":{";
        const char* comma = "";
        for (const auto& [k, v] : values) { out << comma << "\n\"" << k << "\":" << v; comma = ","; }
        out << "}";
    };
    out << "{\"programs\":[";
    const char* comma = "";
    for (const HarnessProgram& p : report.programs) {
        out << comma << "\n{\"name\":\"" << p.name << "\",\"functions\":" << p.functions << ",\"entries\":" << p.entries
            << ",\"trials\":" << p.trials << ",\"compared\":" << p.compared << ",\"native\":" << p.native
            << ",\"instructions\":" << p.instructions << ",\"covered\":" << p.covered
            << ",\"dispatch\":{\"calls\":" << p.dispatch.calls << ",\"calls_by_table\":" << p.dispatch.calls_by_table << ",\"came_back\":" << p.dispatch.came_back
            << ",\"jumps\":" << p.dispatch.jumps << ",\"jumps_by_table\":" << p.dispatch.jumps_by_table << "}}";
        comma = ",";
    }
    out << "],\n";
    list("native", report.native);
    out << ",\n";
    list("events", report.events);
    out << ",\n\"host\":[";
    comma = "";
    for (const HostCount& h : report.host) {
        out << comma << "\n{\"program\":\"" << h.program << "\",\"start\":" << h.start << ",\"instructions\":" << h.instructions << ",\"guest\":" << h.guest << ",\"host\":" << h.host
            << "}";
        comma = ",";
    }
    out << "],\n\"failures\":[";
    comma = "";
    for (const std::string& f : report.failures) { out << comma << "\n\"" << f << "\""; comma = ","; }
    out << "]}\n";
}

}  // namespace arm_function

extern "C" void FN_ABI fn_harness_went(FnContext* cx, uint32_t how) {
    static_cast<arm_function::Worker*>(static_cast<arm_function::Runner*>(cx->runner)->owner)->went(how);
}
extern "C" void FN_ABI fn_harness_looked_up(FnContext* cx, uint32_t target, uint32_t jump, uint32_t known) {
    static_cast<arm_function::Worker*>(static_cast<arm_function::Runner*>(cx->runner)->owner)->looked_up(target, jump, known);
}
extern "C" void FN_ABI fn_harness_stored(FnContext* cx, uint32_t address, uint32_t bytes, uint32_t value) {
    static_cast<arm_function::Worker*>(static_cast<arm_function::Runner*>(cx->runner)->owner)->stored(address, bytes, value);
}
