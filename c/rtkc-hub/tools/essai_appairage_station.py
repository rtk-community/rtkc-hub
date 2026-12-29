#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Appairage et première diffusion d'une vraie Station (programme C du dépôt rtkc-station).

Sur 127.0.0.1 seulement : PostgreSQL jetable (tools/base_jetable.sh), le vrai caster C23, le hub C,
mh-poller et mh-qc, la vraie Station (scripts/station-c23.sh, version choisie du dépôt public) devant un faux
récepteur. Le pilote ne parle à la Station et au hub que par leurs pages et leur API. Vérifie :
  1. la Station neuve demande à être reliée ; le hub montre la demande ;
  2. un mauvais code est refusé, aucune base n'est créée ; l'accord de l'opérateur relie la Station ;
  3. la Station enregistre sa liaison et demande sa relance (code 76) ; mot de passe et jeton rangés
     dans des fichiers à elle seule ;
  4. la base mise en service une fois sa position lue, le flux du récepteur arrive tel quel à un rover du caster ;
  5. le hub et la Station se voient reliés ; aucun rapport d'assainisseur, aucun secret aux journaux.

Deux démarches, selon ce que la Station annonce dans sa réponse (tools/appairage_station.py) :
  - « code » (Station 1.0.0-rc.2) : l'adresse du back-office suffit, la page montre un code que l'opérateur
    recopie, chaque réponse de la page est définitive ;
  - « arrière-plan » (versions suivantes, champ « legacy ») : l'adresse est celle du service HTTPS des
    Stations, celle du back-office est refusée ; aucun code sur la page ; la Station suit la demande
    elle-même. L'essai attend alors l'état voulu, dans un délai borné, et s'arrête au premier état final.
Une Station qui mélange les deux démarches échoue. L'état de l'horloge est donné par ST_HORLOGE_ETAT, comme
dans verif_station.py : sans serveur de temps, la demande en arrière-plan attendrait cinq minutes.

  tools/base_jetable.sh python3 -I tools/essai_appairage_station.py --c build/mh-backoffice-san \
      --poller build/mh-poller-san --qc build/mh-qc-san --mh-gnss build/mh-gnss \
      --caster …/caster --station …/rtkc-station
"""
import os
import re
import socket
import subprocess
import sys
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]
import banc  # noqa: E402
import appairage_station as ap  # noqa: E402
import compare_qc_service as qcs  # noqa: E402
import essai_comptes_rovers as ecr  # noqa: E402
import verif_station as vs  # noqa: E402
from essai_near_bases import preparer  # noqa: E402
from essai_comptes_rovers import appel, attendre, connexion, message, verifier  # noqa: E402

SECONDES = 20

TOML = """[station]
name = "Station neuve"

[api]
listen = "127.0.0.1:{api}"

[[pipeline]]
id = "base"

