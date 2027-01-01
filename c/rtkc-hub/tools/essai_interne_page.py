#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Page « Alertes › À faire » (vigie/a-faire.js, docs/hub-c/ia-interne.md) : ses textes et ses liens.

  - chaque sorte d'alerte de src/interne_regles.c a un titre en français et en anglais ;
  - chaque lien mène quelque part : passage du manuel français ET anglais, page Vigie, fiche d'incident ; le
    chapitre s'appelle dans le manuel comme sur la page ;
  - chaque sorte d'alerte a son premier geste, dans les deux langues ;
  - la liste des fiches servies par le hub (src/routes_help.c) est celle de docs/exploitation/incidents ;
  - chaque code de la réponse (familles, classes, ordre, « pas pu voir ») a sa phrase dans les deux langues ;
  - chaque cause, preuve, manque et constat du moteur (src/interne_causes.c, src/interne_faits.c) a sa phrase dans les deux
    langues (vigie/causes.js, vigie/continuite-station.js), et chaque page qui dit une cause la prend là ;
  - la page ne dit jamais que tout va bien, ne parle ni de statistiques ni de questions, et ne donne aucune cause sans sa
    certitude.

Ni base de données, ni réseau.

  python3 -I tools/essai_interne_page.py build/mh-interne-essai-san
"""
import json
import re
import subprocess
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
HUB = ICI.parent
DEPOT = HUB.parent.parent
FICHES = DEPOT / 'docs' / 'exploitation' / 'incidents'
echecs = []
passes = 0


def verifier(ok, quoi, detail=''):
    global passes
    if ok:
        passes += 1
    else:
        echecs.append(quoi)
        print(f'ÉCHEC {quoi}' + (f' : {detail}' if detail else ''))


def bloc(js, nom):
    """{clé: valeur} d'une table « var NOM = {…}; » écrite avec une valeur JSON par clé."""
    corps = re.search(r'var ' + nom + r' = \{(.*?)\n?\s*\};', js, re.S).group(1)
    corps = re.sub(r'(?m)^\s*//.*$', '', corps)
    return {k or m: json.loads(v) for k, m, v in re.findall(r'(?:"([^"]+)"|\b(\w+)): (\[[^\]]*\])', corps)}


def objet(js, debut):
    """Clés du premier objet JavaScript ouvert à partir de `debut` : {clé: position de sa valeur}."""
    out, niveau, mot = {}, 0, None
    for m in re.finditer(r'"(?:[^"\\]|\\.)*"|//[^\n]*|[{}()\[\]]|\w+(?=\s*:)|\S', js[debut:]):
        x = m.group(0)
        if x in '{([':
            niveau += 1
        elif x in '})]':
            niveau -= 1
            if niveau == 0:
                break
        elif niveau == 1 and re.fullmatch(r'\w+', x) and re.match(r'\s*:', js[debut + m.end():]) and mot in (None, ','):
            out[x] = debut + m.end()
        mot = None if niveau == 1 and x == '{' else x
    return out


def cles(js, lg, nom):
    """Clés d'un objet de T.fr ou de T.en."""
    langue = objet(js, objet(js, js.index('var T = {'))[lg])
    return set(objet(js, langue[nom])) if nom else set(langue)


def codes_c(fichier, fonction):
    corps = re.search(fonction + r'\([^)]*\)\n\{(.*?)\n\}', (HUB / 'src' / fichier).read_text(), re.S).group(1)
    return set(re.findall(r'"(\w+)"', corps))


