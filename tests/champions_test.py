"""Test publication and lobby discovery without changing the real champion directory."""
from multiprocessing import get_context
from math import prod
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "training"))
import champions
from model_format import JOINT_ACTIONS, MOVE_ACTIONS, ModelLayout, read_layout


def make_model(path, width, strength, actions=MOVE_ACTIONS, layers=1):
    layout = ModelLayout(381, actions, width, layers)
    size = sum(map(prod, layout.shapes()))
    path.write_bytes(layout.header() + struct.pack("<f", strength) + bytes(4 * (size - 1)))
    return path


def strength(path):
    with Path(path).open("rb") as stream:
        read_layout(stream, Path(path).stat().st_size)
        return struct.unpack("<f", stream.read(4))[0]


def arena(exe, command, *args):
    opts = dict(zip(args[::2], args[1::2]))
    model = opts["--model"]
    if opts["--opponent"] == "guide":
        assert opts["--seed"] == champions.RATING_SEED
        wins = 2500 if model == "classic" else 4096 + int(strength(model)) * 80
        return {"wins": wins, "ties": 0, "games": 8192, "win_ci95": .01}
    assert 0xc0000000 <= opts["--seed"] < champions.RATING_SEED
    return {"mean_margin": strength(model) - strength(opts["--opponent"]), "margin_ci95": 2}


def publish(directory, source):
    with patch.object(champions, "engine_call", arena):
        champions.publish(directory, None, source, 1)


def check(native):
    with TemporaryDirectory() as temp:
        root = Path(temp)
        directory = root / "champions"
        initial = make_model(root / "old.bin", 96, 1)
        uncertain = make_model(root / "uncertain.bin", 96, 3)
        winner = make_model(root / "winner.bin", 96, 8, JOINT_ACTIONS)
        wide = make_model(root / "wide.bin", 256, 15)
        publish(directory, initial)
        old = champions.roster(directory)[96]
        publish(directory, uncertain)
        assert champions.roster(directory)[96] == old
        # A failed rating calculation must leave the old winner available to readers.
        def interrupted(exe, command, *args):
            if args[3] == "guide":
                raise OSError("interrupted during calibration")
            return arena(exe, command, *args)
        with patch.object(champions, "engine_call", interrupted):
            try:
                champions.publish(directory, None, winner, 1)
            except OSError:
                pass
            else:
                raise AssertionError("Expected an interrupted calibration")
        assert champions.roster(directory)[96] == old
        assert champions.weights_path(directory, 96, old.digest).read_bytes() == initial.read_bytes()

        # Two trainers may finish at the same time. Neither update can lose the other width.
        ctx = get_context("spawn")
        jobs = [ctx.Process(target=publish, args=(directory, path)) for path in (winner, wide)]
        for job in jobs:
            job.start()
        for job in jobs:
            job.join(30)
            assert job.exitcode == 0
        entries = champions.roster(directory)
        assert set(entries) == {0, 96, 256} and entries[256].elo > entries[96].elo
        assert champions.weights_path(directory, 96, entries[96].digest).read_bytes() == winner.read_bytes()
        assert len(list(directory.glob("width-*.bin"))) == 2
        with patch.object(champions, "engine_call", side_effect=AssertionError("Repeated challenge")):
            for path in (initial, uncertain, winner):
                champions.publish(directory, None, path, 1)

        # Once the result is committed, any later run can finish publishing it without a rematch.
        stronger_wide = make_model(root / "stronger-wide.bin", 256, 21, JOINT_ACTIONS, layers=2)
        with patch.object(champions, "save_roster", side_effect=OSError("interrupted roster update")):
            try:
                publish(directory, stronger_wide)
            except OSError:
                pass
            else:
                raise AssertionError("Expected publication to stop before updating the lobby")
        assert champions.roster(directory)[256] == entries[256]
        with patch.object(champions, "engine_call", side_effect=AssertionError("Repeated challenge")):
            champions.publish(directory, None, winner, 1)
        recovered = champions.roster(directory)[256]
        assert recovered != entries[256]
        assert champions.weights_path(directory, 256, recovered.digest).read_bytes() == stronger_wide.read_bytes()
        assert len(list(directory.glob("width-*.bin"))) == 2

        (root / "move-model.bin").write_bytes(initial.read_bytes())
        (root / "out-of-tree").mkdir()
        (root / "out-of-tree" / "champions.source").write_text(str(directory) + "\n", encoding="utf-8")
        subprocess.run([native, root], check=True)


if __name__ == "__main__":
    check(sys.argv[1])
