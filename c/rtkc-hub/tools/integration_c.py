# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exécution du contrat du Hub C. Aucune lecture des sources ou des relevés Rust."""

from collections import Counter
import json
from pathlib import Path
import traceback

import banc
import verif_cadre as cadre
import verif_essais as essais


# Numéros des contrôles dans chaque fonction. Les vérifications du client Station
# ont leur propre banc et ne doivent pas être simulées par une réponse du Hub.
CONTRATS = {
    'audit_exterieur': {
        'f01': 4, 'f04': 3, 'f02': 11, 'f05': 2, 'f06_forge': 5,
        'f06_ordinaire': 6, 'f11': 3,
    },
    'securite_comptes': {
        'verrouillage': 9, 'changer_mdp': 9, 'reinit_locale': 7, 'lien_unique': 7,
        'oubli': 12, 'alertes': 7, 'session_navigateur': 11, 'sessions_listees': 19,
    },
    'liaison_station': {
        'admin_8443': 9, 'garde_dev': 3, 'ac_etrangere': 12, 'certificat_renouvele': 7,
        'appairage_complet': 39, 'appairage_refuse': 11, 'annulation': 24, 'rejeux': 17,
        'base_sans_flux': 4, 'appairage_auto': 50, 'annonce_du_hub': 10,
        'trois_recepteurs': 37, 'plusieurs_recepteurs': 27,
    },
    'complement': {'pairs_projetes': 3, 'lectures_longues': 5, 'grosse_version': 4},
}

CLIENT_STATION = {
    'ac_etrangere': {4, 6, 7, 8, 11, 12},
    'appairage_complet': {39},
    'base_sans_flux': {4},
    'annonce_du_hub': {6, 7, 8, 9},
    'trois_recepteurs': {1, 2, 19, 20, 21, 22, 23, 24, 25},
}

AIDES = {
    'securite_comptes': ('cookie#1', 'cookie#2', 'token#1'),
    'liaison_station': ('open_reveal#1', 'open_reveal#2', 'pending#1', 'poll#1'),
}


def controle(e, fonction):
    """Les répétitions comptent toutes, même si une seule est fausse."""
    cles = Counter(cle for cle, *_ in e.verifs)
    numeros = set(range(1, CONTRATS[e.fichier][fonction] + 1))
    numeros -= CLIENT_STATION.get(fonction, set())
    attends = {e.cle(f'#{k}') for k in numeros}
    auxiliaires = {e.cle(k) for k in AIDES.get(e.fichier, ())}
    erreurs = list(e.defauts)
    for cle, ok, quoi, _ in e.verifs:
        if not ok:
            erreurs.append(f'{cle} : {quoi}')
    for cle in sorted(attends - cles.keys()):
        erreurs.append(f'{cle} : contrôle absent')
    for cle in sorted(cles.keys() - attends - auxiliaires):
        erreurs.append(f'{cle} : contrôle non répertorié')
    return cles, erreurs


def programme(filtres):
    registre = {(g, f) for g, noms in CONTRATS.items() for f in noms}
    presents = [(g, f.__name__) for g, _, f in essais.ESSAIS]
    noms = {f'{g}::{nom}' for g, nom, _ in essais.ESSAIS}
    if set(presents) != registre or len(presents) != len(noms) or len(noms) != 31:
        raise SystemExit('Registre d’intégration incomplet ou dupliqué')
    choix = [x for x in essais.ESSAIS if not filtres or any(v in f'{x[0]}::{x[1]}' for v in filtres)]
    for v in filtres:
        if not v or not any(v in nom for nom in noms):
            raise SystemExit(f'Scénario inconnu : {v!r}')
    return choix


def rejouer(args, rapport=None):
    selection = programme(args.essais)
    sortie = cadre.BUILD / 'verif-integration'
    sortie.mkdir(parents=True, exist_ok=True)
    rep = rapport or sortie / 'resultat-c.json'
    rep.unlink(missing_ok=True)
    args.c = str(Path(args.c).resolve(strict=True))
    if not banc.poller_c(args):
        raise SystemExit('Le pilote C exige le programme de suivi')
    comptage, resultats = Counter(), []
    pil = cadre.ouvrir(args, essais.REGLES_BASES)
    try:
        if not pil.ipv6:
            raise SystemExit('IPv6 indisponible dans le réseau jetable, contrat incomplet')
        for groupe, nom, fonction in selection:
            pil.n_essai += 1
            e = cadre.Essai(pil, 'c', groupe, nom)
            try:
                fonction(e)
            except Exception:
                e.defauts.append('scénario interrompu : ' + traceback.format_exc(limit=6))
            finally:
                e.terminer()
            cles, erreurs = controle(e, fonction.__name__)
            comptage.update(cles)
            cas = f'{groupe}::{nom}'
            print(f'{cas} : {len(e.verifs)} vérifications, {len(erreurs)} défaut(s)', flush=True)
            # Aucun corps de réponse ou contenu des bases dans le compte rendu public.
            for erreur in erreurs:
                print('ÉCHEC', erreur)
            resultats.append(dict(cas=cas, controles=cles, defauts=len(erreurs)))
    finally:
        cadre.fermer(pil)
    manques = []
    if not args.essais:
        for groupe, aides in AIDES.items():
            manques.extend(f'{groupe}::{a}' for a in aides if not comptage[f'{groupe}::{a}'])
    for cle in manques:
        print('ÉCHEC', cle, 'absent')
    erreurs = sum(x['defauts'] for x in resultats) + len(manques)
    rep.write_text(json.dumps(dict(scenarios=resultats, aides_absentes=manques),
                              indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
    print(f'Hub C seul : {len(resultats)} scénarios, {sum(comptage.values())} vérifications, {erreurs} défaut(s)')
    return int(bool(erreurs))
