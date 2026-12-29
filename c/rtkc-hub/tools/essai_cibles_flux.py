#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Chaque cible demandée à make par les flux de .github/workflows existe dans ce dépôt.

Une tâche hebdomadaire ou quotidienne ne tourne pas sur une PR : sans ce contrôle, une cible retirée ne
se voit qu'à son passage suivant. Rien n'est construit : « make -n » seulement. Contre-épreuve : une
cible inventée est refusée. L'appairage d'une vraie Station a aussi sa propre tâche, seule : son
résultat se lit sans celui des autres bancs. Chaque banc des chaînes complètes part même quand un autre
a échoué : un banc rouge n'en cache pas un second. Tous restent joués chaque
semaine. Ce qui est contrôlé de ces tâches, et ce qui ne l'est pas, est dit dans `bancs_a_revoir` ; les listes ABIMAGES et ANODINS l'éprouvent.

Lancé par make check, et par tiers.yml pour toute PR qui touche un flux, un script ou un Makefile.

  python3 -I tools/essai_cibles_flux.py
"""
import os
import re
import shlex
import subprocess
import sys
from pathlib import Path

RACINE = Path(__file__).resolve().parents[3]
# Passage du dimanche, tel qu'il est écrit dans « schedule » et dans la condition des tâches.
HEURE = '41 2 * * 0'
# Bancs de la tâche « chaines ».
BANCS = ('verif-station-autonome-c', 'verif-station-chaine-c', 'verif-chaine-corrections-c', 'verif-hub-complet-c')
FIN = {'&&', '||', '|', ';', '>', '<', '>>', '2>&1', 'then', '&'}


def commandes(texte):
    """Arguments de chaque commande make d'un flux (lignes continuées par « \\ » réunies)."""
    for ligne in re.sub(r'\\\n\s*', ' ', texte).splitlines():
        if re.match(r'\s*#', ligne) or not (m := re.search(r'(?:^\s*(?:- )?(?:run: )?|[;&|!] *|time )make (.*)', ligne)):
            continue
        # Valeurs connues du flux ; une autre variable (un dossier choisi par une boucle) ne se lit pas ici.
        reste = m.group(1).replace('$(nproc)', '1').replace('$PWD', str(RACINE)).replace('$san', '-O1')
        reste = reste.replace('$RUNNER_TEMP', '/tmp')
        if '$' in reste:
            continue
        mots = shlex.split(reste)
        yield mots[:next((i for i, x in enumerate(mots) if x in FIN or x.endswith(';')), len(mots))]


def tache_a_part(texte, cible):
    """La cible est demandée par une seule tâche du flux, qui ne demande rien d'autre à make."""
    morceaux = re.split(r'(?m)^  [\w-]+:\s*$', texte.partition('\njobs:\n')[2])
    taches = [m for m in (list(commandes(t)) for t in morceaux) if any(cible in c for c in m)]
    return len(taches) == 1 and len(taches[0]) == 1


