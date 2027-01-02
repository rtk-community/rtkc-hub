#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Un passage négatif du vrai pilote C. Aucun programme ni réponse du Hub modifié."""

from collections import Counter
import json
from pathlib import Path
import sys
from unittest.mock import patch

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]

import verif_cadre as cadre
import verif_essais as essais
import verif_integration as integration


def main():
    cadre.entrer_espace(__file__)
    cas = ('f06_ordinaire', 'changer_mdp', 'base_sans_flux', 'grosse_version')
    choix = {g: f'{g}::{nom}' for g, nom, f in essais.ESSAIS if f.__name__ in cas}
    if len(choix) != 4:
        raise SystemExit('Les quatre groupes doivent être représentés')
    rapport = cadre.BUILD / 'verif-integration' / 'contre-c.json'
    vus = Counter()
    verifier = cadre.Essai.v

    def contraire(e, k, ok, quoi, detail=''):
        # Laisser toutes les vérifications ordinaires actives. Exiger en plus le
        # contraire du premier résultat. Une répétition vraie ne doit pas le masquer.
        vrai = verifier(e, k, ok, quoi, detail)
        if k == '#1' and vrai and not vus[e.fichier]:
            vus[e.fichier] += 1
            verifier(e, k, not vrai, 'contre-épreuve, résultat contraire attendu')
        return vrai

    with patch.object(cadre.Essai, 'v', contraire):
        code = integration.main(['rejouer', '--c-seul', '--c', str(cadre.BUILD / 'mh-backoffice-san'),
                                 *choix.values()], rapport_c=rapport)
    resultats = json.loads(rapport.read_text(encoding='utf-8'))
    echecs = {r['cas']: r['defauts'] for r in resultats['scenarios']}
    if (code != 1 or vus != Counter(choix.keys()) or len(resultats['scenarios']) != 4
            or echecs != {nom: 1 for nom in choix.values()}):
        raise SystemExit('Une contre-épreuve n’a pas échoué comme prévu')
    print('Quatre résultats contraires détectés, un par groupe. Le pilote a renvoyé 1.')


if __name__ == '__main__':
    main()
