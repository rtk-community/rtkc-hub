# SPDX-License-Identifier: AGPL-3.0-or-later
"""Paquets Rust de tiers compilés par le dépôt Station (missions 19 et 52).

Usage : python3 -I tiers.py <dossier exporté>

Écrit <dossier exporté>/docs/tiers-rust.md : chaque paquet de crates.io des Cargo.lock du dépôt
(référence Rust, à la racine ou sous `oracle/`, et chaque oracle `c_port/oracle-station*`), avec sa version, son
empreinte (celle du Cargo.lock), sa licence (champ `license` de son Cargo.toml publié, lu par
`cargo metadata --offline` : les dépendances doivent être déjà téléchargées) et qui le compile.
Rien n'est inventé : une licence absente est écrite « non déclarée ». Affiche le nombre de paquets.
(Avant la mission 52, ce script recopiait les lignes du THIRD_PARTY.md du hub ; l'inventaire de
la Station est maintenant écrit pour elle, dans depot/THIRD_PARTY.md.)
"""
import glob
import json
import os
import re
import subprocess
import sys


def verrou(chemin):
    """Paquets de crates.io d'un Cargo.lock : {(nom, version): empreinte}."""
    with open(chemin, encoding='utf-8') as f:
        texte = f.read()
    out = {}
    for bloc in texte.split('[[package]]')[1:]:
        nom = re.search(r'^name = "([^"]+)"', bloc, re.M)
        ver = re.search(r'^version = "([^"]+)"', bloc, re.M)
        src = re.search(r'^source = "([^"]+)"', bloc, re.M)
        som = re.search(r'^checksum = "([0-9a-f]+)"', bloc, re.M)
        if nom and ver and src and src.group(1).startswith('registry+'):
            out[(nom.group(1), ver.group(1))] = som.group(1) if som else ''
    return out


def licences(manifeste):
    sortie = subprocess.run(
        ['cargo', 'metadata', '--offline', '--locked', '--all-features', '--format-version', '1',
         '--manifest-path', manifeste],
        check=True, capture_output=True, text=True).stdout
    return {(p['name'], p['version']): (p.get('license') or 'non déclarée')
            for p in json.loads(sortie)['packages']}


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    racine = sys.argv[1]
    # Référence Rust : sous oracle/ (variante « oracle » du dépôt Station), sinon à la racine.
    ref = 'oracle/Cargo.toml' if os.path.exists(os.path.join(racine, 'oracle/Cargo.toml')) else 'Cargo.toml'
    espaces = [('référence', ref)]
    for o in sorted(glob.glob(os.path.join(racine, 'c_port/oracle-station*/Cargo.toml'))):
        espaces.append((os.path.basename(os.path.dirname(o)), os.path.relpath(o, racine)))
    paquets = {}
    for qui, manifeste in espaces:
        lock = os.path.join(racine, os.path.dirname(manifeste), 'Cargo.lock')
        lic = licences(os.path.join(racine, manifeste))
        for (nom, ver), som in verrou(lock).items():
            e = paquets.setdefault((nom, ver), {'som': som, 'lic': lic.get((nom, ver), 'non déclarée'), 'qui': []})
            if e['som'] != som:
                raise SystemExit('empreintes différentes pour %s %s' % (nom, ver))
            e['qui'].append(qui)
    lignes = [
        '<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->',
        '# Paquets Rust de tiers compilés par ce dépôt',
        '',
        'Liste produite à l\'export par `scripts/separation-station/tiers.py` du dépôt du hub, depuis',
        'les `Cargo.lock` de ce dépôt : ne pas la modifier à la main. Tous viennent de crates.io ; leur',
        'licence est le champ `license` de leur `Cargo.toml` publié. La CI (tâche « licences »,',
        'cargo-deny et [`deny.toml`](../deny.toml)) refuse toute licence hors de la liste admise.',
        '',
        'Ces paquets servent à la **Station Rust de référence** (figée, jamais livrée) et aux **oracles**',
        'des preuves de parité. Le programme livré, la Station C, n\'en contient aucun : voir',
        '[`THIRD_PARTY.md`](../THIRD_PARTY.md). Certains ne sont compilés que sur d\'autres systèmes',
        '(Windows, macOS) : le Cargo.lock les garde tous.',
        '',
        '%d paquets. « oracles : n » : nombre d\'oracles `c_port/oracle-station*` qui le compilent.' % len(paquets),
        '',
        '| Paquet | Version | Licence | Empreinte SHA-256 (Cargo.lock) | Compilé par |',
        '|---|---|---|---|---|',
    ]
    for (nom, ver) in sorted(paquets, key=lambda k: (k[0].lower(), k[1])):
        e = paquets[(nom, ver)]
        ref = 'référence' if 'référence' in e['qui'] else ''
        n = len([q for q in e['qui'] if q != 'référence'])
        qui = ', '.join(x for x in (ref, 'oracles : %d' % n if n else '') if x)
        lignes.append('| `%s` | %s | %s | `%s…` | %s |' % (nom, ver, e['lic'].replace('|', '\\|'), e['som'][:16], qui))
    os.makedirs(os.path.join(racine, 'docs'), exist_ok=True)
    with open(os.path.join(racine, 'docs/tiers-rust.md'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lignes) + '\n')
    print('docs/tiers-rust.md : %d paquets de crates.io' % len(paquets))


if __name__ == '__main__':
    main()
