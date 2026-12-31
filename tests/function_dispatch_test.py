# SPDX-License-Identifier: MIT
"""How control goes between functions in the random programs: how many calls and jumps, how many of them through the table, and how
many calls came back where the body waits. A body that took the table for all of them would still be right, only slow, and no other
test would see it. The shares are compared with tests/golden/dispatch.json; the order in which compilers evaluate arguments moves
them a little, no more than chance would. --write makes the file again."""
import argparse
import json
import math
from pathlib import Path
import subprocess
import sys

GOLDEN = Path(__file__).resolve().parent / "golden" / "dispatch.json"
SHARES = (("calls_by_table", "calls"), ("came_back", "calls"), ("jumps_by_table", "jumps"))
RATES = ("calls", "jumps")          # for each instruction


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("arch")
    parser.add_argument("harness")
    parser.add_argument("programs")
    parser.add_argument("out", type=Path)
    parser.add_argument("--write", action="store_true")
    args = parser.parse_args()
    subprocess.run([args.harness, args.programs, "--trials", "40", "--threads", "2", "--out", str(args.out)], check=True, stdout=subprocess.DEVNULL)
    now = {p["name"]: {"instructions": p["compared"], **p["dispatch"]} for p in json.loads(args.out.read_text(encoding="utf-8"))["programs"]}
    golden = json.loads(GOLDEN.read_text(encoding="utf-8")) if GOLDEN.exists() else {}
    if args.write:
        golden[args.arch] = now
        GOLDEN.write_text(json.dumps(golden, indent=1, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
        return 0
    bad = []
    for name, was in golden[args.arch].items():
        for part, whole in SHARES:
            a, b = (n[part] / max(n[whole], 1) for n in (was, now[name]))
            allowed = 0.01 + 4 * math.sqrt(max(a * (1 - a), 0.01) / max(was[whole], 1))
            if abs(a - b) > allowed:
                bad.append(f"{name}: {part} of {whole}: {b:.3f}, not {a:.3f} (within {allowed:.3f})")
        for part in RATES:
            a, b = (n[part] / n["instructions"] for n in (was, now[name]))
            if abs(a - b) > a * (0.05 + 4 / math.sqrt(max(was[part], 1))):
                bad.append(f"{name}: {part} for each instruction: {b:.5f}, not {a:.5f}")
    print("\n".join(bad) or "calls and jumps go as they did")
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())
