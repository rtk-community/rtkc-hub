#!/usr/bin/env python3
"""Comparaison du courriel construit par le hub C (src/mail.c) avec l'oracle Rust (lettre 0.11.26 et email-encoding 0.4.4,
même construction que alerts::send_mail). Verdicts : identique (message, expéditeur et
destinataire de l'enveloppe, octet pour octet) ; « C plie (> 998) » : une ligne d'en-tête From ou To
que lettre laisse dépasser 998 octets (RFC 5322) est coupée devant « <adresse> », rien d'autre ne
change ; « C plus strict » permis SEULEMENT pour les
adresses hors du sous-ensemble repris (mail.c : nom entre guillemets, formes obsolètes, blancs
dans l'adresse, domaines Unicode, adresses entre crochets) ; ÉCART pour tout le reste.

  python3 -I tools/compare_mail.py --oracle …/hub-auth-oracle --c build/mh-auth-cli-san [--n 1500]
"""
import argparse
import collections
import random
import subprocess
import sys

SUJETS = ["Hub de RTK Community : alerte de sécurité", "Hub de RTK Community : mot de passe oublié"]
CORPS_REEL = [
    "Bonjour,\n\nUne réinitialisation du mot de passe du compte « admin » du Hub de RTK Community a été demandée depuis l'adresse 127.0.0.1.\n\nPour choisir un nouveau mot de passe, ouvrez ce lien dans les 30 minutes (il ne sert qu'une fois) :\nhttp://127.0.0.1:8080/#reinitialiser=AbCdEfGhJkLmNpQrStUvWxYz23456789abcdefgh\n\nToutes les sessions ouvertes du compte seront alors déconnectées.\n\nSi vous n'avez rien demandé, ignorez ce message : votre mot de passe actuel reste valable. Plusieurs messages non demandés : quelqu'un essaie peut-être d'entrer, prévenez l'administrateur.\n",
    "Identifiant piège « root » essayé depuis 192.0.2.7. Aucun compte ne porte ce nom : c'est la signature d'un robot qui essaie des mots de passe.",
]
DE_OK = ["hub@exemple.invalid", "Hub de RTK Community <hub@exemple.invalid>", "Hub de RTK Community <hub@exemple.invalid>",
         "Hub <a.b-c_d+e@sous.domaine.exemple>", "Ünïcødé Ñàmé Très Long Pour Plier La Ligne Du Champ From <x@y.z>",
         "  hub@exemple.invalid  ", "<hub@exemple.invalid>", "Nom\tTab <a@b.c>", "A  B   C <a@b.c>",
         "Ä <a@b.c>", "x" * 80 + " <a@b.c>", "Sécurité Hub de RTK Community Alertes Réseau Bases Stations Caster <alerte@hub.exemple>",
         "1.2.3.4@x.y", "a@1.2.3.4", "o'brien@exemple.fr", "a!#$%&'*+/=?^_`{|}~-@x.y"]
DE_HORS = ['"Hub RTK Community" <hub@exemple.invalid>', "J. Doe <a@b.c>", "a. b@c.d", "a@[127.0.0.1]",
           "a@exemple.fr (commentaire)", "élodie@exemple.fr", "a@exémple.fr"]
DE_FAUX = ["", "pas-une-adresse", "a@", "@b.c", "a@@b.c", "a..b@c.d", ".a@b.c", "a@-b.c", "a@b-.c", "a@b..c",
           "Nom <a@b.c", "Nom a@b.c>", "a" * 65 + "@b.c", "a@" + "b" * 64 + ".c", "a@" + ".".join(["b" * 60] * 5),
           "a b@c.d", "a@b c.d", "<>", "Nom <>", "a@b.c, d@e.f"]


def hx(s):
    return s.encode().hex()


def mot(r):
    return r.choice(["RTK Community", "Hub", ":", "alerte", "sécurité", "été", "naïve", "😀", "日本語", "a" * r.randint(1, 90),
                     "=?utf-8?b?", "x=y", "\t", "", "é" * r.randint(1, 40), "ÿ", "€", "?", "_", "-", "\x01", "\x7f"])


