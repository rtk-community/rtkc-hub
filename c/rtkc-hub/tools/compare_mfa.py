#!/usr/bin/env python3
"""Comparaison du QR code et de l'adresse otpauth du hub C avec l'oracle Rust (mfa::qr_svg,
mfa::otpauth_uri, donc la crate qrcode 0.14.1). Verdict : réponse identique OCTET POUR OCTET.

  python3 -I tools/compare_mfa.py --oracle …/hub-auth-oracle --c build/mh-auth-cli-san [--n 400]
      [--corpus fuzz/corpus/fuzz_qr]

Familles : adresses otpauth réalistes (comptes Unicode, secrets aléatoires), textes ASCII de
toutes longueurs (versions 1 à 40 et au-delà : « err » des deux côtés), chiffres seuls,
majuscules et symboles (mode alphanumérique), mélanges qui font changer de mode, texte UTF-8
japonais (paires d'octets que l'automate de la crate lit en mode kanji), limites de capacité.
"""
import argparse
import collections
import random
import subprocess
import sys


def hx(b):
    return (b if isinstance(b, bytes) else b.encode()).hex()


def run(binary, lines):
    data = ("\n".join(lines) + "\n").encode()
    p = subprocess.run([binary], input=data, capture_output=True, timeout=3600)
    if p.returncode != 0:
        sys.exit(f"{binary} : code {p.returncode}\n{p.stderr.decode(errors='replace')[-3000:]}")
    res = p.stdout.decode().split("\n")
    if len(res) - 1 != len(lines):
        sys.exit(f"{binary} : {len(res) - 1} réponses pour {len(lines)} lignes")
    return res[:-1]


def cases(r, n):
    out = []
    noms = ["admin", "Élodie", "op@rateur", "x" * 64, "日本語", "a b", "😀", "", "ADMIN-2", "o'brien"]
    hosts = ["hub", "hub.exemple.invalid", "192.0.2.10", "xn--bcher-kva.example"]
    for _ in range(n):
        acct = r.choice(noms) + "@" + r.choice(hosts)
        sec = r.randbytes(r.choice([20, 20, 20, 0, 1, 10, 32]))
        out.append(("otpauth", f"otpauth {hx('Hub essai')} {hx(acct)} {sec.hex()}"))
        uri = ("otpauth://totp/Hub%20essai:" + "".join(
            c if c.isalnum() and c.isascii() or c in "-._~" else "".join(f"%{b:02X}" for b in c.encode())
            for c in acct) + "?secret=" + "".join(r.choice("ABCDEFGHIJKLMNOPQRSTUVWXYZ234567") for _ in range(32))
            + "&issuer=Hub%20essai&algorithm=SHA1&digits=6&period=30")
        out.append(("qr-otpauth", f"qr {hx(uri)}"))
    alnum = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:"
    for _ in range(n):
        k = r.choice([0, 1, 2, 5, 17, 40, 100, 300, 800, 1500, 2331, 2332, 3000])
        out.append(("qr-ascii", f"qr {hx(''.join(chr(r.randint(32, 126)) for _ in range(k)))}"))
    for _ in range(n // 2):
        k = r.choice([1, 3, 10, 41, 100, 500, 1000, 3000, 5596, 5597, 7089, 7090])
        out.append(("qr-chiffres", f"qr {hx(''.join(r.choice('0123456789') for _ in range(k)))}"))
        k = r.choice([1, 2, 9, 25, 100, 1000, 3391, 3392, 4296, 4297])
        out.append(("qr-alphanumérique", f"qr {hx(''.join(r.choice(alnum) for _ in range(k)))}"))
    for _ in range(n):
        parts = []
        for _ in range(r.randint(1, 12)):
            m = r.random()
            ln = r.randint(1, 30)
            if m < 0.3:
                parts.append(''.join(r.choice('0123456789') for _ in range(ln)))
            elif m < 0.6:
                parts.append(''.join(r.choice(alnum) for _ in range(ln)))
            elif m < 0.8:
                parts.append(''.join(r.choice('abcdefghij?&=é') for _ in range(ln)))
            else:
                parts.append(''.join(chr(r.choice([0x3042, 0x3001, 0xff71, 0x212b, 0x65e5, 0x672c, 0x8a9e, 0x4e00 + r.randint(0, 2000)])) for _ in range(ln)))
        out.append(("qr-mélange", f"qr {hx(''.join(parts))}"))
    for _ in range(n // 2):
        s = ''.join(chr(r.choice([r.randint(0x80, 0xd7ff), r.randint(0xe000, 0xffff), r.randint(0x10000, 0x10ffff)]))
                    for _ in range(r.randint(1, 200)))
        b = s.encode('utf-8', 'surrogatepass')
        try:
            b.decode('utf-8')
        except UnicodeDecodeError:
            continue
        out.append(("qr-utf8", f"qr {b.hex()}"))
    for s in ["", "a", "1", "A", "01234567", "HELLO WORLD", "\x00", "\x00\x01" * 100]:
        out.append(("qr-limites", f"qr {hx(s)}"))
    return out


def corpus(directory):
    """Corpus de fuzz/fuzz_qr (octet 0 : niveau ; le hub emploie M) : entrées UTF-8 rejouées."""
    import os
    out = []
    if not directory or not os.path.isdir(directory):
        return out
    for name in sorted(os.listdir(directory)):
        data = open(os.path.join(directory, name), 'rb').read()[1:]
        try:
            data.decode('utf-8')
        except UnicodeDecodeError:
            continue
        out.append(("corpus-fuzz-qr", f"qr {data.hex()}"))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--oracle", required=True)
    ap.add_argument("--c", required=True)
    ap.add_argument("--n", type=int, default=400)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--corpus", help="fuzz/corpus/fuzz_qr")
    a = ap.parse_args()
    r = random.Random(a.seed)
    cs = cases(r, a.n) + corpus(a.corpus)
    lines = [l for _, l in cs]
    ro, co = run(a.oracle, lines), run(a.c, lines)
    stats = collections.defaultdict(collections.Counter)
    fails = 0
    for (fam, line), x, y in zip(cs, ro, co):
        v = "identique" if x == y else "ÉCART"
        stats[fam][v] += 1
        stats[fam]["err" if x == "err" else "ok"] += 1
        if v == "ÉCART":
            fails += 1
            if fails <= 5:
                print(f"[ÉCART] {fam}: {line[:120]}\n  rust={x[:120]}\n  c   ={y[:120]}")
    print(f"{'famille':22} {'cas':>6} {'identiques':>10} {'ÉCART':>6} {'dont trop longs (err)':>22}")
    tot = collections.Counter()
    for fam in sorted(stats):
        c = stats[fam]
        tot.update(c)
        print(f"{fam:22} {c['ok'] + c['err']:6} {c['identique']:10} {c['ÉCART']:6} {c['err']:22}")
    print(f"{'TOTAL':22} {tot['ok'] + tot['err']:6} {tot['identique']:10} {tot['ÉCART']:6} {tot['err']:22}")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
