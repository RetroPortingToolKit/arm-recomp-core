# SPDX-License-Identifier: MIT
"""tools/lint_function_c.py: nothing to say about good text, and a finding for each way to spoil it."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

GOOD = """/* main 00001000 ARM */
uint32_t FN_ABI fn_main_00001000(uint32_t* r, FnContext* cx, const FnPage* mem, uint32_t entry)
{
    uint32_t t, r0, r1;
    uint64_t nz;
    if (FN_UNLIKELY(cx->code[0u] != 0u)) return fn_enter(r, cx, mem, 0u);
    entry = cx->again;
E_00001000:;
    if (FN_UNLIKELY((cx->fuel -= 4) < 0)) {
        t = fn_poll(r, cx, mem, 0x00001000u, 4u);
        if (t != 0x00001000u) return t;
    }
    r0 = r[0]; r1 = r[1];
    nz = fn_nz(cx);
    r0 = r0 & r1;
    r1 = (r1 + 4u) & ~3u;
    if (nz != 0u && r1 < 0x100u) {
        r[0] = r0; cx->nz = nz; cx->flag_a = r0; cx->flag_b = r1; FN_KINDS(FN_WORD, FN_SUB, FN_SUB);
        return fn_jump(r, cx, mem, t);
    }
    if (r0 > r1) goto L_00001010;
    if (r0 == 0u) {
        goto L_00001010;
    }
    cx->fuel += -2;
    cx->fuel -= 7;
    if (nz == 0u) {
        const uint32_t a = r1 + 4u;
        const uintptr_t p = FN_READ_PAGE(a), o = FN_WRITE_PAGE(a);
        if (FN_LIKELY(p != 0u && FN_DIRECT(o, a, 4u))) r0 = FN_RD32(p, a);
    } else {
        cx->fuel += 1;
    }
L_00001010:;
    cx->fuel -= 3;
    t = r[14];
    if (r0 != 0u && r1 != 0u) {
        r[0] = r0;
        t = fn_step(r, cx, mem, 0x00001004u);
        if (FN_UNLIKELY(t != 0x00001008u)) return t;
    }
    r[0] = r0; r[15] = 0x00001010u;
    if (FN_UNLIKELY(fn_store_many(r, cx, r1, 0x8001u, 0x0000100800000001ull))) return 0x0000100Cu;
    r[0] = r0;
    FN_TAIL(0x00002000u, fn_main_00002000(r, cx, mem, 0u));
}
"""
SPOILED = {
    "takes the address of guest state": [
        "    fn_helper(cx, &r0);", "    fn_helper(cx, & r0);", "    t = (uint32_t)(uintptr_t)&r0;", "    fn_helper((uint32_t*)&r0);",
        "    fn_helper((uint32_t*) & r0);", "    t = p + &r1;", "    t = p + & r1;", "    t = nz ? &r0 : &r1;", "    fn_helper(&(r0));", "    fn_helper(&r[4]);",
        "    fn_helper(&cx->nz);", "    return &nz;"],
    "declares more than a plain value": [
        "    uint32_t regs[16];", "    unsigned regs[16];", "    unsigned int regs[16];", "    FnRegs regs;", "    FnRegs regs = {0};", "    uint32_t regs[] = {r0, r1};",
        "    uint32_t x, regs[16];", "    struct Guest g;", "    uint32_t* q = r;", "    uint32_t *q = r;", "    static uint32_t kept;",
        "    typedef uint32_t FnRegs[16];", "    union { uint32_t w[2]; uint64_t d; } both;", "    FnContext copy = *cx;"],
    "charges inside a block": ["    cx->fuel -= 1;"],
    "gives back a charge inside a block": ["    cx->fuel += 1;"],
    "uses the count of cycles in another way": ["    --cx->fuel;", "    if (cx->fuel < 0) goto attend;", "    cx->fuel = 0;", "    cx->fuel -= r0;"],
    "uses cx->executed": ["    ++cx->executed;", "    cx->executed += 1;"],
    "uses cx->attention": ["    if (cx->attention) goto attend;", "    if (FN_UNLIKELY(cx->attention != 0u)) return t;"],
    "uses cx->pc": ["    cx->pc = 0x00001004u;"],
    "uses cx->site": ["    cx->site = 0x0000100400000000ull;"],
    "uses the context as a whole": ["    t = (*cx).attention;", "    t = cx[0].attention;"],
    "works on registers in memory": ["    r[4] = r[4] + 1u;", "    r[4] += 1u;", "    ++r[4];", "    r0 = r[4] + r1;"],
    "writes the program counter to memory": ["    r[15] = 0x00001004u;", "    cx->pc = 0x00001004u;"],
    "uses volatile or restrict": ["    volatile uint32_t x = r0;"],
    "leaves in a way that a compiler cannot follow": ["    goto *labels;"],
    "publishes registers where nothing leaves": ["    r[0] = r0;"],
    "calls memcpy": ["    memcpy(mem, cx, 4u);"],
    "uses banned cycle rules": ["    cx->fuel -= instr_cycle_base(1u);"],
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    args = parser.parse_args()
    args.work.mkdir(parents=True, exist_ok=True)
    tool = Path(__file__).resolve().parent.parent / "tools" / "lint_function_c.py"
    with tempfile.TemporaryDirectory(dir=args.work) as temporary:
        file = Path(temporary) / "fn_000.c"

        def lint(text, *options):
            file.write_text(text)
            return subprocess.run([sys.executable, "-I", str(tool), *options], capture_output=True, text=True)

        done = lint(GOOD, str(file))
        assert done.returncode == 0, done.stdout + done.stderr
        lines = GOOD.splitlines()
        at = lines.index("    r0 = r0 & r1;")
        for what, ways in SPOILED.items():
            for line in ways:
                done = lint("\n".join(lines[:at] + [line] + lines[at:]) + "\n", str(file))
                assert done.returncode == 1 and f":{at + 1}: {what}\n" in done.stdout, f"{line}: {what}: {done.stdout}{done.stderr}"
        # Twice in one block: the second one is wrong wherever the first one is.
        at = lines.index("    cx->fuel -= 3;") + 1
        done = lint("\n".join(lines[:at] + [lines[at - 1]] + lines[at:]) + "\n", str(file))
        assert done.returncode == 1 and f":{at + 1}: charges inside a block\n" in done.stdout, done.stdout
        done = lint("int x = mul_wait_cycles(1);\n", "--sources", temporary)
        assert done.returncode == 1 and "banned" in done.stdout, done.stdout + done.stderr
        assert lint(GOOD).returncode == 2, "no files is not a pass"
    print("good text passes; each way to spoil it is found")


if __name__ == "__main__":
    main()
