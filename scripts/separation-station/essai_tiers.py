# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essai de l'inventaire des composants tiers du dépôt Station (mission 52).

  python3 -I essai_tiers.py <dossier exporté>

Vérifie, d'après les fichiers du dossier (pas d'après une liste écrite à la main ici) :
  - THIRD_PARTY.md nomme chaque bibliothèque que le paquet lie en statique (paquets Alpine
    `*-static` et `musl-dev` de c_port/station-paquet/construire.sh) ;
  - THIRD_PARTY.md a une ligne pour chaque fichier de données ou de code d'un autre projet présent
    dans le dépôt : la table des antennes IGS, la grille RAF20, le protocole repris de Decipede
    (tout fichier dont un commentaire cite « Decipede » comme origine de son code) ;
  - chaque ligne de tableau de THIRD_PARTY.md a une version (ou « inconnue ») et une licence ;
  - docs/tiers-rust.md liste chaque paquet de crates.io de chaque Cargo.lock du dépôt (racine et
    oracles), à sa version, avec une licence déclarée.
Code 1 s'il manque quelque chose, avec la liste.
"""
import glob
import os
import re
import sys

ALPINE_VERS_NOM = {
    'musl-dev': 'musl', 'libevent-static': 'libevent', 'openssl-libs-static': 'OpenSSL',
    'jansson-static': 'jansson', 'zlib-static': 'zlib',
}


def lire(p):
    with open(p, encoding='utf-8') as f:
        return f.read()


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    r = sys.argv[1]
    manques = []
    try:
        tp = lire(os.path.join(r, 'THIRD_PARTY.md'))
    except OSError:
        print('inventaire : THIRD_PARTY.md absent')
        return 1
    # 1. Bibliothèques liées en statique par le paquet.
    script = lire(os.path.join(r, 'c_port/station-paquet/construire.sh'))
    m = re.search(r'^PAQUETS="([^"]+)"', script, re.M)
    paquets = m.group(1).split() if m else []
    if not paquets:
        manques.append('construire.sh : liste PAQUETS introuvable')
    for p in paquets:
        if p.endswith('-static') or p == 'musl-dev':
            nom = ALPINE_VERS_NOM.get(p)
            if nom is None:
                manques.append('paquet lié en statique sans nom connu de cet essai : ' + p)
            elif not re.search(r'(?m)^\| ' + re.escape(nom) + r'\b', tp):
                manques.append('THIRD_PARTY.md : pas de ligne pour %s (paquet %s)' % (nom, p))
    # 2. Données et code d'autres projets présents dans le dépôt.
    #    Variante « oracle » : la référence Rust et ses données sont sous oracle/. Un fichier
    #    attendu et absent est un manque, jamais un contrôle sauté.
    ref = 'oracle/' if os.path.isfile(os.path.join(r, 'oracle/Cargo.toml')) else ''
    for f in (ref + 'crates/station-core/src/ui/antennes-igs.js', ref + 'espace-rover/releve/data/raf20.bin'):
        if not os.path.exists(os.path.join(r, f)):
            manques.append('fichier attendu absent : ' + f)
        elif '`%s`' % f not in tp:
            manques.append('THIRD_PARTY.md : pas de ligne pour ' + f)
    for f in glob.glob(os.path.join(r, '**/*'), recursive=True):
        rel = os.path.relpath(f, r)
        if not os.path.isfile(f) or rel.startswith(('docs/', '.git/')) or rel == 'THIRD_PARTY.md':
            continue
        if not rel.endswith(('.rs', '.c', '.h', '.inc')):
            continue
        # Seulement dans un commentaire (//, //!, /*, *) : un texte d'aide qui cite Decipede n'est pas
        # une origine de code.
        if re.search(r"(?m)^\s*(//!?|/\*|\*)[^\n]*(réécrit|repris|d'après)[^\n]{0,80}Decipede", lire(f), re.I) \
           and '`%s`' % rel not in tp:
            manques.append('THIRD_PARTY.md : %s cite Decipede comme origine, sans ligne' % rel)
    # 3. Chaque ligne de tableau : une version et une licence.
    for l in tp.split('\n'):
        if not l.startswith('| ') or l.startswith(('| Composant', '| Fichier')):
            continue
        cols = [c.strip() for c in l.strip('|').split('|')]
        if len(cols) < 4 or not cols[2] or not cols[3]:
            manques.append('THIRD_PARTY.md : ligne sans version ou sans licence : ' + l[:60])
    # 4. Paquets Rust de tiers.
    try:
        tr = lire(os.path.join(r, 'docs/tiers-rust.md'))
    except OSError:
        tr = None
        manques.append('docs/tiers-rust.md absent')
    if tr is not None:
        listes = {(a, b) for a, b in re.findall(r'(?m)^\| `([^`]+)` \| ([^ |]+) \|', tr)}
        if 'non déclarée' in tr:
            manques.append('docs/tiers-rust.md : licence non déclarée pour un paquet')
        verrous = [os.path.join(r, ref + 'Cargo.lock')] + sorted(glob.glob(os.path.join(r, 'c_port/oracle-station*/Cargo.lock')))
        for v in verrous:
            for bloc in lire(v).split('[[package]]')[1:]:
                if 'source = "registry+' not in bloc:
                    continue
                nom = re.search(r'^name = "([^"]+)"', bloc, re.M).group(1)
                ver = re.search(r'^version = "([^"]+)"', bloc, re.M).group(1)
                if (nom, ver) not in listes:
                    manques.append('docs/tiers-rust.md : %s %s absent (%s)' % (nom, ver, os.path.relpath(v, r)))
    if manques:
        print('inventaire des composants tiers : %d manque(s)' % len(manques))
        for m in manques[:40]:
            print('  - ' + m)
        if len(manques) > 40:
            print('  - … et %d autres' % (len(manques) - 40))
        return 1
    print('inventaire des composants tiers : complet')
    return 0


if __name__ == '__main__':
    sys.exit(main())
