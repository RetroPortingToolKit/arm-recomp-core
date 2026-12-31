#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Lints, builds and checks one directory of emitted functions, and reports what they are like.

The directory is what write_emission left. The build has two harnesses: one with
a log of stores, whose bodies are compared with the reference interpreter from
every entry, and one with the bodies as a consumer would build them, which is
compared too and measured. With --cost the functions are first emitted again,
with another cost for each instruction. The report is JSON. Exits with 1 when anything
differs or breaks a rule of the lint.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

CORE = Path(__file__).resolve().parent.parent


def run(command, **options):
    return subprocess.run([str(c) for c in command], text=True, **options)


def built_bytes(objects, size_tool):
    """Bytes of machine code, and of tables for unwinding, in object files."""
    totals = {"text": 0, "unwind": 0, "other": 0}
    for start in range(0, len(objects), 20):
        done = run([size_tool, "-A", *objects[start:start + 20]], capture_output=True, check=True)
        for line in done.stdout.splitlines():
            part = line.split()
            if len(part) != 3 or not part[1].isdigit() or part[0] == "section" or part[0].startswith((".debug", ".comment")):
                continue
            kind = "text" if part[0].startswith(".text") else "unwind" if part[0].startswith((".pdata", ".xdata", ".eh")) else "other"
            totals[kind] += int(part[1])
    return totals


def compile_seconds(log, folder):
    """From ninja's log: seconds of compiler time, summed over the objects of one target."""
    total = {}
    for line in log.read_text().splitlines():
        part = line.split("\t")
        if len(part) >= 4 and part[3].endswith((".obj", ".o")) and folder in part[3] and ".c." in part[3]:
            total[part[3]] = (int(part[1]) - int(part[0])) / 1000
    return round(sum(total.values()), 1)