def corps(r):
    k = r.random()
    if k < 0.2:
        return r.choice(CORPS_REEL)
    if k < 0.4:
        return "".join(chr(r.choice([r.randint(32, 126), 10, 13, 9, 0x20, 0xe9, 0x2603, 0x1f600])) for _ in range(r.randint(0, 600)))
    if k < 0.55:
        lignes = [" ".join(mot(r) for _ in range(r.randint(0, 20))) for _ in range(r.randint(1, 8))]
        return r.choice(["\n", "\r\n", "\r", "\n\n"]).join(lignes) + r.choice(["", "\n", " ", "\t", "\r", " \n", "\t\r\n"])
    if k < 0.65:
        return "".join(r.choice(["=", ".", " ", "\t", "\n", "a", "é", "\r", "\r\n", "x" * 74]) for _ in range(r.randint(0, 200)))
    if k < 0.75:
        return "".join(chr(r.randint(1, 0x7f)) for _ in range(r.randint(0, 400)))
    if k < 0.85:
        return "".join(chr(r.randint(0x80, 0x7ff)) for _ in range(r.randint(1, 300)))
    return "".join(r.choice("abc .\n") for _ in range(r.randint(0, 300)))


def sujet(r):
    if r.random() < 0.3:
        return r.choice(SUJETS)
    sep = [" ", "  ", " ", " ", "\t"]
    return "".join(mot(r) + r.choice(sep) for _ in range(r.randint(0, 25))).rstrip(r.choice(["", " "]))


def plie_998(x):
    """Réponse de l'oracle avec le seul écart permis : une ligne d'en-tête From/To de plus de 998
    octets coupée devant son dernier « <adresse> » (lettre ne plie pas là). None si rien à plier."""
    if not x.startswith("ok "):
        return None
    ok, f, t, h = x.split(" ")
    m = bytes.fromhex(h)
    fin = m.find(b"\r\n\r\n")
    tete, reste = m[:fin], m[fin:]
    lignes, change = tete.split(b"\r\n"), False
    for i, l in enumerate(lignes):
        k = l.rfind(b" <")
        if len(l) > 998 and l.endswith(b">") and k > 0 and (l.startswith(b"From: ") or l.startswith(b"To: ")
                                                              or (i and l.startswith(b" "))):
            lignes[i] = l[:k] + b"\r\n" + l[k:]
            change = True
    if not change:
        return None
    return f"{ok} {f} {t} {(b'\r\n'.join(lignes) + reste).hex()}"


