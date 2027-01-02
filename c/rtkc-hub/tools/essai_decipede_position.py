#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Position donnée à une base Decipede dans sa configuration (docs/hub-c/point-reference.md) : « fixed »
pour une position contrôlée, ramenée à l'antenne ; sinon la base reste en relevé et le hub dit pourquoi.

Hub, tâches de fond et faux caster sur 127.0.0.1, base PostgreSQL jetable. Les positions attendues sont
calculées ici (tools/essai_point_reference.py), sans le code du hub.

  tools/base_jetable.sh python3 -I tools/essai_decipede_position.py --c build/mh-backoffice-san \\
      --poller build/mh-poller-san --faux-caster build/faux-caster

Chaque contrôle imprime « ok » ou « ÉCHEC » ; sortie 1 au moindre échec. Rien ne sort de la machine.
"""
import argparse
import json
import math
import os
import re
import shutil
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_adoption_ppp as ad  # noqa: E402
import essai_point_reference as pr  # noqa: E402
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402

verifier, q, monter = ad.verifier, ad.q, pr.monter
R0, R1, R2 = ad.R0, ad.R1, ad.R2

# Toutes les valeurs de bases.ref_source que le hub écrit, et la décision pour une base Decipede.
CONTROLEES = ('manual', 'declared', 'ppp', 'réseau', 'levé absolu 12', 'auto-PPP', 'auto-RTK', 'auto-réseau')
NON_CONTROLEES = ('rtcm1005', None, 'inconnue', 'levé absolu', 'auto-')


class Station:
    """Une base Decipede : elle garde l'ETag de sa configuration et ne change rien sur un 304."""

    def __init__(self, port, jeton_reseau, ident):
        self.url = f'http://127.0.0.1:{port}/api/v1/decipede/{jeton_reseau}/config.json?b={ident}'
        self.etag, self.cfg, self.reglages = None, None, 0

    def demander(self):
        """Statut rendu par le hub ; `reglages` compte les configurations appliquées."""
        r = urllib.request.Request(self.url, headers={'If-None-Match': self.etag} if self.etag else {})
        try:
            with urllib.request.urlopen(r, timeout=30) as f:
                self.cfg, self.etag = json.loads(f.read()), f.headers['etag']
                self.reglages += 1
                return f.status
        except urllib.error.HTTPError as e:
            return e.code

    def neuve(self):
        self.etag = None
        self.demander()
        return self.cfg

    def en_releve(self):
        c = self.cfg or {}
        return (c.get('base_mode'), c.get('base_duration'), c.get('base_pdop')) == ('time', 300, 2) and 'base_lat' not in c

    def fixe_a(self, xyz):
        """Écart (m) à la position attendue, ou None si la base n'est pas en position fixe."""
        c = self.cfg or {}
        if c.get('base_mode') != 'fixed':
            return None
        return math.dist(pr.ecef(math.radians(c['base_lat']), math.radians(c['base_lon']), c['base_alt']), xyz)


