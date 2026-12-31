// SPDX-License-Identifier: MIT
#include "flow.h"

#include <algorithm>
#include <bit>

#include "arm_decode.h"
#include "thumb_decode.h"

namespace arm_function {

using armv4t::Cond;
using armv4t::Instr;
using armv4t::IrOp;
using armv4t::Op2;
using armv4t::ShiftType;

uint16_t passing(Cond cond) {
    static const auto table = [] {
        std::vector<uint16_t> t(16);
        for (unsigned s = 0; s < 16; ++s) {
            const bool n = s & 8, z = s & 4, c = s & 2, v = s & 1;
            const bool pass[16] = {z, !z, c, !c, n, !n, v, !v, c && !z, !c || z,
                                   n == v, n != v, !z && n == v, z || n != v, true, false};
            for (unsigned k = 0; k < 16; ++k)
                if (pass[k]) t[k] |= uint16_t(1u << s);
        }
        return t;
    }();
    return table[unsigned(cond) & 15];
}

State State::entry() {
    State s;
    s.reg[14] = Value::link();
    s.written = 0x600f;     // arguments, stack pointer, link
    return s;
}

namespace {

// The value that covers both. A constant can be one case of an index, and two
// indexes over the same places differ in their bound only.
Value merged(Value a, Value b) {
    if (a == b) return a;
    if (a.kind == Value::Const) std::swap(a, b);
    if (a.kind == Value::Index && b.kind == Value::Const && a.step) {
        const uint32_t k = (b.base - a.base) / a.step;
        return a.base + k * a.step == b.base && (!a.count || k < a.count) ? a : Value{};
    }
    if (a.kind != b.kind || (a.kind != Value::Index && a.kind != Value::Element)) return {};
    if (a.count == 1) std::swap(a, b);
    if (b.count == 1 && a.step) {           // one case is any of the others
        const uint32_t k = (b.base - a.base) / a.step;
        if (a.base + k * a.step == b.base && (!a.count || k < a.count)) b.base = a.base, b.step = a.step;
    }
    const uint32_t count = !a.count || !b.count ? 0 : std::max(a.count, b.count);
    a.count = b.count = count;
    return a == b ? a : Value{};
}

}  // namespace

bool State::join(const State& o) {
    bool changed = false;
    for (unsigned r = 0; r < 15; ++r) {
        if (reg[r].kind == Value::Any) continue;
        const Value both = merged(reg[r], o.reg[r]);
        if (!(both == reg[r])) { reg[r] = both; changed = true; }
    }
    if ((flags | o.flags) != flags) { flags |= o.flags; changed = true; }
    if (flags_known && !o.flags_known) { flags_known = false; changed = true; }
    if ((written | o.written) != written) { written |= o.written; changed = true; }
    if (compared != 0xff && (compared != o.compared || limit != o.limit)) { compared = 0xff; changed = true; }
    if (signed_by != o.signed_by && signed_by != 0xff) { signed_by = 0xff; changed = true; }
    if (sp_known && (!o.sp_known || o.sp != sp)) { sp_known = false; stack.clear(); changed = true; }
    const auto gone = std::remove_if(stack.begin(), stack.end(), [&](const Slot& slot) {
        return std::find(o.stack.begin(), o.stack.end(), slot) == o.stack.end();
    });
    if (gone != stack.end()) { stack.erase(gone, stack.end()); changed = true; }
    return changed;
}

void State::compare_applies() {
    const bool zero = compared != 0xff && limit == 0 && !(flags & ~passing(Cond::GE));
    if (zero || (signed_by != 0xff && !(flags & ~passing(Cond::PL)))) {
        // An index less its first case, not negative: the cases below it are out.
        Value& v = reg[zero ? compared : signed_by];
        if (v.kind == Value::Any || v.kind == Value::Element) { v = {}; v.kind = Value::Index; v.step = 1; }
        else if (v.kind == Value::Index && v.step == 1 && int32_t(v.base) < 0) {
            const uint32_t under = 0u - v.base;
            v.count = v.count > under ? v.count - under : 0;
            v.base = 0;
        }
    }
    if (compared == 0xff) return;
    // After CMP r,#limit: C clear is r below limit, Z is r equal to it. A signed
    // test says the same of an index, which is never negative.
    const uint16_t below = passing(Cond::CC), same = passing(Cond::EQ), less = passing(Cond::LT);
    const bool is_signed = flags & ~(below | same);
    uint32_t count = 0;
    if (!(flags & ~below) || !(flags & ~less)) count = limit;
    else if (!(flags & ~(below | same)) || !(flags & ~(less | same))) count = limit + 1;
    Value& v = reg[compared];
    if (!count || count > 4096) return;
    // A constant outside the bound does not come this way. It is the first value
    // of a loop, and later ones do.
    const bool outside = v.kind == Value::Const && (is_signed ? int32_t(v.base) >= int32_t(count) : v.base >= count);
    if (v.kind == Value::Any || v.kind == Value::Element || outside) { v = {}; v.kind = Value::Index; v.step = 1; v.count = count; }
    else if (v.kind == Value::Index && v.step == 1 && (v.base || !v.count || v.count > count)) { v.base = 0; v.count = count; }
}

namespace {

constexpr uint16_t bit(unsigned r) { return uint16_t(1u << r); }

struct Machine {
    const Bytes& code;
    Arch arch;
    uint32_t pc;
    bool thumb;
    State& s;
    Step& step;

