#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Régressions sur le caster préparé. Uniquement des sources locales synthétiques."""

from collections import Counter
import json
import os
import re
import resource
import signal
import socket
import subprocess
import sys
import time
from pathlib import Path

racine = Path(sys.argv[1]).resolve()
sys.path.insert(0, str(racine / "tests"))
import service as s

cas = {}


def source(i):
    sock = s.cnx(s.PORT + 3)
    mdp = ("un", "deux")[i - 1] if i < 3 else "joker"
    sock.sendall(f"SOURCE mdp-essai-{mdp} /BASE{i}\r\n\r\n".encode())
    assert s.lire(sock, jusqua=b"\r\n\r\n")[0].startswith(b"ICY 200 OK")
    return sock


def client_et_debut(mp="NEAR", lat=48.85):
    sock = s.cnx(s.PORT + 3)
    gga = s.gga_vbs(lat, 2.35).decode().strip()
    sock.sendall((f"GET /{mp} HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n"
                  f"Ntrip-GGA: {gga}\r\n\r\n").encode())
    reponse, fin = s.lire(sock, jusqua=b"\r\n\r\n")
    assert fin == "OK" and s.tete(reponse) == "HTTP/1.1 200 OK"
    return sock, reponse.partition(b"\r\n\r\n")[2]


def client(mp="NEAR", lat=48.85):
    return client_et_debut(mp, lat)[0]


def exact(r, attendu, nom, delai=1):
    d, _ = s.lire(r, delai, n=len(attendu))
    s.verifie(d == attendu, f"{nom} ({len(d)}/{len(attendu)} octets)")


def filtre(travail, proc):
    with source(1) as a, client("NEAR4") as r:
        m = s.msm_essai
        debut = m(1077, True)
        garde = m(1074, True)
        for nom, fin, attendu in [
            ("sans fin", b"", b""),
            ("station différente", m(1094, False, station=8), b""),
            ("BeiDou décalé", m(1127, False, epoch=109457), m(1124, False, epoch=109457)),
            ("GLONASS décalé", m(1087, False), m(1084, False)),
            ("fin illisible", s.trame(1077, 6), b""),
            ("hors trame", b"xyz", b""),
            ("fin classique", s.trame(1012, 20), s.trame(1012, 20)),
            ("fin perdue", m(1077, False, epoch=124456), m(1074, False, epoch=124456)),
            ("CRC faux", debut[:-1] + bytes([debut[-1] ^ 1]), b""),
            ("fin réellement filtrée", m(1094, False), None),
        ]:
            a.sendall(debut + fin)
            exact(r, garde + attendu if attendu is not None else m(1074, False), nom, 0.65)
        # Davantage de données que la limite du tampon, avec un lecteur actif.
        for i in range(5):
            try:
                a.sendall(debut * 96)
                exact(r, garde * 96, f"rafale DF393, lot {i}", 1)
            except OSError:
                s.verifie(False, "coupure de la source pendant la rafale")
                break


cas["filtre"] = (s.config_filtre(s.FILTRE_NEAR4.replace("1005,1006", "1012,1005,1006")),
                 s.SOURCETABLE_FILTRE, s.PORT + 3, filtre)


def transparent(travail, proc):
    with source(1) as a, client("NEAR4") as r:
        fragment = s.msm_essai(1077, True)
        a.sendall(fragment)
        exact(r, fragment, "tous les MSM passent sans attendre une fin", 0.14)


types = ",".join(str(10 * k + m) for k in range(107, 114) for m in range(1, 8))
cas["transparent"] = (s.config_filtre(f"rtcm_filter:\n  - apply: NEAR4\n    pass: {types}\n"),
                      s.SOURCETABLE_FILTRE, s.PORT + 3, transparent)


def gps(retard=0):
    return int((time.time() - 315964800 + 18 - retard) * 1000) % 604800000


def stations(recu):
    """Stations des trames MSM de ces octets : 7 pour BASE1, 8 pour BASE2."""
    vues = []
    while len(recu) >= 6 and recu[0] == 0xD3:
        n = int.from_bytes(recu[1:3], "big") & 0x3FF
        if 1071 <= recu[3] << 4 | recu[4] >> 4 <= 1137:
            vues.append((recu[4] & 15) << 8 | recu[5])
        recu = recu[n + 6:]
    return vues


def bases(r, delai=0.3):
    """Stations des trames MSM reçues depuis la dernière lecture."""
    return stations(s.lire(r, delai)[0])


def trajet(travail):
    """Bases données à l'unique rover NEAR de l'essai, dans l'ordre."""
    return re.findall(r"Switching virtual source from \S+ to (\S+)", s.journal(travail))


def reprise_ppp(travail, proc):
    """Une seule GGA à la connexion, une seule base, exclue puis réadmise à chaud."""
    config = (Path(travail) / "caster.yaml").read_text()

    def regler(liste):
        s.ecrire(travail, "caster.yaml", config + liste)
        s.verifie(s.recharger(travail, proc, "Reloading configuration"), "rechargement de la liste PPP-RTK")

    def rover():
        auth = "Authorization: Basic %s\r\n" % s.b64("surveillant", s.MDP_API)
        page, _ = s.api_get("adm/api/v1/virtual", auth, port=s.PORT + 3)
        # L'API virtual ajoute Cache-Control, contrairement à l'API RTCM.
        s.verifie(s.tete(page) == "HTTP/1.1 200 OK" and s.corps_conforme(page)
                  and "\r\nContent-Type: application/json\r\n" in s.entetes(page), "état JSON de NEAR")
        return json.loads(page.partition(b"\r\n\r\n")[2])["rovers"][0]

    with source(1) as a, client() as r, client("BASE1") as direct:
        avant = s.msm_essai(1077, False, epoch=gps(2))
        a.sendall(avant)
        exact(r, avant, "NEAR servi avant exclusion")
        exact(direct, avant, "accès direct avant exclusion")
        identifiant = rover()["id"]

        regler("ppp_rtk_mountpoints: [ BASE1 ]\n")
        pendant = s.msm_essai(1077, False, epoch=gps(1))
        a.sendall(pendant)
        exact(direct, pendant, "BASE1 reste servie par son nom")
        s.verifie(s.lire(r, 0.2) == (b"", "DÉLAI"), "NEAR silencieux, connexion ouverte")
        e = rover()
        s.verifie(e["id"] == identifiant and e["served_by"] == "none" and e["base"] is None
                  and e["last_reason"] == "base_ecartee" and e["switches"] == 0,
                  f"NEAR attend sans compter de bascule ({e})")

        regler("")
        apres = s.msm_essai(1077, False, epoch=gps())
        a.sendall(apres)
        exact(r, apres, "reprise de NEAR sans nouvelle GGA")
        e = rover()
        s.verifie(e["id"] == identifiant and e["base"] == "BASE1" and e["switches"] == 1,
                  f"une seule bascule à la reprise sur la même connexion ({e})")


cas["reprise_ppp"] = (s.config_filtre("admin_user: chef\nvirtual_api: true\n"),
                      s.SOURCETABLE, s.PORT + 3, reprise_ppp)


def preference(travail, proc):
    # Deux flux figés, une seule GGA, puis retour d'une source avant l'autre.
    with source(1) as a, source(2) as b, client() as r, client("BASE1") as direct:
        a.sendall(s.msm_essai(1077, False, epoch=gps(1)))  # deux époques : cadence connue
        fige = s.msm_essai(1077, False, epoch=gps())
        meta = s.trame(1033, 25)
        a.sendall(fige)
        b.sendall(fige)
        for i in range(8):
            time.sleep(4.6)
            a.sendall(meta)
            b.sendall(fige)
        with client() as nouveau:
            a.sendall(meta)
            s.verifie(meta in s.lire(nouveau, 1, jusqua=meta)[0], "sans alternative, dernier recours")
            for i in range(4):
                time.sleep(1)
                loin = s.msm_essai(1077, False, station=8, epoch=gps())
                b.sendall(loin)
                a.sendall(meta)
            for sock in (r, nouveau):
                s.verifie(loin in s.lire(sock, 1, jusqua=loin)[0], "reprise avec une seule GGA")
            s.verifie(meta in s.lire(direct, 1, jusqua=meta)[0], "accès direct conservé")
            a.sendall(s.msm_essai(1077, False, epoch=gps()))
            time.sleep(0.2)
            with client() as controle:
                b.sendall(loin)
                exact(controle, loin, "une seule époque ne rétablit pas la préférence")
            for i in range(3):
                time.sleep(1)
                a.sendall(s.msm_essai(1077, False, epoch=gps()))
            with client() as controle:
                a.sendall(meta)
                exact(controle, meta, "retour stable")


