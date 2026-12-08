#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Durée du journal de vbsd (src/routes_vbs_journal.c, src/vbs_journal.c, propre au hub C), de bout
en bout, avec la vraie purge du conteneur de vbsd (deploy/vbsd/journal.sh, lancée ici par sh).

Écrit en salle blanche : vbsd n'est ni lu ni lancé ; seuls les fichiers du journal (un par jour,
vbsd-AAAA-MM-JJ.log) sont créés ici. Le hub C (assainisseurs) démarre sur une base vide jetable,
sur 127.0.0.1. On vérifie :

  1. défaut : désactivé (AGENTS.md § 5, RGPD par défaut), 7 jours proposés, rappel de la politique
     de confidentialité, aucun fichier journal.conf (le conteneur ne garde alors rien), inventaire
     du dossier du journal (nombre, octets, plus ancien, ce qui dépasse), jamais le contenu ;
  2. droits : personnel pour lire, administrateur pour régler ; corps ou durée refusés, rien
     d'écrit (ni réglage, ni journal.conf, ni journal de modération) ;
  3. activer, 30 jours : journal.conf « jours=30 », journalisé (modération, avec le compte ; journal
     du hub, sans compte, avec le rappel de la politique de confidentialité), la purge du conteneur
     efface ce qui a plus de 30 jours, rien d'autre ;
  4. baisser à 2 jours : la purge efface ce qui dépasse ; le même réglage ne journalise rien ;
  5. désactiver : journal.conf « jours=0 », la purge efface tout, la durée choisie est gardée pour
     le jour où on le réactive ; réactiver sans durée reprend 2 jours ;
  6. démarrage : journal.conf effacé ou faux, le hub le remet d'accord avec le réglage ;
  7. valeur illisible en base : désactivé (défaut), signalé ;
  8. démarrage sans réglage, journal.conf qui dit autre chose : remis à « jours=0 » ;
  9. journal du hub sans rapport d'assainisseur, sans nom de compte.

  tools/base_jetable.sh python3 -I tools/essai_vbs_journal.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import datetime
import json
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
ECHECS = []
R = '/api/v1/vbs/journal/settings'
JOURNAL_SH = Path(__file__).resolve().parents[3] / 'deploy' / 'vbsd' / 'journal.sh'


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def jour(n):
    """Nom du fichier du journal d'il y a n jours (UTC)."""
    d = datetime.datetime.now(datetime.timezone.utc).date() - datetime.timedelta(days=n)
    return f'vbsd-{d.isoformat()}.log'


