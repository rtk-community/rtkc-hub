#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Réglages montrés aux rovers, avec un hub local et des données fabriquées."""
import argparse
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from essai_alertes_envois import ADMIN, ECHECS, login, requete, socle, verifier  # noqa: E402

NOM = 'essai_premier_rover'
CHEMIN = '/api/v1/rovers/browse'


def jouer(url, racine, binaire):
    def sql(texte):
        return socle.psql(url, NOM, texte)

    def ouvrir(**env):
        h = socle.Hub(binaire, url, NOM, racine / 'hub', dict(env, ADMIN_PASSWORD=ADMIN))
        try:
            if not h.attendre():
                raise RuntimeError('démarrage du hub impossible')
            jeton = login(h.port, 'admin', ADMIN, None)[1]['token']
            return h, jeton
        except BaseException:
            h.arreter()
            raise

    def fermer(h):
        verifier(h.arreter() == 0, 'arrêt propre')
        socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')

    def lecture(param='vue=liste&connexion=true'):
        statut, doc = requete(h.port, 'GET', CHEMIN + '?' + param, jeton=jeton)
        if statut != 200:
            raise RuntimeError(f'lecture des réglages impossible ({statut})')
        return doc

    def correspond(nom, port, tls, point='NEAR', compte=False):
        attendu = {'host': nom, 'port': port, 'tls': tls, 'mount': point, 'account': compte}
        lu = lecture().get('connection')
        verifier(lu == attendu, f'attendu {attendu}, obtenu {lu}')

    socle.psql(url, 'postgres', f'CREATE DATABASE {NOM}')
    h, jeton = ouvrir(HUB_LAN_ADDR='192.0.2.77', CASTER_PORT_PUBLIC='2210',
                      PUBLIC_NTRIP_NAME='inactif.example.org', COMPOSE_PROFILES='autre')
    try:
        verifier(requete(h.port, 'GET', CHEMIN + '?connexion=true')[0] == 401, 'identification obligatoire')
        for q in ['vue=liste', 'connexion=false', 'vue=carte&connexion=true']:
            verifier('connection' not in lecture(q), 'réponse inchangée pour ' + q)
        correspond('192.0.2.77', 2210, False)
        sql("INSERT INTO rover_reserved_mounts(mountpoint) VALUES ('NEAR')")
        correspond('192.0.2.77', 2210, False, compte=True)
        sql("""INSERT INTO settings (key,value,updated_at) VALUES ('near:reglages','{"enabled":false}',now())
               ON CONFLICT (key) DO UPDATE SET value=excluded.value""")
        correspond('192.0.2.77', 2210, False, None, None)
        sql("""INSERT INTO bases (mountpoint,origin,state) VALUES ('A','local','active'), ('B','local','active');
               INSERT INTO rover_reserved_mounts(mountpoint) VALUES ('A')""")
        correspond('192.0.2.77', 2210, False, 'B')
        sql("INSERT INTO rover_reserved_mounts(mountpoint) VALUES ('B')")
        correspond('192.0.2.77', 2210, False, 'A', True)
        sql("""DELETE FROM rover_reserved_mounts;
               DELETE FROM settings WHERE key='near:reglages';
               INSERT INTO settings (key,value,updated_at) VALUES ('rovers:comptes','{"reserve_all":true}',now())
               ON CONFLICT (key) DO UPDATE SET value=excluded.value""")
        correspond('192.0.2.77', 2210, False, compte=True)
        sql("DELETE FROM settings WHERE key='rovers:comptes'")
    finally:
        fermer(h)
    h, jeton = ouvrir(HUB_LAN_ADDR='192.0.2.77', PUBLIC_NTRIP_NAME='ntrip.example.org',
                      COMPOSE_PROFILES='autre,public', CASTER_PORT_PUBLIC='2101')
    try:
        correspond('ntrip.example.org', 443, True)
    finally:
        fermer(h)
    h, jeton = ouvrir(PUBLIC_NTRIP_NAME='ntrip.example.org', COMPOSE_PROFILES='public',
                      HUB_PUBLIC_CASTER_HOST='acces.example.org', HUB_PUBLIC_CASTER_PORT='8444', SERVICE_PROBE_TLS='on')
    try:
        correspond('acces.example.org', 8444, True)
    finally:
        fermer(h)
    h, jeton = ouvrir(CASTER_BIND='127.0.0.1', HUB_LAN_ADDR='192.0.2.77', CASTER_PORT_PUBLIC='2101')
    try:
        lu = lecture().get('connection')
        verifier(lu == {'host': None, 'port': 2101, 'tls': False, 'mount': 'NEAR', 'account': False, 'local_only': True},
                 f'caster publié sur la boucle locale seulement : {lu}')
    finally:
        fermer(h)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--c', required=True, type=Path)
    a = parser.parse_args()
    with tempfile.TemporaryDirectory() as dossier:
        jouer(os.environ['MH_PUB_DB_URL'], Path(dossier), a.c.resolve())
    print(f'Premier rover, {len(ECHECS) + len(socle.ECHECS)} échec(s)')
    return int(bool(ECHECS or socle.ECHECS))


if __name__ == '__main__':
    sys.exit(main())
