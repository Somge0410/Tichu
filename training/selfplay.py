"""Continuous on-policy training of every Chahar Toranj decision.

The engine plays shard after shard with the current network at all four seats while the learner trains on
the newest results. The engine always plays an exponential moving average of the learner's weights, so
choices the network starts to overrate are played and corrected on the next shards.

Teacher "pairs" (default): the engine replays sampled decisions with one alternative on the same deal and
records the difference in final team margins, in units of 100 points. The learner fits the difference of the
two scores to it, for plays, passes and bombs as well as declarations, exchanges, wishes and Azhdaha gifts.
The luck of the deal cancels within a pair, so even a choice worth a few points gets a clear signal. With
--returns-every N, every Nth shard is exploring self-play instead, and its strategic decisions also regress
on the round's final margin, which reaches alternatives a pair rarely compares.

Teacher "returns": Deep Monte Carlo self-play only. Every recorded decision regresses on its team's final
margin. That signal is noisy and only corrects large mistakes.

Round returns need a value of the position, which exists only in the learner. It absorbs how good a position
is, so the saved network only has to rank the choices within it.
"""
import argparse
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import time

os.environ.setdefault("OPENBLAS_NUM_THREADS", "2")
os.environ.setdefault("OMP_NUM_THREADS", "2")
import numpy as np
from champions import CHAMPIONS, engine_call, file_lock, publish
from model_format import JOINT_ACTIONS, MOVE_ACTIONS, STATES
from train import (ROOT, atomic_json, copy_model, find_engine, forward_pair, joint_weights, open_data,
                   pair_gradients, read_model, resize_network, suit_permutations, write_model)

MAGIC = b"TORANJQ1"
SEED_STRIDE = 0x10000000
PAIR_SEEDS = 0x20000000
DRAGON_GIFT = 133
PAIR = np.dtype([("deal", "<u4"), ("target", "<f4"), ("state", "<f2", STATES), ("first", "<f2", JOINT_ACTIONS),
                 ("second", "<f2", JOINT_ACTIONS)])
DEFAULTS = dict(teacher="pairs", deals=8192, pair_deals=2048, branches=8, returns_every=0, epsilon=.03, keep=.5,
                ema=.999, huber=2.5, eval_every=16, eval_deals=4096, seed=1, publish=True, value_lr=1e-3,
                value_width=128, warmup=2, scope="strategy")
TEACHER_DEFAULTS = {"pairs": dict(lr=1e-4, batch=2048, ratio=4., buffer=500_000),
                    "returns": dict(lr=5e-5, batch=4096, ratio=2., buffer=1_000_000)}


def strategic(rows, field="action"):
    """Declarations, exchanges, wishes and Azhdaha gifts, as opposed to plays, passes and bombs."""
    action = rows[field]
    return (action[:, MOVE_ACTIONS:MOVE_ACTIONS + 7] != 0).any(axis=1) | (action[:, DRAGON_GIFT] != 0)


def shard_rows(path):
    with path.open("rb") as stream:
        magic, ns, na = struct.unpack("<8sII", stream.read(16))
    if magic != MAGIC or ns != STATES or na != JOINT_ACTIONS:
        raise ValueError(f"Invalid self-play shard {path}")
    dtype = np.dtype([("deal", "<u4"), ("target", "<f4"), ("state", "<f2", ns), ("action", "<f2", na)])
    if (path.stat().st_size - 16) % dtype.itemsize:
        raise ValueError(f"Truncated self-play shard {path}")
    return np.memmap(path, mode="r", offset=16, dtype=dtype)


def return_rows(path):
    return np.array(shard_rows(path))


def pair_rows(path):
    """Paired comparisons in 16-bit form, which holds every input exactly enough and halves the memory."""
    data = open_data(path)
    rows = np.empty(len(data), PAIR)
    rows["deal"], rows["target"] = data["deal"], data["return_diff"]
    for key in ("state", "first", "second"):
        rows[key] = data[key]
    del data  # Releases the mapping so the file can be removed.
    return rows


