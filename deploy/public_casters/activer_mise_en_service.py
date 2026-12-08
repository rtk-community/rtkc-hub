#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Activation du frontal public (casters publics) : À BLANC SANS OPTION EXPLICITE.

Sans --appliquer, ce script n'écrit rien et ne lance rien : il affiche ce qu'il ferait, étape par
étape, et sort avec le code 3. C'est le comportement par défaut (AGENTS.md § 5 : certificats de
production, DNS réel et routeur ne s'activent qu'avec l'accord du propriétaire).

Avec --appliquer, et seulement si les deux noms donnent déjà l'adresse publique dans le DNS
(contrôle en lecture fait juste avant) :

  1. copie de .env en .env.avant-casters-publics-<date> (droits 0600) ;
  2. écriture dans .env : PUBLIC_NTRIP_NAME, PUBLIC_API_NAME, ACME_EMAIL, ACME_STAGING (1, ACME
     de préproduction, sauf --certificat-reel), HUB_PUBLIC_CASTER_HOST, HUB_PUBLIC_CASTER_PORT=443,
     HUB_TRUSTED_PROXIES et HUB_FRONTAL_CHECK (frontal <préfixe>.2, une valeur personnelle de
     HUB_TRUSTED_PROXIES est gardée), profil « public » ajouté à COMPOSE_PROFILES ;
  3. docker compose up -d (frontal, certbot, et le back-office relit ses variables).

