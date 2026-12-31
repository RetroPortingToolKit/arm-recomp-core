// SPDX-License-Identifier: MIT
#include "discovery.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace arm_function {

const char* evidence_text(Evidence e) {
    static const char* const text[] = {"proven", "formed_prologue", "stored_prologue", "shared_address",
                                       "formed", "stored", "gap_prologue", "gap"};
    return text[unsigned(e)];
}

namespace {

constexpr uint8_t kUnranked = 0xff;
constexpr uint32_t kMostEntries = 1024;     // of a jump table without a known bound

// A function as the walk leaves it.
struct Body {
    Entry start = 0;
    uint8_t rank = kUnranked;
    std::map<uint32_t, Step> steps;
    std::set<uint32_t> entries;
    std::set<Range> literals, tables;
    std::set<Entry> calls, leads;
    std::set<Entry> outside;                // calls and jumps out of this program
    std::set<uint32_t> formed;
    std::set<uint32_t> cuts, unresolved, faults;
    std::map<uint32_t, Site> sites;
    std::set<Entry> slides;                 // functions a plain instruction runs into
    bool odd = false, returns = false, exits = false;
};

struct Code {                               // one program at work
    const Program* program = nullptr;
    Bytes bytes;
    std::map<Entry, Body> bodies;
    std::set<Entry> starts;
    std::unordered_set<Entry> silent;       // functions that never return
    std::vector<Entry> owner;               // per halfword: start of the function with this code (bit 31..0), 0 none
    std::vector<uint8_t> first;             // per halfword: an instruction starts here
    std::vector<uint16_t> data;             // per halfword: times used as a literal or table
    std::map<Entry, uint8_t> tried;         // guesses followed, with the best evidence so far
    std::set<Entry> refused, withdrawn;
    std::set<uint32_t> conflicts;
    size_t slot(uint32_t at) const { return (at - bytes.base) >> 1; }
    bool elsewhere(uint32_t at) const {
        for (const Range& r : program->elsewhere) if (at >= r.first && at < r.second) return true;
        return false;
    }
};

struct Guess { size_t program; Entry entry; uint8_t rank; };

class Search {
public:
    Search(Arch arch, const std::vector<Program>& programs) : arch_(arch) {
        for (const Program& p : programs) {
            Code c;
            c.program = &p;
            c.bytes = {p.base, p.bytes.data(), uint32_t(p.bytes.size())};
            const size_t halves = (p.bytes.size() + 1) / 2;
            c.owner.resize(halves); c.first.resize(halves); c.data.resize(halves);
            code_.push_back(std::move(c));
        }
    }

    void run() {
        for (size_t p = 0; p < code_.size(); ++p)
            for (Entry e : code_[p].program->roots) roots_.push_back({p, e, 0});
        rebuild();
        for (bool more = true; more;) {
            more = false;
            for (unsigned rank = 1; rank <= unsigned(Evidence::Gap) && !more; ++rank)
                more = round(uint8_t(rank));
        }
    }

    std::vector<ProgramMap> result() const;

private:
    Arch arch_;
    std::vector<Code> code_;
    std::vector<Guess> roots_;              // given entries and accepted guesses, in order

    // The trial in progress: what it changed, to undo it.
    struct Change { size_t program; Entry start; std::optional<Body> before; bool was_start; };
    struct Trial {
        uint8_t rank = 0;
        std::vector<Change> changes;
        std::vector<std::pair<size_t, Entry>> silenced;
        std::set<std::pair<size_t, Entry>> opponents;   // weaker functions it contradicts
        bool failed = false;
    };
    Trial* trial_ = nullptr;

    // ---- walking one function ------------------------------------------------

    static State anywhere() {
        State s;
        s.written = 0x7fff;
        s.flags_known = true;
        s.sp_known = false;
        return s;
    }

    // Straight on from here there is sound code up to an end or to known code.
    bool runs_well(const Code& c, uint32_t pc, bool thumb, const std::map<uint32_t, Step>& known) const {
        State s = anywhere(), taken;
        for (int n = 0; n < 64; ++n) {
            if (n && known.count(pc)) return true;
            const Step step = apply(c.bytes, arch_, pc, thumb, s, taken);
            if (step.kind == Kind::Invalid || step.odd) return false;
            if (leaves(step) && !step.conditional) return true;
            pc += step.size;
        }
        return false;
    }

    static bool leaves(const Step& s) {
        return !s.never && (s.kind == Kind::Branch || s.kind == Kind::Jump || s.kind == Kind::Return || s.kind == Kind::Exception);
    }

