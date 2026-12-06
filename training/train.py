"""Jointly train Chahar Toranj plays, declarations, exchanges and wishes on paired round returns."""
import argparse
from itertools import permutations
from importlib.util import find_spec
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time

os.environ.setdefault("OPENBLAS_NUM_THREADS", "2")
os.environ.setdefault("OMP_NUM_THREADS", "2")
import numpy as np
from champions import CHAMPIONS, engine_call, file_lock, find_engine, publish, sync_runs
from model_format import (JOINT_ACTIONS, LEGACY_JOINT_ACTIONS, LEGACY_STATES, MOVE_ACTIONS, STATES, ModelLayout,
                          read_layout)


ROOT = Path(__file__).resolve().parents[1]
MOVE_PRIOR, STRATEGY_PRIOR, GIFT_SUIT, DRAGON_GIFT = 92, 128, 129, 133
BANK_POINTS, PLAYED_CARDS = LEGACY_STATES, LEGACY_STATES + 4


def atomic_json(path, value):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")
    tmp.replace(path)


def copy_model(source, dest):
    tmp = dest.with_suffix(".tmp")
    shutil.copyfile(source, tmp)
    tmp.replace(dest)


def sample_dims(path):
    with path.open("rb") as data:
        magic, ns, na = struct.unpack("<8sII", data.read(16))
    valid = {b"TICHUD01": (MOVE_ACTIONS,), b"TICHUD02": (LEGACY_JOINT_ACTIONS, JOINT_ACTIONS)}
    if na not in valid.get(magic, ()) or ns not in (LEGACY_STATES, STATES):
        raise ValueError(f"Invalid sample file {path}")
    return ns, na


def open_data(path):
    ns, na = sample_dims(path)
    dtype = np.dtype([("deal", "<u4"), ("state", "<f4", ns), ("first", "<f4", na),
                      ("second", "<f4", na), ("return_diff", "<f4")])
    if (path.stat().st_size - 16) % dtype.itemsize:
        raise ValueError(f"Truncated sample file {path}")
    rows = np.memmap(path, mode="r", offset=16, dtype=dtype)
    if (ns, na) == (STATES, JOINT_ACTIONS):
        return rows
    # Older shards hold zeros where the newer inputs would be.
    expanded = np.zeros(len(rows), dtype=[("deal", "<u4"), ("state", "<f4", STATES),
                        ("first", "<f4", JOINT_ACTIONS), ("second", "<f4", JOINT_ACTIONS), ("return_diff", "<f4")])
    for field in ("deal", "return_diff"):
        expanded[field] = rows[field]
    expanded["state"][:, :ns] = rows["state"]
    for field in ("first", "second"):
        expanded[field][:, :na] = rows[field]
    return expanded


def hidden_layers(weights):
    return 1 + (len(weights) - 5) // 2


def identity_layers(width, count):
    for _ in range(count):
        yield np.eye(width, dtype=np.float32)
        yield np.zeros(width, np.float32)


def initial_weights(ns, na, width, rng, layers=1):
    # The initial policy exactly reproduces the hand planner. The skip connection
    # and both projections subsequently learn from the observed team score.
    def matrix(shape, factor):
        return (rng.standard_normal(shape) * factor).astype(np.float32)
    skip = np.zeros(na, np.float32)
    skip[MOVE_PRIOR] = .45
    if na == JOINT_ACTIONS:
        skip[STRATEGY_PRIOR] = 1.
    return [matrix((ns, width), .13), matrix((na, width), .19), np.zeros(width, np.float32),
            *identity_layers(width, layers - 1), np.zeros(width, np.float32), skip]


