#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contrôle de texte du serveur météo local (Open-Meteo installé à côté du hub).

    python3 -I scripts/meteo-serveur-local-check.py [dossier du dépôt]

Aucun réseau, aucun programme lancé : seulement la lecture de fichiers du dépôt.

Règle contrôlée : le serveur local ne télécharge et ne propose aucun modèle de Météo-France.
  1. `docker-compose.yml` et `.env.example` ne nomment aucun modèle de Météo-France ;
  2. le modèle téléchargé d'origine (`OPEN_METEO_MODELS`) est `ecmwf_ifs025`, et lui seul, dans
     `docker-compose.yml` comme dans l'exemple de `.env.example` ;
  3. les deux guides ne nomment aucun modèle de Météo-France, et chaque adresse d'exemple qui
     vise le serveur local demande `models=ecmwf_ifs025` ;
  4. les deux guides portent la phrase « N'ajoutez pas un modèle de Météo-France. » ;
  5. l'essai manuel contre un vrai serveur local (`essai_meteo_serveur_local.py`) ne prend plus
     un modèle de Météo-France d'origine ;
  6. les deux guides disent que l'effet de la maille plus grossière n'a pas été mesuré (ils ne
     l'affirment pas suffisante) ;
  7. la page d'exploitation dit qu'une adresse restée sur l'ancien modèle n'est pas signalée
     d'origine par le hub ;
  8. les deux guides ne portent pas de note interne (« décision du propriétaire ») ;
  9. la page d'exploitation nomme la page de Vigie où Open-Meteo se règle (« Réseau › Météo et
     ionosphère ») et ne dit plus que Vigie n'a pas de carte pour ce réglage ;
 10. les deux guides disent la même chose de cette page : elle « ne propose pas encore le choix
     « serveur local » » (le réglage se fait par l'API).

`--auto-essai` : le contrôle se vérifie lui-même sur des copies fautives (il doit les refuser).
"""
import re
import shutil
import sys
import tempfile
from pathlib import Path

MODELE = 'ecmwf_ifs025'
# Noms de modèles de Météo-France dans la liste d'Open-Meteo : tous commencent par « meteofrance »
# (ou, dans les anciennes listes, par le nom du modèle seul).
INTERDIT = re.compile(r'meteo[-_]?france_|meteofrance|\barome_|\barpege_', re.I)
PHRASE = "N'ajoutez pas un modèle de Météo-France."
COMPOSE = 'docker-compose.yml'
ENV = '.env.example'
GUIDES = ('docs/guides/installer-open-meteo.md', 'docs/exploitation/meteo-serveur-local.md')
ESSAI = 'c/rtkc-hub/tools/essai_meteo_serveur_local.py'
# Phrases cherchées sans tenir compte des retours à la ligne ni des retraits du texte.
MAILLE = ("Ce que cette maille change pour la pression, la température et l'humidité d'une case "
          "n'a pas été mesuré.")
MAILLE_AFFIRMEE = re.compile(r"\b(?:elle|cela) suffit\b", re.I)
SANS_SIGNAL = "Le hub ne signale pas d'origine une adresse restée sur l'ancien modèle."
NOTE_INTERNE = re.compile(r'd[ée]cision du propri[ée]taire|par le propri[ée]taire avant', re.I)
PAGE_VIGIE = 'Réseau › Météo et ionosphère'
SANS_CHOIX = 'ne propose pas encore le choix « serveur local »'
SANS_CARTE = re.compile(r"n'a pas encore de carte pour ce réglage", re.I)
# Une adresse d'exemple du serveur local : hôte du réseau Docker, ou la machine elle-même.
ADRESSE_LOCALE = re.compile(r'http://(?:open-meteo|127\.0\.0\.1):8080/v1/forecast\?[^\s"\'`|)]*')


def controler(racine):
    """Rend la liste des défauts trouvés (vide : tout est conforme)."""
    defauts = []

    def lire(nom):
        try:
            return (racine / nom).read_text(encoding='utf-8')
        except OSError as e:
            defauts.append(f'{nom} : illisible ({e.strerror})')
            return ''

    def sans_interdit(nom, texte):
        for n, ligne in enumerate(texte.splitlines(), 1):
            if INTERDIT.search(ligne):
                defauts.append(f'{nom}:{n} : nomme un modèle de Météo-France')

    compose = lire(COMPOSE)
    sans_interdit(COMPOSE, compose)
    origines = re.findall(r'\$\{OPEN_METEO_MODELS:-([^}]*)\}', compose)
    if origines != [MODELE]:
        defauts.append(f'{COMPOSE} : OPEN_METEO_MODELS d\'origine attendu une fois, égal à {MODELE} ; vu {origines}')

    env = lire(ENV)
    sans_interdit(ENV, env)
    exemples = re.findall(r'^#?\s*OPEN_METEO_MODELS=(.*)$', env, re.M)
    if exemples != [MODELE]:
        defauts.append(f'{ENV} : exemple OPEN_METEO_MODELS attendu une fois, égal à {MODELE} ; vu {exemples}')

    adresses = [(ENV, a) for a in ADRESSE_LOCALE.findall(env)]
    for nom in GUIDES:
        texte = lire(nom)
        sans_interdit(nom, texte)
        if PHRASE not in texte:
            defauts.append(f'{nom} : phrase absente « {PHRASE} »')
        plat = ' '.join(texte.split())
        if MAILLE not in plat:
            defauts.append(f'{nom} : phrase absente « {MAILLE} »')
        if MAILLE_AFFIRMEE.search(plat):
            defauts.append(f'{nom} : affirme que la maille suffit, sans mesure')
        if nom == GUIDES[1] and SANS_SIGNAL not in plat:
            defauts.append(f'{nom} : phrase absente « {SANS_SIGNAL} »')
        if nom == GUIDES[1] and PAGE_VIGIE not in plat:
            defauts.append(f'{nom} : ne nomme pas la page de Vigie « {PAGE_VIGIE} »')
        if nom == GUIDES[1] and SANS_CARTE.search(plat):
            defauts.append(f'{nom} : dit que Vigie n\'a pas de carte pour ce réglage (la page « {PAGE_VIGIE} » existe)')
        if SANS_CHOIX not in plat:
            defauts.append(f'{nom} : phrase absente « {SANS_CHOIX} »')
        if NOTE_INTERNE.search(plat):
            defauts.append(f'{nom} : note interne (décision ou action du propriétaire du projet)')
        adresses += [(nom, a) for a in ADRESSE_LOCALE.findall(texte)]
    complets = 0
    for nom, a in adresses:
        m = re.search(r'[?&]models=([^&]*)', a)
        if m is None:
            # Adresse abrégée (« …/v1/forecast?… ») ou exemple volontaire sans modèle : rien à contrôler.
            continue
        complets += 1
        if m.group(1) != MODELE:
            defauts.append(f'{nom} : adresse du serveur local avec models={m.group(1)} (attendu {MODELE})')
    if complets < 3:
        defauts.append(f'adresses d\'exemple du serveur local avec models= : {complets} vue(s), 3 attendues au moins '
                       f'({ENV} et les deux guides)')

    essai = lire(ESSAI)
    sans_interdit(ESSAI, essai)
    m = re.search(r"add_argument\('--modele', default='([^']*)'\)", essai)
    if m is None or m.group(1) != MODELE:
        defauts.append(f'{ESSAI} : --modele d\'origine attendu {MODELE} ; vu {m.group(1) if m else "rien"}')
    return defauts


def auto_essai(racine):
    """Le contrôle doit refuser chaque copie fautive. Rend le nombre de fautes non vues."""
    fautes = [
        ('modèle de Météo-France ajouté au téléchargement d\'origine', COMPOSE,
         '${OPEN_METEO_MODELS:-' + MODELE + '}', '${OPEN_METEO_MODELS:-meteofrance_arome_france0025,' + MODELE + '}'),
        ('autre modèle d\'origine', COMPOSE, '${OPEN_METEO_MODELS:-' + MODELE + '}', '${OPEN_METEO_MODELS:-icon_d2}'),
        ('exemple de .env avec un modèle de Météo-France', ENV,
         'OPEN_METEO_MODELS=' + MODELE, 'OPEN_METEO_MODELS=meteofrance_arpege_europe,' + MODELE),
        ('adresse du guide avec un modèle de Météo-France', GUIDES[0],
         'models=' + MODELE, 'models=meteofrance_arome_france0025'),
        ('adresse de la page d\'exploitation avec un autre modèle', GUIDES[1], 'models=' + MODELE, 'models=icon_d2'),
        ('phrase retirée du guide', GUIDES[0], PHRASE, ''),
        ('phrase retirée de la page d\'exploitation', GUIDES[1], PHRASE, ''),
        ('essai manuel revenu à un modèle de Météo-France', ESSAI,
         "default='" + MODELE + "'", "default='meteofrance_arome_france0025'"),
        ('maille dite suffisante dans le guide', GUIDES[0], "n'a pas été mesuré. Ce n'est pas une mesure",
         "n'a pas été mesuré. Cela suffit ; ce n'est pas une mesure"),
        ('phrase « non mesuré » retirée de la page d\'exploitation', GUIDES[1], "d'une case n'a pas été mesuré.",
         "d'une case."),
        ('silence du hub non dit dans la page d\'exploitation', GUIDES[1], "Le hub ne signale pas d'origine",
         "Le hub signale"),
        ('note interne revenue dans la page d\'exploitation', GUIDES[1], 'Le hub s\'installe toujours',
         'Décision du propriétaire du 18/12/2026 : le hub s\'installe toujours'),
        ('page de Vigie non nommée dans la page d\'exploitation', GUIDES[1], PAGE_VIGIE, 'Système › Données'),
        ('page d\'exploitation qui dit de nouveau que Vigie n\'a pas de carte', GUIDES[1],
         'Vigie a une page pour Open-Meteo', "L'écran Vigie n'a pas encore de carte pour ce réglage"),
        ('page d\'exploitation qui ne dit plus comme le guide ce que la page de Vigie ne propose pas', GUIDES[1],
         'elle ne propose pas encore le choix « serveur local » : ce', "le réglage du serveur local n'y a pas été essayé : ce"),
        ('guide qui ne dit plus que la page de Vigie ne propose pas le choix « serveur local »', GUIDES[0],
         SANS_CHOIX, 'propose le choix « serveur local »'),
    ]
    manques = 0
    for quoi, nom, avant, apres in fautes:
        with tempfile.TemporaryDirectory() as d:
            copie = Path(d)
            for f in (COMPOSE, ENV, *GUIDES, ESSAI):
                (copie / f).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(racine / f, copie / f)
            texte = (copie / nom).read_text(encoding='utf-8')
            if avant not in texte:
                print(f'  ÉCHEC auto-essai « {quoi} » : texte à remplacer absent de {nom}')
                manques += 1
                continue
            # Partout dans le fichier : la phrase est écrite plusieurs fois, une seule suffit au contrôle.
            (copie / nom).write_text(texte.replace(avant, apres), encoding='utf-8')
            vu = controler(copie)
            if vu:
                print(f'  ok   faute refusée : {quoi}')
            else:
                print(f'  ÉCHEC faute non vue : {quoi}')
                manques += 1
    return manques, len(fautes)


def main():
    args = [a for a in sys.argv[1:] if a != '--auto-essai']
    racine = Path(args[0]) if args else Path(__file__).resolve().parent.parent
    defauts = controler(racine)
    for d in defauts:
        print(f'  ÉCHEC {d}')
    manques, total = (0, 0)
    if '--auto-essai' in sys.argv[1:] and not defauts:
        manques, total = auto_essai(racine)
    if defauts or manques:
        print(f'meteo-serveur-local-check : {len(defauts)} défaut(s), {manques} faute(s) non vue(s)')
        return 1
    print(f'meteo-serveur-local-check : OK (aucun modèle de Météo-France ; modèle d\'origine {MODELE}'
          + (f' ; {total} fautes refusées sur {total}' if total else '') + ')')
    return 0


if __name__ == '__main__':
    sys.exit(main())
