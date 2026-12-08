#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Preuve en boîte noire : événements en GELF sur UDP (tests/preuves/CRITERES.md § 4).

    python3 -I tests/preuves/gelf.py BINAIRE [LANCEUR…]

Le récepteur GELF est une prise UDP de l'essai sur 127.0.0.1.
"""
import importlib.util
import json
import os
import re
import select
import time

_spec = importlib.util.spec_from_file_location(
    "commun", os.path.join(os.path.dirname(os.path.abspath(__file__)), "commun.py"))
K = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(K)
verifie = K.verifie

PORT = K.PORT
NOM = "preuve-gelf"
COMPTE, MDP, MDP_FAUX = "compte-factice-zed", "mdp-factice-gelf-5Tn8Qw3", "mdp-factice-faux-1Xy4"
CLIENT = "127.0.0.7"   # adresse de départ des clients : ne doit jamais être écrite en clair
GGA = b"$GPGGA,120000.00,4851.0720,N,00221.1260,E,1,12,1.0,35.0,M,47.0,M,,*00\r\n"
INTERDITS = (CLIENT, COMPTE, MDP, MDP_FAUX, K.b64(COMPTE, MDP), "4851.07", "00221.12", "48.851", "2.352")
CONFIG = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
log: caster.log
log_level: INFO
source_read_timeout: 60
idle_max_delay: 60
ban_failures: 0
events_gelf: %s
events_key_file: cles
events_name: %s
"""
AUTH = "BASE1:%s:%s\nBASE2:base2:%s\n" % (COMPTE, MDP, K.MDP_BASE2)
ATTENDUS = {("source.up", "source_acceptee"): 1, ("rover.connect", "rover_abonne"): 2,
            ("acces.refus", "mot_de_passe_faux"): 1, ("rover.disconnect", "fin_lue"): 1,
            ("source.down", "fin_lue"): 1, ("rover.disconnect", "source_partie"): 1}
HEX64 = re.compile(r"^[0-9a-f]{64}$")


class Recepteur:
    def __init__(self, udp):
        self.udp, self.recus = udp, []   # (octets, heure de réception)

    def lire(self, delai):
        while select.select([self.udp], [], [], delai)[0]:
            self.recus.append((self.udp.recv(65535), time.time()))
            delai = 0

    def comptes(self):
        c = {}
        for o, _ in self.recus:
            try:
                g = json.loads(o)
                cle = (g.get("_type"), g.get("_reason_code"))
            except ValueError:
                continue
            c[cle] = c.get(cle, 0) + 1
        return c

    def attendre(self, delai=5.0):
        """Lit jusqu'à avoir tous les événements attendus, ou le délai."""
        fin = time.monotonic() + delai * K.LENT
        while time.monotonic() < fin:
            self.lire(0.1)
            c = self.comptes()
            if all(c.get(k, 0) >= n for k, n in ATTENDUS.items()):
                break
        self.lire(0.3)


def scenario(avec_rover2=True):
    """Joue le scénario du § 4 ; rend (octets de flux, octets envoyés par la source, reçus R1, reçus R2)."""
    source, d = K.source2(PORT, "BASE1", COMPTE, MDP, chunked=True, src=CLIENT)
    verifie("G4", K.tete(d) == "HTTP/1.1 200 OK", "source BASE1 : %r" % K.tete(d))
    r1, e1, deja1 = K.rover(PORT, "BASE1", ntrip=1, src=CLIENT)
    r2, e2, deja2 = K.rover(PORT, "BASE1", ntrip=2, src=CLIENT)
    verifie("G4", K.servi(e1) and K.servi(e2), "rovers : %r, %r" % (e1[:20], e2[:20]))
    r2.sendall(GGA)
    trames = K.jeu_de_trames(200, 41)
    flux = b"".join(trames)
    envoyes = 0
    for i in range(0, len(trames), 20):
        bloc = b"".join(trames[i:i + 20])
        bloc = b"%x\r\n" % len(bloc) + bloc + b"\r\n"
        source.sendall(bloc)
        envoyes += len(bloc)
        time.sleep(0.02)
    recu1 = K.recevoir_flux(r1, flux, deja1)
    recu2 = K.recevoir_flux(r2, flux, deja2)
    # Source au mot de passe faux, refusée.
    faux, d = K.source2(PORT, "BASE2", "base2", MDP_FAUX, src=CLIENT)
    verifie("G4", K.tete(d) == "HTTP/1.1 401 Unauthorized", "source au mot de passe faux : %r" % K.tete(d))
    faux.close()
    r2.close()
    time.sleep(0.5 * K.LENT)
    source.close()
    _, e = K.lire(r1, 3)
    verifie("G4", e == "EOF", "rover 1 pas coupé au départ de sa source (%s)" % e)
    r1.close()
    return flux, envoyes, recu1, recu2


