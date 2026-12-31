// SPDX-License-Identifier: MIT
#include "body.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <numeric>
#include <set>
#include <stdexcept>

#include "arm_decode.h"
#include "function_abi.h"
#include "thumb_decode.h"

namespace arm_function {
namespace {

using armv4t::Cond;
using armv4t::Instr;
using armv4t::IrOp;
using armv4t::Op2;
using armv4t::ShiftedRegister;
using armv4t::ShiftType;
using std::string;

// ---- Names and numbers ------------------------------------------------------

template <class... A> string text(const char* format, A... values) {
    char out[256];
    const int n = std::snprintf(out, sizeof out, format, values...);
    if (n < 0 || size_t(n) >= sizeof out) throw std::runtime_error("text too long");
    return out;
}
string hex(uint32_t v) { return text("0x%xu", unsigned(v)); }
string address(uint32_t v) { return text("0x%08Xu", unsigned(v)); }
string number(uint32_t v) { return text("%uu", unsigned(v)); }
string reg(unsigned r) { return text("r%u", r); }
string pack(uint32_t high, uint32_t low) { return text("0x%08X%08Xull", unsigned(high), unsigned(low)); }

// Parts of the flags, as masks. The order is that of FN_KIND_*.
enum : uint8_t { NZ = 1, CARRY = 2, OVER = 4, ALL = 7 };
constexpr const char* part_name[3] = {"nz", "c", "v"};
constexpr const char* part_field[3] = {"nz", "carry", "overflow"};

uint8_t parts_of(Cond cond) {
    switch (cond) {
        case Cond::EQ: case Cond::NE: case Cond::MI: case Cond::PL: return NZ;
        case Cond::CS: case Cond::CC: return CARRY;
        case Cond::VS: case Cond::VC: return OVER;
        case Cond::HI: case Cond::LS: return NZ | CARRY;
        case Cond::GE: case Cond::LT: case Cond::GT: case Cond::LE: return NZ | OVER;
        default: return 0;
    }
}

// ---- Instructions ------------------------------------------------------------

enum class Form : uint8_t {
    Nothing, Constant, Alu, Multiply, Load, Store, LoadTwo, StoreTwo, LoadMany, StoreMany, Swap, ReadStatus, WriteFlags,
    // These end a block.
    Goto,           // to a known address
    Call,           // the same, and comes back
    Computed,       // the program counter from a register, a sum or memory
    Swi, Status, Coprocessor,
    Step,           // the reference interpreter does it
};
bool ends(Form form) { return form >= Form::Goto; }
bool touches_memory(Form form) { return form >= Form::Load && form <= Form::Swap; }

struct Op {
    Instr insn{}, second{};         // second: the other half of a Thumb BL or BLX
    bool pair = false;
    uint32_t pc = 0, next = 0;      // without the Thumb bit
    Form form = Form::Nothing;
    Kind role = Kind::Jump;         // Computed: Jump, Return or CallAny
    Entry target = 0, back = 0;     // Goto, Call; back also for a Computed call
    std::vector<Entry> targets;     // Computed
    uint32_t value = 0;             // Constant
    uint16_t reads = 0, writes = 0;
    uint8_t tests = 0;              // flag parts that the condition or the value needs
    uint8_t sets = 0;
    bool passes = false;            // the carry may stay as it is: a shift by a register
    uint8_t producer = FN_WORD;     // FN_SUB or FN_ADD: the flags are those of two operands
    uint32_t cost = 0, skipped = 0;
    unsigned count() const { return pair ? 2 : 1; }
    bool conditional() const { return insn.cond != Cond::AL; }
};

// ---- What a point knows --------------------------------------------------------

constexpr int unset = -2, canonical = -1;   // else the number of the instruction whose operands say it

struct Flow {
    bool reached = false;
    uint16_t regs = 0;              // changed since the state was last complete
    int source[3] = {unset, unset, unset};
    bool dirty[3] = {true, true, true};

    static Flow complete() {
        Flow f;
        f.reached = true;
        for (int k = 0; k < 3; ++k) { f.source[k] = canonical; f.dirty[k] = false; }
        return f;
    }
    uint8_t changed() const { return uint8_t(dirty[0] * 1 | dirty[1] * 2 | dirty[2] * 4); }
    // Flags that arrive changed in two different ways are completed on the way
    // in, so that one text serves both.
    bool join(const Flow& o) {
        if (!o.reached) return false;
        if (!reached) { *this = o; return true; }
        const Flow old = *this;
        regs |= o.regs;
        for (int k = 0; k < 3; ++k) {
            if (source[k] != o.source[k]) dirty[k] = false;
            dirty[k] = dirty[k] && o.dirty[k];
            if (source[k] != o.source[k]) source[k] = canonical;
        }
        return regs != old.regs || !std::equal(source, source + 3, old.source) || !std::equal(dirty, dirty + 3, old.dirty);
    }
};

struct Block {
    size_t first = 0, last = 0;     // instructions
    uint32_t pc = 0;
    bool back = false;              // control comes here from outside: start, or where a call comes back
    bool poll = false;              // a safepoint of its own
    bool labelled = false;          // reached from inside
    uint32_t index = 0, kind = 0;   // entry
    uint32_t cost = 0;
    Flow in;
    uint32_t live = 0;              // registers in bits 0 to 14, flag words from bit 16
    uint8_t needed = 0;             // flag parts that somebody may look at before they change
    bool entered() const { return index != 0; }
};

struct Edge {
    size_t from = 0, to = 0;
    bool taken = false;             // leaves by the last instruction, else goes past it
    bool loop = false;              // backwards: takes a safepoint on the way
};

constexpr uint32_t flag_bit(int part) { return 1u << (16 + part); }

struct Label { bool is = false; string name; };

class Writer {
public:
    void line(const string& s) { lines_.push_back({string(size_t(depth_) * 4, ' ') + s, {}}); }
    void open(const string& s) { line(s); ++depth_; }
    void close(const string& s = "}") { --depth_; line(s); }
    void middle(const string& s) { --depth_; line(s); ++depth_; }
    void label(const string& name) { lines_.push_back({name + ":;", name}); }
    string to(const string& name) { used_.insert(name); return "goto " + name + ";"; }
    bool wants(const string& name) const { return used_.contains(name); }
    string str() const {
        string out;
        for (const auto& [s, name] : lines_) if (name.empty() || used_.contains(name)) out += s + "\n";
        return out;
    }
private:
    int depth_ = 1;
    std::vector<std::pair<string, string>> lines_;
    std::set<string> used_;
};

// ---- The body ------------------------------------------------------------------

class Body {
public:
    explicit Body(const BodyInput& input)
        : in_(input), f_(*input.function), thumb_(input.function->start & 1u) {}

    EmittedBody run() {
        decode();
        cut_into_blocks();
        follow_state();
        find_needs();
        write();
        return std::move(out_);
    }

private:
    [[noreturn]] void fail(uint32_t pc, const string& why) const {
        throw std::runtime_error(in_.symbol + ": " + text("%08X: ", unsigned(pc)) + why);
    }
    uint32_t mode() const { return thumb_ ? 1u : 0u; }
    string label_of(const char* kind, uint32_t pc) const { return text("%s_%08X", kind, unsigned(pc)); }

    // ---- Decoding -----------------------------------------------------------

    void decode() {
        const std::set<uint32_t> pairs(f_.pairs.begin(), f_.pairs.end());
        for (const Range& r : f_.code) {
            for (uint32_t pc = r.first; pc < r.second;) {
                Op op;
                op.pc = pc;
                const uint32_t size = !thumb_ || pairs.contains(pc) ? 4 : 2;
                if (!in_.bytes.in(pc, size) || pc + size > r.second) fail(pc, "code outside the program");
                if (!thumb_) op.insn = armv4t::ArmDecoder::decode(in_.bytes.u32(pc), pc);
                else {
                    op.insn = armv4t::ThumbDecoder::decode(uint16_t(in_.bytes.u16(pc)), pc);
                    op.pair = size == 4;
                    if (op.pair) op.second = armv4t::ThumbDecoder::decode(uint16_t(in_.bytes.u16(pc + 2)), pc + 2);
                }
                op.next = pc + size;
                classify(op);
                op.cost = in_.cost->cycles(op.insn, true) + (op.pair ? in_.cost->cycles(op.second, true) : 0);
                op.skipped = op.conditional() ? in_.cost->cycles(op.insn, false) : op.cost;
                at_[pc] = ops_.size();
                auto& tally = op.form == Form::Step ? out_.stepped : out_.lowered;
                ++tally[armv4t::ir_op_name(op.insn.op)];
                out_.instructions += op.count();
                ops_.push_back(std::move(op));
                pc += size;
            }
        }
        if (!at_.contains(f_.start & ~1u)) fail(f_.start, "the function does not hold its own start");
    }

    const Site* site(uint32_t pc) const {
        for (const Site& s : f_.sites) if (s.at == pc) return &s;
        return nullptr;
    }

