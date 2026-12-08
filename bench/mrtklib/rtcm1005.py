#!/usr/bin/env python3
"""Position ECEF (m) annoncée par une base dans un enregistrement RTCM 3 (messages 1005/1006).

  rtcm1005.py FICHIER.rtcm      → « x,y,z » (médiane des messages valides) ; code 1 si aucun.
Bibliothèque standard seulement ; trames vérifiées par CRC-24Q.
"""
import statistics
import sys


def crc24q(data):
    crc = 0
    for b in data:
        crc ^= b << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864CFB
    return crc & 0xFFFFFF


def bits(payload, start, n, signed=False):
    v = int.from_bytes(payload, "big") >> (len(payload) * 8 - start - n) & ((1 << n) - 1)
    if signed and v >> (n - 1):
        v -= 1 << n
    return v


def positions(data):
    i = 0
    while i + 6 <= len(data):
        if data[i] != 0xD3:
            i += 1
            continue
        n = ((data[i + 1] & 3) << 8) | data[i + 2]
        end = i + 3 + n + 3
        if end > len(data):
            break
        frame = data[i:end]
        if crc24q(frame[:-3]) != int.from_bytes(frame[-3:], "big"):
            i += 1
            continue
        p = frame[3:-3]
        if n >= 19 and bits(p, 0, 12) in (1005, 1006):
            # DF025-027 : X, Y, Z sur 38 bits signés, 0,0001 m (aux bits 34, 74, 114).
            yield tuple(bits(p, s, 38, True) * 1e-4 for s in (34, 74, 114))
        i = end


def main():
    pos = list(positions(open(sys.argv[1], "rb").read()))
    if not pos:
        print("aucun message 1005/1006", file=sys.stderr)
        return 1
    print("%.4f,%.4f,%.4f" % tuple(statistics.median(p[k] for p in pos) for k in range(3)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
