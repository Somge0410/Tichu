"""Check continuous training: exact learner gradients, reproducible shards and short end-to-end runs."""
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

try:
    import numpy as np
except ImportError:
    print("NumPy is required to check self-play training")
    sys.exit(77)

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "training"))
import selfplay  # noqa: E402
import train  # noqa: E402


def gradients():
    rng = np.random.default_rng(91)
    shapes = [(5, 4), (3, 4), (4,), (4, 4), (4,), (4,), (3,)]
    weights = [rng.normal(0, .4, shape) for shape in shapes]
    state, action = rng.normal(size=(6, 5)), rng.normal(size=(6, 3))
    delta = rng.normal(size=6)
    _, hidden = selfplay.forward_single(weights, state, action, np)
    analytic = selfplay.single_gradients(weights, state, action, hidden, delta)
    for tensor, grad in zip(weights, analytic):
        assert np.any(grad), "Test must exercise each tensor"
        for index in np.ndindex(tensor.shape):
            original = tensor[index]
            tensor[index] = original + 1e-6
            plus = selfplay.forward_single(weights, state, action, np)[0] @ delta
            tensor[index] = original - 1e-6
            minus = selfplay.forward_single(weights, state, action, np)[0] @ delta
            tensor[index] = original
            np.testing.assert_allclose(grad[index], (plus - minus) / 2e-6, atol=1e-7)
    value = [rng.normal(0, .4, shape) for shape in ((5, 3), (3,), (3,), ())]
    value[3] = np.array(value[3])
    _, hidden = selfplay.value_forward(value, state, np)
    for tensor, grad in zip(value, selfplay.value_gradients(value, state, hidden, delta)):
        assert np.any(grad), "Test must exercise each value tensor"
        for index in np.ndindex(tensor.shape):
            original = tensor[index]
            tensor[index] = original + 1e-6
            plus = selfplay.value_forward(value, state, np)[0] @ delta
            tensor[index] = original - 1e-6
            minus = selfplay.value_forward(value, state, np)[0] @ delta
            tensor[index] = original
            np.testing.assert_allclose(grad[index], (plus - minus) / 2e-6, atol=1e-7)


def shards(engine, model, root):
    outputs = []
    for threads in (1, 3):
        path = root / f"shard-{threads}.dat"
        summary = json.loads(subprocess.check_output(
            [engine, "selfplay", "--model", model, "--deals", "24", "--seed", "777", "--threads", str(threads),
             "--epsilon", ".1", "--keep", ".5", "--output", str(path)], text=True))
        outputs.append(path.read_bytes())
    assert outputs[0] == outputs[1], "Self-play changed with the worker count"
    rows = selfplay.shard_rows(path)
    assert len(rows) == summary["samples"] == sum(summary["decisions"].values()) > 100
    action = rows["action"].astype(np.float32)
    assert int(action[:, train.DRAGON_GIFT].sum()) == summary["decisions"]["dragon"]
    assert int(action[:, 93].sum()) == summary["decisions"]["grand"]
    target = rows["target"]
    assert np.allclose(target * 100, np.round(target * 100), atol=1e-3) and target.std() > 0
    # Both teams of a round see opposite margins.
    for deal in np.unique(rows["deal"]):
        assert len(np.unique(np.abs(target[rows["deal"] == deal]))) == 1
    locations = rows["state"][:, :336].astype(np.float32).reshape(len(rows), 56, 6).sum(axis=2)
    assert locations.max() == 1


def pairs(engine, model, root):
    """Paired shards keep every input of the engine's comparisons up to 16-bit rounding."""
    path = root / "pairs.dat"
    summary = json.loads(subprocess.check_output(
        [engine, "sample", "--joint", "--model", model, "--sparring", model, "--deals", "16", "--branches", "4",
         "--seed", "4242", "--threads", "2", "--output", str(path)], text=True))
    exact = np.array(train.open_data(path))
    rows = selfplay.pair_rows(path)
    assert len(rows) == summary["pairs"] > 16 and summary["sparring_deals"] > 0
    assert np.array_equal(rows["target"], exact["return_diff"]) and np.array_equal(rows["deal"], exact["deal"])
    for key in ("state", "first", "second"):
        np.testing.assert_allclose(rows[key].astype(np.float32), exact[key], rtol=1e-3, atol=1e-4)
    path.unlink()


