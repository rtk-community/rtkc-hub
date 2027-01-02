#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Les migrations déplacées gardent leurs numéros et leurs empreintes (sortie du Rust, étape 1).

À l'étape 4, crates/hub/migrations est passé dans c/rtkc-hub/migrations (git mv, aucun octet
changé). Une vraie base garde, dans _sqlx_migrations, le numéro et l'empreinte SHA-384 de chaque
migration appliquée ; le hub (C comme Rust) refuse de démarrer si une migration connue a changé.
Cet essai prouve que le déplacement ne casse pas une base existante :

  1. base jetable (tools/base_jetable.sh), migrations appliquées par mh-hubctl depuis l'ANCIEN
     dossier ;
  2. empreintes en base comparées à un calcul indépendant (hashlib.sha384 de chaque fichier) ;
  3. migrations copiées telles quelles dans un dossier au NOUVEAU nom, mh-hubctl relancé dessus :
     rien à appliquer, aucune erreur, table _sqlx_migrations identique ligne pour ligne ;
  4. contre-épreuve : une copie où un seul octet d'une migration appliquée a changé est refusée,
     et une copie où un fichier a été renuméroté aussi (migration connue absente ou inconnue) ;
  5. une sauvegarde faite avec ces migrations se restaure dans une version suivante dont les
     migrations viennent après ; un numéro libre repris après coup la fait refuser (règle tenue par
     scripts/migrations-figees.py).

  tools/base_jetable.sh python3 -I tools/essai_migrations_deplacees.py --hubctl build/mh-hubctl-san \
      --migrations migrations
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

passes, echecs = 0, []


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def psql(url, sql):
    r = subprocess.run(['psql', '-X', '-A', '-t', '-q', '-v', 'ON_ERROR_STOP=1', url, '-c', sql],
                       capture_output=True, text=True, check=True)
    return r.stdout


def table(url):
    return psql(url, 'SELECT version, description, success, encode(checksum, \'hex\') '
                     'FROM _sqlx_migrations ORDER BY version')


def migrer(hubctl, url, dossier, commande=('migrate',)):
    # Valeurs d'essai visiblement factices (Config::from_env les exige) ; rien ne sort de la machine.
    with tempfile.TemporaryDirectory() as t:
        return _migrer(hubctl, url, dossier, commande, t)


def _migrer(hubctl, url, dossier, commande, t):
    env = {'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'DATABASE_URL': url, 'HOME': t,
           'JWT_SECRET': 'essai-factice-essai-factice-essai-factice', 'ADMIN_PASSWORD': 'essai-factice-1',
           'MAPI_PASSWORD': 'essai-factice-2', 'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': '9',
           'CASTER_ADM_PORT': '9', 'UPSTREAM_HOST': '127.0.0.1', 'UPSTREAM_PORT': '9', 'WG_ENABLE': '0',
           'VBS_ENABLE': '0', 'MH_LOG': 'warn', 'CASTER_CONFIG_DIR': t, 'HUB_ARCHIVE_DIR': t,
           'HUB_DECIPEDE_DIR': t, 'HUB_UPDATES_DIR': t, 'HUB_TLS_DIR': t, 'SURVEY_DIR': t, 'WG_DIR': t,
           'MH_MIGRATIONS_DIR': str(dossier),
           'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
           'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'}
    r = subprocess.run([hubctl, *commande], capture_output=True, text=True, env=env, timeout=300)
    return r.returncode, (r.stdout + r.stderr).strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--hubctl', required=True)
    ap.add_argument('--migrations', required=True, help='dossier actuel des migrations')
    a = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL')
    if not url:
        sys.exit('MH_PUB_DB_URL absent : lancer par tools/base_jetable.sh')
    with tempfile.TemporaryDirectory() as t:
        ancien = Path(t) / 'crates' / 'hub' / 'migrations'
        nouveau = Path(a.migrations).resolve()
        shutil.copytree(nouveau, ancien)
        return verifier_deplacement(a.hubctl, url, ancien, nouveau)


