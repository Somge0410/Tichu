"""Test publication and lobby discovery without changing the real champion directory."""
import math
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


SCRIPTED = {"guide": 0., "classic": -5.}


def value(player):
    return SCRIPTED[player] if isinstance(player, str) and player in SCRIPTED else strength(player)


def arena(exe, command, *args):
    opts = dict(zip(args[::2], args[1::2]))
    assert command == "evaluate" and opts["--deals"] == champions.LEAGUE_DEALS
    assert champions.LEAGUE_SEEDS <= opts["--seed"] < champions.LEAGUE_SEEDS + 0x10000000
    model, opponent = opts["--model"], opts["--opponent"]
    assert model != "guide", "The hand planner is always the opponent"
    # Each strength unit is a point per round in the duel and 10 round Elo in the league.
    margin = value(model) - value(opponent)
    rate = champions.expected(10 * margin)
    return {"deals": 4096, "games": 8192, "wins": round(rate * 8192), "ties": 0, "win_rate": rate,
            "win_ci95": .01, "mean_margin": margin, "margin_ci95": 2}


def fitting():
    """The league fit solves weighted least squares, finds only linked players and widens inconsistent errors."""
    def match(a, b, difference):
        result = {"deals": 4096, "games": 8192, "wins": 1, "ties": 0, "win_rate": champions.expected(difference),
                  "win_ci95": .0196, "mean_margin": 0, "margin_ci95": 2}
        return {"version": champions.LEAGUE_VERSION, "a": a, "b": b, "seed": 0, "deals": 4096, "result": result}

    # Consistent scores, even lopsided ones, are reproduced exactly along a chain from the hand planner.
    chain = champions.fit([match("A", "guide", 600), match("B", "A", -450), match("C", "D", 70)])
    assert set(chain.ratings) == {"guide", "A", "B"} and chain.chi2 < 1e-12
    assert abs(chain.ratings["A"].round_elo - 600) < 1e-6 and abs(chain.ratings["B"].round_elo - 150) < 1e-6
    # A single score of p with standard error s pins its rating to s / (p (1 - p) ln10 / 400).
    p = champions.expected(600)
    assert abs(chain.ratings["A"].error - .01 / (p * (1 - p) * math.log(10) / 400)) < 1e-6
    assert chain.ratings["B"].error > chain.ratings["A"].error
    # A > planner by 100, A = B and B = planner cannot all hold: the compromise lies between, and the
    # excess disagreement widens the errors. Results of an older league version do not count.
    triangle = champions.fit([match("A", "guide", 100), match("guide", "B", 0), match("A", "B", 0),
                              {**match("A", "B", 900), "version": champions.LEAGUE_VERSION - 1}])
    assert 0 < triangle.ratings["B"].round_elo < triangle.ratings["A"].round_elo < 100
    assert triangle.dof == 1 and triangle.chi2 > 1 and triangle.scale == triangle.chi2
    assert champions.elo(0) == 1500 and champions.elo(100) == round(1500 + 100 * champions.GAME_PER_ROUND)


def league_complete(directory):
    players = {entry.digest for entry in champions.roster(directory).values()} | {"classic", "guide"}
    pairs = {frozenset((m["a"], m["b"])) for m in champions.read_journal(directory / "matches.jsonl")}
    return all(frozenset((a, b)) in pairs for a in players for b in players if a < b)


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
        # The defended challenge adds games but cannot move the rating: the loser meets nobody else.
        defended = champions.roster(directory)[96]
        assert defended[:5] == old[:5] and defended.games == old.games + 8192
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
        assert champions.roster(directory)[96] == defended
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
        assert (entries[0].elo, entries[96].elo, entries[256].elo) == tuple(map(champions.elo, (-50, 80, 150)))
        assert league_complete(directory)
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
        assert recovered.elo == champions.elo(210) and league_complete(directory)

        # Re-rating from scratch plays every pairing again and reproduces the ratings. Their intervals
        # and game counts shrink because the retired champions' matches are gone.
        rated = {width: entry.elo for width, entry in champions.roster(directory).items()}
        (directory / "matches.jsonl").rename(root / "old-matches.jsonl")
        with patch.object(champions, "engine_call", arena), \
                patch.object(sys, "argv", ["champions.py", "rate", "--champions", str(directory), "--engine", "x"]):
            champions.main()
        assert {width: entry.elo for width, entry in champions.roster(directory).items()} == rated
        assert league_complete(directory)
        shown = subprocess.run([sys.executable, champions.__file__, "show", "--champions", directory],
                               check=True, stdout=subprocess.PIPE, text=True).stdout
        assert "Width 256" in shown and "Hand planner" in shown

        (root / "move-model.bin").write_bytes(initial.read_bytes())
        (root / "out-of-tree").mkdir()
        (root / "out-of-tree" / "champions.source").write_text(str(directory) + "\n", encoding="utf-8")
        subprocess.run([native, root], check=True)


if __name__ == "__main__":
    fitting()
    check(sys.argv[1])
