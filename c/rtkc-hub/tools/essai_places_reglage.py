#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Huit places fabriquées, sur la boucle locale et une base jetable."""
import argparse
import os
from pathlib import Path
import re
import secrets
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_places as p  # noqa: E402


def sql(st, base, requete):
    return subprocess.check_output(
        ['psql', '-XAtq', '-h', '127.0.0.1', '-p', str(st['pg_port']), '-U', 'postgres',
         '-d', base, '-v', 'ON_ERROR_STOP=1', '-c', requete], text=True, timeout=15).strip()


def attendre_alerte(st, ouvert):
    requete = ("SELECT count(*) FILTER (WHERE resolved_at IS NULL), count(*) FROM alerts "
               "WHERE key='hub:connexions' AND level='warning' AND source='hub'")
    fin = time.monotonic() + 40
    while True:
        resultat = sql(st, 'essai', requete)
        if resultat == ('1|1' if ouvert else '0|1'):
            return
        if time.monotonic() >= fin:
            raise AssertionError(('alerte ouverte' if ouvert else 'résolution', resultat))
        time.sleep(0.5)


def essai(c, st, racine):
    port, tls = p.banc.port_libre(), p.banc.port_libre()
    # Dans le binaire d'essai, les pairs locaux jouent des Stations hors
    # tunnel. Une vraie adresse de boucle serait comptée avec le VPN.
    hub = p.banc.Hub('reglage', p.lanceur(racine, '-n 600', c),
                     p.banc.env_hub(st, 'essai', port, racine), port, racine,
                     extra_env={'HUB_MAX_CONNECTIONS': '8', 'ESSAI_HORS_TUNNEL': '1', 'HUB_TLS_BIND': f'127.0.0.1:{tls}'})
    clients = []

    def station(chiffree, refus=False):
        sock = p.ouvrir(tls if chiffree else port, '127.0.0.2', tls=chiffree)
        clients.append(sock)
        # Cette route fictive ne fait aucune opération. Le refus de place
        # intervient après lecture du chemin, avant le traitement de la route.
        requete = p.SANTE.replace(b'/health', b'/api/v1/station/essai-places')
        sock.sendall(requete)
        code, _ = p.lire(sock)
        if refus:
            assert code == 429, ('place réservée', code)
            assert sock.recv(1) == b''
            clients.pop().close()
        else:
            assert code == 404, ('route fictive', code)
            sock.sendall(requete)
            assert p.lire(sock)[0] == 404, 'même connexion comptée deux fois'

    try:
        hub.attendre(120)
        for _ in range(4):
            station(True)
        print('Quatre places HTTPS des Stations sur cinq, soit exactement 80 %.', flush=True)
        attendre_alerte(st, True)
        motif = sql(st, 'essai', "SELECT message FROM alerts WHERE key='hub:connexions' AND resolved_at IS NULL")
        assert 'Stations en HTTPS public, 4 places occupées sur 5.' in motif, 'Seuil HTTPS des Stations'
        station(True)
        station(True, refus=True)
        with p.ouvrir(tls, '127.0.0.2', tls=True) as page:
            page.sendall(p.SANTE)
            assert p.lire(page)[0] == 200, 'place HTTPS hors Station'
        station(False)
        station(False, refus=True)
        assert p.sante(port, '127.0.0.2') == 200
        assert p.sante(port, '127.0.0.1') == 200
        print('Le compte des Stations inclut aussi le port en clair. Pages joignables.')
        p.fermer(clients)
        attendre_alerte(st, False)
        station(True)
        print('Alerte unique refermée et place rendue.')
    finally:
        p.fermer(clients)
        journal = p.fin(hub)
    assert '8 places communes' in journal
    assert not p.echecs, p.echecs
    for valeur in ('', '8', '4096', '1048576', '7', '1048577', '0', 'a', '-1'):
        env = p.banc.env_hub(st, 'essai', port, racine)
        env['HUB_MAX_CONNECTIONS'] = valeur
        r = subprocess.run([c, '--verifier-config'], cwd=racine, env=env, capture_output=True, timeout=15)
        if valeur in ('', '8', '4096', '1048576'):
            assert r.returncode == 0, valeur
        else:
            assert r.returncode == 1 and b'HUB_MAX_CONNECTIONS ' in r.stderr, valeur
    print('Valeurs admises, bornes et refus vérifiés sans ouvrir de connexion.')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--c', required=True, type=Path)
    args = parser.parse_args()
    port = re.fullmatch(r'postgres://postgres@127\.0\.0\.1:([23]\d{4})/postgres\?gssencmode=disable', os.environ.get('MH_PUB_DB_URL', ''))
    if not port:
        sys.exit('Passer par tools/base_jetable.sh')
    st = dict(pg_port=int(port[1]), port_ferme=p.banc.port_libre(), hub_db_password='sans-objet',
              jwt_secret=secrets.token_urlsafe(48), admin_password=secrets.token_urlsafe(18),
              mapi_password=secrets.token_urlsafe(18))
    temporaire = Path(os.environ['MH_PUB_DB_DOSSIER']).resolve()
    if (not re.fullmatch(r'base-jetable\.[a-zA-Z0-9]{6}', temporaire.name)
            or Path(sql(st, 'postgres', 'SHOW data_directory')).resolve() != temporaire / 'donnees'):
        sys.exit('La grappe ne correspond pas au dossier de l’essai')
    sql(st, 'postgres', 'CREATE ROLE hub LOGIN')
    sql(st, 'postgres', 'CREATE DATABASE essai OWNER hub')
    with tempfile.TemporaryDirectory(prefix='places-reglage.') as tmp:
        essai(args.c.resolve(), st, Path(tmp))


if __name__ == '__main__':
    main()