    Body walk(size_t index, Entry start) {
        std::set<uint32_t> cuts;
        for (;;) {
            Body body = attempt(index, start, cuts);
            // Code that runs into nonsense after a call says that the call does not
            // come back. Cut it there and walk again.
            const size_t before = cuts.size();
            std::set<uint32_t> faults;
            for (uint32_t at : body.faults) {
                const auto call = call_before(body, at);
                if (call) cuts.insert(*call); else faults.insert(at);
            }
            if (cuts.size() == before) { body.cuts = std::move(cuts); body.faults = std::move(faults); return body; }
        }
    }

    static std::optional<uint32_t> call_before(const Body& body, uint32_t at) {
        for (int n = 0; n < 256; ++n) {
            auto it = body.steps.lower_bound(at);
            if (it == body.steps.begin()) return {};
            --it;
            if (it->first + it->second.size != at) return {};
            const Kind k = it->second.kind;
            if (k == Kind::Call || k == Kind::CallAny || k == Kind::Trap) return it->first;
            if (leaves(it->second) && !it->second.conditional) return {};
            at = it->first;
        }
        return {};
    }

    Body attempt(size_t index, Entry start, const std::set<uint32_t>& cuts) {
        const Code& c = code_[index];
        const bool thumb = start & 1;
        const uint32_t first = start & ~1u;
        Body body;
        body.start = start;
        std::map<uint32_t, State> in;
        std::set<uint32_t> work;
        std::map<uint32_t, uint32_t> sizes;     // table → entries used
        std::map<uint32_t, std::set<uint32_t>> ways;    // from an instruction to the next ones

        const auto flow = [&](uint32_t pc, const State& s, uint32_t from, bool runs) {
            if (!c.bytes.in(pc, thumb ? 2 : 4) || pc & (thumb ? 1 : 3)) { body.faults.insert(from); return; }
            if (pc != first && (c.starts.count(pc | thumb) || c.starts.count(pc | !thumb))) {
                if (c.starts.count(pc | thumb)) {
                    body.leads.insert(pc | thumb);
                    if (runs) body.slides.insert(pc | thumb);
                } else body.faults.insert(pc);
                return;
            }
            ways[from].insert(pc);
            const auto [it, fresh] = in.try_emplace(pc, s);
            if (fresh || it->second.join(s)) work.insert(pc);
        };
        const auto jump = [&](Entry to, const State& s, uint32_t from) {
            // Another instruction set, another program, or code before the entry is
            // another function. The rest belongs here until something else claims it.
            const uint32_t at = to & ~1u;
            if (!c.bytes.in(at, 2)) { body.outside.insert(to); return; }
            if (bool(to & 1) != thumb || at < first) {
                if (!(to & 1) && at & 3) body.faults.insert(from); else body.leads.insert(to);
                return;
            }
            flow(at, s, from, false);
        };

        flow(first, State::entry(), first, false);
        for (;;) {
            while (!work.empty()) {
                const uint32_t pc = *work.begin();
                work.erase(work.begin());
                State s = in.at(pc), taken;
                Step step = apply(c.bytes, arch_, pc, thumb, s, taken);
                if (step.kind == Kind::Invalid) { body.faults.insert(pc); body.steps.erase(pc); continue; }
                const uint32_t next = pc + step.size;
                bool on = !leaves(step) || step.conditional;
                Site site{pc, step.kind, step.back, {}};
                // What a jump could do when more was known about it still holds.
                if (const auto old = body.sites.find(pc); old != body.sites.end() && old->second.kind == step.kind)
                    site.targets = std::move(old->second.targets);
                else ways[pc].clear();
                sizes.erase(pc);
                if (!step.never) switch (step.kind) {
                    case Kind::Branch: jump(step.target, taken, pc); break;
                    case Kind::Jump: case Kind::CallAny: {
                        const bool call = step.kind == Kind::CallAny;
                        for (Entry to : targets(c, step, thumb, body, sizes, pc)) {
                            if (std::find(site.targets.begin(), site.targets.end(), to) == site.targets.end())
                                site.targets.push_back(to);
                            if (!call) jump(to, taken, pc);
                            else if (c.bytes.in(to & ~1u, 2)) body.calls.insert(to);
                            else body.outside.insert(to);
                        }
                        break;
                    }
                    case Kind::Call:
                        if (c.bytes.in(step.target & ~1u, 2)) {
                            if (!(step.target & 1) && step.target & 3) body.faults.insert(pc);
                            body.calls.insert(step.target);
                        } else body.outside.insert(step.target);
                        break;
                    default: break;
                }
                if (step.kind == Kind::Call || step.kind == Kind::CallAny || step.kind == Kind::Trap) {
                    const bool back = !cuts.count(pc) &&
                                      !(step.kind == Kind::Call && c.silent.count(step.target));
                    if (back && step.back != (next | uint32_t(thumb))) {
                        jump(step.back, s, pc);     // comes back somewhere else
                        on = step.conditional;
                    } else on = back || step.conditional;
                }
                if (on) flow(next, s, pc, step.kind != Kind::Call && step.kind != Kind::CallAny);
                // A branch that is a call by what the link register holds is one
                // that the instruction alone does not show.
                if (step.kind == Kind::Jump || step.kind == Kind::Return || step.kind == Kind::Exception ||
                    step.kind == Kind::CallAny || (step.kind == Kind::Call && step.insn.op == armv4t::IrOp::B))
                    body.sites[pc] = std::move(site);
                else body.sites.erase(pc);
                body.steps[pc] = std::move(step);
            }
            if (!resume(c, body, thumb, in, work)) break;
        }
        // An instruction can turn out to be something else than it was when it led
        // here. What nothing leads to any more is not part of the function.
        std::set<uint32_t> reached;
        std::vector<uint32_t> open(body.entries.begin(), body.entries.end());
        open.push_back(first);
        while (!open.empty()) {
            const uint32_t pc = open.back();
            open.pop_back();
            if (body.steps.count(pc) && reached.insert(pc).second) open.insert(open.end(), ways[pc].begin(), ways[pc].end());
        }
        std::erase_if(body.steps, [&](const auto& step) { return !reached.count(step.first); });
        std::erase_if(body.sites, [&](const auto& site) { return !reached.count(site.first); });

        for (const auto& [pc, step] : body.steps) {
            if (step.never) continue;
            if (step.odd) body.odd = true;
            if (step.literal) body.literals.insert({step.literal, step.literal + step.literal_size});
            if (step.has_formed) body.formed.insert(step.formed);
            for (uint32_t v : step.stored) body.formed.insert(v);
            if (step.kind == Kind::Return || step.kind == Kind::Exception) body.returns = true;
            if (step.kind == Kind::Jump && step.where.kind != Value::Const && !sizes.count(pc)) body.unresolved.insert(pc);
        }
        for (const auto& range : body.literals)
            for (uint32_t at = range.first; at < range.second; at += 2)
                if (body.steps.count(at)) body.faults.insert(at);
        for (const auto& range : body.tables)
            for (uint32_t at = range.first; at < range.second; at += 2)
                if (body.steps.count(at)) body.faults.insert(at);
        return body;
    }

