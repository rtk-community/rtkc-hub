#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Ginan demandé et observé (GET /api/v1/ssr/ginan/observation, propre au hub C), de bout en bout,
jugé sur les critères gelés C1 à C7 et C9 de docs/hub-c/ssr-observe-criteres.md (C8 : page Vigie,
scripts/test-hub-vigie-calculs.cjs ; la logique pure : tests/test_ginan_observe.c).

Tout tourne sur 127.0.0.1 : base PostgreSQL jetable (tools/base_jetable.sh, MH_PUB_DB_URL), hub C,
mh-poller et un faux caster NTRIP (tools/faux_ntrip_ssr.py) qui tient lieu du caster du hub : il sert
(ou non) le point de montage de Ginan avec des trames SSR fabriquées par build/ssr-fabrique (codec
du dépôt). Aucun Ginan réel : ce que Ginan publierait est fabriqué, et dit comme tel.

  tools/base_jetable.sh python3 -I tools/essai_ginan_observe.py --c build/mh-backoffice-san \\
      --poller build/mh-poller-san --fabrique build/ssr-fabrique [--sortie resultats.json]

Chaque contrôle imprime « ok » ou « ÉCHEC » ; sortie 1 au moindre échec.
"""
import argparse
import base64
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

ADMIN = 'MotDePasseAdminFactice-ginan'
OPERATEUR = 'MotDePasseOperateurFactice-ginan'
SERVICE = 'service-factice-ginan'
DB = 'ginanobs'
MP = 'GINAN0'
FRAIS = ['G:1-10:0:0', 'E:1-8:0:0']
VIEUX = ['G:1-10:200:200', 'E:1-8:200:200']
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
    ap.add_argument('--poller', required=True)
    ap.add_argument('--fabrique', required=True)
    ap.add_argument('--racine')
    ap.add_argument('--sortie')
    a = ap.parse_args()
    base_url = os.environ['MH_PUB_DB_URL']
    racine = Path(a.racine) if a.racine else Path(tempfile.mkdtemp(prefix='essai-ginan-obs-'))
    racine.mkdir(parents=True, exist_ok=True)
    print(f'dossier de l\'essai : {racine}')
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')

    def q(sql):
        return socle.psql(base_url, DB, sql)

    ntrip = FauxNtripSsr(Path(a.fabrique).resolve(), cadence=5.0)
    extra = {'ADMIN_PASSWORD': ADMIN, 'CASTER_PORT': str(ntrip.port), 'NTRIP_SERVICE_PASSWORD': SERVICE, 'MH_LOG': 'info'}
    h = socle.Hub(Path(a.c).resolve(), base_url, DB, racine / 'hub', extra)
    poller = None
    jp = None
    t_eteint = None
    try:
        verifier(h.attendre(), 'le hub démarre')
        jeton = connexion(h.port, 'admin', ADMIN)
        st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'ope', 'password': OPERATEUR, 'role': 'operator'}, jeton=jeton)
        jope = connexion(h.port, 'ope', OPERATEUR)
        verifier(bool(jeton) and bool(jope), 'connexions administrateur et opérateur')

        def obs():
            st, js = requete(h.port, 'GET', '/api/v1/ssr/ginan/observation', jeton=jeton)
            return js if st == 200 else None

        def attendre(cond, delai, apres=None):
            """(secondes, observation) quand cond(observation) est vraie pour un contrôle fait après `apres`."""
            t0 = time.time()
            while time.time() - t0 < delai:
                js = obs()
                o = (js or {}).get('observation')
                if o and cond(o) and (apres is None or o['checked_at'] != apres):
                    return round(time.time() - t0, 1), o
                time.sleep(1)
            return None, (obs() or {}).get('observation')

        # Ginan demandé, point de montage servi (flux frais), réglage d'observation éteint.
        q(f"UPDATE ssr_config SET ginan_enabled = true, ginan_mountpoint = '{MP}' WHERE id = 1")
        ntrip.servir(MP, frais=FRAIS)
        st, ssr_avant = requete(h.port, 'GET', '/api/v1/ssr', jeton=jeton)
        jp = (racine / 'poller.log').open('wb')
        poller = subprocess.Popen([str(Path(a.poller).resolve())], env=h.env_hubctl, cwd=racine, stdout=jp, stderr=subprocess.STDOUT)

        # ---- C1
        print('== C1 : éteint par défaut, aucune connexion en 90 s')
        st, js = requete(h.port, 'GET', '/api/v1/ssr/ginan/observation/settings', jeton=jeton)
        verifier(st == 200 and js == {'enabled': False, 'origin': 'defaut', 'default_enabled': False, 'setting_unreadable': False},
                 f'C1 : réglage éteint par défaut ({st} {js})')
        time.sleep(90)
        n_get = ntrip.nb_get(MP)
        js = obs()
        note('C1', {'connexions_en_90_s': n_get, 'observation': js, 'lignes': q('SELECT count(*) FROM ginan_observation')})
        verifier(poller.poll() is None, 'mh-poller tourne')
        verifier(n_get == 0, f'C1 : 0 connexion à {MP} en 90 s de mh-poller ({n_get})')
        verifier(js == {'enabled': False, 'observation': None}, f'C1 : la route dit « éteint », observation nulle ({js})')
        verifier(q('SELECT count(*) FROM ginan_observation') == '0', 'C1 : aucune ligne écrite')
        st, _ = requete(h.port, 'PUT', '/api/v1/ssr/ginan/observation/settings', {'enabled': True}, jeton=jope)
        verifier(st == 403, f'C1 : un opérateur ne règle pas ({st})')

        # ---- C2
        print('== C2 : allumé, Ginan demandé, flux frais G 10 + E 8')
        t_on = time.time()
        st, js = requete(h.port, 'PUT', '/api/v1/ssr/ginan/observation/settings', {'enabled': True}, jeton=jeton)
        verifier(st == 200 and js.get('enabled') is True, f'C1 : allumé par l\'administrateur ({st})')
        dt, o = attendre(lambda o: o['state'] == 'publie', 120)
        note('C2', {'delai_s': dt, 'observation': o})
        verifier(dt is not None, f'C2 : observé « publie » en 120 s au plus ({dt} s)')
        if o:
            ag = (o.get('observed') or {}).get('ages') or {}
            cons = ag.get('constellations') or {}
            verifier((ag.get('total') or {}).get('usable') == 18 and (cons.get('G') or {}).get('usable') == 10 and (cons.get('E') or {}).get('usable') == 8,
                     f'C2 : 18 exploitables (G 10, E 8) ({(ag.get("total") or {}).get("usable")})')
            nc = o['observed'].get('newest_clock_s')
            verifier(nc is not None and nc <= 15, f'C2 : âge de la correction la plus récente ≤ 15 s ({nc})')
            types = sorted((o['observed'].get('messages') or {}).keys())
            verifier({'1057', '1058', '1240', '1241'} <= set(types), f'C2 : types de messages listés ({types})')
            verifier(o['divergence']['active'] is False and o['divergence']['since'] is None, f'C2 : aucune divergence ({o["divergence"]})')
            verifier(o['requested'].get('ginan_enabled') is True and o['requested'].get('mountpoint') == MP, f'C2 : demandé = Ginan allumé, {MP}')
        st, ssr_apres = requete(h.port, 'GET', '/api/v1/ssr', jeton=jeton)
        verifier(cles(ssr_apres) == cles(ssr_avant), 'C1 : GET /api/v1/ssr a les mêmes clés, réglage allumé ou éteint')

        # ---- C7
        print('== C7 : lecture du seul caster du hub, compte de service, 15 s au plus')
        attendu = 'Basic ' + base64.b64encode(f'hub-services:{SERVICE}'.encode()).decode()
        auth = ntrip.autorisations(MP)
        verifier(auth == [attendu], f'C7 : compte de service seulement ({len(auth)} en-tête(s) distinct(s))')
        with ntrip.lock:
            durees = [round(f - d, 1) for p, d, f in ntrip.durees if p == MP]
        note('C7_durees_s', durees)
        verifier(bool(durees) and max(durees) <= 16.0, f'C7 : lectures bornées à 15 s (durées vues par le caster : {durees})')

        # ---- C3
        print('== C3 : point de montage non servi')
        ntrip.retirer(MP)
        dt, o1 = attendre(lambda o: o['state'] == 'absent', 90)
        verifier(dt is not None, f'C3 : observé « absent » ({dt} s)')
        if o1:
            verifier(bool(o1.get('cause')) and MP in o1['cause'], f'C3 : cause du client NTRIP ({o1.get("cause")})')
            dv = o1['divergence']
            verifier(dv['active'] is True and dv['code'] == 'demande_absent' and bool(dv['since']) and 'absent' in (dv['cause'] or ''),
                     f'C3 : divergence datée ({dv})')
            dt2, o2 = attendre(lambda o: o['state'] == 'absent', 60, apres=o1['checked_at'])
            note('C3', {'premier': o1, 'second': o2})
            verifier(o2 is not None and o2['checked_at'] > o1['checked_at'], 'C3 : date du contrôle avancée')
            verifier(o2 is not None and o2['divergence']['since'] == dv['since'], f'C3 : « depuis » inchangé ({(o2 or {}).get("divergence")})')

        # Retour à un flux frais : la divergence s'éteint.
        ntrip.servir(MP, frais=FRAIS)
        dt, o = attendre(lambda o: o['state'] == 'publie', 90)
        verifier(dt is not None and o['divergence']['active'] is False and o['divergence']['since'] is None,
                 f'retour du flux frais : publie, divergence close ({dt} s)')

        # ---- C4
        print('== C4 : seulement des corrections vieillies')
        t_vieux = time.time()
        ntrip.servir(MP, frais=VIEUX)
        dt, o = attendre(lambda o: o['state'] == 'perime', 150)
        note('C4', {'delai_s': dt, 'observation': o})
        verifier(dt is not None, f'C4 : « périmé » 150 s au plus après l\'arrêt des corrections fraîches ({dt} s)')
        if o:
            ag = (o.get('observed') or {}).get('ages') or {}
            verifier((ag.get('total') or {}).get('usable') == 0 and (ag.get('total') or {}).get('satellites') == 18,
                     f'C4 : aucun exploitable, 18 satellites aux âges rendus ({ag.get("total")})')
            verifier(o['divergence']['active'] is True and 'horloge la plus récente 2' in (o['divergence']['cause'] or ''),
                     f'C4 : divergence, cause disant l\'âge ({o["divergence"]["cause"]})')

        # ---- C5
        print('== C5 : Ginan non demandé, flux frais publié')
        q('UPDATE ssr_config SET ginan_enabled = false WHERE id = 1')
        ntrip.servir(MP, frais=FRAIS)
        dt, o = attendre(lambda o: o['state'] == 'publie' and o['requested'].get('ginan_enabled') is False, 90)
        note('C5', o)
        verifier(o is not None and o['divergence']['active'] is True and o['divergence']['cause'] == 'flux publié alors que Ginan est désactivé',
                 f'C5 : « flux publié alors que Ginan est désactivé » ({(o or {}).get("divergence")})')

        # ---- C6
        print('== C6 : non demandé, rien de publié')
        ntrip.retirer(MP)
        dt, o = attendre(lambda o: o['state'] == 'absent' and o['requested'].get('ginan_enabled') is False, 90)
        note('C6', o)
        verifier(o is not None and o['state'] == 'absent' and o['divergence']['active'] is False, f'C6 : absent, aucune divergence ({(o or {}).get("divergence")})')

        # ---- éteindre efface, plus aucune connexion
        print('== C1 : éteindre efface')
        ntrip.servir(MP, frais=FRAIS)
        st, js = requete(h.port, 'PUT', '/api/v1/ssr/ginan/observation/settings', {'enabled': False}, jeton=jeton)
        t_eteint = time.time()
        n0 = q('SELECT count(*) FROM ginan_observation')
        verifier(st == 200 and js.get('enabled') is False and n0 == '0', f'C1 : éteint, observation effacée ({n0})')
        verifier(q("SELECT details->>'erased_rows' FROM moderation_log WHERE action = 'ginan_observation_off'") == '1',
                 'C9 : extinction au journal de modération, avec le nombre de lignes effacées')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'ginan_observation_on'") == '1', 'C9 : allumage au journal de modération')
        time.sleep(45)
        n_tard = ntrip.nb_get(MP, apres=t_eteint + 16)
        n1 = q('SELECT count(*) FROM ginan_observation')
        note('C1_extinction', {'connexions_apres_extinction': n_tard, 'lignes_45_s_apres': n1})
        verifier(n_tard == 0 and n1 == '0', f'C1 : éteint : aucune nouvelle connexion, rien de réécrit ({n_tard}, {n1})')
        js = obs()
        verifier(js == {'enabled': False, 'observation': None}, f'C1 : la route redit « éteint » ({js})')
        texte = h.texte()
        verifier('Ginan observé (lecture de son flux sur le caster du hub) : réglage allumé' in texte and
                 'Ginan observé (lecture de son flux sur le caster du hub) : réglage éteint' in texte, 'C9 : allumer et éteindre au journal du hub')
        tp = (racine / 'poller.log').read_text(errors='replace')
        verifier(f'Ginan observé : {MP} absent : point de montage {MP} illisible' in tp, 'C9 : contrôle en échec : cause au journal de mh-poller')
        verifier('Ginan observé : ' + MP + ' perime : aucun satellite exploitable' in tp, 'C9 : flux périmé : cause au journal de mh-poller')
        autres = {p for _, p, _ in ntrip.gets} - {MP}
        verifier(not autres, f'C7 : aucun autre point de montage lu ({sorted(autres)})')
    finally:
        rc_p = None
        if poller and poller.poll() is None:
            poller.send_signal(signal.SIGTERM)
            try:
                poller.wait(timeout=60)
            except subprocess.TimeoutExpired:
                poller.kill()
                poller.wait()
        if poller:
            rc_p = poller.returncode
        if jp:
            jp.close()
        rc_h = h.arreter()
        ntrip.fermer()
    tp = (racine / 'poller.log').read_text(errors='replace') if (racine / 'poller.log').exists() else ''
    for quoi, texte in (('hub', h.texte()), ('mh-poller', tp)):
        for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
            verifier(m not in texte, f'{quoi} : aucun rapport « {m} »')
    verifier(rc_h == 0 and rc_p == 0, f'arrêt propre du hub ({rc_h}) et de mh-poller ({rc_p})')
    note('echecs', ECHECS)
    if a.sortie:
        Path(a.sortie).write_text(json.dumps(RES, ensure_ascii=False, indent=1, sort_keys=True) + '\n')
    if not ECHECS and not a.racine:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_ginan_observe : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