def forward_single(weights, state, action, xp):
    """Score one action per row. Returns the scores and every hidden activation."""
    hidden = [xp.maximum(state @ weights[0] + action @ weights[1] + weights[2], 0)]
    for index in range(3, len(weights) - 2, 2):
        hidden.append(xp.maximum(hidden[-1] @ weights[index] + weights[index + 1], 0))
    return hidden[-1] @ weights[-2] + action @ weights[-1], hidden


def single_gradients(weights, state, action, hidden, delta):
    grads = [None] * len(weights)
    grads[-2:] = [hidden[-1].T @ delta, action.T @ delta]
    d = (delta[:, None] * weights[-2]) * (hidden[-1] > 0)
    for layer in range(len(hidden) - 1, 0, -1):
        index = 3 + 2 * (layer - 1)
        grads[index] = hidden[layer - 1].T @ d
        grads[index + 1] = d.sum(axis=0)
        d = (d @ weights[index].T) * (hidden[layer - 1] > 0)
    grads[:3] = [state.T @ d, action.T @ d, d.sum(axis=0)]
    return grads


def value_forward(value, state, xp):
    hidden = xp.maximum(state @ value[0] + value[1], 0)
    return hidden @ value[2] + value[3], hidden


def value_gradients(value, state, hidden, delta):
    d = (delta[:, None] * value[2]) * (hidden > 0)
    return [state.T @ d, d.sum(axis=0), hidden.T @ delta, delta.sum()]


class Replay:
    """The newest rows of one kind, held in memory and sampled uniformly. Each shard file is removed once read."""

    def __init__(self, capacity, load, keep=None):
        self.capacity, self.load, self.keep, self.shards = capacity, load, keep, []

    def add(self, path):
        rows = self.load(path)
        path.unlink()
        if self.keep is not None:
            rows = rows[self.keep(rows)]
        self.shards.append(rows)
        while len(self.shards) > 1 and sum(len(r) for r in self.shards[1:]) >= self.capacity:
            self.shards.pop(0)
        return len(rows)

    def __len__(self):
        return sum(len(r) for r in self.shards)

    def batch(self, rng, size):
        sizes = np.array([len(r) for r in self.shards])
        picks = rng.integers(sizes.sum(), size=size)
        bounds = np.cumsum(sizes)
        owner = np.searchsorted(bounds, picks, side="right")
        return np.concatenate([self.shards[k][picks[owner == k] - (bounds[k] - sizes[k])] for k in np.unique(owner)])


