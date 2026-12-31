# SPDX-License-Identifier: MIT
"""Compare a function map (arm_function::write_map) with a census of code that ran.

The census is a JSON file with "blocks": {program name: [hex addresses, bit 0 is
Thumb]}. Every address is the start of a block that a JIT compiled, so it is the
start of an instruction that ran. It says nothing about code that did not run.

For each program: the share of these addresses that lie at an instruction of a
found function in the same instruction set, and every address that does not.
"""
import argparse
import bisect
import json
from collections import Counter
from pathlib import Path


class Map:
    """Where instructions start, from the code ranges of the functions."""

    def __init__(self, program):
        self.wide = set()       # Thumb instructions of two halfwords
        self.base = int(program["base"], 16)
        self.end = self.base + program["size"]
        self.at = {}            # instruction address -> start of its function
        self.overlap = Counter()
        for f in program["functions"]:
            start = int(f["start"], 16)
            size = 2 if start & 1 else 4
            pairs = {int(x, 16) for x in f.get("pairs", ())}
            self.wide |= pairs
            for low, high in f.get("code", ()):
                at, high = int(low, 16), int(high, 16)
                while at < high:
                    if self.at.setdefault(at, start) != start:
                        self.overlap["shared instructions"] += 1
                    at += 4 if at in pairs else size
        self.data = sorted((int(a, 16), int(b, 16)) for f in program["functions"]
                           for name in ("literals", "tables") for a, b in f.get(name, ()))
        self.overlap["instructions in literals or tables"] = sum(self.is_data(a) for a in self.at)
        self.places = sorted(self.at)

    def is_data(self, at):
        k = bisect.bisect_right(self.data, (at, 0xffffffff)) - 1
        return any(low <= at < high for low, high in self.data[max(0, k - 3):k + 1])

    def find(self, entry):
        """Empty when covered, else the kind of miss."""
        at, thumb = entry & ~1, entry & 1
        start = self.at.get(at)
        if start is not None:
            return "" if start & 1 == thumb else "wrong instruction set"
        k = bisect.bisect_right(self.places, at) - 1
        if k >= 0:
            low = self.places[k]
            size = 2 if self.at[low] & 1 and low not in self.wide else 4
            if at < low + size:
                return "inside an instruction"
        return "in a literal or table" if self.is_data(at) else "no function"


def runs(misses, near=0x40):
    """Neighbouring misses are one hole: [first, last, count, kind]."""
    out = []
    for entry, kind in misses:
        if out and entry - out[-1][1] <= near and out[-1][3] == kind:
            out[-1][1], out[-1][2] = entry, out[-1][2] + 1
        else:
            out.append([entry, entry, 1, kind])
    return out


def score(program, blocks):
    m = Map(program)
    misses, outside = [], []
    for text in blocks:
        entry = int(text, 16)
        if not m.base <= entry < m.end:
            outside.append(entry)
            continue
        kind = m.find(entry)
        if kind:
            misses.append((entry, kind))
    seen = len(blocks) - len(outside)
    return dict(name=program["name"], functions=len(program["functions"]),
                evidence=Counter(f["evidence"] for f in program["functions"]),
                census=seen, covered=seen - len(misses),
                recall=round(100 * (seen - len(misses)) / seen, 3) if seen else None,
                kinds=Counter(kind for _, kind in misses), holes=runs(sorted(misses)), overlap=m.overlap,
                tried=program.get("tried"), refused=program.get("refused"), withdrawn=program.get("withdrawn"),
                conflicts=len(program.get("conflicts", ())),
                faults=sum(len(f.get("faults", ())) for f in program["functions"]),
                unresolved=sum(len(f.get("unresolved", ())) for f in program["functions"]),
                outside=outside)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("map", type=Path)
    parser.add_argument("census", type=Path)
    parser.add_argument("--blocks", action="append", default=[], metavar="PROGRAM=LIST",
                        help="census list for a program with another name; repeatable")
    parser.add_argument("--minimum", type=float, default=0, help="fail when a program's recall is below this percentage")
    parser.add_argument("--no-conflicts", action="store_true", help="fail when proven code contradicts itself")
    parser.add_argument("--holes", type=int, default=20, help="most holes to print for each program")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    names = dict(x.split("=", 1) for x in args.blocks)
    census = json.loads(args.census.read_text())["blocks"]
    results, claimed = [], {}
    for program in json.loads(args.map.read_text())["programs"]:
        key = names.get(program["name"], program["name"])
        r = score(program, census.get(key, []))
        claimed.setdefault(key, []).append({f"{x:X}" for x in r.pop("outside")})
        results.append(r)
        print(f"{r['name']}: {r['functions']} functions, census {r['covered']}/{r['census']} = {r['recall']}%, "
              f"misses {dict(r['kinds'])}, {len(r['holes'])} holes")
        print(f"  evidence {dict(r['evidence'])}; tried {r['tried']}, refused {r['refused']}, withdrawn {r['withdrawn']}; "
              f"conflicts {r['conflicts']}, faults {r['faults']}, unresolved {r['unresolved']}, {dict(r['overlap'])}")
        for low, high, count, kind in r["holes"][:args.holes]:
            print(f"  {low:08X}..{high:08X} {count} {kind}")
    # A census address that none of the programs with its list contains.
    lost = {key: sorted(set.intersection(*sets)) for key, sets in claimed.items()}
    lost = {key: places for key, places in lost.items() if places}
    if lost:
        print("outside every program:", {key: (len(v), v[:8]) for key, v in lost.items()})
    if args.out:
        args.out.write_text(json.dumps(dict(programs=results, outside=lost), indent=1) + "\n")
    low = [r["name"] for r in results if r["recall"] is not None and r["recall"] < args.minimum]
    if low or (args.minimum and lost):
        raise SystemExit(f"below {args.minimum}%: {low}; outside: {sorted(lost)}")
    bad = [r["name"] for r in results if r["conflicts"]]
    if args.no_conflicts and bad:
        raise SystemExit(f"conflicts in {bad}")


if __name__ == "__main__":
    main()
