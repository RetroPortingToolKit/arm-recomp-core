# SPDX-License-Identifier: MIT
"""Does the harness see a wrong function? Makes broken copies of the functions in a directory, one thing wrong in each, and
counts how many it finds. Each runs alone, with good callers and callees. Some broken copies are as good as the original, for
instance where a register is written back that no path changed, so not all can be found."""
import argparse
import json
from pathlib import Path
import random
import re
import subprocess
import sys

CORE = Path(__file__).resolve().parent.parent
BODY = re.compile(r"(?m)^/\* ([^\n*]*) ([0-9A-F]{8}) (ARM|Thumb) \*/\nuint32_t FN_ABI (\w+)(\(uint32_t\* r, FnContext\* cx, const FnPage\* mem, "
                  r"uint32_t entry\)\n\{\n.*?^\}\n)", re.S)
DECLARED = re.compile(r"(?m)^uint32_t FN_ABI \w+\(.*\);$")
INSIDE = "(spoiled_reached = 1, 0u & ({}))"      # where nothing can stand before the line
# What to look for in a line, and what to put there.
BREAKS = {
    "sum": (r"^\s+(?:const uint32_t a|r\d+|t|a_\w+) = [^;]*?( \+ )", " - "),
    "shift": (r"( << )\d", " >> "),
    "test": (r"^\s+if \((?!FN_).*?( == )", " != "),
    "order": (r"^\s+if \((?!FN_).*?( < )", " <= "),
    "constant": (r"^\s+r\d+ = [^;]*0x[0-9A-F]*([0-7])u;", "F"),
    "register not written back": (r"(?<=[ ;])(r\[\d+\] = r\d+;)", ";"),
    "register not loaded": (r"(?<=[ ;])(r\d+ = r\[\d+\];)", ";"),
    "flags not written back": (r"(FN_KINDS\(.*?\);)", ";"),
    "kind of flags": (r"FN_KINDS\((FN_SUB|FN_ADD)", "FN_WORD"),
    "charge": (r"^\s+cx->fuel -= (\d+);", "0"),
    "refund": (r"^\s+cx->fuel (\+=) ", "-="),
    "refund lost": (r"^(\s+cx->fuel \+= -?\d+;)", ";"),
    # The access is made, and what it says about stopping is lost.
    "attention after a load": (r"FN_UNLIKELY\((.*\bq\b.*>> 32.*)\)\) \{$", INSIDE),
    "attention after a store": (r"FN_UNLIKELY\((fn_store_slow\(.*\))\)\) \{$", INSIDE),
    "attention after a load of many": (r"FN_UNLIKELY\((q)\)\) \{$", INSIDE),
    "attention after a store of many": (r"FN_UNLIKELY\((fn_store_many\(.*\))\)\) \{$", INSIDE),
    "site": (r"^\s+site = 0x[0-9A-F]{6}([0-9A-F])[0-9A-F]", None),   # another instruction, sixteen bytes on
    "width": (r"= (FN_RD8)\(", "FN_RD16"),
}


def spoil(text, chance, only):
    lines, kinds = text.split("\n"), [k for k in BREAKS if not only or only in k]
    chance.shuffle(kinds)
    for kind in kinds:
        rule, new = BREAKS[kind]
        places = [(k, m) for k, line in enumerate(lines)
                  if "entry" not in line and (new is INSIDE or not line.lstrip().startswith(("}", "else"))) for m in [re.search(rule, line)] if m]
        if places:
            k, m = chance.choice(places)
            put = new.replace("{}", m[1]) if new is not None else f"{int(m[1], 16) ^ 1:X}"
            line = lines[k][:m.start(1)] + put + lines[k][m.end(1):]
            lines[k] = line if new is INSIDE else "spoiled_reached = 1; " + line
            return kind, "\n".join(lines), line.strip()[:90]
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("functions", type=Path)
    parser.add_argument("--prefix", default="fn")
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--cmake", default="cmake")
    parser.add_argument("--configure", action="append", default=[])
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--cost", default="one", help="with which the functions were emitted")
    parser.add_argument("--only", help="break only what has this in its name")
    parser.add_argument("--trials", type=int, default=400)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--every", type=int, default=1, help="break about one function in so many")
    parser.add_argument("--minimum", type=float, default=70,
                        help="percent that must be found; about a tenth to a fifth are as good as the original")
    args = parser.parse_args()
    about = json.loads((args.functions / f"{args.prefix}.json").read_text(encoding="utf-8"))
    chance, declared, bodies, rows = random.Random(args.seed), set(), [], []
    for name in about["sources"]:
        text = (args.functions / name).read_text(encoding="utf-8")
        if "const FnBundle " in text:
            continue
        declared.update(DECLARED.findall(text))
        for m in BODY.finditer(text):
            broken = None if chance.randrange(args.every) else spoil(m[5], chance, args.only)
            if broken:
                kind, body, line = broken
                bodies.append(f"static uint32_t FN_ABI spoiled_{len(rows)}{body}")
                what = f"{kind} in {m[4]}: {line}".replace("\\", "").replace('"', "'")
                rows.append(f'    {{"{what}", 0x{int(m[2], 16) | (m[3] == "Thumb"):08X}u, "{m[1]}", spoiled_{len(rows)}}},')
    args.work.mkdir(parents=True, exist_ok=True)
    spoiled = args.work / "spoiled.c"
    spoiled.write_text("\n".join([
        '#include "function_abi.h"', "extern int spoiled_reached;", *sorted(declared), *bodies,
        "struct Spoiled { const char* what; uint32_t start; const char* program; FnBody body; };",
        "extern const struct Spoiled spoiled[];", "extern const uint32_t spoiled_count;",
        "const struct Spoiled spoiled[] = {", *rows, "};", f"const uint32_t spoiled_count = {len(rows)}u;", ""]), encoding="utf-8")
    build = args.work / "build"
    subprocess.run([args.cmake, "-S", str(CORE / "function" / "harness"), "-B", str(build),
                    f"-DFN_DIRECTORY={args.functions.resolve().as_posix()}", f"-DFN_PREFIX={args.prefix}",
                    f"-DFN_SPOILED={spoiled.resolve().as_posix()}", *args.configure], check=True, stdout=subprocess.DEVNULL)
    subprocess.run([args.cmake, "--build", str(build), "--parallel", str(args.jobs)], check=True, stdout=subprocess.DEVNULL)
    program = next(p for p in (build / "harness_spoiled", build / "harness_spoiled.exe") if p.exists())
    done = subprocess.run([str(program), str(args.functions / f"{args.prefix}.programs"), str(args.trials), args.cost], capture_output=True, text=True,
                          timeout=3600)
    if done.returncode:
        raise SystemExit(done.stderr[-2000:] or f"the harness ended with {done.returncode}")
    kinds = {}
    for line in done.stdout.splitlines()[:-1]:
        result, what = line.split("\t")
        n = kinds.setdefault(what.split(" in ")[0], [0, 0])
        n[0] += result == "found"
        n[1] += 1
        if result != "found":
            print(line)
    found = sum(n[0] for n in kinds.values())
    print(", ".join(f"{kind} {n[0]}/{n[1]}" for kind, n in sorted(kinds.items())))
    print(f"{found} of {len(rows)} broken functions found")
    return len(rows) < 10 or 100 * found < args.minimum * len(rows)


if __name__ == "__main__":
    sys.exit(main())
