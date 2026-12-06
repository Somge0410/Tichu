"""Publish one tested move policy per width and rate every champion in a league of duplicate matches."""
import argparse
from contextlib import contextmanager
import errno
import hashlib
import io
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile
import time
from typing import NamedTuple

from model_format import MODEL_ACTIONS, read_layout


CHAMPIONS = Path(__file__).resolve().parents[1] / "models" / "champions"
HEADER = "TICHU_CHAMPIONS_1"
# The hand planner anchors the scale at 1500 Elo.
ANCHOR = "guide"
# Increase this when the rules or the scripted bots change. Results of older versions then stop counting.
LEAGUE_VERSION = 1
LEAGUE_DEALS = 4096
LEAGUE_SEEDS = 0xE0000000
# Ratings first measure round Elo: the logistic share of rounds won, ties counting half. The lobby shows game
# Elo for matches to 1000 points. Measured on the width-512 champion against its predecessor: 54.2% +/- 0.7%
# of 16,384 rounds (29 round Elo) and 60.9% +/- 1.9% of 2,048 games (77 game Elo), so 2.64 +/- 0.6.
GAME_PER_ROUND = 2.64


def find_engine():
    name = "ToranjAI.exe" if os.name == "nt" else "ToranjAI"
    for directory in ("release", "headless", "ai-train"):
        exe = CHAMPIONS.parents[1] / "out" / "build" / directory / name
        if exe.is_file():
            return exe
    return Path(name)


def engine_call(exe, *args):
    result = subprocess.run([str(exe), *map(str, args)], stdout=subprocess.PIPE, text=True, check=True)
    return json.loads(result.stdout)


@contextmanager
def file_lock(path, wait=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a+b") as lock:
        if os.name == "nt":
            import msvcrt
            if lock.tell() == 0:
                lock.write(b"0")
                lock.flush()
            lock.seek(0)
            while True:
                try:
                    msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
                    break
                except OSError as error:
                    if not wait or error.errno not in (errno.EACCES, errno.EAGAIN, errno.EDEADLK):
                        raise
                    time.sleep(.15)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX | (0 if wait else fcntl.LOCK_NB))
        yield


class Entry(NamedTuple):
    width: int
    digest: str
    elo: int
    low: int
    high: int
    wins: int
    ties: int
    games: int


def roster(directory):
    file = directory / "roster.tsv"
    if not file.is_file():
        return {}
    lines = file.read_text(encoding="ascii").splitlines()
    if not lines or lines[0] != HEADER:
        raise ValueError(f"Incompatible bot roster in {file}")
    entries = {}
    for line in lines[1:]:
        width, digest, *numbers = line.split("\t")
        entry = Entry(int(width), digest, *map(int, numbers))
        if entry.width in entries or not 0 <= entry.width <= 1024:
            raise ValueError(f"Invalid width in {file}")
        if not (digest == "classic" if entry.width == 0 else
                len(digest) == 64 and all(c in "0123456789abcdef" for c in digest)):
            raise ValueError(f"Invalid checkpoint in {file}")
        entries[entry.width] = entry
    return entries


def weights_path(directory, width, digest):
    return directory / f"width-{width}-{digest}.bin"


def replace_index(tmp, target):
    # Windows readers can briefly hold the destination open without delete sharing.
    for attempt in range(11):
        try:
            tmp.replace(target)
            return
        except PermissionError as error:
            if getattr(error, "winerror", None) not in (5, 32, 33) or attempt == 10:
                raise
            time.sleep(.04 * (attempt + 1))


def save_roster(directory, entries):
    lines = [HEADER, *("\t".join(map(str, entries[w])) for w in sorted(entries))]
    path = directory / "roster.tsv"
    tmp = path.with_suffix(".tmp")
    tmp.write_text("\n".join(lines) + "\n", encoding="ascii")
    replace_index(tmp, path)


def apply_promotion(directory, entries, record):
    if "entry" not in record:
        return
    entry = Entry(*record["entry"])
    if entries.get(entry.width) != entry:
        entries[entry.width] = entry
        save_roster(directory, entries)
    retired = record["incumbent"]
    if retired and len(retired) == 64 and all(c in "0123456789abcdef" for c in retired):
        try:
            weights_path(directory, entry.width, retired).unlink(missing_ok=True)
        except PermissionError:
            pass  # The lobby can still be finishing a read of the old checkpoint.


def read_journal(path):
    if not path.exists():
        return []
    return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]


