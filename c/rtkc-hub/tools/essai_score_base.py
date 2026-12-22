#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Score de qualité d'une base muette (src/score_base.c, docs/hub-c/score-base-muette.md), de bout en
bout : le hub C (assainisseurs) sur une base vide jetable, sur 127.0.0.1, avec un faux caster local
(API d'administration : quelles bases diffusent) ; rien ne sort de la machine.

Une base qui diffuse (MUET1, score 83) se tait (3 h 12 min sans donnée), puis revient (score 88,
écrit comme mh-qc l'écrit). À chaque étape : GET /api/v1/monitoring, /api/v1/bases,
/api/v1/bases/{mp}, /api/v1/rovers/map, /api/v1/agent/brief et /api/v1/overview. Une base muette a
score null, score_etat « muette », la durée du silence, la date de la dernière donnée et son dernier
score à part ; elle ne compte pas dans la moyenne du réseau (qc_score_avg) ; les bases juste sous le
seuil de 5 minutes gardent leur nombre ; les autres champs ne changent pas. Puis les pages Vigie dans
Chromium, en français et en anglais (scripts/test-hub-vigie-score-muette.cjs).

Lancé par « make essai-score-base » sous tools/base_jetable.sh.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_bases_vigie import FauxCaster  # noqa: E402  (API d'administration du caster, réduite)
from essai_journaux_d4 import requete, login  # noqa: E402

RACINE = Path(__file__).resolve().parent.parent.parent.parent
ADMIN = 'MotDePasseAdminFactice-0001'
ECHECS = []
# Champs de /api/v1/monitoring rendus par le hub Rust : tous gardés.
CHAMPS_MONITORING = {'mountpoint', 'origin', 'state', 'identifier', 'qc_enabled', 'health_score', 'followed', 'at', 'n_sats',
                     'n_geo', 'by_sys', 'cnr_avg', 'slips', 'cadence_s', 'jitter_s', 'pattern', 'pattern_share', 'eph_in_stream'}

CIEL = ('[{"sat": "G01", "sys": "G", "az": 40, "el": 60, "cnr": {"1C": 45}, "n": 60, "slips": 0}]',
        '{"pattern": "1005 1077", "pattern_share": 1.0, "bursts": 60, "cadence_s": 1.0, "jitter_s": 0.01}')

# Bases de l'essai : score, silence (s), âge du score (s). MUET1 diffuse au départ.
BASES = {
    'MUET1': (83, 2, 5),          # se tait puis revient
    'MUET2': (100, 7 * 3600 + 120, 7 * 3600 + 130),  # muette depuis 7 h
    'JUSTE': (100, 240, 240),     # 4 minutes : sous le seuil de 5 minutes
    'APRES': (12, 360, 20),       # 6 minutes sans donnée, contrôle qualité encore relié (fenêtres vides)
    'VIVE': (91, 1, 5),
    'ANCIEN': (70, 2, 7200),      # diffuse, score plus recalculé depuis 2 h
    'SANS': (None, 2, None),      # diffuse, aucun score
}


def verifier(cond, quoi):
    print(('ok    ' + quoi) if cond else ('ÉCHEC ' + quoi))
    if not cond:
        ECHECS.append(quoi)


def node(script, *args):
    if not shutil.which('node'):
        verifier(False, f'{script} : node absent')
        return 1
    r = subprocess.run(['node', str(RACINE / 'scripts' / script), *args], cwd=RACINE, timeout=1800,
                       env={**os.environ, 'TZ': 'UTC'})
    return r.returncode


def caster(fc, vivantes):
    fc.docs['livesources'] = {'LOCAL': {'hostname': 'essai', 'livesources': {
        mp: {'mountpoint': mp, 'state': 'RUNNING'} for mp in vivantes}}}


def par_mp(liste, cle='mountpoint'):
    return {x[cle]: x for x in liste if isinstance(x, dict)}


def lire_tout(h, admin):
    st, mon = requete(h.port, 'GET', '/api/v1/monitoring', jeton=admin)
    verifier(st == 200 and isinstance(mon, list), f'GET /api/v1/monitoring ({st})')
    st, lst = requete(h.port, 'GET', '/api/v1/bases?limit=2000', jeton=admin)
    verifier(st == 200 and isinstance(lst, dict), f'GET /api/v1/bases ({st})')
    st, carte = requete(h.port, 'GET', '/api/v1/rovers/map', jeton=admin)
    verifier(st == 200 and isinstance(carte, dict), f'GET /api/v1/rovers/map ({st})')
    st, brief = requete(h.port, 'GET', '/api/v1/agent/brief', jeton=admin)
    verifier(st == 200 and isinstance(brief, dict), f'GET /api/v1/agent/brief ({st})')
    st, ov = requete(h.port, 'GET', '/api/v1/overview', jeton=admin)
    verifier(st == 200 and isinstance(ov, dict), f'GET /api/v1/overview ({st})')
    props = [f.get('properties') or {} for f in (carte or {}).get('features', [])]
    return {
        'monitoring': par_mp(mon or []),
        'bases': par_mp((lst or {}).get('items', [])),
        'carte': par_mp([p for p in props if p.get('kind') == 'base']),
        'brief': par_mp((brief or {}).get('bases', [])),
        'overview': ov or {},
    }


def un(h, admin, mp):
    st, b = requete(h.port, 'GET', f'/api/v1/bases/{mp}', jeton=admin)
    verifier(st == 200 and isinstance(b, dict), f'GET /api/v1/bases/{mp} ({st})')
    return b or {}


def attendu_muette(x, cle, score, silence_min, silence_max, quoi, vu=True):
    verifier(x.get(cle, 'absent') is None, f'{quoi} : {cle} null ({x.get(cle, "absent")})')
    verifier(x.get('score_etat') == 'muette', f'{quoi} : score_etat « muette » ({x.get("score_etat")})')
    verifier(x.get('dernier_score') == score and isinstance(x.get('dernier_score_at'), str),
             f'{quoi} : dernier score connu {score}, daté ({x.get("dernier_score")}, {x.get("dernier_score_at")})')
    s = x.get('silence_s')
    if vu:
        verifier(isinstance(s, int) and silence_min <= s <= silence_max, f'{quoi} : silence_s entre {silence_min} et {silence_max} ({s})')
        verifier(isinstance(x.get('derniere_donnee'), str), f'{quoi} : date de la dernière donnée ({x.get("derniere_donnee")})')


def attendu_actuel(x, cle, score, quoi):
    verifier(x.get(cle) == score and x.get('score_etat') == 'actuel', f'{quoi} : score {score} actuel ({x.get(cle)}, {x.get("score_etat")})')
    verifier(not ({'dernier_score', 'silence_s', 'derniere_donnee'} & set(x)), f'{quoi} : rien d\'autre d\'ajouté')


def partout(r, mp):
    """La même base dans les quatre réponses, avec la clé de son score."""
    return [(r['monitoring'].get(mp, {}), 'health_score', f'monitoring {mp}'),
            (r['bases'].get(mp, {}), 'health_score', f'liste {mp}'),
            (r['carte'].get(mp, {}), 'score', f'carte {mp}'),
            (r['brief'].get(mp, {}), 'health_score', f'brief {mp}')]


class Vie:
    """Ce que mh-poller et mh-qc écrivent pour une base qui diffuse : toutes les 2 s, chaque base
    garde son silence et l'âge de son score (tableau BASES) ; une base « tue » n'est plus touchée."""

    def __init__(self, q):
        self.q, self.tues, self.fin = q, set(), threading.Event()
        self.verrou = threading.Lock()
        self.fil = threading.Thread(target=self.tourner, daemon=True)

    def un_tour(self):
        with self.verrou:
            vivantes = [mp for mp in BASES if mp not in self.tues]
            if not vivantes:
                return
            sql = []
            for mp in vivantes:
                _, sil, age = BASES[mp]
                qc = 'NULL' if age is None else f"now() - interval '{age} seconds'"
                sql.append(f"UPDATE bases SET last_seen_at = now() - interval '{sil} seconds', last_qc_at = {qc} WHERE mountpoint = '{mp}';"
                           f"UPDATE stream_sky SET at = now() - interval '{sil if sil >= 300 else min(sil, 30)} seconds' WHERE mountpoint = '{mp}';")
            self.q(''.join(sql))

    def tourner(self):
        while not self.fin.wait(2):
            self.un_tour()

    def demarrer(self):
        self.un_tour()
        self.fil.start()

    def taire(self, mp):
        with self.verrou:
            self.tues.add(mp)

    def reprendre(self, mp):
        with self.verrou:
            self.tues.discard(mp)
        BASES[mp] = (88, 2, 5)
        self.un_tour()

    def arreter(self):
        self.fin.set()
        if self.fil.is_alive():
            self.fil.join(timeout=10)


def jjmm(q, mp, col):
    return q(f"SELECT to_char({col} AT TIME ZONE 'UTC', 'DD/MM HH24:MI') FROM bases WHERE mountpoint = '{mp}'")


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_score')
    q = lambda sql: socle.psql(base_url, 'essai_score', sql)  # noqa: E731
    fc = FauxCaster()
    caster(fc, ['MUET1', 'JUSTE', 'VIVE', 'ANCIEN', 'SANS'])
    h = socle.Hub(binaire, base_url, 'essai_score', racine / 'a', {'ADMIN_PASSWORD': ADMIN, 'CASTER_ADM_PORT': str(fc.port)})
    vie = Vie(q)
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, None)
        verifier(st == 200 and js and 'token' in js, 'connexion de « admin »')
        admin = (js or {}).get('token', '')
        q("INSERT INTO bases (mountpoint, origin, state, identifier, country, lat, lon, qc_enabled, health_score) VALUES "
          + ', '.join(f"('{mp}', 'local', 'active', 'Essai {mp}', 'FRA', {47.0 + i * 0.1:.1f}, {-1.5 + i * 0.1:.1f}, true, "
                      f"{'NULL' if sc is None else sc})" for i, (mp, (sc, _, _)) in enumerate(BASES.items())))
        q("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES ('qc:score:MUET1', 'warning', 'qc', 'MUET1', 'Essai : base à regarder')")
        q("INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite) VALUES "
          + ', '.join(f"('{mp}', now(), 60, '{CIEL[0]}', '{CIEL[1]}')" for mp in BASES))
        vie.demarrer()

        print('== 1. MUET1 diffuse')
        r = lire_tout(h, admin)
        for x, cle, quoi in partout(r, 'MUET1'):
            attendu_actuel(x, cle, 83, quoi)
        verifier(r['overview'].get('qc_score_avg') == 91,
                 f'moyenne du réseau : MUET1, JUSTE et VIVE (83, 100, 91), sans APRES ni MUET2 → 91 ({r["overview"].get("qc_score_avg")})')

        print('== 2. MUET1 se tait (3 h 12 min)')
        vie.taire('MUET1')
        q("UPDATE bases SET last_seen_at = now() - interval '3 hours 12 minutes', last_qc_at = now() - interval '3 hours 12 minutes' WHERE mountpoint = 'MUET1'")
        q("UPDATE stream_sky SET at = now() - interval '3 hours 12 minutes' WHERE mountpoint = 'MUET1'")
        caster(fc, ['JUSTE', 'VIVE', 'ANCIEN', 'SANS'])
        r = lire_tout(h, admin)
        for x, cle, quoi in partout(r, 'MUET1'):
            attendu_muette(x, cle, 83, 11520, 11580, quoi)
        for x, cle, quoi in partout(r, 'MUET2'):
            attendu_muette(x, cle, 100, 7 * 3600 + 120, 7 * 3600 + 180, quoi)
        for x, cle, quoi in partout(r, 'APRES'):
            attendu_muette(x, cle, 12, 360, 420, quoi + ' (6 minutes, juste après le seuil)')
        for x, cle, quoi in partout(r, 'JUSTE'):
            attendu_actuel(x, cle, 100, quoi + ' (4 minutes, juste avant le seuil)')
        for x, cle, quoi in partout(r, 'VIVE'):
            attendu_actuel(x, cle, 91, quoi)
        for x, cle, quoi in partout(r, 'ANCIEN'):
            verifier(x.get(cle, 'absent') is None and x.get('score_etat') == 'ancien' and x.get('dernier_score') == 70
                     and 'silence_s' not in x, f'{quoi} : score ancien, null, dernier score 70, pas de silence ({x})')
        for x, cle, quoi in partout(r, 'SANS'):
            verifier(x.get(cle, 'absent') is None and x.get('score_etat') == 'sans_score' and 'dernier_score' not in x,
                     f'{quoi} : sans score ({x.get("score_etat")})')
        m = r['monitoring']['MUET1']
        verifier(CHAMPS_MONITORING <= set(m), f'monitoring : tous les champs du hub Rust gardés ({sorted(CHAMPS_MONITORING - set(m))})')
        verifier(r['bases']['MUET1'].get('last_seen_at') == m.get('derniere_donnee'),
                 'derniere_donnee = last_seen_at de la liste des bases')
        verifier(r['overview'].get('qc_score_avg') == 96,
                 f'moyenne du réseau : JUSTE et VIVE seulement (100, 91) → 96 ({r["overview"].get("qc_score_avg")})')
        b1 = un(h, admin, 'MUET1')
        attendu_muette(b1, 'health_score', 83, 11520, 11580, 'fiche MUET1')
        verifier(b1.get('identifier') == 'Essai MUET1' and b1.get('qc_enabled') is True, 'fiche MUET1 : autres champs inchangés')
        attendu_actuel(un(h, admin, 'VIVE'), 'health_score', 91, 'fiche VIVE')
        verifier(q("SELECT health_score FROM bases WHERE mountpoint = 'MUET1'") == '83', 'en base : score de MUET1 inchangé (lecture seule)')
        # MUET2 n'est plus reposée toutes les 2 s : sa date de dernière donnée, lue ici, reste celle que la page
        # affiche (sans cela, elle glissait d'une minute entre la lecture et l'affichage, une fois sur trente environ).
        vie.taire('MUET2')
        code = node('test-hub-vigie-score-muette.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN, '--phase', 'muette',
                    '--vu1', jjmm(q, 'MUET1', 'last_seen_at'), '--qc1', jjmm(q, 'MUET1', 'last_qc_at'),
                    '--vu2', jjmm(q, 'MUET2', 'last_seen_at'), '--qc2', jjmm(q, 'MUET2', 'last_qc_at'), '--moyenne', '96')
        verifier(code == 0, f'pages Vigie, bases muettes, français et anglais (code {code})')

        print('== 3. MUET1 revient (score 88, écrit comme mh-qc l\'écrit)')
        q("UPDATE bases SET health_score = 88, health_detail = '{}'::jsonb, last_qc_at = now(), last_seen_at = now() WHERE mountpoint = 'MUET1'")
        vie.reprendre('MUET1')
        caster(fc, ['MUET1', 'JUSTE', 'VIVE', 'ANCIEN', 'SANS'])
        r = lire_tout(h, admin)
        for x, cle, quoi in partout(r, 'MUET1'):
            attendu_actuel(x, cle, 88, quoi + ' (revenue)')
        attendu_actuel(un(h, admin, 'MUET1'), 'health_score', 88, 'fiche MUET1 (revenue)')
        verifier(r['overview'].get('qc_score_avg') == 93,
                 f'moyenne du réseau : MUET1 revenue compte de nouveau (88, 100, 91) → 93 ({r["overview"].get("qc_score_avg")})')
        code = node('test-hub-vigie-score-muette.cjs', '--hub', f'http://127.0.0.1:{h.port}', '--mdp', ADMIN, '--phase', 'revenue',
                    '--moyenne', '93')
        verifier(code == 0, f'pages Vigie, base revenue, français et anglais (code {code})')
    finally:
        vie.arreter()
        code = h.arreter()
        fc.arreter()
    verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    with tempfile.TemporaryDirectory(prefix='essai-score-') as d:
        jouer(Path(a.c).resolve(), base_url, Path(d))
    echecs = ECHECS + socle.ECHECS
    print(f'essai du score des bases muettes : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
