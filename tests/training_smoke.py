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
    # Samples carry the current inputs. The handcrafted models below use the older layout,
    # which the engine reads with zero weights on the newer inputs.
    assert struct.unpack_from("<8sII", outputs[0]) == (b"TICHUD02", 609, 144)
    ds, da = 609, 144
    ns, na = 381, 133
    calling_model = root / "grand-caller.bin"
    skip = [0.] * na
    skip[92], skip[100], skip[102] = 1., 10., -1.
    calling_model.write_bytes(struct.pack("<8sIII", b"TICHUM02", ns, na, 1) +
                              bytes(4 * (ns + na + 2)) + struct.pack(f"<{na}f", *skip))
    searched = []
    for workers in (1, 3):
        path = root / f"lookahead-{workers}"
        stats = run("sample", "--joint", "--lookahead", "--model", calling_model, "--output", path,
                    "--deals", 48, "--branches", 8, "--seed", 61049, "--threads", workers)
        assert 0 < stats["lookahead_pairs"] <= 48
        assert 0 < stats["yar_pairs"] <= 48
        assert stats["pairs"] <= 48 * 8
        searched.append((stats, path.read_bytes()))
    assert searched[0] == searched[1], "Lookahead examples changed when worker count changed"
    record = struct.Struct(f"<I{ds}f{da}f{da}ff")
    yar_pairs = 0
    for row in record.iter_unpack(searched[0][1][16:]):
        state = row[1:1 + ds]
        first, second = row[1 + ds:1 + ds + da], row[1 + ds + da:1 + ds + 2 * da]
        if first[102] != second[102] and any(first[kind] and state[336 + seat * 4 + 2]
                                              for kind, seat in ((96, 3), (97, 2), (98, 1))):
            yar_pairs += 1
    assert yar_pairs >= searched[0][0]["yar_pairs"]

    # A controlled network always declines calls and wishes for an ace. Check the actual
    # actions chosen during mirror self-play and the eight-card information boundary.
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
        record = struct.Struct(f"<I{ds}f{da}f{da}ff")
        seen = 0
        for row in record.iter_unpack(path.read_bytes()[16:]):
            state = row[1:1 + ds]
            action = row[1 + ds:1 + ds + da]
            if any(action[93:96]):
                assert action[100] == 0, "The learned declaration was ignored"
            if action[93]:
                assert sum(state[:336:6]) == 8, "Grand Peyman saw the second deal"
            if action[99]:
                assert action[102 + 15] == 1, "The learned wish was ignored"
                seen += 1
        assert seen == stats["decisions"]["wish"]
        total_wishes += seen
    assert total_wishes > 0
    mirror = run("evaluate", "--model", joint, "--opponent", joint, "--deals", 8, "--seed", 4567)
    assert mirror["mean_margin"] == 0 and mirror["win_rate"] == .5

    sparring = []
    for workers in (1, 3):
        path = root / f"sparring-{workers}"
        stats = run("sample", "--joint", "--model", joint, "--sparring", calling_model, "--output", path,
                    "--deals", 16, "--branches", 12, "--seed", 0, "--threads", workers)
        assert stats["sparring_deals"] == 8
        sparring.append((stats, path.read_bytes()))
    assert sparring[0] == sparring[1], "Sparring examples changed when worker count changed"
    saw_rival = False
    for row in record.iter_unpack(sparring[0][1][16:]):
        state, action = row[1:1 + ds], row[1 + ds:1 + ds + da]
        if row[0] // 2 % 4 >= 2:
            if any(action[93:96]):
                assert action[100] == 0, "Recorded the sparring opponent's calls as learner decisions"
            if not any(action[93:100]):
                saw_rival |= state[342] == 1 and state[350] == 1
    assert saw_rival, "The sparring opponent's Grand Peyman calls never reached a play example"