def run(binary, lines):
    data = ("\n".join(lines) + "\n").encode()
    p = subprocess.run([binary], input=data, capture_output=True, timeout=3600)
    if p.returncode != 0:
        sys.exit(f"{binary} : code {p.returncode}\n{p.stderr.decode(errors='replace')[-3000:]}")
    res = p.stdout.decode().split("\n")
    if len(res) - 1 != len(lines):
        sys.exit(f"{binary} : {len(res) - 1} réponses pour {len(lines)} lignes")
    return res[:-1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--oracle", required=True)
    ap.add_argument("--c", required=True)
    ap.add_argument("--n", type=int, default=1500)
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()
    r = random.Random(a.seed)
    cases = []
    t = 1795000000
    for _ in range(a.n):
        cases.append(("message", f"mail {hx(r.choice(DE_OK))} {hx(r.choice(DE_OK[:12]))} {hx(sujet(r))} {hx(corps(r))} {t + r.randint(0, 10**9)}", False))
    for s in SUJETS:
        for b in CORPS_REEL:
            cases.append(("messages du hub", f"mail {hx('Hub de RTK Community <hub@exemple.invalid>')} {hx('admin@exemple.invalid')} {hx(s)} {hx(b)} {t}", False))
    # email-encoding 0.4.3 : pas de nouvelle ligne devant des blancs seuls (tabulations), corps
    # avec un NUL ou un CR nu codé (quoted-printable) même court et en ASCII.
    sujets_blancs = ["A" * 66 + " \t " + "B" * 73 + " \t", " \t", "\t\t\t", "x" + " \t" * 60,
                     "\t " * 50 + "fin", "a" * 70 + " " + "\t" * 30 + " b", " \t" * 30 + " " + "c" * 80,
                     "é" * 30 + " \t \t " + "é" * 30, "\t" * 100]
    for _ in range(200):
        sujets_blancs.append("".join(r.choice(["\t", " ", " \t", "\t ", "a", "B" * r.randint(1, 80), "é"])
                                     for _ in range(r.randint(1, 40))))
    corps_nuls = ["abcd\0efgh", "0123\r4567", "0123\r", "\r0123", "0123\n\r4567", "0123\r\n4567",
                  "0123\n4567", "\r\n\r\n", "\0", "a\r\n.\r\nb", ".\n.\r.", "fin\r\n"]
    for x in sujets_blancs:
        cases.append(("email-encoding 0.4.3", f"mail {hx('a@b.c')} {hx('d@e.f')} {hx(x)} {hx('b')} {t}", False))
    for b in corps_nuls:
        cases.append(("email-encoding 0.4.3", f"mail {hx('a@b.c')} {hx('d@e.f')} {hx('s')} {hx(b)} {t}", False))
    # Ligne d'en-tête de plus de 998 octets (RFC 5322) : nom affiché d'un seul mot très long
    # (SMTP_FROM). lettre 0.11.26 garde « <adresse> » sur la même ligne ; le C va à la ligne
    # devant, et seulement là (fuzz_mail, graine from-nom-long).
    longs = [("x" * k) + " <ub@exl.d>" for k in (960, 980, 981, 982, 983, 1000, 1040, 2000)]
    longs += ["a " + "x" * 1040 + " <ub@exl.d>", "é " + "y" * 1000 + " <a@b.c>", "x" * 1040 + " <" + "l" * 64 + "@d.e>"]
    for _ in range(40):
        longs.append(r.choice(["", "Hub ", "é "]) + "z" * r.randint(900, 1100) + " <a@b.c>")
    for x in longs:
        cases.append(("en-tête > 998 octets", f"mail {hx(x)} {hx('a@b.c')} {hx('s')} {hx('b')} {t}", False))
        cases.append(("en-tête > 998 octets", f"mail {hx('a@b.c')} {hx(x)} {hx('s')} {hx('b')} {t}", False))
    for x in DE_HORS:
        cases.append(("adresse hors sous-ensemble", f"mail {hx(x)} {hx('a@b.c')} {hx('s')} {hx('b')} {t}", True))
        cases.append(("adresse hors sous-ensemble", f"mail {hx('a@b.c')} {hx(x)} {hx('s')} {hx('b')} {t}", True))
    for x in DE_FAUX:
        cases.append(("adresse invalide", f"mail {hx(x)} {hx('a@b.c')} {hx('s')} {hx('b')} {t}", False))
        cases.append(("adresse invalide", f"mail {hx('a@b.c')} {hx(x)} {hx('s')} {hx('b')} {t}", False))
    lines = [c[1] for c in cases]
    ro, co = run(a.oracle, lines), run(a.c, lines)
    stats = collections.defaultdict(collections.Counter)
    fails = 0
    for (fam, line, strict_ok), x, y in zip(cases, ro, co):
        if x == y:
            v = "identique"
        elif plie_998(x) == y:
            v = "C plie (> 998)"
        elif strict_ok and x.startswith("ok") and y.startswith("err"):
            v = "C plus strict"
        else:
            v = "ÉCART"
        stats[fam][v] += 1
        if v == "ÉCART":
            fails += 1
            if fails <= 4:
                xs = bytes.fromhex(x.split(" ")[-1]).decode(errors="replace") if x.startswith("ok") else x
                ys = bytes.fromhex(y.split(" ")[-1]).decode(errors="replace") if y.startswith("ok") else y
                print(f"[ÉCART] {fam}: {line[:100]}\n--- rust\n{xs[:900]}\n--- c\n{ys[:900]}")
    tot = collections.Counter()
    print(f"\n{'famille':28} {'cas':>6} {'identiques':>10} {'C plus strict':>14} {'C plie':>7} {'ÉCART':>6}")
    for fam in sorted(stats):
        c = stats[fam]
        tot.update(c)
        print(f"{fam:28} {sum(c.values()):6} {c['identique']:10} {c['C plus strict']:14} {c['C plie (> 998)']:7} {c['ÉCART']:6}")
    print(f"{'TOTAL':28} {sum(tot.values()):6} {tot['identique']:10} {tot['C plus strict']:14} {tot['C plie (> 998)']:7} {tot['ÉCART']:6}")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
