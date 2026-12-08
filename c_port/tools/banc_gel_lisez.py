# SPDX-License-Identifier: AGPL-3.0-or-later
"""Écrit le LISEZ-MOI.md d'un dossier de références figées des bancs de la Station.

Usage : python3 -I tools/banc_gel_lisez.py <dossier> <programme Rust> <commande du gel…>

Le LISEZ-MOI donne la commande, le commit des sources (et s'il avait des changements non
commités), la date, la version de rustc et du programme Rust, puis la SHA-256 de chaque fichier du
dossier ; le juge des bancs (tools/banc_gel.py) refuse une référence dont la SHA-256 diffère."""
import datetime
import gzip
import hashlib
import json
import os
import subprocess
import sys

dossier, rust, commande = sys.argv[1], sys.argv[2], ' '.join(sys.argv[3:])


def sortie(cmd):
    try:
        return subprocess.run(cmd, capture_output=True, text=True, check=False).stdout.strip()
    except OSError:
        return '?'


commit = sortie(['git', 'rev-parse', 'HEAD'])
sale = sortie(['git', 'status', '--porcelain', '--untracked-files=no', '--', '.', '../crates/station',
               '../crates/station-core'])
fichiers = sorted(os.path.relpath(os.path.join(r, f), dossier) for r, _, fs in os.walk(dossier) for f in fs
                  if f != 'LISEZ-MOI.md' and not f.startswith('.'))
lignes = []
for f in fichiers:
    chemin = os.path.join(dossier, f)
    with open(chemin, 'rb') as fh:
        brut = fh.read()
    n = ''
    if f.endswith('.json.gz'):
        n = str(len(json.loads(gzip.decompress(brut))['points']))
    lignes.append((f, n, hashlib.sha256(brut).hexdigest()))

texte = f'''# Bancs de la Station figés : références du Rust

Écrit par `tools/banc_gel_lisez.py` à la fin de `make geler-bancs-station` (sortie du Rust de la
Station, étape 4 : `c_port/docs/station-sortie-du-rust.md`). Chaque fichier `<module>-<banc>.json.gz`
garde, point de mesure par point de mesure, ce que la **Station Rust seule** a donné aux deux places
du banc ; `make gel-bancs-station` rejoue chaque banc avec la **Station C seule** et juge chaque
point contre ce fichier (`tools/banc_gel.py`). Un fichier dont la SHA-256 n'est pas celle d'en bas
est refusé. `jeux-chaines/` : jeux de données du banc des chaînes, écrits par
`station-chaines-oracle --jeux` (relus au gel : ils doivent être identiques).

- Commande : `{commande}`
- Commit des sources : `{commit}`{' (avec des changements non commités dans c_port ou crates/station*)' if sale else ''}
- Date (UTC) : {datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%d %H:%M:%S')}
- rustc : `{sortie(['rustc', '+' + os.environ.get('RUSTUP_TOOLCHAIN', ''), '--version']) if os.environ.get('RUSTUP_TOOLCHAIN') else sortie(['rustc', '--version'])}`
- Programme Rust : `{os.path.basename(rust)}`, SHA-256 `{hashlib.sha256(open(rust, 'rb').read()).hexdigest()}`

| Fichier | Points |
| --- | ---: |
''' + ''.join(f'| `{f}` | {n or "—"} |\n' for f, n, _ in lignes) + '''
SHA-256 :

```
''' + ''.join(f'{h}  {f}\n' for f, _, h in lignes) + '```\n'
with open(os.path.join(dossier, 'LISEZ-MOI.md'), 'w', encoding='utf-8') as fh:
    fh.write(texte)
print(f'LISEZ-MOI.md : {len(lignes)} fichiers')
