# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essai des pages du dépôt Station (mission 52).

  python3 -I essai_pages.py <dossier exporté>

Vérifie : README.md, INSTALL.md, SECURITY.md, CONTRIBUTING.md et LICENSE présents ; chaque page
en français et en anglais (titres « ## Français » et « ## English ») ; le README renvoie à chaque
page ; aucune trace de brouillon ; la licence décidée par le propriétaire (AGPL-3.0-or-later)
n'est plus « à confirmer » ; modèles d'issue lisibles, sans issue libre, avec un renvoi au
signalement privé des failles. Variante « oracle » (dossier oracle/ avec son Cargo.toml) :
oracle/README.md présent ; « référence de test, jamais livrée » dit dans oracle/README.md, le
README (avec un lien vers oracle/README.md), REGLES.md et THIRD_PARTY.md, et « test reference,
never shipped » dans la partie anglaise du README. Code 1 s'il manque quelque chose, avec la liste.
"""
import os
import re
import sys

try:
    import yaml
except ImportError:
    raise SystemExit('PyYAML manquant (python3-yaml)')

PAGES = ('README.md', 'INSTALL.md', 'SECURITY.md', 'CONTRIBUTING.md')
INTERDITS = (
    (r'Brouillon\s+—\s+non publié|Draft\s+—\s+not published', 'encadré de brouillon'),
    (r'AGPL-3\.0-or-later \(à confirmer\)|Licence proposée|Proposed license', 'licence encore « à confirmer »'),
    (r'nom à confirmer|name to be confirmed', 'nom encore « à confirmer »'),
)


def manques_oracle(r, readme):
    """Variante « oracle » : la Station Rust est dite référence de test, jamais livrée."""
    m = []
    for p in ('oracle/README.md', 'README.md', 'REGLES.md', 'THIRD_PARTY.md'):
        try:
            with open(os.path.join(r, p), encoding='utf-8') as f:
                t = f.read()
        except OSError:
            m.append('page absente : ' + p)
            continue
        if 'référence de test, jamais livrée' not in t:
            m.append('%s : « référence de test, jamais livrée » absent' % p)
    if 'test reference, never shipped' not in readme:
        m.append('README.md : « test reference, never shipped » absent')
    if '](oracle/README.md)' not in readme:
        m.append('README.md : pas de lien vers oracle/README.md')
    return m


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    r = sys.argv[1]
    manques = []
    textes = {}
    for p in PAGES + ('LICENSE',):
        try:
            with open(os.path.join(r, p), encoding='utf-8') as f:
                textes[p] = f.read()
        except OSError:
            manques.append('page absente : ' + p)
    for p in PAGES:
        t = textes.get(p)
        if t is None:
            continue
        for titre in ('## Français', '## English'):
            if not re.search(r'(?m)^' + re.escape(titre) + r'\s*$', t):
                manques.append('%s : titre « %s » absent' % (p, titre))
        for motif, quoi in INTERDITS:
            if re.search(motif, t):
                manques.append('%s : %s' % (p, quoi))
    readme = textes.get('README.md', '')
    for p in PAGES[1:] + ('THIRD_PARTY.md', 'LICENSE'):
        if '](%s)' % p not in readme:
            manques.append('README.md : pas de lien vers ' + p)
    if os.path.isfile(os.path.join(r, 'oracle/Cargo.toml')):
        manques += manques_oracle(r, readme)
    dossier = os.path.join(r, '.github/ISSUE_TEMPLATE')
    modeles = sorted(f for f in os.listdir(dossier) if f.endswith('.yml')) if os.path.isdir(dossier) else []
    if 'config.yml' not in modeles:
        manques.append('modèles d\'issue : config.yml absent')
    formulaires = [m for m in modeles if m != 'config.yml']
    if not formulaires:
        manques.append('modèles d\'issue : aucun formulaire')
    for m in modeles:
        with open(os.path.join(dossier, m), encoding='utf-8') as f:
            y = yaml.safe_load(f)
        if m == 'config.yml':
            if y.get('blank_issues_enabled') is not False:
                manques.append('config.yml : les issues libres doivent être fermées')
            if not any('security' in (c.get('url', '') + c.get('about', '')).lower()
                       for c in y.get('contact_links', [])):
                manques.append('config.yml : pas de renvoi au signalement privé des failles')
        elif not (y.get('name') and y.get('description') and y.get('body')):
            manques.append('%s : name, description ou body absent' % m)
    if manques:
        print('pages du dépôt Station : %d manque(s)' % len(manques))
        for m in manques:
            print('  - ' + m)
        return 1
    print('pages du dépôt Station : complètes (%d pages, %d formulaires d\'issue)' % (len(PAGES), len(formulaires)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