    // The shapes that the text can state. Everything else is one step in the
    // reference interpreter: forms that the architecture leaves open, forms that
    // work on saved or banked registers, and unknown instructions.
    void classify(Op& op) {
        const Instr& i = op.insn;
        const bool v5 = in_.arch == Arch::V5TE;
        const uint16_t pc_bit = 1u << 15;
        auto bit = [](unsigned r) { return uint16_t(1u << r); };
        auto step = [&] { op.form = Form::Step; op.reads = op.writes = 0; op.sets = 0; op.producer = FN_WORD; op.passes = false; };
        op.tests = parts_of(i.cond);
        if (i.cond == Cond::NV) { op.form = Form::Nothing; return; }
        auto shifted = [&](const ShiftedRegister& s) {
            op.reads |= bit(s.rm);
            if (s.by_register) op.reads |= bit(s.imm_or_rs);
            if (s.type == ShiftType::RRX) op.tests |= CARRY;
        };
        auto leaves_by_value = [&] {
            op.form = Form::Computed;
            const Site* s = site(op.pc);
            op.role = Kind::Jump;
            if (!s) return;
            if (s->kind == Kind::Return) op.role = Kind::Return;
            if (s->kind == Kind::CallAny || (s->kind == Kind::Call && s->back)) { op.role = Kind::CallAny; op.back = s->back; }
            op.targets = s->targets;
            std::sort(op.targets.begin(), op.targets.end());
            op.targets.erase(std::unique(op.targets.begin(), op.targets.end()), op.targets.end());
        };
        switch (i.op) {
            case IrOp::AND: case IrOp::EOR: case IrOp::ORR: case IrOp::BIC: case IrOp::MOV: case IrOp::MVN:
            case IrOp::TST: case IrOp::TEQ:
            case IrOp::ADD: case IrOp::ADC: case IrOp::SUB: case IrOp::SBC: case IrOp::RSB: case IrOp::RSC:
            case IrOp::CMP: case IrOp::CMN: {
                const bool compare = i.op == IrOp::TST || i.op == IrOp::TEQ || i.op == IrOp::CMP || i.op == IrOp::CMN;
                const bool logical = i.op == IrOp::AND || i.op == IrOp::EOR || i.op == IrOp::ORR || i.op == IrOp::BIC ||
                                     i.op == IrOp::MOV || i.op == IrOp::MVN || i.op == IrOp::TST || i.op == IrOp::TEQ;
                op.form = Form::Alu;
                if (i.op != IrOp::MOV && i.op != IrOp::MVN) op.reads |= bit(i.rn);
                if (i.op2.kind == Op2::Kind::Shifted) {
                    shifted(i.op2.shifted);
                    if (i.op2.shifted.by_register && i.op2.shifted.imm_or_rs == 15) return step();
                }
                if (i.op == IrOp::ADC || i.op == IrOp::SBC || i.op == IrOp::RSC) op.tests |= CARRY;
                if (i.set_flags && i.rd == 15) return step();
                if (i.set_flags) {
                    op.sets = ALL;
                    if (logical) {
                        op.sets = NZ;
                        const ShiftedRegister& s = i.op2.shifted;
                        if (i.op2.kind == Op2::Kind::Imm ? i.op2.imm_carry_out != 2
                                                         : s.by_register || s.type != ShiftType::LSL || s.imm_or_rs) op.sets |= CARRY;
                        op.passes = i.op2.kind == Op2::Kind::Shifted && s.by_register;
                    }
                    if (i.op == IrOp::SUB || i.op == IrOp::CMP || i.op == IrOp::RSB) op.producer = FN_SUB;
                    if (i.op == IrOp::ADD || i.op == IrOp::CMN) op.producer = FN_ADD;
                }
                if (!compare) op.writes |= bit(i.rd);
                if (op.writes & pc_bit) leaves_by_value();
                break;
            }
            case IrOp::MUL: case IrOp::MLA:
            case IrOp::UMULL: case IrOp::UMLAL: case IrOp::SMULL: case IrOp::SMLAL:
            case IrOp::QADD: case IrOp::QSUB: case IrOp::QDADD: case IrOp::QDSUB: case IrOp::CLZ:
            case IrOp::SMLAxy: case IrOp::SMLAWy: case IrOp::SMULWy: case IrOp::SMLALxy: case IrOp::SMULxy: {
                op.form = Form::Multiply;
                const bool own = i.op == IrOp::MUL || i.op == IrOp::MLA || i.op == IrOp::UMULL || i.op == IrOp::UMLAL ||
                                 i.op == IrOp::SMULL || i.op == IrOp::SMLAL;
                if (!own && !v5) return step();
                const bool saturating = i.op == IrOp::QADD || i.op == IrOp::QSUB || i.op == IrOp::QDADD || i.op == IrOp::QDSUB;
                op.reads |= bit(i.rm);
                if (i.op != IrOp::CLZ && !saturating) op.reads |= bit(i.rs);
                if (saturating || i.op == IrOp::MLA || i.op == IrOp::SMLAxy || i.op == IrOp::SMLAWy) op.reads |= bit(i.rn);
                op.writes |= bit(i.rd);
                if (i.op == IrOp::UMULL || i.op == IrOp::SMULL) op.writes |= bit(i.rn);
                if (i.op == IrOp::UMLAL || i.op == IrOp::SMLAL || i.op == IrOp::SMLALxy) {
                    op.reads |= bit(i.rn) | bit(i.rd);
                    op.writes |= bit(i.rn);
                }
                if (own && i.set_flags) op.sets = NZ;
                if ((op.reads | op.writes) & pc_bit) return step();
                break;
            }
            case IrOp::LDR: case IrOp::LDRB: case IrOp::LDRH: case IrOp::LDRSB: case IrOp::LDRSH:
            case IrOp::STR: case IrOp::STRB: case IrOp::STRH: {
                const bool load = i.op != IrOp::STR && i.op != IrOp::STRB && i.op != IrOp::STRH;
                op.form = load ? Form::Load : Form::Store;
                op.reads |= bit(i.mem.rn);
                if (i.mem.by_register) {
                    shifted(i.mem.reg_offset);
                    if (i.mem.reg_offset.rm == 15) return step();
                }
                if (i.mem.writeback) {
                    if (i.mem.rn == 15) return step();
                    op.writes |= bit(i.mem.rn);
                }
                if (!load) { op.reads |= bit(i.rd); break; }
                if (i.rd == 15 && i.op != IrOp::LDR) return step();
                op.writes |= bit(i.rd);
                // A constant next to the code. Its bytes are part of what the
                // function is, so a program that changes it leaves this body.
                if (i.op == IrOp::LDR && i.mem.rn == 15 && !i.mem.by_register && i.mem.pre_indexed) {
                    const uint32_t from = memory_base(i) + (i.mem.add ? i.mem.imm_offset : 0u - i.mem.imm_offset);
                    if (!(from & 3u) && in_.bytes.in(from, 4)) {
                        op.form = Form::Constant;
                        op.value = in_.bytes.u32(from);
                        op.reads = 0;
                        literals_.push_back({from, from + 4});
                    }
                }
                if (i.rd != 15) break;
                const bool known = op.form == Form::Constant;
                leaves_by_value();
                if (known) {
                    op.target = arrives(op.value);
                    op.form = op.role == Kind::CallAny ? Form::Call : Form::Goto;
                    op.writes = 0;
                    op.targets.clear();
                }
                break;
            }
            case IrOp::LDRD: case IrOp::STRD: {
                const bool load = i.op == IrOp::LDRD;
                op.form = load ? Form::LoadTwo : Form::StoreTwo;
                if (!v5 || i.rd >= 14 || i.mem.rn == 15) return step();
                op.reads |= bit(i.mem.rn);
                if (i.mem.by_register) {
                    shifted(i.mem.reg_offset);
                    if (i.mem.reg_offset.rm == 15) return step();
                }
                const uint16_t both = bit(i.rd) | bit(i.rd + 1u);
                (load ? op.writes : op.reads) |= both;
                if (i.mem.writeback) {
                    if (both & bit(i.mem.rn)) return step();
                    op.writes |= bit(i.mem.rn);
                }
                break;
            }
            case IrOp::LDM: case IrOp::STM: {
                const bool load = i.op == IrOp::LDM;
                op.form = load ? Form::LoadMany : Form::StoreMany;
                if (!i.block.reg_list || i.block.s_bit || i.block.rn == 15) return step();
                op.reads |= bit(i.block.rn);
                (load ? op.writes : op.reads) |= i.block.reg_list;
                if (i.block.writeback) op.writes |= bit(i.block.rn);
                if (load && (i.block.reg_list & pc_bit)) leaves_by_value();
                break;
            }
            case IrOp::SWP: case IrOp::SWPB:
                op.form = Form::Swap;
                op.reads |= bit(i.rn) | bit(i.rm);
                op.writes |= bit(i.rd);
                if ((op.reads | op.writes) & pc_bit) return step();
                break;
            case IrOp::PLD:
                op.form = v5 ? Form::Nothing : Form::Step;
                break;
            case IrOp::MRS:
                if (i.psr.spsr || i.rd == 15) return step();
                op.form = Form::ReadStatus;
                op.writes |= bit(i.rd);
                op.tests |= ALL;
                break;
            case IrOp::MSR:
                if (i.psr.spsr) return step();
                op.form = i.psr.mask == 8 ? Form::WriteFlags : Form::Status;
                if (i.op2.kind == Op2::Kind::Shifted) {
                    if (i.op2.shifted.rm == 15) return step();
                    op.reads |= bit(i.op2.shifted.rm);
                }
                if (op.form == Form::WriteFlags) op.sets = ALL;
                break;
            case IrOp::MCR: case IrOp::MRC:
                op.form = Form::Coprocessor;
                if (i.rd == 15) return step();
                break;
            case IrOp::SWI: op.form = Form::Swi; break;
            case IrOp::B: {
                op.form = Form::Goto;
                op.target = i.branch_target | mode();
                const Site* s = site(op.pc);
                if (s && s->back) { op.form = Form::Call; op.back = s->back; }
                break;
            }
            case IrOp::BL: case IrOp::BLX_imm:
                if (i.op == IrOp::BLX_imm && !v5) return step();
                op.form = Form::Call;
                op.target = i.op == IrOp::BL ? i.branch_target : i.branch_target | 1u;
                op.back = op.next;
                op.writes |= bit(14);
                break;
            case IrOp::BL_prefix:
                if (op.pair) {
                    if (op.second.op != IrOp::BL_suffix) fail(op.pc, "half a call");
                    if (op.second.branch_exchange && !v5) return step();
                    const uint32_t to = i.branch_target + op.second.swi_imm;
                    op.form = Form::Call;
                    op.target = op.second.branch_exchange ? to & ~3u : to | 1u;
                    op.back = op.next | 1u;
                    op.writes |= bit(14);
                    break;
                }
                op.form = Form::Constant;
                op.value = i.branch_target;
                op.writes |= bit(14);
                break;
            case IrOp::BL_suffix:
                if (i.branch_exchange && !v5) return step();
                op.reads |= bit(14);
                op.writes |= bit(14);
                leaves_by_value();
                if (op.role == Kind::Jump) { op.role = Kind::CallAny; op.back = op.next | 1u; }
                break;
            case IrOp::BX: case IrOp::BLX_reg:
                if (i.op == IrOp::BLX_reg && !v5) return step();
                op.reads |= bit(i.rm);
                leaves_by_value();
                if (i.op == IrOp::BLX_reg) {
                    op.writes |= bit(14);
                    op.role = Kind::CallAny;
                    op.back = op.next | mode();
                }
                break;
            default: return step();
        }
        op.reads &= 0x7fff;
        op.writes &= 0x7fff;
    }

