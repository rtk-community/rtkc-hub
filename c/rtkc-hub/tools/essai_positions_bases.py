#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Positions journalières des bases (table base_position_daily, propre au hub C ; décision du
propriétaire du 16/12/2026 : « Oui 120 jours minimum »), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec RETENTION_DAYS=30
(le détail de base_ppp gardé 30 jours, comme par défaut). L'essai sème 200 jours de positions PPP
de cinq bases (vitesse connue de la plaque eurasienne, ITRF2014-PMM ; une base glisse en plus de
20 mm/an, vue par trois voisines ; une base seule à Bruxelles), puis vérifie :

  1. avant tout résumé : le mouvement est mesuré sur base_ppp seule (référence M0) ;
  2. remplissage par mh-hubctl purge (même code que la purge horaire de mh-poller), AVANT la
     purge du détail : un jour par base et par jour UTC terminé, médiane de x, y, z identique à
     celle de base_ppp, jours de moins de 12 lignes et lignes hors rayon écartés ; puis le détail
     est purgé à 30 jours ;
  3. le mouvement est toujours mesuré, et identique à M0 (mêmes vitesses, incertitudes, jours,
     verdicts) : aucun jour perdu ni compté deux fois ;
  4. idempotence : une deuxième purge ne change rien ; des lignes ajoutées après coup à un jour déjà
     résumé ne changent ni le résumé ni le mouvement ;
  5. réglage GET/PUT /api/v1/conservation/base-positions : lecture pour le personnel, réglage
     pour un administrateur, de 120 à 3 650 jours (1 095 par défaut) ; hors bornes : 400 avec un
     message clair, rien gardé ; journal de modération (avec le compte) et journal du hub (sans) ;
  6. purge : raccourcir à 150 puis 120 jours retire les jours plus vieux, tout de suite et à la
     purge horaire ; à 120 jours la durée mesurée est encore de 120 jours, le mouvement mesuré ;
  7. réglage illisible : 1 095 jours appliqués, signalé ;
  8. journal du hub sans rapport d'assainisseur ni nom de compte.

  tools/base_jetable.sh python3 -I tools/essai_positions_bases.py --c build/mh-backoffice-san \
      --hubctl build/mh-hubctl-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import math
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0006'
R = '/api/v1/conservation/base-positions'
JOURS = 200
ECHECS = []

# (point de montage, lat, lon, glissement vers l'est en mm/an). PB1 à PB4 à moins de 150 km les unes
# des autres (Nantes, Rennes, deux voisines) ; PB5 seule (Bruxelles) : comparée à la plaque.
BASES = (('PB1', 47.2184, -1.5536, 20.0), ('PB2', 48.1173, -1.6778, 0.0), ('PB3', 47.50, -1.60, 0.0),
         ('PB4', 47.60, -1.20, 0.0), ('PB5', 50.8467, 4.3525, 0.0))


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def semer(q):
    """base_ppp comme l'écrit le suivi PPP : 14 lignes par jour UTC terminé sur 200 jours, vitesse
    de la plaque eurasienne (V = ω × X, sans ORB) et petit bruit déterministe. En plus, pour PB2 :
    un jour de 5 lignes seulement (jamais compté) et une ligne hors du rayon de 6 300 à 6 400 km
    chaque jour (écartée)."""
    a, f = 6378137.0, 1 / 298.257223563
    e2 = f * (2 - f)
    mas = math.pi / 180 / 3600 / 1000
    w = (-0.085 * mas, -0.531 * mas, 0.770 * mas)  # EURA, Altamimi et al. 2017, table 1
    for k, (mp, lat, lon, glisse) in enumerate(BASES):
        la, lo = math.radians(lat), math.radians(lon)
        n = a / math.sqrt(1 - e2 * math.sin(la) ** 2)
        x = (n * math.cos(la) * math.cos(lo), n * math.cos(la) * math.sin(lo), n * (1 - e2) * math.sin(la))
        v = (w[1] * x[2] - w[2] * x[1], w[2] * x[0] - w[0] * x[2], w[0] * x[1] - w[1] * x[0])
        ue = (-math.sin(lo), math.cos(lo), 0.0)
        un = (-math.sin(la) * math.cos(lo), -math.sin(la) * math.sin(lo), math.cos(la))
        ve = sum(p * r for p, r in zip(v, ue)) + glisse / 1000.0
        vn = sum(p * r for p, r in zip(v, un))
        e = f"({ve!r} * (-d / 365.25) + 0.0015 * sin(d * 1.3 + hh * 0.37 + {k}))"
        nn = f"({vn!r} * (-d / 365.25) + 0.0015 * cos(d * 0.7 + hh * 0.53 + {k}))"
        pos = ", ".join(f"{x[i]!r} + {e} * {ue[i]!r} + {nn} * {un[i]!r}" for i in range(3))
        jour = "date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC' - d * interval '1 day'"
        q("INSERT INTO base_ppp (mountpoint, at, n_sat, fixed, x, y, z)"
          f" SELECT '{mp}', {jour} + hh * interval '1 hour', 20, true, {pos}"
          f" FROM generate_series(1, {JOURS}) d, generate_series(0, 13) hh")
    # PB2 : ligne hors rayon chaque jour, et un 201e jour de 5 lignes.
    q("INSERT INTO base_ppp (mountpoint, at, n_sat, fixed, x, y, z)"
      " SELECT 'PB2', date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC' - d * interval '1 day'"
      " + interval '20 hours', 4, false, 1.0, 2.0, 3.0 FROM generate_series(1, 200) d")
    q("INSERT INTO base_ppp (mountpoint, at, n_sat, fixed, x, y, z)"
      " SELECT 'PB2', date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC' - interval '201 days'"
      " + hh * interval '1 hour', 20, true, 4338338.9, -117664.7, 4658328.3 FROM generate_series(0, 4) hh")


