# SPDX-License-Identifier: MIT
"""tools/score_function_map.py: full recall on a good map, and a fall for each way to damage one."""
import argparse
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile

GOOD = {"name": "main", "base": "00001000", "size": 0x100, "tried": 0, "refused": 0, "withdrawn": 0, "functions": [
    {"start": "00001000", "evidence": "proven", "code": [["00001000", "00001010"]], "literals": [["00001010", "00001014"]]},
    {"start": "00001021", "evidence": "formed", "code": [["00001020", "0000102A"]], "pairs": ["00001022"]}]}
CENSUS = ["1000", "1008", "1021", "1023", "1027"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, required=True)
    args = parser.parse_args()
    args.work.mkdir(parents=True, exist_ok=True)
    tool = Path(__file__).resolve().parent.parent / "tools" / "score_function_map.py"
    with tempfile.TemporaryDirectory(dir=args.work) as temporary:
        root = Path(temporary)

        def score(program, blocks, minimum="100", *extra):
            (root / "map.json").write_text(json.dumps({"programs": [program]}))
            (root / "census.json").write_text(json.dumps({"blocks": {"ran": blocks}}))
            done = subprocess.run([sys.executable, "-I", str(tool), str(root / "map.json"), str(root / "census.json"),
                                   "--blocks", "main=ran", "--minimum", minimum, "--no-conflicts",
                                   "--out", str(root / "out.json")], capture_output=True, text=True, timeout=60)
            result = json.loads((root / "out.json").read_text())["programs"][0]
            return done.returncode, result["covered"], result["kinds"]

        assert score(GOOD, CENSUS) == (0, 5, {})
        # A census that names other places: the second half of a call, the other instruction set, a literal, nothing.
        code, covered, kinds = score(GOOD, ["1025", "1020", "1010", "1080"])
        assert code and not covered and kinds == {"inside an instruction": 1, "wrong instruction set": 1,
                                                  "in a literal or table": 1, "no function": 1}, kinds
        missing = copy.deepcopy(GOOD)
        missing["functions"].pop()
        assert score(missing, CENSUS) == (1, 2, {"no function": 3})
        shifted = copy.deepcopy(GOOD)
        shifted["functions"][0]["code"] = [["00001002", "00001012"]]
        assert score(shifted, CENSUS) == (1, 3, {"no function": 1, "inside an instruction": 1})
        other = copy.deepcopy(GOOD)
        other["functions"][1]["start"] = "00001020"
        other["functions"][1]["pairs"] = []
        code, covered, kinds = score(other, CENSUS)
        assert code and covered == 2 and kinds["wrong instruction set"] == 1 and kinds["inside an instruction"] == 2, kinds
        assert score(dict(GOOD, conflicts=["00001000"]), CENSUS)[0], "a conflict is accepted"
        assert score(GOOD, CENSUS + ["9000"])[0], "an address outside the program is accepted"


if __name__ == "__main__":
    main()