    // Where a value from memory leads. ARMv4T does not look at bit 0.
    Entry arrives(uint32_t value) const {
        if (in_.arch == Arch::V5TE) return value;
        return thumb_ ? value | 1u : value & ~3u;
    }
    uint32_t memory_base(const Instr& i) const {
        return thumb_ ? (i.pc + 4u) & ~3u : i.pc + 8u;
    }

    // ---- Blocks -------------------------------------------------------------

    bool inside(Entry e) const { return (e & 1u) == mode() && at_.contains(e & ~1u); }
    bool goes_past(const Op& op) const { return !ends(op.form) || op.conditional(); }

    void cut_into_blocks() {
        const uint32_t start = f_.start & ~1u;
        std::set<uint32_t> leaders{start}, backs{start}, loops, polls;
        const std::set<uint32_t> resumes(f_.entries.begin(), f_.entries.end());
        auto reach = [&](const Op& op, Entry to) {
            if (!inside(to)) return;
            leaders.insert(to & ~1u);
            if ((to & ~1u) <= op.pc) loops.insert(to & ~1u);
        };
        auto comes_back = [&](Entry to) {
            if (!inside(to)) return;
            leaders.insert(to & ~1u);
            backs.insert(to & ~1u);
        };
        for (uint32_t pc : resumes) {
            if (!at_.contains(pc)) fail(pc, "a saved resume address is no instruction");
            leaders.insert(pc);
        }
        for (const Op& op : ops_) {
            if (op.form == Form::Goto) reach(op, op.target);
            if (op.form == Form::Computed && op.role == Kind::Jump) for (Entry to : op.targets) reach(op, to);
            if (ends(op.form)) {
                if (at_.contains(op.next)) leaders.insert(op.next);
                if (op.form == Form::Call || (op.form == Form::Computed && op.role == Kind::CallAny)) comes_back(op.back);
                if (op.form >= Form::Swi) comes_back(op.next | mode());
            }
        }
        // Safepoints that bound the longest path. All other paths are forward,
        // so one pass in address order sees every way to a point before it.
        std::map<uint32_t, unsigned> before;
        unsigned run = 0;
        for (const Op& op : ops_) {
            if (leaders.contains(op.pc)) run = before.contains(op.pc) ? before[op.pc] : 0;
            if (run && run + op.count() > in_.longest_path) {
                leaders.insert(op.pc);
                polls.insert(op.pc);
                run = 0;
            }
            run += op.count();
            out_.longest_path = std::max(out_.longest_path, run);
            auto forward = [&](Entry to) {
                if (inside(to) && (to & ~1u) > op.pc) before[to & ~1u] = std::max(before[to & ~1u], run);
            };
            if (op.form == Form::Goto) forward(op.target);
            if (op.form == Form::Computed && op.role == Kind::Jump) for (Entry to : op.targets) forward(to);
            if (goes_past(op)) forward(op.next | mode());
        }
        out_.polls = unsigned(polls.size());
        for (size_t k = 0; k < ops_.size(); ++k) {
            const uint32_t pc = ops_[k].pc;
            if (blocks_.empty() || leaders.contains(pc) || ops_[k - 1].next != pc) {
                Block b;
                b.first = k;
                b.pc = pc;
                b.back = backs.contains(pc);
                b.poll = polls.contains(pc);
                b.kind = pc == start ? FN_ENTRY_START : backs.contains(pc) ? FN_ENTRY_BACK : loops.contains(pc) ? FN_ENTRY_LOOP
                       : polls.contains(pc) ? FN_ENTRY_POLL : FN_ENTRY_RESUME;
                if (b.kind != FN_ENTRY_RESUME || resumes.contains(pc)) b.index = 1;
                block_at_[pc] = blocks_.size();
                blocks_.push_back(b);
            }
            blocks_.back().last = k;
            blocks_.back().cost += ops_[k].cost;
        }
        uint32_t index = 1;
        for (Block& b : blocks_) {
            if (!b.index) continue;
            b.index = b.pc == start ? 1 : ++index;
            out_.entries.push_back({b.pc | mode(), b.index, b.kind});
        }
        for (size_t k = 0; k < blocks_.size(); ++k) {
            const Op& op = ops_[blocks_[k].last];
            auto add = [&](Entry to, bool taken) {
                if (!inside(to)) return false;
                const size_t n = block_at_.at(to & ~1u);
                edges_.push_back({k, n, taken, blocks_[n].pc <= op.pc});
                blocks_[n].labelled = true;
                return true;
            };
            if (op.form == Form::Goto) add(op.target, true);
            if (op.form == Form::Computed && op.role == Kind::Jump) for (Entry to : op.targets) add(to, true);
            if (goes_past(op)) add(op.next | mode(), false);
        }
    }

    const Edge* edge(size_t from, size_t to, bool taken) const {
        for (const Edge& e : edges_) if (e.from == from && e.to == to && e.taken == taken) return &e;
        return nullptr;
    }

    // ---- Forward: what is changed, and where the flags are -------------------

    // A compare that only runs when an earlier one of the same kind came out a
    // certain way: both are one pair of operands, chosen by the condition.
    bool chooses(const Op& op, const Flow& f) const {
        return op.conditional() && op.producer != FN_WORD && f.source[0] >= 0 && f.source[0] == f.source[1] &&
               f.source[1] == f.source[2] && ops_[size_t(f.source[0])].producer == op.producer;
    }

    void advance(Flow& f, size_t number) const {
        const Op& op = ops_[number];
        f.regs |= op.writes;
        if (!op.sets) return;
        const bool chosen = chooses(op, f);
        for (int k = 0; k < 3; ++k) {
            if (!(op.sets >> k & 1)) continue;
            if (chosen || !op.conditional()) {
                f.source[k] = op.producer != FN_WORD ? int(number) : canonical;
                f.dirty[k] = true;
            } else f.source[k] = canonical;     // changed as before; a clean part is completed at once
        }
    }

    void follow_state() {
        before_.resize(ops_.size());
        after_.resize(ops_.size());
        for (Block& b : blocks_) if (b.entered()) b.in = Flow::complete();
        for (bool again = true; again;) {
            again = false;
            for (size_t k = 0; k < blocks_.size(); ++k) {
                Flow f = blocks_[k].in;
                if (!f.reached) continue;
                for (size_t n = blocks_[k].first; n <= blocks_[k].last; ++n) {
                    before_[n] = f;
                    advance(f, n);
                    after_[n] = f;
                }
                for (const Edge& e : edges_)
                    if (e.from == k) again |= blocks_[e.to].in.join(leaving(e));
            }
        }
        for (const Block& b : blocks_) if (!b.in.reached) fail(b.pc, "no way leads to this code");
    }

    // An instruction that does not leave did nothing, when it ends the block.
    const Flow& leaving(const Edge& e) const {
        const size_t last = blocks_[e.from].last;
        return e.taken || !ends(ops_[last].form) ? after_[last] : before_[last];
    }

    // ---- Backward: what is needed ---------------------------------------------

    uint8_t completes(const Edge& e) const {        // flags that this edge must bring in order
        const Flow& f = leaving(e);
        return f.changed() & ~blocks_[e.to].in.changed() & blocks_[e.to].needed;
    }