def verifier_deplacement(hubctl, url, ancien, nouveau):
    fichiers = sorted(p for p in ancien.iterdir() if re.match(r'^\d+_.*\.sql$', p.name))
    verifier(f'{len(fichiers)} migrations lues dans {ancien}', len(fichiers) > 0)

    rc, sortie = migrer(hubctl, url, ancien)
    verifier('migrations appliquées depuis l\'ancien dossier', rc == 0, sortie[-300:])
    if rc != 0:
        print(f'essai_migrations_deplacees : {passes} vérifications, {len(echecs)} échec(s)')
        return 1
    avant = table(url)
    lignes = [l.split('|') for l in avant.strip().splitlines()]
    verifier('une ligne de suivi par migration', len(lignes) == len(fichiers), f'{len(lignes)} lignes')
    attendu = {int(p.name.split('_', 1)[0]): hashlib.sha384(p.read_bytes()).hexdigest() for p in fichiers}
    faux = [v for v, _, _, ck in lignes if attendu.get(int(v)) != ck]
    verifier('empreintes en base = SHA-384 des fichiers (calcul indépendant)', not faux, f'{faux[:5]}')

    with tempfile.TemporaryDirectory() as d:
        rc, sortie = migrer(hubctl, url, nouveau)
        verifier('nouveau dossier accepté par la base existante', rc == 0, sortie[-300:])
        verifier('rien d\'appliqué en plus, suivi identique ligne pour ligne', table(url) == avant)

        # Contre-épreuves : la base doit refuser une migration appliquée qui a changé.
        modif = Path(d) / 'modifiee'
        shutil.copytree(ancien, modif)
        cible = modif / fichiers[len(fichiers) // 2].name
        octets = bytearray(cible.read_bytes())
        octets[-1] = ord(' ') if octets[-1] != ord(' ') else ord('\n')
        cible.write_bytes(bytes(octets))
        rc, sortie = migrer(hubctl, url, modif)
        verifier(f'un octet changé dans {cible.name} : refusé', rc != 0, sortie[-200:])

        renum = Path(d) / 'renumerotee'
        shutil.copytree(ancien, renum)
        f0 = renum / fichiers[-1].name
        num, reste = fichiers[-1].name.split('_', 1)
        f0.rename(renum / f'{int(num) + 1000}_{reste}')
        rc, sortie = migrer(hubctl, url, renum)
        verifier(f'{fichiers[-1].name} renuméroté : refusé', rc != 0, sortie[-200:])
        verifier('suivi inchangé après les refus', table(url) == avant)

        # Version suivante du hub : la sauvegarde d'aujourd'hui se restaure si ses migrations viennent après
        # la dernière d'ici ; un numéro resté libre avant elle, repris ensuite, la ferait refuser.
        dernier = max(attendu)
        libre = next(v for v in range(dernier - 1, 0, -1) if v not in attendu)
        for v, accepte in ((dernier + 1, True), (libre, False)):
            suivante = Path(d) / f'suivante-{v}'
            shutil.copytree(ancien, suivante)
            (suivante / f'{v:04d}_version_suivante.sql').write_text('CREATE TABLE version_suivante (n int);\n')
            psql(url, 'CREATE DATABASE hub_restauration TEMPLATE ' + url.rsplit('/', 1)[1].split('?')[0])
            rc, sortie = migrer(hubctl, url, suivante, ('migrate-restore', 'finish', str(dernier)))
            verifier('sauvegarde restaurée dans une version suivante' if accepte
                     else 'numéro libre repris après coup : restauration refusée', (rc == 0) == accepte, sortie[-300:])
            psql(url, 'DROP DATABASE hub_restauration')

    print(f'essai_migrations_deplacees : {passes} vérifications, {len(echecs)} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
