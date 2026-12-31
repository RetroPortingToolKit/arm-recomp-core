// SPDX-License-Identifier: MIT
#include "runner.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>

#include "emitter.h"

namespace arm_function {

using armv4t::IrOp;

Runner::Runner(Arch arch, ArmCpuState& cpu, const FnPage* pages, FunctionHost& host, const FnBundle& bundle,
               const arm_recomp::CostPolicy& cost, int depth)
    : arch_(arch), cpu_(cpu), pages_(pages), host_(host), bundle_(bundle), cost_(cost) {
    if (bundle.version != FN_ABI_VERSION) throw std::runtime_error("functions of another ABI version");
    if (bundle.arch != (arch == Arch::V4T ? 4u : 5u)) throw std::runtime_error("functions of another architecture");
    code_.assign(bundle.functions, Unchecked);
    state_ = code_;
    hooked_.assign(bundle.functions, 0);
    placed_ = hooked_;
    snapshot_.resize(bundle.functions);
    for (mask_ = 1; mask_ < 2 * bundle.entries + 2; mask_ *= 2) {}
    table_.assign(mask_--, UINT32_MAX);
    for (uint32_t k = 0; k < bundle.entries; ++k) {
        const uint32_t pc = bundle.entry[k].pc;
        if (k && bundle.entry[k - 1].pc == pc) continue;
        uint32_t slot = pc * 0x9e3779b1u >> 7 & mask_;
        while (table_[slot] != UINT32_MAX) slot = (slot + 1) & mask_;
        table_[slot] = k;
    }
    for (uint32_t n = 0; n < bundle.functions; ++n) {
        const FnFunction& f = bundle.function[n];
        for (uint32_t k = 0; k < f.ranges; ++k) {
            const FnRange& r = bundle.range[f.range + k];
            for (uint32_t page = r.first >> 12; page <= (r.end - 1u) >> 12; ++page) {
                auto& list = on_page_[page];
                if (list.empty() || list.back() != n) list.push_back(n);
            }
        }
    }
    context.code = code_.data();
    context.status = &cpu_.cpsr;
    context.depth = depth;
    context.runner = this;
}

// ---- State ----------------------------------------------------------------------

void Runner::complete(uint32_t pc) {
    pc = aligned(pc);
    cpu_.R[15] = pc & ~1u;
    cpu_.cpsr = (cpu_.cpsr & FN_STATUS_KEPT) | fn_flags(&context) | (pc & 1u) << 5;
}

void Runner::take_flags() {
    context.nz = FN_NZ_OF(cpu_.cpsr);
    context.carry = FN_CARRY_OF(cpu_.cpsr);
    context.overflow = FN_OVERFLOW_OF(cpu_.cpsr);
    for (uint8_t& kind : context.kind) kind = FN_WORD;
}

// Runs a callback. A failure is kept until no generated frame is left.
template <class F> uint32_t Runner::guarded(F&& f, uint32_t otherwise) {
    try {
        return f();
    } catch (...) {
        if (!failure_) failure_ = std::current_exception();
        leave();
        return otherwise;
    }
}

uint32_t Runner::drop(uint32_t pc, Leave why) {
    complete(pc);
    left_ = why;
    if (why == Leave::Asked) ++counters.left_asked;
    if (why == Leave::Changed) ++counters.left_changed;
    if (why == Leave::Switched) ++counters.left_switched;
    if (why == Leave::Deep) ++counters.left_deep;
    return FN_LEAVE;
}

uint32_t Runner::service(uint32_t pc) {
    for (;;) {
        if (leave_) return drop(pc, Leave::Asked);
        if (changed_) return drop(pc, Leave::Changed);
        ++counters.services;
        complete(pc);
        context.attention = 0;
        context.site = uint64_t(pc) << 32;
        called_ = false;
        const uint32_t next = guarded([&] { return host_.service(pc); }, pc);
        take_flags();
        if (left_ != Leave::None) return FN_LEAVE;
        pc = from_host(next);
        // The end of a handler may let the next interrupt in. The handler may also
        // have used up the fuel: its last path had none left to pay with, and the
        // code that waits here must not run another.
        const bool called = std::exchange(called_, false);
        if (called) context.attention = 1;
        if (!asked() && !(called && context.fuel <= 0)) return pc;
    }
}

bool Runner::asked() {
    if (!context.attention) return false;
    if (leave_ || changed_) return true;
    if (guarded([&] { return host_.due() ? 1u : 0u; }, 1)) return true;
    context.attention = 0;
    return false;
}

uint32_t Runner::settle(uint32_t pc) {
    context.site = uint64_t(pc) << 32;
    return asked() ? service(pc) : pc;
}

// ---- Code identity ----------------------------------------------------------------

uint8_t Runner::byte(uint32_t address) {
    const uintptr_t p = pages_[address >> 12].read;
    return p ? *reinterpret_cast<const uint8_t*>(p + address) : host_.read8(address);
}

void Runner::set(uint32_t n, uint8_t state) {
    state_[n] = state;
    code_[n] = hooked_[n] || placed_[n] ? uint8_t(Hooked) : state;
}

bool Runner::matches(uint32_t n) {
    // These reads are ours, not those of the instruction that runs.
    struct Aside {
        Runner& r;
        const uint64_t site = std::exchange(r.context.site, 0);
        const bool was = std::exchange(r.checking_, true);
        ~Aside() { r.context.site = site; r.checking_ = was; }
    } aside{*this};
    const FnFunction& f = bundle_.function[n];
    ++counters.checked;
    std::vector<uint8_t>& kept = snapshot_[n];
    if (!kept.empty()) {
        size_t at = 0;
        for (uint32_t k = 0; k < f.ranges; ++k)
            for (uint32_t a = bundle_.range[f.range + k].first; a < bundle_.range[f.range + k].end; ++a)
                if (byte(a) != kept[at++]) return false;
        return true;
    }
    std::vector<uint8_t> live;
    uint64_t hash = identity_start;
    for (uint32_t k = 0; k < f.ranges; ++k)
        for (uint32_t a = bundle_.range[f.range + k].first; a < bundle_.range[f.range + k].end; ++a) {
            live.push_back(byte(a));
            hash = identity_add(hash, live.back());
        }
    if (hash != f.hash) return false;
    kept = std::move(live);
    return true;
}

bool Runner::usable(uint32_t n) {
    if (state_[n] == Unchecked) {
        const FnFunction& f = bundle_.function[n];
        for (uint32_t k = 0; k < f.ranges; ++k)
            for (uint32_t page = bundle_.range[f.range + k].first >> 12; page <= (bundle_.range[f.range + k].end - 1u) >> 12; ++page)
                if (bool& bound = bound_[page]; !bound) { bound = true; host_.code_page(page); }
        const bool same = matches(n);
        counters.different += !same;
        set(n, same ? Same : Different);
    }
    return state_[n] == Same;
}

void Runner::wrote(uint32_t address, uint32_t bytes) {
    if (!bytes) return;
    const uint32_t last = address + (bytes - 1u);
    for (uint32_t page = address >> 12; page <= last >> 12; ++page) {
        const auto found = on_page_.find(page);
        if (found == on_page_.end()) continue;
        for (uint32_t n : found->second) {
            if (state_[n] == Unchecked) continue;
            const FnFunction& f = bundle_.function[n];
            bool touches = false;
            for (uint32_t k = 0; k < f.ranges && !touches; ++k) {
                const FnRange& r = bundle_.range[f.range + k];
                touches = r.first <= last && address < r.end;
            }
            if (!touches) continue;
            // One that was different may be itself again: see at its next entry.
            // One that runs must stop now.
            if (state_[n] == Different) set(n, Unchecked);
            else if (!matches(n)) {
                ++counters.different;
                set(n, Different);
                changed_ = true;
                context.attention = 1;
            }
        }
    }
}

void Runner::wrote_all() {
    // Functions elsewhere are unchecked as it is.
    for (const auto& [page, bound] : bound_)
        if (bound) for (uint32_t n : on_page_.at(page)) set(n, Unchecked);
    bound_.clear();
    changed_ = true;
    context.attention = 1;
}

bool Runner::runs(uint32_t page) const {
    const auto found = on_page_.find(page);
    if (found == on_page_.end()) return false;
    for (uint32_t n : found->second) if (state_[n] == Same) return true;
    return false;
}

void Runner::release(uint32_t page) {
    const auto found = on_page_.find(page);
    if (found == on_page_.end()) return;
    for (uint32_t n : found->second) set(n, Unchecked);
    bound_.erase(page);
}

void Runner::hook(uint32_t pc, bool on) {
    for (uint32_t n = 0; n < bundle_.functions; ++n)
        if (bundle_.function[n].start == pc) { hooked_[n] = on; set(n, state_[n]); }
}

void Runner::place(uint32_t pc, bool on) {
    if (on) places_.insert(pc); else places_.erase(pc);
    // So that other bodies enter the function through the loop, at any entry.
    for (uint32_t n = 0; n < bundle_.functions; ++n)
        if (holds(n, pc)) {
            placed_[n] = std::any_of(places_.begin(), places_.end(), [&](uint32_t at) { return holds(n, at); });
            set(n, state_[n]);
        }
}

// ---- Finding a body ------------------------------------------------------------------

const FnEntry* Runner::find(uint32_t pc) {
    if (!native) return nullptr;
    for (uint32_t slot = pc * 0x9e3779b1u >> 7 & mask_; table_[slot] != UINT32_MAX; slot = (slot + 1) & mask_) {
        uint32_t k = table_[slot];
        if (bundle_.entry[k].pc != pc) continue;
        for (; k < bundle_.entries && bundle_.entry[k].pc == pc; ++k)
            if (usable(bundle_.entry[k].function)) return &bundle_.entry[k];
        return nullptr;
    }
    return nullptr;
}

bool Runner::holds(uint32_t n, uint32_t pc) const {
    const FnFunction& f = bundle_.function[n];
    if ((pc ^ f.start) & 1u) return false;
    for (uint32_t k = 0; k < f.ranges; ++k)
        if (pc >= bundle_.range[f.range + k].first && pc < bundle_.range[f.range + k].end) return true;
    return false;
}

FunctionHost::Missing Runner::why(uint32_t pc) const {
    const auto found = on_page_.find(pc >> 12);
    auto reason = FunctionHost::Missing::Unknown;
    if (found != on_page_.end())
        for (uint32_t n : found->second)
            if (holds(n, pc)) {
                if (state_[n] == Different) return FunctionHost::Missing::Changed;
                reason = FunctionHost::Missing::Inside;
            }
    return reason;
}

uint32_t Runner::body(const FnEntry& entry) {
    ++counters.entered[entry.kind];
    if (hooked_[entry.function] && entry.kind == FN_ENTRY_START) {
        const Stop start{entry.pc, cpu_.R[13], mode()};
        // One call for each start, also when the frames went after the hook.
        const auto told = std::find(told_.begin(), told_.end(), start);
        if (told != told_.end()) told_.erase(told);
        else {
            complete(entry.pc);
            const uint32_t to = guarded([&] { return host_.hook(entry.pc); }, entry.pc);
            take_flags();
            if (to != entry.pc) return settle(to);
            if (context.attention) {
                const Stop now{entry.pc, cpu_.R[13], mode()};
                if (told_.size() == 16) told_.erase(told_.begin());     // of threads that never came back
                told_.push_back(now);
                const uint32_t next = settle(to);
                if (left_ != Leave::None || next != entry.pc) return next;
                if (const auto mine = std::find(told_.begin(), told_.end(), now); mine != told_.end()) told_.erase(mine);
            }
        }
    }
    if (watch) watch(owner, entry.function);
    return bundle_.function[entry.function].body(cpu_.R, &context, pages_, entry.index);
}

bool Runner::stood_in(uint32_t pc, uint32_t& next) {
    if (places_.empty() || !places_.contains(pc)) return false;
    complete(pc);
    context.site = uint64_t(pc) << 32;
    bool done = false;
    uint32_t to = pc;
    guarded([&] { done = host_.stand_in(pc, to); return 0u; }, 0);
    take_flags();
    if (!done && !failure_) return false;
    next = settle(to);
    return true;
}

// ---- Running --------------------------------------------------------------------------

uint32_t Runner::loop(uint32_t pc) {
    bool missing = false;
    auto reason = FunctionHost::Missing::Unknown;
    uint32_t follows = 0;       // the address after the last instruction interpreted here
    for (;;) {
        uint32_t next = pc;
        if (context.fuel <= 0 || context.attention) {
            next = context.fuel <= 0 ? service(pc) : settle(pc);
            if (left_ != Leave::None) return FN_LEAVE;
            if (context.fuel <= 0 && next == pc) continue;
        }
        if (next == pc) {
            if (stood_in(pc, next)) {
                missing = false;
            } else if (const FnEntry* entry = find(pc)) {
                missing = false;
                next = body(*entry);
            } else {
                if (!missing || pc != follows) {
                    const auto now = why(pc);
                    if (!missing || now != reason) {
                        ++counters.misses[pc];
                        guarded([&] { host_.missing(pc, now); return 0u; }, 0);
                    }
                    reason = now;
                }
                missing = true;
                follows = pc + (pc & 1u ? 2u : 4u);
                ++counters.missed;
                next = step(pc, true);
            }
            if (left_ != Leave::None) return FN_LEAVE;
        }
        returned_ = false;
        pc = aligned(next);
        if (!frame_) continue;
        if (at(frame_->stop, pc)) return pc;
        // Without an exception return a switch shows only when it leads to code
        // that waits further out.
        for (const Frame* f = frame_->outer; f; f = f->outer)
            if (at(f->stop, pc)) return drop(pc, Leave::Switched);
    }
}

uint32_t Runner::nested(uint32_t pc, const Stop& stop) {
    if (context.depth <= 0) return drop(pc, Leave::Deep);
    --context.depth;
    ++counters.nested;
    const Frame frame{stop, frame_};
    frame_ = &frame;
    const uint32_t next = loop(pc);
    frame_ = frame.outer;
    ++context.depth;
    return next;
}

uint32_t Runner::call(uint32_t pc, const Stop& stop) {
    take_flags();
    const uint32_t next = nested(on(pc), stop);
    if (left_ == Leave::None) complete(next);
    called_ = true;
    return next;
}

void Runner::run() {
    take_flags();
    changed_ = false;       // no body runs yet
    const int32_t depth = context.depth;
    for (;;) {
        left_ = Leave::None;
        returned_ = false;
        frame_ = nullptr;
        loop(here());
        context.depth = depth;
        changed_ = false;
        if (left_ != Leave::Asked) continue;
        leave_ = false;
        if (failure_) std::rethrow_exception(std::exchange(failure_, nullptr));
        return;
    }
}

uint32_t Runner::step(uint32_t pc, bool pay) {
    complete(pc);
    const uint32_t masks = cpu_.cpsr & (CPSR_I_BIT | CPSR_F_BIT);
    const bool thumb = pc & 1u;
    const uint32_t next = (pc & ~1u) + (thumb ? 2u : 4u);
    auto result = armv4t::Interpreter::Result::Normal;
    const bool privileged = mode() != 0x10u && mode() != 0x1fu;
    context.site = 0;
    guarded([&] {
        host_.interpreting(pc, !pay);
        last_ = fetch(host_, pc & ~1u, thumb);
        context.site = uint64_t(pc) << 32;
        armv4t::PackedCpuStateView view(cpu_);
        if (pay) context.fuel -= int32_t(cost_.cycles(last_, armv4t::Interpreter::cond_passes(last_.cond, view.cpsr)));
        else ++counters.steps[size_t(last_.op)];
        result = reference_step(arch_, view, host_, last_);
        view.publish_control();
        return 0u;
    }, 0);
    take_flags();
    if (result == armv4t::Interpreter::Result::Swi) return trap(FunctionHost::Trap::Swi, pc, next | (pc & 1u));
    if (result == armv4t::Interpreter::Result::Undefined || result == armv4t::Interpreter::Result::NotImplemented)
        return trap(FunctionHost::Trap::Undefined, pc, next | (pc & 1u));
    // Also when the frames are dropped below: the thread that goes on may let in
    // what the last one kept out.
    if (masks & ~cpu_.cpsr) context.attention = 1;
    if (privileged && result == armv4t::Interpreter::Result::Branched &&
        ((last_.op == IrOp::LDM && last_.block.s_bit) || (last_.set_flags && last_.rd == 15 && last_.op != IrOp::LDM))) {
        // From an exception. When the innermost loop did not enter it, the guest
        // goes on somewhere else, and so do we.
        if (frame_ && !at(frame_->stop, aligned(here()))) return drop(here(), Leave::Switched);
        returned_ = frame_ != nullptr;
    }
    // Whoever waits at that stop settles it, with the frames of the handler gone.
    return returned_ ? here() : settle(here());
}

// ---- Called by generated code ------------------------------------------------------------

uint64_t Runner::load(uint32_t address, uint32_t type, uint64_t site) {
    context.site = site;
    const uint32_t value = guarded([&]() -> uint32_t {
        switch (type) {
            case FN_U8: return host_.read8(address);
            case FN_S8: return uint32_t(int32_t(int8_t(host_.read8(address))));
            case FN_U16: return address & 1u ? fn_ror(host_.read16(address & ~1u), 8) : host_.read16(address);
            case FN_S16: return address & 1u ? uint32_t(int32_t(int8_t(host_.read8(address))))
                                             : uint32_t(int32_t(int16_t(host_.read16(address))));
            default: return fn_ror(host_.read32(address & ~3u), 8u * (address & 3u));
        }
    }, 0);
    return uint64_t(asked()) << 32 | value;
}

uint32_t Runner::store(uint32_t address, uint32_t type, uint32_t value, uint64_t site) {
    context.site = site;
    guarded([&] {
        if (type == FN_U8) host_.write8(address, uint8_t(value));
        else if (type == FN_U16) host_.write16(address & ~1u, uint16_t(value));
        else host_.write32(address & ~3u, value);
        return 0u;
    }, 0);
    return asked();
}

uint32_t Runner::load_many(uint32_t address, uint32_t list, uint64_t site) {
    context.site = site;
    guarded([&] {
        for (unsigned r = 0; r < 16; ++r)
            if (list >> r & 1u) { cpu_.R[r] = host_.read32(address); address += 4; }
        return 0u;
    }, 0);
    return asked();
}

uint32_t Runner::store_many(uint32_t address, uint32_t list, uint64_t site) {
    context.site = site;
    guarded([&] {
        for (unsigned r = 0; r < 16; ++r)
            if (list >> r & 1u) { host_.write32(address, cpu_.R[r]); address += 4; }
        return 0u;
    }, 0);
    return asked();
}

uint32_t Runner::poll(uint32_t pc, uint32_t cost) {
    ++counters.polls;
    context.fuel += int32_t(cost);
    context.site = uint64_t(pc) << 32;
    const uint32_t next = service(pc);
    // What was granted may not cover the block. It runs all the same, so that
    // every service makes some progress.
    if (next == pc) context.fuel -= int32_t(cost);
    return next;
}

uint32_t Runner::attend(uint64_t site, uint32_t function) {
    uint32_t again = 0;
    const uint32_t next = attend(site, function, again);
    context.again = again;      // set last: what ran meanwhile had its own
    return next;
}

uint32_t Runner::attend(uint64_t site, uint32_t function, uint32_t& again) {
    ++counters.attends;
    uint32_t pc = aligned(FN_SITE_PC(site));
    context.fuel += int32_t(FN_SITE_REST(site));
    context.site = uint64_t(pc) << 32;
    uint32_t next = service(pc);
    if (next != pc || left_ != Leave::None) return next;
    if (holds(function, pc)) ++counters.resumes[pc];
    // The body goes on at its next entry. Until there, one by one.
    while (holds(function, pc)) {
        // Before an entry too: that of a loop leaves it to the jump that leads there.
        if (context.fuel <= 0) {
            next = service(pc);
            if (next != pc) return next;
            continue;
        }
        if (const FnEntry* entry = find(pc); entry && entry->function == function) {
            again = entry->index;
            return pc;
        }
        ++counters.resumed;
        next = step(pc, true);
        if (left_ != Leave::None || returned_) return next;
        const bool call = last_.op == IrOp::BL || last_.op == IrOp::BLX_imm || last_.op == IrOp::BLX_reg || last_.op == IrOp::BL_suffix;
        const uint32_t after = pc + (pc & 1u ? 2u : 4u);
        if (call && next != after) {
            next = enter(next);
            if (next != after) return next;
        }
        pc = next;
    }
    return pc;
}

uint32_t Runner::enter(uint32_t pc) {
    pc = aligned(pc);
    // A place is for the loop.
    const auto look = [&] { return places_.empty() || !places_.contains(pc) ? find(pc) : nullptr; };
    const FnEntry* entry = look();
    // A body looks at the fuel at its start and at its safepoints. Entered in the
    // middle it pays for a path and does not look: loop() has done that, but a
    // jump of another body comes straight here.
    while (entry && entry->kind != FN_ENTRY_START && context.fuel <= 0) {
        const uint32_t next = service(pc);
        if (left_ != Leave::None || next != pc) return next;
        entry = look();
    }
    if (entry) {
        if (context.depth <= 0) return drop(pc, Leave::Deep);
        --context.depth;
        const uint32_t next = body(*entry);
        ++context.depth;
        return next;
    }
    const uint32_t back = aligned(cpu_.R[14]);
    if (pc == back) return pc;
    const uint32_t next = nested(pc, {back, cpu_.R[13], mode()});
    return left_ == Leave::None ? settle(next) : next;
}

uint32_t Runner::trap(FunctionHost::Trap kind, uint32_t pc, uint32_t next) {
    complete(pc);
    context.site = uint64_t(pc) << 32;
    const Stop stop{next, cpu_.R[13], mode()};      // before the entry
    const uint32_t raw = guarded([&] { return host_.trap(kind, pc, next); }, next);
    take_flags();
    uint32_t to = from_host(raw);
    if (to != next) {
        to = nested(to, stop);
        if (left_ != Leave::None) return FN_LEAVE;
    }
    return settle(to);
}

uint32_t Runner::set_status(uint32_t value, uint32_t mask, uint32_t next) {
    const uint32_t old = cpu_.cpsr;
    // The common case is the interrupt mask. The interpreter knows the rest:
    // other modes with their own registers, and what User mode may not do.
    if (mask != 1u || mode() == 0x10u || ((value ^ old) & 31u) || (value & CPSR_T_BIT)) return step(next - 4u, false);
    cpu_.cpsr = (old & ~0xc0u) | (value & 0xc0u);
    if (old & ~value & (CPSR_I_BIT | CPSR_F_BIT)) context.attention = 1;
    return settle(next);
}

uint32_t Runner::coprocessor(uint32_t what, uint32_t next) {
    const uint32_t cp = what >> 20 & 15u, op1 = what >> 16 & 15u, crn = what >> 12 & 15u, crm = what >> 8 & 15u,
                   op2 = what >> 4 & 15u, rd = what & 15u;
    complete(next - 4u);
    context.site = uint64_t(next - 4u) << 32;
    guarded([&] {
        if (what >> 28 == FN_MRC) cpu_.R[rd] = host_.coproc_read(cp, op1, crn, crm, op2);
        else host_.coproc_write(cp, op1, crn, crm, op2, cpu_.R[rd]);
        return 0u;
    }, 0);
    return settle(next);
}

uint32_t Runner::lost(uint32_t function, uint32_t entry) {
    if (!failure_) failure_ = std::make_exception_ptr(std::runtime_error(
        "function " + std::to_string(function) + " has no entry " + std::to_string(entry)));
    leave();
    return drop(start_of(function), Leave::Asked);
}

}  // namespace arm_function

