#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""IA interne : chaque alerte du hub est rangée dans une famille. `make essai-interne-cles`.

1. chaque appel de src/ qui ouvre une alerte (lu par tools/essai_interne_cas.py) a sa clé dans la table du
   moteur (src/interne_regles.c), demandée au vrai programme C, avec la famille de l'annexe du protocole ;
2. la table et l'annexe disent la même chose : aucune ligne de l'annexe absente ; une ligne en plus est un
   cas particulier d'une ligne de l'annexe, de la même famille ; même « vie » ;
3. une seule requête de src/ écrit dans la table `alerts` : aucune alerte ne passe à côté de ces appels ;
4. contre-épreuve : une alerte inventée, ajoutée à une copie de src/, est signalée ; une ligne retirée de
   la table ou changée de famille aussi.
"""
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(ICI))
import essai_interne_cas as cas  # noqa: E402
from interne_cas import forme  # noqa: E402


def lire(programme, option, entree=''):
    r = subprocess.run([programme, option], input=entree, capture_output=True, text=True, timeout=30)
    if r.returncode:
        sys.exit(f'essai_interne_cles : ÉCHEC : {r.stderr[-500:]}')
    return [x.split('\t') for x in r.stdout.splitlines()]


def cles_non_rangees(programme, annexe):
    """Appels de cas.SRC dont la clé n'est pas dans la table du moteur, ou pas dans la bonne famille."""
    appels = [(ou, cle) for ou, ouvre, cle, _, _ in cas.lire_les_appels() if ouvre]
    lues = lire(programme, '--cles', ''.join(cle.replace('*', 'ESSAI') + '\n' for _, cle in appels))
    fautes = []
    for (ou, cle), (connue, f, famille) in zip(appels, lues, strict=True):
        ligne = forme(cle.replace('*', 'ESSAI'))
        if connue != 'connue':
            fautes.append(f'src/{ou} ouvre {cle}, absente de src/interne_regles.c : elle ferait un dossier « inconnue »')
        elif not ligne or annexe[ligne]['famille'] != famille:
            fautes.append(f'src/{ou} ouvre {cle} : famille {famille} dans la table ({f}), l\'annexe dit autre chose')
    return len(appels), fautes


def ecarts(table, annexe):
    """Lignes de la table du moteur et de l'annexe qui ne disent pas la même chose."""
    fautes = [f'{f} : dans l\'annexe, pas dans src/interne_regles.c' for f in annexe if f not in table]
    for f, (famille, _, vie) in table.items():
        ligne = f if f in annexe else forme(f.replace('*', 'ESSAI'))
        if ligne is None or (famille, vie) != (annexe[ligne]['famille'], annexe[ligne]['vie']):
            fautes.append(f'{f} : {famille}, « {vie} » dans src/interne_regles.c ; l\'annexe : {annexe.get(ligne)}')
    return fautes


def echec(fautes):
    if fautes:
        sys.exit('essai_interne_cles : ÉCHEC :\n  ' + '\n  '.join(fautes))


def main():
    programme, src = sys.argv[1], cas.SRC
    annexe = cas.annexe()
    table = {x[0]: tuple(x[1:]) for x in lire(programme, '--table')}
    n, fautes = cles_non_rangees(programme, annexe)
    echec(fautes + ecarts(table, annexe))
    if n < 80 or len(table) < len(annexe):
        echec([f'{n} appels lus dans src/ : la lecture ne marche plus'])

    ecrit = [f'{p.name}:{t.count(chr(10), 0, m.start()) + 1}' for p in sorted(src.glob('*.c'))
             for t in [p.read_text(encoding='utf-8', errors='replace')]
             for m in re.finditer(r'(?i)insert\s+into\s+(?:public\.)?alerts\b', t)]
    if len(ecrit) != 1 or not ecrit[0].startswith('comptes.c:'):
        echec([f'alertes écrites ailleurs que par mh_alert_raise_data : {ecrit}'])

    with tempfile.TemporaryDirectory(prefix='interne-cles-') as t:
        copie = Path(t) / 'src'
        copie.mkdir()
        for p in src.glob('*.[ch]'):
            shutil.copy(p, copie)
        with (copie / 'poller.c').open('a', encoding='utf-8') as f:
            f.write('\nstatic void essai_neuf(mh_db *db)\n{\n'
                    '\tmh_alert_raise(db, "nouveaute:panne", "warning", "base", "essai");\n}\n')
        cas.SRC = copie
        neuf = cles_non_rangees(programme, annexe)
        cas.SRC = src
    if neuf[0] != n + 1 or len(neuf[1]) != 1 or 'nouveaute:panne' not in neuf[1][0]:
        echec([f'une alerte inventée dans src/ n\'est pas signalée : {neuf}'])
    for f in ('caster:down', 'qc:latency:*'):
        if not ecarts({k: v for k, v in table.items() if k != f}, annexe):
            echec([f'{f} retirée de la table : pas signalé'])
        if not ecarts(dict(table, **{f: ('demandes', *table[f][1:])}), annexe):
            echec([f'{f} changée de famille : pas signalé'])
    print(f'essai_interne_cles : {n} appels de src/ rangés, {len(table)} lignes dans la table du moteur, '
          f'{len(annexe)} dans l\'annexe ; une alerte inventée est signalée')


if __name__ == '__main__':
    main()
