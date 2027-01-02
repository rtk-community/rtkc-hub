# SPDX-License-Identifier: AGPL-3.0-or-later
"""Attendus propres au C, appliqués après contrôle intégral des témoins historiques."""
import struct


def couverture(corpus, entete, total, ecartes, contrats):
    """Les deux lectures du moteur ne doivent jamais perdre un cas de plus."""
    if corpus == "corpus":
        bilan = (296880, {}, {"encode_ssr_igs": 66, "encode_ssr_igs_split": 66,
                              "decode_ssr": 19, "decode_igs_ssr_header": 93})
    elif corpus == "corpus-engine":
        if entete:
            bilan = (298609, {"st_feed": 2}, {"rinexqc": 120})
        else:
            bilan = (296569, {"cb_combine": 691, "sim_world": 256, "ssr_stream": 1093, "st_feed": 2},
                     {"rinexqc": 120})
    else:
        raise ValueError(f"Corpus inconnu : {corpus}")
    obtenu = total, dict(ecartes), dict(contrats)
    if obtenu != bilan:
        raise SystemExit(f"ÉCART de couverture {corpus} : {obtenu}, attendu {bilan}")


def texte(message):
    return "x" + message.encode().hex()


def refus_igs(nom, entree, sortie):
    # b7e8fa59, test_ssr_igs.c : 7 est réservé à une extension et
    # la dernière seconde de la semaine porte le numéro 604799.
    if nom in ("decode_ssr", "decode_igs_ssr_header"):
        b = bytes.fromhex(entree[1:])
        if len(b) >= 6 and int.from_bytes(b[:2], "big") >> 4 == 4076:
            version = b[1] >> 1 & 7
            epoque = int.from_bytes(b[2:6], "big") >> 5 & 0xfffff
            if version == 7 or epoque >= 604800:
                return "~"
        return sortie
    champs = entree.split(maxsplit=15)
    igs, version, _, constellation, epoque = map(int, champs[:5])
    # Le type d'une constellation non prise en charge est déjà refusé
    # avant le contrôle d'en-tête. Le VTEC (7) est indépendant du système.
    if champs[14] != "7" and not 0 <= constellation <= 5:
        return sortie
    if igs and version == 7:
        champ, valeur = "version IGS SSR", version
    elif epoque >= 604800:
        champ, valeur = "époque", epoque
    else:
        return sortie
    nombre = "f" + struct.pack(">d", valeur).hex()
    erreur = f"E 1 {texte(champ)} {nombre} 0 0 0 0 ~ " + texte(f"champ « {champ} » hors plage : {valeur}")
    return erreur if nom == "encode_ssr_igs" else f"0 0 {erreur} x 1"


def historique_pgm(entree, sortie):
    # 068580a6, essai_rinex_pgm.py : en RINEX 4, la deuxième ligne ouvre
    # l'historique PGM. Une répétition doit prolonger cette suite sans trou.
    lignes = bytes.fromhex(entree[1:]).splitlines()
    if not lignes or lignes[0][60:80].rstrip() != b"RINEX VERSION / TYPE":
        return sortie
    try:
        version = float(lignes[0][:9])
    except ValueError:
        return sortie
    if not 4 <= version < 5:
        return sortie
    ajouts = []
    vu = precedent = False
    for i, ligne in enumerate(lignes[1:], 2):
        label = ligne[60:80].rstrip()
        pgm = label == b"PGM / RUN BY / DATE"
        if i == 2 and not pgm:
            ajouts.append((i, "la deuxième ligne doit être PGM / RUN BY / DATE"))
        if pgm and vu and not precedent:
            ajouts.append((i, "les lignes PGM / RUN BY / DATE supplémentaires doivent suivre la deuxième ligne"))
        if label == b"END OF HEADER":
            break
        vu |= pgm
        precedent = pgm
    if not ajouts:
        return sortie
    # Format de h_rinexqc.c : passer les systèmes et leurs types d'observations.
    mots = sortie.split()
    p = 11 + int(mots[10])
    systemes = int(mots[p])
    p += 1
    for _ in range(systemes):
        p += 2 + int(mots[p + 1])
    debut = p + 3
    fin = debut + 3 * int(mots[p + 2])
    constats = [mots[j:j + 3] for j in range(debut, fin, 3)]
    for numero, message in ajouts:
        # L'erreur de longueur, si présente, précède celle de l'étiquette.
        index = 0
        for _, ligne, motif in constats:
            if not 0 < int(ligne) < numero and not (
                    int(ligne) == numero and motif.startswith(texte("en-tête : ligne de "))):
                break
            index += 1
        constats.insert(index, ["0", str(numero), texte(message)])
    mots[p] = str(int(mots[p]) + len(ajouts))
    mots[p + 2] = str(min(len(constats), 50))  # GE_MAX_FINDINGS
    mots[debut:fin] = [v for constat in constats[:50] for v in constat]
    return " ".join(mots)


def attendu(nom, entree, sortie):
    if nom == "rinexqc":
        return historique_pgm(entree, sortie)
    if nom in ("decode_ssr", "decode_igs_ssr_header", "encode_ssr_igs", "encode_ssr_igs_split"):
        return refus_igs(nom, entree, sortie)
    return sortie