def cadencer(a, b, age, duree):
    """Une époque par seconde de chaque base, la première avec un âge donné."""
    for _ in range(duree):
        proche = s.msm_essai(1077, False, epoch=gps(age))
        loin = s.msm_essai(1077, False, station=8, epoch=gps())
        a.sendall(proche)
        b.sendall(loin)
        time.sleep(1)
    return proche, loin


def pause(a, b, duree, age=0):
    """BASE1 n'envoie plus que des messages auxiliaires, BASE2 émet à l'heure ou avec un âge donné."""
    for i in range(duree):
        a.sendall(s.trame(1033, 22, i))
        b.sendall(s.msm_essai(1077, False, station=8, epoch=gps(age)))
        time.sleep(1)


def emettre(duree, *flux):
    """Chaque seconde, une trame par flux (prise, station, âge). Âge None : message auxiliaire."""
    for i in range(duree):
        for prise, station, age in flux:
            prise.sendall(s.trame(1033, 22, i) if age is None else
                          s.msm_essai(1077, False, station=station, epoch=gps(age)))
        time.sleep(1)


def reste(r, proche, nom):
    """Le rover a reçu la dernière trame de BASE1 et aucune de BASE2 (station 8)."""
    recu, _ = s.lire(r, 1, jusqua=proche)
    s.verifie(proche in recu, f"{nom} : BASE1 servie")
    s.verifie(set(stations(recu)) == {7}, f"{nom} : BASE2 jamais servie")


def retard_court(travail, proc):
    # 12 s de retard, seule autre base à 390 km.
    with source(1) as a, source(2) as b, client() as r:
        reste(r, cadencer(a, b, 12, 14)[0], "12 s de retard contre 390 km")


def retard_long(travail, proc):
    # 45 s de retard, seule autre base à 390 km. Puis BASE1 se fige vraiment.
    with source(1) as a, source(2) as b, client() as r:
        proche, _ = cadencer(a, b, 45, 14)
        reste(r, proche, "45 s de retard contre 390 km")
        for _ in range(38):
            loin = s.msm_essai(1077, False, station=8, epoch=gps())
            a.sendall(proche)
            b.sendall(loin)
            time.sleep(1)
        s.verifie(loin in s.lire(r, 1, jusqua=loin)[0], "retard puis flux figé, reprise à 390 km")


def retard_modere(travail, proc):
    # Sous le seuil de 30 s, même une base fraîche à 40 km ne remplace pas BASE1.
    with source(1) as a, source(2) as b, client() as r:
        reste(r, cadencer(a, b, 25, 14)[0], "25 s de retard contre 40 km")


def retard_voisin(travail, proc):
    # BASE2 à 40 km du rover : départ après un long retard, retour à 20 s au plus.
    with source(1) as a, source(2) as b, client() as r:
        _, loin = cadencer(a, b, 45, 14)
        s.verifie(loin in s.lire(r, 1, jusqua=loin)[0], "45 s de retard, base fraîche à 40 km")
        with client("BASE1") as direct:
            proche, _ = cadencer(a, b, 45, 1)
            exact(direct, proche, "base retardée disponible en direct")
        cadencer(a, b, 25, 5)
        with client() as controle:
            _, loin = cadencer(a, b, 25, 1)
            exact(controle, loin, "25 s ne lèvent pas le constat")
        cadencer(a, b, 15, 5)
        with client() as controle:
            proche, _ = cadencer(a, b, 15, 1)
            exact(controle, proche, "retour à 15 s")
        s.verifie(bases(r)[-1:] == [7], "retour à 15 s du premier rover, une seule GGA")


def retour_une_gga(travail, proc):
    # Une seule GGA, à la connexion. BASE1 s'arrête 40 s, seule autre base à 390 km :
    # le rover revient dès qu'elle rediffuse, et n'en bouge plus.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 4)
        s.verifie(set(bases(r)) == {7}, "une seule GGA : départ sur la base proche")
        pause(a, b, 40)
        s.verifie(bases(r)[-1:] == [8], "une seule GGA : base lointaine pendant la pause")
        cadencer(a, b, 0, 6)
        bases(r)
        cadencer(a, b, 0, 12)
        s.verifie(set(bases(r)) == {7}, "une seule GGA : retour sur la base proche")
        s.verifie(trajet(travail) == ["BASE1", "BASE2", "BASE1"], "une seule GGA : un seul aller et retour")


def retour_reconnexion(travail, proc):
    # Même pause, mais la source de BASE1 se reconnecte avant de rediffuser.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 4)
        pause(a, b, 40)
        s.verifie(bases(r)[-1:] == [8], "reconnexion : base lointaine pendant la pause")
        a.close()
        time.sleep(1)
        with source(1) as a2:
            cadencer(a2, b, 0, 6)
            bases(r)
            cadencer(a2, b, 0, 6)
            s.verifie(set(bases(r)) == {7}, "reconnexion : retour sur la base proche")


def retour_reconnexion_lente(travail, proc):
    # Même reconnexion, avec une observation toutes les 37 s : la deuxième époque suffit.
    # BASE4, plus lointaine encore, arrive pendant l'absence de BASE1.
    with source(1) as a, source(2) as b, client() as r:
        a.sendall(s.msm_essai(1077, False, epoch=gps()))
        pause(a, b, 94)
        s.verifie(bases(r)[-1:] == [8], "reconnexion lente : base lointaine pendant la pause")
        a.close()
        time.sleep(1)
        with source(4) as d:
            seule(d, 10, 0, 3)
        with source(1) as a2:
            a2.sendall(s.msm_essai(1077, False, epoch=gps()))
            pause(a2, b, 37)
            s.verifie(bases(r)[-1:] == [8], "reconnexion lente : une seule époque ne suffit pas")
            a2.sendall(s.msm_essai(1077, False, epoch=gps()))
            pause(a2, b, 1)
            s.verifie(trajet(travail) == ["BASE1", "BASE2", "BASE1"], "reconnexion lente : retour sur la base proche")


def intermittente(travail, proc):
    # BASE1 se fige, revient, puis se fige encore : un sursaut de 5 s ne reprend plus le rover,
    # une minute d'observations le reprend.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 5)
        for attendu in (["BASE1", "BASE2"], ["BASE1", "BASE2", "BASE1", "BASE2"]):
            pause(a, b, 38)
            s.verifie(trajet(travail) == attendu, f"intermittente : pause, {len(attendu)} choix")
            cadencer(a, b, 0, 5)
        s.verifie(trajet(travail) == attendu, "intermittente : sursaut après une rechute ignoré")
        pause(a, b, 38)
        s.verifie(set(bases(r)[-38:]) == {8}, "intermittente : observations reçues sans trou")
        cadencer(a, b, 0, 50)
        s.verifie(trajet(travail) == attendu, "intermittente : 50 s ne suffisent pas")
        cadencer(a, b, 0, 14)
        s.verifie(trajet(travail) == [*attendu, "BASE1"], "intermittente : base rétablie de nouveau suivie")


