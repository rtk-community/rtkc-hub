#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Endurance du caster. Sans option, vérifications à blanc uniquement."""
import argparse
import base64
import json
import os
from pathlib import Path
import select
import signal
import socket
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(1, str(Path(__file__).resolve().parents[1]))
from sante_caster.bilan import page
from capacite.scenario_caster import simuler
from mesure import (BASES, DUREE, MINUTES, REPRISES, ROVERS, REPRISE_MAX_S, RETARD_MAX_S,
                    LIBRE_MIN, Flux, alertes, derive_caster, verdict, criteres, compter_absentes, conclure)
from pile import IP, TLS, YAML, Pile, empreintes, programmes_livres


def verifier_reseau():
    if {nom for _, nom in socket.if_nameindex()} != {"lo"}:
        raise RuntimeError("seule l'interface lo est permise")


def gga():
    utc = time.strftime("%H%M%S", time.gmtime())
    ligne = f"GPGGA,{utc}.00,4500.0000,N,00300.0000,E,4,12,0.90,300.0,M,47.0,M,,"
    somme = 0
    for octet in ligne.encode():
        somme ^= octet
    return f"${ligne}*{somme:02X}\r\n".encode()


def connecter(pile, mp):
    with socket.create_connection((IP, TLS), timeout=4) as brut:
        s = pile.tls.wrap_socket(brut, server_hostname=IP)
    try:
        auth = base64.b64encode(pile.comptes[mp].encode()).decode()
        s.sendall((f"GET /{mp} HTTP/1.1\r\nHost: {IP}:{TLS}\r\nNtrip-Version: Ntrip/2.0\r\n"
                   f"User-Agent: NTRIP endurance\r\nAuthorization: Basic {auth}\r\n\r\n").encode())
        # Le caster renvoie le RTCM brut. Ne pas consommer la première trame avec l'en-tête.
        tete = bytearray()
        while not tete.endswith(b"\r\n\r\n"):
            b = s.recv(1)
            if not b or len(tete) >= 8192:
                raise RuntimeError("réponse NTRIP incomplète " + mp)
            tete.extend(b)
        if not tete.startswith(b"HTTP/1.1 200 ") or b"gnss/data" not in tete:
            raise RuntimeError("flux NTRIP refusé " + mp)
        if mp == "NEAR":
            s.sendall(gga())
        return s
    except BaseException:
        s.close()
        raise


def journal(d, nom, **valeurs):
    with (d / nom).open("a", encoding="utf-8") as f:
        print(json.dumps(dict(utc=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), **valeurs)), file=f)


def publier(d, bilan):
    tmp = d / "bilan.tmp"
    tmp.write_text(json.dumps(bilan, indent=2) + "\n", encoding="utf-8")
    tmp.replace(d / "bilan.json")


def heure_gps_ms():
    # Même échelle que le simulateur, GPS = UTC + 18 secondes depuis 2017.
    return int((time.time() - 315964800 + 18) * 1000)


def mesurer(d, pile, prises, bilan):
    for mp in ROVERS:
        prises[mp] = connecter(pile, mp)
    debut = time.monotonic()
    flux = {mp: Flux(debut) for mp in ROVERS}
    prochaine_gga = debut + 5
    heures = []
    bilan.update(etat="en_cours", epoques=dict.fromkeys(ROVERS, 0), lacunes_gps=dict.fromkeys(ROVERS, 0),
                 premiere_correction_s=dict.fromkeys(ROVERS), rotations=[], pire_trou_s=0, pire_p99_ms=0)
    compter_absentes(bilan)
    publier(d, bilan)
    for minute in range(1, MINUTES + 1):
        cible = debut + minute * 60
        while (maintenant := time.monotonic()) < cible:
            if maintenant >= prochaine_gga:
                prises["NEAR"].sendall(gga())
                prochaine_gga = maintenant + 5
            pretes = select.select(list(prises.values()), [], [], min(1, cible - maintenant))[0]
            for mp, s in prises.items():
                if s not in pretes and not s.pending():
                    continue
                bloc = s.recv(65536)
                if not bloc:
                    raise RuntimeError("fermeture imprévue " + mp)
                flux[mp].lire(bloc, time.monotonic(), heure_gps_ms())
                retour = flux[mp].retour
                if retour is not None:
                    journal(d, "incidents.jsonl", evenement="reprise TLS", **retour)
                    bilan["rotations"].append(retour)
                    if retour["delai_s"] <= REPRISE_MAX_S:
                        bilan["reprises"] += 1
                    flux[mp].retour = None
        maintenant = time.monotonic()
        rovers = {mp: f.relever(maintenant) for mp, f in flux.items()}
        verifier_reseau()
        etat = pile.relever()
        erreurs = alertes(rovers, etat["qc"])
        if minute <= 60 or minute > MINUTES - 60:
            heures.append(etat["services"]["caster"])
        if minute == MINUTES:
            bilan["derive_caster"], exces = derive_caster(heures)
            if exces:
                erreurs.append("dérive de la mémoire ou des descripteurs du caster")
        if not etat["sante"]:
            erreurs.append("santé du Hub")
        if maintenant - cible > RETARD_MAX_S:
            erreurs.append("retard du relevé")
        if etat["libre_octets"] < LIBRE_MIN:
            raise RuntimeError("espace libre insuffisant")
        journal(d, "minutes.jsonl", minute=minute, duree_s=maintenant - debut, rovers=rovers, **etat)
        if erreurs:
            journal(d, "incidents.jsonl", minute=minute, anomalies=erreurs)
            bilan["incidents"] += 1
        for mp, r in rovers.items():
            bilan["epoques"][mp] += r["epoques"]
            bilan["premiere_correction_s"][mp] = flux[mp].premiere_correction_s
            bilan["lacunes_gps"][mp] = flux[mp].lacunes
            bilan["pire_trou_s"] = max(bilan["pire_trou_s"], r["trou_s"])
            bilan["pire_p99_ms"] = max(bilan["pire_p99_ms"], r["p99_ms"] or 0)
        bilan.update(minutes=minute, duree_s=maintenant - debut)
        compter_absentes(bilan)
        publier(d, bilan)
        if minute in REPRISES:
            # Rotation du seul client END2. Les deux sources et les autres rovers restent en ligne.
            journal(d, "incidents.jsonl", minute=minute, evenement="renouvellement TLS prévu")
            flux["END2"].depuis_fermeture(minute, time.monotonic(), heure_gps_ms())
            prises["END2"].close()
            prises["END2"] = connecter(pile, "END2")


