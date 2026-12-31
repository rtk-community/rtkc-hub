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
# Profil nominal de ce banc isolé, une époque GPS par seconde et par rover.
# 99,99 % sur toute la durée donne un plafond de 60 absences, arrondi vers le bas.
# Le plafond ne donne aucun crédit hors des coupures délibérées.
ABSENTES_MAX = DUREE // 10_000
HORS_ROTATION_MAX = 0
REPRISE_MAX_S = 5
TROU_MAX_S = 5
AGE_MAX_MS = 2000
MIN_ROVER = 55
MIN_QC = 40
RETARD_MAX_S = 2
LIBRE_MIN = 1024**3
RSS_MAX = 64 * 1024**2
FD_MAX = 32


def criteres():
    return dict(duree_s=DUREE, minutes=MINUTES, rotations_minutes=list(REPRISES),
                absentes_max=ABSENTES_MAX, hors_rotation_max=HORS_ROTATION_MAX,
                reprise_max_s=REPRISE_MAX_S, trou_max_s=TROU_MAX_S, age_max_ms=AGE_MAX_MS,
                epochs_rover_min=MIN_ROVER, epochs_qc_min=MIN_QC, retard_max_s=RETARD_MAX_S,
                libre_min_octets=LIBRE_MIN, derive_rss_max_octets=RSS_MAX, derive_fd_max=FD_MAX)


def delta_ms(fin, debut):
    return (fin - debut + SEMAINE_MS // 2) % SEMAINE_MS - SEMAINE_MS // 2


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
        self.premiere_correction_s = None
        self.tow = None
        self.trames = self.crc = self.trou = 0
        self.ages = []
        self.rotation = self.retour = None
        self.lacunes = 0

    def depuis_fermeture(self, minute, instant, gps_ms):
        if self.tow is None or self.rotation is not None:
            raise RuntimeError("rotation sans référence ou reprise précédente manquante")
        self.tampon.clear()
        self.rotation = (minute, instant, gps_ms)
        self.retour = None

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
            # Compter uniquement les secondes GPS sautées, y compris au changement
            # de minute ou de semaine. Un bloc peut contenir plusieurs observations.
            saut = 0 if self.tow is None else max(0, delta_ms(tow, self.tow) // 1000 - 1)
            self.lacunes += saut
            if self.rotation is not None:
                minute, depart, debut_gps = self.rotation
                delai = maintenant - depart
                # Ne pas imputer à la rotation un trou commencé avant la fermeture.
                pendant = max(0, delta_ms(tow, debut_gps) // 1000)
                self.retour = dict(minute=minute, delai_s=delai,
                                   absentes=min(saut, pendant, max(0, math.ceil(delai))))
                self.rotation = None
            if self.tow is None:
                # Le temps zéro commun aux rovers reste la référence avant toute réception.
                self.premiere_correction_s = maintenant - self.dernier
            self.tow = tow
            self.trou = max(self.trou, maintenant - self.dernier)
            self.dernier = maintenant
            age = delta_ms(gps_ms, tow)
            self.ages.append(abs(age))

    def relever(self, maintenant):
        n = len(self.ages)
        resultat = dict(trames=self.trames, crc=self.crc, epoques=n,
                        trou_s=round(max(self.trou, maintenant - self.dernier), 3),
                        age_max_ms=max(self.ages, default=None),
                        p99_ms=sorted(self.ages)[math.ceil(.99 * n) - 1] if n else None)
        self.trames = self.crc = self.trou = 0
        self.ages = []
        return resultat


def alertes(rovers, qc):
    erreurs = []
    for mp in ROVERS:
        r = rovers.get(mp)
        if (not r or r["crc"] or r["epoques"] < MIN_ROVER or r["trou_s"] > TROU_MAX_S
                or r["p99_ms"] is None or r["p99_ms"] > AGE_MAX_MS
                or (r.get("age_max_ms") or 0) > AGE_MAX_MS):
            erreurs.append("flux " + mp)
    for mp in BASES:
        q = qc.get(mp)
        if not q or q["epoques"] < MIN_QC or q["crc"]:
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
    return ecarts, ecarts["rss_octets"] > RSS_MAX or ecarts["fd"] > FD_MAX


def compter_absentes(bilan):
    """Les minutes non observées ne deviennent jamais des pertes fictives."""
    attendues = bilan["minutes"] * 60
    bilan["attendues_par_rover"] = attendues
    bilan["absentes"] = {mp: max(0, attendues - bilan["epoques"][mp]) for mp in ROVERS}
    tourne = sum(r["absentes"] for r in bilan["rotations"] if r["delai_s"] <= REPRISE_MAX_S)
    bilan["absentes_rotation"] = {mp: tourne if mp == "END2" else 0 for mp in ROVERS}
    # Un excédent en bord de fenêtre ne doit pas masquer un saut GPS à l'intérieur.
    bilan["absentes_hors_rotation"] = {
        mp: max(0, max(bilan["absentes"][mp], bilan["lacunes_gps"][mp]) - bilan["absentes_rotation"][mp])
        for mp in ROVERS
    }


def verdict(duree, minutes, reprises, incidents, absentes):
    if duree < DUREE or minutes != MINUTES or set(absentes) != set(ROVERS):
        return "incomplet"
    if any(type(n) is not int or n < 0 or n > ABSENTES_MAX for n in absentes.values()):
        return "echec"
    return "reussi" if not incidents and reprises == len(REPRISES) else "echec"


def conclure(bilan):
    """Appliquer le plafond hebdomadaire ET le critère local, plus strict."""
    compter_absentes(bilan)
    anomalies = []
    for mp in ROVERS:
        if bilan["absentes"][mp] > ABSENTES_MAX:
            anomalies.append("plafond hebdomadaire dépassé " + mp)
        if bilan["absentes_hors_rotation"][mp] > HORS_ROTATION_MAX:
            anomalies.append("corrections absentes hors rotation " + mp)
    if [r["minute"] for r in bilan["rotations"]] != list(REPRISES):
        anomalies.append("calendrier des rotations incomplet")
    if any(not 0 <= r["delai_s"] <= REPRISE_MAX_S or not 0 <= r["absentes"] <= math.ceil(r["delai_s"])
           for r in bilan["rotations"]):
        anomalies.append("reprise hors limites")
    bilan["anomalies_continuite"] = anomalies
    bilan["etat"] = verdict(bilan["duree_s"], bilan["minutes"], bilan["reprises"],
                            bilan["incidents"] + len(anomalies), bilan["absentes"])