def rechute_loin(travail, proc):
    # Même base intermittente, seule autre base à 390 km : la minute ne vaut pas une base si
    # lointaine, le rover revient dès la troisième époque.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 5)
        pause(a, b, 38)
        cadencer(a, b, 0, 5)
        pause(a, b, 38)
        s.verifie(bases(r)[-1:] == [8], "rechute, autre base à 390 km : départ pendant la pause")
        cadencer(a, b, 0, 5)
        s.verifie(bases(r)[-1:] == [7], "rechute, autre base à 390 km : base proche servie aussitôt")
        s.verifie(trajet(travail) == ["BASE1", "BASE2"] * 2 + ["BASE1"], "rechute, autre base à 390 km : retour")
        # Cette reprise s'interrompt aussi : la minute vaut alors même face à une base lointaine. Sans
        # cela, deux bases proches en panne tour à tour se renvoient les rovers sans fin.
        pause(a, b, 38)
        cadencer(a, b, 0, 6)
        s.verifie(trajet(travail) == ["BASE1", "BASE2"] * 3, "reprise interrompue : sursaut suivant ignoré")
        s.verifie(bases(r)[-6:] == [8] * 6, "reprise interrompue : base lointaine servie sans trou")


def rechute_voisine_tardive(travail, proc):
    # Même base intermittente. BASE2 à 40 km émet sans arrêt, avec 45 s de retard : après une
    # reprise interrompue, elle garde le rover jusqu'à la minute.
    with source(1) as a, source(2) as b, client() as r:
        emettre(5, (a, 7, 0), (b, 8, 45))
        for _ in range(2):
            emettre(38, (a, 7, None), (b, 8, 45))
            emettre(5, (a, 7, 0), (b, 8, 45))
        s.verifie(trajet(travail) == ["BASE1", "BASE2"] * 2 + ["BASE1"], "voisine en retard : retour")
        emettre(38, (a, 7, None), (b, 8, 45))
        emettre(50, (a, 7, 0), (b, 8, 45))
        s.verifie(trajet(travail) == ["BASE1", "BASE2"] * 3, "voisine en retard : gardée, 50 s")
        emettre(14, (a, 7, 0), (b, 8, 45))
        s.verifie(bases(r)[-1:] == [7], "voisine en retard : base rétablie servie après la minute")


def rechute_reconnectee(travail, proc):
    # Une source qui se reconnecte à chaque blocage n'efface pas la rechute.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 5)
        pause(a, b, 38)
        s.verifie(trajet(travail) == ["BASE1", "BASE2"], "source relancée : départ pendant la pause")
        a.close()
        with source(1) as a2:
            cadencer(a2, b, 0, 5)
            s.verifie(trajet(travail)[2:] == ["BASE1"], "source relancée une fois : retour aussitôt")
            pause(a2, b, 38)
        attendu = ["BASE1", "BASE2"] * 2
        with source(1) as a3:
            cadencer(a3, b, 0, 50)
            s.verifie(trajet(travail) == attendu, "source relancée après une rechute : 50 s ne suffisent pas")
            s.verifie(set(bases(r)[-50:]) == {8}, "source relancée après une rechute : rover servi sans trou")
            cadencer(a3, b, 0, 14)
            s.verifie(trajet(travail) == [*attendu, "BASE1"], "source relancée : base rétablie de nouveau suivie")


def figee_relancee(travail, proc):
    # BASE1, figée, se reconnecte sans cesse et n'envoie toujours aucune observation : aucun rover ne lui est
    # confié tant que BASE2 émet. Deux époques la rétablissent. Seule, elle sert comme avant.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 5)
        pause(a, b, 38)
        s.verifie(bases(r)[-1:] == [8], "figée puis relancée : départ pendant la pause")
        for tour in range(3):
            a.close()
            time.sleep(0.5)
            a = source(1)
            with client() as nouveau:
                pause(a, b, 3)
                s.verifie(set(bases(nouveau)) == {8}, f"figée puis relancée, tour {tour + 1} : nouveau rover sur la voisine")
        bases(r)
        cadencer(a, b, 0, 4)
        s.verifie(bases(r)[-1:] == [7], "figée puis relancée : reprise dès que les observations avancent")
        pause(a, b, 38)
        a.close()
        b.close()
        time.sleep(0.5)
        with source(1) as seule_ici, client() as nouveau:
            meta = s.trame(1033, 25)
            seule_ici.sendall(meta)
            exact(nouveau, meta, "figée puis relancée, seule : servie faute de mieux")


def rouler(r, duree, *flux):
    """emettre(), et une position du rover par seconde, comme un vrai récepteur."""
    for i in range(duree):
        r.sendall(s.gga_vbs(48.85, 2.35))
        emettre(1, *flux)


def coupures_repetees(travail, proc):
    # BASE1, coupée net une première fois, retrouve ses rovers aussitôt. Coupée de nouveau dans les dix
    # minutes, elle les retrouve après une minute d'observations.
    with source(2) as b, client() as r:
        a = source(1)
        rouler(r, 12, (a, 7, 0), (b, 8, 0))
        s.verifie(bases(r)[-1:] == [7], "coupures : départ sur la base proche")
        a.close()
        rouler(r, 3, (b, 8, 0))
        s.verifie(bases(r)[-1:] == [8], "première coupure : voisine servie")
        a = source(1)
        rouler(r, 14, (a, 7, 0), (b, 8, 0))
        s.verifie(bases(r)[-1:] == [7], "une seule coupure : retour sans attendre la minute")
        attendu = trajet(travail)
        for tour in "deuxième", "troisième":
            a.close()
            rouler(r, 3, (b, 8, 0))
            bases(r)
            a = source(1)
            rouler(r, 25, (a, 7, 0), (b, 8, 0))
            s.verifie(set(bases(r)) == {8}, f"{tour} coupure : voisine gardée, sans trou")
        s.verifie(len(trajet(travail)) == len(attendu) + 1, "coupures : le rover ne suit plus la base à chaque tour")
        rouler(r, 25, (a, 7, 0), (b, 8, 0))
        s.verifie(set(bases(r)) == {8}, "coupures : 50 s ne suffisent pas")
        rouler(r, 25, (a, 7, 0), (b, 8, 0))
        s.verifie(bases(r)[-1:] == [7], "coupures : base rétablie de nouveau suivie")
        a.close()


def coupures_seule(travail, proc):
    # Sans autre base, une base coupée sans cesse sert dès son retour.
    with client() as r:
        for tour in range(4):
            with source(1) as a:
                rouler(r, 5, (a, 7, 0))
                s.verifie(len(bases(r)) >= 3, f"base seule, retour {tour} : rover servi aussitôt")
            rouler(r, 2)


def coupures_loin(travail, proc):
    # Seule autre base à 345 km : BASE1, coupée net plusieurs fois mais à l'heure entre deux, reprend ses
    # rovers à chaque retour. Une coupure se voit aussitôt et ne les laisse pas sans observations.
    with source(2) as b, client() as r:
        for tour in range(5):
            with source(1) as a:
                rouler(r, 15, (a, 7, 0), (b, 8, 0))  # la position du rover est relue toutes les dix secondes
                s.verifie(bases(r)[-3:] == [7] * 3, f"coupures, autre base à 345 km, retour {tour} : base proche servie")
            rouler(r, 3, (b, 8, 0))
            s.verifie(bases(r)[-1:] == [8], f"coupures, autre base à 345 km, coupure {tour + 1} : base lointaine servie")


def rechute_servie(travail, proc):
    # BASE1, seule et intermittente, sert son rover : une voisine à 40 km qui arrive pendant la
    # minute ne le lui prend pas.
    with source(1) as a, client() as r:
        for age, duree in (0, 5), (None, 38), (0, 6), (None, 38), (0, 10):
            emettre(duree, (a, 7, age))
        with source(2) as b:
            emettre(6, (a, 7, 0), (b, 8, 0))
            s.verifie(bases(r)[-1:] == [7], "rechute de la base qui sert : rover servi")
            s.verifie(trajet(travail) == ["BASE1"], "rechute de la base qui sert : rover gardé")


