# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
# Étape 3 : découpage RTCM par l'actuel (octets hors trame, trame coupée, CRC faux, longueur
# quelconque) et journal « RTCM: N packets sent » (quand, avec quel nombre).
import os, sys; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sonde import *
import time
c = Caster("p20", fichiers_banc(**{"caster.yaml": YAML_MIN}), port=26420)
c.start(); P = c.port
T0 = time.monotonic()
def t():
    return "%6.2f" % (time.monotonic() - T0)
def source(m, pw):
    s = cnx(P); s.sendall(("SOURCE %s /%s\r\n\r\n" % (pw, m)).encode()); lire(s, 0.5, 0.3); return s
def rover(m):
    r = cnx(P); r.sendall(("GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n" % m).encode())
    d, e = lire(r, 0.6, 0.4); return r
def montre(titre, r, delai=0.6):
    d, e = lire(r, delai, 0.4)
    print("%s %s : %d octets [%s] %s" % (t(), titre, len(d), e, esc(d[:120])))
    return d

print(t(), "== A : une trame toutes les 0,1 s pendant 3,5 s, un rover qui lit (BASE1)")
s = source("BASE1", "motdepasse-base1"); r = rover("BASE1")
for k in range(35):
    s.sendall(trame(1077, 10, k)); time.sleep(0.1)
montre("A reçu", r); r.close(); s.close(); time.sleep(0.3)

print(t(), "== B : une trame sans abonné, puis 150 trames rapides à un rover (BASE2)")
s = source("BASE2", "motdepasse-base2"); s.sendall(trame(1077, 10, 0)); time.sleep(0.3); r = rover("BASE2")
for k in range(150):
    s.sendall(trame(1077, 10, k)); time.sleep(0.002)
d = montre("B reçu", r); r.close(); s.close(); time.sleep(0.3)

print(t(), "== C : 3000 trames à 1 ms, un rover qui lit (BASE3)")
s = source("BASE3", "motdepasse-base3"); r = rover("BASE3")
tot = 0
for k in range(3000):
    s.sendall(trame(1077, 10, k)); time.sleep(0.001)
    if k % 200 == 0:
        d, e = lire(r, 0.01, 0.005); tot += len(d)
d, e = lire(r, 1, 0.5); tot += len(d)
print(t(), "C reçu", tot, "octets attendus", 3000 * 16); r.close(); s.close(); time.sleep(0.3)

print(t(), "== D : texte seul (sans 0xD3) : relayé tout de suite ?")
s = source("BASE1", "motdepasse-base1"); r = rover("BASE1")
s.sendall(b"abc"); montre("D après 'abc'", r)
s.sendall(trame(1077, 10, 1)); montre("D après une trame", r)
print(t(), "== E : trame coupée : la première moitié est-elle relayée seule ?")
tr = trame(1077, 20, 2)
s.sendall(tr[:8]); montre("E après 8 octets", r)
s.sendall(tr[8:]); montre("E après le reste", r)
print(t(), "== F : 0xD3 suivi de bits réservés non nuls (D3 FC 05 …)")
s.sendall(b"\xd3\xfc\x05" + b"x" * 8); montre("F", r)
s.sendall(trame(1077, 10, 3)); montre("F puis trame", r)
print(t(), "== G : longueur 0 (D3 00 00 + CRC)")
z = bytes([0xD3, 0, 0]); cz = crc24q(z); s.sendall(z + bytes([cz >> 16, (cz >> 8) & 255, cz & 255])); montre("G", r)
print(t(), "== H : longueur maximale 1023")
s.sendall(trame(1077, 1023, 4)); montre("H", r)
print(t(), "== I : CRC faux sur une trame entière")
b = bytearray(trame(1077, 10, 5)); b[-1] ^= 1; s.sendall(bytes(b)); montre("I", r)
print(t(), "== J : texte 'xyz' puis fin de la source : le texte arrive-t-il ?")
s.sendall(b"xyz"); time.sleep(0.3); s.close(); montre("J", r, 1.5); r.close(); time.sleep(0.3)
print(t(), "== K : 0xD3 au milieu d'un texte, longueur annoncée 5, puis trame")
s = source("BASE1", "motdepasse-base1"); r = rover("BASE1")
s.sendall(b"ab\xd3\x00\x05cd"); montre("K", r)
s.sendall(trame(1077, 10, 6)); montre("K puis trame", r)
s.sendall(trame(1077, 10, 7)); montre("K puis trame 2", r)
s.close(); r.close(); time.sleep(0.3)
c.stop()
print()
st = c.log().splitlines()
print("\n".join(l[11:] for l in st if "Reloading" not in l and "listener" not in l))
