#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Preuve en boîte noire : conversion MSM7 vers MSM4 (tests/preuves/CRITERES.md § 5).

    python3 -I tests/preuves/rtcm.py BINAIRE [LANCEUR…]

Le fabricant de MSM7 et le lecteur de MSM4 sont écrits ici d'après la norme RTCM 10403.3
(§ 3.5.6) ; rien n'est repris de src/rtcm/msm.c ni de tests/donnees/msm7-msm4.txt. Chaque trame
du jeu porte son numéro d'ordre dans le champ « station » (bits 12 à 23 du message) : une trame
reçue est rapprochée de celle qui l'a causée, même si une autre manque ou est en trop.
"""
import importlib.util
import os
import random
import time

_spec = importlib.util.spec_from_file_location(
    "commun", os.path.join(os.path.dirname(os.path.abspath(__file__)), "commun.py"))
K = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(K)
verifie = K.verifie

PORT = K.PORT
CONVERTIBLES = (1077, 1087, 1097, 1107, 1117, 1127)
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
rtcm_filter:
  - apply: NEAR4
    pass: 1005,1033,1230
    convert:
      - types: 1077,1087,1097,1107,1117,1127,1137
        conversion: msm7_4
""" % PORT
SOURCETABLE = K.SOURCETABLE + "STR;NEAR4;Proche MSM4;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;\n"


# ---- Bits ---------------------------------------------------------------------------------

