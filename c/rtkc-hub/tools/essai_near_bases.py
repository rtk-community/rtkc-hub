#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Essai de bout en bout de NEAR base par base (hub C : src/near*.c, src/routes_near.c).

Sur 127.0.0.1 seulement : PostgreSQL jetable (tools/base_jetable.sh), le VRAI caster C23, le hub C
et mh-poller, cinq bases (B1 au km 0, B2 au km 20, B3 au km 60, B4 sans source, B5 au km 90) et des
rovers NTRIP qui envoient leur position. Vérifie :
  1. toutes les bases servies d'origine, aucune clé « near » ;
  2. droits et valeurs hors bornes (sans compte, lecteur, propriétaire, opérateur, administrateur) ;
  3. aperçu exact, comparé à ce que le caster fait ensuite ; « inconnu » distinct de zéro ; aucun nom
     ni position rendus ; limité en fréquence ;
  4. retrait puis retour : rovers déplacés sans coupure, base toujours servie par son nom, journal ;
  5. action groupée : bases réellement changées, bases relayées laissées de côté, journal ;
  6. réseau tout réservé : la marque reste posée ; NEAR suit la liste de chaque compte (clé
     near_respect_rights, comme en service) : compte limité, compte qui n'a que NEAR, compte de tout le
     réseau, droit retiré, aperçu comparé à ce que le caster fait ;
  7. dernière base retirée, puis base réservée : l'envoi s'arrête, connexion ouverte, et reprend seul ;
     near_eligible ; caster d'avant, qui garderait la base (relevé simulé) : session coupée par le hub ;
  8. antenne déplacée : retirée, gardée hors de NEAR même quand l'état change, rendue après une heure
     de verdict stable ; part anormale du réseau : rien n'est retiré, alerte ; déplacements successifs,
     tour à tour, puis au-delà de la moitié des bases ; remise d'une base déplacée, aperçu comparé ;
  9. rechargement refusé par le caster : « enregistré, pas encore appliqué », puis repris.

  tools/base_jetable.sh python3 -I tools/essai_near_bases.py --c build/mh-backoffice-san \
      --poller build/mh-poller-san --caster …/caster