    uint32_t flags_used(const Flow& f, uint8_t parts) {
        uint32_t live = 0;
        for (int k = 0; k < 3; ++k) {
            if (!(parts >> k & 1)) continue;
            if (f.source[k] == canonical) live |= flag_bit(k);
            else if (f.source[k] >= 0) again_ |= operands_.insert(size_t(f.source[k])).second;
        }
        return live;
    }
    uint32_t published(const Flow& f) { return f.regs | flags_used(f, f.changed()); }

    // A conditional instruction whose flag parts are complete before it must
    // leave them complete, on both ways: it publishes these itself.
    uint8_t publishes(size_t n) const {
        const Op& op = ops_[n];
        const Flow& f = before_[n];
        return op.conditional() && op.sets && !chooses(op, f) ? uint8_t(op.sets & ~f.changed()) : uint8_t(0);
    }

    void find_needs() {
        live_after_.assign(ops_.size(), 0);
        for (again_ = true; again_;) {
            again_ = false;
            for (size_t k = blocks_.size(); k-- > 0;) {
                Block& b = blocks_[k];
                uint8_t needed = 0;
                uint32_t live = 0, past = 0;
                if (goes_past(ops_[b.last]) && !inside(ops_[b.last].next | mode())) {
                    // On into code that is not part of this function.
                    needed = ALL;
                    if (ends(ops_[b.last].form)) past = published(before_[b.last]);
                    else live = published(after_[b.last]);
                }
                for (const Edge& e : edges_) {
                    if (e.from != k) continue;
                    const Block& to = blocks_[e.to];
                    needed |= e.loop ? uint8_t(ALL) : to.needed;
                    uint32_t l = to.live | flags_used(leaving(e), completes(e));
                    if (e.loop) l |= published(leaving(e));
                    (ends(ops_[b.last].form) && !e.taken ? past : live) |= l;
                }
                for (size_t n = b.last + 1; n-- > b.first;) {
                    const Op& op = ops_[n];
                    const Flow& from = before_[n];
                    live_after_[n] = live;
                    if (ends(op.form) || touches_memory(op.form)) {
                        // Only a jump inside the function hands nothing over.
                        const bool stays = op.form == Form::Goto && inside(op.target);
                        if (!stays) { live |= published(after_[n]); needed = ALL; }
                    } else if (!op.conditional()) needed &= uint8_t(~op.sets);
                    if (chooses(op, from) && operands_.contains(n))
                        again_ |= operands_.insert(size_t(from.source[0])).second;
                    const bool carry = op.passes && ((live_after_[n] & flag_bit(1)) || (publishes(n) & CARRY));
                    if (!op.conditional() || ends(op.form)) {
                        live &= ~uint32_t(op.writes);
                        for (int p = 0; p < 3; ++p) if (op.sets >> p & 1) live &= ~flag_bit(p);
                    }
                    live |= op.reads | flags_used(from, op.tests | (carry ? uint8_t(CARRY) : uint8_t(0)));
                    if (ends(op.form)) live |= past;
                }
                if (b.poll) { needed = ALL; live |= b.in.regs; }   // the poll publishes, and loads again
                if (live != b.live || needed != b.needed) { b.live = live; b.needed = needed; again_ = true; }
            }
        }
    }

    // ---- Text: values ------------------------------------------------------------

    string a(size_t n) const { return text("a_%08X", unsigned(ops_[n].pc)); }
    string b(size_t n) const { return text("b_%08X", unsigned(ops_[n].pc)); }
    // One part of the flags as a word.
    string word(const Flow& f, int part) const {
        if (f.source[part] < 0) { words_ |= uint8_t(1 << part); return part_name[part]; }
        const size_t n = size_t(f.source[part]);
        const bool sub = ops_[n].producer == FN_SUB;
        if (part == 0) return "(uint64_t)(" + a(n) + (sub ? " - " : " + ") + b(n) + ")";
        return string(sub ? "FN_SUB_" : "FN_ADD_") + (part == 1 ? "CARRY(" : "OVERFLOW(") + a(n) + ", " + b(n) + ")";
    }

    string condition(Cond cond, const Flow& f) const {
        const uint8_t parts = parts_of(cond);
        int one = unset;
        for (int k = 0; k < 3; ++k)
            if (parts >> k & 1) one = one == unset || one == f.source[k] ? f.source[k] : canonical;
        if (one >= 0) {
            const string x = a(size_t(one)), y = b(size_t(one)), s = "(int32_t)";
            if (ops_[size_t(one)].producer == FN_SUB) switch (cond) {
                case Cond::EQ: return x + " == " + y;
                case Cond::NE: return x + " != " + y;
                case Cond::CS: return x + " >= " + y;
                case Cond::CC: return x + " < " + y;
                case Cond::HI: return x + " > " + y;
                case Cond::LS: return x + " <= " + y;
                case Cond::GE: return s + x + " >= " + s + y;
                case Cond::LT: return s + x + " < " + s + y;
                case Cond::GT: return s + x + " > " + s + y;
                case Cond::LE: return s + x + " <= " + s + y;
                case Cond::MI: return s + "(" + x + " - " + y + ") < 0";
                case Cond::PL: return s + "(" + x + " - " + y + ") >= 0";
                default: break;
            } else switch (cond) {
                case Cond::EQ: return x + " + " + y + " == 0u";
                case Cond::NE: return x + " + " + y + " != 0u";
                case Cond::MI: return s + "(" + x + " + " + y + ") < 0";
                case Cond::PL: return s + "(" + x + " + " + y + ") >= 0";
                case Cond::CS: return x + " + " + y + " < " + x;
                case Cond::CC: return x + " + " + y + " >= " + x;
                default: break;
            }
        }
        const string z = "(uint32_t)" + word(f, 0) + " == 0u", n = "FN_N(" + word(f, 0) + ")",
                     c = "FN_C(" + word(f, 1) + ")", v = "(" + word(f, 2) + ") >> 31";
        switch (cond) {
            case Cond::EQ: return z;
            case Cond::NE: return "(uint32_t)" + word(f, 0) + " != 0u";
            case Cond::MI: return n + " != 0u";
            case Cond::PL: return n + " == 0u";
            case Cond::CS: return c + " != 0u";
            case Cond::CC: return c + " == 0u";
            case Cond::VS: return v + " != 0u";
            case Cond::VC: return v + " == 0u";
            case Cond::HI: return c + " != 0u && !(" + z + ")";
            case Cond::LS: return c + " == 0u || " + z;
            case Cond::GE: return n + " == " + v;
            case Cond::LT: return n + " != " + v;
            case Cond::GT: return n + " == " + v + " && !(" + z + ")";
            case Cond::LE: return n + " != " + v + " || " + z;
            default: return "1";
        }
    }

    string value(const Instr& i, unsigned r, bool late = false) const {
        return r == 15 ? address(i.pc + (thumb_ ? 4u : 8u) + (late ? 4u : 0u)) : reg(r);
    }

    struct Shifted { string value, carry; };
    Shifted shift(const string& x, const ShiftedRegister& s, const Flow& f) const {
        const string wide = "(uint64_t)" + x;
        const unsigned n = s.imm_or_rs;
        if (s.by_register) {
            const string by = "(" + reg(n) + " & 255u)", old = word(f, 1);
            switch (s.type) {
                case ShiftType::LSL: return {"fn_lsl_by(" + x + ", " + by + ")", "fn_lsl_carry(" + x + ", " + by + ", " + old + ")"};
                case ShiftType::LSR: return {"fn_lsr_by(" + x + ", " + by + ")", "fn_lsr_carry(" + x + ", " + by + ", " + old + ")"};
                case ShiftType::ASR: return {"fn_asr_by(" + x + ", " + by + ")", "fn_asr_carry(" + x + ", " + by + ", " + old + ")"};
                default: return {"fn_ror(" + x + ", " + by + ")", "fn_ror_carry(" + x + ", " + by + ", " + old + ")"};
            }
        }
        switch (s.type) {
            case ShiftType::LSL: return n ? Shifted{"(" + x + " << " + number(n) + ")", wide + " << " + number(n)} : Shifted{x, ""};
            case ShiftType::LSR: return n ? Shifted{"(" + x + " >> " + number(n) + ")", wide + " << " + number(33 - n)}
                                          : Shifted{"0u", wide + " << 1u"};
            case ShiftType::ASR: return {"fn_asr(" + x + ", " + number(n ? n : 31) + ")", wide + " << " + number(n ? 33 - n : 1)};
            case ShiftType::ROR: return {"fn_ror(" + x + ", " + number(n) + ")", wide + " << " + number(33 - n)};
            default: return {"(" + x + " >> 1u | FN_C(" + word(f, 1) + ") << 31u)", wide + " << 32u"};
        }
    }

    // ---- Text: state ---------------------------------------------------------------