def rechute_remplacante(travail, proc):
    # BASE1 s'arrête pour de bon pendant la deuxième pause de BASE2 : le rover n'attend pas la
    # minute de BASE2 pour recevoir ses observations, ni après une troisième pause.
    with source(1) as a, source(2) as b, client() as r:
        emettre(5, (a, 7, 0), (b, 8, 0))
        emettre(38, (a, 7, 0), (b, 8, None))
        emettre(6, (a, 7, 0), (b, 8, 0))
        emettre(38, (a, 7, None), (b, 8, None))
        for tour in "deuxième", "troisième":
            bases(r)
            emettre(5, (a, 7, None), (b, 8, 0))
            s.verifie(bases(r)[-1:] == [8], f"base proche morte, voisine revenue après une {tour} pause")
            if tour == "deuxième":
                emettre(12, (a, 7, None), (b, 8, 0))
                emettre(38, (a, 7, None), (b, 8, None))


def remplacante_tardive(travail, proc):
    # BASE1 morte, BASE2 à 40 km prend 45 s de retard : elle vaut mieux que la base morte,
    # et mieux que BASE3 à l'heure, à 205 km.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 5)
        pause(a, b, 38)
        emettre(34, (a, 7, None), (b, 8, 45))
        s.verifie("NEAR BASE2: delayed" in s.journal(travail), "voisine constatée en retard")
        with source(3) as c:
            emettre(6, (a, 7, None), (b, 8, 45), (c, 9, 0))
            s.verifie(bases(r)[-1:] == [8], "base proche morte, voisine en retard : rover servi")
            s.verifie(trajet(travail) == ["BASE1", "BASE2"], "base proche morte, voisine en retard gardée")


def retard_puis_mort(travail, proc):
    # BASE1 en retard se fige ensuite : sa voisine, toujours à 15 s, est rejointe comme pour
    # une base figée. L'heure stricte ne sert qu'à quitter une base qui émet encore.
    with source(1) as a, source(2) as b, client() as r:
        emettre(16, (a, 7, 45), (b, 8, 15))
        s.verifie(trajet(travail) == ["BASE1"], "retard, voisine à 15 s : base proche gardée")
        emettre(38, (a, 7, None), (b, 8, 15))
        s.verifie(bases(r)[-1:] == [8], "retard puis arrêt : voisine à 15 s rejointe")


def position_brute(travail, proc):
    """Un flux devenu brut ne doit plus annoncer la dernière position RTCM."""
    config = (Path(travail) / "caster.yaml").read_text()

    def position():
        auth = "Authorization: Basic %s\r\n" % s.b64("base2", "mdp-essai-deux")
        page, _ = s.api_get("adm/api/v1/rtcm", auth, port=s.PORT + 3)
        return s.json_api(page, "état de BASE1")["BASE1"].get("pos")

    def nouveau(envoi, attendu, nom):
        # La position répétée à l'abonnement peut arriver avec les en-têtes HTTP.
        r, debut = client_et_debut()
        with r:
            a.sendall(envoi)
            suite, _ = s.lire(r, 1, jusqua=envoi)
            recu = debut + suite
            s.verifie(recu == attendu, f"{nom} ({len(recu)}/{len(attendu)} octets)")

    with source(1) as a, client("BASE1") as direct:
        ancienne = s.trame(1005, 19)
        retenus = b"\xd3\x00\x13"
        a.sendall(ancienne + retenus)
        exact(direct, ancienne, "1005 avant le passage en brut")
        avant = position()
        s.verifie(avant and avant.get("date"), "position 1005 datée dans /rtcm")

        s.ecrire(travail, "caster.yaml", config + "raw_mountpoints: [ BASE1 ]\n")
        s.verifie(s.recharger(travail, proc, "raw stream for BASE1"), "passage en brut")
        exact(direct, retenus, "octets retenus livrés à l'abonné existant, source silencieuse")
        s.verifie(position() is None, "aucune position dans /rtcm en brut")
        bloc = b"\xaa\xbb\xcc"
        nouveau(bloc, bloc, "NEAR ne reçoit que les trois octets bruts")

        s.ecrire(travail, "caster.yaml", config)
        s.verifie(s.recharger(travail, proc, "BASE1 removed from raw_mountpoints"), "retour en RTCM")
        s.verifie(position() is None, "aucune ancienne position au retour en RTCM")
        fraiche = s.trame(1006, 21, 1)
        nouveau(fraiche, fraiche, "NEAR reçoit la nouvelle 1006 sans préfixe")
        apres = position()
        s.verifie(avant and apres and apres.get("date") and apres["x"] != avant["x"],
                  "nouvelle position dans /rtcm")
        suite = s.trame(1033, 25)
        nouveau(suite, fraiche + suite, "seule la nouvelle 1006 est répétée à l'abonnement")


cas["position_brute"] = (s.config_filtre("admin_user: BASE2\nadmin_header_auth: true\n"),
                         s.SOURCETABLE, s.PORT + 3, position_brute)


def passage_en_brut(travail, proc):
    # BASE1 figée devient un flux brut au rechargement : plus aucun constat possible, le mauvais
    # état est levé et les rovers reviennent.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 5)
        pause(a, b, 38)
        s.verifie(trajet(travail) == ["BASE1", "BASE2"], "avant le flux brut : base figée quittée")
        with open(Path(travail) / "caster.yaml", "a") as f:
            f.write("raw_mountpoints: [ BASE1 ]\n")
        proc.send_signal(signal.SIGHUP)
        cadencer(a, b, 0, 5)
        s.verifie(trajet(travail) == ["BASE1", "BASE2", "BASE1"], "base figée passée en flux brut : rover revenu")
        s.verifie(bases(r)[-1:] == [7], "base passée en flux brut : rover servi")


def route(travail, avant, apres, arret=False):
    """BASE1 figée (`arret`) ou en retard de 45 s, rover immobile, puis sur la route de BASE3 avec
    une position par seconde. Deux bases lointaines à 15 s de cadence reviennent tour à tour."""
    with source(1) as a, source(2) as b, source(3) as c, source(4) as d, source(5) as e, client() as r:
        for i in range(70):
            a.sendall(s.trame(1033, 22, i) if arret and i > 3 else
                      s.msm_essai(1077, False, epoch=gps(0 if arret else 45)))
            b.sendall(s.msm_essai(1077, False, station=8, epoch=gps()))
            c.sendall(s.msm_essai(1077, False, station=9, epoch=gps()))
            if i % 15 in (0, 7):
                (e if i % 15 else d).sendall(s.msm_essai(1077, False, station=10, epoch=gps()))
            if i == 45:
                s.verifie(trajet(travail) == avant, f"avant la route : {avant[-1]}")
            if i >= 45:
                r.sendall(s.gga_vbs(47.001 + (i - 45) * 0.0003, 2.35))
            time.sleep(1)
        s.verifie(trajet(travail) == apres, "en route : base la plus proche rejointe")


def en_route(travail, proc):
    # Le rover écarté d'une base figée garde droit au calcul à chaque position, toutes les 10 s.
    route(travail, ["BASE1", "BASE2"], ["BASE1", "BASE2", "BASE3"], arret=True)


def en_route_retard(travail, proc):
    # Même droit pour le rover encore servi par une base en retard, faute de voisine.
    route(travail, ["BASE1"], ["BASE1", "BASE3"])


def arrivee(travail, proc):
    # Rover venu près de BASE1 alors figée, sans autre position ensuite : il la rejoint
    # quand elle rediffuse.
    with source(1) as a, source(2) as b, client(lat=49.21) as r:
        cadencer(a, b, 0, 4)
        pause(a, b, 38)
        r.sendall(s.gga_vbs(48.85, 2.35))
        pause(a, b, 3)
        s.verifie(trajet(travail) == ["BASE2"], "arrivée près d'une base figée : voisine gardée")
        cadencer(a, b, 0, 6)
        s.verifie(trajet(travail) == ["BASE2", "BASE1"], "arrivée près d'une base figée : rejointe au retour")


