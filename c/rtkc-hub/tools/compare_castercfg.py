#!/usr/bin/env python3
"""Comparaison des fonctions pures de castercfg.rs (oracle Rust) et de src/castercfg.c : mots de
passe de source.auth (SHA-512 crypt ou clair nettoyé), lignes STR, marques SSR et no-near,
préfixes de la blocklist, noms de mountpoint, bases mises de côté par le service VRS. Réponses identiques octet pour octet attendues.

  python3 -I tools/compare_castercfg.py --oracle …/hub-auth-oracle --c build/mh-auth-cli-san [--n 3000]
"""
import argparse
import collections
import ipaddress
import random
import re
import struct
import subprocess
import sys


def hx(s):
    return s.encode().hex()


def run(binary, lines):
    p = subprocess.run([binary], input=("\n".join(lines) + "\n").encode(), capture_output=True, timeout=3600)
    if p.returncode != 0:
        sys.exit(f"{binary} : code {p.returncode}")
    return p.stdout.decode().split("\n")[:-1]


def texte(r, n=20):
    return "".join(chr(r.choice([r.randint(0x20, 0x7e), 0x3b, 0x3a, 0x0a, 0x0d, 0x23, 0x24, 0xe9, 0x2003, 0x1f600]))
                   for _ in range(r.randint(1, n)))


def empreinte_refaite(rendu, clair):
    """« $6$… » que le caster ne saurait pas relire : le C écrit son empreinte, recalculée ici par openssl
    avec le sel rendu (le Rust laissait la valeur telle quelle)."""
    m = re.fullmatch(r"\$6\$([./0-9A-Za-z]{16})\$[./0-9A-Za-z]{86}", bytes.fromhex(rendu).decode() if rendu else "")
    if not m:
        return "empreinte attendue"
    propre = re.sub(r"[;:\r\n]", " ", clair)
    p = subprocess.run(["openssl", "passwd", "-6", "-salt", m.group(1), "-stdin"], input=propre.encode(),
                       capture_output=True, timeout=10, check=True)
    return hx(p.stdout.decode().strip())


