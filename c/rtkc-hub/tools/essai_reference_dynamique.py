#!/usr/bin/env python3
"""Contre-épreuve des références figées des preuves en service (sortie du Rust, étape 4).

`make verif-integration`, `make verif-hub-complet` et `make verif-csp` comparent le hub C au côté
Rust figé dans tests/reference-rust/. Cet essai montre que chaque comparaison attrape ce qu'elle doit
attraper (verif-integration sur un essai court, audit_exterieur::f05_connexion_avec_quota) :

  1. témoin : référence intacte, hub C du dépôt                       → 0 écart (code 0) ;
  2. référence falsifiée (un code HTTP changé), LISEZ-MOI non réécrit  → preuve refusée (sommes) ;
  3. référence falsifiée, LISEZ-MOI réécrit en accord                  → écart (code 1) ;
  4-6. hub C changé : une copie des sources construite à part :
     - message des réponses 429 : « dépassé » au lieu de « atteint » (les contrôles de l'essai ne lisent
       que les codes) → verif-integration : écart ;
     - en-tête de la blocklist générée pour le caster : « ne pas modifier » au lieu de « ne pas
       éditer » → verif-hub-complet : écart (fichiers du caster) ;
     - /charte.css : un octet changé à taille constante → verif-csp : échec de parité avec le Rust.
       /vie-privee est désormais propre au C : répondre 200 quand la page est éteinte doit
       également être détecté, dans les deux modes.

Banc (étape 5 : `make banc` rejoue la référence figée tests/reference-rust/banc, hub C seul), sur
le scénario BANC_SCENARIO :
  7. témoin : référence intacte, hub C du dépôt                       → 0 écart (code 0) ;
  8. référence falsifiée (un code HTTP du Rust changé), LISEZ-MOI non réécrit → preuve refusée ;
  9. référence falsifiée, LISEZ-MOI réécrit en accord                  → écart (code 1) ;
  10. hub C changé (le même que 4-6 : message des 429 « dépassé »)     → écart (code 1) ;
  11. base du hub C changée juste avant le relevé final (--mutation-c) → écart sur la base.

    python3 -I tools/essai_reference_dynamique.py [--c build/mh-backoffice-san] [--caster CHEMIN]
                                                  [--banc-seul | --reference DOSSIER]

Long (une construction du hub C assaini et six passages de pilotes) : hors de `make check`,
lancé par `make essai-reference-dynamique`. Rien du dépôt n'est modifié (copies dans un dossier
jetable).
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ICI = Path(__file__).resolve().parent
HUB = ICI.parent
RACINE = HUB.parents[1]
REF = HUB / 'tests' / 'reference-rust' / 'verif-integration'
ESSAI = 'audit_exterieur::f05_connexion_avec_quota'
FICHIER = 'audit_exterieur__f05_connexion_avec_quota.json'
REF_BANC = HUB / 'tests' / 'reference-rust' / 'banc'
BANC_SCENARIO = 'courriel'  # 18 requêtes, dont un 429 « quota de requêtes atteint » (resp.c)


MUTATIONS = [
    ('resp.c', '"quota de requêtes atteint : réessayer dans %ld s"', '"quota de requêtes dépassé : réessayer dans %ld s"'),
    ('castercfg.c', '"# Fichier généré par le Hub de RTK Community — ne pas éditer (voir blocklist de départ)\\n"',
     '"# Fichier généré par le Hub de RTK Community — ne pas modifier (voir blocklist de départ)\\n"'),
    ('routes_static.c', 'long liens = liens_manuel(',
     'if (files[F_CHARTE].len)\n\t\tfiles[F_CHARTE].data[0] ^= 1;\n\tlong liens = liens_manuel('),
    ('routes_static.c', 'mh_publiques_vie_privee(c);', 'mh_publiques_vie_privee(c);\n\tc->resp.status = 200;'),
]


def lancer(cmd, journal, timeout=3600):
    env = dict(os.environ, VERIF_DIR=os.environ.get('VERIF_DIR', '/var/tmp/hubc-essai-ref-dyn'))
    r = subprocess.run(cmd, cwd=HUB, env=env, capture_output=True, text=True, timeout=timeout)
    Path(journal).write_text(r.stdout + '\n--- stderr\n' + r.stderr)
    return r.returncode, r.stdout + r.stderr


def pilote(ref, c, journal):
    env = dict(os.environ, VERIF_DIR=os.environ.get('VERIF_DIR', '/var/tmp/hubc-essai-ref-dyn'))
    r = subprocess.run([sys.executable, '-I', str(ICI / 'verif_integration.py'), 'rejouer', '--reference', str(ref),
                        '--c', str(c), ESSAI], cwd=HUB, env=env, capture_output=True, text=True, timeout=1800)
    Path(journal).write_text(r.stdout + '\n--- stderr\n' + r.stderr)
    return r.returncode, r.stdout + r.stderr


def resigner(d):
    sys.path.insert(0, str(ICI))
    import reference_rust
    lm = (Path(d) / 'LISEZ-MOI').read_text(encoding='utf-8')
    tete = lm.split(reference_rust.DEBUT_SOMMES, 1)[0]
    lignes = [f'{reference_rust.somme(f)}  {f.relative_to(d)}' for f in reference_rust.fichiers(d)]
    (Path(d) / 'LISEZ-MOI').write_text(tete + reference_rust.DEBUT_SOMMES + '\n\n' + '\n'.join(lignes) + '\n',
                                       encoding='utf-8')


def falsifier(d):
    """Le premier code 429 relevé côté Rust devient 428."""
    f = Path(d) / FICHIER
    v = json.loads(f.read_text(encoding='utf-8'))
    for nom, rep in v['releve']:
        if isinstance(rep, dict) and rep.get('statut') == 429:
            rep['statut'] = 428
            break
    else:
        raise SystemExit(f'{f} : aucun 429 dans le relevé, falsification impossible')
    f.write_text(json.dumps(v, ensure_ascii=False, indent=0, sort_keys=True) + '\n', encoding='utf-8')


def banc(ref, c, journal, *options):
    """banc.py rejouer (hub C seul) sur BANC_SCENARIO, dans un banc à part (BANC_DIR)."""
    env = dict(os.environ, BANC_DIR=os.environ.get('BANC_ESSAI_DIR', '/var/tmp/hubc-essai-banc-fige'))
    subprocess.run([sys.executable, '-I', str(HUB / 'banc' / 'banc.py'), 'preparer'], cwd=HUB, env=env,
                   capture_output=True, timeout=600, check=True)
    r = subprocess.run([sys.executable, '-I', str(HUB / 'banc' / 'banc.py'), 'rejouer', '--cote', 'c', '--hub', str(c),
                        '--reference', str(ref), *options, BANC_SCENARIO], cwd=HUB, env=env, capture_output=True,
                       text=True, timeout=3600)
    Path(journal).write_text(r.stdout + '\n--- stderr\n' + r.stderr)
    return r.returncode, r.stdout + r.stderr


def banc_arreter():
    env = dict(os.environ, BANC_DIR=os.environ.get('BANC_ESSAI_DIR', '/var/tmp/hubc-essai-banc-fige'))
    subprocess.run([sys.executable, '-I', str(HUB / 'banc' / 'banc.py'), 'arreter'], cwd=HUB, env=env,
                   capture_output=True, timeout=120)


def banc_falsifier(d):
    """Dans la référence du scénario BANC_SCENARIO, le premier code 429 du Rust devient 428."""
    import gzip
    f = Path(d) / 'scenarios' / f'{BANC_SCENARIO}.json.gz'
    v = json.loads(gzip.decompress(f.read_bytes()).decode('utf-8'))
    for rep in v['releves'].values():
        if isinstance(rep, dict) and rep.get('statut') == 429:
            rep['statut'] = 428
            break
    else:
        raise SystemExit(f'{f} : aucun 429 dans la référence, falsification impossible')
    f.write_bytes(gzip.compress(json.dumps(v, ensure_ascii=False, indent=0).encode('utf-8'), mtime=0))


def hub_mutant(w, mutations=MUTATIONS):
    """Copie du dépôt (liens vers tout sauf c/rtkc-hub, copié sans build/) avec les `mutations`
    (défaut : les MUTATIONS ci-dessus) ; construit build/mh-backoffice-san et mh-poller-san."""
    r = w / 'depot'
    (r / 'c').mkdir(parents=True)
    for x in RACINE.iterdir():
        if x.name not in ('c', '.git'):
            (r / x.name).symlink_to(x)
    for x in (RACINE / 'c').iterdir():
        if x.name != 'rtkc-hub':
            (r / 'c' / x.name).symlink_to(x)
    m = r / 'c' / 'rtkc-hub'
    shutil.copytree(HUB, m, ignore=shutil.ignore_patterns('build', 'build-*', '__pycache__'), symlinks=True)
    for nom, avant, apres in mutations:
        src = m / 'src' / nom
        t = src.read_text()
        if t.count(avant) != 1:
            raise SystemExit(f'{nom} : texte à changer introuvable ou en double, mutation impossible ({avant})')
        src.write_text(t.replace(avant, apres, 1))
    subprocess.run(['make', '-C', str(m), f'-j{os.cpu_count() or 2}', 'build/mh-backoffice-san', 'build/mh-poller-san'],
                   check=True, capture_output=True, timeout=3600)
    # Les autres programmes de la pile (non changés) : ceux du dépôt.
    for x in ('mh-qc-san', 'mh-transform-san', 'mh-host-san', 'mh-mcp-san', 'mh-gnss', 'mh-hubctl-san', 'mh-outil'):
        if not (m / 'build' / x).exists():
            (m / 'build' / x).symlink_to(HUB / 'build' / x)
    return m / 'build' / 'mh-backoffice-san'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--c', default=str(HUB / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--caster', default=str(RACINE / 'target' / 'caster-c23' / 'caster'))
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument('--banc-seul', action='store_true', help='seulement les cas du banc (7 à 11)')
    mode.add_argument('--reference', type=Path, default=REF, help='jeu figé de verif-integration')
    a = ap.parse_args()
    if not a.banc_seul:
        sys.path.insert(0, str(ICI))
        import reference_rust
        ref = a.reference.resolve()
        reference_rust.exiger('essai-reference-dynamique', ref)
        reference_rust.charger(ref)
    c = Path(a.c).resolve()
    sortie = HUB / 'build' / 'essai-reference-dynamique'
    sortie.mkdir(parents=True, exist_ok=True)
    echecs = []

    def cas(nom, ok, detail):
        print(f"{'OK' if ok else 'ÉCHEC'} {nom}", flush=True)
        if not ok:
            echecs.append(nom)
            print('   ' + '\n   '.join(detail.splitlines()[-15:]))

    with tempfile.TemporaryDirectory(prefix='essai-ref-dyn-', dir='/var/tmp') as t:
        w = Path(t)
        if a.banc_seul:
            # Le banc ne lit que la première (message des 429, cas 10) : les autres visent les
            # preuves en service (cas 4 à 6) et ne doivent pas l'empêcher de tourner.
            cas_banc(w, c, hub_mutant(w, MUTATIONS[:1]), sortie, cas)
            print(f'essai-reference-dynamique (banc) : 5 cas, {len(echecs)} échec(s) (journaux : {sortie})')
            return 1 if echecs else 0
        code, out = pilote(ref, c, sortie / '1-temoin.txt')
        cas('1. référence intacte, hub C du dépôt : 0 écart', code == 0 and ' 0 écart(s) Rust / C' in out, out)

        fausse = w / 'fausse'
        shutil.copytree(ref, fausse)
        falsifier(fausse)
        code, out = pilote(fausse, c, sortie / '2-falsifiee.txt')
        cas('2. référence falsifiée sans son LISEZ-MOI : preuve refusée',
            code != 0 and 'référence Rust figée abîmée' in out, out)

        resigner(fausse)
        code, out = pilote(fausse, c, sortie / '3-falsifiee-resignee.txt')
        cas('3. référence falsifiée, LISEZ-MOI réécrit : écart', code == 1 and 'ÉCART' in out and '428' in out, out)

        mutant = hub_mutant(w)
        code, out = pilote(ref, mutant, sortie / '4-c-change.txt')
        cas('4. hub C changé (message des 429 : « dépassé ») : verif-integration en écart',
            code == 1 and 'ÉCART' in out and 'dépassé' in out, out)

        code, out = lancer([sys.executable, '-I', str(ICI / 'verif_hub_complet.py'), '--reference',
                            str(HUB / 'tests' / 'reference-rust' / 'verif-hub-complet'), '--c-dir', str(mutant.parent),
                            '--caster', a.caster], sortie / '5-hub-complet-c-change.txt')
        cas('5. hub C changé (blocklist « ne pas modifier ») : verif-hub-complet en écart',
            code == 1 and 'ÉCART fichiers du caster' in out, out)

        code, out = lancer([sys.executable, '-I', str(ICI / 'verif_csp.py'), '--reference',
                            str(HUB / 'tests' / 'reference-rust' / 'verif-csp'), '--c', str(mutant), '--sans-navigateur'],
                           sortie / '6-csp-c-change.txt')
        cas('6. hub C changé : verif-csp détecte le corps de /charte.css et le statut de /vie-privee',
            code == 1 and all(
                f'ÉCHEC hub C ({mode}) GET /charte.css : même corps que le Rust' in out
                and f'ÉCHEC hub C ({mode}) GET /vie-privee : éteinte par défaut' in out
                for mode in ('rapport', 'bloquant')), out)
        cas_banc(w, c, mutant, sortie, cas)
    print(f'essai-reference-dynamique : 11 cas, {len(echecs)} échec(s) (journaux : {sortie})')
    return 1 if echecs else 0


def cas_banc(w, c, mutant, sortie, cas):
    """Cas 7 à 11 : make banc (référence figée du banc, hub C seul)."""
    try:
        code, out = banc(REF_BANC, c, sortie / '7-banc-temoin.txt')
        cas(f'7. banc, référence intacte, hub C du dépôt ({BANC_SCENARIO}) : 0 écart',
            code == 0 and ' identiques, 0 écarts' in out, out)

        fausse = w / 'banc-fausse'
        shutil.copytree(REF_BANC, fausse)
        banc_falsifier(fausse)
        code, out = banc(fausse, c, sortie / '8-banc-falsifiee.txt')
        cas('8. banc, référence falsifiée sans son LISEZ-MOI : preuve refusée',
            code != 0 and 'référence Rust figée abîmée' in out, out)

        resigner(fausse)
        code, out = banc(fausse, c, sortie / '9-banc-falsifiee-resignee.txt')
        cas('9. banc, référence falsifiée, LISEZ-MOI réécrit : écart',
            code == 1 and 'ÉCART' in out and '428' in out, out)

        code, out = banc(REF_BANC, mutant, sortie / '10-banc-c-change.txt')
        cas('10. banc, hub C changé (message des 429 : « dépassé ») : écart',
            code == 1 and 'ÉCART' in out and 'dépassé' in out, out)

        code, out = banc(REF_BANC, c, sortie / '11-banc-base-changee.txt', '--mutation-c',
                         "UPDATE users SET username = username || '-x' WHERE id = (SELECT min(id) FROM users)")
        cas('11. banc, base du hub C changée avant le relevé final : écart',
            code == 1 and 'ÉCART table users' in out, out)
    finally:
        banc_arreter()


if __name__ == '__main__':
    sys.exit(main())