    // Where a computed jump goes.
    std::vector<Entry> targets(const Code& c, const Step& step, bool thumb, Body& body,
                               std::map<uint32_t, uint32_t>& sizes, uint32_t pc) const {
        const Value& v = step.where;
        const auto entry = [&](uint32_t to) { return step.exchanges ? to : (to & ~1u) | uint32_t(thumb); };
        std::vector<Entry> out;
        if (v.kind == Value::Const) { out.push_back(entry(v.base)); return out; }
        if (v.kind == Value::Index && step.kind == Kind::Jump) {
            // Into a row of branches. Without a bound, take the row as it is.
            if (v.step & (thumb ? 1 : 3)) return out;
            if (!v.count && v.step > 4) {
                // Into an unrolled loop: equal rows of code, and where they end.
                const auto same = [&](uint32_t at) {
                    if (!c.bytes.in(at, v.step)) return false;
                    for (uint32_t k = 0; k < v.step; ++k) if (c.bytes.u8(at + k) != c.bytes.u8(v.base + k)) return false;
                    return true;
                };
                if (v.base <= pc || !same(v.base) || !same(v.base + v.step)) return out;
                uint32_t at = v.base;
                for (; same(at); at += v.step) out.push_back(at | uint32_t(thumb));
                out.push_back(at | uint32_t(thumb));
                sizes[pc] = uint32_t(out.size());
                return out;
            }
            for (uint32_t k = 0; k < (v.count ? v.count : kMostEntries); ++k) {
                const uint32_t at = v.base + v.step * k;
                if (!c.bytes.in(at, thumb ? 2 : 4)) break;
                if (at <= pc) continue;
                if (!v.count) {
                    State s = anywhere(), taken;
                    const Step row = apply(c.bytes, arch_, at, thumb, s, taken);
                    if (row.kind != Kind::Branch || row.conditional) break;
                }
                out.push_back(at | uint32_t(thumb));
            }
            if (!out.empty()) sizes[pc] = uint32_t(out.size());
            return out;
        }
        if (v.kind != Value::Element || !v.step || (v.width != 1 && v.width != 2 && v.width != 4)) return out;
        const bool call = step.kind == Kind::CallAny;
        if (call && (!v.count || v.width != 4)) return out;     // the words are found as pointers
        uint32_t end = 0xffffffff;      // a table ends where its first target begins
        const uint32_t near = v.width == 4 && !v.sum ? 0xffffffff : 0x20000;
        for (uint32_t k = 0; k < (v.count ? v.count : kMostEntries); ++k) {
            const uint32_t at = v.base + v.step * k;
            if (!c.bytes.in(at, v.width) || at >= end) break;
            uint32_t x = v.width == 4 ? c.bytes.u32(at) : v.width == 2 ? c.bytes.u16(at) : c.bytes.u8(at);
            if (v.is_signed) x = v.width == 2 ? uint32_t(int16_t(x)) : v.width == 1 ? uint32_t(int8_t(x)) : x;
            const Entry to = entry(v.sum + (x << v.shift));
            const uint32_t place = to & ~1u;
            const bool sound = c.bytes.in(place, 2) && (to & 1 || !(place & 3)) &&
                               (place > pc ? place - pc : pc - place) < near;
            if (!sound) { if (v.count) { if (call) continue; body.faults.insert(pc); } break; }
            if (place > at) end = std::min(end, place);
            out.push_back(to);
            body.tables.insert({at, at + v.width});
        }
        if (!out.empty()) sizes[pc] = uint32_t(out.size());
        return out;
    }