def append_journal(path, record):
    # Rewrite the whole file atomically, so readers never see half a line.
    history = path.read_text(encoding="utf-8") if path.exists() else ""
    tmp = path.with_suffix(".tmp")
    tmp.write_text(history + json.dumps(record, separators=(",", ":")) + "\n", encoding="utf-8")
    replace_index(tmp, path)


def match_seed(a, b):
    key = "\n".join(sorted((a, b))).encode("ascii")
    return LEAGUE_SEEDS + int.from_bytes(hashlib.sha256(key).digest()[:4], "big") % 0x0fff0000


def counts(match):
    return match.get("version") == LEAGUE_VERSION and match["a"] != match["b"]


def oriented(match, player):
    """The mean round margin and its 95% radius from one player's side of the table."""
    result = match["result"]
    sign = 1 if match["a"] == player else -1
    return sign * result["mean_margin"], result["margin_ci95"]


def play_match(directory, exe, matches, first, second, threads):
    """Play two (id, engine name, label) players on duplicate deals once per league version."""
    (a, model, label_a), (b, opponent, label_b) = first, second
    seed = match_seed(a, b)
    for match in matches:
        if counts(match) and {match["a"], match["b"]} == {a, b} and match["seed"] == seed \
                and match["deals"] == LEAGUE_DEALS:
            return match
    result = engine_call(exe, "evaluate", "--model", model, "--opponent", opponent,
                         "--deals", LEAGUE_DEALS, "--seed", seed, "--threads", threads)
    match = {"version": LEAGUE_VERSION, "a": a, "b": b, "seed": seed, "deals": LEAGUE_DEALS, "result": result}
    append_journal(directory / "matches.jsonl", match)
    matches.append(match)
    print(f"League | {label_a} vs {label_b} | {result['mean_margin']:+.1f} +/- {result['margin_ci95']:.1f} "
          "points per round", flush=True)
    return match


def complete_league(directory, exe, entries, matches, threads, newcomer=None):
    """Play every pairing among the champions, Classic, the hand planner and an optional newcomer."""
    players = [(e.digest, weights_path(directory, w, e.digest), f"width {w}") for w, e in sorted(entries.items()) if w]
    if newcomer:
        players.insert(0, newcomer)
    # The scripted bots go last, so they are always the opponent.
    players += [("classic", "classic", "classic"), (ANCHOR, ANCHOR, "hand planner")]
    for i, first in enumerate(players):
        for second in players[i + 1:]:
            play_match(directory, exe, matches, first, second, threads)


class Rating(NamedTuple):
    round_elo: float  # Logistic share of rounds won against the hand planner, in Elo
    error: float  # Standard error of round_elo


class League(NamedTuple):
    ratings: dict
    chi2: float
    dof: int
    scale: float
    residuals: list  # (a, b, standardized residual)


def invert(matrix):
    n = len(matrix)
    rows = [row[:] + [float(i == j) for j in range(n)] for i, row in enumerate(matrix)]
    for col in range(n):
        pivot = max(range(col, n), key=lambda r: abs(rows[r][col]))
        rows[col], rows[pivot] = rows[pivot], rows[col]
        lead = rows[col][col]
        rows[col] = [x / lead for x in rows[col]]
        for r in range(n):
            factor = rows[r][col]
            if r != col and factor:
                rows[r] = [x - factor * y for x, y in zip(rows[r], rows[col])]
    return [row[n:] for row in rows]


def expected(difference):
    """Share of rounds won with a round Elo advantage, ties counting half."""
    return 1 / (1 + 10 ** (-difference / 400))