def fige_puis_retard(travail, proc):
    # Pause, puis des époques qui avancent avec 45 s de retard (lien qui vide sa file) :
    # BASE1 n'est plus figée, son retard ne vaut pas un départ à 390 km.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 4)
        pause(a, b, 40)
        s.verifie(bases(r)[-1:] == [8], "figée : base lointaine")
        cadencer(a, b, 45, 10)
        bases(r)
        cadencer(a, b, 45, 14)
        s.verifie(set(bases(r)) == {7}, "figée puis en retard : retour malgré le retard")
        s.verifie(trajet(travail) == ["BASE1", "BASE2", "BASE1"], "figée puis en retard : un seul aller et retour")


def fige_puis_retard_voisin(travail, proc):
    # Même reprise, avec BASE2 à 40 km : y rester sans détour tant que BASE1 est en retard.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 4)
        pause(a, b, 40)
        cadencer(a, b, 45, 20)
        s.verifie(trajet(travail) == ["BASE1", "BASE2"], "figée puis en retard, voisine gardée")
        cadencer(a, b, 0, 6)
        s.verifie(bases(r)[-1:] == [7], "figée puis en retard, retour à l'heure")
        s.verifie(trajet(travail) == ["BASE1", "BASE2", "BASE1"], "figée puis en retard, aucun détour")


def retour_arriere(travail, proc):
    # L'heure de BASE1 recule de 1000 s (rejeu, récepteur relancé) puis avance normalement.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 4)
        cadencer(a, b, 1000, 45)
        s.verifie(set(bases(r)) == {7}, "heure en recul qui avance : base gardée")


def recul_lent(travail, cadence):
    """Même recul pour une base lente, avec des messages auxiliaires chaque seconde."""
    with source(1) as a, source(2) as b, client() as r:
        depart = gps()  # époques au pas exact, comme un vrai récepteur
        for i in range(8 * cadence):
            a.sendall(s.trame(1033, 22, i))
            if i % cadence == 0:
                recul = 0 if i <= 2 * cadence else 1000
                a.sendall(s.msm_essai(1077, False, epoch=(depart + (i - recul) * 1000) % 604800000))
            b.sendall(s.msm_essai(1077, False, station=8, epoch=gps()))
            time.sleep(1)
        s.verifie(trajet(travail) == ["BASE1"], f"heure en recul, une époque toutes les {cadence} s : base gardée")
        s.verifie(bases(r)[-1:] == [7], f"heure en recul, {cadence} s : BASE1 servie")


def recul_10(travail, proc):
    recul_lent(travail, 10)


def recul_15(travail, proc):
    recul_lent(travail, 15)


def boucle_courte(travail, proc):
    # Huit époques rejouées sans fin : la base n'avance pas.
    with source(1) as a, source(2) as b, client() as r:
        depart = gps()
        for i in range(45):
            a.sendall(s.msm_essai(1077, False, epoch=(depart + i % 8 * 1000) % 604800000))
            b.sendall(s.msm_essai(1077, False, station=8, epoch=gps()))
            time.sleep(1)
        s.verifie(bases(r)[-1:] == [8], "boucle de huit époques, base quittée")


def aller_retour(travail, proc):
    # BASE1 en retard, rover en mouvement sur BASE2 à 40 km : un trou de 12 s de BASE2
    # ne le renvoie pas sur la base en retard.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 45, 14)
        s.verifie(bases(r)[-1:] == [8], "départ vers la voisine à l'heure")
        for i in range(15):
            if i == 12:
                r.sendall(s.gga_vbs(48.851, 2.35))
            a.sendall(s.msm_essai(1077, False, epoch=gps(45)))
            time.sleep(1)
        cadencer(a, b, 45, 3)
        s.verifie(set(bases(r)) == {8}, "trou de 12 s de la voisine, base gardée")


def seule(base, station, age, duree):
    """Une époque par seconde d'une seule base, l'autre muette."""
    for _ in range(duree):
        base.sendall(s.msm_essai(1077, False, station=station, epoch=gps(age)))
        time.sleep(1)


def trou_retard(travail, proc):
    # BASE1 est constatée en retard pendant un trou de sa voisine à 40 km : le rover,
    # une seule GGA, rejoint celle-ci dès qu'elle rediffuse.
    with source(1) as a, source(2) as b, client() as r:
        seule(b, 8, 0, 3)
        time.sleep(3)
        seule(a, 7, 45, 14)
        s.verifie(trajet(travail) == ["BASE1"], "voisine muette : base en retard gardée")
        cadencer(a, b, 45, 3)
        s.verifie(bases(r)[-1:] == [8], "voisine revenue : rejointe sans GGA nouvelle")


def trou_fige(travail, proc):
    # Même chose, seule autre base à 390 km : elle se tait plus de 35 s et BASE1 se fige.
    with source(1) as a, source(2) as b, client() as r:
        cadencer(a, b, 0, 3)
        seule(a, 7, 0, 5)
        for i in range(39):
            a.sendall(s.trame(1033, 22, i))
            time.sleep(1)
        s.verifie(trajet(travail) == ["BASE1"], "aucune autre base : dernier recours gardé")
        pause(a, b, 3)
        s.verifie(bases(r)[-1:] == [8], "autre base revenue : rejointe sans GGA nouvelle")


def trou_fige_age(travail, proc):
    # Même trou, l'autre base ayant toujours 15 s de retard : jamais en retard, jamais à l'heure.
    with source(1) as a, source(2) as b, client() as r:
        for _ in range(3):
            a.sendall(s.msm_essai(1077, False, epoch=gps()))
            seule(b, 8, 15, 1)
        seule(a, 7, 0, 5)
        for i in range(39):
            a.sendall(s.trame(1033, 22, i))
            time.sleep(1)
        s.verifie(trajet(travail) == ["BASE1"], "autre base à 15 s muette : dernier recours gardé")
        pause(a, b, 3, 15)
        s.verifie(bases(r)[-1:] == [8], "autre base à 15 s revenue : rejointe sans GGA nouvelle")


def reprise_lente(travail, proc):
    # Une observation toutes les 37 s : après une vraie coupure, trois époques suffisent.
    with source(1) as a, source(2) as b, client() as r:
        a.sendall(s.msm_essai(1077, False, epoch=gps()))
        pause(a, b, 94)
        s.verifie(bases(r)[-1:] == [8], "base lente coupée")
        for i in range(3):
            a.sendall(s.msm_essai(1077, False, epoch=gps()))
            pause(a, b, 37 if i < 2 else 1)
        a.sendall(s.msm_essai(1077, False, epoch=gps()))
        s.verifie(bases(r)[-1:] == [7], "base lente revenue")


def premiere_epoque(travail, proc):
    # Une seule époque puis des messages auxiliaires : la cadence reste inconnue.
    with source(1) as a, source(2) as b, client() as r:
        a.sendall(s.msm_essai(1077, False, epoch=gps()))
        for i in range(94):
            meta = s.trame(1033, 22, i)
            loin = s.msm_essai(1077, False, station=8, epoch=gps())
            a.sendall(meta)
            b.sendall(loin)
            if i == 44:
                recu, _ = s.lire(r, 1, jusqua=meta)
                s.verifie(meta in recu, "une seule époque, base gardée à 45 s")
            time.sleep(1)
        s.verifie(loin in s.lire(r, 1, jusqua=loin)[0], "une seule époque, base quittée après 90 s")