def lire(texte):
    """Lecture d'un flux, limitée à ce que ce fichier emploie : dictionnaires, listes et blocs « | » ou « > ».
    Commentaires et ordre des clés n'y comptent pas. Une clé écrite deux fois est une erreur."""
    lignes = [x.rstrip() for x in texte.splitlines()]

    def marge(x):
        return len(x) - len(x.lstrip())

    def vide(x):
        return not x.strip() or x.lstrip().startswith('#')

    def valeur(v, n, m):
        """Valeur écrite après « clé: » à la marge m ; n : ligne suivante."""
        if v in ('|', '>-', '>'):
            bloc = []
            while n < len(lignes) and (not lignes[n].strip() or marge(lignes[n]) > m):
                bloc.append(lignes[n].strip())
                n += 1
            # Commentaires du script et retours à la ligne « \\ » : sans effet.
            bloc = '\n'.join(x for x in bloc if x and not x.startswith('#')).replace('\\\n', '')
            return (bloc if v == '|' else bloc.replace('\n', ' ')), n
        v = re.sub(r'\s+#.*$', '', v)
        if v:
            return v[1:-1] if v[0] in '"\'' and v[-1] == v[0] else v, n
        while n < len(lignes) and vide(lignes[n]):
            n += 1
        if n < len(lignes) and (marge(lignes[n]) > m or (marge(lignes[n]) == m and lignes[n].lstrip().startswith('- '))):
            return noeud(n, marge(lignes[n]))
        return None, n

    def noeud(n, m):
        r = None
        while n < len(lignes):
            x = lignes[n]
            if vide(x):
                n += 1
                continue
            if marge(x) != m:
                break
            x = x.strip()
            if x.startswith('- '):
                r = [] if r is None else r
                if not isinstance(r, list):
                    break
                if re.match(r'- [\w-]+:( |$)', x):
                    lignes[n] = ' ' * (m + 2) + x[2:]
                    v, n = noeud(n, m + 2)
                else:
                    v, n = valeur(x[2:], n + 1, m)
                r.append(v)
                continue
            if isinstance(r, list):
                break
            c = re.match(r'([\w-]+):(?: +(.*))?$', x)
            r = {} if r is None else r
            if not c or c[1] in r:
                raise ValueError(f'ligne {n + 1} : {x}')
            r[c[1]], n = valeur(c[2] or '', n + 1, m)
        return r, n
    return noeud(0, 0)[0]


# Commandes de préparation, comparées à l'identique.
CHANGE = """set -eu
if [ "${{ github.event_name }}" != schedule ] || [ -n "$(git log -1 --since='8 days ago' --format=%H)" ]; then
echo "oui=1" >> "$GITHUB_OUTPUT"
else
echo "::notice::main n'a pas changé depuis 8 jours : rien à rejouer."
fi"""
PROGRAMMES = """set -eu
san='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all'
make -C c_port -j"$(nproc)" BUILD=build-rover-asan OPT="$san" LDFLAGS=-fsanitize=address,undefined build-rover-asan/rtkc-rover
make -C c_port -j"$(nproc)" build/gnss-vrs"""
OUTILS = '.github/scripts/c23-preuves-outils.sh'
CHANGE_OUI = "steps.change.outputs.oui == '1'"