    uint32_t ahead() const { return pc + (thumb ? 4 : 8); }

    Value get(unsigned r) {
        if (r == 15) return Value::constant(ahead());
        step.reads |= bit(r);
        return s.reg[r];
    }

    void set(unsigned r, const Value& v) {
        if (r == 15) return;
        if (s.compared == r) s.compared = 0xff;
        if (s.signed_by == r) s.signed_by = 0xff;
        s.reg[r] = v;
        s.written |= bit(r);
        if (r == 13) { s.sp_known = false; s.stack.clear(); }
        if (v.kind == Value::Const) { step.formed = v.base; step.has_formed = true; }
    }

    static Value shifted(Value v, ShiftType type, unsigned n) {
        if (n == 0 && type == ShiftType::LSL) return v;
        if (v.kind == Value::Const) {
            switch (type) {
                case ShiftType::LSL: return n < 32 ? Value::constant(v.base << n) : Value{};
                case ShiftType::LSR: return n ? Value::constant(v.base >> n) : Value{};
                case ShiftType::ASR: return n ? Value::constant(uint32_t(int32_t(v.base) >> n)) : Value{};
                default: return {};
            }
        }
        if (n == 0 || n > 31) return {};
        if (type == ShiftType::LSL) {
            if (v.kind == Value::Any) { v = {}; v.kind = Value::Index; v.step = 1; }
            if (v.kind == Value::Index) { v.base <<= n; v.step <<= n; return v; }
            if (v.kind == Value::Element && !v.sum && v.shift + n < 32) { v.shift = uint8_t(v.shift + n); return v; }
            return {};
        }
        if (type == ShiftType::LSR || type == ShiftType::ASR) {
            if (v.kind == Value::Index && v.count && !v.base && v.step >> n << n == v.step && v.step >> n) {
                v.step >>= n;
                return v;
            }
            if (v.kind == Value::Element && !v.sum && v.shift == n && n == 32u - 8u * v.width) {
                v.shift = 0;
                v.is_signed = type == ShiftType::ASR;
                return v;
            }
        }
        return {};
    }

    static Value plus(Value a, Value b) {
        if (a.kind != Value::Const) std::swap(a, b);
        if (a.kind != Value::Const) return {};
        switch (b.kind) {
            case Value::Const: case Value::Index: b.base += a.base; return b;
            case Value::Element: b.sum += a.base; return b;
            default: return {};
        }
    }

    Value operand(const Op2& op) {
        if (op.kind == Op2::Kind::Imm) return Value::constant(op.imm_value);
        const Value v = get(op.shifted.rm);
        if (op.shifted.by_register) { get(op.shifted.imm_or_rs); return {}; }
        return shifted(v, op.shifted.type, op.shifted.imm_or_rs);
    }