def fit(matches):
    """Rate every player linked to the hand planner by Bradley-Terry on duplicate round scores.

    Each match says that a won the share expected(r[a] - r[b]) of its rounds, within the paired standard
    error the engine reports. The hand planner has r = 0. Point margins would be more precise per match, but
    they stop adding up across large gaps: the planner beats Classic by more than the networks' margins
    against both imply. Scores near 0 or 1 carry little weight here, as they say little about how large a
    gap is. When results disagree more than their errors allow, for example A > B > C > A, all errors grow
    by the square root of the excess (the Birge ratio)."""
    games = []
    for match in matches:
        if counts(match):
            result = match["result"]
            # Identical policies tie every pair exactly. A floor keeps such a match finite but decisive.
            error = max((result.get("win_ci95") or 0) / 1.96, .25 / math.sqrt(result["deals"]))
            games.append((match["a"], match["b"], result["win_rate"], error * error))
    linked, frontier = {ANCHOR}, [ANCHOR]
    while frontier:
        player = frontier.pop()
        for a, b, *_ in games:
            other = b if a == player else a if b == player else None
            if other is not None and other not in linked:
                linked.add(other)
                frontier.append(other)
    games = [game for game in games if game[0] in linked]
    players = sorted(linked - {ANCHOR})
    index = {player: i for i, player in enumerate(players)}
    value = dict.fromkeys(linked, 0.)
    slope = math.log(10) / 400
    inverse = []
    # Gauss-Newton on the weighted squared score errors. Steps are capped so lopsided scores cannot overshoot.
    for _ in range(200):
        normal = [[0.] * len(players) for _ in players]
        right = [0.] * len(players)
        for a, b, score, variance in games:
            share = expected(value[a] - value[b])
            gradient = slope * share * (1 - share)
            weight = gradient * gradient / variance
            for player, sign in ((a, 1), (b, -1)):
                if player in index:
                    normal[index[player]][index[player]] += weight
                    right[index[player]] += sign * gradient * (score - share) / variance
            if a in index and b in index:
                normal[index[a]][index[b]] -= weight
                normal[index[b]][index[a]] -= weight
        inverse = invert(normal)
        steps = [max(-200., min(200., sum(x * y for x, y in zip(row, right)))) for row in inverse]
        for player, i in index.items():
            value[player] += steps[i]
        if all(abs(step) < 1e-7 for step in steps):
            break
    residuals = [(a, b, (score - expected(value[a] - value[b])) / math.sqrt(variance))
                 for a, b, score, variance in games]
    chi2 = sum(z * z for *_, z in residuals)
    dof = len(games) - len(players)
    scale = max(1., chi2 / dof) if dof > 0 else 1.
    ratings = {player: Rating(value[player], math.sqrt(scale * inverse[i][i])) for player, i in index.items()}
    ratings[ANCHOR] = Rating(0., 0.)
    return League(ratings, chi2, dof, scale, residuals)


def elo(round_elo):
    return round(1500 + GAME_PER_ROUND * round_elo)


def rated_entry(width, digest, rating, matches):
    wins = ties = games = 0
    for match in matches:
        if counts(match) and digest in (match["a"], match["b"]):
            result = match["result"]
            games += result["games"]
            ties += result["ties"]
            wins += result["wins"] if match["a"] == digest else result["games"] - result["wins"] - result["ties"]
    radius = 1.96 * rating.error
    return Entry(width, digest, elo(rating.round_elo), elo(rating.round_elo - radius),
                 elo(rating.round_elo + radius), wins, ties, games)


def rerate(directory, entries, matches):
    """Refresh every roster rating from the recorded league matches without playing."""
    ratings = fit(matches).ratings
    players = {width: entry.digest for width, entry in entries.items()}
    if "classic" in ratings:
        players.setdefault(0, "classic")
    changed = False
    for width, digest in players.items():
        if digest in ratings:
            entry = rated_entry(width, digest, ratings[digest], matches)
            changed |= entries.get(width) != entry
            entries[width] = entry
    if changed:
        save_roster(directory, entries)


def publish(directory, exe, source, threads):
    data = source.read_bytes()
    try:
        width = read_layout(io.BytesIO(data), len(data)).width
    except ValueError as error:
        raise ValueError(f"Invalid checkpoint {source}: {error}") from error
    digest = hashlib.sha256(data).hexdigest()
    with file_lock(directory / ".league.lock", wait=True):
        entries = roster(directory)
        journal = directory / "challenges.jsonl"
        records = read_journal(journal)
        matches = read_journal(directory / "matches.jsonl")
        if records:
            # A trainer may have stopped after committing the result but before changing the lobby.
            apply_promotion(directory, entries, records[-1])
        rerate(directory, entries, matches)
        previous = entries.get(width)
        if previous and previous.digest == digest:
            active = weights_path(directory, width, digest)
            if not active.is_file():
                tmp = active.with_suffix(".tmp")
                tmp.write_bytes(data)
                tmp.replace(active)
            return
        # Each distinct run champion gets one independent challenge. On resume a
        # rejected/retired checkpoint must not get repeated chances at promotion.
        if previous and any(record["challenger"] == digest for record in records):
            return
        source_parts = source.parts[-3:] if source.name == "candidate.bin" else source.parts[-2:]
        label = "/".join(source_parts)
        evidence = {"width": width, "challenger": digest, "source": label,
                    "incumbent": previous.digest if previous else None}
        # Evaluate the exact bytes being published, even for a mutable best.bin input.
        temp = tempfile.NamedTemporaryFile(dir=directory, suffix=".tmp", delete=False)
        staged = Path(temp.name)
        challenger = (digest, staged, f"width {width} challenger")
        try:
            with temp:
                temp.write(data)
            accepted = True
            if previous:
                incumbent = (previous.digest, weights_path(directory, width, previous.digest), f"width {width}")
                duel = play_match(directory, exe, matches, challenger, incumbent, threads)
                margin, radius = oriented(duel, digest)
                accepted = margin > radius
                evidence.update(seed=duel["seed"], result=duel["result"])
            if accepted:
                # Only champions join the league. The newcomer meets every member before its rating counts.
                complete_league(directory, exe, entries, matches, threads, challenger)
                entry = rated_entry(width, digest, fit(matches).ratings[digest], matches)
                staged.replace(weights_path(directory, width, digest))
                evidence["entry"] = entry
            evidence["accepted"] = accepted
            append_journal(journal, evidence)
            if accepted:
                apply_promotion(directory, entries, evidence)
            # A defended challenge still adds to the incumbent's game count.
            rerate(directory, entries, matches)
            if accepted:
                print(f"Width {width} champion updated | {entries[width].elo} game Elo", flush=True)
            else:
                print(f"Width {width} champion retained | challenge {margin:+.1f} +/- {radius:.1f} points",
                      flush=True)
        finally:
            staged.unlink(missing_ok=True)