def sources_du_code():
    """Valeurs de ref_source écrites en toutes lettres par le hub et ses migrations."""
    racine = ICI.parents[2]
    vues = set()
    for f in [*(ICI.parent / 'src').glob('*.[ch]'), *(racine / 'c/rtkc-hub/migrations').glob('*.sql')]:
        if f.name != 'sql_rust.h':
            vues |= set(re.findall(r"\bref_source\s*=\s*'([^']*)'", f.read_text(encoding='utf-8')))
    return vues


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    ap.add_argument('--poller', required=True)
    ap.add_argument('--faux-caster', required=True)
    a = ap.parse_args()
    a.transform = None
    base_url = os.environ['MH_PUB_DB_URL']
    racine = Path(tempfile.mkdtemp(prefix='essai-decipede-'))
    print(f'dossier de l\'essai : {racine}')
    socle.psql(base_url, 'postgres', 'CREATE DATABASE adopt')
    fc, mapi_port = ad.demarrer_faux_mapi(Path(a.faux_caster).resolve(), racine / 'mapi', racine / 'mapi.log')
    (racine / 'caster').mkdir()
    pile = ad.Pile(a, base_url, socle.url_pour(base_url, 'adopt'), racine, {
        'ADMIN_PASSWORD': ad.ADMIN, 'CASTER_ADM_PORT': str(mapi_port), 'CASTER_CONFIG_DIR': str(racine / 'caster'),
        'MAPI_PASSWORD': 'mapi-factice', 'HUB_DECIPEDE': 'on'}, 'hub')
    verifier(pile.demarrer(), 'le hub démarre')
    port, jeton = pile.h.port, ad.connexion(pile.h.port)
    api = lambda m, ch, corps=None: requete(port, m, '/api/v1' + ch, corps, jeton=jeton)  # noqa: E731
    _, js = api('POST', '/decipede/network', {})
    reseau = js['config_url'].split('/')[-2]
    numero = 0

    def base(mp, **champs):
        nonlocal numero
        numero += 1
        ident = f'{numero:016x}'
        s, _ = api('POST', '/bases', {'mountpoint': mp, 'origin': 'local', **champs})
        s2, _ = api('PATCH', f'/bases/{mp}', {'decipede_id': ident})
        verifier((s, s2) == (200, 200), f'{mp} : base créée et associée ({s}, {s2})')
        return Station(port, reseau, ident)

    def poser(mp, xyz, source, point='arp', hauteur=None):
        q(base_url, f"UPDATE bases SET ref_x = {xyz[0]!r}, ref_y = {xyz[1]!r}, ref_z = {xyz[2]!r}, "
                    f"ref_source = {'NULL' if source is None else repr(source)}, "
                    f"ref_point = {'NULL' if point is None else repr(point)}, "
                    f"arp_height_m = {'NULL' if hauteur is None else hauteur} WHERE mountpoint = '{mp}'")

    def dite(mp):
        """Ce que le hub dit de la position, dans la fiche et dans la liste (les mêmes)."""
        f, l = api('GET', f'/bases/{mp}')[1], api('GET', '/bases?limit=2000')[1]
        l = next(b for b in l['items'] if b['mountpoint'] == mp)
        d = f.get('decipede_position')
        return (d or {}).get('mode'), (d or {}).get('reason'), l.get('decipede_position') == d

    def servie(mp):
        return q(base_url, f"SELECT base_mode, reference_generation, etag FROM decipede_served WHERE mountpoint = '{mp}' ORDER BY id DESC LIMIT 1")

    generation = lambda mp: q(base_url, f"SELECT COALESCE((SELECT reference_generation FROM station_state WHERE mountpoint = '{mp}'), 0)")  # noqa: E731

    print('== S1 : première position reçue d\'une base neuve')
    st = base('DCP1')
    st.demander()
    verifier(st.en_releve() and dite('DCP1') == ('time', 'no_reference', True), f'S1 : sans position, en relevé ({dite("DCP1")})')
    pr.caster_voit(racine, {'DCP1': R0})
    vue = pr.attendre(lambda: q(base_url, "SELECT ref_source FROM bases WHERE mountpoint = 'DCP1' AND ref_x IS NOT NULL"), 130)
    verifier(vue == 'rtcm1005', f'S1 : la première 1005 est enregistrée ({vue})')
    s = st.demander()
    verifier(st.en_releve() and s == 304 and st.reglages == 1,
             f'S1 : position non contrôlée, la base reste en relevé et ne recommence pas ({s}, {st.cfg.get("base_mode")})')
    verifier(dite('DCP1') == ('time', 'not_checked', True), f'S1 : position dite provisoire ({dite("DCP1")})')

    print('== S2 : la position est contrôlée, puis redevient automatique')
    s, _ = api('PATCH', '/bases/DCP1', dict(zip(('ref_x', 'ref_y', 'ref_z'), R1)))
    s2, d = st.demander(), None
    d = st.fixe_a(R1)
    verifier((s, s2) == (200, 200) and d is not None and d < 5e-4, f'S2 : position saisie donnée à la base ({s2}, écart {d} m)')
    verifier(servie('DCP1') == f'fixed|{generation("DCP1")}|{st.etag}' and dite('DCP1') == ('fixed', None, True),
             f'S2 : livraison notée avec sa génération ({servie("DCP1")})')
    for corps in ({'identifier': 'autre nom'}, {'arp_height_m': 1.2}, dict(zip(('ref_x', 'ref_y', 'ref_z'), R1))):
        api('PATCH', '/bases/DCP1', corps)
        verifier(st.demander() == 304, f'S2 : rien ne change pour la base ({", ".join(corps)})')
    s, _ = api('PATCH', '/bases/DCP1', {'reset_reference': True})
    s2 = st.demander()
    verifier((s, s2) == (200, 200) and st.en_releve() and dite('DCP1') == ('time', 'not_checked', True),
             f'S2 : reprise du message 1005, retour en relevé ({s}, {s2}, {dite("DCP1")})')

    print('== S3 : une base de chaque sorte')
    ecrites = sources_du_code()
    verifier(ecrites == {'manual', 'ppp', 'réseau', 'rtcm1005'}, f'S3 : sources écrites en toutes lettres par le hub connues ({sorted(ecrites)})')
    st = base('DCP2', **dict(zip(('ref_x', 'ref_y', 'ref_z'), R2)))
    st.demander()
    src, d = q(base_url, "SELECT ref_source FROM bases WHERE mountpoint = 'DCP2'"), st.fixe_a(R2)
    verifier(src == 'declared' and d is not None and d < 5e-4, f'S3 : position donnée à la création ({src}, écart {d} m)')
    fixe = st.etag
    for source in CONTROLEES:
        poser('DCP2', R2, source)
        s = st.demander()
        verifier(s == 304 and st.etag == fixe and servie('DCP2').startswith('fixed|'), f'S3 : « {source} » : reste en position fixe ({s})')
    for source in NON_CONTROLEES:
        poser('DCP2', R2, source)
        st.neuve()
        verifier(st.en_releve() and dite('DCP2') == ('time', 'not_checked', True), f'S3 : « {source} » : en relevé ({dite("DCP2")})')

    print('== S4 : point de référence et hauteur d\'antenne')
    for point, hauteur, attendu in (('marker', 1.5, monter(R0, 1.5)), ('marker', 0, R0), ('arp', 1.5, R0), ('arp', None, R0),
                                    ('apc_l1', None, R0), (None, None, R0)):
        poser('DCP2', R0, 'levé absolu 12', point, hauteur)
        st.neuve()
        d = st.fixe_a(attendu)
        verifier(d is not None and d < 5e-4 and dite('DCP2') == ('fixed', None, True),
                 f'S4 : point {point}, hauteur {hauteur} : position de l\'antenne (écart {d} m)')
    poser('DCP2', R0, 'levé absolu 12', 'marker', None)
    st.neuve()
    verifier(st.en_releve() and dite('DCP2') == ('time', 'antenna_height', True), f'S4 : hauteur inconnue : en relevé ({dite("DCP2")})')
    s, _ = api('PATCH', '/bases/DCP2', {'arp_height_m': 1.6})
    s2, g = st.demander(), generation('DCP2')
    d = st.fixe_a(monter(R0, 1.6))
    verifier((s, s2) == (200, 200) and d is not None and d < 5e-4 and servie('DCP2').split('|')[1] == g,
             f'S4 : hauteur donnée : la base reçoit la position de l\'antenne ({s2}, écart {d} m)')
    for declaree, mode in ((1.605, 'fixed'), (1.7, 'time')):
        q(base_url, "INSERT INTO station_metadata (mountpoint, doc) VALUES ('DCP2', "
                    f"'{{\"antenna\": {{\"arp_height_m\": {declaree}}}}}') ON CONFLICT (mountpoint) DO UPDATE SET doc = EXCLUDED.doc")
        st.neuve()
        verifier(st.cfg.get('base_mode') == mode and dite('DCP2')[0] == mode, f'S4 : Station à {declaree} m, hub à 1,6 m : « {mode} »')

    print('== S5 : les autres bases')
    api('POST', '/bases', {'mountpoint': 'AUTRE', 'origin': 'local'})
    f = api('GET', '/bases/AUTRE')[1]
    verifier(f['mountpoint'] == 'AUTRE' and 'decipede_position' not in f, 'S5 : une base sans station Decipede n\'a pas ce champ')

    rcs = pile.arreter()
    fc.terminate()
    fc.wait(timeout=10)
    verifier(rcs.get('hub') == 0 and rcs.get('poller') == 0, f'arrêt propre ({rcs})')
    tout = ''.join(p.read_text(errors='replace') for p in sorted(racine.glob('**/*.log')) if p.name != 'mapi.log')
    for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
        verifier(m not in tout, f'aucun rapport « {m} » dans les journaux')
    print(f'{len(ad.ECHECS)} échec(s)')
    if not ad.ECHECS:
        shutil.rmtree(racine, ignore_errors=True)  # gardé en cas d'échec, pour les journaux
    return 1 if ad.ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