    void compute(const Instr& i) {
        const bool tests = i.op == IrOp::TST || i.op == IrOp::TEQ || i.op == IrOp::CMP || i.op == IrOp::CMN;
        const bool moves = i.op == IrOp::MOV || i.op == IrOp::MVN;
        // Subtracting a register from itself and the like uses no old value.
        const bool clears = !tests && (i.op == IrOp::EOR || i.op == IrOp::SUB) && i.op2.kind == Op2::Kind::Shifted &&
                            !i.op2.shifted.by_register && !i.op2.shifted.imm_or_rs && i.op2.shifted.rm == i.rn;
        const uint16_t before = step.reads;
        const Value b = operand(i.op2);
        const bool from_pc = i.rn == 15 || (i.op2.kind == Op2::Kind::Shifted && i.op2.shifted.rm == 15);
        Value a = moves ? Value{} : get(i.rn);
        if (clears) step.reads = before;
        Value r;
        switch (i.op) {
            case IrOp::MOV: r = b; break;
            case IrOp::MVN: if (b.kind == Value::Const) r = Value::constant(~b.base); break;
            case IrOp::ADD:
                if (thumb && i.rn == 15 && i.op2.kind == Op2::Kind::Imm) a = Value::constant(ahead() & ~3u);
                r = plus(a, b);
                if (i.op2.kind == Op2::Kind::Shifted && i.op2.shifted.rm == i.rn && !i.op2.shifted.by_register &&
                    i.op2.shifted.type == ShiftType::LSL && i.op2.shifted.imm_or_rs < 8) {
                    // A register and itself again, shifted: a multiple.
                    const uint32_t times = 1 + (1u << i.op2.shifted.imm_or_rs);
                    if (a.kind == Value::Any) { r = {}; r.kind = Value::Index; r.step = times; }
                    else if (a.kind == Value::Index) { r = a; r.base *= times; r.step *= times; }
                }
                break;
            case IrOp::SUB:
                if (b.kind == Value::Const) r = plus(a, Value::constant(0u - b.base));
                break;
            case IrOp::AND:
                if (a.kind == Value::Const && b.kind == Value::Const) r = Value::constant(a.base & b.base);
                else if (b.kind == Value::Const && b.base && !(b.base & (b.base + 1)) && b.base < 256) {
                    r.kind = Value::Index; r.step = 1; r.count = b.base + 1;
                }
                break;
            case IrOp::ORR: if (a.kind == Value::Const && b.kind == Value::Const) r = Value::constant(a.base | b.base); break;
            case IrOp::BIC:
                if (a.kind == Value::Const && b.kind == Value::Const) r = Value::constant(a.base & ~b.base);
                else if (b.kind == Value::Const && b.base == 1) r = a;     // dropping the Thumb bit
                break;
            default: break;
        }
        if (i.set_flags || tests) {
            s.flags = 0xffff;
            s.flags_known = true;
            s.compared = 0xff; s.signed_by = 0xff;
        }
        if (tests) {
            if (i.op == IrOp::CMP && b.kind == Value::Const && i.rn < 15) {
                s.compared = i.rn;
                s.limit = b.base;
            }
            return;
        }
        if (i.rd == 13) {
            // The stack pointer keeps its place through constant steps.
            if (i.rn == 13 && (i.op == IrOp::ADD || i.op == IrOp::SUB) && b.kind == Value::Const && s.sp_known) {
                s.sp += int32_t(i.op == IrOp::ADD ? b.base : 0u - b.base);
                return;
            }
            s.sp_known = false;
            s.stack.clear();
            s.reg[13] = {};
            return;
        }
        if (i.rd == 15) { leave(i, r); return; }
        set(i.rd, r);
        step.from_pc = from_pc && step.has_formed;
        if (i.op == IrOp::SUB && i.set_flags && b.kind == Value::Const) {
            s.signed_by = i.rd;
            if (i.rn != i.rd && i.rn < 15) { s.compared = i.rn; s.limit = b.base; }
        }
    }

    void leave(const Instr& i, const Value& v) {
        step.where = v;
        // A jump through the link register or to a word popped from the stack is
        // a return, also when the value was not followed.
        const bool link = i.op == IrOp::BX ? i.rm == 14
                        : i.op == IrOp::MOV ? i.op2.kind == Op2::Kind::Shifted && i.op2.shifted.rm == 14
                        : i.op == IrOp::LDR && i.mem.rn == 13 && !i.mem.by_register;
        if (i.set_flags && i.op != IrOp::BX) step.kind = Kind::Exception;
        else step.kind = v.kind == Value::Link || (link && v.kind != Value::Const) ? Kind::Return : Kind::Jump;
    }