class Learner:
    def __init__(self, weights, config, xp, seed):
        self.xp, self.config = xp, config
        self.weights = [xp.asarray(w, dtype=xp.float32) for w in weights]
        self.average = [w.copy() for w in self.weights]
        self.m = [xp.zeros_like(w) for w in self.weights]
        self.v = [xp.zeros_like(w) for w in self.weights]
        self.step = 0
        self.rng = np.random.default_rng(seed)
        self.maps = suit_permutations(STATES, JOINT_ACTIONS, xp)
        self.errors = {"pairs": [0., 0], "returns": [0., 0]}
        width = config["value_width"]
        self.value = [xp.asarray(self.rng.standard_normal((STATES, width)) / STATES ** .5, dtype=xp.float32),
                      xp.zeros(width, xp.float32), xp.zeros(width, xp.float32), xp.zeros((), xp.float32)]
        self.value_m = [xp.zeros_like(w) for w in self.value]
        self.value_v = [xp.zeros_like(w) for w in self.value]
        self.value_step = 0

    @staticmethod
    def adam(xp, tensors, grads, first, second, rate):
        for w, g, m, v in zip(tensors, grads, first, second):
            m *= .9
            m += .1 * g
            v *= .999
            v += .001 * g * g
            w -= rate * m / (xp.sqrt(v) + 1e-8)

    def inputs(self, rows, *fields):
        """Rows as float32 arrays, every card field rotated by one random suit permutation."""
        si, ai = self.maps[self.rng.integers(len(self.maps))]
        state = self.xp.asarray(np.ascontiguousarray(rows["state"])).astype(self.xp.float32)[:, si]
        actions = [self.xp.asarray(np.ascontiguousarray(rows[f])).astype(self.xp.float32)[:, ai] for f in fields]
        return state, actions, self.xp.asarray(np.ascontiguousarray(rows["target"]))

    def delta(self, kind, error):
        self.errors[kind][0] += float(error @ error)
        self.errors[kind][1] += len(error)
        # Huber loss keeps a single extreme declaration swing from dominating a minibatch.
        return self.xp.clip(error, -self.config["huber"], self.config["huber"]) / len(error)

    def pair_gradients(self, rows):
        """Fit Q(s,a) - Q(s,b) to the difference in final team margins on the same deal."""
        state, (a, b), target = self.inputs(rows, "first", "second")
        prediction, first, second = forward_pair(self.weights, state, a, b, self.xp)
        return pair_gradients(self.weights, state, a, b, first, second, self.delta("pairs", prediction - target))

    def return_gradients(self, rows, network):
        """Fit Q(s,a) + V(s) to the round's final margin. V learns here; the network's gradient is returned."""
        xp, cfg = self.xp, self.config
        state, (action,), target = self.inputs(rows, "action")
        prediction, hidden = forward_single(self.weights, state, action, xp)
        baseline, value_hidden = value_forward(self.value, state, xp)
        delta = self.delta("returns", prediction + baseline - target)
        self.value_step += 1
        self.adam(xp, self.value, value_gradients(self.value, state, value_hidden, delta), self.value_m, self.value_v,
                  cfg["value_lr"] * (1 - .999 ** self.value_step) ** .5 / (1 - .9 ** self.value_step))
        if not network:
            return None
        grads = single_gradients(self.weights, state, action, hidden, delta)
        if cfg["scope"] == "strategy":
            # Only the strategic action rows and their direct scores learn from returns. Plays, passes and bombs
            # carry zeros there, so round returns leave their scores alone.
            for index, grad in enumerate(grads):
                if index == 1 or index == len(grads) - 1:
                    grad[:MOVE_ACTIONS] = 0
                else:
                    grad[...] = 0
        return grads

    def train(self, pairs=None, returns=None, network=True):
        """One step on a minibatch of comparisons, of round returns, or both. With network=False round returns
        only teach the value head."""
        grads = self.pair_gradients(pairs) if pairs is not None else None
        if returns is not None:
            extra = self.return_gradients(returns, network)
            if extra is not None:
                grads = extra if grads is None else [g + e for g, e in zip(grads, extra)]
        if grads is None:
            return
        self.step += 1
        self.adam(self.xp, self.weights, grads, self.m, self.v,
                  self.config["lr"] * (1 - .999 ** self.step) ** .5 / (1 - .9 ** self.step))
        decay = self.config["ema"]
        for w, avg in zip(self.weights, self.average):
            avg += (1 - decay) * (w - avg)  # Exact for weights that did not move.

    def host(self, tensors):
        return [np.asarray(t if self.xp is np else self.xp.asnumpy(t), dtype=np.float32) for t in tensors]

    def rmse(self, kind):
        squared, seen = self.errors[kind]
        self.errors[kind] = [0., 0]
        return round((squared / seen) ** .5, 4) if seen else None

    def groups(self):
        return (self.weights, self.m, self.v, self.average, self.value, self.value_m, self.value_v)

    def save(self, path):
        tensors = [t for group in self.groups() for t in self.host(group)]
        np.savez(path.with_suffix(".tmp.npz"), step=self.step, value_step=self.value_step, *tensors)
        path.with_suffix(".tmp.npz").replace(path)

    def load(self, path):
        with np.load(path) as saved:
            self.step, self.value_step = int(saved["step"]), int(saved["value_step"])
            index = 0
            for group in self.groups():
                group[:] = [self.xp.asarray(saved[f"arr_{index + i}"]) for i in range(len(group))]
                index += len(group)


def array_module(device):
    if device != "cuda":
        return np
    for variable, directory in (("CUPY_CACHE_DIR", "cupy-cache"), ("CUDA_CACHE_PATH", "cuda-cache")):
        Path(os.environ.setdefault(variable, str(ROOT / "out" / directory))).mkdir(parents=True, exist_ok=True)
    local = ROOT / "out" / "training-cuda-libs"
    if local.is_dir():
        sys.path.append(str(local))
    import cupy
    cupy.zeros(1)
    return cupy


