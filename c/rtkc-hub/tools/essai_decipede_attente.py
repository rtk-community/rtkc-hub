#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Configuration des Decipede par le hub, éteinte d'origine (HUB_DECIPEDE, docs/contrat-api/16-decipede.md).

Le même hub, sur la même base, redémarré à chaque étape :
  1. hub neuf : page hors du menu, création d'un jeton refusée, routes du firmware muettes ;
  2. HUB_DECIPEDE=on : page au menu, jeton créé, station associée et servie ;
  3. interrupteur éteint, jeton présent : rien ne change (menu, configuration, télémétrie, firmware,
     renouvellement), même après un autre redémarrage ; puis retrait depuis la page, qui prévient avant ;
  4. jeton retiré : comme un hub neuf, bases et relevés gardés ;
  5. HUB_DECIPEDE=on : un nouveau jeton est créé.

  tools/base_jetable.sh python3 -I tools/essai_decipede_attente.py --c build/mh-backoffice-san

Tout est sur 127.0.0.1. Code de sortie : 0 si tout passe.
"""
import argparse
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402

SCRIPTS = Path(__file__).resolve().parents[3] / 'scripts'
DB, MDP, ID = 'decipede_attente', 'MotDePasseAdminFactice-0001', 'a1b2c3d4e5f60708'
FAUX = 'A' * 32
ECHECS = []


def verifier(cond, nom):
    print(f'  {"ok   " if cond else "ÉCHEC"} {nom}', flush=True)
    if not cond:
        ECHECS.append(nom)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    binaire = Path(ap.parse_args().c).resolve()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')

    def q(sql):
        return socle.psql(base_url, DB, sql).strip()

    with tempfile.TemporaryDirectory(prefix='essai-decipede-attente-') as d:
        firmware = Path(d) / 'firmware-decipede'
        (firmware / 'firmware').mkdir(parents=True)
        (firmware / 'firmware.json').write_text('{"version": "0.0.0-essai"}\n', encoding='utf-8')
        (firmware / 'firmware' / 'fw.bin').write_bytes(b'image factice')
        numero = 0

        def passage(titre, interrupteur, etapes):
            nonlocal numero
            numero += 1
            print(f'== {titre}', flush=True)
            env = {'ADMIN_PASSWORD': MDP, 'MH_CSP_MODE': 'bloquant', 'HUB_DECIPEDE_DIR': str(firmware)}
            if interrupteur is not None:
                env['HUB_DECIPEDE'] = interrupteur
            h = socle.Hub(binaire, base_url, DB, Path(d) / f'hub{numero}', env)
            try:
                verifier(h.attendre(), 'le hub démarre')
                jeton = login(h.port, 'admin', MDP, None)[1]['token']
                etapes(h.port, lambda m, ch, corps=None, j=jeton: requete(h.port, m, '/api/v1' + ch, corps, jeton=j))
            finally:
                code = h.arreter()
            verifier(code == 0, f'arrêt propre ({code})')
            socle.sans_rapport_assainisseur(h.texte(), f'journal : {titre}')

        def page(port, etat):
            r = subprocess.run(['node', str(SCRIPTS / 'test-hub-vigie-decipede-attente.cjs'), '--hub', f'http://127.0.0.1:{port}',
                                '--mdp', MDP, '--etat', etat], timeout=300)
            verifier(r.returncode == 0, f'menu, Index et page dans Chromium : {etat} (code {r.returncode})')

        def fermee(port, api):
            verifier('decipede' not in api('GET', '/me')[1], 'compte : page Decipede pas proposée')
            st, js = api('POST', '/decipede/network', {})
            verifier(st == 403 and js.get('code') == 'feature_disabled' and 'pas encore proposée' in js.get('error', '')
                     and 'HUB_DECIPEDE=on' in js.get('error', ''), f'création du jeton refusée, message clair ({st} {js})')
            verifier(q('SELECT count(*) FROM decipede_network') == '0', 'aucun jeton en base')
            st, js = api('GET', '/decipede/network')
            verifier(st == 200 and js.get('configured') is False, f'état du réseau : pas de jeton ({st})')
            for m, ch in (('GET', f'config.json?b={ID}'), ('POST', f'telemetry?b={ID}'), ('GET', 'firmware.json'), ('GET', 'firmware/fw.bin')):
                st, js = requete(port, m, f'/api/v1/decipede/{FAUX}/{ch}', {} if m == 'POST' else None)
                verifier(st == 404 and not js, f'{m} {ch.split("?")[0]} sans jeton : 404 sans détail ({st} {js})')

        depart, releve = int(time.time()) - 120, 0

        def servie(port, api, jeton, quoi):
            nonlocal releve
            releve += 1  # un relevé du même instant serait un rejeu
            def appel(m, ch, corps=None):
                return requete(port, m, f'/api/v1/decipede/{jeton}/{ch}', corps)
            st, js = appel('GET', f'config.json?b={ID}')
            verifier(st == 200 and js.get('ntrip_mountpoint') == 'DCA1' and jeton in js.get('telemetry_url', ''), f'{quoi} : configuration servie ({st})')
            avant = q("SELECT count(*) FROM telemetry WHERE mountpoint = 'DCA1'")
            st, _ = appel('POST', f'telemetry?b={ID}', {'fw': 'essai', 'ts': depart + releve, 'pps': True})
            verifier(st == 202 and int(q("SELECT count(*) FROM telemetry WHERE mountpoint = 'DCA1'")) == int(avant) + 1,
                     f'{quoi} : télémétrie rangée ({st})')
            st, js = appel('GET', 'firmware.json')
            verifier(st == 200 and js.get('version') == '0.0.0-essai', f'{quoi} : manifeste de firmware ({st})')
            verifier(api('GET', '/me')[1].get('decipede') is not None, f'{quoi} : page proposée')

        jetons = []

        def creer(api, quoi, renouvele):
            st, js = api('POST', '/decipede/network', {})
            verifier(st == 200 and js.get('rotated') is renouvele, f'{quoi} ({st} {js.get("rotated")})')
            jetons.append((js.get('config_url') or '//').split('/')[-2])

        # 1
        def neuf(port, api):
            fermee(port, api)
            verifier(api('POST', '/users', {'username': 'operateur', 'password': MDP, 'role': 'operator'})[0] in (200, 201), 'compte opérateur')
            op = login(port, 'operateur', MDP, None)[1]['token']
            verifier(api('POST', '/decipede/network', {}, op)[1].get('code') != 'feature_disabled', 'opérateur : refusé pour son rôle')
            verifier(api('DELETE', '/decipede/network/jeton')[0] == 404, 'retrait sans jeton : 404')
            page(port, 'neuf')
        passage('hub neuf', None, neuf)
        q("DELETE FROM decipede_network")  # rien à effacer, sauf avec un hub qui aurait accepté la création

        # 2
        def allume(port, api):
            page(port, 'allume')
            creer(api, 'jeton créé', False)
            verifier(api('GET', '/me')[1].get('decipede') == {'creation': True}, 'compte : création permise')
            verifier(api('POST', '/bases', {'mountpoint': 'DCA1', 'origin': 'local'})[0] == 200, 'base créée')
            requete(port, 'GET', f'/api/v1/decipede/{jetons[-1]}/config.json?b={ID}')
            verifier([s['hardware_id'] for s in api('GET', '/decipede/seen')[1]] == [ID], 'station vue')
            verifier(api('PATCH', '/bases/DCA1', {'decipede_id': ID})[0] == 200, 'station associée')
            servie(port, api, jetons[-1], 'interrupteur allumé')
        passage('interrupteur allumé', 'on', allume)
        ligne = 'SELECT secret_hash, previous_hash, created_at, rotated_at FROM decipede_network'
        posee = q(ligne)

        # 3
        def existant(port, api):
            verifier(q(ligne) == posee and posee, 'jeton inchangé au démarrage')
            servie(port, api, jetons[0], 'jeton déjà créé, interrupteur éteint')
            verifier(api('GET', '/me')[1].get('decipede') == {'creation': False}, 'compte : page proposée, création fermée')
            creer(api, 'jeton renouvelé', True)
            servie(port, api, jetons[-1], 'jeton renouvelé')
            servie(port, api, jetons[0], 'ancien jeton, valable 48 h')
        passage('hub qui a déjà un jeton', None, existant)

        def redemarre(port, api):
            servie(port, api, jetons[-1], 'après redémarrage')
            op = login(port, 'operateur', MDP, None)[1]['token']
            verifier(api('DELETE', '/decipede/network/jeton', None, op)[0] == 403 and q('SELECT count(*) FROM decipede_network') == '1',
                     'opérateur : retrait refusé')
            releves = q('SELECT count(*) FROM telemetry')
            page(port, 'existant')
            verifier(q('SELECT count(*) FROM decipede_network') == '0', 'jeton retiré depuis la page')
            verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'decipede_network_removed' AND actor IS NOT NULL") == '1', 'retrait au journal')
            verifier(q("SELECT decipede_id FROM bases WHERE mountpoint = 'DCA1'") == ID and q('SELECT count(*) FROM telemetry') == releves,
                     'base, association et relevés gardés')
            verifier(requete(port, 'GET', f'/api/v1/decipede/{jetons[-1]}/config.json?b={ID}')[0] == 404, 'station plus servie')
            fermee(port, api)
        passage('hub qui a déjà un jeton, redémarré, puis retrait', 'off', redemarre)

        # 4 et 5
        passage('jeton retiré, redémarré', None, fermee)

        def rallume(port, api):
            creer(api, 'jeton de nouveau créé', False)
            servie(port, api, jetons[-1], 'interrupteur rallumé')
            verifier(api('DELETE', '/decipede/network/jeton')[0] == 200, 'jeton retiré par l\'API')
        passage('interrupteur rallumé', 'on', rallume)

        h = socle.Hub(binaire, base_url, DB, Path(d) / 'hub-refus', {'ADMIN_PASSWORD': MDP, 'HUB_DECIPEDE': 'peut-etre'})
        try:
            verifier(h.p.wait(30) != 0 and 'HUB_DECIPEDE : valeur inconnue (on ou off)' in h.texte(), 'autre valeur : démarrage refusé, raison donnée')
        except subprocess.TimeoutExpired:
            verifier(False, 'autre valeur : démarrage refusé')
        finally:
            h.arreter()
    echecs = ECHECS + socle.ECHECS
    print(f'Decipede, configuration par le hub : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