def reseau(p):
    """Écarts voulus : le C met à zéro ce qui dépasse la longueur (le caster lit des réseaux exacts) et rend en
    IPv4 une IPv4 écrite en IPv6 ; le Rust garde le tout."""
    ip, barre, n = p.strip().partition("/")
    try:
        v4 = None if "%" in ip or "%" in p else ipaddress.IPv6Address(ip).ipv4_mapped
    except ValueError:
        v4 = None
    if v4 is not None:
        if not barre:
            return str(v4)
        if not re.fullmatch(r"\+?[0-9]+", n) or int(n) <= 96:
            return "refusé"
        ip, n = str(v4), str(int(n) - 96)
        p = f"{ip}/{n}"
    if "%" in p or not re.fullmatch(r"\+?[0-9]+", n):
        return p
    try:
        return f"{ipaddress.ip_network((ipaddress.ip_address(ip).packed, int(n)), strict=False).network_address}/{int(n)}"
    except ValueError:
        return p


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--oracle", required=True)
    ap.add_argument("--c", required=True)
    ap.add_argument("--n", type=int, default=3000)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    r = random.Random(a.seed)
    cas = []
    for _ in range(a.n // 6):
        clair = r.choice([texte(r, 40), "$6$deja$hache", "mdp", "x" * r.randint(60, 300)])
        h, suite = r.choice('01'), f"{hx(texte(r, 12))} {hx(texte(r, 12))} {hx(clair)}"
        # Écart voulu : un mot de passe que le caster prendrait pour une empreinte (« $a$b$c ») est écrit
        # par son empreinte, celle que le Rust calcule quand les empreintes sont allumées.
        empreinte = clair[0] == '$' and clair.count('$') > 2
        if clair.startswith('$6$'):
            cas.append(("auth_empreinte", f"authsecret {h} {suite}", clair))
        else:
            cas.append(("auth_secret", f"authsecret {h} {suite}", f"authsecret {'1' if empreinte else h} {suite}"))
    for _ in range(a.n):
        k = r.random()
        if k < 0.3:
            la = struct.unpack('<d', r.randbytes(8))[0]
        elif k < 0.6:
            la = round(r.uniform(-90, 90), r.randint(0, 9))
        else:
            la = r.choice([0.0, -0.0, 0.00005, -0.00005, 0.00015, 45.75000005, 1e300, -1e-300, 12.34565, 0.12345])
        lo = r.uniform(-180, 180)
        if la != la or abs(la) == float('inf'):
            continue
        debut = f"strline {hx(r.choice(['BASE1', 'X']))} {hx(texte(r))} {hx(r.choice(['-', texte(r)]))} {hx(r.choice(['FRA', texte(r, 5)]))}"
        # Écart voulu : une latitude hors de ±90° est écrite 0.0000, comme une position absente.
        cas.append(("str_line", f"{debut} {la!r} {lo!r}", f"{debut} {la if abs(la) <= 90 else 0.0!r} {lo!r}"))
    for _ in range(a.n // 3):
        champs = [texte(r, 8) for _ in range(r.randint(0, 22))]
        if r.random() < 0.3 and len(champs) > 18:
            champs[18] = r.choice(["no-near", " NO-NEAR x ", "  ", "abc", " "])
        if r.random() < 0.3 and len(champs) > 3:
            champs[3] = r.choice(["RTCM 3 SSR", "ssr", "rtcm 3.3", "IGS SsR"])
        l = ";".join(champs)
        cas.append(("mark_ssr", f"markssr {hx(l)}"))
        cas.append(("mark_no_near", f"marknonear {hx(l)}"))
    # Bases mises de côté par le service VRS (VRS_BASES_ECARTEES) : table et liste tirées au hasard
    noms = ["AGDE", "AGD", "MARS", "BASE1", "a.b-c_d", "X", "é", "nom invalide", "#AGDE", "A" * 101]
    blancs = ["", " ", "\t", "\r", "\u00a0", "\u2003", "\u3000"]
    for _ in range(a.n // 2):
        lignes = []
        for _ in range(r.randint(0, 8)):
            k = r.random()
            if k < 0.6:
                champs = [r.choice(noms + [texte(r, 6)])] + [texte(r, 6) for _ in range(r.randint(0, 20))]
                if r.random() < 0.3 and len(champs) > 18:
                    champs[18] = r.choice(["no-near", " NO-NEAR x ", "  ", "abc"])
                lignes.append(r.choice(["STR;", "str;", "STR", "CAS;"]) + ";".join(champs) + r.choice(["", "", "\r"]))
            else:
                lignes.append(r.choice(["# en-tête", "", texte(r, 30), "ENDSOURCETABLE"]))
        table = "\n".join(lignes) + r.choice(["\n", "", "\n\n"])
        liste = "".join(r.choice(blancs) + r.choice(noms + [texte(r, 5), "# commentaire", ""]) + r.choice(blancs)
                        + r.choice(["\n", "\r\n", "\n\n"]) for _ in range(r.randint(0, 6)))
        # champs hexadécimaux jamais vides (séparés par une espace)
        table, liste = table or "\n", liste or "\n"
        cas.append(("mark_set_aside", f"setaside {hx(table)} {hx(liste)}"))
    pre = ["192.0.2.7", " 192.0.2.7 ", "192.0.2.0/24", "192.0.2.0/32", "192.0.2.0/0", "192.0.2.0/33", "01.2.3.4",
           "2001:db8::1", "2001:DB8:0:0::/32", "::ffff:1.2.3.4", "::1/128", "::/0", "fe80::1%eth0", "1.2.3.4/+8",
           "1.2.3.4/08", "1.2.3.4/-1", "1.2.3", "a.b.c.d", "", "/24", "1.2.3.4/", "1.2.3.4/256", "1.2.3.4 /24",
           " 1.2.3.4 ", "2001:0db8:0000:0000:0000:0000:0000:0001", "1:2:3:4:5:6:7:8", "1::2:0:0:3"]
    pre += ["203.0.113.77/24", " 2001:db8::77/64 ", "10.255.255.255/9", "2001:db8:ffff::/33", "1.2.3.5/31",
            "::ffff:203.0.113.77", "::ffff:203.0.113.77/120", "::ffff:203.0.113.77/24", "::ffff:203.0.113.77/96",
            "::FFFF:cb00:714d/128", "::ffff:203.0.113.77/129", "::fffe:203.0.113.77/120"]
    for _ in range(a.n // 3):
        if r.random() < 0.5:
            p = ".".join(str(r.randint(0, 300)) for _ in range(4))
        else:
            p = ":".join(r.choice(["0", "1", "ffff", "db8", "", "a"]) for _ in range(r.randint(2, 8)))
        if r.random() < 0.5:
            p += "/" + str(r.randint(0, 140))
        pre.append(p)
    cas += [("normalize_prefix", f"prefix {hx(p)}", f"prefix {hx(reseau(p))}") for p in pre]
    for m in ["BASE1", "a.b-c_d", "", "A" * 100, "A" * 101, "é", "a b", "a/b", "a:b"]:
        cas.append(("valid_mountpoint", f"mountpoint {hx(m)}"))
    lines = [c[1] for c in cas]
    # Troisième champ d'un cas : la demande faite au Rust (écart voulu), ou le clair d'une empreinte refaite.
    ro, co = run(a.oracle, [c[2] if len(c) > 2 and c[0] != "auth_empreinte" else c[1] for c in cas]), run(a.c, lines)
    for i, c in enumerate(cas):
        if c[0] == "auth_empreinte":
            ro[i] = empreinte_refaite(co[i], c[2])
    st = collections.defaultdict(collections.Counter)
    fails = 0
    for (fam, l, *_), x, y in zip(cas, ro, co):
        v = "identique" if x == y else "ÉCART"
        st[fam][v] += 1
        if v == "ÉCART":
            fails += 1
            if fails <= 6:
                print(f"[ÉCART] {fam}: {l[:120]}\n  rust={x[:160]}\n  c   ={y[:160]}")
    for fam, c in sorted(st.items()):
        print(f"{fam:18} {sum(c.values()):6} cas, {c['identique']:6} identiques, {c['ÉCART']} écarts")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
