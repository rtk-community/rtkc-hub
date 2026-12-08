#!/usr/bin/env python3
"""Contre-épreuve des références figées du hub Rust (tests/reference-rust, sortie du Rust, étape 4).

Sur une copie jetable de tools/, src/ et tests/reference-rust/, l'essai vérifie que les contrôles
de `make check` qui lisent les références (reference-rust-check, sql-rust-check, pages-check,
mcp-tools-check, routes-check) :
  1. passent sur la copie intacte ;
  2. échouent quand un fichier de référence est changé sans son LISEZ-MOI (référence falsifiée) ;
  3. échouent quand une référence est falsifiée ET son LISEZ-MOI réécrit en accord (la référence
     ne suit plus le C) ;
  4. échouent quand le C change (src/…) alors que la référence est intacte ;
  5. échouent quand un fichier est ajouté ou retiré d'un jeu.
Aucun fichier du dépôt n'est modifié.
"""
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
HUB = ICI.parent
PY = sys.executable

# jeu → (fichier de référence, fichier C qu'il doit égaler ou None pour les routes)
JEUX = {
    'sql-rust': ('sql_rust.h', 'src/sql_rust.h'),
    'pages-rust': ('pages_rust.h', 'src/pages_rust.h'),
    'mcp-tools': ('mcp_tools.h', 'src/mcp_tools.h'),
    'routes': ('routes.json', 'src/routes_table.c'),
}


def controle(w, jeu):
    """Rejoue le contrôle de make check propre au jeu, dans la copie w ; True si vert."""
    ref = f'tests/reference-rust/{jeu}'
    r = subprocess.run([PY, '-I', 'tools/reference_rust.py', 'verifier', ref], cwd=w,
                       capture_output=True, text=True)
    if r.returncode != 0:
        return False
    fref, fc = JEUX[jeu]
    if jeu == 'routes':
        r = subprocess.run([PY, '-I', 'tools/routes_rust.py', '--reference', f'{ref}/{fref}',
                            '--verifier', fc], cwd=w, capture_output=True, text=True)
        return r.returncode == 0
    return (Path(w) / ref / fref).read_bytes() == (Path(w) / fc).read_bytes()


def copie(dst):
    shutil.copytree(HUB / 'tools', dst / 'tools', ignore=shutil.ignore_patterns('__pycache__'))
    shutil.copytree(HUB / 'tests' / 'reference-rust', dst / 'tests' / 'reference-rust')
    (dst / 'src').mkdir()
    for _, fc in JEUX.values():
        shutil.copy2(HUB / fc, dst / fc)


def falsifier(f):
    """Change le contenu de f sans changer sa taille de façon visible au premier regard."""
    b = bytearray(f.read_bytes())
    if f.suffix == '.json':
        # une méthode de route change : le JSON reste valide, seule la donnée ment
        t = b.decode('utf-8')
        i = t.index('"GET"')
        t = t[:i] + '"PUT"' + t[i + 5:]
        f.write_text(t, encoding='utf-8')
        return
    i = b.index(b'"', len(b) // 2) + 1
    b[i] = ord('Z') if b[i] != ord('Z') else ord('Y')
    f.write_bytes(bytes(b))


def changer_c(f):
    t = f.read_text(encoding='utf-8')
    if f.name == 'routes_table.c':
        # une route Rust disparaît de la table C
        lignes = t.splitlines(keepends=True)
        for i, l in enumerate(lignes):
            if '{"GET", "/api/v1/' in l:
                del lignes[i]
                break
        else:
            raise SystemExit('essai_reference_rust : aucune route GET /api/v1/ dans routes_table.c')
        f.write_text(''.join(lignes), encoding='utf-8')
        return
    falsifier(f)


def resigner(w, jeu):
    lm = Path(w) / 'tests' / 'reference-rust' / jeu / 'LISEZ-MOI'
    t = lm.read_text(encoding='utf-8')
    sys.path.insert(0, str(Path(w) / 'tools'))
    import reference_rust
    tete = t.split(reference_rust.DEBUT_SOMMES, 1)[0]
    lignes = [f'{reference_rust.somme(f)}  {f.relative_to(lm.parent)}' for f in reference_rust.fichiers(lm.parent)]
    lm.write_text(tete + reference_rust.DEBUT_SOMMES + '\n\n' + '\n'.join(lignes) + '\n', encoding='utf-8')
    sys.path.pop(0)


def main():
    echecs = []
    n = 0

    def attendu(nom, vert_attendu, w, jeu):
        nonlocal n
        n += 1
        vert = controle(w, jeu)
        etat = 'vert' if vert else 'rouge'
        ok = vert == vert_attendu
        print(f"{'OK' if ok else 'ÉCHEC'} {jeu} : {nom} → {etat}")
        if not ok:
            echecs.append(f'{jeu} : {nom}')

    for jeu, (fref, fc) in JEUX.items():
        with tempfile.TemporaryDirectory(prefix='essai-ref-rust-') as t:
            w = Path(t)
            copie(w)
            attendu('copie intacte', True, w, jeu)
            ref = w / 'tests' / 'reference-rust' / jeu / fref
            sauve = ref.read_bytes()
            falsifier(ref)
            attendu('référence falsifiée, LISEZ-MOI inchangé', False, w, jeu)
            resigner(w, jeu)
            attendu('référence falsifiée, LISEZ-MOI réécrit en accord', False, w, jeu)
            ref.write_bytes(sauve)
            resigner(w, jeu)
            attendu('référence remise', True, w, jeu)
            changer_c(w / fc)
            attendu('C changé, référence intacte', False, w, jeu)
            shutil.copy2(HUB / fc, w / fc)
            (ref.parent / 'en-plus.txt').write_text('x\n', encoding='utf-8')
            attendu('fichier en plus dans le jeu', False, w, jeu)
            (ref.parent / 'en-plus.txt').unlink()
            ref.unlink()
            attendu('fichier de référence retiré', False, w, jeu)
    print(f'essai-reference-rust : {n} cas, {len(echecs)} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