    // A function that stores an address inside itself can be entered there later:
    // that is how a context is saved and resumed. The return from an exception
    // subtracts four, so the resume point may be the instruction before.
    bool resume(const Code& c, Body& body, bool thumb, std::map<uint32_t, State>& in, std::set<uint32_t>& work) const {
        if (body.steps.empty()) return false;
        const uint32_t low = body.steps.begin()->first;
        const uint32_t high = body.steps.rbegin()->first + body.steps.rbegin()->second.size;
        const uint32_t size = thumb ? 2 : 4;
        std::set<uint32_t> own, places;
        for (const auto& [pc, step] : body.steps) if (step.from_pc) own.insert(step.formed & ~1u);
        for (const auto& [pc, step] : body.steps)
            for (uint32_t v : step.stored) {
                const uint32_t at = v & ~1u;
                if (at <= low || at > high + 64 || at & (size - 1)) continue;
                // A literal that points past the known code is a pointer to
                // another function as a rule. An address made from the program
                // counter is meant for this one.
                for (uint32_t place : {at, at - 4})
                    if (place > low && (own.count(at) || (body.steps.count(at) && body.steps.count(place)))) places.insert(place);
            }
        bool more = false;
        for (uint32_t at : places) {
            if (body.entries.count(at) || c.starts.count(at | thumb) || !c.bytes.in(at, size)) continue;
            bool data = false;
            for (const auto& [pc, step] : body.steps) data |= step.literal && at >= step.literal && at < step.literal + step.literal_size;
            if (data || !(body.steps.count(at) || runs_well(c, at, thumb, body.steps))) continue;
            body.entries.insert(at);
            const State s = anywhere();
            const auto [it, fresh] = in.try_emplace(at, s);
            if (fresh || it->second.join(s)) { work.insert(at); more = true; }
        }
        return more;
    }

    // ---- the set of functions ------------------------------------------------

    void claim(Code& c, const Body& body, int sign) {
        for (const auto& [pc, step] : body.steps) {
            const size_t s = c.slot(pc);
            for (size_t k = s; k < s + step.size / 2u; ++k) {
                if (sign > 0) { if (!c.owner[k]) { c.owner[k] = body.start; c.first[k] = k == s; } }
                else if (c.owner[k] == body.start) { c.owner[k] = 0; c.first[k] = 0; }
            }
        }
        for (const auto* set : {&body.literals, &body.tables})
            for (const Range& r : *set)
                for (uint32_t at = r.first; at < r.second; at += 2) c.data[c.slot(at)] = uint16_t(c.data[c.slot(at)] + sign);
    }

    void remember(size_t p, Entry start) {
        if (!trial_) return;
        for (const Change& change : trial_->changes) if (change.program == p && change.start == start) return;
        const auto it = code_[p].bodies.find(start);
        trial_->changes.push_back({p, start, it == code_[p].bodies.end() ? std::nullopt : std::optional<Body>(it->second),
                                   code_[p].starts.count(start) != 0});
    }

    void drop(size_t p, Entry start) {
        Code& c = code_[p];
        const auto it = c.bodies.find(start);
        if (it == c.bodies.end()) return;
        claim(c, it->second, -1);
        c.bodies.erase(it);
    }

    void undo() {
        for (const auto& [p, start] : trial_->silenced) code_[p].silent.erase(start);
        for (const Change& change : trial_->changes) {
            drop(change.program, change.start);
            if (!change.was_start) code_[change.program].starts.erase(change.start);
        }
        for (Change& change : trial_->changes)
            if (change.before) {
                claim(code_[change.program], *change.before, 1);
                code_[change.program].bodies[change.start] = std::move(*change.before);
            }
    }