    void put(int32_t at, const Value& v) {
        const auto place = std::lower_bound(s.stack.begin(), s.stack.end(), at,
                                            [](const State::Slot& a, int32_t b) { return a.at < b; });
        const bool there = place != s.stack.end() && place->at == at;
        const bool keep = v.kind == Value::Link || v.kind == Value::Const;
        if (there && keep) place->value = v;
        else if (there) s.stack.erase(place);
        else if (keep) s.stack.insert(place, {at, v});
    }

    Value take(int32_t at) const {
        for (const auto& slot : s.stack)
            if (slot.at == at) return slot.value;
        return {};
    }

    void single(const Instr& i, bool load, unsigned width, bool is_signed) {
        const auto& m = i.mem;
        Value offset;
        if (m.by_register) {
            offset = get(m.reg_offset.rm);
            offset = m.reg_offset.type == ShiftType::RRX ? Value{} : shifted(offset, m.reg_offset.type, m.reg_offset.imm_or_rs);
            if (!m.add) offset = offset.kind == Value::Const ? Value::constant(0u - offset.base) : Value{};
        } else {
            offset = Value::constant(m.add ? m.imm_offset : 0u - m.imm_offset);
        }
        Value base = get(m.rn);
        if (m.rn == 15) base = Value::constant(thumb ? ahead() & ~3u : ahead());
        const Value at = m.pre_indexed ? plus(base, offset) : base;
        const bool on_stack = m.rn == 13 && s.sp_known && offset.kind == Value::Const;
        const int32_t place = s.sp + (on_stack && m.pre_indexed ? int32_t(offset.base) : 0);
        if (m.writeback) {
            if (m.rn == 15) step.odd = true;
            else if (m.rn == 13 && on_stack) s.sp += int32_t(offset.base);
            else if (m.rn == 13) { s.sp_known = false; s.stack.clear(); }
            else set(m.rn, plus(base, offset));
            step.has_formed = false;
        }
        if (load) {
            Value v;
            if (on_stack && width == 4) v = take(place);
            else if (at.kind == Value::Const && m.rn == 15 && code.in(at.base, width)) {
                step.literal = at.base;
                step.literal_size = uint8_t(width);
                if (width == 4) v = Value::constant(code.u32(at.base));
            } else if (at.kind == Value::Const && m.rn == 15) {
                step.odd = true;    // a literal outside the program
            } else if (at.kind == Value::Index && at.step) {
                v.kind = Value::Element;
                v.width = uint8_t(width);
                v.is_signed = is_signed;
                v.base = at.base; v.step = at.step; v.count = at.count;
            } else if (at.kind == Value::Const && width < 4 && code.in(at.base, width)) {
                // A table read with a known index, on the first way round a loop.
                v.kind = Value::Element;
                v.width = uint8_t(width);
                v.is_signed = is_signed;
                v.base = at.base; v.step = width; v.count = 1;
            }
            if (i.rd == 15) { leave(i, v); step.exchanges = arch != Arch::V4T; return; }
            set(i.rd, v);
            if (i.op == IrOp::LDRD) set(i.rd + 1u, {});
        } else {
            // Saving a register is no use of its value: prologues do it first.
            const Value v = i.rd == 15 ? Value::constant(ahead()) : s.reg[i.rd];
            if (m.rn != 13) step.reads |= i.rd < 15 ? bit(i.rd) : 0;
            if (v.kind == Value::Const && width == 4) step.stored.push_back(v.base);
            if (!on_stack) return;
            for (int32_t word = place & ~3; word < place + int32_t(width); word += 4)
                put(word, width == 4 && word == place ? v : Value{});
        }
    }