def widen(weights, width, seed):
    old_width = weights[0].shape[1]
    if width < old_width or width > 1024:
        raise ValueError(f"A {old_width}-unit checkpoint can be continued at a width from {old_width} to 1024")
    if width == old_width:
        return weights
    expanded = initial_weights(weights[0].shape[0], weights[1].shape[0], width, np.random.default_rng(seed),
                               hidden_layers(weights))
    expanded[0][:, :old_width], expanded[1][:, :old_width] = weights[:2]
    expanded[2][:old_width] = weights[2]
    for index in range(3, len(weights) - 2, 2):
        expanded[index][:old_width, :old_width] = weights[index]
        expanded[index + 1][:old_width] = weights[index + 1]
    expanded[-2][:old_width], expanded[-1][:] = weights[-2:]
    return expanded


def resize_network(weights, width, layers, seed):
    old_layers = hidden_layers(weights)
    if layers < old_layers:
        raise ValueError(f"This checkpoint already has {old_layers} hidden layers. Choose at least {old_layers}.")
    weights = widen(weights, width, seed)
    return [*weights[:-2], *identity_layers(width, layers - old_layers), *weights[-2:]]


def write_model(path, weights):
    ws, wa = weights[:2]
    layout = ModelLayout(ws.shape[0], wa.shape[0], ws.shape[1], hidden_layers(weights))
    if [w.shape for w in weights] != list(layout.shapes()):
        raise ValueError("Inconsistent move model tensor shapes")
    tmp = path.with_suffix(".tmp")
    with tmp.open("wb") as stream:
        stream.write(layout.header())
        for w in weights:
            if not np.isfinite(w).all():
                raise ValueError("Training produced non-finite weights")
            stream.write(np.asarray(w, dtype="<f4", order="C").tobytes())
    tmp.replace(path)


def read_model(path):
    with path.open("rb") as stream:
        layout = read_layout(stream, os.fstat(stream.fileno()).st_size)
        weights = [np.fromfile(stream, dtype="<f4", count=int(np.prod(s))).reshape(s) for s in layout.shapes()]
        if not all(np.isfinite(w).all() for w in weights):
            raise ValueError(f"Invalid weights in {path}")
    return weights


def joint_weights(weights):
    """Bring any checkpoint to the current joint inputs. New inputs start with zero weights."""
    ws, wa = weights[:2]
    skip = weights[-1]
    if ws.shape[0] == STATES and len(skip) == JOINT_ACTIONS:
        return weights
    state = np.zeros((STATES, ws.shape[1]), np.float32)
    state[:ws.shape[0]] = ws
    action = np.zeros((JOINT_ACTIONS, wa.shape[1]), np.float32)
    action[:len(skip)] = wa
    expanded = np.zeros(JOINT_ACTIONS, np.float32)
    expanded[:len(skip)] = skip
    if len(skip) == MOVE_ACTIONS:
        expanded[STRATEGY_PRIOR] = 1.
    return [state, action, *weights[2:-1], expanded]


def forward_pair(weights, state, a, b, xp):
    """Score two legal alternatives in the same state, sharing its first projection."""
    ws, wa, bias = weights[:3]
    context = state @ ws + bias
    first = [xp.maximum(context + a @ wa, 0)]
    second = [xp.maximum(context + b @ wa, 0)]
    for index in range(3, len(weights) - 2, 2):
        matrix, bias = weights[index:index + 2]
        first.append(xp.maximum(first[-1] @ matrix + bias, 0))
        second.append(xp.maximum(second[-1] @ matrix + bias, 0))
    prediction = (first[-1] - second[-1]) @ weights[-2] + (a - b) @ weights[-1]
    return prediction, first, second


def pair_gradients(weights, state, a, b, first, second, delta):
    grads = [None] * len(weights)
    grads[-2:] = [(first[-1] - second[-1]).T @ delta, (a - b).T @ delta]
    shared = delta[:, None] * weights[-2]
    d1, d2 = shared * (first[-1] > 0), -shared * (second[-1] > 0)
    for layer in range(len(first) - 1, 0, -1):
        index = 3 + 2 * (layer - 1)
        grads[index] = first[layer - 1].T @ d1 + second[layer - 1].T @ d2
        grads[index + 1] = (d1 + d2).sum(axis=0)
        d1 = (d1 @ weights[index].T) * (first[layer - 1] > 0)
        d2 = (d2 @ weights[index].T) * (second[layer - 1] > 0)
    dc = d1 + d2
    grads[:3] = [state.T @ dc, a.T @ d1 + b.T @ d2, dc.sum(axis=0)]
    return grads