def command(engine, model, run, *extra):
    return [sys.executable, str(ROOT / "training" / "selfplay.py"), "--engine", str(engine), "--init", str(model),
            "--run", str(run), "--eval-deals", "8", "--batch", "64", "--buffer", "1500", "--threads", "2",
            "--no-publish", *extra]


def resume(start, shards):
    return start[:start.index("--init")] + ["--run", start[start.index("--run") + 1], "--resume", "--shards", shards]


def paired_run(engine, model, root):
    run = root / "paired"
    start = command(engine, model, run, "--shards", "4", "--pair-deals", "24", "--branches", "4", "--deals", "48",
                    "--returns-every", "2", "--warmup", "0", "--eval-every", "4")
    subprocess.run(start, check=True, stdout=subprocess.DEVNULL)
    state = json.loads((run / "run.json").read_text(encoding="utf-8"))
    assert state["config"]["teacher"] == "pairs" and state["steps"] > 0
    assert [r["kind"] for r in state["history"]] == ["pairs", "returns", "pairs", "returns"]
    assert state["dealt"] == {"pairs": 48, "returns": 96} and state["return_shards"] == 2
    assert any(r["pair_rmse"] for r in state["history"]) and any(r["rmse"] for r in state["history"][2:])
    assert "vs_best" in state["history"][3] and not list(run.glob("shard-*"))
    current = train.read_model(run / "current.bin")
    start_weights = train.read_model(run / "reference.bin")
    # Comparisons teach plays too, so the state projection and the move inputs move as well.
    assert np.any(current[0] != start_weights[0]) and np.any(current[-1][:93] != start_weights[-1][:93])
    subprocess.run(resume(start, "5"), check=True, stdout=subprocess.DEVNULL)
    state = json.loads((run / "run.json").read_text(encoding="utf-8"))
    assert state["shards"] == 5 and state["dealt"] == {"pairs": 72, "returns": 96}


def returns_run(engine, model, root):
    run = root / "run"
    command_line = command(engine, model, run, "--teacher", "returns", "--shards", "3", "--deals", "48",
                           "--eval-every", "2", "--warmup", "1")
    subprocess.run(command_line, check=True, stdout=subprocess.DEVNULL)
    state = json.loads((run / "run.json").read_text(encoding="utf-8"))
    assert state["config"]["teacher"] == "returns" and state["shards"] == 3 and state["steps"] > 0 and len(state["history"]) == 3
    assert "vs_start" in state["history"][1] and "vs_best" in state["history"][1]
    assert not list(run.glob("shard-*")), "Shard files outlived loading"
    current = train.read_model(run / "current.bin")
    start = train.read_model(run / "reference.bin")
    assert any(np.any(a != b) for a, b in zip(current, start)), "The engine never received trained weights"
    # The default scope leaves every play, pass and bomb score untouched.
    unchanged = [*range(len(current))]
    unchanged.remove(1)
    unchanged.remove(len(current) - 1)
    assert all(np.array_equal(current[i], start[i]) for i in unchanged)
    assert np.array_equal(current[1][:93], start[1][:93]) and np.array_equal(current[-1][:93], start[-1][:93])
    assert np.any(current[-1][93:] != start[-1][93:])
    subprocess.run(resume(command_line, "4"), check=True, stdout=subprocess.DEVNULL)
    assert json.loads((run / "run.json").read_text(encoding="utf-8"))["shards"] == 4


if __name__ == "__main__":
    gradients()
    engine, model = map(Path, sys.argv[1:3])
    with TemporaryDirectory() as temp:
        joint = Path(temp) / "joint.bin"
        train.write_model(joint, train.joint_weights(train.read_model(model)))
        shards(engine, joint, Path(temp))
        pairs(engine, joint, Path(temp))
        returns_run(engine, joint, Path(temp))
        paired_run(engine, joint, Path(temp))
