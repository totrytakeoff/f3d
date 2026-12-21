"""Read single-body CFB feature snapshots with fixed-layout binary XT."""
from dataclasses import replace
import struct
import zlib

from . import builtin, dcl
from .container import SECTION_MAGIC
from .parasolid import read_binary_transmit
from .xt.binary import parse_nodes
from .xt.model import build

_LIMIT = 256 << 20


def _payload(blob):
    # One MFC Unicode feature name, optional extended length and feature ID.
    if len(blob) < 14 or blob[:7] != b"\x01\0\0\0\xff\xfe\xff":
        raise ValueError("expected a single named local body")
    if blob[7] == 255:
        offset = 10 + 2 * int.from_bytes(blob[8:10], "little") + 6
    else:
        offset = 8 + 2 * blob[7] + 2
    if offset + 4 > len(blob) or int.from_bytes(blob[offset:offset+4], "little") != len(blob)-offset-4:
        raise ValueError("invalid local body length")
    payload = blob[offset+4:]
    if not payload.startswith(SECTION_MAGIC):
        return dcl.decompress(payload, _LIMIT)

    pos = len(SECTION_MAGIC)
    output = bytearray()
    while pos + 8 <= len(payload):
        size, packed = struct.unpack_from("<II", payload, pos)
        pos += 8
        if size == packed == 0 and pos == len(payload):
            return bytes(output)
        if not packed or pos + packed > len(payload) or size > _LIMIT - len(output):
            break
        inflater = zlib.decompressobj()
        chunk = inflater.decompress(payload[pos:pos+packed], size + 1)
        if not inflater.eof or inflater.unused_data or len(chunk) != size:
            break
        output.extend(chunk)
        pos += packed
    raise ValueError("invalid local body section")


def load_local_body(blob):
    tx = read_binary_transmit(_payload(blob))
    if tx.guise != "transmit" or tx.schema not in ("SCH_1400000_14000", "SCH_1800141_18007"):
        raise ValueError(f"unsupported local body schema {tx.schema}")

    # These two fixed layouts omit per-node edit scripts. LIST stores its
    # type and flag before the links and omits the finger index.
    base = builtin.base_schema()
    spec = base[70]
    fields = {f.name: f for f in spec.effective_fields}
    fields["list_type"] = replace(fields["list_type"], type="u")
    order = ("node_id", "list_type", "notransmit", "owner", "next", "previous",
             "list_length", "block_length", "size_of_entry", "list_block", "finger_block")
    layout = replace(spec, fields=tuple(fields[name] for name in order))
    schema = replace(base, key=tx.schema, nodes={**base.nodes, 70: layout})
    nodes, _ = parse_nodes(tx.data, tx.body_offset, schema, fixed_layout=True)
    model = build(nodes)
    if len(model.by_index) != len(nodes) or len(model.bodies) != 1 or not model.of_type("FACE"):
        raise ValueError("invalid local body topology")
    model.from_local_body = True
    return model