def epoque_unique(travail, proc):
    # La même et unique trame MSM chaque seconde, seule autre base à 390 km :
    # la répétition suffit au constat, sans les 90 s d'une cadence inconnue.
    with source(1) as a, source(2) as b, client() as r:
        proche = s.msm_essai(1077, False, epoch=gps())
        debut = time.monotonic()

        def repeter(jusqu_a):
            while time.monotonic() - debut < jusqu_a:
                loin = s.msm_essai(1077, False, station=8, epoch=gps())
                a.sendall(proche)
                b.sendall(loin)
                time.sleep(1)
            return loin

        repeter(25)
        reste(r, proche, "trame unique répétée 25 s")
        loin = repeter(42)
        s.verifie(loin in s.lire(r, 1, jusqua=loin)[0], "trame unique répétée, reprise à 390 km vers 40 s")


def repetitions(travail, proc):
    with source(1) as a, source(2) as b, client() as r:
        depart = gps()
        for i in range(11):
            e = (depart + (i % 3) * 1000) % 604800000
            a.sendall(s.msm_essai(1077, True, epoch=e) + s.msm_essai(1137, False, epoch=e, satellite=0)
                      + s.trame(1029, 20))
            sain = s.msm_essai(1077, False, station=8, epoch=gps())
            b.sendall(sain)
            time.sleep(4.6)
        s.verifie(sain in s.lire(r, 1, jusqua=sain)[0], "boucle avec fin vide et 1029")


def lente(travail, proc):
    with source(1) as a, source(2) as b, client() as r:
        for i in range(8):
            if i in (0, 6):
                a.sendall(s.msm_essai(1077, False, epoch=gps()))
            meta = s.trame(1033, 22, i)
            a.sendall(meta)
            b.sendall(s.msm_essai(1077, False, station=8, epoch=gps()))
            time.sleep(5)
        s.verifie(meta in s.lire(r, 1, jusqua=meta)[0], "base saine à 30 secondes")


def table_voisine():
    """BASE2 ramenée à 40 km au nord du rover, BASE3 à 205 km au sud, deux autres plus loin."""
    lignes = s.SOURCETABLE.split("\n")
    for i, ligne in enumerate(lignes):
        c = ligne.split(";")
        if c[:2] == ["STR", "BASE2"]:
            c[9:11] = "49.21", "2.35"
            lignes[i] = ";".join(c)
            for nom, *position in ("BASE3", "47.0", "2.35"), ("BASE4", "43.5", "5.0"), ("BASE5", "43.5", "6.0"):
                c[1], c[9:11] = nom, position
                lignes.insert(i + 1, ";".join(c))
            return "\n".join(lignes)
    raise ValueError("BASE2 absente de la table d'essai")


def table_lointaines():
    """BASE2 ramenée à 345 km : trop loin pour remplacer une base en retard."""
    return table_voisine().replace(";49.21;", ";45.76;")


VOISINES = (retard_modere, retard_voisin, fige_puis_retard_voisin, aller_retour, trou_retard, intermittente, en_route,
            arrivee, rechute_voisine_tardive, rechute_reconnectee, figee_relancee, coupures_repetees, rechute_servie, rechute_remplacante,
            remplacante_tardive, retard_puis_mort, passage_en_brut)
LOINTAINES = (en_route_retard, retour_reconnexion_lente, coupures_loin)
for scenario in (preference, retard_court, retard_long, retour_une_gga, retour_reconnexion, fige_puis_retard,
                 retour_arriere, recul_10, recul_15, boucle_courte, trou_fige, trou_fige_age, reprise_lente,
                 premiere_epoque, epoque_unique, repetitions, lente, rechute_loin, coupures_seule, *LOINTAINES, *VOISINES):
    cas[scenario.__name__] = (s.config_filtre("").replace("delay: 30", "delay: 60"),
                              table_voisine() if scenario in VOISINES else
                              table_lointaines() if scenario in LOINTAINES else s.SOURCETABLE,
                              s.PORT + 3, scenario)


NB_BASES, NB_ROVERS = 300, 1500


def table_reseau():
    """300 bases tous les 30 km environ, par rangées de vingt."""
    lignes = [f"STR;R{i};R{i};RTCM 3.3;;2;GPS;E;FRA;{43 + i // 20 * 0.27:.2f};{i % 20 * 0.4:.2f};0;0;E;none;B;N;0;"
              for i in range(NB_BASES)]
    return "\n".join([*lignes, "STR;NEAR;Proche;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;", ""])


def calcul(proc):
    """Secondes de processeur utilisées par le caster."""
    champs = Path(f"/proc/{proc.pid}/stat").read_text().rsplit(")", 1)[1].split()
    return (int(champs[11]) + int(champs[12])) / os.sysconf("SC_CLK_TCK")


def horloge_en_avance(travail, proc):
    # Horloge du serveur en avance de 45 s, puis corrigée : 300 bases changent d'état ensemble, deux
    # fois. Le caster n'a qu'une boucle : au plus une révision des 1500 rovers par seconde.
    dur = resource.getrlimit(resource.RLIMIT_NOFILE)[1]
    resource.setrlimit(resource.RLIMIT_NOFILE, (min(4096, dur) if dur > 0 else 4096, dur))
    sources, rovers = [], []
    try:
        for i in range(NB_BASES):
            sources.append(s.cnx(s.PORT + 3))
            sources[-1].sendall(f"SOURCE mdp-essai-joker /R{i}\r\n\r\n".encode())
        for prise in sources:  # recv : s.lire (select) s'arrête au descripteur 1024
            assert prise.recv(4096).startswith(b"ICY 200 OK")
        for i in range(NB_ROVERS):
            b = i % NB_BASES
            gga = s.gga_vbs(43 + b // 20 * 0.27 + 0.03, b % 20 * 0.4 + 0.001 * (i // NB_BASES)).decode().strip()
            rovers.append(s.cnx(s.PORT + 3))
            rovers[-1].sendall(f"GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nNtrip-GGA: {gga}\r\n\r\n".encode())
        for prise in rovers:
            assert prise.recv(4096).startswith(b"HTTP/1.1 200 OK")
        # Les 1 500 réponses HTTP sont déjà arrivées. Le journal est écrit par un
        # autre fil. Vérifier son rattrapage avant la première époque, sans mélanger
        # cette attente au temps de calcul ni tolérer la moindre perte de ligne.
        fin = time.monotonic() + 1
        premiers = trajet(travail)
        while len(premiers) < NB_ROVERS and time.monotonic() < fin:
            time.sleep(0.01)
            premiers = trajet(travail)
        pire, avant = 0, len(premiers)
        s.verifie(avant == NB_ROVERS, "réseau de 300 bases : tous les rovers servis")
        s.verifie(Counter(premiers) == Counter(f"R{i % NB_BASES}" for i in range(NB_ROVERS)),
                  "cinq rovers par base, sans doublon ni oubli")
        s.verifie(" lines lost" not in s.journal(travail), "aucune perte à l'ouverture des connexions")
        for i in range(24):
            debut, depart = time.monotonic(), calcul(proc)
            for k, prise in enumerate(sources):
                prise.sendall(s.msm_essai(1077, False, station=k, epoch=gps(45 if i < 14 else 0)))
            with s.cnx(s.PORT + 3) as sonde:  # une demande simple attend la fin de tout le calcul
                sonde.settimeout(60)
                sonde.sendall(b"GET /INCONNU HTTP/1.0\r\n\r\n")
                sonde.recv(4096)
            pire = max(pire, calcul(proc) - depart)
            for prise in rovers:
                try:
                    prise.recv(65536, socket.MSG_DONTWAIT)
                except BlockingIOError:
                    pass
            time.sleep(max(0, 1 - (time.monotonic() - debut)))
        s.verifie(s.journal(travail).count(": delayed observations") == NB_BASES, "300 bases constatées en retard")
        s.verifie(s.journal(travail).count(": observations resumed") == NB_BASES, "300 bases rétablies")
        # Temps de processeur, pas d'horloge : la charge de la machine ne compte pas.
        s.verifie(pire < 0.5, f"300 bases, 1500 rovers : {pire:.2f} s de calcul au pire dans une seconde")
        inutiles = len(trajet(travail)) - avant
        s.verifie(inutiles < 300, f"horloge corrigée : {inutiles} changements de base inutiles")
    finally:
        for prise in sources + rovers:
            prise.close()


cas["horloge_en_avance"] = (s.config_filtre("").replace("delay: 30", "delay: 60"), table_reseau(), s.PORT + 3,
                            horloge_en_avance)


def bascule(travail, proc):
    src, pos = s.base2_vbs(s.PORT_VBS)
    with src, s.ecoute_vbs() as v, s.rover_vbs_cas(s.PORT_VBS, s.lat_a(5)) as r:
        exact(r, pos, "position initiale")
        time.sleep(11)
        r.sendall(s.gga_vbs(s.lat_a(30)))
        u, _ = v.accept()
        with u:
            s.lire(u, 2, jusqua=b"\r\n\r\n")
            u.sendall(b"HTTP/1.1 200 OK\r\n\r\n")
            time.sleep(2)
            obs = s.msm_essai(1077, False)
            u.sendall(obs)
            exact(r, obs, "VBS après une ancienne base silencieuse")


def proprietaire(travail, proc):
    src, pos = s.base2_vbs(s.PORT_VBS)
    with src, s.ecoute_vbs() as v, s.rover_vbs_cas(s.PORT_VBS, s.lat_a(5)) as r:
        exact(r, pos, "position initiale")
        time.sleep(10.5)
        src.sendall(pos)
        exact(r, pos, "ancienne base active")
        r.sendall(s.gga_vbs(s.lat_a(30)))
        u, _ = v.accept()
        with u:
            s.lire(u, 2, jusqua=b"\r\n\r\n")
            t = s.trame(4072, 30)
            u.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + t)
            exact(r, t, "VBS de format propriétaire")