    // The programs that a target outside its own program can mean.
    std::vector<size_t> others(size_t own, Entry to) const {
        std::vector<size_t> out;
        for (size_t p = 0; p < code_.size(); ++p)
            if (p != own && code_[p].bytes.in(to & ~1u, 2) && !code_[p].elsewhere(to & ~1u)) out.push_back(p);
        return out;
    }

    using Queue = std::set<std::pair<size_t, Entry>>;

    // Make this a function start. Whoever holds the code now walks again.
    void open(size_t p, Entry start, Queue& queue) {
        Code& c = code_[p];
        if (c.starts.count(start)) return;
        if (!(start & 1) && start & 2) { fail(p, start); return; }
        if (c.starts.count(start ^ 1)) { disagree(p, start, start ^ 1); return; }
        remember(p, start);
        const Entry holder = c.owner[c.slot(start & ~1u)];
        c.starts.insert(start);
        queue.insert({p, start});
        if (holder && holder != start) queue.insert({p, holder});
    }

    void fail(size_t p, uint32_t at) {
        if (trial_) trial_->failed = true;
        else code_[p].conflicts.insert(at & ~1u);
    }

    void disagree(size_t p, uint32_t at, Entry with) {
        const auto it = code_[p].bodies.find(with);
        if (trial_ && it != code_[p].bodies.end() && it->second.rank > trial_->rank && it->second.rank != kUnranked)
            trial_->opponents.insert({p, with});
        else fail(p, at);
    }

    void grow(Queue queue) {
        for (;;) {
            while (!queue.empty() && !(trial_ && (trial_->failed || !trial_->opponents.empty()))) {
                const auto [p, start] = *queue.begin();
                queue.erase(queue.begin());
                place(p, start, queue);
            }
            if (trial_ && (trial_->failed || !trial_->opponents.empty())) return;
            if (!settle(queue)) return;
        }
    }

    void place(size_t p, Entry start, Queue& queue) {
        Code& c = code_[p];
        remember(p, start);
        const auto old = c.bodies.find(start);
        const uint8_t rank = old == c.bodies.end() ? kUnranked : old->second.rank;
        drop(p, start);
        Body body = walk(p, start);
        body.rank = rank;

        // Code that another function already holds: the same instructions become a
        // function of their own; anything else is a contradiction.
        std::set<Entry> shared;
        for (const auto& [pc, step] : body.steps) {
            const size_t s = c.slot(pc);
            const Entry holder = c.owner[s];
            if (!holder) {
                if (step.size == 4 && c.owner[s + 1]) disagree(p, pc, c.owner[s + 1]);
            } else if (holder != start) {
                if (!c.first[s] || (holder & 1) != (start & 1)) { disagree(p, pc, holder); continue; }
                // Only where this function comes in from its own code.
                const auto before = body.steps.lower_bound(pc);
                bool inside = false;
                if (before != body.steps.begin()) {
                    const auto last = std::prev(before);
                    inside = last->first + last->second.size == pc && c.owner[c.slot(last->first)] == holder &&
                             (!leaves(last->second) || last->second.conditional);
                }
                if (!inside) shared.insert(pc | (start & 1));
            }
            if (c.data[s] || (step.size == 4 && c.data[s + 1])) blame(p, pc, body);
        }
        for (const auto* set : {&body.literals, &body.tables})
            for (const Range& r : *set)
                for (uint32_t at = r.first; at < r.second; at += 2)
                    if (const Entry holder = c.owner[c.slot(at)]; holder && holder != start) disagree(p, at, holder);
        if (trial_ && !body.faults.empty()) trial_->failed = true;
        claim(c, body, 1);
        const Body& now = c.bodies[start] = std::move(body);

        for (Entry to : shared) { open(p, to, queue); queue.insert({p, start}); }
        for (Entry to : now.calls) open(p, to, queue);
        for (Entry to : now.leads) open(p, to, queue);
        for (Entry to : now.outside) {
            const auto in = others(p, to);
            if (in.size() == 1) open(in[0], to, queue);
            else if (in.empty() && trial_) trial_->failed = true;
        }
    }

    // Code where another function has a literal or table.
    void blame(size_t p, uint32_t at, const Body& body) {
        Code& c = code_[p];
        for (const auto& [start, other] : c.bodies) {
            if (start == body.start) continue;
            for (const auto* set : {&other.literals, &other.tables}) {
                auto it = set->upper_bound({at, 0xffffffff});
                if (it != set->begin() && std::prev(it)->second > at) { disagree(p, at, start); return; }
            }
        }
    }