Il ne touche JAMAIS au DNS (les enregistrements se créent à la main chez le registraire ou
l'hébergeur du nom), ni au routeur, ni au pare-feu de l'hébergeur : ce sont des étapes de la
procédure, faites par l'installateur avec l'accord du propriétaire.

Usage :
  activer_mise_en_service.py --cas vps|dedie|maison --dossier-hub DOSSIER --nom-ntrip NOM
      --nom-api NOM --courriel-acme ADRESSE --ip-publique IP [--resolveur IP[:PORT]]
      [--certificat-reel] [--appliquer] [--docker COMMANDE]

Codes : 0 appliqué, 1 refusé (contrôle préalable, fichier), 2 usage, 3 à blanc (rien fait).
"""
import argparse
import datetime
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import controle_mise_en_service as cms  # noqa: E402

COURRIEL = re.compile(r'^[^@\s"\'`$\\]{1,64}@[A-Za-z0-9.-]{1,253}\.[A-Za-z]{2,63}$')
PREFIXE_DEFAUT = '172.31.254'


def lire_env(chemin):
    vals = {}
    for ligne in chemin.read_text(encoding='utf-8').splitlines():
        m = re.match(r'^([A-Z0-9_]+)=(.*)$', ligne)
        if m:
            vals[m.group(1)] = m.group(2)
    return vals


def prefixe_ok(p):
    m = re.match(r'^(\d{1,3})\.(\d{1,3})\.(\d{1,3})$', p)
    if not m or any(len(x) > 1 and x[0] == '0' for x in m.groups()):
        return False
    a, b, c = (int(x) for x in m.groups())
    if c > 255:
        return False
    return a == 10 and b <= 255 or a == 172 and 16 <= b <= 31 or a == 192 and b == 168


def plan(a, env):
    """Liste des changements de .env (clé, ancienne, nouvelle) et des commandes."""
    prefixe = env.get('FRONTAL_SUBNET_PREFIX') or PREFIXE_DEFAUT
    if not prefixe_ok(prefixe):
        raise ValueError(f'FRONTAL_SUBNET_PREFIX invalide dans .env : {prefixe!r}')
    voulu = {
        'PUBLIC_NTRIP_NAME': a.nom_ntrip.rstrip('.'),
        'PUBLIC_API_NAME': a.nom_api.rstrip('.'),
        'ACME_EMAIL': a.courriel_acme,
        'ACME_STAGING': '0' if a.certificat_reel else '1',
        'HUB_PUBLIC_CASTER_HOST': a.nom_ntrip.rstrip('.'),
        'HUB_PUBLIC_CASTER_PORT': '443',
        'HUB_FRONTAL_CHECK': f'{prefixe}.2:443',
    }
    if not env.get('HUB_TRUSTED_PROXIES'):
        voulu['HUB_TRUSTED_PROXIES'] = f'{prefixe}.2'
    profils = [p for p in env.get('COMPOSE_PROFILES', '').split(',') if p]
    if 'public' not in profils:
        voulu['COMPOSE_PROFILES'] = ','.join(profils + ['public'])
    changements = [(k, env.get(k), v) for k, v in voulu.items() if env.get(k) != v]
    commandes = [a.docker.split() + ['compose', 'up', '-d']]
    return changements, commandes


def ecrire_env(chemin, changements):
    texte = chemin.read_text(encoding='utf-8')
    lignes = texte.splitlines()
    for cle, _, nouvelle in changements:
        motif = re.compile(rf'^{cle}=')
        for i, l in enumerate(lignes):
            if motif.match(l):
                lignes[i] = f'{cle}={nouvelle}'
                break
        else:
            lignes.append(f'{cle}={nouvelle}')
    tmp = chemin.with_name(chemin.name + '.tmp-casters-publics')
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd, 'w', encoding='utf-8') as f:
        f.write('\n'.join(lignes) + '\n')
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, chemin)


def analyser(argv):
    p = argparse.ArgumentParser(description='Activation du frontal public : à blanc sans --appliquer.')
    p.add_argument('--cas', choices=cms.CAS, required=True)
    p.add_argument('--dossier-hub', required=True, type=Path)
    p.add_argument('--nom-ntrip', required=True)
    p.add_argument('--nom-api', required=True)
    p.add_argument('--courriel-acme', required=True)
    p.add_argument('--ip-publique', required=True)
    p.add_argument('--resolveur', type=cms.adresse_port, default=None)
    p.add_argument('--certificat-reel', action='store_true',
                   help='certificat Let\'s Encrypt de production (sinon : préproduction, ACME_STAGING=1)')
    p.add_argument('--appliquer', action='store_true', help='faire vraiment (sans elle : rien n\'est fait)')
    p.add_argument('--docker', default='docker', help=argparse.SUPPRESS)
    p.add_argument('--delai', type=float, default=5.0, help=argparse.SUPPRESS)
    a = p.parse_args(argv)
    for quoi, nom in (('--nom-ntrip', a.nom_ntrip), ('--nom-api', a.nom_api)):
        if not cms.NOM_DNS.match(nom):
            p.error(f'{quoi} : nom DNS complet attendu')
        if cms.NOMS_EXEMPLE.search(nom):
            p.error(f'{quoi} : « {nom} » est un nom d\'exemple de la documentation')
    if a.nom_ntrip.rstrip('.').lower() == a.nom_api.rstrip('.').lower():
        p.error('--nom-ntrip et --nom-api doivent différer (le frontal aiguille par le nom)')
    if not COURRIEL.match(a.courriel_acme) or cms.NOMS_EXEMPLE.search(a.courriel_acme.split('@')[1]):
        p.error('--courriel-acme : adresse de contact réelle attendue')
    if cms.classe_adresse(a.ip_publique) == 'invalide':
        p.error('--ip-publique : adresse IP attendue')
    if a.resolveur is None:
        a.resolveur = cms.resolveur_systeme()
    return a


def main(argv=None):
    a = analyser(sys.argv[1:] if argv is None else argv)
    env_chemin = a.dossier_hub / '.env'
    if not env_chemin.is_file() or env_chemin.is_symlink():
        print(f'refusé : {env_chemin} absent (installer le hub d\'abord : deploy/install.sh)', file=sys.stderr)
        return 1
    try:
        env = lire_env(env_chemin)
        changements, commandes = plan(a, env)
    except (OSError, ValueError) as e:
        print(f'refusé : {e}', file=sys.stderr)
        return 1

    print(f'Cas choisi : {a.cas}. Ce script ne touche ni au DNS, ni au routeur, ni au pare-feu de '
          'l\'hébergeur.')
    print('Contrôle préalable (lecture seule) : les deux noms doivent déjà donner l\'adresse publique.')
    serveur, port = a.resolveur
    dns_ok = True
    for nom in (a.nom_ntrip, a.nom_api):
        try:
            v4 = cms.question_dns(nom, 1, serveur, port, a.delai)
        except (OSError, ValueError) as e:
            v4, err = None, str(e)
        if v4 == [a.ip_publique]:
            print(f'  OK     {nom} → {a.ip_publique}')
        else:
            dns_ok = False
            print(f'  ÉCHEC  {nom} → {", ".join(v4) if v4 else (err if v4 is None else "aucune adresse")} ; '
                  f'attendu {a.ip_publique}')
    print('Ce qui serait fait :' if not a.appliquer else 'Ce qui va être fait :')
    date = datetime.datetime.now().strftime('%Y%m%dT%H%M%S')
    copie = env_chemin.with_name(f'.env.avant-casters-publics-{date}')
    print(f'  1. copie de {env_chemin} en {copie} (droits 0600)')
    if changements:
        print(f'  2. {len(changements)} ligne(s) de .env :')
        for cle, avant, apres in changements:
            print(f'       {cle} : {avant if avant is not None else "(absente)"} → {apres}')
    else:
        print('  2. .env déjà à jour, rien à écrire')
    for c in commandes:
        print(f'  3. dans {a.dossier_hub} : {" ".join(c)}')
    if not a.certificat_reel:
        print('  Certificat : ACME de préproduction (ACME_STAGING=1), refusé par les rovers ; une fois '
              'tout vérifié, relancer avec --certificat-reel (accord du propriétaire).')
    if not a.appliquer:
        print('\nÀ BLANC : rien n\'a été écrit ni lancé. Ajouter --appliquer pour le faire.')
        return 3
    if not dns_ok:
        print('\nrefusé : le DNS ne donne pas encore l\'adresse publique pour les deux noms ; '
              'rien n\'a été écrit (voir l\'étape DNS de la procédure).', file=sys.stderr)
        return 1
    try:
        shutil.copy2(env_chemin, copie)
        os.chmod(copie, 0o600)
        if changements:
            ecrire_env(env_chemin, changements)
    except OSError as e:
        print(f'refusé : écriture impossible ({e})', file=sys.stderr)
        return 1
    for c in commandes:
        r = subprocess.run(c, cwd=a.dossier_hub)
        if r.returncode != 0:
            print(f'échec de « {" ".join(c)} » (code {r.returncode}) ; .env d\'avant : {copie}', file=sys.stderr)
            return 1
    print('\nFait. Attendre quelques minutes (certificat), puis lancer controle_mise_en_service.py, '
          'depuis le serveur puis depuis l\'extérieur.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
