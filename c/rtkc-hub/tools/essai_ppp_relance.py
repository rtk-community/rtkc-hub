#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contrôle des bases (`gnss-ppp live`, src/ppp_live.c) : réglages changés en cours de route, PPP
sans solution neuve, époque en avance. Écarts voulus avec le Rust (docs/hub-c/architecture.md, § 7).

Le vrai service tour par tour (commandes live_* de mh-service-cli), une base PostgreSQL jetable, un
faux caster sur 127.0.0.1 et des bases simulées par mh-gnss-sim ; pièces reprises de
compare_gnss_ppp_live.py. Heure du service figée ; les durées se mesurent en horloge monotone réelle
(délai d'alerte réglé ici à quelques secondes).

1. repère : une base suivie déclarée en ETRF2000 avec des coordonnées ITRF2020 est corrigée ; l'écart
   d'environ 0,8 m disparaît, la moyenne et la position de l'ancien repère sont effacées aussitôt ;
   date et vitesse de la position de référence (valeurs inventées) : l'écart noté, celui que juge la
   surveillance, compare la solution et la position au même instant ; sans date ou sans vitesse, il est
   celui d'avant, au nombre près ;
2. antenne, point de référence, hauteur : appliqués au suivi en cours ; un changement sans effet sur le
   calcul (hauteur alors que la référence est à l'ARP, autre écriture du même nom d'antenne) ne le
   relance pas ;
3. liaison RTK de contrôle : même chose ;
4. alerte ppp:silent après une première solution : ni avant le délai, ni pour une base retirée du
   suivi ; que les corrections manquent ou que le flux soit muet ; résolue par une solution neuve ;
   service redémarré pendant la panne : le délai repart ; aucune alerte ne reste ouverte pour une base
   qui n'est plus suivie ; réglage changé service arrêté : moyennes gardées en base oubliées ;
5. époque datée 60 s dans le futur : la liaison RTK continue ; un flux entièrement en avance est dit ;
6. antennes de satellite : une table qui donne leur variation ne change rien au calcul en direct quand
   PPP_SSR_SAT_PCV est absent ou à 0 ; à 1, la position se déplace.

    tools/base_jetable.sh python3 -I tools/essai_ppp_relance.py --c build/mh-service-san \\
      --hubctl build/mh-hubctl-san --sim build/mh-gnss-sim-san
"""
import argparse
import base64
import json
import math
import os
import random
import sys
import tempfile
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_ginan as cg  # noqa: E402
import compare_ginan_sync as cs  # noqa: E402
import compare_gnss_ppp_live as cl  # noqa: E402
import compare_ssr as css  # noqa: E402
import essai_antenne_satellite as eas  # noqa: E402

A, B = 'BASEA', 'BASEB'
T0 = cl.T0


def antenne(nom, haut_mm):
    """Bloc ANTEX : GPS L1 et L2, Galileo E1 et E5a, même décalage vertical partout."""
    t = ('                                                            START OF ANTENNA\n'
         f'{nom:<20}{"":<20}                    TYPE / SERIAL NO\n')
    for f in ('G01', 'G02', 'E01', 'E05'):
        t += (f'   {f}                                                      START OF FREQUENCY\n'
              f'{0.0:10.2f}{0.0:10.2f}{haut_mm:10.2f}                              NORTH / EAST / UP\n'
              f'   {f}                                                      END OF FREQUENCY\n')
    return t + '                                                            END OF ANTENNA\n'


class Essai:
    def __init__(self, c, url, bases, antex):
        self.c, self.url, self.bases, self.antex = c, url, bases, antex
        self.cote = cl.Cote(c, url, 'C', c.p.pid)
        self.verifs = self.echecs = 0

    def ok(self, vrai, quoi, vu=None):
        self.verifs += 1
        if vrai:
            print(f'ok     {quoi}' + (f' ({vu})' if vu is not None else ''), flush=True)
        else:
            self.echecs += 1
            print(f'ÉCHEC  {quoi}' + (f' : {vu}' if vu is not None else ''), flush=True)

    def sql(self, q):
        cs.psql(self.url, q)

    def un(self, q):
        r = cs.psql(self.url, q, rows=True)
        return [x.rstrip('\n') for x in r[0]] if r else None

    def debut(self, ppp, rtk, silence=1800, muet=600, service=None, **plus):
        """Service neuf, tables neuves ; références vraies (ITRF2020), aucune antenne."""
        self.cote.caster.vider()
        self.cote.caster.ouverts = {A, B, cl.SSR_MP}
        q = ['SET client_min_messages = warning;', f'TRUNCATE {cl.TABLES} RESTART IDENTITY CASCADE;',
             'DELETE FROM ssr_config;',
             'INSERT INTO ssr_config (id, output_password, eph_password, ppp_mountpoint, ppp_interval_s,'
             ' ppp_log_interval_s, ppp_offset_warn_m, ppp_ar, atmo_enabled, ppp_iono_constraint, rtk_max_km,'
             f" rtk_neighbours) VALUES (1, 'x', 'y', '{cl.SSR_MP}', 1, 5, 0.05, true, false, false, 60, 1);"]
        for mp, b in zip((A, B), self.bases):
            x, y, z = b['vrai']
            q.append('INSERT INTO bases (mountpoint, origin, identifier, state, ppp_enabled, rtk_enabled,'
                     ' last_seen_at, ref_x, ref_y, ref_z, ref_frame, ref_point) VALUES ('
                     f"'{mp}', 'local', 'id{mp}', 'active', {str(ppp and mp == A).lower()},"
                     f" {str(rtk and mp == A).lower()}, now() + interval '1 day', {x!r}, {y!r}, {z!r},"
                     " 'ITRF2020', 'arp');")
        self.sql('\n'.join(q))
        self.demarrer(silence, muet, service, **plus)

    def demarrer(self, silence=1800, muet=600, service=None, **plus):
        """Service neuf sur les tables telles qu'elles sont. `plus` : réglages (None : absent)."""
        env = {'DATABASE_URL': self.url, 'CASTER_HOST': '127.0.0.1', 'CASTER_PORT': str(self.cote.caster.port),
               'ALERT_SILENT_AFTER_S': str(muet), 'SURVEY_DOWNLOAD': '0', 'PPP_ANTEX': self.antex,
               'PPP_SYSTEMS': 'G,E', 'PPP_SILENT_AFTER_S': str(silence), 'PPP_SSR_SAT_PCV': None, **plus}
        if service:
            env['NTRIP_SERVICE_PASSWORD'] = service
        r = self.c.ask('live_debut ' + cg.hx(json.dumps({'env': env, 'exe': '/bin/false'})))
        if r != 'ok':
            sys.exit(f'live_debut : {r}')

    def fin(self):
        r = self.c.ask('live_fin -')
        if r != 'ok':
            sys.exit(f'live_fin : {r}')

    def calme(self, ports=()):
        if not cl.calme([self.cote], [list(ports)]):
            self.ok(False, 'service au calme')

    def tour(self, k=None):
        """Un tour des deux boucles, à l'heure de l'époque k (0,4 s de latence)."""
        ops = [] if k is None else [{'op': 'heure', 'ms': (T0 + k) * 1000 + 400}]
        for etape in ('ppp', 'rtk'):
            self.cote.caster.etape = etape
            self.cote.phase(ops + [{'op': etape}])
            ops = []
            self.calme()

    def donnees(self, a, b, ssr=True, tour=True, rtk_a=None):
        """Époques a à b : tour des boucles à l'heure de la dernière, puis corrections et flux.
        rtk_a : époques livrées pour la base A (par défaut les mêmes)."""
        cast = self.cote.caster
        cast.marquer()
        for k in range(a, b):
            if ssr:
                cast.ajouter(cl.SSR_MP, [self.bases[0]['ssr'][k]])
            cast.ajouter(B, [(self.bases[1]['eph'] if k == a else b'') + self.bases[1]['msm'][k]])
        for i, k in enumerate(rtk_a if rtk_a is not None else range(a, b)):
            cast.ajouter(A, [(self.bases[0]['eph'] if i == 0 else b'') + self.bases[0]['msm'][k]])
        if tour:
            self.tour(b - 1)
        for tags in (('ssr',), ('rtk',), ('ppp',)):
            self.calme(cast.livrer(tags))

    def suite(self, a, b):
        """Époques a à b par tranches de 10 s : l'état n'est écrit que toutes les 5 s de l'heure du
        service, figée pendant une tranche."""
        for k in range(a, b, 10):
            self.donnees(k, min(b, k + 10))

    def demandes(self, mp):
        """Demandes de flux de ce point de montage reçues par le faux caster depuis le dernier appel."""
        return sum(1 for r in self.cote.caster.bilan() if r[1] == '/' + mp)

    def ppp(self):
        r = self.un("SELECT status, COALESCE(de::text, ''), COALESCE(dn::text, ''), COALESCE(du::text, ''),"
                    " COALESCE(mean_n::text, ''), COALESCE(x::text, ''), COALESCE(feed->>'antenna_model', '~'),"
                    f" COALESCE(feed->>'point', '~'), COALESCE(epochs, 0) FROM base_ppp_state WHERE mountpoint = '{A}'")
        if not r:
            return {'statut': None, 'ecart': None, 'n': '', 'x': '', 'antenne': '~', 'point': '~', 'epoques': 0}
        return {'statut': r[0], 'ecart': [float(v) for v in r[1:4]] if r[1] else None, 'n': r[4], 'x': r[5],
                'antenne': r[6], 'point': r[7], 'epoques': int(r[8])}

    def notes(self):
        """Réglages notés avec la moyenne PPP : aucuns, ceux de la base, ou d'autres."""
        return self.un("SELECT COALESCE((SELECT CASE WHEN g.settings = ppp_mean_settings(g.mountpoint) THEN 'memes' ELSE 'autres'"
                       f" END FROM base_ppp_mean_settings g WHERE g.mountpoint = '{A}'), 'aucuns')")[0]

    def moyenne(self, table):
        """Moyenne posée à la main (les fixations solides demandent plus d'époques que l'essai)."""
        self.sql(f"UPDATE {table} SET mean_x = 1, mean_y = 2, mean_z = 3, mean_n = 500 WHERE mountpoint = '{A}'")

    def alerte(self, cle, mp):
        self.sql("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES"
                 f" ('{cle}:{mp}', 'warning', 'ppp', '{mp}', 'essai')")

    def ouverte(self, cle):
        return self.un(f"SELECT count(*) FROM alerts WHERE key = '{cle}' AND resolved_at IS NULL")[0] == '1'

    def rtk(self):
        r = self.un("SELECT status, COALESCE(x::text, ''), COALESCE(du::text, ''), COALESCE(mean_x::text, ''),"
                    f" COALESCE(mean_n, 0) FROM base_rtk_state WHERE mountpoint = '{A}'")
        return r and {'statut': r[0], 'x': r[1], 'du': r[2], 'mx': r[3], 'n': int(r[4])}

    def silence(self):
        r = self.un("SELECT message, (resolved_at IS NULL)::text, level FROM alerts"
                    f" WHERE key = 'ppp:silent:{A}' ORDER BY id DESC LIMIT 1")
        return r and {'message': r[0], 'ouverte': r[1] == 'true', 'niveau': r[2]}

    def liaison(self):
        r = self.un("SELECT status, COALESCE(detail, ''), COALESCE(n_epochs, 0), COALESCE(du::text, ''),"
                    f" COALESCE(antennas, '') FROM base_rtk_links WHERE mountpoint = '{A}'")
        return r and {'statut': r[0], 'detail': r[1], 'n': int(r[2]), 'du': float(r[3]) if r[3] else None,
                      'note': r[4]}


def norme(v):
    return sum(x * x for x in v) ** 0.5 if v else float('nan')


def reglages(e):
    print('--- PPP : repère, antenne, point, hauteur')
    e.debut(ppp=True, rtk=False)
    e.sql(f"UPDATE bases SET ref_frame = 'ETRF2000' WHERE mountpoint = '{A}'")
    e.suite(0, 30)
    s = e.ppp()
    e.ok(s['ecart'] and norme(s['ecart']) > 0.5, 'repère faux : écart visible', s['ecart'])
    e.ok(e.notes() == 'memes', 'réglages du calcul notés avec la moyenne', e.notes())
    e.demandes(A)
    # position de référence seule (déplacée puis remise) : le filtre continue
    e.sql(f"UPDATE bases SET ref_x = ref_x + 0.01 WHERE mountpoint = '{A}'")
    e.tour()
    e.alerte('ppp:offset', A)
    e.sql(f"UPDATE bases SET ref_x = ref_x - 0.01, arp_height_m = 1.2 WHERE mountpoint = '{A}'")
    e.tour()
    e.ok(e.demandes(A) == 0, 'position seule, hauteur sans effet (référence à l\'ARP) : suivi non relancé')
    e.ok(e.ouverte(f'ppp:offset:{A}'), 'position seule : alerte d\'écart gardée')
    e.sql(f"UPDATE bases SET ref_frame = 'ITRF2020', arp_height_m = NULL WHERE mountpoint = '{A}'")
    e.ok(e.notes() == 'autres', 'repère corrigé, service pas encore passé : la moyenne reste marquée de l\'ancien', e.notes())
    e.tour()
    e.ok(e.notes() == 'aucuns', 'repère corrigé : réglages de l\'ancienne moyenne effacés avec elle', e.notes())
    s = e.ppp()
    e.ok(e.demandes(A) == 1, 'repère corrigé : suivi relancé')
    e.ok(not s['x'] and not s['n'] and not s['ecart'], 'repère corrigé : position et moyenne de l\'ancien effacées', s)
    e.ok(not e.ouverte(f'ppp:offset:{A}'), 'repère corrigé : alerte d\'écart de l\'ancien réglage résolue')
    e.suite(30, 60)
    s = e.ppp()
    e.ok(s['ecart'] and norme(s['ecart']) < 0.4, 'repère corrigé : écart revenu près de zéro', s['ecart'])
    # antenne
    e.demandes(A)
    e.sql(f"UPDATE bases SET antenna_real = 'ESSAIUNE        NONE' WHERE mountpoint = '{A}'")
    e.suite(60, 75)
    s = e.ppp()
    e.ok(e.demandes(A) == 1 and s['antenne'].startswith('ESSAIUNE'), 'antenne déclarée : modèle appliqué', s['antenne'])
    e.sql(f"UPDATE bases SET antenna_real = '  ESSAIUNE        NONE ' WHERE mountpoint = '{A}'")
    e.tour()
    e.sql(f"UPDATE bases SET antenna_real = NULL, receiver = '{{\"antenna\": \"ESSAIUNE        NONE\"}}'"
          f" WHERE mountpoint = '{A}'")
    e.tour()
    e.ok(e.demandes(A) == 0, 'même modèle d\'antenne, autre écriture ou autre source : suivi non relancé')
    e.suite(75, 85)
    e.ok(e.notes() == 'memes', 'même modèle, autre écriture : moyenne toujours adoptable', e.notes())
    # point, puis hauteur
    avant = s['ecart'][2]
    e.sql(f"UPDATE bases SET ref_point = 'marker', arp_height_m = 5 WHERE mountpoint = '{A}'")
    e.suite(85, 95)
    s = e.ppp()
    e.ok(s['ecart'] and abs(s['ecart'][2] - avant + 5) < 1.5, 'point au repère au sol, 5 m : appliqué',
         (avant, s['ecart'], s['point']))
    avant = s['ecart'][2] if s['ecart'] else 0
    e.sql(f"UPDATE bases SET arp_height_m = 15 WHERE mountpoint = '{A}'")
    e.suite(95, 110)
    s = e.ppp()
    e.ok(s['ecart'] and abs(s['ecart'][2] - avant + 10) < 1.5, 'hauteur 5 m puis 15 m : appliquée',
         (avant, s['ecart']))
    e.fin()
    # réglage changé service arrêté
    e.moyenne('base_ppp_state')
    e.sql(f"UPDATE bases SET ref_frame = 'ETRF2000' WHERE mountpoint = '{A}'")
    e.demarrer()
    e.tour()
    e.ok(e.ppp()['n'] in ('', '0'), 'réglage changé service arrêté : moyenne gardée en base oubliée', e.ppp()['n'])
    e.fin()


def reglages_rtk(e):
    print('--- RTK de contrôle : hauteur, repère')
    e.debut(ppp=False, rtk=True)
    e.sql("UPDATE bases SET antenna_real = 'ESSAIUNE        NONE', ref_point = 'marker', arp_height_m = 5"
          f" WHERE mountpoint = '{A}';"
          f" UPDATE bases SET antenna_real = 'ESSAIDEUX       NONE' WHERE mountpoint = '{B}'")
    e.suite(0, 25)
    l1 = e.liaison()
    e.ok(l1 and l1['du'] is not None, 'liaison suivie', l1)
    e.demandes(A)
    e.sql(f"UPDATE bases SET arp_height_m = 15 WHERE mountpoint = '{A}'")
    e.suite(25, 50)
    l2 = e.liaison()
    e.ok(l2['du'] is not None and l1['du'] is not None and abs(l2['du'] - l1['du'] + 10) < 1.0,
         'hauteur de la base : appliquée', (l1['du'], l2['du']))
    e.sql(f"UPDATE bases SET ref_frame = 'ETRF2000' WHERE mountpoint = '{B}'")
    e.suite(50, 60)
    e.ok('repères : ' in e.liaison()['note'], 'repère de la référence : appliqué', e.liaison()['note'])
    # flux muets après le changement : rien ne vient remplacer l'état de l'ancien réglage
    e.moyenne('base_rtk_state')
    e.ok(e.rtk()['x'] and e.rtk()['n'] == 500 and e.liaison()['du'] is not None, 'état d\'avant', e.rtk())
    e.sql(f"UPDATE bases SET arp_height_m = 5 WHERE mountpoint = '{A}'")
    e.tour()
    r, li = e.rtk(), e.liaison()
    e.ok(r and not r['x'] and not r['du'] and not r['mx'] and not r['n'],
         'liaison relancée sans données : position, écart et moyenne de l\'ancien réglage effacés', r)
    e.ok(li and li['du'] is None and li['n'] == 0, 'liaison relancée sans données : écart de la liaison effacé', li)
    e.fin()
    # réglage changé service arrêté
    e.moyenne('base_rtk_state')
    e.sql(f"UPDATE bases SET arp_height_m = 15 WHERE mountpoint = '{A}'")
    e.demarrer()
    e.tour()
    e.ok(not e.rtk()['mx'] and not e.rtk()['n'], 'réglage changé service arrêté : moyenne RTK oubliée', e.rtk())
    e.fin()


def silence(e):
    print('--- PPP sans solution neuve')
    e.debut(ppp=True, rtk=False, silence=10)
    e.donnees(0, 15)
    e.tour()
    e.ok(e.ppp()['x'] and not e.silence(), 'première solution, délai non atteint : pas d\'alerte', e.silence())
    # corrections arrêtées : les observations continuent, 90 s plus tard
    e.donnees(105, 110, ssr=False)
    e.ok(e.ppp()['statut'] == 'waiting', 'corrections arrêtées : en attente', e.ppp()['statut'])
    time.sleep(10.5)
    e.tour()
    s = e.silence()
    e.ok(s and s['ouverte'] and s['niveau'] == 'warning' and 'depuis plus de 10 s : ' in s['message'],
         'corrections arrêtées au-delà du délai : alerte', s)
    e.donnees(110, 125)
    e.ok(e.silence() and not e.silence()['ouverte'], 'solution neuve : alerte résolue', e.silence())
    # flux muet
    time.sleep(10.5)
    e.tour()
    e.ok(e.silence() and e.silence()['ouverte'], 'flux muet au-delà du délai : alerte', e.silence())
    # la première solution compte encore après une relance
    e.sql(f"UPDATE alerts SET resolved_at = now(); UPDATE bases SET ref_frame = 'ETRF2000' WHERE mountpoint = '{A}'")
    e.tour()
    e.tour()
    e.ok(e.silence() and e.silence()['ouverte'], 'suivi relancé, toujours sans solution : alerte gardée', e.silence())
    e.sql(f"UPDATE bases SET ppp_enabled = false WHERE mountpoint = '{A}'")
    e.tour()
    e.ok(e.silence() and not e.silence()['ouverte'], 'base retirée du suivi : alerte résolue', e.silence())
    e.fin()
    # service redémarré pendant une panne : le délai repart, puis l'alerte se pose
    e.sql(f"UPDATE bases SET ppp_enabled = true, ref_frame = 'ITRF2020' WHERE mountpoint = '{A}'")
    e.demarrer(silence=10)
    e.donnees(0, 15)
    e.fin()
    e.sql('DELETE FROM alerts')
    e.demarrer(silence=10)
    e.tour()
    e.tour()
    e.ok(e.ppp()['x'] and not e.silence(), 'service redémarré : pas d\'alerte avant le délai', e.silence())
    time.sleep(10.5)
    e.tour()
    e.ok(e.silence() and e.silence()['ouverte'], 'service redémarré pendant la panne : alerte', e.silence())
    e.fin()
    # alerte posée avant un redémarrage, ou par le fil d'une base partie : fermée quand la base n'est plus suivie
    e.alerte('ppp:silent', B)
    e.demarrer(silence=10)
    e.tour()
    e.ok(e.silence() and e.silence()['ouverte'], 'redémarrage, base toujours suivie : alerte gardée', e.silence())
    e.ok(not e.ouverte(f'ppp:silent:{B}'), 'alerte d\'une base hors du suivi : résolue')
    e.sql(f"UPDATE bases SET ppp_enabled = false WHERE mountpoint = '{A}'")
    e.tour()
    e.ok(e.silence() and not e.silence()['ouverte'], 'redémarrage puis base retirée : alerte résolue', e.silence())
    e.fin()


def avance(e):
    print('--- RTK de contrôle : époque en avance')
    e.debut(ppp=False, rtk=True)
    e.suite(0, 20)
    n0 = e.liaison()['n']
    e.ok(n0 >= 8, 'liaison suivie', n0)
    # une époque de A datée 60 s plus tard, puis le flux normal
    e.donnees(20, 30, rtk_a=[90] + list(range(20, 30)))
    e.suite(30, 50)
    n1 = e.liaison()['n']
    e.ok(n1 >= n0 + 10, 'une époque 60 s dans le futur : la liaison continue', (n0, n1))
    e.fin()
    # serveur en retard de 60 s sur la base suivie : tout est refusé, et l'état le dit
    e.debut(ppp=False, rtk=True, muet=10)
    e.donnees(0, 5, rtk_a=range(60, 65))
    fin = time.monotonic() + 40
    while time.monotonic() < fin and e.liaison()['statut'] != 'down':
        time.sleep(0.5)
    e.ok(e.liaison()['statut'] == 'down' and 'en avance' in e.liaison()['detail'],
         'flux entièrement en avance : état et raison', e.liaison()['detail'])
    e.fin()


def enu(pos, ref):
    """Est, nord, haut de `pos` depuis `ref` (GRS80), calculés ici."""
    a, f = 6378137.0, 1 / 298.257222101
    e2, r = f * (2 - f), math.hypot(ref[0], ref[1])
    lat, lon = math.atan2(ref[2], r * (1 - e2)), math.atan2(ref[1], ref[0])
    for _ in range(20):
        n = a / math.sqrt(1 - e2 * math.sin(lat) ** 2)
        lat = math.atan2(ref[2] + e2 * n * math.sin(lat), r)
    d = [p - q for p, q in zip(pos, ref)]
    h = math.cos(lon) * d[0] + math.sin(lon) * d[1]
    return [-math.sin(lon) * d[0] + math.cos(lon) * d[1], -math.sin(lat) * h + math.cos(lat) * d[2],
            math.cos(lat) * h + math.sin(lat) * d[2]]


def dates(e):
    print('--- PPP : date et vitesse de la position de référence')
    e.debut(ppp=True, rtk=False)
    v = (0.3, -0.2, 0.25)

    def note(quand):
        """Écarts notés (état, dernière ligne lue par la surveillance), position, référence, année."""
        r = e.un("SELECT s.x, s.y, s.z, s.de, s.dn, s.du, b.ref_x, b.ref_y, b.ref_z, extract(epoch FROM s.at)::float8,"
                 " l.de, l.dn, l.du, l.x FROM base_ppp_state s JOIN bases b USING (mountpoint), LATERAL (SELECT * FROM base_ppp"
                 f" WHERE mountpoint = '{A}' ORDER BY at DESC, x = s.x DESC LIMIT 1) l WHERE s.mountpoint = '{A}'")
        r = [float(x) for x in r]
        e.ok(r[13] == r[0] and r[10:13] == r[3:6], f'{quand} : même écart dans l\'état et pour la surveillance', r[10:13])
        return r[0:3], r[3:6], r[6:9], 2000 + (r[9] / 86400 - 10957.5) / 365.25

    ecart = lambda a, b: max(abs(x - y) for x, y in zip(a, b))  # noqa: E731
    e.suite(0, 30)
    pos, vu, ref, an = note('date inconnue')
    e.ok(ecart(vu, enu(pos, ref)) < 1e-6, 'date inconnue : écart à la position telle quelle', vu)
    e.demandes(A)
    e.sql(f"UPDATE bases SET ref_epoch = {an - 10} WHERE mountpoint = '{A}'")
    e.suite(30, 40)
    pos, vu, ref, _ = note('date sans vitesse')
    e.ok(ecart(vu, enu(pos, ref)) < 1e-6, 'date sans vitesse : écart à la position telle quelle', vu)
    e.sql(f"UPDATE bases SET ref_vx = {v[0]}, ref_vy = {v[1]}, ref_vz = {v[2]} WHERE mountpoint = '{A}'")
    e.suite(40, 50)
    pos, vu, ref, an2 = note('date et vitesse')
    porte = [r + 10 * x for r, x in zip(ref, v)]
    e.ok(ecart(vu, enu(pos, porte)) < 1e-4 and ecart(vu, enu(pos, ref)) > 1, 'date et vitesse : position portée de dix ans', vu)
    # une base qui a suivi le sol depuis dix ans : elle paraît déplacée, sauf avec sa date et sa vitesse
    vieille = [r - 10 * x for r, x in zip(ref, v)]
    e.sql(f"UPDATE bases SET ref_x = {vieille[0]!r}, ref_y = {vieille[1]!r}, ref_z = {vieille[2]!r} WHERE mountpoint = '{A}'")
    e.ok(e.un(f"SELECT ref_epoch IS NULL AND ref_vx IS NULL FROM bases WHERE mountpoint = '{A}'")[0] == 't',
         'position changée : date et vitesse effacées')
    e.suite(50, 60)
    pos, vu, _, _ = note('base ancienne, date inconnue')
    e.ok(norme(vu) > 3.5, 'base ancienne, date inconnue : paraît déplacée', vu)
    e.sql(f"UPDATE bases SET ref_epoch = {an2 - 10}, ref_vx = {v[0]}, ref_vy = {v[1]}, ref_vz = {v[2]} WHERE mountpoint = '{A}'")
    e.suite(60, 70)
    pos, vu, _, _ = note('base ancienne, datée')
    e.ok(ecart(vu, enu(pos, ref)) < 1e-4 and norme(vu) < 1, 'base ancienne, date et vitesse connues : ne paraît plus déplacée', vu)
    e.ok(e.demandes(A) == 0, 'date, vitesse et position : suivi jamais relancé')
    e.fin()


def flux_original(e):
    """Les deux moteurs demandent à lire les observations locales avec le compte de service."""
    service = os.urandom(24).hex()
    valeur = 'Basic ' + base64.b64encode(('hub-services:' + service).encode()).decode()
    for moteur in ('ppp', 'rtk'):
        e.debut(ppp=moteur == 'ppp', rtk=moteur == 'rtk', service=service)
        e.tour(0)
        recus = e.cote.caster.bilan()
        for mp in ([A] if moteur == 'ppp' else [A, B]):
            entetes = [dict(h) for _, chemin, h in recus if chemin == '/' + mp]
            e.ok(bool(entetes) and all(h.get('authorization') == valeur for h in entetes),
                 f'{moteur} lit la base locale {mp} avec le compte de service')
        e.fin()


def antennes_satellite(e):
    print('--- PPP : variation des antennes de satellite')
    vu = {}
    for nom, table, reglage in (('absent', 1, None), ('zéro', 1, '0'), ('un', 1, '1'), ('sans variation', 0, '1'),
                                ('opposée', -1, '1')):
        atx = Path(e.antex).with_name('satellites.atx')
        atx.write_text(eas.table(table))
        e.debut(ppp=True, rtk=False, PPP_ANTEX=str(atx), PPP_SSR_SAT_PCV=reglage)
        e.suite(0, 60)
        s = e.ppp()
        vu[nom] = s['ecart']
        e.ok(s['ecart'] and s['epoques'] >= 50, f'réglage {nom} : base suivie', (s['ecart'], s['epoques']))
        e.fin()
    e.ok(vu['absent'] == vu['sans variation'], 'réglage absent : la table ne change rien', vu['absent'])
    e.ok(vu['zéro'] == vu['absent'], 'réglage à 0 : la table ne change rien', vu['zéro'])
    d, o = ([1000 * (a - b) for a, b in zip(vu[k], vu['absent'])] for k in ('un', 'opposée'))
    e.ok(all(abs(x - y) < 3 for x, y in zip(d, (0.8, 0.6, 16.7))), 'réglage à 1 : déplacement attendu en est, nord, haut (mm)', d)
    e.ok(norme([a + b for a, b in zip(d, o)]) < 5, 'variation de signe contraire : déplacement contraire (mm)', o)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-service-san (commandes live_*)')
    ap.add_argument('--hubctl', required=True)
    ap.add_argument('--sim', required=True)
    ap.add_argument('--seul', action='append', help='ne jouer que cette partie (répétable)')
    args = ap.parse_args()
    for k in ('http_proxy', 'https_proxy', 'HTTP_PROXY', 'HTTPS_PROXY', 'all_proxy', 'ALL_PROXY'):
        os.environ.pop(k, None)
    os.environ.update(cl.ENV_FIXE, DATABASE_URL=os.environ['MH_PUB_DB_URL'])
    url = css.preparer_bases(None, ['', 'relance'], True, args.hubctl)[1]
    parties = {'reglages': reglages, 'reglages_rtk': reglages_rtk, 'silence': silence, 'avance': avance, 'dates': dates,
               'flux_original': flux_original, 'antennes_satellite': antennes_satellite}
    with tempfile.TemporaryDirectory() as dd:
        racine = Path(dd)
        (racine / 'gnss-sim').symlink_to(Path(args.sim).resolve())
        antex = racine / 'essai.atx'
        antex.write_text(cg.ANTEX_TETE + antenne('ESSAIUNE        NONE', 60.0) + antenne('ESSAIDEUX       NONE', 90.0))
        bases = cl.simuler(racine / 'gnss-sim', racine, random.Random(20261224), 2, 130)
        c = cg.Prog([str(Path(args.c).resolve()), 'oracle'])
        e = Essai(c, url, bases, str(antex))
        for nom, f in parties.items():
            if not args.seul or nom in args.seul:
                f(e)
        e.cote.caster.fermer()
        e.ok(c.close() == 0, 'programme arrêté proprement (ASan, fuites comprises)')
    print(f'essai_ppp_relance : {e.verifs} vérifications, {e.echecs} échecs')
    sys.exit(1 if e.echecs else 0)


if __name__ == '__main__':
    main()
