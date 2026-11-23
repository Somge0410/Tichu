"""Check that simulator workers, paired rewards and side-swapped evaluation agree."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

engine, model, *native_check = sys.argv[1:]


def run(*args):
    return json.loads(subprocess.check_output([engine, *map(str, args)], text=True))


with tempfile.TemporaryDirectory() as tmp:
    outputs = []
    for threads in (1, 3):
        path = Path(tmp) / f"pairs-{threads}"
        summary = run("sample", "--model", model, "--output", path, "--deals", 12, "--branches", 4,
                      "--seed", 123456, "--threads", threads)
        blob = path.read_bytes()
        magic, ns, na = struct.unpack_from("<8sII", blob)
        stride = 4 * (2 + ns + 2 * na)
        assert magic == b"TICHUD01" and len(blob) == 16 + summary["pairs"] * stride
        assert summary["pairs"] >= 40
        returns = [struct.unpack_from("<f", blob, i)[0] for i in range(16 + stride - 4, len(blob), stride)]
        assert any(returns) and all(abs(v * 100 - round(v * 100)) < .001 for v in returns)
        outputs.append(blob)
    assert outputs[0] == outputs[1], "Samples changed when worker count changed"

paired = run("evaluate", "--model", model, "--opponent", model, "--deals", 9, "--seed", 4567,
             "--threads", 2, "--timing")
assert paired["games"] == 18 and paired["win_rate"] == .5 and paired["mean_margin"] == 0
assert paired["margin_ci95"] == 0 and paired["decisions_timed"] > 0

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    outputs = []
    for workers in (1, 3):
        path = root / f"joint-{workers}"
        stats = run("sample", "--joint", "--model", model, "--output", path, "--deals", 40,
                    "--branches", 12, "--seed", 123456, "--threads", workers)
        assert all(stats["decisions"].values()) and sum(stats["decisions"].values()) == stats["pairs"]
        outputs.append(path.read_bytes())
    assert outputs[0] == outputs[1]
    assert struct.unpack_from("<8sII", outputs[0]) == (b"TICHUD02", 381, 133)

    # A controlled network always declines calls and wishes for an ace. Check the actual
    # actions chosen during mirror self-play and the eight-card information boundary.
    ns, na = 381, 133
    skip = [0.] * na
    skip[84], skip[92], skip[100], skip[102 + 15] = 20., 1., -10., 5.
    joint = root / "joint.bin"
    joint.write_bytes(struct.pack("<8sIII", b"TICHUM02", ns, na, 1) +
                      bytes(4 * (ns + na + 2)) + struct.pack(f"<{na}f", *skip))
    if native_check:
        subprocess.run([native_check[0], "--joint-check", joint], check=True)
    path = root / "controlled"
    total_wishes = 0
    for seed in (120, 128):
        stats = run("sample", "--joint", "--model", joint, "--output", path, "--deals", 4,
                    "--branches", 24, "--seed", seed, "--threads", 2)
        record = struct.Struct(f"<I{ns}f{na}f{na}ff")
        seen = 0
        for row in record.iter_unpack(path.read_bytes()[16:]):
            state = row[1:1 + ns]
            action = row[1 + ns:1 + ns + na]
            if any(action[93:96]):
                assert action[100] == 0, "The learned declaration was ignored"
            if action[93]:
                assert sum(state[:336:6]) == 8, "Grand Tichu saw the second deal"
            if action[99]:
                assert action[102 + 15] == 1, "The learned wish was ignored"
                seen += 1
        assert seen == stats["decisions"]["wish"]
        total_wishes += seen
    assert total_wishes > 0
    mirror = run("evaluate", "--model", joint, "--opponent", joint, "--deals", 8, "--seed", 4567)
    assert mirror["mean_margin"] == 0 and mirror["win_rate"] == .5
