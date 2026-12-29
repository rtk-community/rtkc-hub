#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contrôle de texte du serveur météo inclus dans le hub (Open-Meteo, service `open-meteo`).

    python3 -I scripts/meteo-serveur-local-check.py [dossier du dépôt]

Aucun réseau, aucun programme lancé : seulement la lecture de fichiers du dépôt.

  1. le service est derrière le seul profil `meteo-inclus`, que `.env.example` n'active pas : « docker compose up -d »
     n'en dépend jamais ; `deploy/serveur-meteo.sh` le lance, l'installation et la mise à jour l'appellent ; aucun
     autre service ne l'attend ;
  2. un seul service météo : ni synchronisation, ni nettoyage à part ;
  3. image publiée, épinglée par version et par empreinte (seule variable : HUB_METEO_IMAGE, pour une copie privée),
     et inscrite avec la même empreinte dans THIRD_PARTY.md ;
  4. aucun port publié ; lui seul est sur le réseau de sortie `meteo-sortie` ; le hub et lui seulement sont sur
     le réseau `meteo`, sans accès à internet ; données gardées dans le volume `open-meteo-cache` ;
  5. les données viennent du dépôt ouvert d'Open-Meteo, en https, et rien n'est téléchargé sans une lecture ;
  6. aucun modèle de Météo-France dans docker-compose.yml, .env.example, l'adresse d'origine du hub, les guides
     et l'essai manuel ; le modèle d'origine est `ecmwf_ifs025`, seul, partout ;
  7. .env.example dit comment refuser le serveur (HUB_METEO, vide d'origine) et qu'un ancien réglage est sans effet ;
  8. les guides disent « Il n'y a rien à installer », que la météo est éteinte d'origine, comment refuser le serveur,
     ce que voit l'hébergeur des données et où il est, le contact des 10 secondes, ce qui n'est pas mesuré, et
     « N'ajoutez pas un modèle de Météo-France. » ; ils ne parlent plus de l'ancien profil à activer et ne portent pas
     de note interne ;
  9. l'ECMWF est cité, dans la forme que ses conditions demandent : API du hub, Vigie, THIRD_PARTY.md et guides.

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
COMPOSE = 'docker-compose.yml'
ENV = '.env.example'
TIERS = 'THIRD_PARTY.md'
HUB = 'c/rtkc-hub/src/meteo_sources.h'
GUIDE, EXPLOITATION = 'docs/guides/installer-open-meteo.md', 'docs/exploitation/meteo-serveur-local.md'
API, VIGIE = 'c/rtkc-hub/src/routes_meteo_sources.c', 'c/rtkc-hub/vigie/coquille.js'
LANCEUR, INSTALLER, MAJ = 'deploy/serveur-meteo.sh', 'deploy/install.sh', 'deploy/update.sh'
ESSAI = 'c/rtkc-hub/tools/essai_meteo_serveur_local.py'
FICHIERS = (COMPOSE, ENV, TIERS, HUB, GUIDE, EXPLOITATION, API, VIGIE, LANCEUR, INSTALLER, MAJ, ESSAI)
SERVICE, PROFIL = 'open-meteo', 'meteo-inclus'
ECMWF_FR = 'données et produits du Centre européen pour les prévisions météorologiques à moyen terme (ECMWF)'
ECMWF_EN = 'Based on data and products of the European Centre for Medium-Range Weather Forecasts (ECMWF)'
IMAGE = re.compile(r'ghcr\.io/open-meteo/open-meteo:[0-9]+\.[0-9]+\.[0-9]+@(sha256:[0-9a-f]{64})')
DONNEES = 'https://openmeteo.s3.amazonaws.com/data/'
# Phrases cherchées sans tenir compte des retours à la ligne, des retraits ni du gras.
PHRASES = ("N'ajoutez pas un modèle de Météo-France.", 'à installer', "Aucune position n'est envoyée.",
           'une bande de latitude', "n'a pas été mesuré.", "Le conteneur", 'États-Unis', 'toutes les 10 secondes',
           '`HUB_METEO=off`', ECMWF_FR, 'https://apps.ecmwf.int/datasets/licences/general/')
NOTE_INTERNE = re.compile(r'd[ée]cision du propri[ée]taire|par le propri[ée]taire avant', re.I)
ANCIEN = re.compile(r'ajoute[rz] `?meteo`?|serveur Open-Meteo local|jamais un Raspberry', re.I)


def blocs(texte, section):
    """{nom: lignes} des entrées d'une section de premier niveau de docker-compose.yml, commentaires retirés."""
    dedans, nom, r = False, None, {}
    for ligne in texte.splitlines():
        if not ligne.strip() or ligne.lstrip().startswith('#'):
            continue
        if not ligne.startswith(' '):
            dedans, nom = ligne.rstrip() == section + ':', None
        elif dedans and re.match(r'  [A-Za-z0-9_.-]+:', ligne):
            nom = ligne.strip().split(':')[0]
            r[nom] = [ligne]
        elif dedans and nom:
            r[nom].append(ligne)
    return r


def sous_cles(lignes, cle):
    """Clés (« a: » ou « - a ») rangées sous `cle:` dans un service."""
    r, dedans = [], False
    for ligne in lignes[1:]:
        retrait = len(ligne) - len(ligne.lstrip())
        if retrait <= 4:
            dedans = ligne.strip().startswith(cle + ':')
            if dedans and '[' in ligne:
                r += [x.strip(' "\'') for x in ligne[ligne.index('[') + 1:ligne.index(']')].split(',')]
        elif dedans and retrait == 6:
            r.append(ligne.strip().lstrip('- ').split(':')[0].strip())
    return r


def controler(racine):
    """Rend la liste des défauts trouvés (vide : tout est conforme)."""
    defauts = []

    def lire(nom):
        try:
            return (racine / nom).read_text(encoding='utf-8')
        except OSError as e:
            defauts.append(f'{nom} : illisible ({e.strerror})')
            return ''

    def exiger(ok, quoi):
        if not ok:
            defauts.append(quoi)

    textes = {nom: lire(nom) for nom in FICHIERS}
    for nom in (COMPOSE, ENV, HUB, GUIDE, EXPLOITATION, ESSAI):
        for n, ligne in enumerate(textes[nom].splitlines(), 1):
            exiger(not INTERDIT.search(ligne), f'{nom}:{n} : nomme un modèle de Météo-France')

    services = blocs(textes[COMPOSE], 'services')
    om = services.get(SERVICE, [''])
    corps = '\n'.join(om)
    exiger(len(om) > 1, f'{COMPOSE} : service {SERVICE} absent')
    exiger(sous_cles(om, 'profiles') == [PROFIL], f'{COMPOSE} : {SERVICE} doit être derrière le seul profil {PROFIL}')
    exiger(f'--profile {PROFIL}' in textes[LANCEUR] and 'HUB_METEO' in textes[LANCEUR], f'{LANCEUR} : lance {SERVICE} d\'après HUB_METEO')
    for nom in (INSTALLER, MAJ):
        exiger(re.search(r'^\s*\. deploy/serveur-meteo\.sh; meteo_installer', textes[nom], re.M), f'{nom} : n\'appelle plus {LANCEUR}')
    exiger('ports:' not in corps, f'{COMPOSE} : {SERVICE} publie un port')
    exiger([s for s in services if s.startswith(SERVICE)] == [SERVICE], f'{COMPOSE} : un seul service météo attendu')
    attendent = [s for s, l in services.items() if SERVICE in sous_cles(l, 'depends_on')]
    exiger(not attendent, f'{COMPOSE} : {attendent} attend(ent) {SERVICE} (sans lui, le hub doit démarrer)')
    m = re.search(r'^    image: \$\{HUB_METEO_IMAGE:-(\S+)\}$', corps, re.M)
    image = IMAGE.fullmatch(m.group(1)) if m else None
    exiger(image, f'{COMPOSE} : image de {SERVICE} sans version ou sans empreinte ; vu {m.group(1) if m else "rien"}')
    exiger(image is None or image.group(1) in textes[TIERS], f'{TIERS} : empreinte de l\'image Open-Meteo absente ou différente')
    exiger(sorted(sous_cles(om, 'networks')) == ['meteo', 'meteo-sortie'], f'{COMPOSE} : réseaux de {SERVICE}')
    for reseau, voulus in (('meteo-sortie', [SERVICE]), ('meteo', ['backoffice', SERVICE])):
        vus = sorted(s for s, l in services.items() if reseau in sous_cles(l, 'networks'))
        exiger(vus == voulus, f'{COMPOSE} : réseau {reseau} : {voulus} attendu(s), vu {vus}')
    interne = '\n'.join(blocs(textes[COMPOSE], 'networks').get('meteo', []))
    exiger('internal: true' in interne, f'{COMPOSE} : le réseau meteo doit être interne')
    exiger('- open-meteo-cache:/app/data' in corps and 'open-meteo-cache' in blocs(textes[COMPOSE], 'volumes'),
           f'{COMPOSE} : volume open-meteo-cache')
    exiger(re.search(r'REMOTE_DATA_DIRECTORY: ' + re.escape(DONNEES) + '$', corps, re.M), f'{COMPOSE} : dépôt de données')
    exiger('REMOTE_DATA_PRELOAD_MAX_AGE_SECONDS: "0"' in corps, f'{COMPOSE} : téléchargement d\'avance non coupé')
    exiger('OPEN_METEO_' not in textes[COMPOSE], f'{COMPOSE} : une variable OPEN_METEO_… (rien à régler)')

    env = textes[ENV]
    exiger(not re.search(r'^#?\s*OPEN_METEO_\w+=', env, re.M), f'{ENV} : une variable OPEN_METEO_… à régler')
    exiger('COMPOSE_PROFILES=meteo' in env and 'sans effet' in env, f'{ENV} : ne dit plus qu\'un ancien réglage est sans effet')
    exiger(re.search(r'^HUB_METEO=$', env, re.M) and 'HUB_METEO=off' in env, f'{ENV} : ne dit plus comment refuser le serveur')
    exiger(not re.search(r'^COMPOSE_PROFILES=.*meteo', env, re.M), f'{ENV} : active un profil météo')

    # Chaînes C collées et retours à la ligne : la phrase est cherchée à plat.
    def a_plat(nom):
        return ' '.join(re.sub(r'"\s*\n\s*"', '', textes[nom]).split())
    for nom, phrase in ((API, ECMWF_EN), (VIGIE, ECMWF_FR), (TIERS, ECMWF_EN), (GUIDE, ECMWF_EN)):
        exiger(phrase in a_plat(nom).replace('**', ''), f'{nom} : mention de l\'ECMWF absente')

    hub = textes[HUB]
    exiger(f'"http://" MH_METEO_LOCAL_HOTE "/v1/forecast' in hub and f'MH_METEO_LOCAL_HOTE "{SERVICE}:8080"' in hub,
           f'{HUB} : adresse d\'origine du serveur inclus')
    exiger(re.findall(r'[?&]models=([^&"]*)', hub) == [MODELE], f'{HUB} : modèle d\'origine attendu : {MODELE}')

    for nom in (GUIDE, EXPLOITATION):
        plat = ' '.join(textes[nom].replace('**', '').split())
        for phrase in PHRASES:
            exiger(phrase in plat, f'{nom} : phrase absente « {phrase} »')
        exiger(re.search(r"Il n'y a rien à installer", plat), f'{nom} : ne dit plus qu\'il n\'y a rien à installer')
        exiger(re.search(r"météo (est|reste) éteinte (d'origine|dans le hub)", plat), f'{nom} : ne dit plus que la météo est éteinte d\'origine')
        exiger("n'ont pas été relues" not in plat, f'{nom} : conditions de l\'ECMWF dites non relues')
        exiger(not NOTE_INTERNE.search(plat), f'{nom} : note interne (décision ou action du propriétaire du projet)')
        exiger(not ANCIEN.search(plat), f'{nom} : parle encore d\'un serveur à installer')
    m = re.search(r"add_argument\('--modele', default='([^']*)'\)", textes[ESSAI])
    exiger(m and m.group(1) == MODELE, f'{ESSAI} : --modele d\'origine attendu {MODELE} ; vu {m.group(1) if m else "rien"}')
    return defauts


def auto_essai(racine):
    """Le contrôle doit refuser chaque copie fautive. Rend le nombre de fautes non vues."""
    tete = f'  {SERVICE}:\n'
    fautes = [
        ('serveur sans profil', COMPOSE, f'    profiles: [{PROFIL}]\n', ''),
        ('serveur derrière l\'ancien profil', COMPOSE, f'profiles: [{PROFIL}]', 'profiles: [meteo]'),
        ('profil activé dans .env.example', ENV, 'COMPOSE_PROFILES=\n', f'COMPOSE_PROFILES={PROFIL}\n'),
        ('serveur que la mise à jour ne lance plus', MAJ, 'meteo_installer', 'true'),
        ('serveur que l\'installation ne lance plus', INSTALLER, 'meteo_installer', 'true'),
        ('refus du serveur plus documenté', ENV, 'HUB_METEO=off', 'non'),
        ('téléchargement d\'avance permis', COMPOSE, '      REMOTE_DATA_PRELOAD_MAX_AGE_SECONDS: "0"\n', ''),
        ('ECMWF plus cité par l\'API', API, '(ECMWF)', ''),
        ('ECMWF plus cité par Vigie', VIGIE, '(ECMWF)', ''),
        ('ECMWF plus cité dans THIRD_PARTY.md', TIERS, 'Centre for Medium-Range', ''),
        ('guide qui dit la météo allumée d\'origine', GUIDE, "éteinte d'origine", "allumée d'origine"),
        ('contact des 10 secondes plus dit', EXPLOITATION, 'toutes les 10 secondes', 'parfois'),
        ('port publié', COMPOSE, tete, tete + '    ports: ["8080:8080"]\n'),
        ('image sans empreinte', COMPOSE, re.compile(r'(open-meteo/open-meteo:[0-9.]+)@sha256:[0-9a-f]{64}'), r'\1'),
        ('image changée sans l\'inventaire', COMPOSE, re.compile(r'(open-meteo:[0-9.]+@sha256:)[0-9a-f]{8}'), r'\g<1>00000000'),
        ('service de synchronisation revenu', COMPOSE, tete, f'  {SERVICE}-sync:\n    image: x\n' + tete),
        ('hub qui attend le serveur météo', COMPOSE, '      caster: { condition: service_started }\n',
         f'      caster: {{ condition: service_started }}\n      {SERVICE}: {{ condition: service_started }}\n'),
        ('réseau du hub ouvert sur internet', COMPOSE, '  meteo:\n    internal: true\n', '  meteo:\n'),
        ('dépôt de données sans https', COMPOSE, DONNEES, DONNEES.replace('https', 'http')),
        ('modèle de Météo-France dans l\'adresse du hub', HUB, 'models=' + MODELE, 'models=meteofrance_arome_france0025'),
        ('autre modèle d\'origine', HUB, 'models=' + MODELE, 'models=icon_d2'),
        ('réglage revenu dans .env.example', ENV, '# Serveur météo Open-Meteo', '# OPEN_METEO_MODELS=x\n# Serveur météo Open-Meteo'),
        ('ancien réglage plus mentionné', ENV, 'sans effet', 'refusé'),
        ('phrase sur Météo-France retirée du guide', GUIDE, PHRASES[0], ''),
        ('phrase sur Météo-France retirée de la page d\'exploitation', EXPLOITATION, PHRASES[0], ''),
        ('hébergeur des données plus mentionné', GUIDE, 'une bande de latitude', 'rien'),
        ('mesure de la maille affirmée', EXPLOITATION, "n'a pas été mesuré.", 'est négligeable.'),
        ('guide qui demande de nouveau d\'activer', GUIDE, '## À quoi ça sert', 'Ajoutez `meteo` à la ligne.\n\n## À quoi ça sert'),
        ('note interne revenue', EXPLOITATION, '## 1. Ce qui tourne', 'Décision du propriétaire du jour.\n\n## 1. Ce qui tourne'),
        ('essai manuel revenu à un modèle de Météo-France', ESSAI, "default='" + MODELE + "'",
         "default='meteofrance_arome_france0025'"),
    ]
    manques = 0
    for quoi, nom, avant, apres in fautes:
        with tempfile.TemporaryDirectory() as d:
            copie = Path(d)
            for f in FICHIERS:
                (copie / f).parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(racine / f, copie / f)
            texte = (copie / nom).read_text(encoding='utf-8')
            # Partout dans le fichier : une phrase écrite deux fois ne doit pas cacher la faute.
            change = texte.replace(avant, apres) if isinstance(avant, str) else avant.sub(apres, texte)
            if change == texte:
                print(f'  ÉCHEC auto-essai « {quoi} » : texte à remplacer absent de {nom}')
                manques += 1
                continue
            (copie / nom).write_text(change, encoding='utf-8')
            if controler(copie):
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
    print(f'meteo-serveur-local-check : OK (serveur inclus, météo éteinte d\'origine ; modèle {MODELE}'
          + (f' ; {total} fautes refusées sur {total}' if total else '') + ')')
    return 0


if __name__ == '__main__':
    sys.exit(main())