    // Functions with no way out do not return, and then neither does the code
    // after a call to them. True when that changed something.
    bool settle(Queue& queue) {
        for (size_t p = 0; p < code_.size(); ++p) {
            Code& c = code_[p];
            std::vector<Entry> quiet;
            for (const auto& [start, body] : c.bodies)
                if (!body.returns && body.leads.empty() && body.outside.empty() && body.unresolved.empty() &&
                    body.faults.empty() && body.entries.empty() && !c.silent.count(start) && loops(body))
                    quiet.push_back(start);
            for (Entry start : quiet) {
                c.silent.insert(start);
                if (trial_) trial_->silenced.push_back({p, start});
                for (const auto& [caller, body] : c.bodies)
                    if (body.calls.count(start)) queue.insert({p, caller});
            }
        }
        return !queue.empty();
    }

    static bool loops(const Body& body) {
        for (const auto& [pc, step] : body.steps)
            if (step.kind == Kind::CallAny || step.kind == Kind::Trap) return false;
        return true;
    }

    // Pass evidence on: what a function reaches is as sure as the function.
    void relax(size_t p, Entry start, uint8_t rank) {
        std::vector<std::pair<size_t, Entry>> work{{p, start}};
        while (!work.empty()) {
            const auto [q, e] = work.back();
            work.pop_back();
            const auto it = code_[q].bodies.find(e);
            if (it == code_[q].bodies.end() || it->second.rank <= rank) continue;
            it->second.rank = rank;
            for (Entry to : it->second.calls) work.push_back({q, to});
            for (Entry to : it->second.leads) work.push_back({q, to});
            for (Entry to : it->second.outside)
                if (const auto in = others(q, to); in.size() == 1) work.push_back({in[0], to});
        }
    }

    void rank_all() {
        for (Code& c : code_) for (auto& [start, body] : c.bodies) body.rank = kUnranked;
        for (unsigned rank = 0; rank <= unsigned(Evidence::Gap); ++rank)
            for (const Guess& root : roots_) if (root.rank == rank) relax(root.program, root.entry, root.rank);
    }

    void rebuild() {
        for (Code& c : code_) {
            c.bodies.clear(); c.starts.clear(); c.silent.clear(); c.conflicts.clear();
            std::fill(c.owner.begin(), c.owner.end(), 0);
            std::fill(c.first.begin(), c.first.end(), 0);
            std::fill(c.data.begin(), c.data.end(), 0);
        }
        Queue queue;
        for (const Guess& root : roots_) open(root.program, root.entry, queue);
        grow(std::move(queue));
        rank_all();
    }

    // ---- guesses ---------------------------------------------------------------

    bool prologue(const Code& c, Entry e) const {
        const uint32_t at = e & ~1u;
        if (e & 1) {
            if (!c.bytes.in(at, 4)) return false;
            const uint32_t a = c.bytes.u16(at);
            return (a & 0xff00) == 0xb500 || ((a & 0xff80) == 0xb080 && (c.bytes.u16(at + 2) & 0xff00) == 0xb500) ||
                   (a == 0xb40f && (c.bytes.u16(at + 2) & 0xff00) == 0xb500);
        }
        if (!c.bytes.in(at, 8) || at & 3) return false;
        const auto saves = [&](uint32_t w) { return (w & 0xffff4000) == 0xe92d4000 || w == 0xe52de004; };
        const uint32_t a = c.bytes.u32(at);
        return saves(a) || ((a == 0xe92d000f || (a & 0xfffff000) == 0xe24dd000) && saves(c.bytes.u32(at + 4)));
    }

    // Does this address start something new, as far as is known?
    bool open_to(const Code& c, Entry e, uint8_t rank) const {
        const uint32_t at = e & ~1u;
        if (!c.bytes.in(at, e & 1 ? 2 : 4) || (!(e & 1) && at & 3) || c.elsewhere(at)) return false;
        if (c.starts.count(e) || c.starts.count(e ^ 1) || c.withdrawn.count(e)) return false;
        const auto it = c.tried.find(e);
        if (it != c.tried.end() && it->second <= rank) return false;
        if (c.data[c.slot(at)]) return false;
        // Inside known code only when it looks like a start: a function that was
        // run into after a call that does not return.
        const Entry holder = c.owner[c.slot(at)];
        return !holder || (c.first[c.slot(at)] && (holder & 1) == (e & 1) && prologue(c, e));
    }

    void consider(std::vector<Guess>& out, size_t from, uint32_t value, bool formed, uint8_t rank) const {
        const auto add = [&](size_t p, bool shared) {
            const bool start = prologue(code_[p], value);
            const uint8_t r = uint8_t(shared && start ? Evidence::SharedAddress
                              : formed ? (start ? Evidence::FormedPrologue : Evidence::Formed)
                                       : (start ? Evidence::StoredPrologue : Evidence::Stored));
            if (r == rank && open_to(code_[p], value, rank)) out.push_back({p, value, rank});
        };
        if (code_[from].bytes.in(value & ~1u, 2) && !code_[from].elsewhere(value & ~1u)) { add(from, false); return; }
        const auto in = others(from, value);
        for (size_t p : in) add(p, in.size() > 1);
    }