def purge_conteneur(journal, conf):
    """La purge du conteneur de vbsd, telle qu'entrypoint.sh la lance."""
    p = subprocess.run(['sh', '-c', '. "$1"; journal_purger "$2" "$(journal_jours "$3")"', 'purge',
                        str(JOURNAL_SH), str(journal), str(conf)], capture_output=True, text=True, timeout=30)
    return p.returncode, p.stdout.strip()


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vbsj')
    q = lambda sql: socle.psql(base_url, 'essai_vbsj', sql)  # noqa: E731
    journal = racine / 'journal'
    journal.mkdir()
    ages = [0, 1, 2, 3, 29, 30, 31, 200]
    for n in ages:
        (journal / jour(n)).write_text('2026-12-13 10:00:01 vbsd client 10.0.0.2#7: 47.1234 -1.5123\n')
    (journal / 'autre.txt').write_text('pas un fichier du journal\n')
    conf = racine / 'hub' / 'vbs' / 'journal.conf'
    env = {'ADMIN_PASSWORD': ADMIN, 'VBS_JOURNAL_DIR': str(journal)}
    h = socle.Hub(binaire, base_url, 'essai_vbsj', racine / 'hub', env)
    h2 = None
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
        taille = (journal / jour(0)).stat().st_size

        print('== 1. défaut')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js and js['enabled'] is False and js['days'] == 7 and js['kept_days'] == 0
                 and js['origin'] == 'defaut' and js['default_days'] == 0 and js['proposed_days'] == 7
                 and js['max_days'] == 182 and js['setting_unreadable'] is False,
                 'défaut : désactivé (7 jours proposés), jamais réglé', json.dumps(js))
        verifier(js and 'politique de confidentialité' in (js.get('privacy_reminder') or ''),
                 'rappel : à indiquer dans la politique de confidentialité', json.dumps(js))
        verifier(js and js['conf_file'] == {'present': False, 'kept_days': None} and js['conf_in_sync'] is True
                 and 'désactivé' in (js.get('conf_file_reason') or ''),
                 'défaut : journal.conf absent, rien de gardé', json.dumps(js))
        verifier(not conf.exists(), 'défaut : le hub n\'écrit pas journal.conf sans réglage')
        jr = (js or {}).get('journal') or {}
        verifier(jr.get('files') == len(ages) and jr.get('bytes') == taille * len(ages)
                 and jr.get('oldest') == jour(200)[5:15] and jr.get('newest') == jour(0)[5:15]
                 and jr.get('beyond_setting') == len(ages) and js['journal_reason'] is None,
                 'inventaire : nombre, octets, dates, tous effaçables (désactivé)', json.dumps(js))
        verifier('47.1234' not in json.dumps(js), 'jamais le contenu du journal dans la réponse')

        print('== 2. droits')
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True, 'days': 3}, jeton=op)
        verifier(st == 403, 'opérateur : réglage refusé (403)', f'{st}')
        for corps, quoi in (({'enabled': True, 'days': 0}, '0 jour'), ({'enabled': True, 'days': 183}, '183 jours'),
                            ({'enabled': True, 'days': '7'}, 'durée en texte'), ({'days': 7}, 'enabled absent'),
                            ({'enabled': True, 'days': 7, 'autre': 1}, 'champ inconnu'),
                            ({'enabled': True, 'days': 7.5}, 'durée non entière')):
            st, _ = requete(h.port, 'PUT', R, corps, jeton=admin)
            verifier(st == 400, f'{quoi} : refusé (400)', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'vbs:journal'") == '0'
                 and not conf.exists()
                 and q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_journal_settings'") == '0',
                 'refus : ni réglage, ni journal.conf, ni journal de modération')

        print('== 3. 30 jours')
        st, js = requete(h.port, 'PUT', R, {'enabled': True, 'days': 30}, jeton=admin)
        verifier(st == 200 and js and js['days'] == 30 and js['kept_days'] == 30 and js['origin'] == 'reglage'
                 and js['conf_in_sync'] is True and js['conf_file'] == {'present': True, 'kept_days': 30},
                 'réglé à 30 jours', json.dumps(js))
        verifier(conf.read_text() == 'jours=30\n' and (conf.stat().st_mode & 0o777) == 0o644,
                 'journal.conf : « jours=30 », 0644')
        lignes = q("SELECT a.username || '|' || m.target || '|' || m.details::text FROM moderation_log m "
                   "JOIN users a ON a.id = m.actor WHERE m.action = 'vbs_journal_settings'").splitlines()
        verifier(len(lignes) == 1 and lignes[0].startswith('admin|vbs:journal|')
                 and json.loads(lignes[0].split('|', 2)[2]) == {'enabled': True, 'days': 30, 'kept_days': 30,
                                                                'previous_kept_days': 0,
                                                                'previous_origin': 'defaut'},
                 'journalisé (journal de modération, avec le compte)', str(lignes))
        verifier(js['journal']['beyond_setting'] == 3, 'inventaire : 3 fichiers au-delà de 30 jours',
                 json.dumps(js['journal']))
        rc, out = purge_conteneur(journal, conf)
        verifier(rc == 0 and out == '3', 'purge du conteneur : 3 fichiers effacés', f'{rc} {out}')
        reste = sorted(p.name for p in journal.iterdir())
        verifier(reste == sorted([jour(n) for n in (0, 1, 2, 3, 29)] + ['autre.txt']),
                 'gardés : moins de 30 jours (jour en cours compris) et l\'autre fichier', str(reste))

        print('== 4. 2 jours')
        st, js = requete(h.port, 'PUT', R, {'enabled': True, 'days': 2}, jeton=admin)
        verifier(st == 200 and conf.read_text() == 'jours=2\n', 'réglé à 2 jours, journal.conf « jours=2 »')
        rc, out = purge_conteneur(journal, conf)
        verifier(rc == 0 and out == '3', 'purge : 3 fichiers effacés', f'{rc} {out}')
        reste = sorted(p.name for p in journal.iterdir())
        verifier(reste == sorted([jour(0), jour(1), 'autre.txt']), 'gardés : aujourd\'hui et hier', str(reste))
        st, js = requete(h.port, 'PUT', R, {'enabled': True, 'days': 2}, jeton=admin)
        verifier(st == 200 and q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_journal_settings'") == '2',
                 'même réglage : pas de nouvelle ligne au journal de modération')

        print('== 5. désactivé')
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is False and js['days'] == 2 and js['kept_days'] == 0
                 and conf.read_text() == 'jours=0\n', 'désactivé : journal.conf « jours=0 », durée gardée',
                 json.dumps(js))
        rc, out = purge_conteneur(journal, conf)
        verifier(rc == 0 and out == '2' and sorted(p.name for p in journal.iterdir()) == ['autre.txt'],
                 'désactivé : la purge efface tout le journal', f'{rc} {out}')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js['journal']['files'] == 0 and js['journal']['oldest'] is None,
                 'inventaire : plus aucun fichier', json.dumps(js))
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and js['days'] == 2 and conf.read_text() == 'jours=2\n',
                 'réactivé sans durée : 2 jours repris', json.dumps(js))
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'vbs_journal_settings'") == '5',
                 'chaque changement journalisé (5 lignes)')
    finally:
        rc = h.arreter()
    verifier(rc == 0, 'arrêt propre', f'code {rc}')
    textes = [h.texte()]

    print('== 6. démarrage')
    conf.write_text('jours=182\n')
    h2 = socle.Hub(binaire, base_url, 'essai_vbsj', racine / 'hub', env)
    try:
        verifier(h2.attendre(), 'le hub redémarre')
        verifier(conf.read_text() == 'jours=0\n', 'journal.conf faux : remis à « jours=0 » au démarrage',
                 conf.read_text())
        st, js = requete(h2.port, 'POST', '/api/v1/auth/login', {'username': 'admin', 'password': ADMIN})
        admin = js['token'] if js else ''
        print('== 7. valeur illisible')
        q("UPDATE settings SET value = '{\"enabled\": true, \"days\": 999}' WHERE key = 'vbs:journal'")
        st, js = requete(h2.port, 'GET', R, jeton=admin)
        verifier(st == 200 and js['setting_unreadable'] is True and js['enabled'] is False and js['kept_days'] == 0
                 and js['origin'] == 'defaut' and js['conf_in_sync'] is True,
                 'valeur illisible : désactivé (défaut), signalé, fichier d\'accord (jours=0)', json.dumps(js))
    finally:
        rc = h2.arreter()
    verifier(rc == 0, 'arrêt propre (2)', f'code {rc}')
    textes.append(h2.texte())

    print('== 8. démarrage sans réglage')
    q("DELETE FROM settings WHERE key = 'vbs:journal'")
    conf.write_text('jours=182\n')
    h3 = socle.Hub(binaire, base_url, 'essai_vbsj', racine / 'hub', env)
    try:
        verifier(h3.attendre(), 'le hub redémarre (3)')
        verifier(conf.read_text() == 'jours=0\n', 'sans réglage, journal.conf « jours=182 » remis à « jours=0 »',
                 conf.read_text())
    finally:
        rc = h3.arreter()
    verifier(rc == 0, 'arrêt propre (3)', f'code {rc}')
    textes.append(h3.texte())
    verifier('journal.conf remis à 0 jour(s) (désactivé par défaut)' in textes[2],
             'journal : remise à zéro du démarrage notée')

    print('== 9. journal du hub')
    texte = '\n'.join(textes)
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(texte, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier('journal de vbsd : activé dans le back-office, gardé 30 jour(s) ; rappel' in texte
             and 'à indiquer dans la politique de confidentialité' in texte,
             'journal : activation notée, avec le rappel de la politique de confidentialité')
    verifier('journal de vbsd : durée réglée à 2 jour(s) dans le back-office (avant : 30)' in texte,
             'journal : durée notée')
    verifier('journal de vbsd : désactivé dans le back-office' in texte, 'journal : désactivation notée')
    verifier('journal.conf remis à 0 jour(s) (réglage du back-office)' in textes[1],
             'journal : remise d\'accord du démarrage notée')
    verifier('journal.conf non écrit' not in texte, 'journal : aucun échec d\'écriture')
    verifier('essai-operateur' not in texte and ADMIN not in texte and MDP not in texte and '47.1234' not in texte,
             'journal : ni nom de compte, ni mot de passe, ni contenu du journal de vbsd')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (compilé avec les assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-vbs-journal-'))
    os.chmod(racine, 0o755)
    try:
        jouer(Path(args.c).resolve(), base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_vbs_journal : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