def bancs_a_revoir(texte):
    """Ce qui empêcherait un banc de partir le bon jour, ou un échec de se voir. Contrôlé : les heures,
    les réglages communs, et dans les tâches « appairage » et « chaines » chaque clé, chaque
    condition, les commandes de préparation et des bancs. NON contrôlé ici : le contenu des scripts et des cibles
    make appelés, la construction du caster, les actions d'autres dépôts et leurs versions,
    et ce que GitHub fait du flux."""
    try:
        f = lire(texte)
    except ValueError as x:
        return [f'flux illisible : {x}']
    d = []

    def egal(quoi, vu, attendu):
        if vu != attendu:
            d.append(f'{quoi} : {str(vu)[:160]}')
    egal('réglages du flux', set(f), {'name', 'on', 'permissions', 'concurrency', 'env', 'jobs'})
    egal('environnement', f.get('env'), {'CARGO_TERM_COLOR': 'always', 'CARGO_INCREMENTAL': '0', 'CARGO_PROFILE_DEV_DEBUG': '0',
                                         'PG_BIN': '/usr/lib/postgresql/19/bin'})
    egal('passages concurrents', f.get('concurrency'), {
        'group': "c23-preuves-${{ github.event.pull_request.number || github.ref }}-${{ github.event.schedule || 'poussee' }}",
        'cancel-in-progress': "${{ github.ref != 'refs/heads/main' }}"})
    egal('heures de passage', f['on'].get('schedule'), [{'cron': HEURE}, {'cron': '17 3 * * *'}])
    vus = []
    for nom, duree in (('appairage', 60), ('chaines', 120)):
        t = f['jobs'].get(nom) or {}
        egal(f'{nom}, clés', set(t), {'name', 'if', 'runs-on', 'timeout-minutes', 'steps'})
        egal(f'{nom}, jour', t.get('if'), f"(github.event_name == 'schedule' && github.event.schedule == '{HEURE}')"
                                          " || github.event_name == 'workflow_dispatch'")
        egal(f'{nom}, machine', t.get('runs-on'), 'ubuntu-24.04')
        if not str(t.get('timeout-minutes')).isdigit() or int(t['timeout-minutes']) < duree:
            d.append(f'{nom}, durée : {t.get("timeout-minutes")}')
        etapes = t.get('steps') or []
        ids = [e.get('id') for e in etapes]
        egal(f'{nom}, étapes nommées', [x for x in ids if x], ['change'] + (['programmes'] if nom == 'chaines' else []))
        # Une étape citée avant d'avoir tourné est lue comme vide : le banc serait sauté sans rien dire.
        faites = []
        for e in etapes:
            titre, si, fait = e.get('name') or e.get('uses'), e.get('if'), e.get('run')
            if set(e) - {'name', 'id', 'if', 'uses', 'with', 'run'}:
                d.append(f'{nom}, « {titre} » : clés {sorted(set(e) - {"name", "id", "if", "uses", "with", "run"})}')
            lance = re.findall(r'\b(?:verif|essai)-[a-z0-9-]+', fait or '')
            if str(e.get('uses')).startswith('actions/checkout@'):
                egal(f'{nom}, « {titre} »', (si, e.get('with')), (None, None))
            elif e.get('id') == 'change':
                egal(f'{nom}, « {titre} »', (si, fait), (None, CHANGE))
            elif lance and nom == 'appairage':
                egal(f'{nom}, « {titre} »', (si, fait), (CHANGE_OUI, 'make -C c/rtkc-hub -j"$(nproc)" essai-appairage-station'))
                vus.append(lance[0])
            elif lance:
                egal(f'{nom}, condition de {lance[0]}', si, "${{ !cancelled() && steps.programmes.outcome == 'success' }}")
                if not re.fullmatch(rf'make -C c/rtkc-hub {lance[0]}', fait):
                    d.append(f'{nom}, commande de {lance[0]} : {fait}')
                vus.append(lance[0])
            elif si == 'failure()':
                egal(f'{nom}, « {titre} »', str(e.get('uses')).startswith('actions/upload-artifact@'), True)
            else:
                egal(f'{nom}, condition de « {titre} »', si, CHANGE_OUI)
            for cite in set(re.findall(r'steps\.(\w+)\.', f'{si} {fait}')) - set(faites):
                d.append(f'{nom}, « {titre} » : étape « {cite} » pas encore faite')
            faites.append(e.get('id'))
            if e.get('id') == 'programmes':
                egal(f'{nom}, « {titre} »', fait, PROGRAMMES)
            if re.search(r'MAKEFLAGS|GITHUB_ENV|GITHUB_PATH|\|\| *(?:true|:)|set \+e', fait or ''):
                d.append(f'{nom}, « {titre} » : {fait}')
        egal(f'{nom}, outils installés', [e.get('run') for e in etapes].count(OUTILS), 1)
    egal('bancs', sorted(vus), sorted([*BANCS, 'essai-appairage-station']))
    return d