def suit_permutations(states, actions, xp=np):
    """The four suits are interchangeable. Each map rotates every physical card consistently in the state
    (its six location channels and each seat's played cards) and in the action."""
    maps = []
    for perm in permutations(range(4)):
        cards = np.arange(56)
        cards[3:55] = np.arange(3, 55).reshape(13, 4)[:, perm].ravel()
        si, ai = np.arange(states), np.arange(actions)
        si[:336] = (6 * cards[:, None] + np.arange(6)).ravel()
        if states >= STATES:
            si[PLAYED_CARDS:PLAYED_CARDS + 224] = (PLAYED_CARDS + 56 * np.arange(4)[:, None] + cards).ravel()
        ai[:56] = cards
        ai[GIFT_SUIT:GIFT_SUIT + 4] = GIFT_SUIT + np.asarray(perm)
        maps.append((xp.asarray(si), xp.asarray(ai)))
    return maps


def fit(data, initial, config, seed, xp):
    """Optimize Q(s,a)-Q(s,b) against the difference in final team margins / 100."""
    rng = np.random.default_rng(seed)
    weights = [xp.array(w) for w in initial]
    first_moment = [xp.zeros_like(w) for w in weights]
    second_moment = [xp.zeros_like(w) for w in weights]
    # A cosine decay and an average over the final steps damp the noise of single-rollout targets.
    cosine = config.get("schedule", "constant") == "cosine"
    total = config["epochs"] * -(-len(data) // config["batch"])
    average_from = total - int(total * config.get("average", 0.))
    average, averaged = None, 0
    step = 0
    total_error = xp.zeros((), dtype=xp.float64)
    # Both alternatives in a comparison share one suit permutation.
    suit_maps = suit_permutations(initial[0].shape[0], initial[1].shape[0], xp)
    for _ in range(config["epochs"]):
        order = rng.permutation(len(data))
        for start in range(0, len(data), config["batch"]):
            rows = data[order[start:start + config["batch"]]]
            state, a, b, target = [xp.asarray(np.ascontiguousarray(rows[k])) for k in
                                   ("state", "first", "second", "return_diff")]
            si, ai = suit_maps[rng.integers(len(suit_maps))]
            state, a, b = state[:, si], a[:, ai], b[:, ai]
            prediction, first, second = forward_pair(weights, state, a, b, xp)
            error = prediction - target
            total_error += error @ error
            # Huber loss keeps a single extreme declaration swing from dominating a minibatch.
            delta = xp.clip(error, -2.5, 2.5) / len(rows)
            grads = pair_gradients(weights, state, a, b, first, second, delta)
            step += 1
            rate = config["lr"] * (1 - .999 ** step) ** .5 / (1 - .9 ** step)
            if cosine:
                rate *= .5 * (1 + np.cos(np.pi * (step - 1) / total))
            for w, grad, m, v in zip(weights, grads, first_moment, second_moment):
                m *= .9
                m += .1 * grad
                v *= .999
                v += .001 * grad * grad
                w -= rate * m / (xp.sqrt(v) + 1e-8)
            if step > average_from:
                averaged += 1
                if average is None:
                    average = [w.copy() for w in weights]
                else:
                    for mean, w in zip(average, weights):
                        mean += (w - mean) / averaged
    if average is not None:
        weights = average
    if xp is not np:
        weights = [xp.asnumpy(w) for w in weights]
    return weights, float((total_error / (len(data) * config["epochs"])) ** .5)


def split_seed(config, generation, validation):
    base = (config["seed"] * 2654435761) & 0x0fffffff
    stride = config["validation"] if validation else config["deals"]
    first = base + (generation - 1) * stride
    if first + stride >= 0x40000000:
        raise ValueError("This run has exhausted its reserved seed range")
    return first + (0x40000000 if validation else 0)


def fit_strategy_skip(data, initial, xp):
    """Fit the strategic score residual while keeping all card-play scores fixed."""
    weights = [xp.asarray(w) for w in initial]
    n = JOINT_ACTIONS - MOVE_ACTIONS
    gram = xp.zeros((n, n), dtype=xp.float32)
    rhs = xp.zeros(n, dtype=xp.float32)
    seen = 0
    for start in range(0, len(data), 1024):
        batch = data[start:start + 1024]
        strategic = batch["first"][:, MOVE_ACTIONS:MOVE_ACTIONS + 7].any(axis=1) | (batch["first"][:, DRAGON_GIFT] != 0)
        rows = batch[strategic]
        if not len(rows):
            continue
        s, a, b, target = [xp.asarray(np.ascontiguousarray(rows[key])) for key in
                            ("state", "first", "second", "return_diff")]
        prediction, _, _ = forward_pair(weights, s, a, b, xp)
        diff = a[:, MOVE_ACTIONS:] - b[:, MOVE_ACTIONS:]
        gram += diff.T @ diff
        rhs += diff.T @ (target - prediction)
        seen += len(rows)
    if xp is not np:
        gram, rhs = xp.asnumpy(gram), xp.asnumpy(rhs)
    ridge = max(1., .0005 * seen)
    update = np.linalg.solve(gram + ridge * np.eye(n), rhs).astype(np.float32)
    # An absolute suit preference has no meaning across independent deals.
    update[GIFT_SUIT - MOVE_ACTIONS:GIFT_SUIT - MOVE_ACTIONS + 4] = 0
    return update


def improve_policy(exe, folder, incumbent, initial, fitted, strategy_update, config, generation, threads, upgraded):
    # Fitting individual decisions can change hundreds of later decisions in a round.
    # Select the update size and refine the action-scoring head on actual team returns.
    count = config["selection"]
    offset = ((config["seed"] * 2654435761) & 0x0fffffff) + (generation-1)*(config["search"]+1)*count
    if offset + (config["search"]+1)*count >= 0x40000000:
        raise ValueError("Selection seed range exhausted")
    first_seed = 0x80000000 + offset
    trial = folder / "trial.bin"
    rng = np.random.default_rng(first_seed)

    def performance(weights, seed):
        write_model(trial, weights)
        return engine_call(exe, "evaluate", "--model", trial, "--opponent", incumbent, "--deals", count,
                           "--seed", seed, "--threads", threads)["mean_margin"]

    center, score = initial, performance(initial, first_seed) if upgraded else 0.
    method = "incumbent"
    for fraction in (.12, .30, .60, 1.0):
        candidate = [old + fraction*(new-old) for old, new in zip(initial, fitted)]
        value = performance(candidate, first_seed)
        if value > score:
            center, score, method = candidate, value, "joint fit"
    # The shared network can improve one decision family at the expense of another.
    # Also test learned updates that preserve the parent's ordinary plays exactly.
    for fraction in (.25, .65, 1.):
        skip = initial[-1].copy()
        skip[MOVE_ACTIONS:] += fraction * strategy_update
        candidate = [*initial[:-1], skip]
        value = performance(candidate, first_seed)
        if value > score:
            center, score, method = candidate, value, "strategy fit"
    for fraction in (.35, 1.):
        action, skip = initial[1].copy(), initial[-1].copy()
        action[MOVE_ACTIONS:] += fraction * (fitted[1] - action)[MOVE_ACTIONS:]
        skip[MOVE_ACTIONS:] += fraction * (fitted[-1] - skip)[MOVE_ACTIONS:]
        candidate = [initial[0], action, *initial[2:-1], skip]
        value = performance(candidate, first_seed)
        if value > score:
            center, score, method = candidate, value, "strategy projection fit"
    for step in range(config["search"]):
        seed = first_seed + (step+1)*count
        options = [(performance(center, seed), center)]
        sigma = .085 * .75**step
        for direction in range(config["directions"]):
            ds = rng.standard_normal(center[-1].shape).astype(np.float32) * sigma
            ds[:56] *= .035
            dv = rng.standard_normal(center[-2].shape).astype(np.float32) * (sigma * 2.5 / len(center[-2])**.5)
            if direction % 3 == 0:
                ds[:MOVE_ACTIONS] = 0
                ds[MOVE_ACTIONS:] *= 3
                dv.fill(0)
            for sign in (-1, 1):
                candidate = [*center[:-2], center[-2] + sign*dv, center[-1] + sign*ds]
                options.append((performance(candidate, seed), candidate))
        options.sort(key=lambda item: item[0], reverse=True)
        elite = [item[1] for item in options[:3]]
        averaged = [*center[:-2], np.mean([w[-2] for w in elite], axis=0), np.mean([w[-1] for w in elite], axis=0)]
        winner = averaged if performance(averaged, seed) > options[0][0] else options[0][1]
        if winner is not center and "head search" not in method:
            method += " + head search"
        center = winner
    trial.unlink(missing_ok=True)
    return center, method


def test_joint_start(run, exe, state, threads):
    """Give the strategic starting policy the same independent test as a fitted update."""
    if "joint_start" in state:
        return
    cfg = state["config"]
    current = state["champion"]
    if current == "guide":
        source = "guide"
        original = initial_weights(STATES, MOVE_ACTIONS, cfg["width"], np.random.default_rng(cfg["seed"]),
                                   cfg["layers"])
        write_model(run / "initial.bin", original)
    else:
        source = current
        original = read_model(run / source)
        if len(original[-1]) != MOVE_ACTIONS:
            # Runs from the first joint trainer may already have fitted updates,
            # but never tested their starting strategy independently.
            source = "initial.bin"
            original = read_model(run / source)
            if len(original[-1]) != MOVE_ACTIONS:
                return
    start = run / "joint-start.bin"
    write_model(start, joint_weights(original))
    seed = 0xd0000000 + ((cfg["seed"] * 2654435761) & 0x0fff0000)
    opponent = "guide" if current == "guide" else run / current
    count = max(2048, cfg["validation"])
    print(f"Testing the starting strategy on {count:,} paired deals", flush=True)
    gate = engine_call(exe, "evaluate", "--model", start, "--opponent", opponent, "--seed", seed,
                       "--deals", count, "--threads", threads)
    promoted = gate["mean_margin"] > gate["margin_ci95"]
    state["joint_start"] = dict(source=source, opponent=current, gate=gate, promoted=promoted, seed=seed)
    if promoted:
        state["champion"] = start.name
    atomic_json(run / "run.json", state)
    print(f"Starting strategy {gate['mean_margin']:+.1f} +/- {gate['margin_ci95']:.1f} points | " +
          ("promoted" if promoted else "incumbent retained"), flush=True)


def train(args):
    run, exe = args.run.resolve(), args.engine.resolve()
    if not exe.is_file():
        raise ValueError("Build the ToranjAI CMake target and pass its path with --engine")
    if args.device == "cuda":
        # Compiling newly used kernels needs a writable cache even with preinstalled CuPy.
        for variable, directory in (("CUPY_CACHE_DIR", "cupy-cache"), ("CUDA_CACHE_PATH", "cuda-cache")):
            cache = os.environ.setdefault(variable, str(ROOT / "out" / directory))
            Path(cache).mkdir(parents=True, exist_ok=True)
        local_packages = ROOT / "out" / "training-cuda-libs"
        if find_spec("cupy") is None and local_packages.is_dir():
            sys.path.append(str(local_packages))
        import cupy as xp
        xp.zeros(1)  # Check the device before generating data.
    else:
        xp = np
    state_file = run / "run.json"
    defaults = dict(deals=4096, branches=8, validation=512, epochs=4, batch=256, width=128, layers=1,
                    seed=2371, replay=3, lr=.0015, selection=192, search=2, directions=5, lookahead=False,
                    schedule="cosine", average=.5)
    if args.resume:
        state = json.loads(state_file.read_text(encoding="utf-8"))
        cfg = state["config"]
        cfg.setdefault("layers", 1)  # Runs saved before depth was configurable have one hidden layer.
        cfg.setdefault("lookahead", False)
        cfg.setdefault("schedule", "constant")  # Earlier runs fitted at a constant rate without averaging.
        cfg.setdefault("average", 0.)
        if state.get("version") != 1 or not defaults.keys() <= cfg.keys():
            raise ValueError("Incompatible run manifest. A saved .bin can start a new run with --init.")
        if args.init or any(getattr(args, k) is not None and getattr(args, k) != cfg[k] for k in defaults):
            raise ValueError("Resuming uses the saved training configuration. Use --init in a new run to change it.")
        if args.sparring:
            raise ValueError("Resuming uses the saved sparring checkpoint. Omit --sparring.")
    else:
        if run.exists() and any(p.name != ".training.lock" for p in run.iterdir()):
            raise ValueError("Use --resume for an existing run or choose a new --run directory")
        cfg = {k: getattr(args, k) if getattr(args, k) is not None else v for k, v in defaults.items()}
        if args.init:
            initial = read_model(args.init)
            cfg["width"] = args.width if args.width is not None else initial[0].shape[1]
            cfg["layers"] = args.layers if args.layers is not None else hidden_layers(initial)
        if not 1 <= cfg["layers"] <= 0xffffffff:
            raise ValueError("--layers must be a positive 32-bit count of hidden layers")
        if not 1 <= cfg["width"] <= 1024 or not 1 <= cfg["branches"] <= 256 or not 0 < cfg["lr"] < 1:
            raise ValueError("Invalid width, branch count or learning rate")
        if not 0 <= cfg["average"] < 1:
            raise ValueError("--average is the fraction of final fitting steps to average, from 0 to below 1")
        inherited_width = initial[0].shape[1] if args.init else None
        if cfg["width"] != inherited_width and cfg["width"] & (cfg["width"] - 1):
            raise ValueError("Choose a power-of-two width up to 1024, or continue a checkpoint at its original width.")
        if args.init:
            initial = resize_network(initial, cfg["width"], cfg["layers"], cfg["seed"])
        if (min(cfg[k] for k in ("deals", "validation", "epochs", "batch", "replay", "selection", "directions")) < 1
                or cfg["seed"] < 0 or cfg["search"] < 0):
            raise ValueError("Sample, validation, optimizer and replay counts must be positive")
        if cfg["validation"] < 2:
            raise ValueError("Estimating a paired promotion interval requires at least two validation deals")
        sparring_weights = read_model(args.sparring) if args.sparring else None
        run.mkdir(parents=True, exist_ok=True)
        if args.init:
            write_model(run / "initial.bin", initial)
        state = {"version": 1, "completed": 0, "champion": "initial.bin" if args.init else "guide",
                 "config": cfg, "history": []}
        if sparring_weights is not None:
            state["sparring"] = "sparring.bin"
            write_model(run / state["sparring"], sparring_weights)
        atomic_json(state_file, state)
    if not 1 <= args.threads <= 256 or args.iterations < 1:
        raise ValueError("Invalid thread count or generation limit")
    depth = f"{cfg['layers']} hidden layer" + ("s" if cfg["layers"] != 1 else "")
    teacher = " | lookahead training" if cfg["lookahead"] else ""
    sparring = run / state["sparring"] if "sparring" in state else None
    if sparring is not None and not sparring.is_file():
        raise ValueError(f"Missing saved sparring checkpoint: {sparring}")
    opponent_note = " | sparring" if sparring is not None else ""
    print(f"Run {run} | width {cfg['width']} | {depth} | {args.threads} simulator workers | "
          f"{args.device}{teacher}{opponent_note}", flush=True)
    sample_mode = ["--lookahead"] if cfg["lookahead"] else []
    if sparring is not None:
        sample_mode += ["--sparring", sparring]
    if state["completed"] < args.iterations:
        test_joint_start(run, exe, state, args.threads)
    if state["champion"] != "guide":
        copy_model(run / state["champion"], run / "best.bin")
    publish(args.champions, exe, ROOT / "models" / "move-v1.bin", args.threads)
    if (state["completed"] or state.get("joint_start", {}).get("promoted")) and state["champion"] != "guide":
        publish(args.champions, exe, run / state["champion"], args.threads)
    for generation in range(state["completed"] + 1, args.iterations + 1):
        start_time = time.monotonic()
        folder = run / f"g{generation:04}"
        folder.mkdir(exist_ok=True)
        champ = state["champion"]
        incumbent = "guide" if champ == "guide" else run / champ
        seed = split_seed(cfg, generation, False)
        samples = folder / "joint-pairs.dat"
        if samples.exists():
            print(f"Generation {generation}: reusing {cfg['deals']} saved deals from seed {seed}", flush=True)
        else:
            print(f"Generation {generation}: rolling out {cfg['deals']} deals from seed {seed}", flush=True)
            tmp = samples.with_suffix(".partial")
            sampled = engine_call(exe, "sample", "--joint", *sample_mode, "--model", incumbent, "--deals",
                                  cfg["deals"], "--branches", cfg["branches"], "--seed", seed,
                                  "--threads", args.threads, "--output", tmp)
            tmp.replace(samples)
            if sparring is not None:
                print(f"Sparring: {sampled['sparring_deals']:,} deals against the saved opponent", flush=True)
            if cfg["lookahead"]:
                print(f"Lookahead training: {sampled['lookahead_pairs']:,} searched plays and "
                      f"{sampled['yar_pairs']:,} Yar exchange comparisons", flush=True)
        sets = []
        for i in range(max(1, generation - cfg["replay"] + 1), generation + 1):
            shard = run / f"g{i:04}" / "joint-pairs.dat"
            shard = shard if shard.exists() else shard.with_name("pairs.dat")
            if i < generation and sample_dims(shard)[0] != STATES:
                print(f"Skipping {shard.parent.name}: sampled before the banked-point and played-card inputs",
                      flush=True)
                continue
            sets.append(open_data(shard))
        fresh = len(sets[-1])
        kinds = sets[-1]["first"][:, MOVE_ACTIONS:MOVE_ACTIONS + 7].sum(axis=0).astype(int)
        dragons = int(sets[-1]["first"][:, DRAGON_GIFT].sum())
        decisions = dict(plays=int(fresh - kinds.sum() - dragons), grand=int(kinds[0]), peyman=int(kinds[1:3].sum()),
                         exchanges=int(kinds[3:6].sum()), wishes=int(kinds[6]), dragons=dragons)
        data = np.concatenate(sets)
        ns = data["state"].shape[1]
        if champ == "guide":
            weights = initial_weights(ns, MOVE_ACTIONS, cfg["width"], np.random.default_rng(cfg["seed"]), cfg["layers"])
            write_model(run / "initial.bin", weights)
        else:
            weights = read_model(incumbent)
        upgraded = len(weights[-1]) != JOINT_ACTIONS
        weights = joint_weights(weights)
        print(f"Fitting {len(data):,} comparisons ({fresh:,} new) | " +
              ", ".join(f"{v:,} {k}" for k, v in decisions.items()), flush=True)
        fitted, loss = fit(data, weights, cfg, seed, xp)
        strategy_update = fit_strategy_skip(data, weights, xp)
        weights, method = improve_policy(exe, folder, incumbent, weights, fitted, strategy_update,
                                         cfg, generation, args.threads, upgraded)
        candidate = folder / "candidate.bin"
        write_model(candidate, weights)
        gate_seed = split_seed(cfg, generation, True)
        gate = engine_call(exe, "evaluate", "--model", candidate, "--opponent", incumbent,
                           "--deals", cfg["validation"], "--seed", gate_seed, "--threads", args.threads)
        promoted = gate["mean_margin"] > gate["margin_ci95"]
        if promoted:
            champ = str(candidate.relative_to(run).as_posix())
        elif champ == "guide":
            champ = "initial.bin"
        record = {"generation": generation, "pairs": fresh, "decisions": decisions, "update": method,
                  "train_seed": seed, "gate_seed": gate_seed,
                  "training_rmse": round(loss, 5), "gate": gate, "promoted": promoted,
                  "seconds": round(time.monotonic() - start_time, 1)}
        state["completed"], state["champion"] = generation, champ
        state["history"].append(record)
        atomic_json(state_file, state)
        copy_model(run / champ, run / "best.bin")
        if not args.keep_data and generation > cfg["replay"]:
            # This sample shard is outside the replay window of every subsequent generation.
            oldest = run / f"g{generation-cfg['replay']:04}"
            for name in ("joint-pairs.dat", "pairs.dat"):
                (oldest / name).unlink(missing_ok=True)
        print(f"Gate {gate['mean_margin']:+.1f} +/- {gate['margin_ci95']:.1f} points; "
              f"{'promoted' if promoted else 'incumbent retained'} ({record['seconds']}s)", flush=True)
        if promoted or generation == 1:
            publish(args.champions, exe, run / champ, args.threads)
    print(f"Checkpoint: {run / 'best.bin'}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--engine", type=Path, default=find_engine())
    parser.add_argument("--run", type=Path, default=ROOT / "out" / "move-training")
    parser.add_argument("--champions", type=Path, default=CHAMPIONS, help="shared width champion directory")
    parser.add_argument("--sync-champions", action="store_true",
                        help="import accepted checkpoints from existing runs in out/ and from --run")
    parser.add_argument("--init", type=Path, help="start from an exported move model")
    parser.add_argument("--sparring", type=Path, help="play half of the training deals against a fixed checkpoint")
    parser.add_argument("--resume", action="store_true")
    parser.add_argument("--lookahead", action="store_true", default=None,
                        help="teach the scorer with endgame search and targeted Yar exchange comparisons")
    parser.add_argument("--keep-data", action="store_true", help="keep old comparison files beyond the replay window")
    parser.add_argument("--iterations", type=int, default=8, help="total generations, including completed ones")
    parser.add_argument("--threads", type=int, default=min(8, os.cpu_count() or 1))
    parser.add_argument("--device", choices=("cpu", "cuda"), default="cpu", help="CUDA fitting uses CuPy")
    parser.add_argument("--layers", type=int, help="number of hidden layers, each of size --width "
                        "(default: depth of --init, otherwise 1)")
    for name in ("deals", "branches", "validation", "epochs", "batch", "width", "seed", "replay",
                 "selection", "search", "directions"):
        parser.add_argument("--" + name, type=int)
    parser.add_argument("--lr", type=float)
    parser.add_argument("--schedule", choices=("constant", "cosine"),
                        help="learning-rate schedule within each generation's fit")
    parser.add_argument("--average", type=float,
                        help="average the weights over this final fraction of fitting steps")
    args = parser.parse_args()
    try:
        if args.sync_champions:
            if not 1 <= args.threads <= 256:
                raise ValueError("Invalid thread count")
            manifests = list((ROOT / "out").glob("*/run.json"))
            extra = args.run.resolve() / "run.json"
            if extra.is_file():
                manifests.append(extra)
            sync_runs(args.champions, args.engine.resolve(), manifests, ROOT / "models" / "move-v1.bin", args.threads)
        else:
            with file_lock(args.run.resolve() / ".training.lock"):
                train(args)
    except (ValueError, OSError, subprocess.CalledProcessError, ImportError) as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
