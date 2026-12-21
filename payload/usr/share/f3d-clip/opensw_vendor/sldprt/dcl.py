"""Bounded PKWARE DCL decoder for legacy SolidWorks local bodies.

Python adaptation of the DCL format tables from Mark Adler's blast 1.3
(zlib 1.3.1, contrib/blast). Original notice follows.
  Copyright (C) 2003, 2012, 2013 Mark Adler
  version 1.3, 24 Aug 2013

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the author be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.

  Mark Adler    madler@alumni.caltech.edu
"""


def _table(runs):
    # Each byte encodes (repeat count - 1, bit width) in its two nibbles.
    widths = [v & 15 for v in runs for _ in range(1 + (v >> 4))]
    table = {}
    code = previous = 0
    for symbol in sorted(range(len(widths)), key=widths.__getitem__):
        width = widths[symbol]
        code <<= width - previous
        table[width, code] = symbol
        previous = width
        code += 1
    return table


_LITERAL = _table((
        11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8,
        9, 7, 6, 7, 8, 7, 6, 55, 8, 23, 24, 12, 11, 7, 9, 11, 12, 6, 7, 22, 5,
        7, 24, 6, 11, 9, 6, 7, 22, 7, 11, 38, 7, 9, 8, 25, 11, 8, 11, 9, 12,
        8, 12, 5, 38, 5, 38, 5, 11, 7, 5, 6, 21, 6, 10, 53, 8, 7, 24, 10, 27,
        44, 253, 253, 253, 252, 252, 252, 13, 12, 45, 12, 45, 12, 61, 12, 45,
        44, 173
))
_LENGTH = _table((2, 35, 36, 53, 38, 23))
_DISTANCE = _table((2, 20, 53, 230, 247, 151, 248))
_BASE = (3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264)


def decompress(data: bytes, limit: int) -> bytes:
    if len(data) < 2 or data[0] > 1 or not 4 <= data[1] <= 6:
        raise ValueError("invalid DCL header")
    pos = 2
    buffer = available = 0

    def bits(count):
        nonlocal pos, buffer, available
        while available < count:
            if pos >= len(data):
                raise ValueError("truncated DCL stream")
            buffer |= data[pos] << available
            pos += 1
            available += 8
        value = buffer & ((1 << count) - 1)
        buffer >>= count
        available -= count
        return value

    def symbol(table):
        code = 0
        for width in range(1, 14):
            code = code * 2 + (1 - bits(1))
            value = table.get((width, code))
            if value is not None:
                return value
        raise ValueError("invalid DCL code")

    output = bytearray()
    while True:
        if bits(1):
            index = symbol(_LENGTH)
            length = _BASE[index] + bits(max(0, index - 7))
            if length == 519:
                if pos != len(data):
                    raise ValueError("unexpected trailing DCL bytes")
                return bytes(output)
            width = 2 if length == 2 else data[1]
            distance = (symbol(_DISTANCE) << width) + bits(width) + 1
            if distance > len(output):
                raise ValueError("invalid DCL back reference")
            for _ in range(length):
                output.append(output[-distance])
        else:
            output.append(symbol(_LITERAL) if data[0] else bits(8))
        if len(output) > limit:
            raise ValueError("local body exceeds decompression limit")