# Changements du flux : texte, remplacement, nombre de places changées (0 : toutes), et la tâche où chercher.
SI = "        if: steps.change.outputs.oui == '1'\n"
APPAIRAGE = '        run: make -C c/rtkc-hub -j"$(nproc)" essai-appairage-station\n'
ABIMAGES = [
    ("- cron: '41 2 * * 0'", "- cron: '42 2 * * 0'", 1, ''),
    ("github.event.schedule == '41 2 * * 0'", "github.event.schedule == '42 2 * * 0'", 0, ''),
    ("    - cron: '41 2 * * 0'\n", '', 1, ''),
    ("(github.event_name == 'schedule' && github.event.schedule == '41 2 * * 0') || github", 'github', 0, ''),
    ('        run: make -C c/rtkc-hub verif-hub-complet', '        continue-on-error: true\n        run: make -C c/rtkc-hub verif-hub-complet', 1, ''),
    ('    timeout-minutes: 120\n', '    continue-on-error: true\n    timeout-minutes: 120\n', 1, 'chaines'),
    ('make -C c/rtkc-hub verif-station-chaine-c\n', 'make -C c/rtkc-hub verif-station-chaine-c || true\n', 1, ''),
    ('make -C c/rtkc-hub verif-station-chaine-c\n', 'make -k -C c/rtkc-hub verif-station-chaine-c\n', 1, ''),
    ('make -C c/rtkc-hub verif-station-chaine-c\n', 'make -n -C c/rtkc-hub verif-station-chaine-c\n', 1, ''),
    ('!cancelled() && ', '', 1, ''),
    ('        id: programmes\n' + SI, '        id: programmes\n        if: false\n', 1, ''),
    (SI + APPAIRAGE, '        if: false\n' + APPAIRAGE, 1, 'appairage'),
    ('essai-appairage-station\n', 'essai-appairage-station || true\n', 1, 'appairage'),
    ('            echo "oui=1" >> "$GITHUB_OUTPUT"\n', '            echo "oui=1"\n', 1, 'appairage'),
    ('            echo "oui=1" >> "$GITHUB_OUTPUT"\n', '            echo "oui=0" >> "$GITHUB_OUTPUT"\n', 1, 'chaines'),
    ('        id: change\n', '        id: change\n        if: false\n', 1, 'appairage'),
    ('        id: change\n', '        id: change\n        if: false\n', 1, 'chaines'),
    ('    runs-on: ubuntu-24.04\n', '    needs: rapides\n    runs-on: ubuntu-24.04\n', 1, 'chaines'),
    ('    runs-on: ubuntu-24.04\n', '    needs: rapides\n    runs-on: ubuntu-24.04\n', 1, 'appairage'),
    ('    timeout-minutes: 120\n', '    timeout-minutes: 1\n', 1, 'chaines'),
    ('    timeout-minutes: 60\n', '    timeout-minutes: 1\n', 1, 'appairage'),
    ('env:\n', 'env:\n  MAKEFLAGS: -n\n', 1, ''),
    ('    runs-on: ubuntu-24.04\n', '    env:\n      MAKEFLAGS: -n\n    runs-on: ubuntu-24.04\n', 1, 'chaines'),
    ('          set -eu\n', '          set -eu\n          echo MAKEFLAGS=-n >> "$GITHUB_ENV"\n', 0, 'chaines'),
    (APPAIRAGE, '        shell: "true {0}"\n' + APPAIRAGE, 1, 'appairage'),
    ('jobs:\n', 'defaults:\n  run:\n    shell: "true {0}"\njobs:\n', 1, ''),
    ("cancel-in-progress: ${{ github.ref != 'refs/heads/main' }}", 'cancel-in-progress: true', 1, ''),
    (' LDFLAGS=-fsanitize=address,undefined', '', 1, 'chaines'),
    ('-fsanitize=address,undefined -fno-omit', '-fno-omit', 1, 'chaines'),
    ('        run: ' + OUTILS + '\n', '        run: "true"\n', 1, 'appairage'),
    ("    if: (github.event_name == 'schedule'", "    if: false && (github.event_name == 'schedule'", 1, 'chaines'),
    ('        id: programmes\n', '', 1, ''),
    ('        id: programmes\n', '        id: programme\n', 1, ''),
    ('steps.programmes.', 'steps.programme.', 1, ''),
    ("github.event.schedule || 'poussee'", "'poussee'", 1, ''),
    *((f' {x}\n', ' verif-csp\n', 1, '') for x in BANCS),
    *((f' {x}\n', f' {x} EN_PLUS=1\n', 1, '') for x in BANCS),
]
# Changements sans effet, qui doivent passer.
ANODINS = [
    ('jobs:\n', '# un commentaire\njobs:\n', 1, ''),
    ('          set -eu\n', '          # un commentaire\n          set -eu\n', 0, 'chaines'),
    ('        id: programmes\n' + SI, SI + '        id: programmes\n', 1, 'chaines'),
    ('      - name: Appairage et première diffusion\n', '      - name: Autre titre\n', 1, 'appairage'),
    ('    timeout-minutes: 120\n', '    timeout-minutes: 150\n', 1, 'chaines'),
]