    std::vector<Guess> guesses(uint8_t rank) const {
        std::vector<Guess> out;
        const Evidence e = Evidence(rank);
        for (size_t p = 0; p < code_.size(); ++p) {
            const Code& c = code_[p];
            if (e == Evidence::GapPrologue || e == Evidence::Gap) { gaps(out, p, e); continue; }
            if (e == Evidence::StoredPrologue || e == Evidence::Stored || e == Evidence::SharedAddress)
                for (uint32_t at = (c.bytes.base + 3) & ~3u; c.bytes.in(at, 4); at += 4)
                    if (!c.owner[c.slot(at)] && !c.elsewhere(at)) consider(out, p, c.bytes.u32(at), false, rank);
            if (e != Evidence::StoredPrologue && e != Evidence::Stored)
                for (const auto& [start, body] : c.bodies)
                    for (uint32_t v : body.formed) consider(out, p, v, true, rank);
            if (e == Evidence::SharedAddress)
                for (const auto& [start, body] : c.bodies)
                    for (Entry to : body.outside) {
                        const auto in = others(p, to);
                        if (in.size() > 1) for (size_t q : in) if (open_to(code_[q], to, rank)) out.push_back({q, to, rank});
                    }
        }
        std::sort(out.begin(), out.end(), [](const Guess& a, const Guess& b) {
            return std::pair(a.program, a.entry) < std::pair(b.program, b.entry); });
        out.erase(std::unique(out.begin(), out.end(), [](const Guess& a, const Guess& b) {
            return a.program == b.program && a.entry == b.entry; }), out.end());
        return out;
    }

    // Bytes between known functions that nothing has explained.
    void gaps(std::vector<Guess>& out, size_t p, Evidence e) const {
        const Code& c = code_[p];
        uint32_t low = 0xffffffff, high = 0;
        for (const auto& [start, body] : c.bodies) {
            if (body.rank >= uint8_t(Evidence::GapPrologue) || body.steps.empty()) continue;
            low = std::min(low, start & ~1u);
            high = std::max(high, body.steps.rbegin()->first);
        }
        for (uint32_t at = low; at < high; at += 2) {
            const size_t s = c.slot(at);
            if (c.owner[s] || c.data[s]) continue;
            for (Entry entry : {at, at | 1u}) {
                if (!open_to(c, entry, uint8_t(e))) continue;
                if (e == Evidence::GapPrologue ? prologue(c, entry) : after_an_end(c, entry))
                    out.push_back({p, entry, uint8_t(e)});
            }
        }
    }

    // Nothing runs into this address from above.
    bool after_an_end(const Code& c, Entry e) const {
        const uint32_t at = e & ~1u, size = e & 1 ? 2 : 4;
        if ((e & 1 ? c.bytes.u16(at) : c.bytes.u32(at)) == 0) return false;
        if (!c.bytes.in(at - size, size)) return true;
        const size_t s = c.slot(at - 2);
        if (c.owner[s] || c.data[s]) return true;
        // Almost any halfword is a Thumb instruction, so bad code above says nothing.
        if (e & 1) return c.bytes.u16(at - 2) == 0;
        State state = anywhere(), taken;
        const Step step = apply(c.bytes, arch_, at - 4, false, state, taken);
        return step.kind == Kind::Invalid || step.odd || (leaves(step) && !step.conditional);
    }

    bool round(uint8_t rank) {
        bool any = false;
        for (const Guess& g : guesses(rank)) {
            if (!open_to(code_[g.program], g.entry, rank)) continue;
            code_[g.program].tried[g.entry] = rank;
            any |= follow(g);
        }
        return any;
    }

    bool follow(const Guess& g) {
        Trial trial;
        trial.rank = g.rank;
        trial_ = &trial;
        Queue queue;
        open(g.program, g.entry, queue);
        grow(std::move(queue));
        if (!trial.failed && trial.opponents.empty() && !sound(g)) trial.failed = true;
        const bool fine = !trial.failed && trial.opponents.empty();
        if (!fine) undo();
        trial_ = nullptr;
        if (trial.failed) { code_[g.program].refused.insert(g.entry); return false; }
        code_[g.program].refused.erase(g.entry);
        roots_.push_back(g);
        if (fine) { relax(g.program, g.entry, g.rank); return true; }
        withdraw(trial.opponents, g.rank);
        return true;
    }