using arm_function::FunctionHost;
using arm_function::Runner;
#define FN_RUNNER (*static_cast<Runner*>(cx->runner))

extern "C" {

uint64_t FN_ABI fn_load_slow(FnContext* cx, uint32_t address, uint32_t type, uint64_t site) {
    return FN_RUNNER.load(address, type, site);
}
uint32_t FN_ABI fn_store_slow(FnContext* cx, uint32_t address, uint32_t type, uint32_t value, uint64_t site) {
    return FN_RUNNER.store(address, type, value, site);
}
uint32_t FN_ABI fn_load_many(uint32_t*, FnContext* cx, uint32_t address, uint32_t list, uint64_t site) {
    return FN_RUNNER.load_many(address, list, site);
}
uint32_t FN_ABI fn_store_many(uint32_t*, FnContext* cx, uint32_t address, uint32_t list, uint64_t site) {
    return FN_RUNNER.store_many(address, list, site);
}
uint32_t FN_ABI fn_poll(uint32_t*, FnContext* cx, const FnPage*, uint32_t pc, uint32_t cost) { return FN_RUNNER.poll(pc, cost); }
uint32_t FN_ABI fn_attend(uint32_t*, FnContext* cx, const FnPage*, uint64_t site, uint32_t function) {
    return FN_RUNNER.attend(site, function);
}
uint32_t FN_ABI fn_enter(uint32_t*, FnContext* cx, const FnPage*, uint32_t function) {
    return FN_RUNNER.enter(FN_RUNNER.start_of(function));
}
uint32_t FN_ABI fn_call(uint32_t*, FnContext* cx, const FnPage*, uint32_t target) {
    ++FN_RUNNER.counters.calls;
    return FN_RUNNER.enter(target);
}
uint32_t FN_ABI fn_jump(uint32_t*, FnContext* cx, const FnPage*, uint32_t target) {
    ++FN_RUNNER.counters.jumps;
    return FN_RUNNER.enter(target);
}
uint32_t FN_ABI fn_step(uint32_t*, FnContext* cx, const FnPage*, uint32_t pc) { return FN_RUNNER.step(pc, false); }
uint32_t FN_ABI fn_swi(uint32_t*, FnContext* cx, const FnPage*, uint32_t pc, uint32_t next) {
    return FN_RUNNER.trap(FunctionHost::Trap::Swi, pc, next);
}
uint32_t FN_ABI fn_set_status(uint32_t*, FnContext* cx, const FnPage*, uint32_t value, uint32_t mask, uint32_t next) {
    return FN_RUNNER.set_status(value, mask, next);
}
uint32_t FN_ABI fn_coprocessor(uint32_t*, FnContext* cx, const FnPage*, uint32_t what, uint32_t next) {
    return FN_RUNNER.coprocessor(what, next);
}
uint32_t FN_ABI fn_deep(uint32_t*, FnContext* cx, const FnPage*, uint32_t target) { return FN_RUNNER.deep(target); }
uint32_t FN_ABI fn_lost(FnContext* cx, uint32_t function, uint32_t entry) { return FN_RUNNER.lost(function, entry); }

}  // extern "C"
