"""Essais de mh-amonts avec des corps de sourcetable entièrement fictifs."""

from pathlib import Path
import os
import secrets
import subprocess
import sys
import tempfile


ENTETE = b"priorite\tligne\tdecision\treference_priorite\treference_ligne\n"
TEMOIN = secrets.token_hex(18)


def flux(nom, *, identifiant=TEMOIN, generateur="essai", nmea="0", solution="0", fmt="RTCM 3.3"):
    champs = ["STR", nom, identifiant, fmt, "1077(1)", "2", "GPS", TEMOIN, "FRA",
              "46.0", "2.0", nmea, solution, generateur, "none", "B", "N", "", TEMOIN]
    return ";".join(champs)


def table(*lignes):
    return ("\r\n".join([*lignes, "ENDSOURCETABLE"]) + "\r\n").encode()


def rapport(*lignes, tls=False):
    entete = ENTETE[:-1] + b"\ttls_declare\n" if tls else ENTETE
    return entete + b"".join(("\t".join(map(str, ligne)) + "\n").encode() for ligne in lignes)


def essai(exe, repertoire):
    local, a, b = [repertoire / nom for nom in ("local", "a", "b")]
    debut = ["--age-max", 300, "--local", 2, local]
    cadre_a = ["--amont", 10, 300, a]
    cadre_b = ["--amont", 20, 0, b]
    commande = debut + cadre_a + cadre_b

    def verifier(arguments, attendu=None, code=0, sortie=subprocess.PIPE):
        resultat = subprocess.run([exe, *map(str, arguments)], stdout=sortie, stderr=subprocess.PIPE,
                                  check=False, timeout=20)
        texte = resultat.stdout or b""
        assert TEMOIN.encode() not in texte + resultat.stderr, "témoin divulgué"
        assert resultat.returncode == code, (resultat.returncode, resultat.stderr[:500])
        assert texte == (attendu or b""), (texte[:500], attendu)
        if code == 0:
            assert not resultat.stderr, resultat.stderr[:500]
        else:
            assert resultat.stderr.startswith(b"mh-amonts"), resultat.stderr[:500]
            assert resultat.stderr.count(b"\n") == 1, resultat.stderr[:500]

    # Local au format du Hub, partenaires avec délimiteur. L'ordre des arguments est sans effet.
    local.write_text("# copie\n" + flux("L") + "\n" + flux("L") + "\n", encoding="utf-8")
    a.write_bytes(table("CAS;" + TEMOIN, "NET;" + TEMOIN, flux("L"), flux("A"), flux("A"),
                        flux("a"), flux("A.b-2_3"), flux(TEMOIN)))
    b.write_bytes(table(flux("A"), flux("L"), flux("B")))
    copies = {p: p.read_bytes() for p in repertoire.iterdir()}
    local_attendu = [(0, 2, "retenu", "-", "-"), (0, 3, "doublon", 0, 2)]
    attendu = rapport(*local_attendu, (10, 3, "conflit_local", 0, 2), (10, 4, "retenu", "-", "-"),
                      (10, 5, "doublon", 10, 4), (10, 6, "retenu", "-", "-"),
                      (10, 7, "retenu", "-", "-"), (10, 8, "retenu", "-", "-"),
                      (20, 1, "conflit_amont", 10, 4), (20, 2, "conflit_local", 0, 2),
                      (20, 3, "retenu", "-", "-"))
    verifier(commande, attendu)
    verifier(debut + cadre_b + cadre_a, attendu)
    assert copies == {p: p.read_bytes() for p in repertoire.iterdir()}
    with local.open("rb") as lecture_seule:
        verifier(commande, code=1, sortie=lecture_seule)

    local.write_bytes(table())
    a.write_bytes(table(flux("A")))
    b.write_bytes(table("# deuxième", flux("A")))
    verifier(debut + ["--amont", 30, 0, a] + cadre_b,
             rapport((20, 2, "retenu", "-", "-"), (30, 1, "conflit_amont", 20, 2)))
    verifier(debut + ["--amont", 10, 301, repertoire / "absent"] + cadre_b,
             rapport((10, 0, "obsolete", "-", "-"), (20, 2, "retenu", "-", "-")))
    verifier(["--age-max", 1, "--local", 2, local] + cadre_a, code=1)
    verifier(["--age-max", 0, "--local", 0, local] + cadre_b, rapport((20, 2, "retenu", "-", "-")))

    # La déclaration TLS concerne une seule copie. Elle ne modifie pas les priorités.
    local.write_bytes(table(flux("L")))
    strict = debut + ["--tls-strict"]
    local_tls = (0, 1, "retenu", "-", "-", "-")
    clair = cadre_a + ["--tls", "clair"]
    verifie = cadre_b + ["--tls", "verifie"]
    absent = repertoire / "absent"
    invalide = ["--amont", 30, 301, absent, "--tls", "invalide"]
    inconnu = ["--amont", 40, 0, a, "--tls", "inconnu"]
    sans_etat = ["--amont", 50, 0, a]
    refus_tls = (30, 0, "tls_invalide", "-", "-", "invalide")
    verifier(debut + clair + verifie + invalide + inconnu + sans_etat,
             rapport(local_tls, (10, 1, "retenu", "-", "-", "clair"),
                     (20, 2, "conflit_amont", 10, 1, "verifie"), refus_tls,
                     (40, 1, "conflit_amont", 10, 1, "inconnu"),
                     (50, 1, "conflit_amont", 10, 1, "inconnu"), tls=True))
    attendu_strict = rapport(local_tls, (10, 0, "tls_non_chiffre", "-", "-", "clair"),
                             (20, 2, "retenu", "-", "-", "verifie"), refus_tls,
                             (40, 0, "tls_non_renseigne", "-", "-", "inconnu"),
                             (50, 0, "tls_non_renseigne", "-", "-", "inconnu"), tls=True)
    verifier(strict + clair + verifie + invalide + inconnu + sans_etat, attendu_strict)
    verifier(strict + sans_etat + inconnu + invalide + verifie + clair, attendu_strict)
    verifier(strict + ["--amont", 1, 0, absent],
             rapport(local_tls, (1, 0, "tls_non_renseigne", "-", "-", "inconnu"), tls=True))
    verifier(strict + ["--amont", 1, 0, absent, "--tls", "clair"],
             rapport(local_tls, (1, 0, "tls_non_chiffre", "-", "-", "clair"), tls=True))
    verifier(strict + ["--amont", 1, 301, absent, "--tls", "verifie"],
             rapport(local_tls, (1, 0, "obsolete", "-", "-", "verifie"), tls=True))
    verifier(strict + ["--amont", 1, 0, absent, "--tls", "verifie"], code=1)
    for mode in (debut, strict):
        verifier(mode + cadre_a + ["--tls", "invalide"],
                 rapport(local_tls, (10, 0, "tls_invalide", "-", "-", "invalide"), tls=True))
    seize = [v for i in range(1, 17) for v in ("--amont", i, 0, a, "--tls", "verifie")]
    verifier(strict + seize, rapport(local_tls, (1, 1, "retenu", "-", "-", "verifie"),
                                     *((i, 1, "conflit_amont", 1, 1, "verifie")
                                       for i in range(2, 17)), tls=True))
    for erreur in (strict, strict + ["--tls-strict"] + cadre_a, commande + ["--tls-strict"],
                   debut + ["--tls", "verifie"] + cadre_a, commande + ["--tls"],
                   commande + ["--tls", ""], commande + ["--tls", "VERIFIE"],
                   commande + ["--tls", TEMOIN], debut + clair + ["--tls", "verifie"],
                   strict + clair + cadre_a, strict + seize + cadre_b):
        verifier(erreur, code=2)

    # Une réservation locale virtuelle protège son nom. Un refus distant ne réserve rien.
    local.write_bytes(table(flux("X", nmea="1")))
    virtuels = [flux("near"), flux("NeAr4"), flux("vbs-sud"), flux("VRS1"),
                flux("R", nmea="1"), flux("S", solution="1"),
                flux("T", identifiant="Station virtuelle"), flux("U", generateur="test-vBs")]
    invalides = [flux(TEMOIN + "?"), flux(""), flux("."), flux(".."), flux("I" * 101),
                 flux("P", nmea="2"), flux("Q", solution=""), flux("A", fmt=""),
                 "STR;" + TEMOIN, flux("A") + ";trop"]
    a.write_bytes(table(*(virtuels + invalides)))
    b.write_bytes(table(flux("X"), flux("R"), flux("P"), flux("I" * 100)))
    verifier(commande, rapport((0, 1, "virtuel", "-", "-"),
                               *((10, i, "virtuel", "-", "-") for i in range(1, 9)),
                               *((10, i, "invalide", "-", "-") for i in range(9, 19)),
                               (20, 1, "conflit_local", 0, 1), (20, 2, "retenu", "-", "-"),
                               (20, 3, "retenu", "-", "-"), (20, 4, "retenu", "-", "-")))

    for erreur in ([], debut, commande[:-1], debut + cadre_a * 2,
                   debut + ["--amont", 0, 1, a], debut + ["--amont", 65536, 1, a],
                   debut + ["--amont", 10, -1, a], debut + ["--amont", 10, "1s", a],
                   debut + ["--amont", 10, 4294967296, a], debut + ["--amont", 10, "", a],
                   debut + ["--amont", 10, TEMOIN, a],
                   debut + [v for i in range(1, 18) for v in ("--amont", i, 1, a)]):
        verifier(erreur, code=2)

    local.write_bytes(table(flux("ok")))
    for contenu in (b"", table("STR;incomplet"), table(flux("a/b"))):
        a.write_bytes(table())
        local.write_bytes(contenu)
        verifier(debut + cadre_a, code=1)
    local.write_bytes(table(flux("ok")))
    lien = repertoire / "lien"
    lien.symlink_to(local)
    tube = repertoire / "tube"
    os.mkfifo(tube)
    for chemin in (repertoire / "absent", repertoire, lien, tube):
        verifier(debut + ["--amont", 1, 0, chemin], code=1)

    a.write_bytes(table("#" * 8192))
    verifier(debut + cadre_a, rapport((0, 1, "retenu", "-", "-")))
    for contenu in (b"", flux("A").encode(), table("inconnu " + TEMOIN),
                    table() + table(), table() + flux("A").encode(), table(flux("A\x00B")),
                    table(flux("A\x1b")), b"STR;\xff\n" + table(), table("#" * 8193),
                    b"\n" * (8 * 1024 * 1024 + 1), b"STR;\n" * 65536 + table()):
        a.write_bytes(contenu)
        verifier(debut + cadre_a, code=1)

    # Les présences se jugent par origine avant la fusion. Le nom Z existe encore chez B.
    ancien_a, ancien_b = repertoire / "avant-a", repertoire / "avant-b"
    local.write_bytes(table(flux("L")))
    ancien_a.write_bytes(table("# copie", flux("Z"), flux("C"), flux("A"), flux("L"),
                               flux("V"), flux("Z"), flux("NEAR"), flux(TEMOIN)))
    ancien_b.write_bytes(table(flux("A"), flux("X")))
    a.write_bytes(table(flux("A"), flux("L"), flux("V", nmea="1"), flux("N")))
    b.write_bytes(table(flux("Z"), flux("A")))
    comparer_a = cadre_a + ["--precedent", ancien_a]
    comparer_b = cadre_b + ["--precedent", ancien_b]
    ici = (0, 1, "retenu", "-", "-")
    compare = (10, 0, "compare", "-", "-")
    manquants = [(10, 0, "disparu", 10, i) for i in (2, 3, 9)]
    attendu = rapport(ici, compare, *manquants, (10, 1, "retenu", "-", "-"),
                      (10, 2, "conflit_local", 0, 1), (10, 3, "virtuel", "-", "-"),
                      (10, 4, "retenu", "-", "-"), (20, 0, "compare", "-", "-"),
                      (20, 0, "disparu", 20, 2), (20, 1, "retenu", "-", "-"),
                      (20, 2, "conflit_amont", 10, 1))
    copies = {p: p.read_bytes() for p in (a, b, local, ancien_a, ancien_b)}
    verifier(debut + comparer_a + comparer_b, attendu)
    verifier(debut + comparer_b + comparer_a, attendu)
    assert copies == {p: p.read_bytes() for p in copies}
    for erreur in (debut + cadre_a + ["--precedent"], debut + comparer_a + ["--precedent", ancien_b],
                   debut + cadre_a + ["--precedent", ""], debut + ["--precedent", ancien_a] + cadre_a,
                   debut + cadre_a + ["--precedent", "--amont"], debut + comparer_a + ["--tls", "clair"]):
        verifier(erreur, code=2)

    # Une indisponibilité n'est jamais interprétée comme une liste vide.
    verifier(debut + ["--amont", 10, 301, absent, "--precedent", ancien_a],
             rapport(ici, (10, 0, "obsolete", "-", "-")))
    verifier(strict + clair + ["--precedent", ancien_a],
             rapport(local_tls, (10, 0, "tls_non_chiffre", "-", "-", "clair"), tls=True))
    verifier(debut + cadre_a + ["--tls", "invalide", "--precedent", ancien_a],
             rapport(local_tls, (10, 0, "tls_invalide", "-", "-", "invalide"), tls=True))
    indisponible = (10, 0, "indisponible", "-", "-")
    verifier(debut + ["--amont", 10, 0, absent, "--precedent", ancien_a], rapport(ici, indisponible))
    for corps in (b"", flux("A").encode(), table(flux("A"), "STR;" + TEMOIN),
                  table(flux("A")) + b"apres\n", table(flux("A"), flux("Z\x00"))):
        a.write_bytes(corps)
        verifier(debut + comparer_a + comparer_b,
                 rapport(ici, indisponible, (20, 0, "compare", "-", "-"), (20, 0, "disparu", 20, 2),
                         (20, 1, "retenu", "-", "-"), (20, 2, "retenu", "-", "-")))
    a.write_bytes(table())
    verifier(debut + comparer_a, rapport(ici, compare, *((10, 0, "disparu", 10, i)
                                                        for i in (2, 3, 4, 5, 6, 9))))
    a.write_bytes(table(flux("A")))
    ancien_a.write_bytes(table(flux("A")))
    verifier(strict + cadre_a + ["--tls", "verifie", "--precedent", ancien_a],
             rapport(local_tls, (*compare, "verifie"), (10, 1, "retenu", "-", "-", "verifie"), tls=True))
    for corps in (b"", flux("D").encode(), table(flux("D"), "STR;invalide")):
        ancien_a.write_bytes(corps)
        verifier(debut + comparer_a, rapport(ici, (10, 0, "precedent_indisponible", "-", "-"),
                                            (10, 1, "retenu", "-", "-")))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="amonts-" + TEMOIN, dir=".") as dossier:
        essai(Path(sys.argv[1]).resolve(), Path(dossier))
    print("mh-amonts — fusion, comparaisons par origine, politique TLS déclarative et limites vérifiées")
