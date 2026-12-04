#!/usr/bin/env python3
"""Test-fixture helper: rewrites an MP4 so that its index ('moov') comes AFTER
the media data, like files written by phones and cameras (and like a recording
that is interrupted before its index is written). Chunk offsets (stco / co64)
are patched. Used only to build test fixtures.

usage: moov_to_end.py in.mp4 out.mp4
"""
import struct
import sys


def boxes(data, start, end):
    off = start
    while off + 8 <= end:
        size, typ = struct.unpack(">I4s", data[off:off + 8])
        hdr = 8
        if size == 1:
            size = struct.unpack(">Q", data[off + 8:off + 16])[0]
            hdr = 16
        elif size == 0:
            size = end - off
        yield off, size, hdr, typ.decode("latin1")
        off += size


CONTAINERS = {"moov", "trak", "mdia", "minf", "stbl", "edts", "dinf", "udta"}


def patch(moov, delta):
    def walk(start, end):
        for off, size, hdr, typ in boxes(moov, start, end):
            if typ in CONTAINERS:
                walk(off + hdr, off + size)
            elif typ == "stco":
                n = struct.unpack(">I", moov[off + 12:off + 16])[0]
                for i in range(n):
                    p = off + 16 + 4 * i
                    v = struct.unpack(">I", moov[p:p + 4])[0] + delta
                    moov[p:p + 4] = struct.pack(">I", v)
            elif typ == "co64":
                n = struct.unpack(">I", moov[off + 12:off + 16])[0]
                for i in range(n):
                    p = off + 16 + 8 * i
                    v = struct.unpack(">Q", moov[p:p + 8])[0] + delta
                    moov[p:p + 8] = struct.pack(">Q", v)
    walk(8, len(moov))


def main():
    data = open(sys.argv[1], "rb").read()
    top = list(boxes(data, 0, len(data)))
    ftyp = [b for b in top if b[3] == "ftyp"]
    moov = [b for b in top if b[3] == "moov"]
    mdat = [b for b in top if b[3] == "mdat"]
    if not (ftyp and moov and mdat) or moov[0][0] > mdat[0][0]:
        open(sys.argv[2], "wb").write(data)  # already at the end (or unusual): copy
        return
    f, m, d = ftyp[0], moov[0], mdat[0]
    head = data[f[0]:f[0] + f[1]]
    md = data[d[0]:d[0] + d[1]]
    new_mdat_off = len(head)
    delta = new_mdat_off - d[0]
    mv = bytearray(data[m[0]:m[0] + m[1]])
    patch(mv, delta)
    open(sys.argv[2], "wb").write(head + md + bytes(mv))


if __name__ == "__main__":
    main()
