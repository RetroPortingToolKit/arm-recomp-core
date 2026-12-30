// The cost policy hook of the armv5te_nds code generator: the constant default,
// and the order in which a consumer's policy is asked.
#include "arm_codegen.h"
#include "arm_decode.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const char* what, const std::string& text) {
    if (ok) return;
    ++failures;
    std::fprintf(stderr, "FAIL: %s\n%s\n", what, text.c_str());
}

size_t count(const std::string& text, const std::string& part) {
    size_t n = 0;
    for (size_t at = text.find(part); at != std::string::npos;
         at = text.find(part, at + part.size()))
        ++n;
    return n;
}

struct Recorder : arm_recomp::CostPolicy {
    mutable std::vector<std::string> calls;
    std::string note(std::string call) const {
        calls.push_back(std::move(call));
        return {};
    }
    std::string open(const armv4t::Instr&, uint32_t,
                     const std::string&) const override {
        return note("open");
    }
    std::string execute(const armv4t::Instr&, uint32_t,
                        const std::string&) const override {
        return note("execute");
    }
    std::string transfer(const armv4t::Instr&, uint32_t,
                         const arm_recomp::CostTransfer& t,
                         const std::string&) const override {
        return note((t.sequential ? "S" : "N") + std::to_string(t.bytes));
    }
    std::string multiply(const armv4t::Instr&, uint32_t,
                         const std::string&) const override {
        return note("multiply");
    }
    std::string settle(const armv4t::Instr&, uint32_t,
                       const std::string&) const override {
        return note("settle");
    }
    std::string total(const armv4t::Instr&, uint32_t,
                      arm_recomp::CostExit exit,
                      const std::string& target) const override {
        note("total" + std::to_string(static_cast<int>(exit)) +
             (target.empty() ? "" : "+target"));
        return "TOTAL";
    }
    std::string unopened(const armv4t::Instr&, uint32_t, arm_recomp::CostExit,
                         const std::string&) const override {
        note("unopened");
        return "UNOPENED";
    }
};

armv4t::Instr decode(uint32_t word) {
    return armv4t::ArmDecoder::decode(word, 0x1000u);
}

std::string emit(uint32_t word, const armv4t::CodegenCtx& ctx) {
    bool missing = false;
    const std::string text =
        armv4t::ArmCodegen::emit_instr(decode(word), ctx, &missing);
    check(!missing, "instruction is lowered", text);
    return text;
}

void expect_calls(uint32_t word, const std::vector<std::string>& expected,
                  const char* what) {
    Recorder policy;
    armv4t::CodegenCtx ctx;
    ctx.cost = &policy;
    const std::string text = emit(word, ctx);
    std::string got;
    for (const auto& call : policy.calls) got += call + " ";
    check(policy.calls == expected, what, got + "\n" + text);
}

}  // namespace

int main() {
    const armv4t::CodegenCtx plain;

    // Default: one cycle, on the executed and on the condition-failed path.
    std::string text = emit(0x02810001u, plain);  // ADDEQ r0, r1, #1
    check(count(text, "uint32_t _cost_00001000 = 1u;") == 1 &&
              count(text, "runtime_tick(_cost_00001000);") == 1 &&
              count(text, "runtime_tick(") == 1,
          "default charges one cycle once", text);
    text = emit(0xE8BD8010u, plain);  // LDMIA sp!, {r4, pc}
    check(count(text, "runtime_tick(_cost_00001000);") ==
              count(text, "runtime_tick("),
          "default ignores transfers and refills", text);
    text = emit(0xEB000010u, plain);  // BL
    check(text.find("runtime_tick(_cost_00001000);") <
              text.find("_cost_00001000 = 0u;"),
          "default settles a call after its charge", text);

    // An inlined leaf: the BL, one body instruction and the terminating BX,
    // which has no account of its own, each cost one cycle.
    armv4t::InlineLeaf leaf;
    leaf.body = {armv4t::ArmDecoder::decode(0xE2800001u, 0x1048u)};
    leaf.addr = 0x1048u;
    leaf.terminator_pc = 0x104Cu;
    leaf.owner_symbol = "leaf";
    const std::unordered_map<uint64_t, armv4t::InlineLeaf> leaves{
        {uint64_t{0x1048u} << 1, leaf}};
    armv4t::CodegenCtx inlining;
    inlining.inline_leaves = &leaves;
    unsigned sites = 0;
    inlining.inline_leaf_sites = &sites;
    text = emit(0xEB000010u, inlining);
    check(sites == 1 && count(text, "runtime_tick(_cost_00001048);") == 1 &&
              count(text, "runtime_tick(1u);") == 1,
          "default charges an inlined leaf's terminator", text);

    expect_calls(0xE2810001u, {"open", "execute", "total0"}, "ADD");
    expect_calls(0xE0010392u, {"open", "execute", "multiply", "total0"}, "MUL");
    expect_calls(0xE5D10000u, {"open", "execute", "N1", "total0"}, "LDRB");
    expect_calls(0xE8B10007u, {"open", "execute", "N4", "S4", "S4", "total0"},
                 "LDM");
    expect_calls(0xE1020091u, {"open", "execute", "N4", "N4", "total0"}, "SWP");
    expect_calls(0xE1C100D0u, {"open", "execute", "N4", "S4", "total0"},
                 "LDRD");
    expect_calls(0xE1A0F001u, {"open", "execute", "total2+target", "total0"},
                 "MOV pc");
    expect_calls(0xE12FFF11u, {"open", "execute", "total1+target", "total0"},
                 "BX");
    expect_calls(0xE12FFF31u,
                 {"open", "execute", "total1+target", "settle", "total0"},
                 "BLX");
    if (failures == 0) std::puts("cost_policy_test: ok");
    return failures != 0;
}
