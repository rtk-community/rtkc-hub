#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Contrôle indépendant des vecteurs MSM7 -> MSM4 (tests/donnees/msm7-msm4.txt) par pyrtcm
(décodeur RTCM libre, BSD-3 ; outil d'essai seulement, rien n'en est repris dans le C).

    python3 tests/msm_pyrtcm.py      # pyrtcm installé (pip install pyrtcm)

Pour chaque paire convertie : les deux trames se décodent (CRC juste), le MSM4 a le type MSM7 - 3,
la même station, la même époque, les mêmes satellites, signaux et cellules, les mêmes distances
grossières ; chaque pseudo-distance, phase et C/N0 du MSM4 est la valeur MSM7 arrondie au pas
MSM4 (écart d'au plus un demi-pas), sauf quand la valeur arrondie sort du champ MSM4 (contrat
rtcm-filtre.md § 3.3) ; le demi-cycle est le même. Non joué par `make test` : pyrtcm n'est pas
une dépendance du dépôt.
"""
import pathlib
import sys

from pyrtcm import RTCMReader

ICI = pathlib.Path(__file__).resolve().parent
PAS = {"DF400": 2 ** -24, "DF401": 2 ** -29, "DF403": 1.0}
SOURCE = {"DF400": ("DF405", 2 ** -29), "DF401": ("DF406", 2 ** -31), "DF403": ("DF408", 2 ** -4)}
BORNE = {"DF400": 2 ** -24 * 16383, "DF401": 2 ** -29 * 2097151, "DF403": 63}


def main():
    paires = convertis = valeurs = hors = 0
    for ligne in (ICI / "donnees" / "msm7-msm4.txt").read_text().splitlines():
        if ligne.startswith("#") or not ligne.strip():
            continue
        e, s = ligne.split()
        paires += 1
        if s == "-":
            continue
        a = RTCMReader.parse(bytes.fromhex(e))
        b = RTCMReader.parse(bytes.fromhex(s))
        assert int(b.identity) == int(a.identity) - 3, (a.identity, b.identity)
        # Tout champ du MSM4 autre que les mesures fines existe dans le MSM7 avec la même valeur
        # (en-tête, masques, satellites, cellules, distances grossières, demi-cycle).
        for n in vars(b):
            if n.startswith("_") or n == "DF002" or n.split("_")[0] in ("DF400", "DF401", "DF402", "DF403"):
                continue
            assert getattr(a, n) == getattr(b, n), n
        for k in range(1, a.NCell + 1):
            assert getattr(a, "DF420_%02d" % k) == getattr(b, "DF420_%02d" % k)
            for champ, (orig, _) in SOURCE.items():
                x = getattr(a, "%s_%02d" % (orig, k))
                y = getattr(b, "%s_%02d" % (champ, k))
                valeurs += 1
                if abs(x) + PAS[champ] / 2 > BORNE[champ] or x == -2 ** -10 * (1 if champ == "DF400" else 4):
                    hors += 1  # hors du champ MSM4, ou valeur « invalide » : rtcm-filtre.md § 3.3
                    continue
                assert abs(x - y) <= PAS[champ] / 2 + 1e-12, (champ, k, x, y)
        convertis += 1
    print("pyrtcm : %d paires, %d converties vérifiées, %d valeurs comparées (%d aux bornes, non comparées)"
          % (paires, convertis, valeurs, hors))
    return 0


if __name__ == "__main__":
    sys.exit(main())
