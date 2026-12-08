#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Ce qui relie encore la coquille Vigie à l'ancienne interface du hub (sortie du Rust, étape 3).

Depuis la recette de l'interface Vigie (« Hub C : corrections de la recette »), la coquille
(vigie/coquille.js) ne renvoie plus aucune page vers l'ancienne interface : la table ANCIENNES et
ANCIENNE_COMPTE ont disparu, les menus ne mènent qu'à des pages Vigie. Reste la table REPRISES : une
ancienne adresse reçue (signet, lien d'un courriel d'alerte « /#/vue ») est remplacée dans
l'historique par la page Vigie correspondante. Ce n'est jamais un lien sortant.

Ce programme ne modifie rien. Avec --verifier, il échoue si

  - la table ANCIENNES ou ANCIENNE_COMPTE est revenue (un lien sortant vers l'ancienne interface) ;
  - la table REPRISES est illisible ou vide ;
  - une reprise vise une page absente de vigie/*.html (signet qui mènerait à rien) ;
  - l'ancienne interface est encore là (--index) et une adresse reprise vise une vue qu'elle n'a pas.

  python3 -I tools/ancienne_interface.py [--verifier] [--vigie DIR] [--index FICHIER]
"""
import argparse
import re
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(1, str(ICI))
import donnees_hub  # noqa: E402

HUB_C = ICI.parent


def reprises(coquille):
    """Table REPRISES {ancienne adresse: page Vigie} lue dans coquille.js, et ce qui est revenu."""
    texte = coquille.read_text(encoding='utf-8')
    revenus = [n for n in ('ANCIENNES', 'ANCIENNE_COMPTE') if re.search(rf'\bvar {n}\b', texte)]
    m = re.search(r'var REPRISES = \{(.*?)\};', texte, re.S)
    if not m:
        raise SystemExit(f'REPRISES introuvable dans {coquille}')
    table = dict(re.findall(r'"([a-z0-9/-]+)":\s*"([a-z0-9-]+\.html)"', m.group(1)))
    if not table:
        raise SystemExit(f'REPRISES vide ou illisible dans {coquille}')
    return table, revenus


def vues(index):
    """Noms des vues du routeur de l'ancienne interface (table ROUTES), ou None si elle a disparu."""
    if not index.is_file():
        return None
    texte = index.read_text(encoding='utf-8')
    m = re.search(r'const ROUTES = \[(.*?)\n\];', texte, re.S)
    if not m:
        raise SystemExit(f'ROUTES introuvable dans {index}')
    return re.findall(r"^\s*\['([a-z]+)',", m.group(1), re.M)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--verifier', action='store_true')
    ap.add_argument('--vigie', type=Path, default=HUB_C / 'vigie')
    ap.add_argument('--index', type=Path, default=None)
    a = ap.parse_args()
    index = a.index or (donnees_hub.statique() / 'index.html')
    table, revenus = reprises(a.vigie / 'coquille.js')
    faites = {p.name for p in a.vigie.glob('*.html')}
    noms_vues = vues(index)

    erreurs = [f'{n} est revenu dans coquille.js : lien sortant vers l\'ancienne interface' for n in revenus]
    for adr, page in sorted(table.items()):
        if page not in faites:
            erreurs.append(f'#/{adr} : reprise vers {page}, page Vigie absente')
        if noms_vues is not None and adr.split('/', 1)[0] not in noms_vues:
            erreurs.append(f'#/{adr} : vue absente de l\'ancienne interface')
    print(f'Pages Vigie faites : {len(faites)}')
    print(f'Reprises d\'anciennes adresses (REPRISES) : {len(table)}')
    print('Ancienne interface : ' + ('encore présente, ' + str(len(noms_vues)) + ' vues'
                                      if noms_vues is not None else 'retirée'))
    for e in erreurs:
        print(f'ERREUR {e}')
    print(f'ancienne_interface : 0 lien sortant exigé, {len(erreurs)} erreur(s)')
    if a.verifier and erreurs:
        sys.exit(1)


if __name__ == '__main__':
    main()
