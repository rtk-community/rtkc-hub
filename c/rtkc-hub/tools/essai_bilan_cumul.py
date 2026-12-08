#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Bilan annuel des pages publiques : cumul du trafic et des sondes avant leur purge (hub C seul).

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec RETENTION_DAYS = 30.
L'essai écrit du trafic et des résultats de sondes à des dates connues, puis lance
`mh-hubctl purge` (même code que la purge horaire de mh-poller, watch_db.c) :

  1. page /bilan éteinte (défaut) : la purge cumule quand même avant d'effacer (décision du
     16/12/2026 : le cumul annuel est tenu même page éteinte) ; le cumul ne garde que des agrégats
     (nombres, dates du mois), jamais un point de montage, un compte ou une adresse ;
  2. page allumée ensuite par l'administrateur (PUT /api/v1/public-pages/settings) : le cumul tenu
     page éteinte est gardé et continué par la purge suivante ; le relevé (POST /api/v1/public-pages/reports/{année}/draft) donne exactement le
     trafic et la part de sondes « ok » des 30 derniers jours (moins la marge de 5 minutes), sans la
     ligne plus vieille que la conservation (déjà hors de ce que la base garde) ;
  3. une seconde purge ne compte rien deux fois ;
  4. le bilan relu est publié (PUT), lu sur /bilan, puis retiré (DELETE) : 404 pour cette année.

Lancé par « make essai-bilan-cumul » sous tools/base_jetable.sh. Rien ne sort de la machine.
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
DB = 'essai_bilan_cumul'
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def q(base_url, sql):
    return socle.psql(base_url, DB, sql)


def purge(hubctl, env, titre):
    res = subprocess.run([str(hubctl), 'purge'], env=env, capture_output=True, timeout=120, stdin=subprocess.DEVNULL)
    sortie = (res.stdout + res.stderr).decode(errors='replace')
    verifier(res.returncode == 0, f'{titre} : mh-hubctl purge réussit')
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(sortie, f'{titre} : mh-hubctl purge')
    ECHECS.extend(socle.ECHECS)


def semer(base_url, decalages_trafic, sondes):
    """Trafic : [(secondes avant maintenant, octets)] ; sondes : [(secondes avant maintenant, état)]."""
    sql = ['BEGIN;']
    for i, (s, o) in enumerate(decalages_trafic):
        sql.append("INSERT INTO traffic (minute, mountpoint, tx_bytes) VALUES "
                   f"(date_trunc('minute', clock_timestamp() - make_interval(secs => {s})), 'CUMUL{i}', {o});")
    for s, etat in sondes:
        sql.append("INSERT INTO service_probe_results (probe_id, at, ok, state, public_path) SELECT id, "
                   f"clock_timestamp() - make_interval(secs => {s}), {'true' if etat == 'ok' else 'false'}, '{etat}', false "
                   "FROM service_probes WHERE name = 'cumul';")
    sql.append('COMMIT;')
    q(base_url, '\n'.join(sql))