def configure(args):
    teacher = args.teacher or DEFAULTS["teacher"]
    if teacher not in TEACHER_DEFAULTS:
        raise ValueError("--teacher is pairs or returns")
    defaults = {**DEFAULTS, **TEACHER_DEFAULTS[teacher], "teacher": teacher}
    cfg = {k: getattr(args, k) if getattr(args, k) is not None else v for k, v in defaults.items()}
    if cfg["scope"] not in ("strategy", "all"):
        raise ValueError("--scope is strategy or all")
    if not 0 <= cfg["epsilon"] <= 1 or not 0 < cfg["keep"] <= 1 or not 0 < cfg["ema"] < 1 or cfg["ratio"] <= 0:
        raise ValueError("Invalid exploration, sampling, averaging or replay ratio")
    if min(cfg[k] for k in ("deals", "pair_deals", "branches", "batch", "buffer", "eval_every", "eval_deals")) < 1:
        raise ValueError("Deal, branch, batch, buffer and evaluation counts must be positive")
    if cfg["branches"] > 256:
        raise ValueError("Use at most 256 branches per deal")
    if cfg["returns_every"] == 1 or cfg["returns_every"] < 0 or (teacher == "returns" and cfg["returns_every"]):
        raise ValueError("--returns-every is 0 or at least 2, and only mixes round returns into paired training")
    return cfg


