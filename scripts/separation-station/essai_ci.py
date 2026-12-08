# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essai de la CI du dépôt Station (mission 52) : le workflow posé par l'export fait bien tout ce
que le dépôt doit prouver seul, sans secret ni droit d'écriture.

  python3 -I essai_ci.py <dossier depot/ ou dossier exporté>

Contrôles (code 1 au premier manque, avec la liste de tous les manques) :
  - déclencheurs : poussée sur main, PR, lancement à la main ;
  - droits : `contents: read` en tête, aucune tâche qui en demande plus, aucun `${{ secrets.… }}` ;
  - chaque action extérieure épinglée à une version (`@vN` ou `@vX.Y.Z`) ;
  - chaque tâche a un délai (`timeout-minutes`) ;
  - tâches attendues : socle, preuves (normes, test, asan, valgrind, fuzz), rust (fmt, clippy,
    essais), deploy (lanceur et chacun des essais deploy/station/test-* du dossier, s'il y en a),
    licences (texte de LICENSE, cargo-deny sur la référence et sur chaque oracle), secrets
    (gitleaks à version et empreinte fixées), publication (tools/controle_publication.py : son essai,
    puis le dépôt) ;
  - fichiers de configuration présents : deny.toml, .gitleaks.toml, rust-toolchain.toml avec
    rustfmt et clippy ;
  - variante « oracle » (dossier oracle/ avec son Cargo.toml) : chaque commande cargo de la
    référence vise oracle/ (`working-directory: oracle`, `cd oracle` ou
    `--manifest-path oracle/Cargo.toml`), le cache Rust connaît oracle/, et les essais de
    deploy/station prennent la Station Rust dans oracle/target/.
"""
import os
import re
import sys

try:
    import yaml
except ImportError:  # PyYAML : paquet python3-yaml d'Ubuntu, présent sur les machines de GitHub
    raise SystemExit('PyYAML manquant (python3-yaml)')

ATTENDUES = {
    'socle': [r'sha256sum -c'],
    'preuves': [],
    'rust': [r'cargo fmt --all --check', r'cargo clippy .*--locked.*-D warnings', r'cargo test .*--locked'],
    'deploy': [r'test-station-launcher\.sh'],
    'licences': [r'LICENSE', r'cargo-deny|cargo deny', r'oracle-station\*'],
    'secrets': [r'gitleaks', r'sha256sum -c'],
    'publication': [r'controle_publication\.py --essai', r'(?m)controle_publication\.py\s*$'],
}
CIBLES_PREUVES = {'normes', 'test', 'asan', 'valgrind', 'fuzz'}


def texte_tache(t):
    morceaux = []
    for s in t.get('steps', []):
        morceaux.append(str(s.get('run', '')))
        morceaux.append(str(s.get('uses', '')))
        morceaux.append(str(s.get('with', '')))
    return '\n'.join(morceaux)


CARGO = re.compile(r'^\s*(?:.*&&\s*)?cargo\s+(fetch|fmt|clippy|test|build|deny)\b(.*)$')


def dossier(defauts, tache, etape):
    """Dossier où tourne une étape : le sien, sinon celui de la tâche, sinon celui du workflow."""
    for wd in (etape.get('working-directory'),
               ((tache.get('defaults') or {}).get('run') or {}).get('working-directory'),
               ((defauts or {}).get('run') or {}).get('working-directory')):
        if wd:
            return wd.rstrip('/')
    return '.'


def manques_oracle(taches, defauts):
    """Variante « oracle » : la référence Rust vit dans oracle/, jamais à la racine."""
    m = []
    for nom, t in taches.items():
        for e in t.get('steps', []):
            if 'rust-cache' in str(e.get('uses', '')) and 'oracle' not in str((e.get('with') or {}).get('workspaces', '')):
                m.append('tâche %s : cache Rust sans oracle/ (workspaces)' % nom)
            ici = dossier(defauts, t, e)
            for ligne in str(e.get('run', '')).splitlines():
                c = CARGO.match(ligne)
                if not c:
                    continue
                if '--manifest-path' in c.group(2):
                    bon = re.search(r'--manifest-path\s+"?(oracle/Cargo\.toml|\$o/Cargo\.toml)', c.group(2))
                else:
                    bon = ici == 'oracle' or re.search(r'\bcd\s+oracle\b', ligne)
                if not bon:
                    m.append('tâche %s : « %s » ne vise pas oracle/' % (nom, ligne.strip()))
    if 'deploy' in taches and 'oracle/target/debug' not in texte_tache(taches['deploy']):
        m.append('tâche deploy : Station Rust de référence hors de oracle/target/debug')
    return m


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    racine = sys.argv[1]
    chemin = os.path.join(racine, '.github/workflows/station.yml')
    manques = []
    with open(chemin, encoding='utf-8') as f:
        brut = f.read()
    wf = yaml.safe_load(brut)
    on = wf.get('on', wf.get(True, {}))  # « on » est lu comme le booléen vrai par YAML 1.1
    if 'main' not in (on.get('push') or {}).get('branches', []):
        manques.append('déclencheur : poussée sur main')
    for d in ('pull_request', 'workflow_dispatch'):
        if d not in on:
            manques.append('déclencheur : ' + d)
    if wf.get('permissions') != {'contents': 'read'}:
        manques.append('droits : permissions: contents: read en tête')
    if re.search(r'\$\{\{[^}]*\bsecrets\.', brut):
        manques.append('aucun secret ne doit servir (${{ secrets. }} trouvé)')
    for u in re.findall(r'uses:\s*(\S+)', brut):
        if not re.search(r'@v\d+(\.\d+)*$', u):
            manques.append('action non épinglée à une version : ' + u)
    taches = wf.get('jobs', {})
    for nom, t in taches.items():
        if 'permissions' in t:
            manques.append('tâche %s : droits propres interdits' % nom)
        if 'timeout-minutes' not in t:
            manques.append('tâche %s : pas de timeout-minutes' % nom)
    for nom, motifs in ATTENDUES.items():
        if nom not in taches:
            manques.append('tâche absente : ' + nom)
            continue
        txt = texte_tache(taches[nom])
        for m in motifs:
            if not re.search(m, txt):
                manques.append('tâche %s : %s absent' % (nom, m))
    if 'preuves' in taches:
        cibles = set(((taches['preuves'].get('strategy') or {}).get('matrix') or {}).get('cible', []))
        if not CIBLES_PREUVES <= cibles:
            manques.append('tâche preuves : cibles manquantes %s' % sorted(CIBLES_PREUVES - cibles))
    # Chaque essai de deploy/station présent dans le dossier est lancé par la tâche deploy.
    dossier_deploy = os.path.join(racine, 'deploy/station')
    if os.path.isdir(dossier_deploy) and 'deploy' in taches:
        txt = texte_tache(taches['deploy'])
        for f in sorted(os.listdir(dossier_deploy)):
            if f.startswith('test-') and f not in txt:
                manques.append('tâche deploy : %s jamais lancé' % f)
    if os.path.isfile(os.path.join(racine, 'oracle/Cargo.toml')):
        manques += manques_oracle(taches, wf.get('defaults'))
    for f in ('deny.toml', '.gitleaks.toml'):
        if not os.path.isfile(os.path.join(racine, f)):
            manques.append('fichier absent : ' + f)
    try:
        with open(os.path.join(racine, 'rust-toolchain.toml'), encoding='utf-8') as f:
            rt = f.read()
        if not re.search(r'components\s*=\s*\[[^\]]*"rustfmt"[^\]]*"clippy"', rt):
            manques.append('rust-toolchain.toml : composants rustfmt et clippy')
    except OSError:
        manques.append('fichier absent : rust-toolchain.toml')
    if manques:
        print('CI du dépôt Station : %d manque(s)' % len(manques))
        for m in manques:
            print('  - ' + m)
        return 1
    print('CI du dépôt Station : complète (%d tâches)' % len(taches))
    return 0


if __name__ == '__main__':
    sys.exit(main())