def sync_runs(directory, exe, manifests, bundled, threads):
    publish(directory, exe, bundled, threads)
    for manifest in sorted(set(manifests)):
        state = json.loads(manifest.read_text(encoding="utf-8"))
        start_promoted = state.get("joint_start", {}).get("promoted", False)
        if state.get("version") != 1 or not (state.get("completed") or start_promoted):
            continue
        # Read immutable generation paths from the atomically committed run manifest.
        paths = ["joint-start.bin"] if start_promoted else []
        paths.extend(f"g{g['generation']:04}/candidate.bin" for g in state["history"] if g["promoted"])
        if state["champion"] != "guide" and state["champion"] not in paths:
            paths.append(state["champion"])
        for name in paths:
            publish(directory, exe, manifest.parent / name, threads)


def report(entries, league):
    names = {entry.digest: "Classic" if width == 0 else f"Width {width}" for width, entry in entries.items()}
    names[ANCHOR] = "Hand planner"
    print(f"{'Bot':<14}{'Game Elo':>9}{'95% range':>15}{'Round Elo':>11}{'Rounds won vs planner':>23}")
    rated = sorted((rating.round_elo, player) for player, rating in league.ratings.items() if player in names)
    for value, player in reversed(rated):
        radius = 1.96 * league.ratings[player].error
        span = f"[{elo(value - radius)}, {elo(value + radius)}]"
        print(f"{names[player]:<14}{elo(value):>9}{span:>15}{value:>+11.0f}{expected(value):>23.1%}")
    print(f"Fit: chi-square {league.chi2:.1f} over {league.dof} degrees of freedom, errors scaled by "
          f"{math.sqrt(league.scale):.2f}. Game Elo is {GAME_PER_ROUND:.2f} x round Elo.")
    # Retired champions still anchor the fit, so their matches count, but only active bots are named.
    worst = sorted(league.residuals, key=lambda r: -abs(r[2]))[:3]
    for a, b, z in worst:
        if abs(z) > 2:
            print(f"Disagreement: {names.get(a, a[:8])} vs {names.get(b, b[:8])} deviates by {z:+.1f} sigma")


def main():
    parser = argparse.ArgumentParser(description="Rate the width champions in a league of duplicate matches.")
    parser.add_argument("command", choices=("rate", "show"),
                        help="rate plays every missing pairing first; show only refits recorded matches")
    parser.add_argument("--champions", type=Path, default=CHAMPIONS)
    parser.add_argument("--engine", type=Path)
    parser.add_argument("--threads", type=int, default=max(1, (os.cpu_count() or 2) - 2))
    args = parser.parse_args()
    with file_lock(args.champions / ".league.lock", wait=True):
        entries = roster(args.champions)
        matches = read_journal(args.champions / "matches.jsonl")
        records = read_journal(args.champions / "challenges.jsonl")
        if records:
            apply_promotion(args.champions, entries, records[-1])
        if args.command == "rate":
            complete_league(args.champions, (args.engine or find_engine()).resolve(), entries, matches, args.threads)
        rerate(args.champions, entries, matches)
        report(entries, fit(matches))


if __name__ == "__main__":
    main()