def host_stack(folder):
    """From the compiler: what a level of FnContext.depth takes of the host stack, in bytes. A call takes the frame of a body. A call to
    code without a body, an interrupt and an exception also take the frames of the runner, and those of the host, which are not here."""
    bodies, runner = [], {}
    for path in folder.rglob("*.su"):
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            where, size, _ = line.rsplit("\t", 2)
            if path.name.startswith("runner.cpp"):
                name = re.search(r"Runner::(\w+)\(|\b(fn_\w+)\(", where)
                if name:
                    name = name[1] or name[2]
                    runner[name] = max(runner.get(name, 0), int(size))
            elif ".c." in path.name or path.name.endswith(".c.su"):
                bodies.append((int(size), where.rsplit(":", 1)[-1]))
    if not bodies:
        return None
    bodies.sort()
    # Each frame also has a return address, which GCC counts and Clang may not.
    most, name = bodies[-1]
    paths = (("fn_call", "enter", "nested", "loop", "body"),                                             # code without a body
             ("fn_step", "step", "trap", "nested", "loop", "body"),                                      # an exception
             ("fn_step", "step", "settle", "service", "call", "nested", "loop", "body"))                 # an interrupt
    deepest = max(sum(runner.get(f, 0) + 8 for f in path) for path in paths)
    return {"largest": most, "largest_in": name, "median": bodies[len(bodies) // 2][0], "over_256": sum(size > 256 for size, _ in bodies),
            "runner": runner, "level_of_call": most + 8, "level_of_runner": most + 8 + deepest}


def emit_again(args, about):
    """The same functions with another cost, in a directory of their own."""
    build, to = args.build / "emitter", args.build / f"functions-{args.cost}"
    run([args.cmake, "-S", CORE / "function" / "harness", "-B", build, *args.configure], check=True, stdout=subprocess.DEVNULL)
    run([args.cmake, "--build", build, "--parallel", *([args.jobs] if args.jobs else [])], check=True, stdout=subprocess.DEVNULL)
    program = next(p for p in (build / "emit_functions", build / "emit_functions.exe") if p.exists())
    run([program, "--again", args.functions / f"{args.prefix}.programs", args.prefix, to, "--cost", args.cost,
         "--longest-path", about["path_limit"]], check=True, stdout=subprocess.DEVNULL)
    return to


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("functions", type=Path, help="directory of emitted functions")
    parser.add_argument("--prefix", default="fn")
    parser.add_argument("--build", type=Path, required=True, help="build directory")
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--cmake", default="cmake")
    parser.add_argument("--configure", action="append", default=[], help="an argument for cmake, such as -GNinja")
    parser.add_argument("--jobs", type=int, default=0)
    parser.add_argument("--seeds", type=int, default=1)
    parser.add_argument("--trials", type=int, default=8, help="from each entry, for each seed")
    parser.add_argument("--cost", help="emit the functions again with this cost: one, two or uneven. Else they must have been emitted with one")
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--size-tool", default="size")
    parser.add_argument("--count", type=Path, help="lines of ADDRESS PROGRAM: count host instructions of these functions")
    parser.add_argument("--count-trials", type=int, default=16)
    args = parser.parse_args()

    about = json.loads((args.functions / f"{args.prefix}.json").read_text(encoding="utf-8"))
    if args.cost:
        args.functions = emit_again(args, about)
        about = json.loads((args.functions / f"{args.prefix}.json").read_text(encoding="utf-8"))
    cost = ["--cost", args.cost or "one"]
    files = [args.functions / name for name in about["sources"]]
    report = {"programs": about["programs"], "files": len(files), "cost": args.cost or "one", "c_bytes": sum(f.stat().st_size for f in files)}
    bad = []

    lint = run([sys.executable, "-I", CORE / "tools" / "lint_function_c.py", "--prefix", args.prefix, *files], capture_output=True)
    report["lint"] = lint.stdout.splitlines()
    if lint.returncode:
        bad.append("lint")

    # The time to compile is part of the report, so nothing old may stand in.
    shutil.rmtree(args.build / "CMakeFiles" / "harness_plain.dir", ignore_errors=True)
    run([args.cmake, "-S", CORE / "function" / "harness", "-B", args.build, f"-DFN_DIRECTORY={args.functions.resolve().as_posix()}",
         f"-DFN_PREFIX={args.prefix}", *args.configure], check=True, stdout=subprocess.DEVNULL)
    run([args.cmake, "--build", args.build, "--parallel", *([args.jobs] if args.jobs else [])], check=True, stdout=subprocess.DEVNULL)

    def program(name):
        return next(p for p in (args.build / name, args.build / f"{name}.exe") if p.exists())

    report["harness"] = {}
    for name in ("harness", "harness_plain"):
        runs = []
        for seed in range(1, args.seeds + 1):
            out = args.build / f"{name}-{seed}.json"
            out.unlink(missing_ok=True)
            done = run([program(name), args.functions / f"{args.prefix}.programs", *cost, "--seed", seed, "--trials", args.trials,
                        "--threads", args.threads, "--out", out], capture_output=True)
            if not out.exists():
                raise SystemExit(f"{name}: {done.returncode}: {done.stderr[-2000:]}")
            result = json.loads(out.read_text(encoding="utf-8"))
            runs.append(result)
            if done.returncode or result["failures"]:
                bad.append(f"{name}, seed {seed}: {len(result['failures'])} functions")
        report["harness"][name] = runs

    objects = [p for p in (args.build / "CMakeFiles" / "harness_plain.dir").rglob("*") if p.name.endswith((".c.obj", ".c.o"))]
    bodies = [p for p in objects if not p.name.startswith(f"{args.prefix}_table")]
    report["object"] = {"bodies": built_bytes(bodies, args.size_tool),
                        "tables": built_bytes([p for p in objects if p not in bodies], args.size_tool)}
    if (args.build / ".ninja_log").exists():
        report["compile_seconds"] = compile_seconds(args.build / ".ninja_log", "harness_plain.dir")

    report["host_stack"] = stack = host_stack(args.build / "CMakeFiles" / "harness_plain.dir")

    if args.count and args.cost != "uneven":        # which says too little about how many instructions ran
        out = args.build / "count.json"
        out.unlink(missing_ok=True)
        run([program("harness_plain"), args.functions / f"{args.prefix}.programs", *cost, "--count", args.count, "--trials", args.count_trials,
             "--instructions", 2000, "--out", out], check=True, stdout=subprocess.DEVNULL)
        report["host"] = json.loads(out.read_text(encoding="utf-8"))["host"]

    args.report.write_text(json.dumps(report, indent=1), encoding="utf-8")
    for p in about["programs"]:
        ran = [q for r in report["harness"].values() for one in r for q in one["programs"] if q["name"] == p["name"]]
        covered = max((q["covered"] for q in ran), default=0)
        print(f"{p['name']}: {p['functions']} functions, {p['instructions']} instructions, {sum(p['stepped'].values())} single steps, "
              f"{sum(p['entries'].values())} entries, longest path {p['longest_path']}; {sum(q['trials'] for q in ran)} trials, "
              f"{sum(q['compared'] for q in ran)} instructions compared, {sum(q['native'] for q in ran)} of them run by bodies, "
              f"up to {covered} places run by a body at least once")
    if stack:
        print(f"host stack: a body takes up to {stack['largest']} bytes ({stack['largest_in']}), half of them {stack['median']} or less; "
              f"a level of depth takes up to {stack['level_of_runner']}")
    for name in bad:
        print("FAILED", name)
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())
