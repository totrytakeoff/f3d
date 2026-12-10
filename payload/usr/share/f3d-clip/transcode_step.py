#!/usr/bin/env python3
"""Transcode STEP/IGES text strings from GBK to UTF-8, line by line.

Lines that already decode as UTF-8 are kept untouched; lines that do not are
decoded as GB18030 (a superset of GBK) and re-encoded as UTF-8.
"""
import sys

def main() -> int:
    if len(sys.argv) != 3:
        print("usage: transcode_step.py <input> <output>", file=sys.stderr)
        return 2
    src, dst = sys.argv[1], sys.argv[2]
    converted = failed = 0
    with open(src, "rb") as fin, open(dst, "wb") as fout:
        for line in fin:
            if max(line, default=0) < 0x80:
                fout.write(line)
                continue
            try:
                fout.write(line.decode("utf-8").encode("utf-8"))
            except UnicodeDecodeError:
                try:
                    fout.write(line.decode("gb18030").encode("utf-8"))
                    converted += 1
                except UnicodeDecodeError:
                    fout.write(line)
                    failed += 1
    print(f"transcoded {converted} lines, kept {failed} undecodable lines", file=sys.stderr)
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