    void block(const Instr& i) {
        const auto& m = i.block;
        const int n = std::popcount(uint32_t(m.reg_list));
        if (!n || m.rn == 15) { step.odd = true; return; }
        const Value base = get(m.rn);
        const bool on_stack = m.rn == 13 && s.sp_known;
        int32_t at = s.sp + (m.add ? 0 : -4 * n) + (m.pre_indexed == m.add ? 4 : 0);
        Value target;
        for (unsigned r = 0; r < 16; ++r) {
            if (!(m.reg_list >> r & 1)) continue;
            if (m.load) {
                const Value v = on_stack ? take(at) : Value{};
                if (r == 15) target = v;
                else if (m.s_bit && !(m.reg_list & 0x8000)) {}  // the user bank, not these
                else if (r != 13) set(r, v);
            } else {
                const Value v = r == 15 ? Value{} : s.reg[r];
                if (v.kind == Value::Const) step.stored.push_back(v.base);
                if (on_stack) put(at, v);
            }
            at += 4;
        }
        step.has_formed = false;
        if (m.load && (m.reg_list & 0x2000) && m.rn != 13) { s.sp_known = false; s.stack.clear(); }
        if (m.writeback) {
            if (m.rn == 13) { if (s.sp_known) s.sp += m.add ? 4 * n : -4 * n; }
            else if (!(m.load && m.reg_list >> m.rn & 1)) set(m.rn, plus(base, Value::constant(m.add ? 4 * n : 0u - 4 * n)));
            step.has_formed = false;
        }
        if (m.load && m.reg_list & 0x8000) {
            step.where = target;
            step.exchanges = arch != Arch::V4T;
            // Popping the program counter is how a function returns, also when
            // the saved value was not followed.
            step.kind = m.s_bit ? Kind::Exception : m.rn == 13 || target.kind == Value::Link ? Kind::Return : Kind::Jump;
        }
    }

    // A call's effect by the procedure call standard.
    void clobber() {
        for (unsigned r : {0u, 1u, 2u, 3u, 12u, 14u}) { s.reg[r] = {}; }
        s.written |= 0x500f;
        s.flags = 0xffff;
        s.flags_known = true;
        s.compared = 0xff; s.signed_by = 0xff;
    }

