#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Rules for the C that the function emitter writes, and for its own sources.

The rules are about shape: what a compiler needs to keep guest registers in host
registers, and what must never come back. A file that breaks one is an emitter
bug, not a file to repair. Exits with 1 and one line per finding.
"""
import argparse
from pathlib import Path
import re
import sys

# Cycle rules of other origin. The emitter has its own interface for costs.
BANNED = re.compile(r"\b(instr_cycle_base|mul_wait_cycles|arm9_cycle_combine|num[CDINS])\b")

LOCAL = r"(?:r(?:[0-9]|1[0-4])|nz|c|v|t|site|entry|[ab]_[0-9A-F]{8})\b"
GUEST = r"\s*\(*\s*(?:" + LOCAL + r"|r\s*\[|r\b|cx\b)"
# The emitter writes a space on both sides of an operator between two values. So
# an & that touches what follows takes an address, and so does one with no value
# before it.
LINES = [
    ("takes the address of guest state", re.compile(r"(?<!&)&(?=\S)(?![&=])" + GUEST + r"|(?:^|[-+*/%|^~!<>(,=?:{;\[]|\*\s*\)|\breturn)\s*&(?![&=])" + GUEST)),
    ("uses volatile or restrict", re.compile(r"\b(?:volatile|restrict|_Atomic)\b")),
    ("leaves in a way that a compiler cannot follow", re.compile(r"\b(?:setjmp|longjmp|asm|__asm__)\b|\bgoto\s*\*")),
]
# Only as one of the values that a store of many registers takes.
WRITES_PC = re.compile(r"(?:\br\s*\[\s*15u?\s*\]|\bcx->pc\b)\s*=[^=]")
CALL = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
KNOWN = r"(?:fn_|FN_)\w*|if|else|switch|while|return|u?int(?:8|16|32|64)_t|uintptr_t"
# Locals are plain values, one name for each, so that each can have a host register.
DECLARATION = re.compile(r"(?:^|[;{(])\s*((?:(?:const|static|extern|register|auto|signed|unsigned|struct|union|enum|typedef)\s+)*)"
                         r"([A-Za-z_]\w*)\b([\s*]*(?:\bconst\b[\s*]*)*)(?<=[\s*])([A-Za-z_]\w*)\s*(?=[\[=;,)])([^;]*)")
QUALIFIED = re.compile(r"\b(?:static|extern|register|auto|signed|unsigned|struct|union|enum|typedef)\b")
SCALARS = ("uint8_t", "uint16_t", "uint32_t", "uint64_t", "int32_t", "int64_t", "uintptr_t")
# A block is paid as a whole where it begins, and gets back what it did not run.
# Nothing else is counted, and only a safepoint looks at the count.
CHARGE = re.compile(r"^\s*cx->fuel -= \d+;$")
REFUND = re.compile(r"^\s*cx->fuel \+= -?\d+;$")
SAFEPOINT = re.compile(r"^\s*if \(FN_UNLIKELY\(\(cx->fuel -= \d+\) < 0\)\) \{$")
LABEL = re.compile(r"^\w+:;$")
LEAVES = re.compile(r"^\s*(?:goto \w+;|return\b.*;|FN_TAIL\(.*\);)$")
OPENS = re.compile(r"^\s*(?:\} else|if \(.*\)) \{$")
FIELD = re.compile(r"\bcx->(\w+)")
FIELDS = {"code", "fuel", "again", "status", "nz", "carry", "overflow", "flag_a", "flag_b", "kind"}
CONTEXT = re.compile(r"\*\s*cx\b(?!->)|\bcx\b(?!->|\s*[,)])")
# Registers go between memory and locals. Work is done on the locals.
MOVES = re.compile(r"\b(?:r\d+|t) = r\[\d+\](?: (?:& ~|\| )\d+u)?;|\br\[\d+\] = (?:\w+|0x[0-9A-F]+u);")
PUBLISH = re.compile(r"^\s*r\[\d+\] = (?:r\d+|0x[0-9A-F]+u);")
# What may follow a publication: a boundary, or the note where it happened.
BOUNDARY = re.compile(r"\bfn_\w+\(|\bFN_(?:CALL|TAIL)\(|\breturn\b|\bsite = ")


def lint_generated(name, text, prefix):
    known = re.compile(r"(?:%s|%s_\w+)$" % (KNOWN, re.escape(prefix)))
    tables = "const FnBundle " in text
    found = []
    published = pc = 0
    last = before = ""      # the two lines before this one
    for number, line in enumerate(text.splitlines(), 1):
        code = re.sub(r"/\*.*?\*/|\"[^\"]*\"", "", line)
        if BANNED.search(code):
            found.append((number, "uses banned cycle rules"))
        if tables:
            continue
        found += [(number, what) for what, rule in LINES if rule.search(code)]
        if "FN_ABI" not in code:
            for words, kind, pointer, _, rest in DECLARATION.findall(code):
                if kind in ("return", "goto", "else") and not words:
                    continue
                if QUALIFIED.search(words) or kind not in SCALARS or "*" in pointer or "[" in rest.split("=")[0]:
                    found.append((number, "declares more than a plain value"))
            if QUALIFIED.search(code) and not DECLARATION.search(code):
                found.append((number, "declares more than a plain value"))
        after_block = LEAVES.match(before) and last.strip() == "}"
        if CHARGE.match(code):
            if not (LABEL.match(last) or LEAVES.match(last) or REFUND.match(last) or after_block):
                found.append((number, "charges inside a block"))
        elif REFUND.match(code):
            if not (OPENS.match(last) or after_block):
                found.append((number, "gives back a charge inside a block"))
        elif "cx->fuel" in code and not SAFEPOINT.match(code):
            found.append((number, "uses the count of cycles in another way"))
        for field in FIELD.findall(code):
            if field not in FIELDS:
                found.append((number, "uses cx->" + field))
        if CONTEXT.search(code) and "FN_ABI" not in code:
            found.append((number, "uses the context as a whole"))
        if "r[" in MOVES.sub("", code):
            found.append((number, "works on registers in memory"))
        if code.strip():
            before, last = last, code
        found += [(number, "calls " + call[1]) for call in CALL.finditer(code) if not known.match(call[1])]
        if WRITES_PC.search(code):
            pc = number
        elif pc and not PUBLISH.match(code):
            if "fn_store_many(" not in code:
                found.append((pc, "writes the program counter to memory"))
            pc = 0
        if published and code.strip() and not PUBLISH.match(code):
            if not BOUNDARY.search(code):
                found.append((published, "publishes registers where nothing leaves"))
            published = 0
        if not published and PUBLISH.match(code) and not BOUNDARY.search(code):
            published = number
    return [f"{name}:{number}: {what}" for number, what in found]


def lint_source(name, text):
    return [f"{name}:{number}: uses banned cycle rules"
            for number, line in enumerate(text.splitlines(), 1) if BANNED.search(line)]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--prefix", default="fn", help="prefix of the emitted symbols")
    parser.add_argument("--sources", type=Path, action="append", default=[], help="a directory of the emitter and runner")
    parser.add_argument("generated", type=Path, nargs="*", help="generated files, or directories of them")
    args = parser.parse_args()
    found, files = [], 0
    for path in args.generated:
        for file in sorted(path.glob("*.c")) if path.is_dir() else [path]:
            files += 1
            found += lint_generated(file, file.read_text(encoding="utf-8"), args.prefix)
    for path in args.sources:
        for file in sorted(p for p in path.rglob("*") if p.suffix in (".h", ".hpp", ".c", ".cpp")):
            files += 1
            found += lint_source(file, file.read_text(encoding="utf-8"))
    if not files:
        parser.error("no files")
    print("\n".join(found[:40]) if found else f"{files} files: nothing found")
    if len(found) > 40:
        print(f"and {len(found) - 40} more")
    return bool(found)


if __name__ == "__main__":
    sys.exit(main())