    // Beyond being free of contradictions: does it look like what a compiler or
    // a person writes as a function?
    bool sound(const Guess& g) const {
        const Code& c = code_[g.program];
        const auto it = c.bodies.find(g.entry);
        if (it == c.bodies.end() || it->second.steps.empty()) return false;
        const Body& body = it->second;
        if (body.odd || body.steps.begin()->second.insn.is_undefined) return false;
        // Hand-written code may run on into a shared tail, not into a function.
        for (Entry to : body.slides) if (prologue(c, to) || !prologue(c, g.entry)) return false;
        // It must not cut a function in two where that one simply runs on.
        for (const Change& change : trial_->changes) {
            if (!change.before) continue;
            const auto now = code_[change.program].bodies.find(change.start);
            if (now != code_[change.program].bodies.end() && now->second.slides.count(g.entry)) return false;
        }
        if (prologue(c, g.entry)) return true;
        // Without a prologue it is a leaf: it returns or goes on into another
        // function. Only what a pointer names may stay in a loop of its own.
        const bool ends = body.returns || !body.leads.empty() || !body.outside.empty();
        return (ends || g.rank < uint8_t(Evidence::GapPrologue)) && body.unresolved.empty() &&
               !body.steps.begin()->second.conditional;
    }

    // Stronger evidence contradicts these functions: give up the guesses that led
    // to them and build the rest again.
    void withdraw(const std::set<std::pair<size_t, Entry>>& wrong, uint8_t rank) {
        std::vector<Guess> keep;
        for (const Guess& root : roots_) {
            if (root.rank > rank && reaches(root, wrong)) code_[root.program].withdrawn.insert(root.entry);
            else keep.push_back(root);
        }
        roots_ = std::move(keep);
        rebuild();
    }

    bool reaches(const Guess& root, const std::set<std::pair<size_t, Entry>>& wrong) const {
        std::set<std::pair<size_t, Entry>> seen;
        std::vector<std::pair<size_t, Entry>> work{{root.program, root.entry}};
        while (!work.empty()) {
            const auto at = work.back();
            work.pop_back();
            if (!seen.insert(at).second) continue;
            if (wrong.count(at)) return true;
            const auto it = code_[at.first].bodies.find(at.second);
            if (it == code_[at.first].bodies.end()) continue;
            for (Entry to : it->second.calls) work.push_back({at.first, to});
            for (Entry to : it->second.leads) work.push_back({at.first, to});
            for (Entry to : it->second.outside)
                if (const auto in = others(at.first, to); in.size() == 1) work.push_back({in[0], to});
        }
        return false;
    }
};

template <class Set> std::vector<Range> merged(const Set& ranges) {
    std::vector<Range> out;
    for (const Range& r : ranges) {
        if (!out.empty() && out.back().second >= r.first) out.back().second = std::max(out.back().second, r.second);
        else out.push_back(r);
    }
    return out;
}

template <class Set> auto listed(const Set& s) { return std::vector<typename Set::value_type>(s.begin(), s.end()); }

std::vector<ProgramMap> Search::result() const {
    std::vector<ProgramMap> maps;
    for (const Code& c : code_) {
        ProgramMap map;
        map.name = c.program->name;
        map.base = c.bytes.base;
        map.size = c.bytes.size;
        map.tried = unsigned(c.tried.size());
        map.refused = unsigned(c.refused.size());
        map.withdrawn = unsigned(c.withdrawn.size());
        map.conflicts = listed(c.conflicts);
        for (const auto& [start, body] : c.bodies) {
            Function f;
            f.start = start;
            f.evidence = Evidence(body.rank == kUnranked ? 0 : body.rank);
            std::vector<Range> code;
            for (const auto& [pc, step] : body.steps) {
                code.push_back({pc, pc + step.size});
                if (start & 1 && step.size == 4) f.pairs.push_back(pc);
            }
            f.code = merged(code);
            f.entries = listed(body.entries);
            f.literals = merged(body.literals);
            f.tables = merged(body.tables);
            f.calls = listed(body.calls);
            f.leads = listed(body.leads);
            for (Entry to : body.outside) f.calls.push_back(to);
            for (const auto& [pc, site] : body.sites) f.sites.push_back(site);
            f.cuts = listed(body.cuts);
            f.unresolved = listed(body.unresolved);
            f.faults = listed(body.faults);
            f.returns = !c.silent.count(start);
            map.functions.push_back(std::move(f));
        }
        std::sort(map.functions.begin(), map.functions.end(), [](const Function& a, const Function& b) { return a.start < b.start; });
        maps.push_back(std::move(map));
    }
    return maps;
}

}  // namespace

std::vector<ProgramMap> discover(Arch arch, const std::vector<Program>& programs) {
    Search search(arch, programs);
    search.run();
    return search.result();
}

}  // namespace arm_function