    string complete_flags(const Flow& f, uint8_t parts) const {
        if (!parts) return "";
        string out;
        int one = unset;
        if (parts == ALL) for (int k : {2, 1, 0}) if (one < 0 && f.source[k] >= 0) one = f.source[k];
        string kinds[3];
        for (int k = 0; k < 3; ++k) {
            if (!(parts >> k & 1)) continue;
            const bool pair = one >= 0 && f.source[k] == one;
            kinds[k] = pair ? (ops_[size_t(one)].producer == FN_SUB ? "FN_SUB" : "FN_ADD") : "FN_WORD";
            if (!pair) out += string("cx->") + part_field[k] + " = " + word(f, k) + "; ";
        }
        if (one >= 0) out += "cx->flag_a = " + a(size_t(one)) + "; cx->flag_b = " + b(size_t(one)) + "; ";
        if (parts == ALL) return out + "FN_KINDS(" + kinds[0] + ", " + kinds[1] + ", " + kinds[2] + ");";
        for (int k = 0; k < 3; ++k) if (parts >> k & 1) out += text("cx->kind[%d] = FN_WORD; ", k);
        return out.substr(0, out.size() - 1);
    }
    string publish(const Flow& f, uint16_t regs, uint8_t flags) const {
        string out;
        for (unsigned r = 0; r < 15; ++r) if (regs >> r & 1) out += text("r[%u] = r%u; ", r, r);
        out += complete_flags(f, flags);
        if (!out.empty() && out.back() == ' ') out.pop_back();
        return out;
    }
    void put_state(Writer& w, const Flow& f) const {
        const string s = publish(f, f.regs, f.changed());
        if (!s.empty()) w.line(s);
    }
    void reload(Writer& w, uint32_t live) const {
        string out;
        for (unsigned r = 0; r < 15; ++r) if (live >> r & 1) out += text("r%u = r[%u]; ", r, r);
        words_ |= uint8_t(live >> 16 & 7u);
        if (live & flag_bit(0)) out += "nz = fn_nz(cx); ";
        if (live & flag_bit(1)) out += "c = fn_carry(cx); ";
        if (live & flag_bit(2)) out += "v = fn_overflow(cx); ";
        if (!out.empty()) w.line(out.substr(0, out.size() - 1));
    }

    // ---- Text: leaving -----------------------------------------------------------------

    std::vector<Callee> callees(Entry target) {
        auto found = in_.functions_at(target);
        for (const Callee& c : found) out_.callees.push_back(c);
        return found;
    }
    static string invoke(const string& symbol) { return symbol + "(r, cx, mem, 0u)"; }
    // Programs that share addresses offer several functions. The one whose bytes
    // are there has a code byte of 0.
    string call_text(Entry target, const string& where) {
        const auto found = callees(target);
        if (found.size() == 1) return invoke(found[0].symbol);
        string out;
        if (found.size() <= 4)
            for (const Callee& c : found) out += "cx->code[" + number(c.number) + "] == 0u ? " + invoke(c.symbol) + " : ";
        return out + "fn_call(r, cx, mem, " + where + ")";
    }
    void leave(Writer& w, Entry target) {
        const auto found = callees(target);
        const string to = address(target);
        if (found.size() == 1) { w.line("FN_TAIL(" + to + ", " + invoke(found[0].symbol) + ");"); return; }
        if (found.size() <= 4)
            for (const Callee& c : found)
                w.line("if (cx->code[" + number(c.number) + "] == 0u) FN_TAIL(" + to + ", " + invoke(c.symbol) + ");");
        w.line("return fn_jump(r, cx, mem, " + to + ");");
    }

    // The way to a block of this function. falls: the block's label comes next.
    void take(Writer& w, const Edge& e, bool falls) {
        const Flow& f = leaving(e);
        const Block& to = blocks_[e.to];
        const uint8_t now = completes(e);
        if (now) w.line(complete_flags(f, now));
        if (!e.loop) {
            if (!falls) w.line(w.to(label_of("L", to.pc)));
            return;
        }
        w.open("if (FN_UNLIKELY((cx->fuel -= " + text("%u", unsigned(to.cost)) + ") < 0)) {");
        const string s = publish(f, f.regs, f.changed() & ~now);
        if (!s.empty()) w.line(s);
        poll(w, to);
        reload(w, to.live);
        w.close();
        w.line(w.to(label_of("P", to.pc)));
    }
    void poll(Writer& w, const Block& to) const {
        const string pc = address(to.pc | mode());
        w.line("t = fn_poll(r, cx, mem, " + pc + ", " + number(to.cost) + ");");
        w.line("if (t != " + pc + ") return t;");
    }

    // ---- Text: instructions --------------------------------------------------------------

    bool wants(size_t n, int part) const {
        const bool yes = (live_after_[n] & flag_bit(part)) || (own_ >> part & 1);
        if (yes) words_ |= uint8_t(1 << part);
        return yes;
    }

    void operand_flags(Writer& w, size_t n) const {     // from the operands of instruction n
        Flow f;
        for (int& s : f.source) s = int(n);
        string out;
        for (int k = 0; k < 3; ++k) if (wants(n, k)) out += string(part_name[k]) + " = " + word(f, k) + "; ";
        if (!out.empty()) w.line(out.substr(0, out.size() - 1));
    }
    bool keeps_operands(size_t n) const {
        return operands_.contains(n) || wants(n, 0) || wants(n, 1) || wants(n, 2);
    }

    void set_operands(Writer& w, size_t n, const string& x, const string& y) {
        w.line(a(n) + " = " + x + "; " + b(n) + " = " + y + ";");
        declared_.insert(n);
    }

    // The value of a data-processing instruction goes to `to`; empty for a compare.
    void alu(Writer& w, size_t n, const string& to, const string& around) {
        const Op& op = ops_[n];
        const Instr& i = op.insn;
        const Flow& f = before_[n];
        const bool by_register = i.op2.kind == Op2::Kind::Shifted && i.op2.shifted.by_register;
        string x = value(i, i.rn, by_register && !thumb_);
        if (thumb_ && i.rn == 15 && i.op2.kind == Op2::Kind::Imm) x = address((i.pc + 4u) & ~3u);
        Shifted y{number(i.op2.imm_value), number(i.op2.imm_carry_out == 1 ? 1u : 0u)};
        if (i.op2.kind == Op2::Kind::Imm) {
            if (i.op2.imm_value > 9) y.value = hex(i.op2.imm_value);
            y.carry = i.op2.imm_carry_out == 1 ? "(uint64_t)1 << 32" : "0u";
        } else y = shift(value(i, i.op2.shifted.rm, by_register && !thumb_), i.op2.shifted, f);
        auto assign = [&](const string& s) {
            if (to.empty()) return;
            w.line(to + " = " + (around.empty() ? s : "(" + s + ")" + around) + ";");
        };
        switch (i.op) {
            case IrOp::ADD: case IrOp::CMN: case IrOp::SUB: case IrOp::CMP: case IrOp::RSB: {
                if (i.op == IrOp::RSB) std::swap(x, y.value);
                const string sign = i.op == IrOp::ADD || i.op == IrOp::CMN ? " + " : " - ";
                if (!op.sets || !keeps_operands(n)) { assign(x + sign + y.value); return; }
                set_operands(w, n, x, y.value);
                assign(a(n) + sign + b(n));
                operand_flags(w, n);
                return;
            }
            case IrOp::ADC: case IrOp::SBC: case IrOp::RSC: {
                if (i.op == IrOp::RSC) std::swap(x, y.value);
                const string carry = "FN_C(" + word(f, 1) + ")";
                if (!op.sets) {
                    assign(i.op == IrOp::ADC ? x + " + " + y.value + " + " + carry : x + " - " + y.value + " - 1u + " + carry);
                    return;
                }
                w.open("{");
                w.line("const uint32_t x = " + x + ", y = " + (i.op == IrOp::ADC ? "" : "~") + "(" + y.value + ");");
                w.line("const uint64_t s = (uint64_t)x + y + " + carry + ";");
                assign("(uint32_t)s");
                if (wants(n, 0)) w.line("nz = (uint32_t)s;");
                if (wants(n, 1)) w.line("c = s;");
                if (wants(n, 2)) w.line("v = ~(x ^ y) & (x ^ (uint32_t)s);");
                w.close();
                return;
            }
            default: break;
        }
        string result;
        switch (i.op) {
            case IrOp::AND: case IrOp::TST: result = x + " & "; break;
            case IrOp::EOR: case IrOp::TEQ: result = x + " ^ "; break;
            case IrOp::ORR: result = x + " | "; break;
            case IrOp::BIC: result = x + " & ~"; break;
            case IrOp::MVN: result = "~"; break;
            default: break;
        }
        const bool carry = (op.sets & CARRY) && wants(n, 1), zero = op.sets && wants(n, 0);
        if (!carry && !zero) { assign(result + y.value); return; }
        // The result first: it may need the old carry, and the new carry the old operand.
        w.open("{");
        w.line("const uint32_t s = " + result + y.value + ";");
        if (carry) w.line("c = " + y.carry + ";");
        if (zero) w.line("nz = s;");
        assign("s");
        w.close();
    }

