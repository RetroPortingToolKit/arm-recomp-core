# SPDX-License-Identifier: MIT
"""A trial of the harness must not depend on the trials before it, or a failure cannot be run again on its own. Threads take the
functions in another order each time, so equal reports for one and several threads show it."""
import subprocess
import sys


def report(harness, programs, out, threads):
    subprocess.run([harness, programs, "--trials", "6", "--threads", str(threads), "--out", out], check=True, stdout=subprocess.DEVNULL)
    with open(out, encoding="utf-8") as f:
        return f.read()


reports = {report(*sys.argv[1:4], threads) for threads in (1, 2, 4)}
sys.exit(0 if len(reports) == 1 else "the reports differ")
