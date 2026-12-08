# SPDX-License-Identifier: AGPL-3.0-or-later
"""Espace de travail Rust du dépôt séparé de la Station (mission 19).

  python3 -I espace_rust.py espace <Cargo.toml du hub> <dossier exporté> <crate>...
      Écrit <dossier exporté>/Cargo.toml : celui du hub, avec pour seuls membres les crates
      données (la référence Rust de la Station) ; `exclude` est retiré (dossiers absents), ainsi
      que les champs de [workspace.package] qu'aucun membre n'hérite ; les commentaires du hub
      au-dessus des membres sont remplacés ; le reste est gardé.

  python3 -I espace_rust.py profils <dossier exporté>
      Après la réduction du Cargo.lock : retire du Cargo.toml les réglages de profil des paquets
      que la Station ne compile pas (sinon Cargo avertit à chaque commande).

  python3 -I espace_rust.py controle <Cargo.lock du hub> <Cargo.lock exporté>
      Vérifie que le Cargo.lock exporté, réduit par Cargo lui-même, n'a aucun paquet qui ne soit
      déjà, à l'identique (nom, version, source, empreinte), dans celui du hub : la Station
      séparée compile exactement les versions du hub, rien de plus récent ni d'autre.
      Code 1 sinon, avec la liste des écarts.

  python3 -I espace_rust.py apropos <gen_ui.py> <racine du hub> <dossier exporté>
      Compare la liste des bibliothèques de la page « À propos » (tirée du Cargo.lock par
      c_port/station-reseau/gen_ui.py) : seuls des retraits sont permis (bibliothèques activées
      par le hub seulement) ; ils sont nommés. Code 1 si une bibliothèque apparaît.
"""
import re
import sys


def lire(p):
    with open(p, 'r', encoding='utf-8') as f:
        return f.read()


def espace(cargo_toml, crates, textes_membres):
    """Membres réduits ; `exclude` retiré ; champs de [workspace.package] qu'aucun membre
    n'hérite retirés (Cargo 1.100 avertit sinon, et un avertissement fait échouer
    `cargo fetch` quand sa sortie est redirigée)."""
    herites = set()
    for t in textes_membres:
        herites.update(re.findall(r'^\s*([A-Za-z0-9_-]+)\.workspace\s*=\s*true', t, re.M))
        herites.update(re.findall(r'^\s*([A-Za-z0-9_-]+)\s*=\s*\{\s*workspace\s*=\s*true', t, re.M))
    sortie = []
    vu_membres = False
    section = None
    for l in cargo_toml.split('\n'):
        m = re.match(r'\s*\[([^\]]+)\]\s*$', l)
        if m:
            section = m.group(1).strip()
        if re.match(r'\s*members\s*=\s*\[.*\]\s*$', l):
            if vu_membres:
                raise SystemExit('deux listes de membres')
            vu_membres = True
            # Commentaires du hub juste au-dessus (espace du rover, agents) : remplacés.
            while sortie and sortie[-1].lstrip().startswith('#'):
                sortie.pop()
            sortie.append('# Station Rust de référence, figée : seuls membres, les crates de la Station.')
            sortie.append('members = [' + ', '.join('"crates/%s"' % c for c in crates) + ']')
            continue
        if re.match(r'\s*members\s*=', l):
            raise SystemExit('liste des membres sur plusieurs lignes : non prévue')
        if re.match(r'\s*exclude\s*=', l):
            continue
        if section == 'workspace.package':
            k = re.match(r'\s*([A-Za-z0-9_-]+)\s*=', l)
            if k and k.group(1) not in herites:
                continue
        sortie.append(l)
    if not vu_membres:
        raise SystemExit('liste des membres introuvable')
    return '\n'.join(sortie)


