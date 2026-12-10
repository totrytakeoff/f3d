"""Decode the saved display mesh from a .SLDPRT.

SolidWorks stores a tessellation for display in `Contents/DisplayLists`, as
a run of tables. Each table is six descriptors, each one a small header —
`element size | kind | 2 | count` — followed by its data:

    0: uint32 per-strip vertex counts
    1: float32 x3 positions      (kind 100)
    2: float32 x3 normals        (kind 100, or absent)
    3: uint32                    per-strip extras
    4: uint32 per-strip 2n-2
    5: uint8                     per-strip extras

The geometry is **triangle strips**, not a triangle soup: a strip of n
vertices is n-2 triangles, so a table's triangle count is
`total vertices - 2 * strips`. Reading the position array as consecutive
triples — which an earlier pass here did — yields nonsense, which is how
this data got missed entirely and the files were wrongly reported as having
no saved mesh.

Format facts come from a converter written by a colleague of RTC's, which
cites the cadmpeg project's `sldprt.md` (CC BY 4.0). This is an independent
Python implementation.

Read-only.
"""

from __future__ import annotations

import struct
from dataclasses import dataclass

# element size, kind — in order.
DESCRIPTORS = ((4, 8), (12, 100), (12, 100), (4, 8), (4, 8), (1, 8))

# The first descriptor's header doubles as the table's signature.
TABLE_SIGNATURE = struct.pack("<3I", 4, 8, 2)

MAX_STRIPS = 250_000
MAX_STRIP_VERTS = 1_000_000
MAX_DESC_COUNT = 2_000_000

@dataclass
class Table:
    """One strip table: where each descriptor's data starts, and how long."""

    start: int
    end: int
    descriptors: list[tuple[int, int]]
    lengths: list[int]

    @property
    def triangles(self) -> int:
        return sum(self.lengths) - 2 * len(self.lengths)

    @property
    def has_normals(self) -> bool:
        return self.descriptors[2][1] == self.descriptors[1][1]


def read_table(data: bytes, at: int) -> Table | None:
    """Parse a table at `at`, or None if the layout does not hold.

    Every check here is a rejection test: the signature appears by chance in
    compressed data, so a candidate is only a table if all six descriptors
    line up and the per-strip arithmetic agrees with itself.
    """
    pos = at
    descriptors: list[tuple[int, int]] = []

    for size, kind in DESCRIPTORS:
        if pos + 16 > len(data):
            return None
        d_size, d_kind, two, count = struct.unpack_from("<4I", data, pos)
        if d_size != size or d_kind != kind or two != 2:
            return None
        if count > MAX_DESC_COUNT or pos + 16 + count * size > len(data):
            return None
        descriptors.append((pos + 16, count))
        pos += 16 + size * count

    strips = descriptors[0][1]
    if not strips or strips > MAX_STRIPS:
        return None

    lengths: list[int] = []
    total = 0
    for j in range(strips):
        n = struct.unpack_from("<I", data, descriptors[0][0] + 4 * j)[0]
        if n < 3 or n > MAX_STRIP_VERTS:
            return None
        lengths.append(n)
        total += n

    # Positions must cover every strip vertex; normals either match or are
    # absent; and the 2n-2 array must agree strip for strip.
    if descriptors[1][1] != total:
        return None
    if descriptors[2][1] not in (0, total):
        return None
    if descriptors[4][1] != strips:
        return None
    for j in range(strips):
        if struct.unpack_from("<I", data, descriptors[4][0] + 4 * j)[0] != 2 * lengths[j] - 2:
            return None

    return Table(start=at, end=pos, descriptors=descriptors, lengths=lengths)


def iter_tables(data: bytes):
    """Every strip table in a decompressed block."""
    pos = 0
    while True:
        at = data.find(TABLE_SIGNATURE, pos)
        if at < 0:
            return
        table = read_table(data, at)
        if table is None:
            pos = at + 1
            continue
        yield table
        pos = table.end