def main():
    js = (HUB / 'vigie' / 'a-faire.js').read_text()
    sortes, manuel, pages, fiches = (bloc(js, n) for n in ('SORTES', 'MANUEL', 'PAGES', 'FICHES'))
    table = subprocess.run([sys.argv[1], '--table'], capture_output=True, text=True, check=True).stdout
    formes = {l.split('\t')[0] for l in table.splitlines()} | {'?', 'securite:?'}
    verifier(len(formes) > 60, 'la table des règles est lue', str(len(formes)))
    verifier(not formes - set(sortes), 'chaque sorte d\'alerte a sa ligne', str(sorted(formes - set(sortes))))
    verifier(not set(sortes) - formes, 'aucune ligne pour une sorte disparue', str(sorted(set(sortes) - formes)))

    # Une ancre du manuel et la ligne qui la suit : titre de chapitre, ou début d'un paragraphe en gras.
    ancres = {lg: dict(re.findall(r'<a id="([^"]+)"></a>\n(?:#+ (?:\d+\. )?|\*\*)([^\n]*)', (DEPOT / 'docs' / 'manuel' / n).read_text()))
              for lg, n in (('fr', 'fr/manuel.md'), ('en', 'en/manual.md'))}
    for nom, m in manuel.items():
        for lg, ancre, titre in (('fr', m[0], m[1]), ('en', m[2], m[3])):
            verifier(ancre in ancres[lg], f'manuel {lg} : ancre {ancre}')
            verifier(ancres[lg].get(ancre, '').startswith(titre), f'manuel {lg} : « {titre} » est bien son titre', ancres[lg].get(ancre, ''))
        verifier(any(s[2] == nom for s in sortes.values()), f'passage « {nom} » utilisé')
    for forme, s in sortes.items():
        verifier(len(s) == 5 and s[0].strip() and s[1].strip() and s[0] != s[1], f'{forme} : un titre dans chaque langue', str(s))
        verifier(s[2] in manuel, f'{forme} : passage du manuel', s[2])
        verifier(not s[3] or (s[3] in pages and (HUB / 'vigie' / s[3]).is_file()), f'{forme} : page', s[3])
        verifier(not s[4] or (s[4] in fiches and (FICHES / (s[4] + '.md')).is_file()), f'{forme} : fiche', s[4])
        # La fiche du certificat parle de celui des Stations, pas de celui du site public.
        verifier(not forme.startswith('frontal:cert') or not s[4], f'{forme} : aucune fiche ne traite du certificat public')

    # Le premier geste : par ce qui a réuni le dossier, sinon par sorte d'alerte, sinon par famille.
    gestes = bloc(js, 'GESTES')
    renvois = set(re.findall(r'GESTES\["([^"]+)"\] = ', js)) | set(re.findall(r'"([^"]+)"', re.search(
        r'\[([^\]]*)\]\.forEach\(function \(f\) \{ GESTES\[f\] = GESTES\.message', js).group(1)))
    famille = {l.split('\t')[0]: l.split('\t')[1] for l in table.splitlines()}
    sortes_c = codes_c('interne_dossiers.c', 'mh_interne_sorte_str')
    familles_c = codes_c('interne_regles.c', 'mh_interne_famille_str')
    verifier(all(len(g) == 2 and all(re.match(r'[a-zé].*[.?]$', x, re.S) for x in g) and g[0] != g[1] for g in gestes.values()),
             'chaque geste : une phrase dans chaque langue')
    verifier(not (set(gestes) | renvois) - formes - sortes_c - familles_c - {'message', 'sansPage'}, 'aucun geste sans emploi',
             str((set(gestes) | renvois) - formes - sortes_c - familles_c))
    verifier(familles_c <= set(gestes), 'chaque famille a un geste', str(familles_c - set(gestes)))
    sans = [f for f, x in famille.items() if x in ('corrections', 'demandes') and f not in set(gestes) | renvois and not sortes[f][3]]
    verifier(not sans, 'un geste « page liée ci-dessous » a sa page', str(sans))

    aide = (HUB / 'src' / 'routes_help.c').read_text()
    servies = set(re.findall(r'\{\.nom = "([^"]+)"\}', aide))
    dossier = {p.stem for p in FICHES.glob('*.md')} - {'README'}
    verifier(servies == dossier, 'fiches servies : celles du dossier', str(servies ^ dossier))

    route = (HUB / 'src' / 'routes_interne.c').read_text()
    pas_vu = set(re.findall(r'pas_vu\(p, "(\w+)"', route))
    verifier(len(pas_vu) >= 9, 'codes « pas pu voir » lus dans la route', str(pas_vu))
    colonnes = [l.split('\t') for l in table.splitlines()]
    # « risque » réunit des faits sans rapport : la page distingue les fichiers, la sécurité, le démarrage et le reste.
    classes = codes_c('interne_regles.c', 'mh_interne_classe_str') | {'securite', 'demarrage', 'autre', 'fichiers'}
    attendus = {'pasVu': pas_vu, 'classes': classes, 'classeX': classes, 'familles': familles_c,
                'niveaux': codes_c('interne_regles.c', 'mh_interne_niveau_str'),
                'devant': codes_c('interne_dossiers.c', 'mh_interne_devant_str') | {'masque'}}
    verifier({c[1] for c in colonnes} <= attendus['familles'], 'familles de la table')
    for lg in ('fr', 'en'):
        for nom, codes in attendus.items():
            verifier(cles(js, lg, nom) == codes, f'{lg} : phrases « {nom} »', str(cles(js, lg, nom) ^ codes))
    fr, en = cles(js, 'fr', ''), cles(js, 'en', '')
    verifier(len(fr) > 40 and fr == en, 'mêmes textes dans les deux langues', str(fr ^ en))

    # Les causes : une phrase par code du moteur, et rien d'autre.
    causes = (HUB / 'vigie' / 'causes.js').read_text()
    table_de = lambda src, nom: set(objet(src, src.index('var ' + nom + ' = {')))  # noqa: E731
    quoi = codes_c('interne_causes.c', 'mh_interne_quoi_str') - {'aucune', 'indecidable', 'hors_table'}
    verifier(len(quoi) == 12, 'douze causes', str(quoi))
    for nom, codes in (('CAUSES', quoi), ('GESTES', quoi), ('PREUVES', codes_c('interne_causes.c', 'mh_interne_preuve_str')),
                       ('MANQUES', codes_c('interne_causes.c', 'mh_interne_manque_str'))):
        verifier(table_de(causes, nom) == codes, f'causes.js : « {nom} »', str(table_de(causes, nom) ^ codes))
    # Aucune des douze causes, mais un fait à dire : les mêmes dans le moteur et dans la page, avec un geste.
    faits_c = re.search(r'static bool a_dire\(.*?\n\}', (HUB / 'src' / 'interne_causes.c').read_text(), re.S).group(0)
    faits_c = {x.lower() for x in re.findall(r'== MH_ITN_PR_(\w+)', faits_c)}
    faits = re.findall(r'"(\w+)"', re.search(r'var FAITS = \[(.*?)\]', causes).group(1))
    verifier(set(faits) == faits_c and len(faits) == 4, 'causes.js : les faits à dire sont ceux du moteur', str(set(faits) ^ faits_c))
    verifier(table_de(causes, 'GESTES_FAITS') == faits_c - {'jamais_branchee'}, 'causes.js : un geste par fait', str(table_de(causes, 'GESTES_FAITS')))
    fiche = (HUB / 'vigie' / 'continuite-station.js').read_text()
    constats = codes_c('interne_faits.c', 'mh_interne_constat_str')
    verifier(table_de(fiche, 'CONSTATS') == constats, 'fiche : une phrase par constat', str(table_de(fiche, 'CONSTATS') ^ constats))
    for lg in ('fr', 'en'):
        verifier(cles(causes, lg, '') == cles(causes, 'fr', ''), f'causes.js, {lg} : mêmes textes')
    # Une seule cause : chaque page qui en dit une charge causes.js, et aucune ne reprend celle d'une alerte.
    for p in ('a-faire', 'accueil', 'base', 'alertes', 'bases-moderation'):
        html = (HUB / 'vigie' / (p + '.html')).read_text()
        verifier('causes.js' in html and html.index('causes.js') < html.index(f'"{p}.js"'), f'{p}.html charge causes.js avant sa page')
    accueil = (HUB / 'vigie' / 'accueil.js').read_text()
    verifier('/api/v1/watch/bases' not in accueil and 'summary' not in accueil, 'l\'Accueil ne prend plus la cause de la surveillance')

    # Ce que la page ne doit jamais dire.
    js += causes[:causes.index('var JUGEES')]  # au-delà : ce qu'il faut ôter des messages, pas ce qui est dit
    textes = '\n'.join(re.findall(r'"((?:[^"\\]|\\.)*)"', re.sub(r'^\s*//.*$', '', js, flags=re.M))).lower()
    for interdit in ('tout va bien', 'all is well', 'all good', 'everything is fine', 'everything is ok', 'aucun problème', 'no problem',
                     'cause probable', 'probable cause', 'likely cause', 'statistique', 'statistic', 'posez', 'ask a question', 'appris',
                     'une recherche', 'a search', 'revenu tout seul', 'came back by itself'):
        verifier(interdit not in textes, f'la page ne dit pas « {interdit} »')
    for du in ('pas un modèle de langue', 'not a language model', 'peut se tromper', 'can be wrong', 'n’envoie rien à une ia extérieure',
               'sends nothing to an outside ai', 'règles écrites par nous', 'rules we wrote ourselves'):
        verifier(du in textes, f'la page dit « {du} »')

    print(f'page « À faire » : {len(sortes)} sortes, {passes} contrôles, {len(echecs)} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
