#!/usr/bin/env python3
"""Références figées du hub Rust (sortie du Rust, étape 4 : docs/hub-c/sortie-du-rust.md).

Avant de quitter le dépôt, le hub Rust a produit une dernière fois les résultats que les preuves
comparaient au C ; ils sont rangés dans tests/reference-rust/<jeu>/, chaque jeu avec un LISEZ-MOI
qui donne la commande exacte, le commit du Rust, la date et la somme SHA-256 de chaque fichier.

  reference_rust.py lisez-moi DOSSIER --commande "…" --commit SHA [--date AAAA-MM-JJ] [--note "…"]
      écrit (ou réécrit) le LISEZ-MOI du jeu, sommes comprises
  reference_rust.py verifier [DOSSIER…]
      chaque fichier d'un jeu a la somme écrite dans son LISEZ-MOI, et aucun fichier n'est en plus
      ou en moins (défaut : tous les jeux de tests/reference-rust) ; ce que tests/reference-rust/LISEZ-MOI
      déclare absent de cette copie est listé, et ne doit pas être là
  reference_rust.py exiger CIBLE CHEMIN
      échec clair (« jeu figé absent de cette copie ») si CHEMIN, un jeu ou un fichier figé, manque

Les pilotes chargent un jeu par `charger(dossier)`, qui refait cette vérification : une référence
abîmée ou changée sans son LISEZ-MOI arrête la preuve au lieu de la fausser.
"""
import argparse
import datetime
import hashlib
import json
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
RACINE_REF = ICI.parent / 'tests' / 'reference-rust'
DEBUT_SOMMES = '## Sommes SHA-256'


LISEZ_MOI_COPIE = RACINE_REF / 'LISEZ-MOI'
DEBUT_ABSENTS = '## Absents de cette copie'


def absents_declares(lm=None):
    """{chemin relatif à tests/reference-rust : raison} des jeux ou fichiers figés que cette copie
    n'a pas (section « Absents de cette copie » de tests/reference-rust/LISEZ-MOI, lignes
    « - `chemin` : raison »)."""
    lm = Path(lm or LISEZ_MOI_COPIE)
    if not lm.exists():
        return {}
    t = lm.read_text(encoding='utf-8')
    if DEBUT_ABSENTS not in t:
        return {}
    out = {}
    for l in t.split(DEBUT_ABSENTS, 1)[1].split('\n## ', 1)[0].splitlines():
        m = l.strip()
        if m.startswith('- `') and '`' in m[3:]:
            chemin, _, reste = m[3:].partition('`')
            out[chemin] = reste.lstrip(' :').strip()
    return out


def exiger(cible, chemin):
    """Arrête la preuve `cible`, clairement, si le jeu ou le fichier figé `chemin` manque."""
    p = Path(chemin)
    if p.exists():
        return
    try:
        rel = p.resolve().relative_to(RACINE_REF.resolve()).as_posix()
    except ValueError:
        rel = str(p)
    raison = absents_declares().get(rel)
    raise SystemExit(f'{cible} : jeu figé absent de cette copie ({rel}'
                     f'{" : " + raison if raison else ", absence non déclarée"} ; voir tests/reference-rust/LISEZ-MOI)')


def somme(f):
    return hashlib.sha256(Path(f).read_bytes()).hexdigest()


def fichiers(d):
    return sorted(p for p in Path(d).rglob('*') if p.is_file() and p.name != 'LISEZ-MOI')


def sommes_ecrites(d):
    lm = Path(d) / 'LISEZ-MOI'
    if not lm.exists():
        raise SystemExit(f'{d} : LISEZ-MOI absent')
    t = lm.read_text(encoding='utf-8')
    if DEBUT_SOMMES not in t:
        raise SystemExit(f'{lm} : section « {DEBUT_SOMMES} » absente')
    out = {}
    for l in t.split(DEBUT_SOMMES, 1)[1].splitlines():
        x = l.strip().split('  ', 1)
        if len(x) == 2 and len(x[0]) == 64:
            out[x[1]] = x[0]
    return out


