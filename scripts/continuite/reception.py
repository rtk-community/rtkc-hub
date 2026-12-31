#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essai court du caster préparé. Aucune adresse de destination configurable."""
import argparse
import contextlib
import json
import math
import sys
import time
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "temoin_rtcm"))
from livraison import relever


def verifier(ok, raison):
    if not ok:
        raise RuntimeError(raison)


def trame(crc, type_rtcm, station, epoque, suite=False):
    """Vecteur témoin à une cellule. Les sorties attendues sont encodées séparément."""
    niveau = type_rtcm % 10
    bits = f"{type_rtcm:012b}{station:012b}{epoque:030b}{int(suite)}" + "0" * 18
    bits += "1" + "0" * 63 + "01" + "0" * 30 + "1"
    bits += f"{70:08b}" + ("0000" if niveau == 7 else "") + f"{128:010b}"
    bits += "0" * {7: 94, 4: 48}[niveau]
    taille = (len(bits) + 7) // 8
    charge = int(bits.ljust(8 * taille, "0"), 2).to_bytes(taille, "big")
    paquet = b"\xd3" + taille.to_bytes(2, "big") + charge
    return paquet + crc(paquet).to_bytes(3, "big")


def p99(valeurs):
    if not valeurs:
        raise ValueError("série vide")
    return sorted(valeurs)[math.ceil(len(valeurs) * 0.99) - 1]


def mesurer(s, travail, proc, bilan, controle_fin):
    port = s.PORT + 3
    with contextlib.ExitStack() as pile:
        def ouvrir(requete, statut):
            sock = pile.enter_context(s.cnx(port))
            sock.sendall(requete.encode("ascii"))
            entete, etat = s.lire(sock, 2, jusqua=b"\r\n\r\n")
            verifier(etat == "OK" and s.tete(entete) == statut, "ouverture NTRIP")
            return sock

        def rover(mp):
            gga = s.gga_vbs(48.85, 2.35).decode("ascii").strip()
            return ouvrir(f"GET /{mp} HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n"
                          f"Ntrip-GGA: {gga}\r\n\r\n", "HTTP/1.1 200 OK")

        lectures = {nom: ([], bytearray()) for nom in ("direct", "filtre", "nouveau")}

        def collecter(sock, attendu, donnees):
            cle = "direct" if sock is direct else "filtre" if sock is filtre else "nouveau"
            ref, capture = lectures[cle]
            ref.append(attendu)
            capture.extend(donnees)

        def recevoir(sock, attendu, nom):
            donnees, etat = s.lire(sock, 2, n=len(attendu))
            fin = time.monotonic_ns()
            verifier(etat == "OK" and donnees == attendu, f"{nom} : contenu, ordre, CRC ou délai")
            # Le groupe multiconstellation contient deux trames distinctes.
            while attendu:
                taille = 6 + ((attendu[1] & 3) << 8) + attendu[2]
                collecter(sock, attendu[:taille], donnees[:taille])
                attendu, donnees = attendu[taille:], donnees[taille:]
            return fin

        def paquet(t, i, station=1, suite=False):
            return trame(s.crc24q, t, station, 100000 + 100 * i, suite)

        a = ouvrir("SOURCE mdp-essai-un /BASE1\r\n\r\n", "ICY 200 OK")
        b = ouvrir("SOURCE mdp-essai-deux /BASE2\r\n\r\n", "ICY 200 OK")
        direct, filtre = rover("BASE1"), rover("NEAR4")
        latences = []
        for i in range(100):
            entre, attendu = paquet(1077, i), paquet(1074, i)
            debut = time.monotonic_ns()
            a.sendall(entre)
            fin = recevoir(filtre, attendu, "MSM4")
            recevoir(direct, entre, "MSM7")
            latences.append((fin - debut) / 1e6)
        bilan.update(paires=len(latences), trajet_p99_ms=round(p99(latences), 3))

        if controle_fin:
            debut = paquet(1077, 100, suite=True)
            fin = paquet(1094, 100)
            a.sendall(debut + fin)
            recevoir(filtre, paquet(1074, 100), "fin retirée par le filtre")
            recevoir(direct, debut + fin, "accès direct multiconstellation")
            seul = paquet(1077, 101, suite=True)
            t0 = time.monotonic_ns()
            a.sendall(seul)
            t1 = recevoir(filtre, paquet(1074, 101, suite=True), "fin inconnue")
            recevoir(direct, seul, "accès direct sans fin")
            bilan["fragment_ms"] = round((t1 - t0) / 1e6, 3)

        # Le rechargement concerne les nouvelles connexions. Vérifier les deux générations.
        s.ecrire(travail, "caster.yaml", s.config_filtre(""))
        verifier(s.recharger(travail, proc, "Reloading configuration"), "rechargement")
        nouveau = rover("NEAR4")
        a.sendall(paquet(1077, 102))
        recevoir(direct, paquet(1077, 102), "direct après rechargement")
        recevoir(nouveau, paquet(1077, 102), "nouveau rover sans conversion")
        dernier = recevoir(filtre, paquet(1074, 102), "ancienne session conservée")
        bilan["rechargement"] = True

        # Ni nouvelle GGA, ni reconnexion. La seconde base est déjà enregistrée.
        a.close()
        for i in range(1, 21):
            time.sleep(0.1)
            b.sendall(paquet(1077, 102 + i, 2))
            donnees, etat = s.lire(filtre, 0.08, n=len(paquet(1074, 102 + i, 2)))
            if donnees or etat == "EOF":
                arrivee = time.monotonic_ns()
                verifier(donnees == paquet(1074, 102 + i, 2), "bascule du rover filtré")
                recevoir(nouveau, paquet(1077, 102 + i, 2), "bascule du rover non filtré")
                bilan.update(bascule_ms=round((arrivee - dernier) / 1e6, 3),
                             envois_avant_reprise=i - 1)
                collecter(filtre, paquet(1074, 102 + i, 2), donnees)
                bilan["sorties"] = {}
                for nom, (ref, capture) in lectures.items():
                    rapport, _, _ = relever(ref, capture)
                    rapport.pop("rangs")
                    bilan["sorties"][nom] = rapport
                    verifier(rapport["conforme"], "écart côté rover " + nom)
                verifier(i == 1, "époque manquante à la bascule")
                return
        raise RuntimeError("aucune reprise")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("preparation", type=Path)
    parser.add_argument("--verifier-fin", action="store_true", help="contrat de la PR #121")
    args = parser.parse_args()
    base = args.preparation.resolve()
    sys.path.insert(0, str(base / "tests"))
    import service as s

    filtre = s.FILTRE_NEAR4.replace("msm7_4", "msm7_3")
    fichiers = [("caster.yaml", s.config_filtre(filtre)),
                ("sourcetable.dat", s.SOURCETABLE_FILTRE), ("source.auth", s.AUTH)]
    bilan = dict(essai="reception", ok=False, fragment_ms=None)

    def scenario(travail, proc):
        mesurer(s, travail, proc, bilan, args.verifier_fin)

    try:
        s.executer(str(base / "build/test/caster"), [], "reception", fichiers,
                   s.PORT + 3, scenario, [])
        verifier(not s.echecs and bilan.get("bascule_ms") is not None, "processus du caster")
        bilan["ok"] = True
    except (RuntimeError, OSError) as exc:
        bilan["erreur"] = str(exc)
    print(json.dumps(bilan, ensure_ascii=False))
    return 0 if bilan["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