def changer(texte, avant, apres, n, tache):
    """Le flux avec ce changement ; None si le texte à changer n'y est pas."""
    debut = texte.index(f'\n  {tache}:\n') if tache else 0
    fin = re.search(r'\n  [\w-]+:\n', texte[debut + 3:]) if tache else None
    fin = debut + 3 + fin.start() if fin else len(texte)
    if avant not in texte[debut:fin]:
        return None
    return texte[:debut] + texte[debut:fin].replace(avant, apres, n or -1) + texte[fin:]


def programmes_apres(texte):
    """Le flux avec l'étape « programmes » déplacée après les bancs."""
    debut = texte.index('      - name: Programmes C (ASan, UBSan)\n')
    fin = texte.index('      - name: ', debut + 10)
    place = texte.index("      - name: Relevés en cas d'échec\n", fin)
    return texte[:debut] + texte[fin:place] + texte[debut:fin] + texte[place:]


def contre_epreuves(texte):
    """Chaque abîmage trouve sa place et est refusé ; chaque changement anodin passe."""
    out = [] if bancs_a_revoir(programmes_apres(texte)) else ['non vu : programmes construits après les bancs']
    for liste, refuse in ((ABIMAGES, True), (ANODINS, False)):
        for avant, apres, n, tache in liste:
            change = changer(texte, avant, apres, n, tache)
            if change is None or bool(bancs_a_revoir(change)) != refuse:
                out.append(f'{"non vu" if refuse else "refusé à tort"} : {tache} {avant.strip()[:70]} → {apres.strip()[:70]}')
    return out


def refus(mots):
    """Message de make si une cible manque, sinon None."""
    env = {k: v for k, v in os.environ.items() if k not in ('MAKEFLAGS', 'MFLAGS', 'MAKELEVEL', 'MAKEOVERRIDES')}
    p = subprocess.run(['make', '-n', *mots], cwd=RACINE, env=dict(env, LC_ALL='C'), capture_output=True, text=True, timeout=300)
    m = re.search(r'.*(?:No rule to make target|No such file or directory|No targets).*', p.stderr) if p.returncode else None
    return m.group(0) if m else f'code {p.returncode} : {p.stderr[-300:]}' if p.returncode else None


def main():
    vues, defauts = 0, []
    for flux in sorted((RACINE / '.github' / 'workflows').glob('*.yml')):
        for mots in commandes(flux.read_text()):
            vues += 1
            if r := refus(mots):
                defauts.append(f'{flux.name} : make {shlex.join(mots)}\n    {r}')
    preuves = (RACINE / '.github' / 'workflows' / 'c23-preuves.yml').read_text()
    if not tache_a_part(preuves, 'essai-appairage-station'):
        defauts.append("c23-preuves.yml : l'appairage d'une vraie Station n'a pas sa propre tâche")
    defauts += [f'c23-preuves.yml, à revoir : {x}' for x in bancs_a_revoir(preuves)]
    defauts += [f'contre-épreuve, {x}' for x in contre_epreuves(preuves)]
    if vues < 10:
        defauts.append(f'{vues} commandes make lues seulement : lecture des flux à revoir')
    if not refus(['-C', 'c/rtkc-hub', 'cible-inventee']):
        defauts.append('contre-épreuve : une cible inventée passe')
    for x in defauts:
        print('DÉFAUT ' + x)
    print(f'cibles des flux : {vues} commandes make lues, {len(defauts)} défaut(s)')
    return 1 if defauts else 0


if __name__ == '__main__':
    sys.exit(main())