def verifier_jeu(d):
    """Liste des défauts du jeu (vide : le jeu est intact)."""
    d = Path(d)
    attendu = sommes_ecrites(d)
    vus = {f.relative_to(d).as_posix(): somme(f) for f in fichiers(d)}
    defauts = []
    for nom in sorted(set(attendu) | set(vus)):
        if nom not in vus:
            defauts.append(f'{d.name}/{nom} : absent (écrit dans LISEZ-MOI)')
        elif nom not in attendu:
            defauts.append(f'{d.name}/{nom} : fichier en plus, sans somme dans LISEZ-MOI')
        elif vus[nom] != attendu[nom]:
            defauts.append(f'{d.name}/{nom} : somme {vus[nom][:16]}… ≠ {attendu[nom][:16]}… (LISEZ-MOI)')
    return defauts


def charger(d):
    """Vérifie le jeu `d` et rend son dossier ; arrête la preuve si le jeu est abîmé."""
    d = Path(d)
    defauts = verifier_jeu(d)
    if defauts:
        for x in defauts:
            print(f'RÉFÉRENCE ABÎMÉE {x}')
        raise SystemExit(f'{d} : référence Rust figée abîmée, preuve arrêtée')
    return d


def lire_json(d, nom):
    return json.loads((Path(d) / nom).read_text(encoding='utf-8'))


def ecrire_json(d, nom, v):
    Path(d).mkdir(parents=True, exist_ok=True)
    (Path(d) / nom).write_text(json.dumps(v, ensure_ascii=False, indent=0, sort_keys=False) + '\n', encoding='utf-8')


def lisez_moi(d, commande, commit, date=None, note=''):
    d = Path(d)
    date = date or datetime.date.today().isoformat()
    lignes = [f'# Référence figée du hub Rust : {d.name}', '',
              'Produite une dernière fois par le hub Rust avant son retrait du dépôt (décision du propriétaire',
              'du 16/12/2026 : « fige les résultats du Rust et supprime-le » ; docs/hub-c/sortie-du-rust.md).',
              'Entrées synthétiques seulement (aucune donnée réelle).', '',
              f'- Commande : `{commande}`', f'- Commit du Rust : `{commit}`', f'- Date : {date}']
    if note:
        lignes += ['', note]
    lignes += ['', DEBUT_SOMMES, '']
    for f in fichiers(d):
        lignes.append(f'{somme(f)}  {f.relative_to(d).as_posix()}')
    (d / 'LISEZ-MOI').write_text('\n'.join(lignes) + '\n', encoding='utf-8')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sp = ap.add_subparsers(dest='cmd', required=True)
    p = sp.add_parser('lisez-moi')
    p.add_argument('dossier')
    p.add_argument('--commande', required=True)
    p.add_argument('--commit', required=True)
    p.add_argument('--date')
    p.add_argument('--note', default='')
    p = sp.add_parser('verifier')
    p.add_argument('dossiers', nargs='*')
    p = sp.add_parser('exiger')
    p.add_argument('cible')
    p.add_argument('chemin')
    a = ap.parse_args()
    if a.cmd == 'lisez-moi':
        lisez_moi(a.dossier, a.commande, a.commit, a.date, a.note)
        return 0
    if a.cmd == 'exiger':
        exiger(a.cible, a.chemin)
        return 0
    ds = [Path(x) for x in a.dossiers] or sorted(x for x in RACINE_REF.iterdir() if x.is_dir())
    defauts, n = [], 0
    for d in ds:
        defauts += verifier_jeu(d)
        n += len(fichiers(d))
    absents = absents_declares()
    if not a.dossiers:
        for chemin in absents:
            if (RACINE_REF / chemin).exists():
                defauts.append(f'{chemin} : déclaré absent de cette copie (LISEZ-MOI) mais présent')
    for x in defauts:
        print(f'ÉCHEC {x}')
    if absents and not a.dossiers:
        print(f'reference-rust-check : absents de cette copie (tests/reference-rust/LISEZ-MOI) : '
              f'{", ".join(absents)}')
    print(f'reference-rust-check : {len(ds)} jeux, {n} fichiers, {len(defauts)} défaut(s)')
    return 1 if defauts else 0


if __name__ == '__main__':
    sys.exit(main())