def jouer(binaire, hubctl, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    h = socle.Hub(binaire, base_url, DB, racine / 'a',
                  {'ADMIN_PASSWORD': ADMIN, 'RETENTION_DAYS': '30', 'HUB_TRUSTED_PROXIES': '127.0.0.1/32'})
    try:
        verifier(h.attendre(), 'le hub démarre')
        env = dict(h.env_hubctl)
        env['RETENTION_DAYS'] = '30'
        st, js = login(h.port, 'admin', ADMIN, None)
        jeton = (js or {}).get('token', '')
        verifier(st == 200 and jeton, 'connexion de l’administrateur')
        q(base_url, "INSERT INTO service_probes (name, mountpoint, interval_s) VALUES ('cumul', 'CUMUL0', 60);")
        jour = 86400
        # 1. page éteinte (défaut) : le cumul annuel est tenu quand même (agrégats seulement)
        st, js = requete(h.port, 'GET', '/api/v1/public-pages/settings', jeton=jeton)
        bilan = [x for x in (js or {}).get('settings', []) if x.get('key') == 'pages_publiques.bilan']
        verifier(st == 200 and bilan and bilan[0].get('value') == 0, 'page /bilan éteinte (défaut)')
        # Trafic : 31 jours (hors conservation : jamais compté), 29 jours, 20 jours, 2 jours, 1 heure
        # (comptés), 2 minutes (dans la marge de 5 minutes : pas encore compté). Tout est écrit avant la
        # première purge : le cumul avance avec le temps (date de fin gardée) et ne revient jamais en
        # arrière, comme le trafic réel, qui arrive dans l'ordre.
        semer(base_url, [(31 * jour + 3600, 1_000_000), (29 * jour, 7_000), (20 * jour, 300_000), (2 * jour, 20_000), (3600, 1_000),
                         (120, 5)],
              [(31 * jour + 3600, 'down'), (29 * jour, 'ok'), (20 * jour, 'ok'), (2 * jour, 'ok'), (3 * 3600, 'degraded'),
               (3600, 'down'), (120, 'ok')])
        purge(hubctl, env, 'page éteinte')
        n = q(base_url, "SELECT count(*) FROM settings WHERE starts_with(key, 'pages_publiques.cumul.')")
        verifier(n != '0', f'page /bilan éteinte : la purge cumule quand même avant d’effacer ({n} mois)')
        vieux = q(base_url, "SELECT count(*) FROM traffic WHERE minute < now() - interval '30 days'")
        verifier(vieux == '0', 'la purge a bien effacé le trafic plus vieux que la conservation')
        # Agrégats seulement : les clés du cumul sont exactement annee, debut, fin, mois, sondes,
        # sondes_ok et volume_octets, toutes des nombres ; ni point de montage, ni compte, ni adresse.
        cles = q(base_url, "SELECT string_agg(DISTINCT k, ',' ORDER BY k) FROM settings, jsonb_object_keys(value) k"
                 " WHERE starts_with(key, 'pages_publiques.cumul.')")
        verifier(cles == 'annee,debut,fin,mois,sondes,sondes_ok,volume_octets', f'cumul : agrégats seulement ({cles})')
        types = q(base_url, "SELECT string_agg(DISTINCT jsonb_typeof(v), ',') FROM settings, jsonb_each(value) e(k, v)"
                  " WHERE starts_with(key, 'pages_publiques.cumul.')")
        verifier(types == 'number', f'cumul : des nombres seulement ({types})')
        texte = q(base_url, "SELECT string_agg(value::text, ' ') FROM settings WHERE starts_with(key, 'pages_publiques.cumul.')")
        verifier('CUMUL' not in texte and 'admin' not in texte and '127.0.0.1' not in texte,
                 'cumul : aucun point de montage, aucun compte, aucune adresse')
        # 2. page allumée ensuite : la purge continue le même cumul, et le relevé le reprend en entier.
        st, _ = requete(h.port, 'PUT', '/api/v1/public-pages/settings', {'pages_publiques.bilan': True}, jeton=jeton)
        verifier(st == 200, 'page /bilan allumée par l’administrateur')
        purge(hubctl, env, 'page allumée')
        n2 = q(base_url, "SELECT count(*) FROM settings WHERE starts_with(key, 'pages_publiques.cumul.')")
        verifier(n2 == n, f'page /bilan allumée : le cumul tenu page éteinte est gardé ({n2} mois)')
        annee = int(q(base_url, "SELECT extract(year FROM now() AT TIME ZONE 'UTC')::int"))
        st, js = requete(h.port, 'POST', f'/api/v1/public-pages/reports/{annee}/draft', {}, jeton=jeton)
        rep = (js or {}).get('report') or {}
        print('   relevé :', rep)
        verifier(st == 200 and rep.get('annee') == annee, f'relevé de l’année {annee}')
        # Le relevé peut commencer en décembre de l'année précédente si l'essai tourne en janvier :
        # seul le mois de l'année est compté (période d'un seul tenant).
        # Comptés (cumulés page éteinte) : 29 jours, 20 jours, 2 jours, 1 heure ; sondes : 3 « ok » sur 5.
        attendu_vol = 7_000 + 300_000 + 20_000 + 1_000
        if annee != int(q(base_url, "SELECT extract(year FROM (now() - interval '29 days') AT TIME ZONE 'UTC')::int")):
            print('   (essai lancé en janvier : des lignes sont de l’année précédente, seul le mois de l’année compte)')
            attendu_vol = None
        if attendu_vol is not None:
            verifier(rep.get('volume_octets') == attendu_vol,
                     f'volume : le trafic des 30 derniers jours, cumulé page éteinte puis allumée, sans la marge de 5 minutes '
                     f'({rep.get("volume_octets")} pour {attendu_vol})')
            verifier(abs(rep.get('disponibilite_pct', -1) - 60.0) < 1e-9,
                     f'disponibilité : 3 sondes « ok » sur 5 comptées ({rep.get("disponibilite_pct")} %)')
        else:
            verifier(rep.get('volume_octets', 0) > 0, f'volume : compté ({rep.get("volume_octets")})')
        d, f = rep.get('mesure_debut', 0), rep.get('mesure_fin', 0)
        maintenant = time.time()
        verifier(abs(f - (maintenant - 300)) < 120 and f > d, 'période mesurée : jusqu’à 5 minutes avant maintenant')
        # 3. seconde purge : rien deux fois
        purge(hubctl, env, 'seconde purge')
        st, js = requete(h.port, 'POST', f'/api/v1/public-pages/reports/{annee}/draft', {}, jeton=jeton)
        rep2 = (js or {}).get('report') or {}
        verifier(st == 200 and rep2.get('volume_octets') == rep.get('volume_octets'), 'seconde purge : rien n’est compté deux fois')
        # 4. publier, lire, retirer
        rep2['couts'] = {'fr': 'Serveur : 400 €', 'en': 'Server: €400'}
        st, js = requete(h.port, 'PUT', f'/api/v1/public-pages/reports/{annee}', rep2, jeton=jeton)
        verifier(st == 200, 'bilan relu publié')
        st, _ = requete(h.port, 'PUT', f'/api/v1/public-pages/reports/{annee - 1}', rep2, jeton=jeton)
        verifier(st == 400, 'bilan refusé sous l’adresse d’une autre année')
        st = socle.requete(h.port, 'GET', f'/bilan?annee={annee}')
        verifier(st == 200, f'/bilan?annee={annee} servi')
        st, _ = requete(h.port, 'DELETE', f'/api/v1/public-pages/reports/{annee}', jeton=jeton)
        verifier(st == 200, 'bilan retiré')
        verifier(socle.requete(h.port, 'GET', f'/bilan?annee={annee}') == 404, f'/bilan?annee={annee} : 404 une fois retiré')
        st, _ = requete(h.port, 'DELETE', f'/api/v1/public-pages/reports/{annee}', jeton=jeton)
        verifier(st == 404, 'retirer deux fois : 404')
    finally:
        h.arreter()
        socle.ECHECS.clear()
        socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
        ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-bilan-cumul-'))
    try:
        jouer(Path(args.c).resolve(), Path(args.hubctl).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_bilan_cumul : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