def profils(cargo_toml, noms):
    """Retire les sections [profile.<p>.package.<nom>] des paquets absents (`noms` : paquets du
    Cargo.lock réduit), avec les lignes de commentaire collées juste au-dessus."""
    sortie = []
    sauter = False
    for l in cargo_toml.split('\n'):
        m = re.match(r'\s*\[([^\]]+)\]\s*$', l)
        if m:
            p = re.match(r'profile\.[^.]+\.package\.("?)([^"]+)\1$', m.group(1).strip())
            sauter = bool(p) and p.group(2) != '*' and p.group(2) not in noms
            if sauter:
                while sortie and sortie[-1].lstrip().startswith('#'):
                    sortie.pop()
                continue
        if sauter:
            if l.strip() == '':
                sauter = False
                if sortie and sortie[-1].strip() == '':
                    continue
                sortie.append(l)
            continue
        sortie.append(l)
    return '\n'.join(sortie)


def paquets(lock):
    """Ensemble des (nom, version, source, empreinte) d'un Cargo.lock."""
    res = set()
    for bloc in lock.split('[[package]]')[1:]:
        def champ(c):
            m = re.search(r'^%s = "([^"]*)"$' % c, bloc, re.M)
            return m.group(1) if m else None
        nom, version = champ('name'), champ('version')
        if not nom or not version:
            raise SystemExit('bloc [[package]] sans nom ou version')
        res.add((nom, version, champ('source'), champ('checksum')))
    return res


def main():
    if len(sys.argv) >= 4 and sys.argv[1] == 'espace':
        textes = [lire('%s/crates/%s/Cargo.toml' % (sys.argv[3], c)) for c in sys.argv[4:]]
        with open(sys.argv[3] + '/Cargo.toml', 'w', encoding='utf-8', newline='\n') as f:
            f.write(espace(lire(sys.argv[2]), sys.argv[4:], textes))
        return 0
    if len(sys.argv) == 3 and sys.argv[1] == 'profils':
        chemin = sys.argv[2] + '/Cargo.toml'
        noms = {p[0] for p in paquets(lire(sys.argv[2] + '/Cargo.lock'))}
        texte = profils(lire(chemin), noms)
        with open(chemin, 'w', encoding='utf-8', newline='\n') as f:
            f.write(texte)
        return 0
    if len(sys.argv) == 4 and sys.argv[1] == 'controle':
        hub, export = paquets(lire(sys.argv[2])), paquets(lire(sys.argv[3]))
        ecarts = sorted(export - hub, key=lambda p: (p[0], p[1]))
        for nom, version, source, _ in ecarts:
            print('paquet absent du Cargo.lock du hub : %s %s (%s)' % (nom, version, source or 'local'))
        if ecarts:
            return 1
        print('Cargo.lock : %d paquets, tous identiques à ceux du hub (%d retirés : propres au hub)'
              % (len(export), len(hub - export)))
        return 0
    if len(sys.argv) == 5 and sys.argv[1] == 'apropos':
        avant, apres = apropos(sys.argv[2], sys.argv[3]), apropos(sys.argv[2], sys.argv[4])
        for n, v in sorted(apres - avant):
            print('bibliothèque ajoutée à « À propos » : %s %s' % (n, v))
        if apres - avant:
            return 1
        retirees = sorted(avant - apres)
        print('« À propos » de la Station : %d bibliothèques, %d retirées (activées par le hub '
              'seulement, jamais compilées dans la Station) : %s'
              % (len(apres), len(retirees), ', '.join('%s %s' % r for r in retirees) or 'aucune'))
        return 0
    raise SystemExit(__doc__)


def apropos(gen_ui, racine):
    """Liste (nom, version) de la page « À propos », calculée par gen_ui.py de la Station C."""
    import json
    import os
    import runpy
    import tempfile
    # gen_ui.py écrit toujours sa page (fichier provisoire, puis remplacement) : sa sortie va dans
    # un dossier jetable. Avec /dev/null pour sortie, un export lancé en administrateur
    # remplaçait /dev/null par un fichier ordinaire (vu le 10/12/2026).
    argv = sys.argv
    with tempfile.TemporaryDirectory() as d:
        sys.argv = ['gen_ui.py', racine, os.path.join(d, 'st_ui_files.c')]
        try:
            g = runpy.run_path(gen_ui, run_name='apropos')
        finally:
            sys.argv = argv
    return {(n, v) for n, v, _ in json.loads(g['bibliotheques']())}


if __name__ == '__main__':
    sys.exit(main())