    void multiply(const Instr& i, bool wide, bool adds) {
        get(i.rm); get(i.rs);
        if (adds) { get(i.rn); if (wide) get(i.rd); }
        if (i.rd == 15 || i.rm == 15 || i.rs == 15 || ((adds || wide) && i.rn == 15)) step.odd = true;
        if (i.set_flags) { s.flags = 0xffff; s.flags_known = true; s.compared = 0xff; s.signed_by = 0xff; }
        set(i.rd, {});
        if (wide) set(i.rn, {});
    }
};

}  // namespace

static void execute(Machine& m, const Instr& i);

Step apply(const Bytes& code, Arch arch, uint32_t pc, bool thumb, State& state, State& taken) {
    Step step;
    step.size = thumb ? 2 : 4;
    if (!code.in(pc, step.size) || pc & (step.size - 1u)) { step.kind = Kind::Invalid; return step; }
    const uint32_t raw = thumb ? code.u16(pc) : code.u32(pc);
    step.insn = thumb ? armv4t::ThumbDecoder::decode(uint16_t(raw), pc) : armv4t::ArmDecoder::decode(raw, pc);
    const Instr& i = step.insn;
    if (raw == 0) step.odd = true;                          // filler, or a small number
    // The encodings that stay undefined for good are what compilers write to stop
    // a program. The exception handler can come back. In Thumb one halfword in 256
    // is one, which is no sign of code.
    if (thumb ? raw >> 8 == 0xde : (raw & 0xfff000f0) == 0xe7f000f0) {
        step.kind = Kind::Trap;
        step.back = (pc + step.size) | uint32_t(thumb);
        step.odd = thumb;
        Machine{code, arch, pc, thumb, state, step}.clobber();
        return step;
    }
    if (i.is_undefined || i.op == IrOp::Undefined || i.cond == Cond::NV) { step.kind = Kind::Invalid; return step; }
    if (arch == Arch::V4T) {
        switch (i.op) {
            case IrOp::BLX_reg: case IrOp::BLX_imm: case IrOp::CLZ: case IrOp::PLD: case IrOp::LDRD: case IrOp::STRD:
            case IrOp::QADD: case IrOp::QSUB: case IrOp::QDADD: case IrOp::QDSUB:
            case IrOp::SMLAxy: case IrOp::SMLAWy: case IrOp::SMULWy: case IrOp::SMLALxy: case IrOp::SMULxy:
                step.kind = Kind::Invalid;
                return step;
            default: break;
        }
    }
    if (i.op == IrOp::BL_prefix) {
        // Both halves together, when the second is there.
        const uint32_t next = code.in(pc + 2, 2) ? code.u16(pc + 2) : 0;
        const bool stays = next >> 11 == 0x1f, leaves = next >> 11 == 0x1d && !(next & 1) && arch != Arch::V4T;
        if (!stays && !leaves) { step.kind = Kind::Invalid; return step; }
        const uint32_t target = i.branch_target + ((next & 0x7ff) << 1);
        step.size = 4;
        step.kind = Kind::Call;
        step.target = stays ? target | 1 : target & ~3u;
        step.back = (pc + 4) | 1;
        Machine{code, arch, pc, thumb, state, step}.clobber();
        return step;
    }
    if (i.op == IrOp::BL_suffix) { step.kind = Kind::Invalid; return step; }

    // A conditional instruction acts with the flags that pass and is skipped
    // with the others. Both lead on to the next one.
    const uint16_t pass = passing(i.cond);
    step.conditional = (state.flags & ~pass) != 0;
    State skipped = state;
    skipped.flags &= uint16_t(~pass);
    skipped.compare_applies();
    if (step.conditional && !state.flags_known) step.odd = true;
    if (!(state.flags & pass)) { step.never = true; return step; }
    state.flags &= pass;
    state.compare_applies();

    Machine m{code, arch, pc, thumb, state, step};
    execute(m, i);
    if (step.reads & ~skipped.written & 0x7fff) step.odd = true;    // a register nobody has set

    const bool ends = step.kind == Kind::Branch || step.kind == Kind::Jump || step.kind == Kind::Return ||
                      step.kind == Kind::Exception;
    if (ends) taken = state;
    if (step.conditional) {
        if (ends) state = std::move(skipped);
        else state.join(skipped);
    }
    return step;
}

static void execute(Machine& m, const Instr& i) {
    Step& step = m.step;
    const uint32_t next = m.pc + step.size;
    const uint32_t mode = m.thumb;
    switch (i.op) {
        case IrOp::AND: case IrOp::EOR: case IrOp::SUB: case IrOp::RSB: case IrOp::ADD: case IrOp::ADC: case IrOp::SBC:
        case IrOp::RSC: case IrOp::TST: case IrOp::TEQ: case IrOp::CMP: case IrOp::CMN: case IrOp::ORR: case IrOp::MOV:
        case IrOp::BIC: case IrOp::MVN:
            m.compute(i);
            break;
        case IrOp::B:
            step.kind = Kind::Branch;
            step.target = i.branch_target | mode;
            break;
        case IrOp::BL:
            step.kind = Kind::Call;
            step.target = i.branch_target | mode;
            step.back = next | mode;
            m.clobber();
            return;
        case IrOp::BLX_imm:
            step.kind = Kind::Call;
            step.target = i.branch_target | 1;
            step.back = next;
            m.clobber();
            return;
        case IrOp::BX:
            m.leave(i, m.get(i.rm));
            step.exchanges = true;
            break;
        case IrOp::BLX_reg:
            step.where = m.get(i.rm);
            step.exchanges = true;
            step.kind = Kind::CallAny;
            step.back = next | mode;
            if (i.rm == 15) step.odd = true;
            m.clobber();
            return;
        case IrOp::LDR:   m.single(i, true, 4, false); break;
        case IrOp::LDRB:  m.single(i, true, 1, false); break;
        case IrOp::LDRH:  m.single(i, true, 2, false); break;
        case IrOp::LDRSB: m.single(i, true, 1, true); break;
        case IrOp::LDRSH: m.single(i, true, 2, true); break;
        case IrOp::LDRD:  if (i.rd & 1) step.odd = true; else m.single(i, true, 8, false); break;
        case IrOp::STR:   m.single(i, false, 4, false); break;
        case IrOp::STRB:  m.single(i, false, 1, false); break;
        case IrOp::STRH:  m.single(i, false, 2, false); break;
        case IrOp::STRD:  if (i.rd & 1) step.odd = true; else m.single(i, false, 8, false); break;
        case IrOp::LDM: case IrOp::STM: m.block(i); break;
        case IrOp::SWP: case IrOp::SWPB:
            m.get(i.rn); m.get(i.rm);
            if (i.rd == 15 || i.rm == 15 || i.rn == 15) step.odd = true;
            m.set(i.rd, {});
            break;
        case IrOp::MUL: m.multiply(i, false, false); break;
        case IrOp::MLA: m.multiply(i, false, true); break;
        case IrOp::UMULL: case IrOp::SMULL: m.multiply(i, true, false); break;
        case IrOp::UMLAL: case IrOp::SMLAL: case IrOp::SMLALxy: m.multiply(i, true, true); break;
        case IrOp::SMLAxy: case IrOp::SMLAWy: m.multiply(i, false, true); break;
        case IrOp::SMULxy: case IrOp::SMULWy: m.multiply(i, false, false); break;
        case IrOp::CLZ:
            m.get(i.rm);
            if (i.rd == 15 || i.rm == 15) step.odd = true;
            m.set(i.rd, {});
            break;
        case IrOp::QADD: case IrOp::QSUB: case IrOp::QDADD: case IrOp::QDSUB:
            m.get(i.rm); m.get(i.rn);
            if (i.rd == 15 || i.rm == 15 || i.rn == 15) step.odd = true;
            m.set(i.rd, {});
            break;
        case IrOp::PLD: break;
        case IrOp::MRS:
            if (i.rd == 15) step.odd = true;
            m.set(i.rd, {});
            break;
        case IrOp::MSR:
            if (i.op2.kind == Op2::Kind::Shifted) m.get(i.op2.shifted.rm);
            if (!i.psr.mask) step.odd = true;
            if (i.psr.mask & 8 && !i.psr.spsr) { m.s.flags = 0xffff; m.s.flags_known = true; m.s.compared = 0xff; m.s.signed_by = 0xff; }
            // Another mode has its own stack pointer and link.
            if (i.psr.mask & 1 && !i.psr.spsr) { m.s.sp_known = false; m.s.stack.clear(); }
            break;
        case IrOp::MCR:
            if (i.coproc.cp_num != 15 || i.rd == 15) step.odd = true;
            else m.get(i.rd);
            break;
        case IrOp::MRC:
            if (i.coproc.cp_num != 15) step.odd = true;
            if (i.rd == 15) { m.s.flags = 0xffff; m.s.flags_known = true; m.s.compared = 0xff; m.s.signed_by = 0xff; }
            else m.set(i.rd, {});
            break;
        case IrOp::CDP: step.odd = true; break;
        case IrOp::SWI:
            step.kind = Kind::Trap;
            step.back = next | mode;
            m.clobber();
            return;
        default: step.kind = Kind::Invalid; break;
    }

    // Setting the link by hand and then jumping is a call as well. It comes back
    // where the link says, which need not be the next instruction.
    Value link = m.s.reg[14];
    if (!m.thumb && step.conditional && step.kind == Kind::Jump && m.code.in(m.pc - 4, 4) &&
        m.code.u32(m.pc - 4) == (uint32_t(i.cond) << 28 | 0x01a0e00fu))
        link = Value::constant(next);       // MOV lr,pc under the same condition
    if (link.kind != Value::Const) return;
    if (step.kind == Kind::Branch && link.base == (next | mode)) {
        step.kind = Kind::Call;
        step.back = link.base;
        m.clobber();
    } else if (step.kind == Kind::Jump && m.code.in(link.base & ~1u, 2) &&
               (step.where.kind == Value::Any || step.where.kind == Value::Const ||
                (step.where.kind == Value::Element && !m.code.in(step.where.base, step.where.width)))) {
        // (A switch in this program is none, and the link register can hold some
        // other number.)
        step.kind = Kind::CallAny;
        step.back = link.base;
        m.clobber();
    } else if (step.kind == Kind::Exception) {
        step.stored.push_back(link.base);
    }
}

}  // namespace arm_function
