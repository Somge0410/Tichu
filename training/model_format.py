"""Binary layout shared by the trainer and the width champion catalog."""
import struct
from typing import NamedTuple


# Newer inputs follow the older ones. Older checkpoints and samples are read with zeros in their place.
LEGACY_STATES, STATES = 381, 609
MOVE_ACTIONS, LEGACY_JOINT_ACTIONS, JOINT_ACTIONS = 93, 133, 144
MODEL_ACTIONS = {b"TICHUM01": MOVE_ACTIONS, b"TICHUM02": LEGACY_JOINT_ACTIONS}
HEADER = struct.Struct("<8sIII")
DEPTH = struct.Struct("<I")


class ModelLayout(NamedTuple):
    states: int
    actions: int
    width: int
    layers: int

    def header(self):
        if self.layers == 1 and self.states == LEGACY_STATES and self.actions in (MOVE_ACTIONS, LEGACY_JOINT_ACTIONS):
            magic = b"TICHUM01" if self.actions == MOVE_ACTIONS else b"TICHUM02"
            return HEADER.pack(magic, self.states, self.actions, self.width)
        return HEADER.pack(b"TICHUM03", self.states, self.actions, self.width) + DEPTH.pack(self.layers)

    def shapes(self):
        yield self.states, self.width
        yield self.actions, self.width
        yield (self.width,)
        for _ in range(1, self.layers):
            yield self.width, self.width
            yield (self.width,)
        yield (self.width,)
        yield (self.actions,)


def read_layout(stream, size):
    raw = stream.read(HEADER.size)
    if len(raw) != HEADER.size:
        raise ValueError("Truncated move model header")
    magic, states, actions, width = HEADER.unpack(raw)
    layers = 1
    header_size = HEADER.size
    if magic == b"TICHUM03":
        raw = stream.read(DEPTH.size)
        if len(raw) != DEPTH.size:
            raise ValueError("Truncated move model depth")
        layers, = DEPTH.unpack(raw)
        header_size += DEPTH.size
    elif MODEL_ACTIONS.get(magic) != actions or states != LEGACY_STATES:
        raise ValueError("Incompatible move model format")
    if (states not in (LEGACY_STATES, STATES) or actions not in (MOVE_ACTIONS, LEGACY_JOINT_ACTIONS, JOINT_ACTIONS)
            or not 1 <= width <= 1024 or layers < 1):
        raise ValueError("Invalid move model dimensions")
    params = (states + actions + 2) * width + actions + (layers - 1) * width * (width + 1)
    if size != header_size + 4 * params:
        raise ValueError("Incorrect move model file size")
    return ModelLayout(states, actions, width, layers)