def run(args):
    folder, exe = args.run.resolve(), args.engine.resolve()
    if not exe.is_file():
        raise ValueError("Build the ToranjAI CMake target and pass its path with --engine")
    state_file = folder / "run.json"
    if args.resume:
        state = json.loads(state_file.read_text(encoding="utf-8"))
        cfg = state["config"]
        # Runs from before paired comparisons used plain Deep Monte Carlo with fixed-size shards.
        for key, value in (("teacher", "returns"), ("returns_every", 0), ("pair_deals", DEFAULTS["pair_deals"]),
                           ("branches", DEFAULTS["branches"]), ("scope", "all")):
            cfg.setdefault(key, value)
        state.setdefault("dealt", dict(pairs=0, returns=state["shards"] * cfg["deals"]))
        state.setdefault("return_shards", state["shards"] if cfg["teacher"] == "returns" else 0)
    else:
        if not args.init:
            raise ValueError("Start a new run with --init CHECKPOINT")
        if folder.exists() and any(p.name != ".selfplay.lock" for p in folder.iterdir()):
            raise ValueError("Use --resume for an existing run or choose a new --run directory")
        cfg = configure(args)
        weights = joint_weights(read_model(args.init))
        if args.width or args.layers:
            weights = resize_network(weights, args.width or weights[0].shape[1],
                                     args.layers or 1 + (len(weights) - 5) // 2, cfg["seed"])
        folder.mkdir(parents=True, exist_ok=True)
        write_model(folder / "reference.bin", weights)
        write_model(folder / "current.bin", weights)
        copy_model(folder / "current.bin", folder / "best.bin")
        state = dict(version=1, config=cfg, shards=0, generated=0, trained=0, steps=0, history=[], evaluations=0,
                     dealt=dict(pairs=0, returns=0), return_shards=0)
        atomic_json(state_file, state)
    xp = array_module(args.device)
    learner = Learner(read_model(folder / "current.bin"), cfg, xp, cfg["seed"] + state["shards"])
    if (folder / "learner.npz").exists():
        learner.load(folder / "learner.npz")
    pairs_teach = cfg["teacher"] == "pairs"
    replays = dict(pairs=Replay(cfg["buffer"], pair_rows),
                   returns=Replay(cfg["buffer"], return_rows, strategic if cfg["scope"] == "strategy" else None))
    main = replays["pairs" if pairs_teach else "returns"]
    base = (cfg["seed"] * 2654435761) % SEED_STRIDE
    deadline = time.monotonic() + args.hours * 3600 if args.hours else None
    if pairs_teach:
        lesson = f"paired comparisons on {cfg['pair_deals']:,} deals per shard, up to {cfg['branches']} per deal"
        if cfg["returns_every"]:
            lesson += (f" | every {cfg['returns_every']}th shard {cfg['deals']:,} rounds of self-play, whose "
                       f"{'strategic decisions' if cfg['scope'] == 'strategy' else 'decisions'} also learn from "
                       f"round returns")
    else:
        lesson = (f"round returns, epsilon {cfg['epsilon']}, {cfg['deals']:,} deals per shard | learns "
                  f"{'strategic decisions' if cfg['scope'] == 'strategy' else 'every decision'}")
    print(f"Run {folder} | width {learner.weights[0].shape[1]} | {(len(learner.weights) - 3) // 2} hidden layers | "
          f"{args.device} | {lesson}", flush=True)

    def kind_of(index):
        if not pairs_teach or (cfg["returns_every"] and index % cfg["returns_every"] == 0):
            return "returns"
        return "pairs"

    def start_shard():
        index = state["shards"] + 1
        kind = kind_of(index)
        count = cfg["pair_deals"] if kind == "pairs" else cfg["deals"]
        seed = base + state["dealt"][kind]
        if seed + count >= SEED_STRIDE:
            raise ValueError("This run has used up its seed range")
        output = folder / f"shard-{index:06}.partial"
        current = folder / "current.bin"
        if kind == "pairs":
            # The current network plays every seat, including the opposing team of mixed deals.
            command = [exe, "sample", "--joint", "--model", current, "--sparring", current, "--deals", count,
                       "--branches", cfg["branches"], "--seed", PAIR_SEEDS + seed]
        else:
            command = [exe, "selfplay", "--model", current, "--deals", count, "--seed", seed,
                       "--epsilon", cfg["epsilon"], "--keep", cfg["keep"]]
        command += ["--threads", args.threads, "--output", output]
        return index, kind, count, output, subprocess.Popen([str(c) for c in command], stdout=subprocess.PIPE, text=True)

    def evaluate(opponent, offset):
        seed = 0xB0000000 + (state["evaluations"] * 2 + offset) * cfg["eval_deals"]
        return engine_call(exe, "evaluate", "--model", folder / "current.bin", "--opponent", opponent,
                           "--deals", cfg["eval_deals"], "--seed", seed % 0xF0000000, "--threads", args.threads)

    def train_once():
        returns = replays["returns"].batch(batch_rng, cfg["batch"]) if len(replays["returns"]) else None
        pairs = replays["pairs"].batch(batch_rng, cfg["batch"]) if pairs_teach else None
        # Until the value head has seen --warmup shards of round returns, they only teach the head.
        learner.train(pairs, returns, network=state["return_shards"] > cfg["warmup"])
        state["trained"] += cfg["batch"]

    batch_rng = np.random.default_rng(cfg["seed"] * 7 + state["shards"])
    job = start_shard()
    started = time.monotonic()
    while True:
        index, kind, count, output, process = job
        # Train while the engine plays, never more than the replay ratio allows.
        while process.poll() is None:
            if len(main) and state["trained"] < cfg["ratio"] * state["generated"]:
                train_once()
            else:
                time.sleep(.02)
        stdout, _ = process.communicate()
        if process.returncode:
            raise subprocess.CalledProcessError(process.returncode, kind)
        summary = json.loads(stdout)
        shard = output.with_suffix(".dat")
        output.replace(shard)
        added = replays[kind].add(shard)
        state["shards"] = index
        state["dealt"][kind] += count
        if replays[kind] is main:
            state["generated"] += added
        if kind == "returns":
            state["return_shards"] += 1
        # The engine always plays the averaged weights.
        write_model(folder / "current.bin", learner.host(learner.average))
        learner.save(folder / "learner.npz")
        record = dict(shard=index, kind=kind, samples=summary.get("pairs", summary.get("samples")), kept=added,
                      decisions=summary["decisions"], trained=state["trained"], steps=learner.step,
                      pair_rmse=learner.rmse("pairs"), rmse=learner.rmse("returns"),
                      minutes=round((time.monotonic() - started) / 60, 1))
        if index % cfg["eval_every"] == 0:
            state["evaluations"] += 1
            versus_start = evaluate(folder / "reference.bin", 0)
            versus_best = evaluate(folder / "best.bin", 1)
            record["vs_start"] = [round(versus_start["mean_margin"], 2), round(versus_start["margin_ci95"], 2)]
            record["vs_best"] = [round(versus_best["mean_margin"], 2), round(versus_best["margin_ci95"], 2)]
            if versus_best["mean_margin"] > versus_best["margin_ci95"]:
                copy_model(folder / "current.bin", folder / "best.bin")
                record["best"] = True
                if cfg["publish"]:
                    publish(args.champions, exe, folder / "best.bin", args.threads)
        state["history"].append(record)
        state["steps"] = learner.step
        atomic_json(state_file, state)
        unit = "comparisons" if kind == "pairs" else "decisions"
        line = f"Shard {index}: {record['samples']:,} {unit} | {learner.step:,} steps"
        for label, key in (("pair rmse", "pair_rmse"), ("return rmse", "rmse")):
            if record[key] is not None:
                line += f" | {label} {record[key]}"
        line += f" | {record['minutes']} min"
        if "vs_start" in record:
            line += (f" | vs start {record['vs_start'][0]:+.1f} +/- {record['vs_start'][1]:.1f} | vs best "
                     f"{record['vs_best'][0]:+.1f} +/- {record['vs_best'][1]:.1f}" + (" | new best" if "best" in record else ""))
        print(line, flush=True)
        if (deadline and time.monotonic() >= deadline) or (args.shards and index >= args.shards):
            break
        job = start_shard()
    print(f"Best checkpoint: {folder / 'best.bin'}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--engine", type=Path, default=find_engine())
    parser.add_argument("--run", type=Path, default=ROOT / "out" / "selfplay")
    parser.add_argument("--init", type=Path, help="checkpoint to start from")
    parser.add_argument("--resume", action="store_true")
    parser.add_argument("--champions", type=Path, default=CHAMPIONS)
    parser.add_argument("--device", choices=("cpu", "cuda"), default="cpu")
    parser.add_argument("--threads", type=int, default=max(1, (os.cpu_count() or 2) - 2))
    parser.add_argument("--hours", type=float, help="stop after this long")
    parser.add_argument("--shards", type=int, help="stop after this many shards in total")
    parser.add_argument("--width", type=int, help="widen the starting checkpoint")
    parser.add_argument("--layers", type=int, help="deepen the starting checkpoint")
    parser.add_argument("--teacher", choices=tuple(TEACHER_DEFAULTS),
                        help="pairs (default) learns from paired comparisons; returns from round results alone")
    for name, kind in (("deals", int), ("pair_deals", int), ("branches", int), ("returns_every", int),
                       ("epsilon", float), ("keep", float), ("lr", float), ("batch", int), ("buffer", int),
                       ("ratio", float), ("ema", float), ("huber", float), ("eval_every", int), ("eval_deals", int),
                       ("seed", int), ("value_lr", float), ("value_width", int), ("warmup", int)):
        parser.add_argument("--" + name.replace("_", "-"), dest=name, type=kind)
    parser.add_argument("--scope", choices=("strategy", "all"),
                        help="what round returns teach: strategy (default) leaves play, pass and bomb scores to "
                             "the paired comparisons; all teaches every decision")
    parser.add_argument("--no-publish", dest="publish", action="store_false", default=None,
                        help="keep improved checkpoints out of the width champion ladder")
    args = parser.parse_args()
    if not (args.hours or args.shards):
        parser.error("Choose --hours or --shards")
    if args.resume and any(getattr(args, k) is not None for k in (*DEFAULTS, *TEACHER_DEFAULTS["pairs"])):
        parser.error("A resumed run keeps its saved configuration")
    try:
        with file_lock(args.run.resolve() / ".selfplay.lock"):
            run(args)
    except (ValueError, OSError, subprocess.CalledProcessError, ImportError) as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