    void multiply(Writer& w, size_t n) {
        const Instr& i = ops_[n].insn;
        const string d = reg(i.rd), rn = reg(i.rn), rm = reg(i.rm), rs = reg(i.rs), s32 = "(int32_t)";
        auto half = [](const string& r, bool top) { return (top ? "FN_HIGH(" : "FN_LOW(") + r + ")"; };
        const string xy = half(rm, i.mul_x_top) + " * " + half(rs, i.mul_y_top);
        const string wide = "(int64_t)" + s32 + rm + " * " + half(rs, i.mul_y_top);
        const string both = "((uint64_t)" + d + " << 32 | " + rn + ")";
        auto split = [&](const string& s) {
            w.open("{");
            w.line("const uint64_t s = " + s + ";");
            w.line(rn + " = (uint32_t)s; " + d + " = (uint32_t)(s >> 32);");
            if (ops_[n].sets && wants(n, 0)) w.line("nz = (s >> 63 << 63) | (uint64_t)(s != 0u);");
            w.close();
        };
        switch (i.op) {
            case IrOp::MUL: case IrOp::MLA:
                w.line(d + " = " + rm + " * " + rs + (i.op == IrOp::MLA ? " + " + rn : "") + ";");
                if (ops_[n].sets && wants(n, 0)) w.line("nz = " + d + ";");
                break;
            case IrOp::UMULL: split("(uint64_t)" + rm + " * " + rs); break;
            case IrOp::UMLAL: split(both + " + (uint64_t)" + rm + " * " + rs); break;
            case IrOp::SMULL: split("(uint64_t)((int64_t)" + s32 + rm + " * " + s32 + rs + ")"); break;
            case IrOp::SMLAL: split(both + " + (uint64_t)((int64_t)" + s32 + rm + " * " + s32 + rs + ")"); break;
            case IrOp::SMLALxy: split(both + " + (uint64_t)(int64_t)(" + xy + ")"); break;
            case IrOp::CLZ: w.line(d + " = fn_clz(" + rm + ");"); break;
            case IrOp::QADD: case IrOp::QSUB: case IrOp::QDADD: case IrOp::QDSUB: {
                const bool twice = i.op == IrOp::QDADD || i.op == IrOp::QDSUB;
                const string right = twice ? "fn_saturate(cx, (int64_t)" + s32 + rn + " * 2)" : s32 + rn;
                w.line(d + " = (uint32_t)fn_saturate(cx, (int64_t)" + s32 + rm +
                       (i.op == IrOp::QADD || i.op == IrOp::QDADD ? " + " : " - ") + right + ");");
                break;
            }
            case IrOp::SMULxy: w.line(d + " = (uint32_t)(" + xy + ");"); break;
            case IrOp::SMLAxy: w.line(d + " = fn_sticky(cx, (int64_t)(" + xy + ") + " + s32 + rn + ");"); break;
            case IrOp::SMULWy: w.line(d + " = (uint32_t)((" + wide + ") >> 16);"); break;
            default: w.line(d + " = fn_sticky(cx, ((" + wide + ") >> 16) + " + s32 + rn + ");"); break;
        }
    }

    // After an access that asks for it. The state is that after the instruction.
    void attend(Writer& w, size_t n, const string& asked, const string& next, const string& before = "") {
        w.open(before + "if (FN_UNLIKELY(" + asked + ")) {");
        put_state(w, after_[n]);
        w.line("site = " + next + ";");
        w.line(w.to("attend"));
        w.close();
        uses_site_ = true;
    }
    uint32_t rest(size_t n) const {
        uint32_t cost = 0;
        for (size_t k = n + 1; k < ops_.size() && k <= blocks_[block_of(n)].last; ++k) cost += ops_[k].cost;
        return cost;
    }
    size_t block_of(size_t n) const {
        size_t k = blocks_.size() - 1;
        while (blocks_[k].first > n) --k;
        return k;
    }
    string here(size_t n) const { return pack(ops_[n].pc | mode(), rest(n)); }
    string following(size_t n) const { return pack(ops_[n].next | mode(), rest(n)); }

    string offset(const armv4t::MemAddress& m, const Flow& f) const {
        return m.by_register ? shift(reg(m.reg_offset.rm), m.reg_offset, f).value : hex(m.imm_offset);
    }
    // Declares a, the address, and brings the base register up to date.
    void address_of(Writer& w, const Instr& i, const Flow& f, bool aligned, bool keep_base) {
        const auto& m = i.mem;
        const string base = m.rn == 15 ? address(memory_base(i)) : reg(m.rn);
        const bool moves = m.by_register || m.imm_offset;
        const string sum = moves ? base + (m.add ? " + " : " - ") + offset(m, f) : base;
        const string from = m.pre_indexed ? sum : base;
        if (m.writeback && !keep_base && aligned) {
            w.line("const uint32_t x = " + sum + ";");
            w.line("const uint32_t a = " + (m.pre_indexed ? string("x") : base) + " & ~3u;");
            w.line(base + " = x;");
            return;
        }
        w.line("const uint32_t a = " + (aligned ? "(" + from + ") & ~3u" : from) + ";");
        if (m.writeback && !keep_base) w.line(base + " = " + (m.pre_indexed ? string("a") : sum) + ";");
    }

    // One register from memory. It goes to `to`; next is where control goes on.
    void load(Writer& w, size_t n, const string& to, const string& next) {
        const Instr& i = ops_[n].insn;
        const char* type = "FN_U32";
        string direct = "FN_RD32(p, a)";
        unsigned size = 4;
        switch (i.op) {
            case IrOp::LDRB: type = "FN_U8"; direct = "FN_RD8(p, a)"; size = 1; break;
            case IrOp::LDRSB: type = "FN_S8"; direct = "(uint32_t)(int32_t)(int8_t)FN_RD8(p, a)"; size = 1; break;
            case IrOp::LDRH: type = "FN_U16"; direct = "FN_RD16(p, a)"; size = 2; break;
            case IrOp::LDRSH: type = "FN_S16"; direct = "(uint32_t)(int32_t)(int16_t)FN_RD16(p, a)"; size = 2; break;
            default: break;
        }
        auto lands = [&](const string& s) {
            if (to != "t" || in_.arch == Arch::V5TE) return s;
            return thumb_ ? s + " | 1u" : s + " & ~3u";
        };
        w.open("{");
        address_of(w, i, before_[n], false, i.mem.rn == i.rd);
        w.line("const uintptr_t p = FN_READ_PAGE(a);");
        w.line("if (FN_LIKELY(FN_DIRECT(p, a, " + number(size) + "))) " + to + " = " + lands(direct) + ";");
        w.open("else {");
        w.line("const uint64_t q = fn_load_slow(cx, a, " + string(type) + ", " + here(n) + ");");
        w.line(to + " = " + lands("(uint32_t)q") + ";");
        attend(w, n, "q >> 32", next);
        w.close();
        w.close();
    }

    void store(Writer& w, size_t n) {
        const Instr& i = ops_[n].insn;
        const unsigned size = i.op == IrOp::STRB ? 1 : i.op == IrOp::STRH ? 2 : 4;
        const char* type = size == 1 ? "FN_U8" : size == 2 ? "FN_U16" : "FN_U32";
        string from = i.rd == 15 ? address(i.pc + 12u) : reg(i.rd);
        w.open("{");
        if (i.mem.writeback && i.rd == i.mem.rn) { w.line("const uint32_t y = " + from + ";"); from = "y"; }
        address_of(w, i, before_[n], false, false);
        w.line("const uintptr_t p = FN_WRITE_PAGE(a);");
        w.line("if (FN_LIKELY(FN_DIRECT(p, a, " + number(size) + "))) FN_WR" + text("%u", size * 8) + "(p, a, " + from + ");");
        attend(w, n, "fn_store_slow(cx, a, " + string(type) + ", " + from + ", " + here(n) + ")", following(n), "else ");
        w.close();
    }

    void two(Writer& w, size_t n) {
        const Op& op = ops_[n];
        const Instr& i = op.insn;
        const bool is_load = op.form == Form::LoadTwo;
        const string first = reg(i.rd), second = reg(i.rd + 1u), at = here(n);
        w.open("{");
        // Both registers are read or written after the base, which is neither.
        address_of(w, i, before_[n], true, false);
        w.line(string("const uintptr_t p = ") + (is_load ? "FN_READ_PAGE(a);" : "FN_WRITE_PAGE(a);"));
        if (is_load) w.line("if (FN_LIKELY(FN_SPAN(p, a, 8u))) { " + first + " = FN_RD32(p, a); " + second + " = FN_RD32_AT(p, a, 4u); }");
        else w.line("if (FN_LIKELY(FN_SPAN(p, a, 8u))) { FN_WR32(p, a, " + first + "); FN_WR32_AT(p, a, 4u, " + second + "); }");
        w.open("else {");
        if (is_load) {
            w.line("const uint64_t q = fn_load_slow(cx, a, FN_U32, " + at + "), s = fn_load_slow(cx, a + 4u, FN_U32, " + at + ");");
            w.line(first + " = (uint32_t)q; " + second + " = (uint32_t)s;");
            attend(w, n, "(q | s) >> 32", following(n));
        } else {
            w.line("uint32_t q = fn_store_slow(cx, a, FN_U32, " + first + ", " + at + ");");
            w.line("q |= fn_store_slow(cx, a + 4u, FN_U32, " + second + ", " + at + ");");
            attend(w, n, "q", following(n));
        }
        w.close();
        w.close();
    }

