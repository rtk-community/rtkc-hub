#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Âges des corrections SSR par constellation (GET /api/v1/ssr/ages, propre au hub C), de bout en
bout, jugés sur les critères gelés D2 et D3 de docs/hub-c/ssr-observe-criteres.md (D1 : essai
unitaire tests/test_ssr_ages.c ; D4 : page Vigie, scripts/test-hub-vigie-calculs.cjs).

Tout tourne sur 127.0.0.1 : base PostgreSQL jetable (tools/base_jetable.sh, MH_PUB_DB_URL), hub C,
service SSR (mh-ssr) et faux caster NTRIP (tools/faux_ntrip_ssr.py) qui sert une source SSR
fabriquée par build/ssr-fabrique : GPS 8 satellites frais (toutes les 5 s) et 4 satellites envoyés
une seule fois (orbite à −100 s, horloge à −50 s), Galileo 6 satellites frais.

  tools/base_jetable.sh python3 -I tools/essai_ssr_ages.py --c build/mh-backoffice-san \\
      --ssr build/mh-ssr-san --fabrique build/ssr-fabrique [--sortie resultats.json]

Chaque contrôle imprime « ok » ou « ÉCHEC » ; sortie 1 au moindre échec. Rien ne sort de la
machine ; mots de passe factices ; aucune donnée réelle.
"""
import argparse
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete  # noqa: E402
from faux_ntrip_ssr import FauxNtripSsr  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-ages'
OPERATEUR = 'MotDePasseOperateurFactice-ages'
DB = 'ages'
RES = {}
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi, flush=True)
    if not cond:
        ECHECS.append(quoi)


def note(cle, valeur):
    RES[cle] = valeur


def connexion(port, user, mdp):
    st, js = requete(port, 'POST', '/api/v1/auth/login', {'username': user, 'password': mdp})
    return js['token'] if st == 200 and js else ''


def cles(v, chemin=''):
    """Ensemble des chemins de clés d'un document JSON (listes : clés de leurs éléments)."""
    out = set()
    if isinstance(v, dict):
        for k, x in v.items():
            out.add(chemin + '/' + k)
            out |= cles(x, chemin + '/' + k)
    elif isinstance(v, list):
        for x in v:
            out |= cles(x, chemin + '[]')
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True)
    ap.add_argument('--ssr', required=True)
    ap.add_argument('--fabrique', required=True)
    ap.add_argument('--racine')
    ap.add_argument('--sortie')
    a = ap.parse_args()
    base_url = os.environ['MH_PUB_DB_URL']
    racine = Path(a.racine) if a.racine else Path(tempfile.mkdtemp(prefix='essai-ssr-ages-'))
    racine.mkdir(parents=True, exist_ok=True)
    print(f'dossier de l\'essai : {racine}')
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')

    def q(sql):
        return socle.psql(base_url, DB, sql)

    ntrip = FauxNtripSsr(Path(a.fabrique).resolve(), cadence=5.0)
    extra = {'ADMIN_PASSWORD': ADMIN, 'CASTER_PORT': str(ntrip.port), 'MH_LOG': 'info'}
    h = socle.Hub(Path(a.c).resolve(), base_url, DB, racine / 'hub', extra)
    ssr = None
    try:
        verifier(h.attendre(), 'le hub démarre')
        jeton = connexion(h.port, 'admin', ADMIN)
        verifier(bool(jeton), 'connexion de l\'administrateur')
        st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'ope', 'password': OPERATEUR, 'role': 'operator'},
                        jeton=jeton)
        jope = connexion(h.port, 'ope', OPERATEUR)
        verifier(st in (200, 201) and bool(jope), f'compte opérateur créé ({st})')

        # Source SSR servie par le faux caster ; combinaison allumée (mh-ssr ne lit ses sources
        # qu'avec la combinaison allumée), sortie publiée sur le faux caster (jetée).
        ntrip.servir('SRC1', frais=['G:1-8:0:0', 'E:1-6:0:0'], une_fois=['G:9-12:100:50'])
        q("UPDATE ssr_config SET enabled = true, output_mountpoint = 'SSRESS0', update_interval_s = 5 WHERE id = 1")
        q(f"INSERT INTO ssr_sources (name, kind, host, port, mountpoint, weight, enabled) "
          f"VALUES ('S1', 'ssr', '127.0.0.1', {ntrip.port}, 'SRC1', 1, true)")
        sid = q("SELECT id FROM ssr_sources WHERE name = 'S1'")

        # ---- D2 : éteint par défaut
        print('== D2 : éteint par défaut')
        st, js = requete(h.port, 'GET', '/api/v1/ssr/ages/settings', jeton=jeton)
        note('D2_reglage_defaut', js)
        verifier(st == 200 and js == {'enabled': False, 'origin': 'defaut', 'default_enabled': False,
                                      'setting_unreadable': False}, f'D2 : réglage éteint par défaut ({st} {js})')
        jssr = open(racine / 'ssr.log', 'wb')
        ssr = subprocess.Popen([str(Path(a.ssr).resolve())], env=h.env_hubctl, cwd=racine, stdout=jssr,
                               stderr=subprocess.STDOUT)
        # La source est lue (état « up » et satellites relevés) : 30 s au plus.
        t0 = time.time()
        while time.time() - t0 < 40:
            if q(f"SELECT COALESCE((SELECT n_sats FROM ssr_source_state WHERE source_id = {sid}), 0)") not in ('', '0'):
                break
            time.sleep(1)
        n_sats = q(f"SELECT n_sats FROM ssr_source_state WHERE source_id = {sid}")
        verifier(n_sats == '18', f'D2 : mh-ssr lit la source (18 satellites relevés : {n_sats})')
        time.sleep(12)  # au moins un relevé de plus, réglage éteint
        n_eteint = q('SELECT count(*) FROM ssr_source_ages')
        st, js = requete(h.port, 'GET', '/api/v1/ssr/ages', jeton=jeton)
        note('D2_eteint', {'lignes': n_eteint, 'reponse': js})
        verifier(n_eteint == '0', f'D2 : réglage éteint, aucune ligne d\'âges écrite ({n_eteint})')
        verifier(st == 200 and js == {'enabled': False, 'sources': []}, f'D2 : la route des âges dit « éteint » ({st} {js})')
        st, ssr_eteint = requete(h.port, 'GET', '/api/v1/ssr', jeton=jeton)
        cles_eteint = cles(ssr_eteint)

        # Droits : opérateur refusé, corps refusé.
        st, js = requete(h.port, 'PUT', '/api/v1/ssr/ages/settings', {'enabled': True}, jeton=jope)
        verifier(st == 403, f'D2 : un opérateur ne règle pas ({st})')
        st, js = requete(h.port, 'PUT', '/api/v1/ssr/ages/settings', {'enabled': 'oui'}, jeton=jeton)
        verifier(st in (400, 422), f'D2 : corps illisible refusé ({st})')
        st, js = requete(h.port, 'GET', '/api/v1/ssr/ages/settings', jeton=jope)
        verifier(st == 200 and js.get('enabled') is False, f'D2 : le personnel lit le réglage ({st})')

        # ---- D3 : allumé
        print('== D3 : allumé, âges par constellation')
        t_allume = time.time()
        st, js = requete(h.port, 'PUT', '/api/v1/ssr/ages/settings', {'enabled': True}, jeton=jeton)
        verifier(st == 200 and js.get('enabled') is True and js.get('origin') == 'reglage', f'D2 : allumé par l\'administrateur ({st} {js})')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'ssr_ages_on'") == '1', 'D2 : allumage au journal de modération')
        vu = None
        while time.time() - t_allume < 45:
            st, js = requete(h.port, 'GET', '/api/v1/ssr/ages', jeton=jeton)
            srcs = (js or {}).get('sources') or []
            if srcs:
                cons = srcs[0]['ages']['constellations']
                g, e = cons.get('G') or {}, cons.get('E') or {}
                if g.get('usable') == 8 and g.get('satellites') == 12:
                    vu = (time.time() - t_allume, js)
                    break
            time.sleep(1)
        verifier(vu is not None, f'D3 : âges relevés et 4 satellites GPS périmés vus en 45 s au plus '
                                 f'({round(vu[0], 1) if vu else None} s)')
        if vu:
            js = vu[1]
            src = js['sources'][0]
            ages = src['ages']
            g, e, tot = ages['constellations']['G'], ages['constellations']['E'], ages['total']
            minimum = q(f"SELECT age_clock_s FROM ssr_source_state WHERE source_id = {sid}")
            note('D3', {'delai_s': round(vu[0], 1), 'source': src, 'age_clock_s_minimum': float(minimum)})
            verifier(src['name'] == 'S1' and src['mountpoint'] == 'SRC1', 'D3 : source S1, SRC1')
            verifier(g['satellites'] == 12 and g['usable'] == 8, f'D3 : GPS 8 exploitables sur 12 ({g["usable"]}/{g["satellites"]})')
            verifier(g['clock']['max_s'] is not None and g['clock']['max_s'] > 60,
                     f'D3 : GPS, âge d\'horloge max > 60 s ({g["clock"]["max_s"]})')
            verifier(e['satellites'] == 6 and e['usable'] == 6, f'D3 : Galileo 6 exploitables sur 6 ({e["usable"]}/{e["satellites"]})')
            verifier(e['clock']['max_s'] is not None and e['clock']['max_s'] <= 20,
                     f'D3 : Galileo, âge d\'horloge max ≤ 20 s ({e["clock"]["max_s"]})')
            verifier(tot['usable'] == 14 and tot['satellites'] == 18, f'D3 : total 14 exploitables sur 18 ({tot["usable"]}/{tot["satellites"]})')
            verifier(minimum != '' and float(minimum) <= 20,
                     f'D3 : au même instant, le minimum de ssr_source_state (parité Rust) dit {minimum} s : il cachait les périmés')
            verifier(ages['thresholds'] == {'orbit_s': 120.0, 'clock_s': 60.0}, f'D3 : seuils du moteur ({ages["thresholds"]})')
            verifier(set(g['clock']) == {'n', 'median_s', 'p95_s', 'max_s'}, 'D3 : médiane, p95, max rendus')
        st, ssr_allume = requete(h.port, 'GET', '/api/v1/ssr', jeton=jeton)
        verifier(cles(ssr_allume) == cles_eteint, 'D2 : GET /api/v1/ssr a les mêmes clés, réglage allumé ou éteint')

        # ---- éteindre efface
        print('== D2 : éteindre efface')
        n_avant = q('SELECT count(*) FROM ssr_source_ages')
        st, js = requete(h.port, 'PUT', '/api/v1/ssr/ages/settings', {'enabled': False}, jeton=jeton)
        n_apres = q('SELECT count(*) FROM ssr_source_ages')
        time.sleep(12)
        n_plus_tard = q('SELECT count(*) FROM ssr_source_ages')
        note('D2_extinction', {'avant': n_avant, 'apres': n_apres, 'apres_12_s': n_plus_tard})
        verifier(st == 200 and js.get('enabled') is False, f'D2 : éteint ({st})')
        verifier(n_avant == '1' and n_apres == '0' and n_plus_tard == '0', f'D2 : âges effacés et plus réécrits ({n_avant} → {n_apres} → {n_plus_tard})')
        verifier(q("SELECT details->>'erased_rows' FROM moderation_log WHERE action = 'ssr_ages_off'") == '1',
                 'D2 : extinction au journal de modération, avec le nombre de lignes effacées')
        st, js = requete(h.port, 'GET', '/api/v1/ssr/ages', jeton=jeton)
        verifier(st == 200 and js == {'enabled': False, 'sources': []}, 'D2 : la route redit « éteint »')
        # Valeur illisible : éteint, signalé.
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'ssr:ages_detail'")
        st, js = requete(h.port, 'GET', '/api/v1/ssr/ages/settings', jeton=jeton)
        verifier(st == 200 and js.get('enabled') is False and js.get('setting_unreadable') is True, f'D2 : valeur illisible : éteint, signalé ({js})')

        # Journaux.
        texte = h.texte()
        verifier('âges des corrections SSR par constellation : réglage allumé' in texte and 'réglage éteint' in texte,
                 'D2 (C9) : allumer et éteindre écrits au journal du hub')
    finally:
        rc_ssr = None
        if ssr and ssr.poll() is None:
            ssr.send_signal(signal.SIGTERM)
            try:
                ssr.wait(timeout=60)
            except subprocess.TimeoutExpired:
                ssr.kill()
                ssr.wait()
            rc_ssr = ssr.returncode
        rc_hub = h.arreter()
        ntrip.fermer()
    tssr = (racine / 'ssr.log').read_text(errors='replace') if (racine / 'ssr.log').exists() else ''
    for quoi, texte in (('hub', h.texte()), ('mh-ssr', tssr)):
        for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
            verifier(m not in texte, f'{quoi} : aucun rapport « {m} »')
    verifier(rc_hub == 0 and rc_ssr == 0, f'arrêt propre du hub ({rc_hub}) et de mh-ssr ({rc_ssr})')
    autres = {p for _, p, _ in ntrip.gets} - {'SRC1'}
    verifier(not autres, f'seule la source SRC1 a été lue sur le faux caster ({sorted(autres)})')
    note('echecs', ECHECS)
    if a.sortie:
        Path(a.sortie).write_text(json.dumps(RES, ensure_ascii=False, indent=1, sort_keys=True) + '\n')
    if not ECHECS and not a.racine:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_ssr_ages : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
