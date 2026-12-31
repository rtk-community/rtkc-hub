# SPDX-License-Identifier: AGPL-3.0-or-later
"""Mesure indépendante du caster sur les trames synthétiques de mh-gnss-sim world."""
import math
import statistics

DUREE = 7 * 86400
SEMAINE_MS = 7 * 86400 * 1000
MINUTES = DUREE // 60
REPRISES = range(12 * 60, MINUTES, 24 * 60)
BASES = {"END1": 45.0, "END2": 45.09}
ROVERS = (*BASES, "NEAR")


def crc24q(donnees):
    crc = 0
    for octet in donnees:
        crc ^= octet << 16
        for _ in range(8):
            crc <<= 1
            if crc & 0x1000000:
                crc ^= 0x1864cfb
    return crc


def epoque(p):
    """Heure GPS d'une MSM7 1077 contenant au moins une cellule complète."""
    if len(p) < 22 or int.from_bytes(p[:2], "big") >> 4 != 1077:
        return None
    bits = int.from_bytes(p, "big")

    def champ(i, n):
        return (bits >> (len(p) * 8 - i - n)) & ((1 << n) - 1)

    ns = champ(73, 64).bit_count()
    masque = ns * champ(137, 32).bit_count()
    if 169 + masque > len(p) * 8:
        return None
    nc = champ(169, masque).bit_count()
    if nc and 169 + masque + 36 * ns + 80 * nc <= len(p) * 8:
        return champ(24, 30)
    return None


class Flux:
    def __init__(self, maintenant):
        self.tampon = bytearray()
        self.dernier = maintenant
        self.tow = None
        self.trames = self.crc = self.trou = 0
        self.ages = []

    def lire(self, bloc, maintenant, gps_ms):
        self.tampon.extend(bloc)
        while len(self.tampon) >= 3:
            t = self.tampon
            if t[0] != 0xd3 or t[1] & 0xfc:
                self.crc += 1
                del t[:1]
                continue
            n = 6 + (t[1] << 8) + t[2]
            if len(t) < n:
                break
            trame = t[:n]
            del t[:n]
            if crc24q(trame):
                self.crc += 1
                continue
            self.trames += 1
            tow = epoque(trame[3:-3])
            if tow is None or tow >= SEMAINE_MS:
                continue
            # Profil local à 1 Hz. Un fragment, une boucle ou un retour en arrière
            # ne raccourcit pas le trou, y compris au changement de minute.
            if self.tow is not None and not 0 < (tow - self.tow) % SEMAINE_MS < SEMAINE_MS // 2:
                continue
            self.tow = tow
            self.trou = max(self.trou, maintenant - self.dernier)
            self.dernier = maintenant
            age = (gps_ms - tow + SEMAINE_MS // 2) % SEMAINE_MS - SEMAINE_MS // 2
            self.ages.append(abs(age))

    def relever(self, maintenant):
        n = len(self.ages)
        resultat = dict(trames=self.trames, crc=self.crc, epoques=n,
                        trou_s=round(max(self.trou, maintenant - self.dernier), 3),
                        p99_ms=sorted(self.ages)[math.ceil(.99 * n) - 1] if n else None)
        self.trames = self.crc = self.trou = 0
        self.ages = []
        return resultat


def alertes(rovers, qc):
    erreurs = []
    for mp in ROVERS:
        r = rovers.get(mp)
        if (not r or r["crc"] or r["epoques"] < 55 or r["trou_s"] > 5
                or r["p99_ms"] is None or r["p99_ms"] > 2000):
            erreurs.append("flux " + mp)
    for mp in BASES:
        q = qc.get(mp)
        if not q or q["epoques"] < 40 or q["crc"]:
            erreurs.append("QC " + mp)
    return erreurs


def derive_caster(heures):
    """Les soixante premiers et les soixante derniers relevés du caster."""
    ecarts = {}
    if len(heures) != 120:
        raise RuntimeError("mesures du caster incomplètes")
    for champ in ("rss_octets", "fd"):
        valeurs = [m[champ] for m in heures]
        ecarts[champ] = statistics.median(valeurs[-60:]) - statistics.median(valeurs[:60])
    return ecarts, ecarts["rss_octets"] > 64 * 1024**2 or ecarts["fd"] > 32


def verdict(duree, minutes, reprises, incidents):
    if duree < DUREE or minutes != MINUTES:
        return "incomplet"
    return "reussi" if not incidents and reprises == len(REPRISES) else "echec"
