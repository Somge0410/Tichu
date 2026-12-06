"""Check deep training gradients, checkpoint upgrades and the native scoring path."""
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

try:
    import numpy as np
except ImportError:
    print("NumPy is required to check the trainer")
    sys.exit(77)

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "training"))
import train


def gradients():
    rng = np.random.default_rng(427)
    shapes = [(5, 4), (3, 4), (4,), (4, 4), (4,), (4, 4), (4,), (4,), (3,)]
    weights = [rng.normal(0, .4, shape) for shape in shapes]
    state, a, b = (rng.normal(size=(7, n)) for n in (5, 3, 3))
    delta = rng.normal(size=7)
    _, first, second = train.forward_pair(weights, state, a, b, np)
    analytic = train.pair_gradients(weights, state, a, b, first, second, delta)
    epsilon = 1e-6
    for tensor, grad in zip(weights, analytic):
        assert np.any(grad), "Test must exercise each tensor"
        for index in np.ndindex(tensor.shape):
            original = tensor[index]
            tensor[index] = original + epsilon
            plus = train.forward_pair(weights, state, a, b, np)[0] @ delta
            tensor[index] = original - epsilon
            minus = train.forward_pair(weights, state, a, b, np)[0] @ delta
            tensor[index] = original
            np.testing.assert_allclose(grad[index], (plus - minus) / (2 * epsilon), atol=1e-7)


def native_scores(probe, path):
    return np.fromstring(subprocess.check_output([probe, "--scores", path], text=True), sep=" ").reshape(8, 2)


def check_scores(probe, path, weights):
    train.write_model(path, weights)
    for current, saved in zip(weights, train.read_model(path)):
        np.testing.assert_array_equal(current, saved)
    sample = np.arange(8)[:, None]
    state = (((np.arange(weights[0].shape[0]) * 7 + sample * 3) % 23 - 11) / 16).astype(np.float32)
    actions = [(((np.arange(len(weights[-1])) * (3 + i) + sample * 5) % 17 - 8) / 16).astype(np.float32)
               for i in (0, 1)]
    scores = native_scores(probe, path)
    for i, action in enumerate(actions):
        hidden = np.maximum(0, state @ weights[0] + action @ weights[1] + weights[2])
        for matrix, bias in zip(weights[3:-2:2], weights[4:-2:2]):
            hidden = np.maximum(0, hidden @ matrix + bias)
        np.testing.assert_allclose(scores[:, i], hidden @ weights[-2] + action @ weights[-1], atol=2e-5)
    prediction, _, _ = train.forward_pair(weights, state, *actions, np)
    np.testing.assert_allclose(scores[:, 0] - scores[:, 1], prediction, atol=2e-5)
    return scores


def check_models(probe, engine, bundled, root):
    path = root / "trial.bin"
    old = train.read_model(bundled)
    old_scores = check_scores(probe, path, old)
    assert path.read_bytes() == bundled.read_bytes()
    width = old[0].shape[1]
    deep = train.resize_network(old, width, 2, 1)
    np.testing.assert_array_equal(old_scores, check_scores(probe, path, deep))
    replay = root / "pairs.dat"
    sample = [engine, "sample", "--joint", "--deals", "8", "--branches", "8",
              "--seed", "573", "--threads", "2", "--output", replay, "--model"]
    subprocess.run([*sample, bundled], check=True, stdout=subprocess.DEVNULL)
    expected = replay.read_bytes()
    subprocess.run([*sample, path], check=True, stdout=subprocess.DEVNULL)
    assert replay.read_bytes() == expected, "Adding a hidden layer changed a move-only policy"
    joint = train.joint_weights(deep)
    trained, loss = train.fit(train.open_data(replay), joint, dict(epochs=2, batch=16, lr=.0015), 943, np)
    assert np.isfinite(loss)
    assert np.any(trained[3] != joint[3]) and np.any(trained[4] != joint[4])
    annealed, _ = train.fit(train.open_data(replay), joint,
                            dict(epochs=2, batch=16, lr=.0015, schedule="cosine", average=.5), 943, np)
    assert all(np.isfinite(w).all() for w in annealed)
    assert any(np.any(x != y) for x, y in zip(annealed, trained)), "Cosine averaging left the plain fit"
    scores = check_scores(probe, path, trained)
    wider = train.resize_network(trained, 128, 3, 34)
    np.testing.assert_allclose(scores, check_scores(probe, path, wider), atol=2e-5)
    # Make both extra layers asymmetric, with nonzero biases and both ReLU branches.
    rng = np.random.default_rng(183)
    small = train.initial_weights(train.STATES, train.JOINT_ACTIONS, 8, rng, layers=3)
    for w in small[2:]:
        w[:] = rng.normal(0, .35, w.shape)
    check_scores(probe, path, small)
    for width, count in ((4, 3), (8, 2)):
        try:
            train.resize_network(small, width, count, 34)
        except ValueError:
            pass
        else:
            raise AssertionError("An incompatible checkpoint shrink was accepted")
    data = path.read_bytes()
    for corrupt in (data[:22], data[:-4], data + bytes(4), data[:20] + struct.pack("<I", 0) + data[24:],
                    data[:20] + struct.pack("<I", 0xffffffff) + data[24:]):
        path.write_bytes(corrupt)
        try:
            train.read_model(path)
        except ValueError:
            pass
        else:
            raise AssertionError("Trainer accepted a corrupt layout")
        assert subprocess.run([probe, "--scores", path], capture_output=True).returncode != 0


if __name__ == "__main__":
    gradients()
    with TemporaryDirectory() as temp:
        check_models(*map(Path, sys.argv[1:]), Path(temp))
