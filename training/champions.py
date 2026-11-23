"""Publish one tested move policy per width and measure its local performance Elo."""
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
RATING_SEED = 4050000000
RATING_DEALS = 4096
DUEL_DEALS = 4096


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


def measure(exe, model, width, digest, threads):
    result = engine_call(exe, "evaluate", "--model", model, "--opponent", "guide",
                         "--deals", RATING_DEALS, "--seed", RATING_SEED, "--threads", threads)
    wins, ties, games = (result[k] for k in ("wins", "ties", "games"))
    rate = (wins + .5 * ties) / games

    def elo(p):
        # Half a win and half a loss keep perfect and winless records finite.
        score = min(1., max(0., p)) * games
        return round(1500 + 400 * math.log10((score + .5) / (games - score + .5)))

    radius = result["win_ci95"]
    return Entry(width, digest, elo(rate), elo(rate - radius), elo(rate + radius), wins, ties, games)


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
        history = journal.read_text(encoding="utf-8") if journal.exists() else ""
        records = [json.loads(line) for line in history.splitlines() if line.strip()]
        if records:
            # A trainer may have stopped after committing the result but before changing the lobby.
            apply_promotion(directory, entries, records[-1])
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
        if 0 not in entries:
            entries[0] = measure(exe, "classic", 0, "classic", threads)
            save_roster(directory, entries)
        source_parts = source.parts[-3:] if source.name == "candidate.bin" else source.parts[-2:]
        label = "/".join(source_parts)
        evidence = {"width": width, "challenger": digest, "source": label,
                    "incumbent": previous.digest if previous else None}
        # Evaluate the exact bytes being published, even for a mutable best.bin input.
        temp = tempfile.NamedTemporaryFile(dir=directory, suffix=".tmp", delete=False)
        staged = Path(temp.name)
        try:
            with temp:
                temp.write(data)
            accepted = True
            if previous:
                pair = bytes.fromhex(digest + previous.digest)
                seed = 0xc0000000 + int.from_bytes(hashlib.sha256(pair).digest()[:4], "big") % 0x0fff0000
                result = engine_call(exe, "evaluate", "--model", staged,
                                     "--opponent", weights_path(directory, width, previous.digest),
                                     "--deals", DUEL_DEALS, "--seed", seed, "--threads", threads)
                accepted = result["mean_margin"] > result["margin_ci95"]
                evidence.update(seed=seed, result=result)
            if accepted:
                entry = measure(exe, staged, width, digest, threads)
                staged.replace(weights_path(directory, width, digest))
                evidence["entry"] = entry
            evidence["accepted"] = accepted
            record = json.dumps(evidence, separators=(",", ":")) + "\n"
            log_tmp = journal.with_suffix(".tmp")
            log_tmp.write_text(history + record, encoding="utf-8")
            replace_index(log_tmp, journal)
            if accepted:
                apply_promotion(directory, entries, evidence)
                print(f"Width {width} champion updated | {entry.elo} arena Elo", flush=True)
            else:
                print(f"Width {width} champion retained | challenge {result['mean_margin']:+.1f} "
                      f"+/- {result['margin_ci95']:.1f} points", flush=True)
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