    void many(Writer& w, size_t n, const string& next) {
        const Instr& i = ops_[n].insn;
        const auto& m = i.block;
        const bool is_load = i.op == IrOp::LDM;
        const uint32_t size = 4u * unsigned(std::popcount(m.reg_list));
        const string base = reg(m.rn), listed = hex(m.reg_list);
        const bool has_base = m.reg_list >> m.rn & 1;
        const bool lowest = has_base && !(m.reg_list & ((1u << m.rn) - 1u));
        const bool moves = m.writeback && !(is_load && has_base);
        string from = base;
        if (m.add) { if (m.pre_indexed) from = base + " + 4u"; }
        else from = base + " - " + number(m.pre_indexed ? size : size - 4u);
        w.open("{");
        w.line("const uint32_t a = " + (from == base ? base : "(" + from + ")") + " & ~3u;");
        w.line(string("const uintptr_t p = ") + (is_load ? "FN_READ_PAGE(a);" : "FN_WRITE_PAGE(a);"));
        // A base that is stored as well: as it was when it is the first one, else
        // as it will be.
        if (!is_load && has_base && moves && lowest) w.line("const uint32_t y = " + base + ";");
        if (moves) w.line(base + (m.add ? " += " : " -= ") + number(size) + ";");
        std::vector<string> fast, slow;
        uint32_t at = 0;
        for (unsigned r = 0; r < 16; ++r) {
            if (!(m.reg_list >> r & 1)) continue;
            const string where = at ? "_AT(p, a, " + number(at) : "(p, a";
            at += 4;
            if (is_load) {
                const string to = r == 15 ? "t" : reg(r);
                auto lands = [&](const string& s) {
                    if (r != 15 || in_.arch == Arch::V5TE) return s;
                    return thumb_ ? s + " | 1u" : s + " & ~3u";
                };
                fast.push_back(to + " = " + lands("FN_RD32" + where + ")") + ";");
                slow.push_back(to + " = " + lands(text("r[%u]", r)) + ";");
            } else {
                const string v = r == 15 ? address(i.pc + 12u) : r == m.rn && lowest && moves ? string("y") : reg(r);
                fast.push_back("FN_WR32" + where + ", " + v + ");");
                slow.push_back(text("r[%u] = ", r) + v + ";");
            }
        }
        auto lines = [&](const std::vector<string>& all) {
            string out;
            for (const string& s : all) {
                if (out.size() + s.size() > 100) { w.line(out); out.clear(); }
                out += (out.empty() ? "" : " ") + s;
            }
            w.line(out);
        };
        w.open("if (FN_LIKELY(FN_SPAN(p, a, " + number(size) + "))) {");
        lines(fast);
        w.middle("} else {");
        const string args = "(r, cx, a, " + listed + ", " + here(n) + ")";
        if (is_load) {
            w.line("const uint32_t q = fn_load_many" + args + ";");
            lines(slow);
            attend(w, n, "q", next);
        } else {
            lines(slow);
            attend(w, n, "fn_store_many" + args, next);
        }
        w.close();
        w.close();
    }

    void swap(Writer& w, size_t n) {
        const Instr& i = ops_[n].insn;
        const bool byte = i.op == IrOp::SWPB;
        const string type = byte ? "FN_U8" : "FN_U32", size = byte ? "8" : "32", at = here(n);
        w.open("{");
        w.line("const uint32_t a = " + reg(i.rn) + ", y = " + reg(i.rm) + ";");
        w.line("const uintptr_t p = FN_READ_PAGE(a), o = FN_WRITE_PAGE(a);");
        w.line("if (FN_LIKELY(p != 0u && FN_DIRECT(o, a, " + string(byte ? "1u" : "4u") + "))) { " + reg(i.rd) + " = FN_RD" + size +
               "(p, a); FN_WR" + size + "(o, a, y); }");
        w.open("else {");
        w.line("const uint64_t q = fn_load_slow(cx, a, " + type + ", " + at + ");");
        w.line("const uint32_t s = fn_store_slow(cx, a, " + type + ", y, " + at + ");");
        w.line(reg(i.rd) + " = (uint32_t)q;");
        attend(w, n, "(uint32_t)(q >> 32) | s", following(n));
        w.close();
        w.close();
    }

    // An instruction after which control goes on in the same block.
    void plain(Writer& w, size_t n) {
        const Op& op = ops_[n];
        const Instr& i = op.insn;
        const Flow& f = before_[n];
        const uint8_t now = own_ = publishes(n);
        switch (op.form) {
            case Form::Nothing: break;
            case Form::Constant: w.line(reg(op.insn.op == IrOp::BL_prefix ? 14 : i.rd) + " = " + address(op.value) + ";"); break;
            case Form::Alu: alu(w, n, op.writes ? reg(i.rd) : "", ""); break;
            case Form::Multiply: multiply(w, n); break;
            case Form::Load: load(w, n, reg(i.rd), following(n)); break;
            case Form::Store: store(w, n); break;
            case Form::LoadTwo: case Form::StoreTwo: two(w, n); break;
            case Form::LoadMany: case Form::StoreMany: many(w, n, following(n)); break;
            case Form::Swap: swap(w, n); break;
            case Form::ReadStatus:
                w.line(reg(i.rd) + " = (*cx->status & FN_STATUS_KEPT) | FN_N(" + word(f, 0) + ") << 31 | (uint32_t)((uint32_t)" +
                       word(f, 0) + " == 0u) << 30 | FN_C(" + word(f, 1) + ") << 29 | (" + word(f, 2) + ") >> 31 << 28;");
                break;
            case Form::WriteFlags: {
                const string x = i.op2.kind == Op2::Kind::Imm ? hex(i.op2.imm_value) : reg(i.op2.shifted.rm);
                w.line("*cx->status = (*cx->status & ~FN_STATUS_Q) | (" + x + " & FN_STATUS_Q);");
                if (wants(n, 0)) w.line("nz = FN_NZ_OF(" + x + ");");
                if (wants(n, 1)) w.line("c = FN_CARRY_OF(" + x + ");");
                if (wants(n, 2)) w.line("v = FN_OVERFLOW_OF(" + x + ");");
                break;
            }
            default: fail(op.pc, "not a plain instruction");
        }
        if (now) {
            Flow done;
            for (int& s : done.source) s = canonical;
            w.line(complete_flags(done, now));
        }
        own_ = 0;
    }

    // Where control goes when the callee came back, or a single step is done.
    // Returns true when the next block follows directly.
    bool resume(Writer& w, size_t n, Entry back, bool by_hand) {
        w.line("if (FN_UNLIKELY(t != " + address(back) + ")) return t;");
        if (!inside(back)) {
            if (by_hand) leave(w, back);
            else w.line("return t;");
            return false;
        }
        const Block& to = blocks_[block_at_.at(back & ~1u)];
        if (!to.back || !to.index) fail(back, "a place where control comes back has no entry");
        if (to.first == n + 1) return true;
        w.line(w.to(label_of("E", to.pc)));
        return false;
    }

    // The value of the program counter, into t.
    void compute(Writer& w, size_t n) {
        const Op& op = ops_[n];
        const Instr& i = op.insn;
        const string next = "(uint64_t)t << 32";
        switch (i.op) {
            case IrOp::BX: case IrOp::BLX_reg: w.line("t = " + value(i, i.rm) + ";"); break;
            case IrOp::BL_suffix:
                w.line("t = (r14 + " + hex(i.swi_imm) + ")" + (i.branch_exchange ? " & ~3u;" : " | 1u;"));
                break;
            case IrOp::LDR: load(w, n, "t", next); break;
            case IrOp::LDM: many(w, n, next); break;
            default: alu(w, n, "t", thumb_ ? " | 1u" : " & ~3u"); break;
        }
        if (op.writes >> 14 & 1 && (i.op == IrOp::BLX_reg || i.op == IrOp::BL_suffix)) w.line("r14 = " + address(op.next | mode()) + ";");
    }

    // The last instruction of a block, when it is one that leaves. Returns true
    // when what it does ends at the entry of the next block.
    bool last(Writer& w, size_t k, size_t n) {
        const Op& op = ops_[n];
        const Instr& i = op.insn;
        const string args = "(r, cx, mem, ", here_pc = address(op.pc | mode()), next = address(op.next | mode());
        switch (op.form) {
            case Form::Goto: {
                if (inside(op.target)) { take(w, *edge(k, block_at_.at(op.target & ~1u), true), false); return false; }
                put_state(w, after_[n]);
                leave(w, op.target);
                return false;
            }
            case Form::Call: {
                const bool by_hand = !(op.writes >> 14 & 1);
                if (!by_hand) w.line("r14 = " + address(op.back) + ";");
                put_state(w, after_[n]);
                w.line("FN_CALL(" + address(op.target) + ", " + call_text(op.target, address(op.target)) + ");");
                return resume(w, n, op.back, by_hand);
            }
            case Form::Computed: {
                compute(w, n);
                if (op.role == Kind::Return) {
                    put_state(w, after_[n]);
                    w.line("return t;");
                    return false;
                }
                if (op.role == Kind::CallAny) {
                    put_state(w, after_[n]);
                    string call = "fn_call(r, cx, mem, t)";
                    if (op.targets.size() == 1) call = "t == " + address(op.targets[0]) + " ? " + call_text(op.targets[0], "t") + " : " + call;
                    w.line("FN_CALL(t, " + call + ");");
                    return resume(w, n, op.back, !(op.writes >> 14 & 1));
                }
                jump(w, k, n);
                return false;
            }
            case Form::Swi:
                put_state(w, after_[n]);
                w.line("t = fn_swi" + args + here_pc + ", " + next + ");");
                break;
            case Form::Status:
                put_state(w, after_[n]);
                w.line("t = fn_set_status" + args + (i.op2.kind == Op2::Kind::Imm ? hex(i.op2.imm_value) : reg(i.op2.shifted.rm)) + ", " +
                       number(i.psr.mask) + ", " + next + ");");
                break;
            case Form::Coprocessor: {
                put_state(w, after_[n]);
                const auto& p = i.coproc;
                w.line("t = fn_coprocessor" + args + text("FN_COPROCESSOR(%s, %u, %u, %u, %u, %u, %u), ", p.load ? "FN_MRC" : "FN_MCR",
                       unsigned(p.cp_num), unsigned(p.op1), unsigned(p.crn), unsigned(p.crm), unsigned(p.op2), unsigned(i.rd)) + next + ");");
                break;
            }
            default:
                put_state(w, after_[n]);
                w.line("t = fn_step" + args + here_pc + ");");
                break;
        }
        return resume(w, n, op.next | mode(), false);
    }