"""
import json
import os
import re
import secrets
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
from liaison_observation import position  # noqa: E402
import essai_comptes_rovers as ecr  # noqa: E402
from essai_comptes_rovers import (Rover, Source, appel, attendre, banc, connexion, message,  # noqa: E402
                                  psql, verifier)

KM = 1 / 111.19492664455873
LAT = {'B1': 45.0, 'B2': 45.0 + 20 * KM, 'B3': 45.0 + 60 * KM, 'B4': 45.0 + 61 * KM, 'B5': 45.0 + 90 * KM}
LON = 3.0
APERCU = '/api/v1/near/preview'


def gga(lat, lon=LON):
    def dm(v, n):
        d = int(v)
        return f'{d:0{n}d}{(v - d) * 60:010.7f}'
    c = f'GPGGA,120000.00,{dm(lat, 2)},N,{dm(lon, 3)},E,1,12,1.0,100.0,M,45.0,M,,'
    x = 0
    for o in c.encode():
        x ^= o
    return f'${c}*{x:02X}\r\n'.encode()


class RoverNear(Rover):
    """Rover qui répète sa position (sauf km nul) et vide le flux."""

    def __init__(self, port, km, montage='NEAR', nom=None, mdp=None):
        super().__init__(port, montage, nom, mdp)
        self.km, self.vivant, self.arret, self.recu = km, self.statut == '200', threading.Event(), 0.0
        self.s.settimeout(0.3)
        threading.Thread(target=self.tourner, daemon=True).start()

    def tourner(self):
        t = 0
        while not self.arret.is_set() and self.vivant:
            try:
                if self.km is not None and time.time() - t > 1:
                    self.s.sendall(gga(45.0 + self.km * KM))
                    t = time.time()
                if not self.s.recv(65536):
                    self.vivant = False
                self.recu = time.time()
            except socket.timeout:
                pass
            except OSError:
                self.vivant = False

    def muet(self, s=3):
        return time.time() - self.recu > s

    def fermer(self):
        self.arret.set()
        self.vivant = False
        super().fermer()


def preparer(args, st, racine, plus=None):
    """`plus` : variables du hub en plus (« {ntrip} » : port NTRIP du caster)."""
    dep = ecr.RACINE / 'deploy' / 'caster'
    port, ntrip, adm = banc.port_libre(), banc.port_libre(), banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env['NTRIP_SERVICE_PASSWORD'] = secrets.token_urlsafe(24)
    env.update({'CASTER_PORT': str(ntrip), 'CASTER_ADM_PORT': str(adm), 'MH_POLLER': str(Path(args.poller).resolve()),
                'SOURCETABLE_HEADER': str(dep / 'sourcetable.header'), 'BLOCKLIST_BASE': str(dep / 'blocklist')})
    env.update({k: v.replace('{ntrip}', str(ntrip)) for k, v in (plus or {}).items()})
    gen = Path(env['CASTER_CONFIG_DIR'])
    dc = racine / 'caster-c23'
    dc.mkdir()
    (gen / 'sourcetable.dat').write_bytes((dep / 'sourcetable.header').read_bytes())
    (gen / 'source.auth').write_text(f"admin:admin:{st['mapi_password']}\n")
    (gen / 'blocklist').write_bytes((dep / 'blocklist').read_bytes())
    (gen / 'rover.auth').write_text('public:*\n')
    (dc / 'host.auth').write_text('# aucun caster amont dans cet essai\n')
    yaml = ecr.CASTER_YAML.format(ntrip=ntrip, adm=adm, dossier=dc, gen=gen) + 'virtual_api: true\nhysteresis_m: 500.0\nnear_respect_rights: true\n'
    yaml = yaml.replace('hysteresis_m: 500.0', '# début : bloc NEAR géré par le hub\nhysteresis_m: 500.0\n# fin : bloc NEAR géré par le hub')
    (gen / 'caster.yaml').write_text(yaml)  # lu par le hub (avance et droits de NEAR), comme en service
    sortie = (racine / 'caster.log.out').open('wb')
    caster = subprocess.Popen([args.caster, '-c', str(gen / 'caster.yaml')], cwd=dc, env={'PATH': '/usr/bin:/bin'},
                              stdout=sortie, stderr=subprocess.STDOUT)
    if not attendre(lambda: socket.socket().connect_ex(('127.0.0.1', ntrip)) == 0, 20):
        raise RuntimeError('caster injoignable')
    hub = banc.Hub('c-near', Path(args.c).resolve(), env, port, racine)
    return port, ntrip, yaml, gen, dc, sortie, caster, hub


def essais(args, st, racine):
    port, ntrip, yaml, gen, dc, sortie, caster, hub = preparer(args, st, racine)
    ouverts, mdps = [], {}
    q = lambda sql: psql(st['pg_port'], sql)  # noqa: E731

    def rover(km, montage='NEAR', nom=None):
        r = RoverNear(ntrip, km, montage, nom, mdps.get(nom))
        ouverts.append(r)
        return r

    def releve():
        t = q("SELECT value::text FROM settings WHERE key = 'caster:virtual'")
        return json.loads(t) if t else {}

    def servies():
        """Base servie par rover sur NEAR, d'après le relevé du hub."""
        return sorted(x.get('base') or '-' for x in releve().get('rovers', []) if x.get('mountpoint') == 'NEAR')

    def publiee(mp):
        return any(l.startswith(f'STR;{mp};') for l in (gen / 'sourcetable.dat').read_text().splitlines())

    def marquees():
        t = (gen / 'sourcetable.dat').read_text()
        return {li.split(';')[1] for li in t.splitlines() if li.startswith('STR;') and 'no-near' in li
                and ';Ephemerides du reseau (' not in li}

    def journal(action):
        return json.loads(q("SELECT coalesce(json_agg(json_build_array(target, reason, details, actor IS NULL) ORDER BY id),"
                            f" '[]') FROM moderation_log WHERE action = '{action}'"))

    def base(mp, jeton=None):
        return appel(port, 'GET', f'/api/v1/bases/{mp}', jeton or admin)[1] or {}

    def patch(mp, corps, jeton=None):
        return appel(port, 'PATCH', f'/api/v1/bases/{mp}', jeton or admin, corps)

    def pose():
        """Table et relevé d'accord : le caster déplace les rovers dès le rechargement, avant de redire l'état
        de ses bases ; entre les deux, le hub répond « pending »."""
        b = releve().get('bases') or []
        return {x['mountpoint'] for x in b if x['exclusion'] == 'no_near'} == marquees() & {x['mountpoint'] for x in b}

    def apercu(corps, jeton=None, attend=True):
        if attend:
            attendre(pose, 30)
        return appel(port, 'POST', APERCU, jeton or admin, corps)

    def libere():
        """Les aperçus sont limités par compte : un compte neuf par étape qui en demande beaucoup."""
        nom, mdp = 'op-' + secrets.token_hex(4), secrets.token_urlsafe(18)
        appel(port, 'POST', '/api/v1/users', admin, {'username': nom, 'password': mdp, 'role': 'operator'})
        return connexion(port, nom, mdp)

    try:
        hub.attendre(120)
        admin = connexion(port, 'admin', st['admin_password'])
        jetons = {}
        for role in ('owner', 'viewer', 'operator'):
            mdp = secrets.token_urlsafe(18)
            s, v = appel(port, 'POST', '/api/v1/users', admin, {'username': f'essai-{role}', 'password': mdp, 'role': role})
            verifier(f'compte {role} créé', s in (200, 201), f'{s} {message(v)}')
            jetons[role] = connexion(port, f'essai-{role}', mdp)
        prop = q("SELECT id FROM users WHERE username = 'essai-owner'")

        print('Bases et sources')
        for mp, lat in LAT.items():
            s, v = appel(port, 'POST', '/api/v1/bases', admin, {'mountpoint': mp, 'identifier': f'Base {mp}',
                                                                'country': 'FRA', 'lat': lat, 'lon': LON,
                                                                'state': 'active'})
            verifier(f'base {mp} créée', s in (200, 201), f'{s} {message(v)}')
            if mp == 'B4':
                continue
            mdp = (v or {}).get('source_credentials', {}).get('password') or ''
            attendre(lambda: f'{mp}:' in (gen / 'source.auth').read_text(errors='replace'), 30)
            time.sleep(1.0)
            src = Source(ntrip, mp, mdp)
            ouverts.append(src)
            verifier(f'{mp} : source acceptée', 'OK' in src.reponse, src.reponse.strip())
        q(f"UPDATE bases SET owner_id = {prop} WHERE mountpoint = 'B1'")
        q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon) VALUES ('PX', 'proxy', 'active', 'FRA', 45, 3)")

        print('1. Toutes les bases servies d\'origine')
        verifier('aucune marque « no-near », aucune ligne', marquees() == set() and q('SELECT count(*) FROM base_near') == '0')
        s, v = appel(port, 'GET', '/api/v1/bases', admin)
        verifier('aucune clé « near » dans la liste', s == 200 and v['items'] and all('near' not in b for b in v['items']))
        s, v = appel(port, 'GET', '/api/v1/bases-compact?seuil=0', admin)
        verifier('ni dans la liste compacte', s == 200 and 'near' not in v, f'{s}')
        # Deux rovers près de B1, un près de B2, un sans position.
        rs = [rover(1), rover(3), rover(19), rover(None)]
        ok = attendre(lambda: servies() == ['-', 'B1', 'B1', 'B2'], 60)
        verifier('relevé : B1 deux fois, B2, et un rover sans base', ok, str(servies()))
        attendre(lambda: q("SELECT count(*) FROM sessions WHERE ended_at IS NULL AND lat IS NOT NULL AND"
                           " mountpoint = 'NEAR'") == '3', 60)
        time.sleep(6)

        # Identifiant de session du hub, différent de l'identifiant de connexion du caster.
        id_fiche = q("SELECT id FROM sessions WHERE ended_at IS NULL AND mountpoint = 'NEAR'"
                     " AND virtual_mountpoint = 'B1' ORDER BY id LIMIT 1")
        route_fiche = f'/api/v1/rovers/{id_fiche}'
        verifier('décision du caster réservée au personnel',
                 [appel(port, 'GET', route_fiche, jt)[0] for jt in
                  (None, jetons['owner'], jetons['viewer'])] == [401, 403, 200])
        s, fiche = appel(port, 'GET', route_fiche, jetons['viewer'])
        choix = (fiche or {}).get('virtual_choice') or {}
        verifier('la fiche du rover donne le premier choix de cette session',
                 s == 200 and choix.get('base') == 'B1' and choix.get('served_by') == 'base'
                 and choix.get('switches') == 0 and choix.get('last_reason') is None
                 and bool(choix.get('choice_time')) and bool(choix.get('at'))
                 and set(choix) == {'base', 'served_by', 'switches', 'last_reason', 'choice_time', 'at'}, message(choix))

        print('2. Droits et valeurs hors bornes')
        lot = {'mountpoints': ['B1'], 'near_excluded': True}
        for qui, jt, codes in (('sans compte', None, (401, 401, 401)), ('lecteur', jetons['viewer'], (403, 403, 403)),
                               ('propriétaire de la base', jetons['owner'], (403, 403, 403))):
            a = appel(port, 'POST', APERCU, jt, lot)[0]
            b = appel(port, 'PATCH', '/api/v1/bases/B1', jt, {'near_excluded': True})[0]
            c = appel(port, 'POST', '/api/v1/bases/bulk', jt, {'mountpoints': ['B1'], 'set': {'near_excluded': True}})[0]
            verifier(f'{qui} : aperçu, base et action groupée refusés', (a, b, c) == codes, str((a, b, c)))
        verifier('propriétaire : motif seul refusé aussi', patch('B1', {'near_reason': 'x'}, jetons['owner'])[0] == 403)
        s, v = patch('B1', {'identifier': 'Base B1'}, jetons['owner'])
        verifier('propriétaire : le reste de sa base marche, sans raison technique du caster',
                 s == 200 and 'caster_error' not in v, f'{s} {message(v)}')
        for corps in ({'near_excluded': 'oui'}, {'near_excluded': 1}, {'near_reason': 'seul'},
                      {'near_excluded': False, 'near_reason': 'x'}, {'near_excluded': True, 'near_reason': 'é' * 81},
                      {'near_excluded': True, 'near_reason': 'a\nb'}, {'near_excluded': True, 'near_reason': 'a\0b'},
                      {'near_excluded': True, 'near_reason': 'a\u202eb'}, {'near_excluded': True, 'near_reason': 5}):
            s, _ = patch('B1', corps)
            t, _ = appel(port, 'POST', '/api/v1/bases/bulk', admin, {'mountpoints': ['B1'], 'set': corps})
            verifier(f'refusé : {json.dumps(corps)[:60]}', s in (400, 422) and t in (400, 422), f'{s} {t}')
        for corps in ({}, {'near_excluded': True}, {'mountpoints': ['B1']}, {'mountpoints': ['B1'], 'near_excluded': None},
                      {'mountpoints': ['B1'], 'near_excluded': True, 'autre': 1}, {'mountpoints': 'B1', 'near_excluded': True},
                      {'mountpoints': ['x'] * 5001, 'near_excluded': True}, {'mountpoints': ['a\0'], 'near_excluded': True},
                      {'filter': 'B1', 'near_excluded': True}, {'mountpoints': ['B1', 'B2'], 'near_excluded': True, 'single': True},
                      {'filter': {'q': 'B1'}, 'near_excluded': True, 'single': True},
                      {'mountpoints': ['B1'], 'near_excluded': True, 'single': 'oui'}):
            s, _ = apercu(corps)
            verifier(f'aperçu refusé : {json.dumps(corps)[:60]}', s in (400, 422), f'{s}')
        verifier('état de la table : équipe seulement', [appel(port, 'GET', '/api/v1/near/state', j)[0] for j in
                 (None, jetons['viewer'], jetons['owner'], jetons['operator'])] == [401, 403, 403, 200])
        verifier('base inconnue : 404', patch('NULLE', {'near_excluded': True})[0] == 404)
        verifier('base relayée : 409', patch('PX', {'near_excluded': True})[0] == 409)
        verifier('rien d\'écrit par les refus', q('SELECT count(*) FROM base_near') == '0' and not journal('base_near_exclude'))
        verifier('motif de 80 lettres accentuées accepté', patch('B1', {'near_excluded': True, 'near_reason': 'é' * 80})[0] == 200)
        verifier('puis base rendue', patch('B1', {'near_excluded': False})[0] == 200 and 'near' not in base('B1'))
        q("DELETE FROM moderation_log WHERE action LIKE 'base_near%'")
        time.sleep(6)  # le caster a déplacé les rovers aussitôt : attendre un relevé d'après le retour
        attendre(lambda: servies() == ['-', 'B1', 'B1', 'B2'], 60)
        time.sleep(6)

        print('3. Aperçu')
        op = libere()
        s, v = apercu(lot, op)
        verifier('B1 retirée : 2 rovers changent, aucun sans base, 1 inconnu', s == 200 and v['state'] == 'ok' and
                 v['rovers'] == {'total': 4, 'change': 2, 'without_base': 0, 'unknown': 1, 'not_reproduced': 0,
                                 'beyond_alert': 0, 'longest_km': 19.0}, message(v))
        verifier('comptes : 1 choisie, 1 changée, 4 candidates puis 3', (v or {}).get('selected') == 1 and v['changed'] == 1
                 and v['skipped'] == 0 and v['still_out'] == 0 and (v['candidates_before'], v['candidates_after']) == (4, 3)
                 and v['faithful'] is True and v['hysteresis_m'] == 500.0 and v['cause'] is None, message(v))
        verifier('ni nom de base, ni compte, ni position', not re.search(r'B\d|lat|lon|user|"id"', json.dumps(v).replace(
                 'longest_km', '')), message(v))
        s, w = apercu({'mountpoints': ['B1', 'B2', 'B3', 'B5', 'B4', 'PX', 'NULLE', 'B1'], 'near_excluded': True}, op)
        verifier('toutes retirées : 3 sans base ; relayée et inconnue laissées de côté', s == 200 and
                 w['rovers']['without_base'] == 3 and w['candidates_after'] == 0 and w['selected'] == 7 and w['skipped'] == 2
                 and w['changed'] == 5, message(w))
        s, w = apercu({'mountpoints': ['B1'], 'near_excluded': False}, op)
        verifier('servir une base déjà servie : rien ne change', s == 200 and w['changed'] == 0 and
                 w['rovers']['change'] == 0, message(w))
        s, w = apercu({'filter': {'q': 'B2'}, 'near_excluded': True}, op)
        verifier('sélection par filtre', s == 200 and w['selected'] == 1 and w['rovers']['change'] == 1, message(w))
        verifier('l\'aperçu n\'écrit rien', q('SELECT count(*) FROM base_near') == '0' and marquees() == set())
        q("UPDATE settings SET updated_at = now() - interval '1 hour' WHERE key = 'caster:virtual'")
        s, w = apercu(lot, op)
        verifier('relevé ancien : effet inconnu, pas zéro', s == 200 and (w['state'] == 'ok' or (
                 w['state'], w['cause'], w['rovers'], w['faithful']) == ('unknown', 'stale', None, None)), message(w))
        op2 = libere()
        codes = [apercu(lot, op2)[0] for _ in range(24)]
        verifier('limité en fréquence : 20 par minute, puis 429', codes[:20] == [200] * 20 and 429 in codes[20:], str(codes))

        print('4. Retrait et retour d\'une base')
        verifier('relevé du caster de nouveau frais', attendre(
            lambda: q("SELECT count(*) FROM settings WHERE key = 'caster:virtual' AND updated_at > now() - interval '5 seconds'") == '1', 60))
        # Le contrôle des motifs (2.) a déjà fait quitter puis retrouver B1 : compter à partir d'ici.
        avant = ((appel(port, 'GET', route_fiche, jetons['viewer'])[1] or {}).get('virtual_choice') or {}).get('switches')
        s, v = patch('B1', {'near_excluded': True, 'near_reason': '  <b>mât</b> plié '}, jetons['operator'])
        n = (v or {}).get('near') or {}
        verifier('opérateur : enregistré et appliqué', s == 200 and v['caster_reloaded'] is True and 'caster_error' not in v
                 and n.get('excluded') is True and n.get('reason') == '<b>mât</b> plié' and n.get('excluded_at')
                 and n.get('moved_at') is None and n.get('reserved') is False, f'{s} {message(v and v.get("near"))}')
        verifier('marque posée dans la sourcetable', marquees() == {'B1'}, str(marquees()))
        # Tout de suite, le relevé du caster est d'avant : l'aperçu inverse ne doit pas annoncer zéro.
        s, w = apercu({'mountpoints': ['B1'], 'near_excluded': False, 'single': True}, op, attend=False)
        verifier('aperçu juste après un changement : « pending », ou déjà exact', s == 200 and (
                 (w['state'], w['cause'], w['rovers'], w['candidates_after']) == ('unknown', 'pending', None, None) or
                 (w['state'] == 'ok' and w['candidates_after'] == w['candidates_before'] + 1)), json.dumps(w))
        verifier('le propriétaire voit le retrait de sa base', base('B1', jetons['owner']).get('near', {}).get('excluded') is True)
        s, v = appel(port, 'GET', '/api/v1/bases', admin)
        verifier('liste : « near » sur B1 seulement', [b['mountpoint'] for b in v['items'] if 'near' in b] == ['B1'])
        s, v = appel(port, 'GET', '/api/v1/bases-compact?seuil=0', admin)
        verifier('liste compacte : idem', s == 200 and list(v.get('near', {})) == ['B1'] and v['near']['B1'] == n)
        ok = attendre(lambda: servies() == ['-', 'B2', 'B2', 'B2'], 60)
        verifier('le caster fait ce que l\'aperçu annonçait, sans couper personne', ok and all(r.vivant for r in rs),
                 str(servies()))
        s, fiche = appel(port, 'GET', route_fiche, jetons['viewer'])
        choix = (fiche or {}).get('virtual_choice') or {}
        verifier('le même rover voit la bascule et la raison du caster',
                 s == 200 and choix.get('base') == 'B2' and isinstance(avant, int)
                 and choix.get('switches') == avant + 1
                 and choix.get('last_reason') == 'base_ecartee', f'{avant} puis {message(choix)}')
        verifier('B1 reste servie par son nom', ecr.servi(ntrip, 'B1')[0])
        j = journal('base_near_exclude')
        verifier('journal : base, motif, auteur', len(j) == 1 and j[0][0] == 'B1' and j[0][1] == '<b>mât</b> plié'
                 and j[0][3] is False, str(j))
        patch('B1', {'near_excluded': True})
        verifier('même demande : ni ligne ni date nouvelles', len(journal('base_near_exclude')) == 1 and
                 base('B1')['near'] == n)
        s, v = apercu({'mountpoints': ['B1'], 'near_excluded': False}, op)
        verifier('aperçu du retour : 2 rovers reviennent sur B1', s == 200 and v['rovers']['change'] == 2 and
                 v['faithful'] is True and v['candidates_after'] == 4, message(v))
        s, v = patch('B1', {'near_excluded': False})
        verifier('remise : plus de clé « near », plus de ligne', s == 200 and 'near' not in v and v['caster_reloaded'] is True
                 and marquees() == set() and q('SELECT count(*) FROM base_near') == '0')
        verifier('les rovers reviennent sur B1', attendre(lambda: servies() == ['-', 'B1', 'B1', 'B2'], 60), str(servies()))
        verifier('sans coupure', all(r.vivant for r in rs))

        print('5. Action groupée')
        patch('B3', {'near_excluded': True, 'near_reason': 'déjà retirée'})
        s, v = appel(port, 'POST', '/api/v1/bases/bulk', admin, {'mountpoints': ['B2', 'B3', 'B4', 'PX', 'NULLE'],
                                                                'set': {'near_excluded': True}})
        verifier('B2 et B4 changées, B3 déjà retirée, deux laissées de côté', s == 200 and v['changed'] == 2 and
                 sorted(v['near']['changed']) == ['B2', 'B4'] and v['near']['skipped'] == 2 and v['caster_reloaded'] is True,
                 message(v))
        verifier('B3 garde son motif', base('B3')['near']['reason'] == 'déjà retirée')
        j = journal('base_near_exclude')[-1]
        verifier('journal : une ligne, les bases changées', j[0] == 'bases' and sorted(j[2]['bases']) == ['B2', 'B4'], str(j))
        s, v = appel(port, 'POST', '/api/v1/bases/bulk', admin, {'mountpoints': v['near']['changed'],
                                                                'set': {'near_excluded': False}})
        def histoire(mp):
            t = (appel(port, 'GET', f'/api/v1/bases/{mp}/events', admin)[1] or {}).get('events', [])
            return [x for x in t if x['type'].startswith('base_near_')]
        h2, h3 = histoire('B2'), histoire('B3')
        verifier('historique de B2 : le retrait et le retour faits en lot, avec leur auteur',
                 [x['type'] for x in h2] == ['base_near_include', 'base_near_exclude'] and all(x['by'] for x in h2)
                 and 'bases' not in h2[0]['data'], str(h2))
        verifier('historique de B3 : seulement son propre retrait', [(x['type'], x['message']) for x in h3] ==
                 [('base_near_exclude', 'déjà retirée')], str(h3))
        verifier('« Annuler » : B2 et B4 rendues, B3 pas touchée', s == 200 and marquees() == {'B3'}, str(marquees()))
        verifier('journal du retour', sorted(journal('base_near_include')[-1][2]['bases']) == ['B2', 'B4'])
        s, v = appel(port, 'POST', '/api/v1/bases/bulk', admin, {'mountpoints': ['B1'], 'set': {'qc_enabled': True}})
        verifier('action groupée sans NEAR : réponse d\'avant', s == 200 and set(v) == {'selected', 'changed'}, message(v))

        print('6. Tout le réseau réservé')
        s, _ = appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserve_all': True})
        verifier('réseau réservé : la marque de B3 reste, elle seule', s == 200 and marquees() == {'B3'}, f'{s} {marquees()}')
        verifier('B3 : retirée, pas « réservée »', base('B3')['near']['reserved'] is False)
        verifier('B1 : aucune clé « near »', 'near' not in base('B1'))
        for r in rs:
            r.fermer()
        patch('B3', {'near_excluded': False})

        print('6 bis. Tout réservé : NEAR suit la liste de chaque compte')
        ids = {}
        for nom, droits in (('limite', {'mounts': ['NEAR', 'B2', 'B5']}), ('near-seul', {'mounts': ['NEAR']}),
                            ('tout', {'all_mounts': True})):
            mdps[nom] = secrets.token_urlsafe(12)
            s, v = appel(port, 'POST', '/api/v1/rover-accounts', admin, {'username': nom, 'password': mdps[nom], 'max_sessions': -1, **droits})
            verifier(f'compte NTRIP {nom} créé, caster rechargé', s == 201 and v['caster_reloaded'] is True, f'{s} {message(v)}')
            ids[nom] = ((v or {}).get('account') or {}).get('id')
        comptes = lambda: appel(port, 'GET', '/api/v1/rover-accounts', admin)[1]  # noqa: E731
        v = comptes()
        verifier('page des comptes : NEAR suit les listes, un compte n\'a que NEAR', v['reserve_all'] is True and
                 v['near_respects_rights'] is True and v['summary']['near_only'] == 1, message(v))
        for texte, attendu in ((yaml.replace('near_respect_rights: true\n', ''), False),
                               (yaml.replace('near_respect_rights: true', 'near_respect_rights: false'), False), (None, None)):
            (gen / 'caster.yaml').unlink() if texte is None else (gen / 'caster.yaml').write_text(texte)
            verifier(f'réglage du caster {"illisible" if texte is None else "éteint"} : dit {attendu}',
                     comptes()['near_respects_rights'] is attendu)
        (gen / 'caster.yaml').write_text(yaml)
        verifier('sans compte : NEAR refusé', ecr.statut(ntrip, 'NEAR') == '401')
        lim, seul, tou = rover(1, nom='limite'), rover(1, nom='near-seul'), rover(1, nom='tout')
        par_compte = lambda: {x.get('user'): x.get('base') for x in releve().get('rovers', [])  # noqa: E731
                              if x.get('mountpoint') == 'NEAR'}
        verifier('compte limité : B2, sa plus proche, pas B1 ; NEAR seul : rien ; tout le réseau : B1', attendre(
            lambda: par_compte() == {'limite': 'B2', 'near-seul': None, 'tout': 'B1'}, 60), str(par_compte()))
        verifier('et les flux suivent', not lim.muet() and not tou.muet() and seul.muet() and seul.vivant)
        verifier('B1 par son nom : refusée au compte limité', ecr.statut(ntrip, 'B1', 'limite', mdps['limite']) in ('401', '403'))
        positions_vues = lambda n: attendre(lambda: q(  # noqa: E731
            "SELECT count(*) FROM sessions WHERE ended_at IS NULL AND lat IS NOT NULL AND mountpoint = 'NEAR'") == str(n), 60)
        verifier('positions en direct relevées', positions_vues(3))
        time.sleep(6)
        op6 = libere()
        s, w = apercu({'mountpoints': ['B2'], 'near_excluded': True}, op6)
        verifier('aperçu, B2 retirée : seul le compte limité change, vers B5 à 89 km', s == 200 and w['state'] == 'ok' and
                 w['faithful'] is True and w['rovers']['total'] == 3 and w['rovers']['change'] == 1 and
                 w['rovers']['longest_km'] == 89.0 and w['rovers']['unknown'] == 0, message(w))
        s, w = apercu({'mountpoints': ['B2', 'B5'], 'near_excluded': True}, op6)
        verifier('B2 et B5 retirées : le compte limité n\'a plus rien, le réseau garde deux bases', s == 200 and
                 w['rovers']['change'] == 0 and w['rovers']['without_base'] == 2 and w['candidates_after'] == 2, message(w))
        patch('B2', {'near_excluded': True})
        verifier('le caster fait ce que l\'aperçu annonçait : B5', attendre(lambda: par_compte().get('limite') == 'B5', 60) and
                 par_compte().get('tout') == 'B1', str(par_compte()))
        patch('B5', {'near_excluded': True})
        verifier('plus aucune base à lui : envoi arrêté, connexion ouverte', attendre(
            lambda: 'limite' in par_compte() and par_compte()['limite'] is None, 40) and lim.muet() and lim.vivant, str(par_compte()))
        patch('B2', {'near_excluded': False})
        verifier('B2 rendue : la même connexion reprend', attendre(lambda: par_compte().get('limite') == 'B2', 40) and
                 lim.vivant and not lim.muet(), str(par_compte()))
        patch('B5', {'near_excluded': False})
        s, _ = appel(port, 'PATCH', f'/api/v1/rover-accounts/{ids["limite"]}', admin, {'mounts': ['NEAR', 'B5']})
        verifier('droit à B2 retiré : B5, sans coupure', s == 200 and attendre(lambda: par_compte().get('limite') == 'B5', 40)
                 and lim.vivant, f'{s} {par_compte()}')
        verifier('compte de tout le réseau : ni déplacé, ni coupé', par_compte().get('tout') == 'B1' and tou.vivant)
        for r in (lim, seul, tou):
            r.fermer()
        appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserve_all': False})
        time.sleep(12)

        print('7. Dernière base retirée, puis réservée')
        for mp in ('B2', 'B3', 'B5'):
            patch(mp, {'near_excluded': True})
        a, nomme, autre = rover(1), rover(None, 'B1'), rover(None, 'B2')
        verifier('un rover NEAR sur B1, seule base restante', attendre(lambda: servies() == ['B1'], 60), str(servies()))
        patch('B1', {'near_excluded': True})
        verifier('dernière base retirée : envoi arrêté, connexion ouverte', attendre(lambda: servies() == ['-'], 40) and
                 a.muet() and a.vivant, str(servies()))
        verifier('B1 par son nom : toujours servie', nomme.vivant and not nomme.muet())
        patch('B1', {'near_excluded': False})
        verifier('rendue : la même connexion reprend', attendre(lambda: servies() == ['B1'], 40) and a.vivant and
                 not a.muet(), str(servies()))
        s, _ = appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserved': ['B1']})
        verifier('B1 réservée', s == 200 and base('B1').get('near', {}).get('reserved') is True)
        verifier('le rover NEAR ne la reçoit plus, connexion ouverte', attendre(lambda: servies() == ['-'], 25) and
                 a.muet() and a.vivant, str(servies()))
        verifier('les autres sessions restent (B2 par son nom)', autre.vivant)
        verifier('jamais redonnée, rien à couper pour le hub', not attendre(lambda: 'B1' in servies(), 25)
                 and journal('near_reserved_cut') == [], str(journal('near_reserved_cut')))
        a.fermer()
        # Caster d'avant, qui laisserait la base au rover : seul le relevé est simulé, la session est vraie.
        q("CREATE FUNCTION essai_vieux() RETURNS trigger LANGUAGE plpgsql AS 'BEGIN"
          " NEW.value := jsonb_set(NEW.value, ''{rovers}'', (SELECT coalesce(jsonb_agg(CASE WHEN x->>''mountpoint'' = ''NEAR''"
          " THEN x || ''{\"base\": \"B1\", \"served_by\": \"base\"}'' ELSE x END), ''[]'') FROM jsonb_array_elements(NEW.value->''rovers'') x));"
          " RETURN NEW; END'")
        q("CREATE TRIGGER essai_vieux BEFORE INSERT OR UPDATE ON settings FOR EACH ROW WHEN (NEW.key = 'caster:virtual')"
          " EXECUTE FUNCTION essai_vieux()")
        b = rover(1)
        verifier('caster d\'avant : session coupée par le hub', attendre(lambda: not b.vivant, 45))
        q('DROP TRIGGER essai_vieux ON settings')
        verifier('journal : nombre seulement', journal('near_reserved_cut') and
                 journal('near_reserved_cut')[0][2] == {'automatic': True, 'sessions': 1}, str(journal('near_reserved_cut')))
        verifier('les sessions qui demandent une base par son nom restent', autre.vivant)
        s, v = appel(port, 'GET', '/api/v1/rover/bases', admin)
        elig = {x['mountpoint']: x['served_by_near'] for x in (v or {}).get('bases', v.get('items', []) if v else [])}
        verifier('conseil des rovers : ni B1 (réservée) ni B2 (retirée) par NEAR', elig.get('B1') is False and
                 elig.get('B2') is False, str(elig))
        s, w = apercu({'mountpoints': ['B1'], 'near_excluded': False}, op)
        verifier('aperçu : B1 resterait hors de NEAR (réservée)', s == 200 and w['still_out'] == 1 and
                 w['candidates_after'] == w['candidates_before'], message(w))
        appel(port, 'PUT', '/api/v1/rover-access', admin, {'reserved': []})
        for mp in ('B2', 'B3', 'B5'):
            patch(mp, {'near_excluded': False})
        s, v = appel(port, 'GET', '/api/v1/rover/bases', admin)
        elig = {x['mountpoint']: x['served_by_near'] for x in (v or {}).get('bases', v.get('items', []) if v else [])}
        verifier('tout rendu : B1 et B2 de nouveau par NEAR', elig.get('B1') is True and elig.get('B2') is True, str(elig))
        for r in (a, b, nomme, autre):
            r.fermer()

        print('8. Antenne déplacée')
        def positions(mp, dn):
            q("INSERT INTO base_ppp (mountpoint, at, de, dn, du, sigma_e, sigma_n, sigma_u, n_sat, fixed)"
              f" SELECT '{mp}', now() - make_interval(secs => g), 0.003, {dn}, 0.005, 0.005, 0.005, 0.01, 20, true"
              f" FROM generate_series(1, 5) g")

        def verdict(mp, attendu, delai=200):
            def vu():
                q("UPDATE base_ppp SET at = now() - make_interval(secs => id % 7)")
                return q(f"SELECT count(*) FROM base_watch WHERE mountpoint = '{mp}' AND verdict = '{attendu}'"
                         " AND updated_at > now() - interval '10 seconds'") == '1'
            return attendre(vu, delai, 1)

        q("INSERT INTO base_watch (mountpoint, verdict, confidence, summary, evidence, since, updated_at) VALUES"
          " ('B1', 'ok', 0.9, '', '{}', now(), now()) ON CONFLICT DO NOTHING")
        for mp in ('B2', 'B3', 'B5'):
            positions(mp, 0.004)
        positions('B1', 0.9)
        verifier('B1 : verdict « déplacée »', verdict('B1', 'moved'))
        attendre(lambda: marquees() == {'B1'}, 60)
        n = base('B1').get('near') or {}
        verifier('B1 retirée d\'office, elle seule, sans « retrait d\'opérateur »', marquees() == {'B1'} and n.get('moved_at')
                 and n.get('excluded') is False, f'{marquees()} {n}')
        verifier('journal : retrait automatique', [x[0] for x in journal('base_near_moved')] == ['B1'])
        q("DELETE FROM base_ppp WHERE mountpoint = 'B1'")
        positions('B1', 0.004)
        verifier('verdict revenu à « ok »', verdict('B1', 'ok'))
        verifier('pas rendue avant une heure', marquees() == {'B1'})
        q("UPDATE base_watch SET since = now() - interval '61 minutes' WHERE mountpoint = 'B1'")
        q("UPDATE bases SET state = 'degraded' WHERE mountpoint = 'B1'")
        verifier('rendue après une heure de verdict stable, même « dégradée »',
                 attendre(lambda: verdict('B1', 'ok', 2) and marquees() == set(), 150, 1), str(marquees()))
        verifier('journal : retour automatique', [x[0] for x in journal('base_near_restored')] == ['B1'])
        q("UPDATE bases SET state = 'active' WHERE mountpoint = 'B1'")
        q("DELETE FROM base_ppp")
        for mp, dn in (('B1', 0.9), ('B2', 0.9), ('B3', 0.004), ('B5', 0.004)):
            positions(mp, dn)
        ok = verdict('B1', 'moved') and verdict('B2', 'moved')
        verifier('deux bases « déplacées » sur quatre', ok)
        verifier('part anormale : alerte ouverte', attendre(
            lambda: q("SELECT count(*) FROM alerts WHERE key = 'near:antennes' AND resolved_at IS NULL") == '1', 90))
        verifier('NEAR n\'est pas vidé', marquees() == set() and q('SELECT count(*) FROM base_near') == '0', str(marquees()))

        print('8 bis. Déplacements successifs')
        # Vingt bases de plus, suivies mais sans source : sans elles, deux bases sur quatre sont déjà un
        # « mode commun » pour la surveillance, qui ne juge alors plus aucune antenne sûrement déplacée.
        q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon, last_seen_at) SELECT 'X' || g, 'local', 'active',"
          " 'FRA', 10, 10, now() FROM generate_series(1, 20) g")

        def tourner(condition, delai=240):
            def pas():
                q("UPDATE bases SET last_seen_at = now() WHERE mountpoint LIKE 'X%'")
                q("UPDATE base_ppp SET at = now() - make_interval(secs => id % 7)")
                return condition()
            return attendre(pas, delai, 1)

        def deplacer(mp, dn):
            q(f"DELETE FROM base_ppp WHERE mountpoint = '{mp}'")
            positions(mp, dn)

        def jugees(**attendu):
            v = dict(x.split('=') for x in (q("SELECT string_agg(mountpoint || '=' || verdict, ' ') FROM base_watch"
                                              " WHERE updated_at > now() - interval '3 minutes'") or '').split())
            return all(v.get(k) == w for k, w in attendu.items())

        def alerte():
            return q("SELECT coalesce(max(message), '') FROM alerts WHERE key = 'near:antennes' AND resolved_at IS NULL")

        def vieillir():
            q("UPDATE base_near SET moved_at = moved_at - interval '11 minutes' WHERE moved_at IS NOT NULL")

        q('DELETE FROM base_ppp')
        q('DELETE FROM base_watch')
        q("UPDATE bases SET state = 'active' WHERE origin = 'local'")
        for mp in ('B1', 'B2', 'B3', 'B5'):
            positions(mp, 0.004)
        verifier('quatre bases à position stable, alerte fermée',
                 tourner(lambda: jugees(B1='ok', B2='ok', B3='ok', B5='ok') and not alerte()))
        deplacer('B1', 0.9)
        verifier('première base déplacée : retirée', tourner(lambda: marquees() == {'B1'}), str(marquees()))
        deplacer('B2', 0.9)
        verifier('deuxième dans les dix minutes : « à la fois », alerte, pas retirée',
                 tourner(lambda: jugees(B2='moved') and 'B2' in alerte()) and marquees() == {'B1'}, f'{marquees()} {alerte()}')
        vieillir()
        verifier('la première toujours déplacée depuis plus longtemps : la deuxième sort aussi',
                 tourner(lambda: marquees() == {'B1', 'B2'} and not alerte()), f'{marquees()} {alerte()}')
        vieillir()
        deplacer('B3', 0.9)
        verifier('troisième sur quatre bases connectées : gardée, alerte',
                 tourner(lambda: jugees(B3='moved') and 'moitié' in alerte()) and marquees() == {'B1', 'B2'},
                 f'{marquees()} {alerte()}')
        r = rover(200)
        verifier('un nouveau rover reçoit encore une base', attendre(lambda: servies() and servies() != ['-'], 60), str(servies()))
        r.fermer()
        # Bases qui reviennent d'elles-mêmes à « ok » : le calcul est douteux, la suivante n'est pas retirée.
        deplacer('B1', 0.004)
        deplacer('B2', 0.004)
        verifier('deux bases revenues à « ok », en attente : la troisième n\'est toujours pas retirée',
                 tourner(lambda: jugees(B1='ok', B2='ok', B3='moved') and "l'étaient à la fois" in alerte()) and
                 marquees() == {'B1', 'B2'}, f'{marquees()} {alerte()}')
        verifier('fiche de B1 : « stable », encore hors de NEAR', base('B1')['near']['moved_state'] == 'stable')
        q("UPDATE base_watch SET since = now() - interval '61 minutes' WHERE mountpoint IN ('B1', 'B2')")
        verifier('leur heure passée, elles reviennent et la troisième sort', tourner(lambda: marquees() == {'B3'} and not alerte()),
                 f'{marquees()} {alerte()}')

        print('8 ter. Remettre une base jugée déplacée')
        op3 = libere()
        rs = [rover(59), rover(61)]
        verifier('deux rovers près de B3 reçoivent B5', attendre(lambda: servies() == ['B5', 'B5'], 60), str(servies()))
        attendre(lambda: q("SELECT count(*) FROM sessions WHERE ended_at IS NULL AND lat IS NOT NULL AND"
                           " mountpoint = 'NEAR'") == '2', 60)
        verifier('fiche : encore jugée déplacée', base('B3')['near']['moved_state'] == 'moved')
        q("UPDATE bases SET ppp_enabled = false, rtk_enabled = false WHERE mountpoint = 'B3'")
        q("DELETE FROM base_ppp WHERE mountpoint = 'B3'")
        verifier('sans position : « unknown », elle ne reviendra pas seule',
                 tourner(lambda: base('B3')['near']['moved_state'] == 'unknown'), str(base('B3').get('near')))
        time.sleep(6)
        rendre = {'mountpoints': ['B3'], 'near_excluded': False}
        s, w = apercu(rendre, op3)
        verifier('aperçu en lot : elle resterait écartée', s == 200 and (w['changed'], w['still_out']) == (0, 1) and
                 w['rovers']['change'] == 0, message(w))
        s, v = appel(port, 'POST', '/api/v1/bases/bulk', admin, {'mountpoints': ['B3'], 'set': {'near_excluded': False}})
        verifier('en lot : rien de changé, comme annoncé', s == 200 and v['near']['changed'] == [] and marquees() == {'B3'}, message(v))
        # Retirée aussi par un opérateur : le PATCH ne lève que ce retrait-là.
        patch('B3', {'near_excluded': True, 'near_reason': 'mât'})
        s, w = apercu({**rendre, 'single': True}, op3)
        verifier('retirée et déplacée : l\'aperçu dit qu\'elle resterait écartée', s == 200 and w['state'] == 'ok' and
                 (w['changed'], w['still_out'], w['rovers']['change']) == (1, 1, 0), message(w))
        s, v = patch('B3', {'near_excluded': False})
        n = (v or {}).get('near') or {}
        time.sleep(12)
        verifier('et elle le reste : seul le retrait de l\'opérateur est levé', s == 200 and n.get('excluded') is False and
                 n.get('moved_at') and marquees() == {'B3'} and servies() == ['B5', 'B5'], f'{n} {marquees()} {servies()}')
        s, w = apercu({**rendre, 'single': True}, op3)
        verifier('déplacée seulement : l\'aperçu d\'une base compte son retour', s == 200 and w['state'] == 'ok' and
                 (w['changed'], w['still_out'], w['rovers']['change']) == (1, 0, 2) and
                 w['candidates_after'] == w['candidates_before'] + 1, message(w))
        s, v = patch('B3', {'near_excluded': False})
        verifier('remise : le caster fait ce que l\'aperçu annonçait', s == 200 and 'near' not in v and
                 attendre(lambda: servies() == ['B3', 'B3'], 60), str(servies()))
        for r in rs:
            r.fermer()
        q("DELETE FROM bases WHERE mountpoint LIKE 'X%'")

        print('8 quater. Réception de la source avant mise en service')
        q("""INSERT INTO settings (key,value) VALUES ('bases:inscription_libre','{"enabled": true}')""")
        s, v = appel(port, 'POST', '/api/v1/register', None, {'mountpoint': 'OBS', 'lat': 48.58, 'lon': 7.75})
        verifier('inscription reçue', s == 200 and v['state'] == 'validation')
        q("""INSERT INTO pairing_requests(id,state,station_pub,commitment,hub_nonce,ca_fp,code,peer_ip,
               expires_at,reveal_before) VALUES ('liaison','pending','essai','essai','essai','essai',
               '123456','127.0.0.1',now()+interval '1 hour',now()+interval '1 minute')""")
        s, _ = appel(port, 'POST', '/api/v1/pairing/liaison/accept', admin,
                     {'code': '123456', 'mountpoint': 'LIAISON', 'create': True})
        verifier('nouvelle demande acceptée', s == 200)
        for mp, secret in [('OBS', v['ntrip']['password']),
                           ('LIAISON', q("SELECT source_password FROM bases WHERE mountpoint='LIAISON'"))]:
            verifier(f'{mp} présente dans le fichier des sources',
                     attendre(lambda: f'{mp}:' in (gen / 'source.auth').read_text(errors='replace'), 30))
            source = Source(ntrip, mp, secret)
            ouverts.append(source)
            verifier(f'{mp} : source en observation reçue', 'OK' in source.reponse)
            s, _ = appel(port, 'PATCH', f'/api/v1/rover-accounts/{ids["limite"]}', admin,
                         {'mounts': ['NEAR', 'B5', mp]})
            verifier(f'{mp} : compte limité configuré avec le nom demandé', s == 200)
            verifier(f'{mp} : observation hors NEAR', mp in marquees())
            verifier(f'{mp} : autre base toujours servie au compte complet',
                     ecr.servi(ntrip, 'B2', 'tout', mdps['tout'])[0])
            for nom in (None, 'limite', 'tout'):
                statut = ecr.statut(ntrip, mp, nom, mdps.get(nom))
                verifier(f'{mp} non distribuée au compte {nom or "public"}', statut in ('401', '403'), statut)
            position(q, mp)
            if mp == 'OBS':
                s, _ = appel(port, 'POST', f'/api/v1/bases/{mp}/state', admin, {'state': 'active'})
                verifier('validation de l’inscription', s == 200)
                verifier(f'{mp} : mise en service et retour dans NEAR', attendre(lambda: publiee(mp) and mp not in marquees(), 35))
            else:  # accord donné à l'appairage : en service sans autre clic, mais NEAR attend le contrôle de sa position
                verifier(f'{mp} : mise en service automatique, position à contrôler', attendre(
                    lambda: q(f"SELECT state FROM bases WHERE mountpoint='{mp}'") == 'active', 35) and
                    base(mp)['near']['pending'] == 'automatic_service', str(base(mp).get('near')))
            for nom in (None, 'limite', 'tout'):
                verifier(f'{mp} : après mise en service, lecture par {nom or "public"}', attendre(
                    lambda: ecr.servi(ntrip, mp, nom, mdps.get(nom))[0], 15))
            if mp == 'LIAISON':
                candidate = lambda: {x['mountpoint']: x['near_candidate'] for x in releve().get('bases', [])}.get(mp)  # noqa: E731
                verifier(f'{mp} : lue par son nom, le caster ne la donne pas à NEAR',
                         attendre(lambda: candidate() is False, 30) and mp in marquees(), str(candidate()))
                s, v = patch(mp, {'near_excluded': False})
                verifier(f'{mp} : un clic d’un opérateur, et le caster la donne à NEAR', s == 200 and 'near' not in v and
                         mp not in marquees() and attendre(lambda: candidate() is True, 60), f'{message(v)} {candidate()}')

        print('9. Rechargement refusé par le caster')
        verifier('table reprise : rien en attente', attendre(lambda: appel(port, 'GET', '/api/v1/near/state', admin)[1] ==
                 {'caster_pending': False}, 90))
        bon = (gen / 'caster.yaml').read_text()
        caster.send_signal(signal.SIGTERM)
        caster.wait(timeout=20)
        s, v = patch('B3', {'near_excluded': True})
        verifier('enregistré, pas appliqué : dit', s == 200 and v['near']['excluded'] is True and
                 v['caster_reloaded'] is False and v.get('caster_error'), f'{s} {message(v)}')
        s, v = appel(port, 'POST', '/api/v1/bases/bulk', admin, {'mountpoints': ['B5'], 'set': {'near_excluded': True}})
        verifier('action groupée : idem', s == 200 and v['caster_reloaded'] is False and v['near']['changed'] == ['B5'],
                 message(v))
        s, v = patch('B1', {'identifier': 'Base B1'}, jetons['owner'])
        verifier('propriétaire : dit sans détail technique', s == 200 and v['caster_reloaded'] is False and
                 'caster_error' not in v, message(v))
        ok = attendre(lambda: (apercu(lot, admin, attend=False)[1] or {}).get('state') == 'unknown', 60, 5)
        verifier('aperçu sans caster : inconnu', ok)
        verifier('caster.yaml intact', (gen / 'caster.yaml').read_text() == bon)
        etat = lambda: appel(port, 'GET', '/api/v1/near/state', admin)[1]  # noqa: E731
        verifier('table en attente : dit', etat() == {'caster_pending': True}, str(etat()))
        caster = subprocess.Popen([args.caster, '-c', str(gen / 'caster.yaml')], cwd=dc, env={'PATH': '/usr/bin:/bin'},
                                  stdout=sortie, stderr=subprocess.STDOUT)
        verifier('caster revenu : le hub lui rend sa table seul, plus rien en attente',
                 attendre(lambda: etat() == {'caster_pending': False}, 150, 2), str(etat()))
        print("10. Avance sans balises, autres publications toujours reprises")
        s, v = appel(port, "PUT", "/api/v1/near", admin, {"hysteresis_m": 2000})
        verifier("avance réglée", s == 200 and v["hysteresis_m"] == 2000, message(v))
        (gen / "caster.yaml").write_text("".join(l for l in bon.splitlines(True) if "bloc NEAR" not in l))
        s, v = appel(port, "POST", "/api/v1/bases", admin, {"mountpoint":"SANSBAL", "identifier":"Essai",
                 "country":"FRA", "lat":45, "lon":3, "state":"active"})
        verifier("nouvelle base rechargée malgré le bloc absent", s in (200, 201) and v.get("caster_reloaded"), message(v))
        src = Source(ntrip, "SANSBAL", v["source_credentials"]["password"])
        ouverts.append(src)
        verifier("nouvelle source acceptée malgré le bloc absent", "OK" in src.reponse, src.reponse.strip())
        s, v = appel(port, "GET", "/api/v1/near", admin)
        verifier("avance distincte toujours en attente", s == 200 and v["pending"])
    finally:
        for o in ouverts:
            o.fermer()
        hub.arreter()
        if caster.poll() is None:
            caster.send_signal(signal.SIGTERM)
            try:
                caster.wait(timeout=20)
            except subprocess.TimeoutExpired:
                caster.kill()
        sortie.close()
    log = (racine / 'c-near.log').read_text(errors='replace')
    verifier('journal du hub sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in log and
             'runtime error' not in log and 'LeakSanitizer' not in log)


if __name__ == '__main__':
    ecr.essais = essais
    # Même préparation (base jetable, secrets) et même bilan que l'essai des comptes.
    ecr.main()