class Ecrit:
    def __init__(self):
        self.v, self.n = 0, 0

    def u(self, valeur, largeur):
        assert 0 <= valeur < (1 << largeur), (valeur, largeur)
        self.v = (self.v << largeur) | valeur
        self.n += largeur

    def s(self, valeur, largeur):
        assert -(1 << (largeur - 1)) <= valeur < (1 << (largeur - 1)), (valeur, largeur)
        self.u(valeur & ((1 << largeur) - 1), largeur)

    def octets(self):
        bourrage = (-self.n) % 8
        return (self.v << bourrage).to_bytes((self.n + bourrage) // 8, "big")


class Lu:
    def __init__(self, octets):
        self.v, self.total, self.p = int.from_bytes(octets, "big"), 8 * len(octets), 0

    def u(self, largeur):
        if self.p + largeur > self.total:
            raise ValueError("message trop court")
        self.p += largeur
        return (self.v >> (self.total - self.p)) & ((1 << largeur) - 1)

    def s(self, largeur):
        x = self.u(largeur)
        return x - (1 << largeur) if x >> (largeur - 1) else x


# ---- MSM7 fabriqué ------------------------------------------------------------------------

def msm7(m):
    """Message MSM7 (octets, sans l'enveloppe de trame) d'après le dictionnaire m."""
    e = Ecrit()
    e.u(m["type"], 12)
    e.u(m["station"], 12)
    e.u(m["epoque"], 30)
    e.u(m["drapeaux"], 19)   # DF393 (1), DF409 (3), réservé (7), DF411 (2), DF412 (2), DF417 (1), DF418 (3)
    e.u(m["sats"], 64)
    e.u(m["sigs"], 32)
    for b in m["cellules"]:
        e.u(b, 1)
    for champ, largeur in (("ms", 8), ("etendu", 4), ("frac", 10)):
        for v in m[champ]:
            e.u(v, largeur)
    for v in m["vitesse"]:
        e.s(v, 14)
    for champ, largeur, signe in (("pd", 20, True), ("phase", 24, True), ("verrou", 10, False), ("demi", 1, False),
                                  ("cn0", 10, False), ("vfine", 15, True)):
        for v in m[champ]:
            (e.s if signe else e.u)(v, largeur)
    return e.octets() + bytes(m.get("en_trop", 0))


def masque(alea, largeur, n):
    """Masque de `largeur` bits avec n bits à 1 tirés au hasard."""
    v = 0
    for p in alea.sample(range(largeur), n):
        v |= 1 << p
    return v


def fabrique(alea, numero, station, nsat, nsig, cellules=None, valeurs=None, en_trop=0):
    """MSM7 aux champs tirés au hasard ; `valeurs` impose (pd, phase, verrou, cn0) par cellule."""
    if cellules is None:
        cellules = [alea.getrandbits(1) for _ in range(nsat * nsig)]
    nc = sum(cellules)
    m = {"type": numero, "station": station, "epoque": alea.getrandbits(30), "drapeaux": alea.getrandbits(19),
         "sats": masque(alea, 64, nsat), "sigs": masque(alea, 32, nsig), "cellules": cellules, "en_trop": en_trop,
         "ms": [alea.choice((0, 255, alea.getrandbits(8))) for _ in range(nsat)],
         "etendu": [alea.getrandbits(4) for _ in range(nsat)],
         "frac": [alea.choice((0, 1023, alea.getrandbits(10))) for _ in range(nsat)],
         "vitesse": [alea.randint(-8192, 8191) for _ in range(nsat)],
         "pd": [alea.randint(-524288, 524287) for _ in range(nc)],
         "phase": [alea.randint(-8388608, 8388607) for _ in range(nc)],
         "verrou": [alea.randint(0, 704) for _ in range(nc)],
         "demi": [alea.getrandbits(1) for _ in range(nc)],
         "cn0": [alea.randint(0, 1023) for _ in range(nc)],
         "vfine": [alea.randint(-16384, 16383) for _ in range(nc)]}
    if valeurs is not None:
        for k in range(nc):
            m["pd"][k], m["phase"][k], m["verrou"][k], m["cn0"][k] = valeurs(k)
    return m


# Bornes de chaque champ : minimum, maximum, « invalide », seuils d'arrondi et de saturation.
B_PD = (-524288, -524287, -524273, -524272, -48, -17, -16, -15, 0, 15, 16, 17, 524271, 524272, 524287, 31)
B_PHASE = (-8388608, -8388607, -8388606, -8388605, -6, -3, -2, -1, 0, 1, 2, 3, 8388605, 8388606, 8388607, 5)
B_CN0 = (0, 1, 7, 8, 9, 23, 24, 25, 1007, 1008, 1015, 1016, 1023, 16, 40, 1000)
B_VERROU = (0, 31, 32, 63, 64, 95, 96, 447, 448, 479, 480, 511, 512, 703, 704, 127)


def jeu(graine=5):
    """Rend la liste ordonnée des éléments du flux : (genre, trame ou octets, MSM7 ou None).
    genre : « conv » (372 trames convertibles), « passe », « jamais », « hors » (octets hors trame)."""
    alea = random.Random(graine)
    conv = []
    for numero in CONVERTIBLES:
        for _ in range(50):
            nsat, nsig = alea.randint(1, 12), alea.randint(1, 4)
            conv.append(lambda st, n=numero, a=nsat, b=nsig: fabrique(alea, n, st, a, b))
        for j in range(8):   # bornes : 8 satellites × 2 signaux, toutes les cellules
            conv.append(lambda st, n=numero, d=j: fabrique(
                alea, n, st, 8, 2, [1] * 16,
                lambda k, d=d: (B_PD[(k + 2 * d) % 16], B_PHASE[(k + 2 * d + 1) % 16],
                                B_VERROU[(k + 2 * d + 2) % 16], B_CN0[(k + 2 * d + 3) % 16])))
        conv.append(lambda st, n=numero: fabrique(alea, n, st, 0, 0, []))                 # aucun satellite
        conv.append(lambda st, n=numero: fabrique(alea, n, st, 1, 32))                    # 1 × 32
        conv.append(lambda st, n=numero: fabrique(alea, n, st, 32, 2, [1] * 64))          # 64 cellules
        conv.append(lambda st, n=numero: fabrique(alea, n, st, 5, 3, en_trop=3))          # octets en trop
    assert len(conv) == 372
    alea.shuffle(conv)
    elements, station = [], 0

    def ajoute(genre, octets, m=None):
        elements.append((genre, octets, m))

    for k, f in enumerate(conv):
        m = f(station)
        ajoute("conv", K.trame(msm7(m)), m)
        station += 1
        if k % 31 == 3:   # types de « pass »
            for numero in (1005, 1033, 1230):
                ajoute("passe", ordinaire(alea, numero, station))
                station += 1
        if k % 53 == 7:   # ce qu'un rover filtré ne doit jamais recevoir
            for numero in (1074, 1075, 1076, 1019):
                ajoute("jamais", ordinaire(alea, numero, station))
                station += 1
            ajoute("jamais", K.trame(msm7(fabrique(alea, 1137, station, 4, 2))))            # NavIC
            faux = bytearray(K.trame(msm7(fabrique(alea, 1077, station + 1, 4, 2, [1] * 8))))
            faux[-1] ^= 0x55                                                                # CRC faux
            ajoute("jamais", bytes(faux))
            court = msm7(fabrique(alea, 1087, station + 2, 6, 2, [1] * 12))                 # 865 bits : 109 octets
            ajoute("jamais", K.trame(court[:-1]))                                           # un octet de moins
            ajoute("jamais", K.trame(msm7(fabrique(alea, 1097, station + 3, 11, 6))))       # 66 cellules possibles
            station += 4
            ajoute("hors", b"texte hors trame %d\r\n" % k)
    assert station < 4096
    return elements


def ordinaire(alea, numero, station):
    """Trame d'un autre type, station (numéro d'ordre) aux bits 12 à 23."""
    m = bytearray(alea.getrandbits(8) for _ in range(alea.randint(4, 120)))
    m[0], m[1], m[2] = numero >> 4, ((numero & 0xF) << 4) | (station >> 8), station & 0xFF
    return K.trame(m)


# ---- Règle du contrat (docs/contrats/rtcm-filtre.md § 3) --------------------------------------

def arrondi(x, d):
    return (2 * x + d) // (2 * d)   # au plus proche, la moitié vers le haut


def regle_pd(x):
    return -16384 if x == -524288 else max(-16383, min(16383, arrondi(x, 32)))


def regle_phase(x):
    return -2097152 if x == -8388608 else max(-2097151, min(2097151, arrondi(x, 4)))


def regle_cn0(x):
    return 0 if x == 0 else max(1, min(63, arrondi(x, 16)))


def regle_verrou(v):
    """DF407 → durée minimale (ms, table de la norme) → DF402."""
    if v < 64:
        duree = v
    elif v < 704:
        k = v // 32 - 1
        duree = (1 << k) * (v - 32 * k)
    else:
        duree = 67108864
    indicateur = 0
    while indicateur < 15 and duree >= (32 << indicateur):
        indicateur += 1
    return indicateur


# ---- Lecture du flux reçu -----------------------------------------------------------------

def decoupe(flux):
    """Rend (trames, reste) : trames RTCM au CRC juste lues bout à bout ; reste : octets non lus."""
    trames, p = [], 0
    while p + 6 <= len(flux) and flux[p] == 0xD3:
        n = ((flux[p + 1] & 3) << 8) | flux[p + 2]
        fin = p + 3 + n + 3
        if fin > len(flux) or K.crc24q(flux[p:fin - 3]) != int.from_bytes(flux[fin - 3:fin], "big"):
            break
        trames.append(flux[p:fin])
        p = fin
    return trames, flux[p:]


def controle_msm4(station, m, t):
    """Contrôle la trame MSM4 `t` reçue pour le MSM7 `m` (critères C1 à C7)."""
    ici = "trame %d (%d)" % (station, m["type"])
    message = t[3:-3]
    try:
        r = Lu(message)
        numero = r.u(12)
        verifie("C1", numero == m["type"] - 3, "%s : type reçu %d (%d attendu)" % (ici, numero, m["type"] - 3))
        tete = (r.u(12), r.u(30), r.u(19), r.u(64), r.u(32))
        nsat, nsig = bin(m["sats"]).count("1"), bin(m["sigs"]).count("1")
        cellules = [r.u(1) for _ in range(nsat * nsig)]
        verifie("C2", tete == (m["station"], m["epoque"], m["drapeaux"], m["sats"], m["sigs"]) and cellules == m["cellules"],
                "%s : en-tête ou masques changés" % ici)
        if cellules != m["cellules"]:
            return
        nc = sum(cellules)
        ms, frac = [r.u(8) for _ in range(nsat)], [r.u(10) for _ in range(nsat)]
        pd, phase = [r.s(15) for _ in range(nc)], [r.s(22) for _ in range(nc)]
        verrou, demi, cn0 = [r.u(4) for _ in range(nc)], [r.u(1) for _ in range(nc)], [r.u(6) for _ in range(nc)]
    except ValueError:
        verifie("C1", False, "%s : MSM4 reçu trop court (%d octets de message)" % (ici, len(message)))
        return
    bits = 169 + nsat * nsig + 18 * nsat + 48 * nc
    verifie("C1", len(message) == (bits + 7) // 8, "%s : message de %d octets (%d attendus)" % (ici, len(message), (bits + 7) // 8))
    verifie("C1", r.total - r.p < 8 and r.u(r.total - r.p) == 0 if r.total > r.p else True, "%s : bourrage non nul" % ici)
    verifie("C2", ms == m["ms"] and frac == m["frac"] and demi == m["demi"], "%s : DF397, DF398 ou DF420 changés" % ici)
    for k in range(nc):
        x, y = m["pd"][k], pd[k]
        verifie("C3", y == regle_pd(x), "%s, cellule %d : pseudo-distance %d → %d (%d attendu)" % (ici, k, x, y, regle_pd(x)))
        if x != -524288 and -16383 <= arrondi(x, 32) <= 16383:
            verifie("C7", abs(32 * y - x) <= 16, "%s, cellule %d : pseudo-distance, erreur %d / 2²⁹ ms" % (ici, k, 32 * y - x))
        x, y = m["phase"][k], phase[k]
        verifie("C4", y == regle_phase(x), "%s, cellule %d : phase %d → %d (%d attendu)" % (ici, k, x, y, regle_phase(x)))
        if x != -8388608 and -2097151 <= arrondi(x, 4) <= 2097151:
            verifie("C7", abs(4 * y - x) <= 2, "%s, cellule %d : phase, erreur %d / 2³¹ ms" % (ici, k, 4 * y - x))
        x, y = m["cn0"][k], cn0[k]
        verifie("C5", y == regle_cn0(x), "%s, cellule %d : C/N0 %d → %d (%d attendu)" % (ici, k, x, y, regle_cn0(x)))
        if x != 0 and 1 <= arrondi(x, 16) <= 63:
            verifie("C7", abs(16 * y - x) <= 8, "%s, cellule %d : C/N0, erreur %d / 16 dBHz" % (ici, k, 16 * y - x))
        x, y = m["verrou"][k], verrou[k]
        verifie("C6", y == regle_verrou(x), "%s, cellule %d : verrouillage %d → %d (%d attendu)" % (ici, k, x, y, regle_verrou(x)))


def station_de(t):
    return ((t[4] & 0xF) << 8) | t[5] if len(t) >= 9 else -1


def controle_flux(elements, recu):
    """Rapproche le flux reçu par le rover filtré des éléments envoyés."""
    par_station = {station_de(o): (g, o, m) for g, o, m in elements if g != "hors"}
    trames, reste = decoupe(recu)
    verifie("C9", reste == b"", "octets hors trame reçus par le rover filtré : %r…" % reste[:40])
    vues, ordre = {}, []
    for t in trames:
        st = station_de(t)
        if st not in par_station:
            verifie("C9", False, "trame reçue qui ne vient d'aucune trame envoyée (%d octets)" % len(t))
            continue
        genre, octets, m = par_station[st]
        vues[st] = vues.get(st, 0) + 1
        ordre.append(st)
        if genre == "jamais":
            verifie("C9", False, "trame %d reçue alors qu'elle ne devait jamais l'être (type reçu %d, %d octets)"
                    % (st, (t[3] << 4) | (t[4] >> 4), len(t)))
        elif genre == "passe":
            verifie("C8", t == octets, "trame %d d'un type de « pass » changée" % st)
        else:
            controle_msm4(st, m, t)
    verifie("C1", ordre == sorted(ordre), "trames reçues dans un autre ordre que l'envoi")
    for st, (genre, _, m) in sorted(par_station.items()):
        if genre == "conv":
            verifie("C1", vues.get(st, 0) == 1, "trame %d (%d) reçue %d fois (1 attendue)" % (st, m["type"], vues.get(st, 0)))
        elif genre == "passe":
            verifie("C8", vues.get(st, 0) == 1, "trame %d d'un type de « pass » reçue %d fois" % (st, vues.get(st, 0)))
    return len([1 for g, _, _ in elements if g == "conv"])


def gga(lat, lon):
    def dm(x, largeur):
        d = int(abs(x))
        return "%0*d%07.4f" % (largeur, d, (abs(x) - d) * 60)
    corps = "GPGGA,120000.00,%s,%s,%s,%s,1,12,1.0,200.0,M,47.0,M,," % (
        dm(lat, 2), "N" if lat >= 0 else "S", dm(lon, 3), "E" if lon >= 0 else "W")
    somme = 0
    for c in corps:
        somme ^= ord(c)
    return ("$%s*%02X\r\n" % (corps, somme)).encode()


def jouer(c):
    elements = jeu()
    source, d = K.source2(PORT, "BASE2", "base2", K.MDP_BASE2)
    verifie("C10", K.tete(d) == "HTTP/1.1 200 OK", "source BASE2 : %r" % K.tete(d))
    filtre, entete, deja_f = K.rover(PORT, "NEAR4")
    verifie("C1", K.servi(entete), "rover NEAR4 : %r" % entete[:30])
    filtre.sendall(gga(45.76, 4.84))
    verifie("C1", c.attendre_journal("to BASE2", 5), "rover NEAR4 : base BASE2 choisie par sa GGA")
    brut, entete, deja_b = K.rover(PORT, "BASE2")
    verifie("C10", K.servi(entete), "rover BASE2 : %r" % entete[:30])
    time.sleep(0.3 * K.LENT)
    flux = K.envoyer_trames(source, [o for _, o, _ in elements], par=20, pause=0.03)
    recu_brut = K.recevoir_flux(brut, flux, deja_b, delai=15)
    K.identique("C10", recu_brut, flux, "rover sans filtre sur BASE2")
    recu, _ = K.lire(filtre, 1.5)
    n = controle_flux(elements, deja_f + recu)
    verifie("C1", n == 372, "jeu fabriqué : %d trames convertibles (372 attendues)" % n)
    # C11 : le caster sert encore après les trames fautives.
    d, _ = K.requete(b"GET / HTTP/1.0\r\nUser-Agent: NTRIP preuve\r\n\r\n", PORT)
    verifie("C11", K.tete(d) == "SOURCETABLE 200 OK" and b"ENDSOURCETABLE" in d, "sourcetable après le jeu : %r" % K.tete(d))
    for s in (source, filtre, brut):
        s.close()


def principal():
    binaire, lanceur = K.arguments()
    fichiers = {"caster.yaml": CONFIG, "sourcetable.dat": SOURCETABLE, "source.auth": K.AUTH}
    with K.Caster("rtcm", binaire, lanceur, fichiers, PORT, secrets=[K.MDP_BASE2], critere_arret="C11") as c:
        if c.proc.poll() is None:
            K.proteger("C1", jouer, c)
    K.bilan("rtcm")


if __name__ == "__main__":
    principal()