    // A jump with a table. The switch is on the address, so it is right for any
    // value, whatever is known about it.
    void jump(Writer& w, size_t k, size_t n) {
        const Op& op = ops_[n];
        auto arrive = [&](Entry to) {
            if (inside(to)) { take(w, *edge(k, block_at_.at(to & ~1u), true), false); return; }
            put_state(w, after_[n]);
            leave(w, to);
        };
        if (op.targets.size() == 1) {
            w.open("if (t == " + address(op.targets[0]) + ") {");
            arrive(op.targets[0]);
            w.close();
        } else if (!op.targets.empty()) {
            uint32_t step = 0;
            for (Entry to : op.targets) step = std::gcd(step, to - op.targets[0]);
            const unsigned low = unsigned(std::countr_zero(step));
            w.line("switch (fn_ror(t - " + address(op.targets[0]) + ", " + number(low) + ")) {");
            for (Entry to : op.targets) {
                w.open("case " + number((to - op.targets[0]) >> low) + ": {");
                arrive(to);
                w.close();
            }
            w.line("default: break;");
            w.line("}");
        }
        put_state(w, after_[n]);
        w.line("return fn_jump(r, cx, mem, t);");
    }

    // ---- Text: the whole ----------------------------------------------------------------

    void entry_part(Writer& w, const Block& b) {
        w.label(label_of("E", b.pc));
        w.open("if (FN_UNLIKELY((cx->fuel -= " + text("%u", unsigned(b.cost)) + ") < 0)) {");
        poll(w, b);
        w.close();
        reload(w, b.live);
    }

    void write() {
        Writer w;
        const size_t start = block_at_.at(f_.start & ~1u);
        const string index = number(in_.number);
        w.line("if (FN_UNLIKELY(entry != 0u)) " + w.to("enter"));
        w.line("if (FN_UNLIKELY(cx->code[" + index + "] != 0u)) return fn_enter(r, cx, mem, " + index + ");");
        // How control gets from the text so far to the next block.
        enum { Not, Entry_, Label_ } falls = Entry_;
        if (start != 0) { w.line(w.to(label_of("E", blocks_[start].pc))); falls = Not; }
        for (size_t k = 0; k < blocks_.size(); ++k) {
            const Block& b = blocks_[k];
            const string at_label = label_of("L", b.pc), after_label = label_of("P", b.pc);
            if (b.back) {
                if (falls == Label_) w.line(w.to(at_label));
                entry_part(w, b);
                if (b.labelled) w.line(w.to(after_label));
            }
            if (b.labelled || !b.back) {
                w.label(at_label);
                if (b.poll) {
                    w.open("if (FN_UNLIKELY((cx->fuel -= " + text("%u", unsigned(b.cost)) + ") < 0)) {");
                    const string s = publish(b.in, b.in.regs, 0);
                    if (!s.empty()) w.line(s);
                    poll(w, b);
                    reload(w, b.live);
                    w.close();
                } else w.line("cx->fuel -= " + text("%u", unsigned(b.cost)) + ";");
            }
            w.label(after_label);
            falls = Not;
            size_t n = b.first;
            const bool leaves = ends(ops_[b.last].form);
            const size_t stop = leaves ? b.last : b.last + 1;
            while (n < stop) n = straight(w, n, stop);
            const Edge* past = k + 1 < blocks_.size() ? edge(k, k + 1, false) : nullptr;
            const bool next_is_back = k + 1 < blocks_.size() && blocks_[k + 1].back;
            if (leaves) {
                const Op& op = ops_[b.last];
                if (!op.conditional()) {
                    if (last(w, k, b.last)) falls = Entry_;
                    continue;
                }
                const uint32_t less = op.cost - op.skipped;
                const string when = condition(op.insn.cond, before_[b.last]);
                if (past && next_is_back) {
                    // The next block is where this call comes back. Not to call is
                    // the other way into it.
                    w.open("if (!(" + when + ")) {");
                    if (less) w.line("cx->fuel += " + text("%d", int(less)) + ";");
                    take(w, *past, false);
                    w.close();
                    if (last(w, k, b.last)) falls = Entry_;
                    continue;
                }
                w.open("if (" + when + ") {");
                if (last(w, k, b.last)) fail(op.pc, "comes back to a block that is no entry");
                w.close();
                if (less) w.line("cx->fuel += " + text("%d", int(less)) + ";");
            }
            if (past) { take(w, *past, true); if (!past->loop) falls = Label_; continue; }
            // The code goes on where this function does not.
            const Flow& f = leaves ? before_[b.last] : after_[b.last];
            put_state(w, f);
            leave(w, ops_[b.last].next | mode());
        }
        if (w.wants("attend")) {
            w.label("attend");
            w.line("t = fn_attend(r, cx, mem, site, " + index + ");");
            w.line("entry = cx->again;");
            w.line("if (entry == 0u) return t;");
        }
        w.label("enter");
        w.line("switch (entry) {");
        for (const Block& b : blocks_) {
            if (!b.entered()) continue;
            w.open("case " + number(b.index) + ": {");
            if (!b.back) reload(w, b.live);
            w.line(w.to(label_of(b.back ? "E" : "L", b.pc)));
            w.close();
        }
        w.line("default: return fn_lost(cx, " + index + ", entry);");
        w.line("}");
        finish(w);
    }

    // Instructions that go on, from n; those with the same condition together.
    size_t straight(Writer& w, size_t n, size_t stop) {
        const Op& op = ops_[n];
        if (!op.conditional()) { plain(w, n); return n + 1; }
        size_t end = n + 1;
        if (!op.sets) while (end < stop && ops_[end].insn.cond == op.insn.cond && !chooses(ops_[end], before_[end])) {
            ++end;
            if (ops_[end - 1].sets) break;
        }
        const Flow& f = before_[n];
        if (chooses(op, f) && keeps_operands(n)) {
            const size_t from = size_t(f.source[0]);
            set_operands(w, n, a(from), b(from));
        }
        uint32_t less = 0;
        for (size_t k = n; k < end; ++k) less += ops_[k].cost - ops_[k].skipped;
        w.open("if (" + condition(op.insn.cond, f) + ") {");
        for (size_t k = n; k < end; ++k) plain(w, k);
        if (less) { w.middle("} else {"); w.line("cx->fuel += " + text("%d", int(less)) + ";"); }
        w.close();
        return end;
    }

    void finish(const Writer& w) {
        const string body = w.str();
        string head = "/* " + in_.title + " */\nuint32_t FN_ABI " + in_.symbol +
                      "(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)\n{\n";
        uint32_t regs = 0;
        for (const Op& op : ops_) regs |= op.reads | op.writes;
        string names;
        auto declare = [&](const string& type) {
            if (!names.empty()) head += "    " + type + " " + names + ";\n";
            names.clear();
        };
        auto name = [&](const string& s) { names += (names.empty() ? "" : ", ") + s; };
        name("t");
        for (unsigned r = 0; r < 15; ++r) if (regs >> r & 1) name(reg(r));
        if (words_ & OVER) name("v");
        declare("uint32_t");
        if (words_ & NZ) name("nz");
        if (words_ & CARRY) name("c");
        if (uses_site_) name("site");
        declare("uint64_t");
        for (size_t n : declared_) {
            if (names.size() > 90) declare("uint32_t");
            name(a(n));
            name(b(n));
        }
        declare("uint32_t");
        out_.text = head + body + "}\n";
        std::vector<Range> all = f_.code;
        all.insert(all.end(), literals_.begin(), literals_.end());
        std::sort(all.begin(), all.end());
        for (const Range& r : all) {
            if (!out_.identity.empty() && r.first <= out_.identity.back().second)
                out_.identity.back().second = std::max(out_.identity.back().second, r.second);
            else out_.identity.push_back(r);
        }
    }

    const BodyInput& in_;
    const Function& f_;
    const bool thumb_;
    std::vector<Op> ops_;
    std::map<uint32_t, size_t> at_;             // instruction at an address
    std::vector<Range> literals_;
    std::vector<Block> blocks_;
    std::map<uint32_t, size_t> block_at_;
    std::vector<Edge> edges_;
    std::vector<Flow> before_, after_;          // per instruction
    std::vector<uint32_t> live_after_;
    std::set<size_t> operands_;                 // compares whose operands somebody asks for
    bool again_ = false;
    uint8_t own_ = 0;                           // flag parts that the current instruction completes at once
    mutable uint8_t words_ = 0;                 // flag words that the text uses
    std::set<size_t> declared_;                 // operands that the text uses
    bool uses_site_ = false;
    EmittedBody out_;
};

}  // namespace

EmittedBody emit_body(const BodyInput& input) { return Body(input).run(); }

}  // namespace arm_function