def lent_vbs(travail, proc):
    src, _ = s.base2_vbs(s.PORT_VBS)
    with src, s.ecoute_vbs() as v, s.rover_vbs_cas(s.PORT_VBS, s.lat_a(30)) as r:
        u, _ = v.accept()
        with u:
            s.lire(u, 2, jusqua=b"\r\n\r\n")
            t = s.msm_essai(1077, False)
            u.sendall(b"HTTP/1.1 200 OK\r\n\r\n" + t)
            exact(r, t, "VBS initial")
            time.sleep(12)
            u.sendall(t)
            exact(r, t, "VBS au-delà des deux tiers du délai")


for scenario in (bascule, proprietaire, lent_vbs):
    cas[scenario.__name__] = (s.CONFIG_VBS_LONG.replace("delay: 30", "delay: 16"),
                              s.SOURCETABLE, s.PORT_VBS, scenario)


def msm_l2(epoque, decalage=5000, *, niveau=7, l2c=17, suite=False, gps=True, seul=False):
    """Trame de référence construite par colonne. None omet entièrement 2W."""
    type_msm = (1070 if gps else 1090) + niveau
    identifiants = [1, 3, 5, 6, 8, 21, 26, 32]
    signaux = ([] if seul else [2]) + ([] if decalage is None else [10]) + ([l2c] if l2c else [])
    observations = [(sat, sig) for sat in identifiants for sig in signaux
                    if sig == 10 or (sat != 5 and (sig == 2 or sat <= 21))]
    sats = sorted({sat for sat, _ in observations})
    b = f"{type_msm:012b}{7:012b}{epoque:030b}{int(suite):01b}{0:018b}"
    b += "".join(str(int(k in sats)) for k in range(1, 65))
    b += "".join(str(int(k in signaux)) for k in range(1, 33))
    b += "".join(str(int((sat, sig) in observations)) for sat in sats for sig in signaux)

    def champ(val, largeur):
        return format(val & ((1 << largeur) - 1), f"0{largeur}b")

    for i, largeur in enumerate([8, 4, 10, 14] if niveau in (5, 7) else [8, 10]):
        b += "".join(champ(70 + 151 * i + sat, largeur) for sat in sats)
    tailles = [20, 24, 10, 1, 10] if niveau >= 6 else [15, 22, 4, 1, 6]
    for i, largeur in enumerate(tailles + ([15] if niveau in (5, 7) else [])):
        for sat, sig in observations:
            valeur = (decalage if sig == 10 else 0) + 733 * sat + 31 * sig - 9000
            b += champ(valeur + i * 341, largeur)
    b += "0" * (-len(b) % 8)
    t = bytes([0xD3, len(b) // 8 >> 8, len(b) // 8 & 255]) + int(b, 2).to_bytes(len(b) // 8, "big")
    return t + s.crc24q(t).to_bytes(3, "big")


def recepteur(nom, micrologiciel="R4.10Build25621"):
    """Annonce 1033 : antenne, récepteur, micrologiciel."""
    c = bytes([1033 >> 4, (1033 & 15) << 4, 7])
    for k, champ in enumerate((b"ANT", b"1", nom.encode(), micrologiciel.encode(), b"2")):
        c += bytes([len(champ)]) + champ + (b"\0" if k == 0 else b"")
    t = bytes([0xD3, 0, len(c)]) + c
    return t + s.crc24q(t).to_bytes(3, "big")


def code_l2(travail, proc):
    """gps_l2py_correction : éteinte, rien ne change ; allumée, le signal 2W est retiré en présence de L2C."""
    pas = 5000  # environ 2,8 m
    reglage = Path(travail) / "caster.yaml"
    origine = reglage.read_text()

    def regler(texte):
        n = s.journal(travail).count("Reloading blocklist")
        reglage.write_text(origine + texte)
        proc.send_signal(signal.SIGHUP)
        fin = time.monotonic() + 5
        while time.monotonic() < fin and s.journal(travail).count("Reloading blocklist") == n:
            time.sleep(0.05)
        time.sleep(0.2)

    with source(1) as a, source(2) as b, client("BASE1") as r, client("BASE1") as r2, client("BASE2") as v:
        epoque = [1000000]

        def envoyer(nb, nom1="UNICORE UM980", mic="R4.10Build25621"):
            """Même suite aux deux bases (BASE2 : un autre récepteur) ; rend ce qui est parti de chacune."""
            un, deux = recepteur(nom1, mic), recepteur("AUTRE")
            for _ in range(nb):
                epoque[0] += 1000
                un += msm_l2(epoque[0], pas)
                deux += msm_l2(epoque[0], pas)
            a.sendall(un)
            b.sendall(deux)
            return un, deux

        def recu(attendu, nom, *rovers):
            for k, c in enumerate(rovers):
                exact(c, attendu, f"{nom}, rover {k + 1}", 3)

        un, deux = envoyer(20)
        recu(un, "éteinte : octets identiques", r, r2)
        recu(deux, "éteinte, autre récepteur", v)
        regler("gps_l2py_correction: true\n")
        # Récepteur annoncé clé éteinte : la première trame est déjà traitée.
        premiere = msm_l2(epoque[0] + 500, pas)
        a.sendall(premiere)
        recu(msm_l2(epoque[0] + 500, None), "allumée : sans attendre l'annonce suivante", r, r2)
        un, deux = envoyer(20)
        attendu = recepteur("UNICORE UM980") + b"".join(msm_l2(epoque[0] - 1000 * k, None) for k in range(19, -1, -1))
        recu(attendu, "allumée : signal 2W retiré, le reste au bit près", r, r2)
        recu(deux, "allumée, autre récepteur : octets identiques", v)
        s.verifie("GPS L2 P(Y) signal removed for BASE1" in s.journal(travail), "dit au journal")
        s.verifie(s.journal(travail).count("signal removed") == 1, "une seule fois")
        # Le satellite 5 n'a que 2W. Les autres ont des champs distincts
        # pour détecter les décalages entre colonnes, même à longueur égale.
        for niveau in range(4, 8):
            for l2c in (15, 16, 17):
                epoque[0] += 1000
                t = epoque[0]
                suivant = msm_l2(t, niveau=niveau, gps=False)
                a.sendall(msm_l2(t, niveau=niveau, l2c=l2c, suite=True) + suivant)
                recu(msm_l2(t, None, niveau=niveau, l2c=l2c, suite=True) + suivant,
                     f"MSM{niveau}, L2C {l2c}, suite Galileo et satellite retiré", r, r2)

            epoque[0] += 1000
            vide = msm_l2(epoque[0], None, niveau=niveau, l2c=None, seul=True)
            a.sendall(vide)
            recu(vide, f"MSM{niveau} sans satellite et sans signal, fin intacte", r, r2)

        def etat_l2():
            page, _ = s.api_get("adm/api/v1/rtcm?user=surveillant&password=" + s.MDP_API, port=s.PORT + 3)
            return s.json_api(page, "état de la base")["BASE1"].get("gps_l2py")

        for seul in (False, True):
            epoque[0] += 1000
            trame = msm_l2(epoque[0], l2c=None, seul=seul)
            a.sendall(trame)
            recu(trame, "sans L2C, original conservé", r, r2)
            s.verifie(etat_l2() == "kept_no_l2c", "signale le maintien de 2W sans L2C")
        epoque[0] += 1000
        a.sendall(msm_l2(epoque[0]))
        recu(msm_l2(epoque[0], None), "reprise avec L2C", r, r2)
        s.verifie(etat_l2() is None, "fin du maintien")
        # Récepteur changé sur la même connexion : plus rien n'est touché dès son annonce.
        un, _ = envoyer(5, "SEPT MOSAIC-X5", "4.14")
        recu(un, "autre récepteur annoncé : octets identiques", r, r2)
        un, _ = envoyer(5)
        recu(recepteur("UNICORE UM980") + b"".join(msm_l2(epoque[0] - 1000 * k, None) for k in range(4, -1, -1)),
             "UM980 de nouveau : signal 2W retiré", r, r2)
        faux = msm_l2(epoque[0] + 1000, pas)
        faux = faux[:-1] + bytes([faux[-1] ^ 1])
        a.sendall(faux)
        recu(faux, "CRC faux : relayé tel quel", r, r2)
        regler("gps_l2py_correction: true\ngps_l2py_fixed_build: 25621\n")
        epoque[0] += 1000
        avant = msm_l2(epoque[0])
        a.sendall(avant)
        recu(avant, "seuil rechargé avant une nouvelle 1033", r, r2)
        un, _ = envoyer(20)
        recu(un, "micrologiciel au seuil : octets identiques", r, r2)
        regler("")
        un, _ = envoyer(20)
        recu(un, "éteinte de nouveau : octets identiques", r, r2)
        s.verifie(s.journal(travail).count("livesource BASE1 created") == 1, "aucune coupure de la base")


cas["code_l2"] = (s.config_filtre("admin_user: chef\n"), s.SOURCETABLE_FILTRE, s.PORT + 3, code_l2)


def original(travail, proc):
    """Le service et le rover conservent leurs connexions à travers les rechargements."""
    chemin = Path(travail) / "caster.yaml"
    debut = chemin.read_text()
    comptes = "original_stream_accounts: [collecte, reserve]\n"
    option = "gps_l2py_correction: true\n"

    def regler(suite):
        n = s.journal(travail).count("Reloading blocklist")
        chemin.write_text(debut + suite)
        proc.send_signal(signal.SIGHUP)
        fin = time.monotonic() + 5
        while time.monotonic() < fin and s.journal(travail).count("Reloading blocklist") == n:
            time.sleep(0.05)
        s.verifie(s.journal(travail).count("Reloading blocklist") > n, "réglages rechargés")

    def abonnement(nom, mot, refus=False):
        sock = s.cnx(s.PORT + 3)
        auth = s.b64(nom, mot)
        sock.sendall(("GET /BASE1 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n"
                      f"Authorization: Basic {auth}\r\n\r\n").encode())
        entete = s.lire(sock, jusqua=b"\r\n\r\n")[0]
        if refus:
            s.verifie(s.refus_rover(entete), "pas de flux avec une authentification refusée")
            sock.close()
        else:
            assert s.tete(entete) == "HTTP/1.1 200 OK"
            return sock

    with (source(1) as base, abonnement("collecte", s.SECRETS_ACCES[0]) as service,
          abonnement("mobile", s.SECRETS_ACCES[0]) as rover):
        def comparer(epoque, actif, brut, autres=()):
            annonce = recepteur("UNICORE UM980")
            entree = annonce + b"".join(msm_l2(epoque + n, niveau=n) for n in range(4, 8))
            sortie = annonce + b"".join(msm_l2(epoque + n, None, niveau=n) for n in range(4, 8))
            base.sendall(entree)
            exact(rover, sortie if actif else entree, "rover, MSM4 à MSM7", 2)
            exact(service, entree if brut else sortie, "collecte, MSM4 à MSM7", 2)
            for autre, attendu in autres:
                exact(autre, entree if attendu else sortie, "montage public", 2)

        comparer(100000, False, True)
        regler(option)
        comparer(101000, True, False)
        regler(option + comptes)
        abonnement("collecte", "incorrect", True)
        abonnement("collecte", "", True)
        comparer(102000, True, True)
        regler(comptes)
        comparer(103000, False, True)
        regler(option + comptes)
        comparer(104000, True, True)
        regler(option + "original_stream_accounts: []\n")
        comparer(105000, True, False)
        # Même sur une base ouverte, seul un compte vérifié peut demander l'original.
        auth = Path(travail) / "rover.auth"
        auth.write_text("public:BASE1\n" + auth.read_text())
        regler(option + comptes)
        with client("BASE1") as anonyme, abonnement("reserve", s.SECRETS_ACCES[0]) as reserve:
            abonnement("reserve", "incorrect", True)
            comparer(106000, True, True, [(anonyme, False), (reserve, True)])
            auth.write_text("public:BASE1\n")
            regler(option + comptes)
            comparer(107000, True, False, [(anonyme, False), (reserve, False)])


cas["original"] = (s.config_filtre("rover_auth_file: rover.auth\n"), s.SOURCETABLE_FILTRE, s.PORT + 3, original)


def jouer(noms):
    for nom in noms:
        config, table, port, scenario = cas[nom]
        fichiers = [("caster.yaml", config), ("sourcetable.dat", table), ("source.auth", s.AUTH)]
        if nom == "original":
            fichiers.append(("rover.auth", "".join(f"user:{nom}:{s.H_ALICE}:-1:BASE1\n"
                                                    for nom in ("mobile", "collecte", "reserve"))))
        if nom in ("code_l2", "reprise_ppp"):
            fichiers[-1] = ("source.auth", s.AUTH + s.AUTH_API.splitlines(keepends=True)[0])
        s.executer(str(racine / "build/test/caster"), [], nom, fichiers, port, scenario, [])
        print(nom, s.nb, s.echecs, flush=True)
    return bool(s.echecs)


def main():
    if sys.argv[2:]:
        sys.exit(jouer(sys.argv[2:]))
    # Sans nom : tous. Les scénarios au dixième de seconde et la charge d'abord, seuls. Les autres
    # attendent surtout : ensemble, chacun son caster et ses dix ports, pour la durée du plus long.
    seuls = ["filtre", "transparent", "horloge_en_avance"]
    echec = jouer(seuls)
    lances = []
    for rang, nom in enumerate((n for n in cas if n not in seuls), 1):
        env = os.environ | {"CASTER_ESSAI_PORT": str(s.PORT + 10 * rang)}
        lances.append(subprocess.Popen([sys.executable, "-I", __file__, str(racine), nom], env=env,
                                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT))
    for p in lances:
        sortie, _ = p.communicate()
        sys.stdout.buffer.write(sortie)
        sys.stdout.flush()
        echec |= p.returncode != 0
    sys.exit(echec)


if __name__ == "__main__":
    main()