def mouvement(h, jeton):
    st, js = requete(h.port, 'GET', '/api/v1/bases-motion', jeton=jeton)
    if st != 200 or not js:
        return st, None, {}
    return st, js, {it['mountpoint']: it for it in js['items']}


def jouer(binaire, hubctl, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_pos')
    q = lambda sql: socle.psql(base_url, 'essai_pos', sql)  # noqa: E731
    h = socle.Hub(binaire, base_url, 'essai_pos', racine / 'hub', {'ADMIN_PASSWORD': ADMIN, 'RETENTION_DAYS': '30'})

    def purge():
        e = dict(h.env_hubctl)
        e['RETENTION_DAYS'] = '30'
        res = subprocess.run([str(hubctl), 'purge'], env=e, capture_output=True, timeout=300,
                             stdin=subprocess.DEVNULL)
        sortie = (res.stdout + res.stderr).decode(errors='replace')
        socle.ECHECS.clear()
        socle.sans_rapport_assainisseur(sortie, 'mh-hubctl purge')
        ECHECS.extend(socle.ECHECS)
        return res.returncode, sortie[:400]

    def empreinte():
        return q("SELECT md5(string_agg(mountpoint || day || rows || x::text || y::text || z::text, ','"
                 " ORDER BY mountpoint, day)) FROM base_position_daily")

    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        jetons = {}
        for nom, role in (('essai-operateur', 'operator'), ('essai-lecteur', 'viewer')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            verifier(st in (200, 201), f'compte {nom} créé')
            st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': nom, 'password': MDP})
            jetons[role] = js['token'] if js else ''
        op, lect = jetons['operator'], jetons['viewer']
        for mp, lat, lon, _ in BASES:
            st, _ = requete(h.port, 'POST', '/api/v1/bases',
                            {'mountpoint': mp, 'origin': 'local', 'identifier': f'Essai {mp}', 'lat': lat, 'lon': lon},
                            jeton=admin)
            verifier(st == 200, f'base {mp} créée par l\'API ({st})')
        semer(q)

        print('== 1. avant tout résumé')
        verifier(q('SELECT count(*) FROM base_position_daily') == '0', 'aucun jour résumé au départ')
        st, m0, i0 = mouvement(h, admin)
        verifier(st == 200 and len(i0) == len(BASES), f'mouvement lu sur base_ppp seule ({st})')
        verifier(m0 and m0.get('daily_positions_days') == 1095, 'conservation des positions par défaut : 1 095 jours',
                 json.dumps(m0 and m0.get('daily_positions_days')))
        verifier(all(i0[mp]['days'] + i0[mp]['rejected_days'] == JOURS for mp in i0),
                 '200 jours comptés par base', json.dumps({mp: i0[mp]['days'] for mp in i0}))
        verifier(i0.get('PB1', {}).get('status') == 'autrement' and i0['PB1']['comparison'] == 'voisines',
                 'PB1 bouge autrement que ses voisines', json.dumps(i0.get('PB1')))
        verifier(all(i0.get(mp, {}).get('status') == 'comme' for mp in ('PB2', 'PB3', 'PB4', 'PB5'))
                 and i0['PB5']['comparison'] == 'plaque', 'PB2 à PB5 bougent comme leur référence')

        print('== 2. remplissage, puis purge du détail à 30 jours')
        attendu = q("SELECT count(*) FROM (SELECT 1 FROM base_ppp WHERE x IS NOT NULL"
                    " AND sqrt(x * x + y * y + z * z) BETWEEN 6300000 AND 6400000"
                    " AND at < date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC'"
                    " GROUP BY mountpoint, (at AT TIME ZONE 'UTC')::date HAVING count(*) >= 12) j")
        verifier(attendu == str(JOURS * len(BASES)), f'{JOURS} jours de 12 lignes ou plus par base dans base_ppp', attendu)
        # Jours qui gardent au moins une ligne récente : attendu calculé avant la purge, car il dépend de l'heure du jour.
        jours_recents = q("SELECT count(DISTINCT (at AT TIME ZONE 'UTC')::date) FROM base_ppp"
                          " WHERE mountpoint = 'PB1' AND at >= now() - interval '30 days'")
        # Médianes attendues, calculées sur base_ppp AVANT la purge : après, le jour coupé par la limite
        # des 30 jours n'a plus toutes ses lignes (le résultat dépendrait de l'heure du lancement).
        q("CREATE TABLE essai_medianes_avant AS SELECT mountpoint, (at AT TIME ZONE 'UTC')::date AS day,"
          " percentile_cont(0.5) WITHIN GROUP (ORDER BY x) AS x, percentile_cont(0.5) WITHIN GROUP (ORDER BY y) AS y,"
          " percentile_cont(0.5) WITHIN GROUP (ORDER BY z) AS z FROM base_ppp"
          " WHERE x IS NOT NULL AND y IS NOT NULL AND z IS NOT NULL"
          " AND sqrt(x * x + y * y + z * z) BETWEEN 6300000 AND 6400000"
          " AND at < date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC'"
          " GROUP BY 1, 2 HAVING count(*) >= 12")
        rc, sortie = purge()
        verifier(rc == 0, 'mh-hubctl purge réussit', sortie)
        verifier(q('SELECT count(*) FROM base_position_daily') == str(JOURS * len(BASES)),
                 '200 jours résumés par base (jour de 5 lignes écarté)')
        verifier(q("SELECT count(*) FROM base_position_daily WHERE rows <> 14") == '0',
                 '14 lignes par jour (ligne hors rayon écartée)')
        verifier(q("SELECT max(day) = (now() AT TIME ZONE 'UTC')::date - 1 AND min(day) = (now() AT TIME ZONE 'UTC')::date - 200"
                   " FROM base_position_daily") == 't', 'du jour d’hier au 200e jour')
        verifier(q("SELECT count(*) FROM base_ppp WHERE at < now() - interval '30 days'") == '0',
                 'détail de base_ppp purgé à 30 jours')
        verifier(q("SELECT count(DISTINCT (at AT TIME ZONE 'UTC')::date) FROM base_ppp WHERE mountpoint = 'PB1'") == jours_recents
                 and jours_recents in ('29', '30', '31'),
                 'il reste les jours de détail des 30 derniers jours', jours_recents)
        # La médiane rangée est celle que la lecture du mouvement calcule sur base_ppp : tous les jours,
        # comparés aux médianes d'avant la purge (ni jour en trop, ni jour manquant).
        ecart = q("SELECT count(*) FROM base_position_daily d FULL JOIN essai_medianes_avant p USING (mountpoint, day)"
                  " WHERE d.x IS DISTINCT FROM p.x OR d.y IS DISTINCT FROM p.y OR d.z IS DISTINCT FROM p.z")
        verifier(ecart == '0', 'médianes rangées identiques au bit près à celles de base_ppp (avant la purge)', ecart)

        print('== 3. le mouvement est toujours mesuré, identique')
        st, m1, i1 = mouvement(h, admin)
        verifier(st == 200 and len(i1) == len(BASES), f'mouvement relu après la purge du détail ({st})')
        verifier(i1 == i0, 'résultat identique à celui d’avant (vitesses, incertitudes, jours, verdicts)',
                 json.dumps({mp: (i0.get(mp), i1.get(mp)) for mp in i0 if i0.get(mp) != i1.get(mp)})[:1500])
        verifier(m1 and m1.get('counts') == m0.get('counts'), 'mêmes comptes')

        print('== 4. idempotence')
        avant = empreinte()
        rc, sortie = purge()
        verifier(rc == 0 and empreinte() == avant, 'deuxième purge : rien ne change', sortie)
        q("INSERT INTO base_ppp (mountpoint, at, n_sat, fixed, x, y, z)"
          " SELECT 'PB3', date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC' - interval '1 day'"
          " + interval '23 hours' + hh * interval '1 second', 20, true, 4338000.0, -117000.0, 4658900.0"
          " FROM generate_series(0, 39) hh")
        rc, sortie = purge()
        verifier(rc == 0 and empreinte() == avant, 'lignes ajoutées après coup à un jour résumé : résumé inchangé', sortie)
        try:
            q("INSERT INTO base_position_daily (mountpoint, day, rows, x, y, z) VALUES ('PB1', '2000-01-01', 11, 1, 2, 3)")
            verifier(False, 'un jour de moins de 12 lignes est refusé par la table')
        except RuntimeError:
            verifier(True, 'un jour de moins de 12 lignes est refusé par la table')
        st, m2, i2 = mouvement(h, admin)
        verifier(st == 200 and i2 == i0, 'jour déjà résumé : compté une seule fois, mouvement inchangé',
                 json.dumps(i2.get('PB3'))[:600])
        q("DELETE FROM base_ppp WHERE mountpoint = 'PB3' AND n_sat = 20 AND x = 4338000.0")

        print('== 5. réglage : droits et bornes')
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, f'lecture sans compte refusée ({st})')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js and js['days'] == 1095, f'lecture par un lecteur (personnel, comme /conservation) ({st})')
        st, js = requete(h.port, 'GET', R, jeton=op)
        verifier(st == 200 and js and js['days'] == 1095 and js['origin'] == 'defaut' and js['min_days'] == 120
                 and js['max_days'] == 3650 and js['default_days'] == 1095 and js['detail_days'] == 30
                 and js['days_kept'] == JOURS * len(BASES) and js['setting_unreadable'] is False,
                 'lecture par le personnel : 1 095 jours par défaut, bornes 120 à 3 650, détail 30 jours', json.dumps(js))
        st, js = requete(h.port, 'GET', '/api/v1/conservation', jeton=op)
        verifier(st == 200 and js and js.get('base_positions_days') == 1095 and js.get('days') == 182,
                 'rangé avec les autres réglages : /api/v1/conservation rend base_positions_days', json.dumps(js))
        st, _ = requete(h.port, 'PUT', R, {'days': 365}, jeton=op)
        verifier(st == 403, f'réglage par un opérateur refusé ({st})')
        for mauvais in (119, 0, -1, 3651, 36500, '1095', 1095.5, None, True):
            st, js = requete(h.port, 'PUT', R, {'days': mauvais}, jeton=admin)
            verifier(st == 400, f'réglage {mauvais!r} refusé ({st})')
            if mauvais in (119, 3651):
                msg = json.dumps(js, ensure_ascii=False)
                verifier('120 jours' in msg and 'mesurer un mouvement' in msg and '3650' in msg,
                         f'message clair pour {mauvais}', msg)
        for corps in ({}, {'days': 365, 'autre': 1}):
            st, _ = requete(h.port, 'PUT', R, corps, jeton=admin)
            verifier(st == 400, f'corps {corps} refusé ({st})')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'conservation:positions_bases'") == '0',
                 'aucun réglage refusé n’a été gardé')
        verifier(q('SELECT count(*) FROM base_position_daily') == str(JOURS * len(BASES)), 'aucun jour retiré par un refus')

        print('== 6. purge à la durée réglée')
        st, js = requete(h.port, 'PUT', R, {'days': 150}, jeton=admin)
        verifier(st == 200 and js and js['days'] == 150 and js['origin'] == 'reglage'
                 and js['days_kept'] == 151 * len(BASES), '150 jours : jours plus vieux retirés tout de suite', json.dumps(js))
        verifier(q("SELECT min(day) = (now() AT TIME ZONE 'UTC')::date - 151 FROM base_position_daily") == 't',
                 '150 jours avant hier : gardé ; 151 : retiré')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'base_positions_retention'"
                   " AND target = 'conservation:positions_bases' AND (details->>'days')::int = 150"
                   " AND (details->>'previous_days')::int = 1095 AND (details->>'erased_days')::int = 245"
                   " AND actor = (SELECT id FROM users WHERE username = 'admin')") == '1',
                 'journal de modération : compte, durée, ancienne durée, jours retirés')
        st, m3, i3 = mouvement(h, admin)
        verifier(st == 200 and all(i3[mp]['status'] in ('comme', 'autrement') for mp in i3)
                 and i3['PB1']['status'] == 'autrement' and m3['daily_positions_days'] == 150,
                 'mouvement toujours mesuré sur 150 jours', json.dumps(i3.get('PB1'))[:600])
        st, js = requete(h.port, 'PUT', R, {'days': 120}, jeton=admin)
        verifier(st == 200 and js and js['days'] == 120 and js['days_kept'] == 121 * len(BASES), '120 jours accepté (minimum)',
                 json.dumps(js))
        rc, sortie = purge()
        verifier(rc == 0 and q('SELECT count(*) FROM base_position_daily') == str(121 * len(BASES)),
                 'purge horaire à 120 jours : rien de plus retiré', sortie)
        st, m4, i4 = mouvement(h, admin)
        verifier(st == 200 and all(i4[mp]['span_days'] == 120 for mp in i4), 'durée mesurée : 120 jours',
                 json.dumps({mp: i4[mp]['span_days'] for mp in i4}))
        verifier(all(i4[mp]['status'] in ('comme', 'autrement') for mp in i4) and i4['PB1']['status'] == 'autrement',
                 'à 120 jours, le mouvement est mesuré', json.dumps({mp: [i4[mp]['status'], i4[mp]['reason']] for mp in i4}))
        q("UPDATE settings SET value = '{\"jours\": 100}' WHERE key = 'conservation:positions_bases'")
        rc, sortie = purge()
        verifier(rc == 0 and q('SELECT count(*) FROM base_position_daily') == str(121 * len(BASES)),
                 'valeur hors bornes en base (100) : ignorée, rien retiré au-delà de 1 095 jours', sortie)
        st, js = requete(h.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['days'] == 1095 and js['setting_unreadable'] is True,
                 'valeur illisible : 1 095 jours appliqués, signalé', json.dumps(js))
        st, js = requete(h.port, 'PUT', R, {'days': 3650}, jeton=admin)
        verifier(st == 200 and js and js['days'] == 3650 and js['setting_unreadable'] is False, '3 650 jours accepté (maximum)')
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    texte = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('positions journalières des bases gardées 150 jours' in texte, 'journal du hub : changement noté')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte,
             'journal du hub : ni nom de compte ni mot de passe')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    # Les requêtes de l'essai (psql) tournent en UTC, comme celles du hub (db.c : SET TimeZone TO
    # 'UTC') : sinon, sous TZ=Europe/Paris, la base jetable prend l'heure de Paris et « minuit UTC
    # - d jours » glisse d'une heure au changement d'heure (jours semés de 13 ou 15 lignes au lieu
    # de 14, coupure des 30 jours décalée d'une heure). La base garde son fuseau : seul le calcul
    # des dates de l'essai change, les vérifications restent les mêmes.
    os.environ['PGTZ'] = 'UTC'
    racine = Path(tempfile.mkdtemp(prefix='essai-positions-bases-'))
    try:
        jouer(Path(args.c).resolve(), Path(args.hubctl).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_positions_bases : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