def jouer(c, recepteur):
    flux, envoyes, recu1, recu2 = scenario()
    recepteur.attendre(5)
    messages = []
    for o, heure in recepteur.recus:
        # G1 : JSON valide, ASCII seul, sans compression, 8 192 octets au plus.
        ascii_seul = all(0x20 <= b <= 0x7E for b in o)
        try:
            g = json.loads(o)
        except ValueError:
            g = None
        verifie("G1", g is not None and isinstance(g, dict) and ascii_seul and len(o) <= 8192 and o[:1] == b"{",
                "datagramme de %d octets : JSON %s, ASCII %s" % (len(o), "valide" if g is not None else "illisible", ascii_seul))
        if not isinstance(g, dict):
            continue
        messages.append(g)
        ici = "%s %s" % (g.get("_type"), g.get("_reason_code"))
        # G2 : champs GELF 1.1.
        verifie("G2", g.get("version") == "1.1", "%s : version %r" % (ici, g.get("version")))
        verifie("G2", g.get("host") == NOM, "%s : host %r" % (ici, g.get("host")))
        verifie("G2", g.get("short_message") == ici, "%s : short_message %r" % (ici, g.get("short_message")))
        t = g.get("timestamp")
        verifie("G2", isinstance(t, (int, float)) and abs(t - heure) <= 5 * K.LENT, "%s : timestamp %r, reçu à %.3f" % (ici, t, heure))
        # G3 : niveau.
        attendu = 5 if g.get("_type") == "acces.refus" else 4 if g.get("_type") == "alerte" else 6
        verifie("G3", g.get("level") == attendu, "%s : level %r (%d attendu)" % (ici, g.get("level"), attendu))
        # G7 : rien en clair.
        texte = o.decode("ascii", "replace")
        for mot in INTERDITS:
            verifie("G7", mot not in texte, "%s : « %s » en clair dans le datagramme" % (ici, mot))
        for champ in ("_adresse", "_compte"):
            if champ in g:
                verifie("G7", isinstance(g[champ], str) and HEX64.match(g[champ]) is not None,
                        "%s : %s = %r (64 chiffres hexadécimaux attendus)" % (ici, champ, g[champ]))
        if g.get("_type") in ("source.up", "rover.connect", "rover.disconnect", "source.down", "acces.refus"):
            verifie("G7", "_adresse" in g, "%s : champ _adresse absent" % ici)
        if g.get("_type") == "source.up":
            verifie("G7", "_compte" in g, "%s : champ _compte absent (source NTRIP 2 au compte nommé)" % ici)
        # G8 : même instance.
        verifie("G8", g.get("_caster") == NOM and re.match(r"^[0-9a-f]{16}$", str(g.get("_instance"))) is not None
                and g.get("_instance") == messages[0].get("_instance"), "%s : _caster %r, _instance %r" % (ici, g.get("_caster"), g.get("_instance")))
    verifie("G1", len(messages) >= 1, "aucun datagramme GELF reçu")

    # G4 : événements attendus, le bon nombre de fois.
    comptes = recepteur.comptes()
    for cle, n in ATTENDUS.items():
        verifie("G4", comptes.get(cle, 0) == n, "%s %s : reçu %d fois (%d attendu)" % (cle[0], cle[1], comptes.get(cle, 0), n))
    # G5 : aucune perte.
    seqs = [g.get("_seq") for g in messages]
    verifie("G5", all(isinstance(x, int) for x in seqs) and sorted(seqs) == list(range(min(seqs), min(seqs) + len(seqs))) if seqs else False,
            "_seq reçus : %r (suite sans trou ni double attendue)" % sorted(seqs, key=str)[:40])
    # G6 : volumes.
    K.identique("G6", recu1, flux, "flux du rover 1")
    K.identique("G6", recu2, flux, "flux du rover 2")
    for raison, recu in (("source_partie", recu1), ("fin_lue", recu2)):
        vus = [g.get("_octets_envoyes") for g in messages if (g.get("_type"), g.get("_reason_code")) == ("rover.disconnect", raison)]
        verifie("G6", vus == [len(recu)], "rover.disconnect %s : _octets_envoyes %r (%d comptés par le rover)" % (raison, vus, len(recu)))
    vus = [g.get("_octets_recus") for g in messages if g.get("_type") == "source.down"]
    verifie("G6", vus == [envoyes], "source.down : _octets_recus %r (%d envoyés par la source)" % (vus, envoyes))


def principal():
    binaire, lanceur = K.arguments()
    udp = K.port_libre_udp()
    fichiers = {"caster.yaml": CONFIG % (PORT, "127.0.0.1:%d" % udp.getsockname()[1], NOM),
                "sourcetable.dat": K.SOURCETABLE, "source.auth": AUTH}
    secrets = [MDP, MDP_FAUX, K.b64(COMPTE, MDP), K.b64("base2", MDP_FAUX)]
    try:
        with K.Caster("gelf", binaire, lanceur, fichiers, PORT, secrets=secrets) as c:
            if c.proc.poll() is None:
                K.proteger("G4", jouer, c, Recepteur(udp))
    finally:
        udp.close()

    # G9 : personne n'écoute le port GELF ; le service continue.
    vide = K.port_libre_udp()
    port_vide = vide.getsockname()[1]
    vide.close()
    fichiers["caster.yaml"] = CONFIG % (PORT, "127.0.0.1:%d" % port_vide, NOM)
    with K.Caster("gelf-sans-recepteur", binaire, lanceur, fichiers, PORT, secrets=secrets, critere_arret="G9") as c:
        if c.proc.poll() is None:
            source, d = K.source2(PORT, "BASE1", COMPTE, MDP)
            r, entete, deja = K.rover(PORT, "BASE1")
            verifie("G9", K.tete(d) == "HTTP/1.1 200 OK" and K.servi(entete), "sans récepteur GELF : source et rover admis")
            flux = K.envoyer_trames(source, K.jeu_de_trames(200, 42))
            K.identique("G9", K.recevoir_flux(r, flux, deja), flux, "sans récepteur GELF : flux du rover")
            source.close()
            r.close()

    # G10 : nom d'hôte refusé.
    fichiers["caster.yaml"] = CONFIG % (PORT, "localhost:12201", NOM)
    K.refus_de_demarrer("G10", "gelf-nom", binaire, lanceur, fichiers, PORT, "events_gelf avec un nom d'hôte")
    K.bilan("gelf")


if __name__ == "__main__":
    principal()