def interrompre(*_):
    raise KeyboardInterrupt


def prevision(d):
    # Même graine, même budget. Aucun chiffre du modèle ne sert au verdict.
    essais = [simuler(bases=100, rovers=1000, budget=50, dispersion=t) for t in (0, 10, 30)]
    (d / "modele.json").write_text(json.dumps(essais, indent=2) + "\n", encoding="utf-8")


def rapport(d, attendues=MINUTES):
    fichier = d / "minutes.jsonl"
    if fichier.exists():
        with fichier.open(encoding="utf-8") as flux:
            html = page((json.loads(l) for l in flux if l.strip()), attendues)
    else:
        html = page([], attendues)
    tmp = d / "rapport.tmp"
    tmp.write_text(html, encoding="utf-8")
    tmp.replace(d / "rapport.html")


def campagne(d, livraison=None):
    if sys.platform != "linux" or os.getuid() == 0:
        raise RuntimeError("Linux et utilisateur non privilégié requis")
    verifier_reseau()
    os.umask(0o077)
    d.mkdir(mode=0o700)
    bilan = dict(etat="preparation", duree_s=0, minutes=0, reprises=0, incidents=0,
                 criteres=criteres(), origine="livraison" if livraison else "construction locale")
    publier(d, bilan)
    signal.signal(signal.SIGTERM, interrompre)
    try:
        prevision(d)
        with tempfile.TemporaryDirectory(dir=d) as prive:
            pile = Pile(Path(prive), livraison)
            prises = {}
            try:
                pile.demarrer()
                bilan["sha256"] = empreintes(pile.programmes())
                publier(d, bilan)
                mesurer(d, pile, prises, bilan)
                if bilan["sha256"] != empreintes(pile.programmes()):
                    raise RuntimeError("programme modifié pendant la mesure")
            finally:
                for s in prises.values():
                    s.close()
                pile.fermer()
        conclure(bilan)
        if bilan["anomalies_continuite"]:
            journal(d, "incidents.jsonl", anomalies=bilan["anomalies_continuite"], minute=bilan["minutes"])
    except (Exception, KeyboardInterrupt) as exc:
        # Les exceptions des processus peuvent contenir des arguments confidentiels.
        cause = str(exc) if isinstance(exc, RuntimeError) else type(exc).__name__
        journal(d, "incidents.jsonl", minute=bilan["minutes"], arret=cause)
        bilan.update(etat="interrompu", cause=cause)
    publier(d, bilan)
    try:
        rapport(d)
        bilan["rapport"] = "rapport.html"
    except (ValueError, KeyError, TypeError, AttributeError, OverflowError, OSError) as exc:
        bilan["erreur_rapport"] = type(exc).__name__
    publier(d, bilan)
    print(json.dumps(bilan))
    return int(bilan["etat"] != "reussi" or "erreur_rapport" in bilan)


def a_blanc(livraison=None):
    # Une MSM7 synthétique avec une seule cellule, suivie d'une copie au CRC altéré.
    trame = bytes.fromhex("d3002443500700000000000040000000000000004000000040000000000000000000000000000015131d")
    f = Flux(0)
    f.lire(trame[:9], 0, 0)
    f.lire(trame[9:] + trame[:-1] + b"\0", 1, 120)
    r = f.relever(2)
    if (r["epoques"], r["crc"], r["p99_ms"]) != (1, 1, 120):
        raise RuntimeError("décodage RTCM")
    if (YAML.count("ip: " + IP) != 3 or "tls: true" not in YAML or "rover_auth_file:" not in YAML
            or verdict(DUREE - 1, MINUTES, len(REPRISES), 0, dict.fromkeys(ROVERS, 0)) == "reussi"):
        raise RuntimeError("plan d'endurance incohérent")
    print(json.dumps(dict(etat="a_blanc", adresse=IP, bases=list(BASES), rovers=ROVERS,
                          duree_s=DUREE, releves=MINUTES, reconnexions=len(REPRISES), rtcm=r,
                          criteres=criteres(), sha256=empreintes(programmes_livres(livraison)) if livraison else {})))
    return 0


def main(args=None):
    p = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    modes = p.add_mutually_exclusive_group()
    modes.add_argument("--a-blanc", action="store_true")
    modes.add_argument("--lancer-7-jours", type=Path, metavar="NOUVEAU_DOSSIER")
    p.add_argument("--livraison", type=Path, help="copie locale de bin et share de la candidate")
    a = p.parse_args(args)
    racine = a.livraison.resolve() if a.livraison else None
    if a.lancer_7_jours is not None:
        return campagne(a.lancer_7_jours.resolve(), racine)
    return a_blanc(racine)


if __name__ == "__main__":
    sys.exit(main())