[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:{rx}"
"""


class Recepteur(vs.Ecoute):
    """Faux récepteur GNSS : une époque par seconde, à la connexion en cours."""

    def __init__(self, port, epoques):
        self.epoques = epoques
        super().__init__(port)

    def servir(self, c):
        while not self.fin.is_set() and self.epoques:
            c.sendall(self.epoques.pop(0))
            self.fin.wait(1.0)


def codes(trames):
    """Numéros des messages RTCM."""
    return {(t[3] << 4) | (t[4] >> 4) for t in trames}


def essais(args, st, racine):
    port_tls = banc.port_libre()
    port_hub, ntrip, _, _, _, sortie, caster, hub = preparer(args, st, racine, {
        'HUB_TLS_BIND': f'127.0.0.1:{port_tls}', 'HUB_TLS_SANS': '127.0.0.1', 'HUB_PUBLIC_CASTER_PORT': '{ntrip}'})
    d = racine / 'station'
    d.mkdir()
    api, rx = banc.port_libre(), banc.port_libre()
    reglages = d / 'station.toml'
    reglages.write_text(TOML.format(api=api, rx=rx))
    epoques = vs.simuler(args.mh_gnss, racine, 600, qcs, par_epoque=True)
    envoyees = set(qcs.trames(b''.join(epoques)))
    journal = d / 'journal.log'
    station = recepteur = rover = qc = None
    fichiers = []

    def lancer():
        with journal.open('ab') as f:
            p = subprocess.Popen([args.station, '--config', str(reglages)], cwd=d, stdout=f, stderr=subprocess.STDOUT,
                                 env={'PATH': '/usr/bin:/bin', 'HOME': str(d), 'STATION_BASE_DIR': str(d),
                                      'ST_HORLOGE_ETAT': 'synchro',
                                      'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
                                      'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'})
        if not attendre(lambda: vs.http(api, 'GET', '/health', delai=2)[0] or p.poll() is not None, 30) or p.poll() is not None:
            raise RuntimeError('la Station ne démarre pas : ' + journal.read_text(errors='replace')[-600:])
        return p

    def page(chemin, corps=None):
        return vs.http(api, 'POST', chemin, corps or {}, auth=True, delai=60)

    def demandes_du_hub(colonnes):
        return ecr.psql(st['pg_port'], f"SELECT {colonnes} FROM pairing_requests")

    def liaison():
        v = vs.http(api, 'GET', '/api/status', auth=True, delai=10)[1]
        return (v.get('hub') if isinstance(v, dict) else None) or {}

    try:
        hub.attendre(120)
        admin = connexion(port_hub, 'admin', st['admin_password'])
        station = lancer()
        print('1. Demande depuis la page de la Station')
        vs.http(api, 'POST', '/api/login/setup', {'password': vs.MDP})
        ouvrir = {'url': f'http://127.0.0.1:{port_hub}/', 'pipeline': 'base'}
        s, v = page('/api/pairing/start', ouvrir)
        refusee = (s, v.get('code') if isinstance(v, dict) else None) == (422, 'hub_address_invalid')
        if refusee and demandes_du_hub('count(*)') == '0':
            s, v = page('/api/pairing/start', dict(ouvrir, url=f'https://127.0.0.1:{port_tls}'))
        fond = ap.arriere_plan(v)
        print(f'   démarche annoncée par la Station : {"arrière-plan" if fond else "code"}')
        s, v, attente = ap.suivre(page, s, v, 'pending', 30)
        code = demandes_du_hub('code')   # calculé par le hub ; la Station de la démarche « code » a le même
        verifier('demande ouverte, sans code à recopier' if fond else 'demande ouverte, code affiché',
                 s == 200 and v.get('state') == 'pending' and refusee == fond and re.fullmatch(r'[0-9A-Z]{4}-[0-9A-Z]{4}', code)
                 and (v.get('legacy') is False and 'code' not in v if fond else v.get('code') == code),
                 f'{s} {message(v)} {attente}')
        s, v = appel(port_hub, 'GET', '/api/v1/pairing', admin)
        vue = next((x for x in (v or {}).get('requests', []) if x.get('name') == 'Station neuve'), {})
        verifier('demande montrée à l’opérateur, sans le code', vue.get('state') == 'pending' and vue.get('code') is None
                 and code and code not in message(v), message(vue))

        print('2. Accord de l’opérateur')
        accepter = f'/api/v1/pairing/{vue.get("id")}/accept'
        faux = ('B' if code[:1] == 'A' else 'A') + code[1:]
        s, v = appel(port_hub, 'POST', accepter, admin, {'mountpoints': ['NEUVE'], 'code': faux, 'create': True})
        s2, _ = appel(port_hub, 'GET', '/api/v1/bases/NEUVE', admin)
        verifier('mauvais code refusé, aucune base créée', s == 409 and s2 == 404, f'{s} {message(v)} {s2}')
        s, v = appel(port_hub, 'POST', accepter, admin, {'mountpoints': ['NEUVE'], 'create': True, **({} if fond else {'code': code})})
        verifier('demande acceptée sans code' if fond else 'bon code accepté', s == 200 and v.get('mountpoints') == ['NEUVE'],
                 f'{s} {message(v)}')

        print('3. Liaison enregistrée par la Station')
        s, v, attente = ap.suivre(page, *page('/api/pairing/poll'), 'done', 30)
        verifier('liaison reçue, enregistrée et confirmée', s == 200 and v.get('state') == 'done' and v.get('saved') is True
                 and ap.arriere_plan(v) == fond and demandes_du_hub('state') == 'done', f'{s} {message(v)} {attente}')
        try:
            fin = station.wait(timeout=20)
        except subprocess.TimeoutExpired:
            fin = None
            station.kill()   # pas de seconde Station sur le même port, ni de Station oubliée après l'essai
            station.wait(timeout=20)
        verifier('la Station demande sa relance (code 76)', fin == 76, str(fin))
        texte = reglages.read_text()
        verifier('réglages : hub en HTTPS et caster du hub', f'https://127.0.0.1:{port_tls}' in texte
                 and 'mountpoint = "NEUVE"' in texte and f'port = {ntrip}' in texte, texte[-600:])
        fichiers = [d / f for f in re.findall(r'(?:token|password)_file = "([^"]+)"', texte)]
        verifier('jeton et mot de passe dans des fichiers à la Station seule', len(fichiers) >= 2
                 and all(f.is_file() and f.stat().st_mode & 0o077 == 0 for f in fichiers), str(fichiers))

        print('4. Première diffusion')
        recepteur = Recepteur(rx, epoques)
        station = lancer()
        with (racine / 'qc.log').open('wb') as f:
            qc = subprocess.Popen([args.qc], env=hub.env, cwd=racine, stdout=f, stderr=subprocess.STDOUT)
        vue = attendre(lambda: (appel(port_hub, 'GET', '/api/v1/bases/NEUVE', admin)[1] or {}).get('last_seen_at'), 60)
        verifier('flux arrivé, base tenue hors du réseau avant sa mise en service',
                 vue and ecr.statut(ntrip, 'NEUVE') in ('401', '403'))

        # Le hub attend d'avoir lu la position de la base dans son flux (mh-qc) : refus 409 jusque-là.
        def en_service():
            nonlocal s, v
            s, v = appel(port_hub, 'POST', '/api/v1/bases/NEUVE/state', admin, {'state': 'active'})
            return s != 409
        attendre(en_service, 180, 2.0)
        verifier('position lue dans le flux, base mise en service', s == 200, f'{s} {message(v)}')

        def branche():
            nonlocal rover
            r = ecr.Rover(ntrip, 'NEUVE')
            if r.statut == '200' and r.recoit(1, 3):
                rover = r
                return True
            r.fermer()
            return False
        verifier('rover servi par le caster', attendre(branche, 60, 1.0), journal.read_text(errors='replace')[-600:])
        flux = bytearray()
        if rover:
            rover.s.settimeout(1.0)
            fin = time.time() + SECONDES
            while time.time() < fin:
                try:
                    b = rover.s.recv(65536)
                except socket.timeout:
                    continue
                if not b:
                    break
                flux += b
        # Première et dernière trames : coupées par l'instant du branchement et de l'arrêt.
        flux = bytes(flux)
        debut = next((i for i in range(len(flux)) if flux[i] == 0xD3 and qcs.trames(flux[i:i + 1029])[:1]
                      and qcs.trames(flux[i:i + 1029])[0] in envoyees), len(flux))
        recues = qcs.trames(flux[debut:])[:-1]
        verifier(f'{len(recues)} trames en {SECONDES} s, toutes celles du récepteur', len(recues) >= SECONDES
                 and set(recues) <= envoyees and {1005, 1077} <= codes(recues), str(sorted(codes(recues))))

        print('5. Hub et Station reliés')
        verifier('la Station se voit reliée', attendre(lambda: liaison().get('state') == 'ok', 120, 1.0), message(liaison()))
        verifier('le hub a vu le jeton de la Station', attendre(lambda: ecr.psql(
            st['pg_port'], "SELECT count(*) FROM station_tokens WHERE mountpoint = 'NEUVE' AND last_used_at IS NOT NULL") == '1', 60))
        s, v = appel(port_hub, 'GET', '/api/v1/bases/NEUVE', admin)
        verifier('base en service dans le back-office, vue par le hub', s == 200 and v.get('state') == 'active'
                 and v.get('last_seen_at'), f'{s} {message(v)}')
    finally:
        if rover:
            rover.fermer()
        if recepteur:
            recepteur.fin.set()
        if station and station.poll() is None:
            station.terminate()
            try:
                station.wait(timeout=20)
            except subprocess.TimeoutExpired:
                station.kill()
        hub.arreter()
        for p in (qc, caster):
            if p and p.poll() is None:
                p.terminate()
                p.wait(timeout=20)
        sortie.close()
    textes = {p.relative_to(racine): p.read_text(errors='replace') for p in racine.rglob('*.log*') if p.is_file()}
    verifier('aucun rapport d’assainisseur', not any(m in t for t in textes.values() for m in (
        'AddressSanitizer', 'LeakSanitizer', 'runtime error:')), str(list(textes)))
    caches = [f.read_text().strip() for f in fichiers] + [vs.MDP]
    verifier('aucun secret dans les journaux', all(caches) and not [n for n, t in textes.items() if any(c in t for c in caches)])


if __name__ == '__main__':
    ecr.essais = essais
    ecr.main(('qc', 'station', 'mh-gnss'))
