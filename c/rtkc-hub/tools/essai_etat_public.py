#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Page d'état publique des points de montage (src/routes_etat_public.c, src/etat_public.c,
propre au hub C), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec des bases, des
mesures du contrôle qualité, des sessions de rovers (adresses IP) et des comptes écrits à la main.
On vérifie :

  1. éteinte par défaut : GET /points-de-montage répond 404 sans corps, comme une adresse inconnue (et comme le
     hub Rust) ; le réglage dit « éteint, valeur par défaut » ;
  2. droits : personnel pour lire le réglage, administrateur pour le changer ; corps refusés ;
     rien n'est écrit par un refus ;
  3. accord des propriétaires (décision du 15/12/2026) : éteint par défaut ; donné par le
     propriétaire de la base seul (ni l'administrateur à sa place, ni un autre compte), retiré par
     le propriétaire ou un administrateur ; journalisé ; refus sans écriture ;
     allumée (journal de modération) : SEULEMENT les bases de la table des sources (origine locale,
     état validation, active ou dégradée) avec l'accord de leur propriétaire ; une base sans accord
     n'est ni nommée ni comptée ; en ligne ou hors ligne, âge, débit, types de messages,
     constellations, position ARRONDIE à la grille d'environ 1 km (jamais la position exacte) ;
  4. aucune donnée personnelle : ni adresse IP, ni rover, ni compte, ni identifiant ou mot de passe
     de source, ni courriel ;
  5. en-têtes : politique de sécurité de contenu BLOQUANTE (même en mode « rapport » du hub), sans
     script ; type, cache public de 30 s ; protections du navigateur ;
  6. langue : ?lang=en en anglais, es, de, it (à faire relire) ; /i18n/{es,de,it}.json ; sans ?lang=, la
     langue préférée du navigateur (Accept-Language) ; sans choix ou langue inconnue : français ;
  7. cache : une base ajoutée n'apparaît pas avant le recalcul ; un changement du réglage le force ;
     accord retiré par le hub : absente tout de suite ; retiré en base hors du hub : absente au
     calcul suivant du cache (au plus 30 s) ;
  8. limite de débit : au-delà de 50 demandes par seconde, 429 avec Retry-After, puis de nouveau
     servie la seconde suivante ;
  9. éteinte de nouveau : 404 tout de suite (journal de modération) ; valeur illisible : éteinte,
     signalée ;
 10. journal du hub : aucun rapport d'assainisseur, aucune adresse ni aucun compte des visiteurs (au
     niveau debug, seule la ligne « GET /points-de-montage -> 200 » du serveur, commune à toutes les requêtes).

  tools/base_jetable.sh python3 -I tools/essai_etat_public.py --c build/mh-backoffice-san

Code de sortie : 0 si tout passe. Rien ne sort de la machine ; les mots de passe sont factices.
"""
import argparse
import json
import re
import shutil
import socket
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0007'
R = '/api/v1/public-status/settings'
A = '/api/v1/public-status/consent'
ECHECS = []
# Données personnelles écrites dans la base : aucune ne doit paraître sur la page.
SECRETS = ['203.0.113.77', '198.51.100.23', 'proprietaire-confidentiel', 'courriel@exemple.invalid',
           'utilisateur-source-secret', 'MotDePasseSourceFactice', 'rover-de-jean', 'NTRIP RoverSecret/1.0',
           'essai-lecteur', 'essai-operateur', 'admin', 'autre-proprietaire', 'SANSACC8', 'ORPHELIN9']


def verifier(cond, quoi, detail=''):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi + (f' : {detail}' if detail and not cond else ''))
    if not cond:
        ECHECS.append(quoi)


def brut(port, chemin, methode='GET', langues=None):
    """(statut, en-têtes en minuscules, corps texte) ; langues : en-tête Accept-Language, ou rien."""
    tete = f'{methode} {chemin} HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n'
    if langues is not None:
        tete += f'Accept-Language: {langues}\r\n'
    tete += '\r\n'
    with socket.create_connection(('127.0.0.1', port), timeout=30) as s:
        s.sendall(tete.encode())
        recu = b''
        while True:
            c = s.recv(65536)
            if not c:
                break
            recu += c
    tete, _, corps = recu.partition(b'\r\n\r\n')
    lignes = tete.decode('latin-1').split('\r\n')
    m = re.match(r'HTTP/1\.[01] (\d{3})', lignes[0])
    ent = {}
    for l in lignes[1:]:
        k, _, v = l.partition(':')
        ent.setdefault(k.strip().lower(), v.strip())
    return (int(m.group(1)) if m else 0), ent, corps.decode('utf-8', errors='replace')


def ligne(page, mp):
    m = re.search(r'<tr><td class="mono">' + re.escape(mp) + r'</td>(.*?)</tr>', page)
    return m.group(1) if m else None


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_etat')
    q = lambda sql: socle.psql(base_url, 'essai_etat', sql)  # noqa: E731
    # Mode « rapport seulement » du hub (défaut) : la page doit tout de même être bloquante.
    h = socle.Hub(binaire, base_url, 'essai_etat', racine / 'hub', {'ADMIN_PASSWORD': ADMIN})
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
        for nom in ('proprietaire-confidentiel', 'autre-proprietaire'):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': 'owner'},
                            jeton=admin)
            verifier(st in (200, 201), f'compte {nom} créé')
            st, js = requete(h.port, 'POST', '/api/v1/auth/login', {'username': nom, 'password': MDP})
            jetons[nom] = js['token'] if js else ''
        pj, autre = jetons['proprietaire-confidentiel'], jetons['autre-proprietaire']
        q("UPDATE users SET email = 'courriel@exemple.invalid' WHERE username = 'proprietaire-confidentiel'")
        proprio = q("SELECT id FROM users WHERE username = 'proprietaire-confidentiel'")
        autre_id = q("SELECT id FROM users WHERE username = 'autre-proprietaire'")
        q("INSERT INTO bases (mountpoint, origin, state, owner_id, identifier, country, network, lat, lon, str_line,"
          " source_user, source_password, last_seen_at) VALUES"
          f" ('ACTIVE1', 'local', 'active', {proprio}, 'Valence', 'FRA', '', 44.93001, 4.89004, NULL,"
          "  'utilisateur-source-secret', 'MotDePasseSourceFactice', now() - interval '5 seconds'),"
          f" ('LIGNE2', 'local', 'validation', {proprio}, 'ignoré', 'FRA', '', 1, 2,"
          "  'STR;LIGNE2;Lyon <b>gras</b>;RTCM 3.3;1005(10);2;GPS;RES;FRA;45.76;4.84;0;0;x;none;B;N;;',"
          "  NULL, NULL, now() - interval '3 hours'),"
          f" ('DEGRADE3', 'local', 'degraded', {proprio}, 'Sans position', 'BEL', 'R', NULL, NULL, NULL, NULL, NULL, NULL),"
          f" ('SANSACC8', 'local', 'active', {autre_id}, 'Sans accord', 'FRA', '', 43.5, 3.9, NULL, NULL, NULL, now()),"
          " ('ORPHELIN9', 'local', 'active', NULL, 'Sans propriétaire', 'FRA', '', 43.6, 3.8, NULL, NULL, NULL, now()),"
          f" ('QUARANT4', 'local', 'quarantine', {proprio}, 'cachée', 'FRA', '', 1, 1, NULL, NULL, NULL, now()),"
          " ('ARCHIVE5', 'local', 'archived', NULL, 'cachée', 'FRA', '', 1, 1, NULL, NULL, NULL, now()),"
          " ('PROXY6', 'proxy', 'active', NULL, 'cachée', 'FRA', '', 1, 1, NULL, NULL, NULL, now())")
        q("INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, msg_counts, sats, bands,"
          " has_1005, has_1033, has_1230, has_eph, score) VALUES"
          " ('ACTIVE1', now() - interval '20 seconds', 10, 4000, 10, 0, 10,"
          "  '{\"1005\": 1, \"1077\": 10, \"1127\": 10, \"1230\": 1}', '{\"G\": 11, \"C\": 9, \"E\": 0}', '{}',"
          "  true, false, true, false, 90),"
          " ('ACTIVE1', now() - interval '2 hours', 10, 999999, 10, 0, 10, '{\"1019\": 1}', '{\"R\": 5}', '{}',"
          "  true, false, true, false, 90),"
          " ('LIGNE2', now() - interval '3 hours', 10, 1000, 10, 0, 10, '{\"1074\": 1}', '{\"G\": 3}', '{}',"
          "  true, false, true, false, 90)")
        # Rovers connectés, avec adresse, agent et position : rien ne doit paraître sur la page.
        q("INSERT INTO sessions (caster_id, kind, mountpoint, ip, port, user_agent, started_at, last_seen_at, lat, lon)"
          " VALUES (9301, 'client', 'ACTIVE1', '203.0.113.77', 40000, 'NTRIP RoverSecret/1.0', now(), now(), 44.9, 4.8),"
          " (9302, 'client', 'LIGNE2', '198.51.100.23', 40001, 'rover-de-jean', now(), now(), 45.7, 4.8)")

        print('== 1. éteinte par défaut')
        st, ent, corps = brut(h.port, '/points-de-montage')
        verifier(st == 404 and corps == '', 'GET /points-de-montage : 404 sans corps', f'{st} {corps[:80]}')
        st, ent, corps = brut(h.port, '/points-de-montage?lang=en')
        verifier(st == 404, 'GET /points-de-montage?lang=en : 404', f'{st}')
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js == {'enabled': False, 'origin': 'defaut', 'default_enabled': False,
                                      'setting_unreadable': False, 'path': '/points-de-montage', 'languages': ['fr', 'en', 'es', 'de', 'it'],
                                      'cache_s': 30, 'per_second': 50},
                 'réglage : éteint, valeur par défaut', json.dumps(js))

        print('== 2. droits')
        st, _ = requete(h.port, 'GET', R)
        verifier(st == 401, 'sans compte : 401', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=op)
        verifier(st == 403, 'opérateur : réglage refusé (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', R, {'enabled': True}, jeton=lect)
        verifier(st == 403, 'lecteur : réglage refusé (403)', f'{st}')
        for corps_ in ({'enabled': True, 'autre': 1}, {'enabled': 1}, {}, ['enabled']):
            st, _ = requete(h.port, 'PUT', R, corps_, jeton=admin)
            verifier(st in (400, 422), f'corps refusé : {json.dumps(corps_)}', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'etat_public'") == '0', 'aucun réglage écrit par les refus')
        st, _, _ = brut(h.port, '/points-de-montage')
        verifier(st == 404, 'toujours éteinte après les refus', f'{st}')

        print('== 3. accord des propriétaires')
        st, js = requete(h.port, 'GET', A, jeton=pj)
        verifier(st == 200 and js == {'grid_m': 1000, 'bases': [
            {'mountpoint': m, 'enabled': False, 'mine': True} for m in ('ACTIVE1', 'DEGRADE3', 'LIGNE2', 'QUARANT4')]},
            'propriétaire : ses bases, sans accord par défaut', json.dumps(js))
        st, js = requete(h.port, 'GET', A, jeton=autre)
        verifier(st == 200 and [b['mountpoint'] for b in js['bases']] == ['SANSACC8'], 'autre propriétaire : sa base seule',
                 json.dumps(js))
        st, _ = requete(h.port, 'GET', A)
        verifier(st == 401, 'accord sans compte : 401', f'{st}')
        for qui, jet in (('administrateur', admin), ('opérateur', op), ('lecteur', lect), ('autre propriétaire', autre)):
            st, _ = requete(h.port, 'PUT', A, {'mountpoint': 'ACTIVE1', 'enabled': True}, jeton=jet)
            verifier(st == 403, f'{qui} : ne donne pas l\'accord à la place du propriétaire (403)', f'{st}')
        st, _ = requete(h.port, 'PUT', A, {'mountpoint': 'ORPHELIN9', 'enabled': True}, jeton=admin)
        verifier(st == 403, 'base sans propriétaire : aucun accord possible (403)', f'{st}')
        for mp in ('INCONNUE', 'PROXY6', 'ARCHIVE5', 'a b', ''):
            st, _ = requete(h.port, 'PUT', A, {'mountpoint': mp, 'enabled': True}, jeton=pj)
            verifier(st == 404, f'accord pour {mp!r} : 404', f'{st}')
        for corps_ in ({'mountpoint': 'ACTIVE1', 'enabled': True, 'x': 1}, {'mountpoint': 'ACTIVE1'},
                       {'mountpoint': 'ACTIVE1', 'enabled': 'oui'}, {'enabled': True}):
            st, _ = requete(h.port, 'PUT', A, corps_, jeton=pj)
            verifier(st in (400, 422), f'corps d\'accord refusé : {json.dumps(corps_)}', f'{st}')
        verifier(q("SELECT count(*) FROM settings WHERE key LIKE 'etat_public.accord.%'") == '0',
                 'aucun accord écrit par les refus')
        for mp in ('ACTIVE1', 'LIGNE2', 'DEGRADE3', 'QUARANT4'):
            st, js = requete(h.port, 'PUT', A, {'mountpoint': mp, 'enabled': True}, jeton=pj)
            verifier(st == 200 and js == {'mountpoint': mp, 'enabled': True}, f'propriétaire : accord donné pour {mp}',
                     f'{st} {json.dumps(js)}')
        st, _ = requete(h.port, 'PUT', A, {'mountpoint': 'ACTIVE1', 'enabled': True}, jeton=pj)
        verifier(st == 200, 'accord redonné : sans effet', f'{st}')
        verifier(q("SELECT string_agg(target, ',' ORDER BY target) FROM moderation_log"
                   " WHERE action = 'public_status_consent_on'") == 'ACTIVE1,DEGRADE3,LIGNE2,QUARANT4',
                 'accords journalisés une fois chacun (journal de modération, point de montage)')
        st, js = requete(h.port, 'GET', A, jeton=admin)
        verifier(st == 200 and {b['mountpoint']: b['enabled'] for b in js['bases']} == {
            'ACTIVE1': True, 'DEGRADE3': True, 'LIGNE2': True, 'QUARANT4': True, 'SANSACC8': False, 'ORPHELIN9': False},
            'administrateur : toutes les bases locales et leur accord', json.dumps(js))

        print('== 3 bis. allumée')
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is True and js['origin'] == 'reglage', 'réglage allumé',
                 json.dumps(js))
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'public_status_on'") == '1',
                 'allumage journalisé (journal de modération)')
        st, ent, page = brut(h.port, '/points-de-montage')
        verifier(st == 200, 'GET /points-de-montage : 200', f'{st}')
        verifier(page.startswith('<!DOCTYPE html>\n<html lang="fr">'), 'page en français par défaut')
        verifier('<strong>1 / 3</strong> en ligne' in page, '1 base en ligne sur 3', page[:600])
        for mp in ('QUARANT4', 'ARCHIVE5', 'PROXY6'):
            verifier(mp not in page, f'{mp} absente (hors de la table des sources)')
        for mp, nom in (('SANSACC8', 'Sans accord'), ('ORPHELIN9', 'Sans propriétaire')):
            verifier(mp not in page and nom not in page, f'{mp} absente : pas d\'accord du propriétaire (ni nom ni compte)')
        a = ligne(page, 'ACTIVE1') or ''
        verifier('<td>Valence</td><td>FRA</td><td><span class="on">en ligne</span></td>' in a, 'ACTIVE1 en ligne', a)
        verifier(re.search(r'<td>[5-9] s</td>', a) is not None, 'ACTIVE1 : âge en secondes', a)
        verifier('<td>3,2 kbit/s</td>' in a, 'ACTIVE1 : débit de la dernière mesure (4000 o en 10 s)', a)
        verifier('<td class="mono">1005 1077 1127 1230</td>' in a, 'ACTIVE1 : types de messages', a)
        verifier('<td>GPS 11 · BeiDou 9</td>' in a, 'ACTIVE1 : constellations (Galileo à 0 écarté)', a)
        verifier('1019' not in a and 'GLONASS' not in a, 'ACTIVE1 : mesure de plus d\'une heure écartée', a)
        verifier('<td class="mono">44.9335 / 4.8854</td>' in a, 'ACTIVE1 : position arrondie au nœud de la grille de 1 km', a)
        verifier('44.93' + '00' not in page and '4.8900' not in page and '44.93001' not in page,
                 'ACTIVE1 : jamais la position exacte ni celle de la table des sources')
        b = ligne(page, 'LIGNE2') or ''
        verifier('<td>Lyon &lt;b&gt;gras&lt;/b&gt;</td>' in b and '<b>' not in b, 'LIGNE2 : identifiant de la ligne STR, échappé', b)
        verifier('<span class="off">hors ligne</span></td><td>3 h</td>' in b, 'LIGNE2 : hors ligne depuis 3 h', b)
        verifier('<td>—</td><td class="mono">—</td><td>—</td>' in b, 'LIGNE2 : pas de mesure dans l\'heure', b)
        verifier('<td class="mono">45.7600 / 4.8414</td>' in b and '4.84<' not in b,
                 'LIGNE2 : position de sa ligne STR, arrondie à la grille', b)
        c = ligne(page, 'DEGRADE3') or ''
        verifier('<td>Sans position</td><td>BEL</td>' in c and '<td>jamais</td>' in c, 'DEGRADE3 : jamais vue', c)
        verifier(c.endswith('<td class="mono">—</td>'), 'DEGRADE3 : sans position, aucune (pas de 0 / 0)', c)
        sources = q("SELECT string_agg(mountpoint, ',' ORDER BY mountpoint) FROM bases WHERE origin = 'local'"
                    " AND state IN ('validation', 'active', 'degraded') AND EXISTS (SELECT 1 FROM settings"
                    " WHERE key = 'etat_public.accord.' || mountpoint)")
        verifier(sources == 'ACTIVE1,DEGRADE3,LIGNE2'
                 and re.findall(r'<tr><td class="mono">([^<]+)</td>', page) == sources.split(','),
                 'bases de la table des sources avec accord, dans l\'ordre', sources)

        print('== 4. aucune donnée personnelle')
        for s in SECRETS:
            verifier(s not in page, f'« {s} » absent de la page')
        verifier(not re.search(r'\b\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}\b', page), 'aucune adresse IPv4 sur la page')

        print('== 5. en-têtes')
        pol = ent.get('content-security-policy', '')
        verifier(pol.startswith("default-src 'none'") and 'content-security-policy-report-only' not in ent,
                 'politique bloquante, même en mode « rapport » du hub', json.dumps(ent))
        verifier('script-src' not in pol.replace('script-src-attr', '') and "script-src-attr 'none'" in pol,
                 'aucun script permis', pol)
        verifier("style-src-elem 'sha256-" in pol and "style-src-attr 'none'" in pol and 'unsafe' not in pol,
                 'style : le seul bloc, par son empreinte ; aucun « unsafe »', pol)
        verifier("frame-ancestors 'none'" in pol and "form-action 'none'" in pol, 'ni cadre ni formulaire', pol)
        verifier(ent.get('content-type') == 'text/html; charset=utf-8', 'type HTML', ent.get('content-type', ''))
        verifier(ent.get('cache-control') == 'public, max-age=30', 'cache public de 30 s', ent.get('cache-control', ''))
        verifier(ent.get('x-frame-options') == 'DENY' and ent.get('x-content-type-options') == 'nosniff'
                 and ent.get('referrer-policy') == 'no-referrer', 'protections du navigateur', json.dumps(ent))
        verifier('set-cookie' not in ent, 'aucun cookie')
        st, ent2, _ = brut(h.port, '/points-de-montage', 'POST')
        verifier(st == 405, 'POST /points-de-montage : 405', f'{st}')

        print('== 6. langue')
        st, ent, en = brut(h.port, '/points-de-montage?lang=en')
        verifier(st == 200 and en.startswith('<!DOCTYPE html>\n<html lang="en">') and '<h1>Mountpoint status</h1>' in en
                 and '<strong>1 / 3</strong> online' in en and '<td>3.2 kbit/s</td>' in en, 'lang=en : anglais', en[:400])
        verifier(ent.get('content-security-policy', '').startswith("default-src 'none'"), 'lang=en : même politique')
        for v, titre in (('es', 'Estado de los puntos de montaje'), ('de', 'Status der Mountpoints'),
                         ('it', 'Stato dei mountpoint')):
            st, _, p = brut(h.port, '/points-de-montage?lang=' + v)
            verifier(st == 200 and p.startswith(f'<!DOCTYPE html>\n<html lang="{v}">') and f'<h1>{titre}</h1>' in p
                     and '<td>3,2 kbit/s</td>' in p, f'lang={v} : {titre}', p[:300])
        # Dictionnaires de l'interface (écran de connexion) : es, de, it servis par le hub C seul.
        for v in ('es', 'de', 'it'):
            st, ent, p = brut(h.port, f'/i18n/{v}.json')
            ok = st == 200 and ent.get('content-type', '').startswith('application/json')
            try:
                ok = ok and 'Se connecter' in json.loads(p)
            except ValueError:
                ok = False
            verifier(ok, f'/i18n/{v}.json servi (JSON, écran de connexion)', f'{st}')
        for v in ('fr', 'pt', 'ES'):
            st, _, _ = brut(h.port, f'/i18n/{v}.json')
            verifier(st == 404, f'/i18n/{v}.json : 404', f'{st}')
        for v in ('xx', 'EN', 'en-GB', '', 'fr', 'ES', 'de-CH', 'pt'):
            st, _, p = brut(h.port, '/points-de-montage?lang=' + v)
            verifier(st == 200 and p.startswith('<!DOCTYPE html>\n<html lang="fr">'), f'lang={v!r} : français', f'{st}')
        # Sans ?lang= : la langue préférée du navigateur (recette de l'interface Vigie : la page restait
        # en français quand l'anglais était demandé) ; ?lang= l'emporte toujours.
        for langues, chemin, attendu in (('en-GB,en;q=0.9', '/points-de-montage', 'en'),
                                         ('de-CH, de;q=0.9, en;q=0.8', '/points-de-montage', 'de'),
                                         ('pt-BR, it;q=0.3, es;q=0.2', '/points-de-montage', 'it'),
                                         ('pt-BR', '/points-de-montage', 'fr'), (None, '/points-de-montage', 'fr'),
                                         ('en;q=0, es', '/points-de-montage', 'es'),
                                         ('en-GB', '/points-de-montage?lang=fr', 'fr'),
                                         ('fr-FR', '/points-de-montage?lang=en', 'en')):
            st, ent, p = brut(h.port, chemin, langues=langues)
            verifier(st == 200 and p.startswith(f'<!DOCTYPE html>\n<html lang="{attendu}">')
                     and ent.get('content-language') == attendu and ent.get('vary') == 'Accept-Language',
                     f'{chemin}, Accept-Language {langues!r} : {attendu}', f'{st} {ent.get("content-language")}')
        verifier('<a href="/points-de-montage?lang=fr" hreflang="fr" lang="fr">Français</a>' in en,
                 'lien « Français » avec ?lang=fr (sinon un navigateur anglais ne pourrait pas revenir au français)')

        print('== 7. cache')
        q("INSERT INTO bases (mountpoint, origin, state, owner_id, identifier, country, lat, lon, last_seen_at)"
          f" VALUES ('NOUVELLE7', 'local', 'active', {proprio}, 'Nouvelle', 'FRA', 43.1, 5.2, now())")
        st, _ = requete(h.port, 'PUT', A, {'mountpoint': 'NOUVELLE7', 'enabled': True}, jeton=pj)
        verifier(st == 200, 'accord donné pour NOUVELLE7', f'{st}')
        st, _, p = brut(h.port, '/points-de-montage')
        verifier(st == 200 and 'NOUVELLE7' in p and '<strong>2 / 4</strong>' in p, 'accord donné : présente tout de suite',
                 p[:500])
        q("INSERT INTO bases (mountpoint, origin, state, owner_id, identifier, country, lat, lon, last_seen_at)"
          f" VALUES ('HORSHUB10', 'local', 'active', {proprio}, 'Hors hub', 'FRA', 43.2, 5.3, now())")
        q("INSERT INTO settings (key, value) VALUES ('etat_public.accord.HORSHUB10', '{\"enabled\": true}')")
        st, _, p = brut(h.port, '/points-de-montage')
        verifier(st == 200 and 'HORSHUB10' not in p, 'base ajoutée : pas avant le recalcul (cache de 30 s)')
        st, js = requete(h.port, 'PUT', R, {'enabled': True}, jeton=admin)
        verifier(st == 200, 'réglage réenregistré', f'{st}')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'public_status_on'") == '1',
                 'réglage inchangé : pas de nouvelle ligne au journal de modération')
        st, _, p = brut(h.port, '/points-de-montage')
        verifier(st == 200 and 'HORSHUB10' in p and '<strong>3 / 5</strong>' in p, 'recalcul après le réglage', p[:500])
        verifier('<td class="mono">43.1010 / 5.2042</td>' in (ligne(p, 'NOUVELLE7') or ''), 'NOUVELLE7 : position arrondie',
                 ligne(p, 'NOUVELLE7') or '')

        print('== 7 bis. accord retiré')
        st, js = requete(h.port, 'PUT', A, {'mountpoint': 'NOUVELLE7', 'enabled': False}, jeton=pj)
        verifier(st == 200 and js == {'mountpoint': 'NOUVELLE7', 'enabled': False}, 'propriétaire : accord retiré',
                 json.dumps(js))
        st, _, p = brut(h.port, '/points-de-montage')
        verifier(st == 200 and 'NOUVELLE7' not in p and 'Nouvelle' not in p and '<strong>2 / 4</strong>' in p,
                 'accord retiré : absente (ni nom ni compte) au calcul suivant, fait tout de suite', p[:500])
        st, _ = requete(h.port, 'PUT', A, {'mountpoint': 'LIGNE2', 'enabled': False}, jeton=admin)
        verifier(st == 200, 'administrateur : accord retiré pour LIGNE2', f'{st}')
        st, _, p = brut(h.port, '/points-de-montage')
        verifier('LIGNE2' not in p and '<strong>2 / 3</strong>' in p, 'LIGNE2 absente', p[:500])
        st, _ = requete(h.port, 'PUT', A, {'mountpoint': 'LIGNE2', 'enabled': True}, jeton=admin)
        verifier(st == 403, 'administrateur : ne redonne pas l\'accord (403)', f'{st}')
        verifier(q("SELECT string_agg(target, ',' ORDER BY target) FROM moderation_log"
                   " WHERE action = 'public_status_consent_off'") == 'LIGNE2,NOUVELLE7', 'retraits journalisés')
        verifier(q("SELECT count(*) FROM settings WHERE key IN ('etat_public.accord.LIGNE2', 'etat_public.accord.NOUVELLE7')")
                 == '0', 'accord retiré : effacé de la base')
        q("DELETE FROM settings WHERE key = 'etat_public.accord.HORSHUB10'")
        st, _, p = brut(h.port, '/points-de-montage')
        verifier('HORSHUB10' in p, 'accord effacé hors du hub : encore là jusqu\'au calcul suivant')
        time.sleep(31)
        st, _, p = brut(h.port, '/points-de-montage')
        verifier(st == 200 and 'HORSHUB10' not in p and '<strong>1 / 2</strong>' in p,
                 'accord effacé hors du hub : absente au calcul suivant du cache (30 s)', p[:500])

        print('== 8. limite de débit')
        time.sleep(1.05 - (time.time() % 1.0))  # début d'une seconde
        res = []
        verrou = threading.Lock()

        def tir():
            try:
                r = brut(h.port, '/points-de-montage')
            except OSError:
                r = (0, {}, '')
            with verrou:
                res.append(r)

        fils = [threading.Thread(target=tir) for _ in range(140)]
        for f in fils:
            f.start()
        for f in fils:
            f.join()
        n200 = sum(1 for r in res if r[0] == 200)
        trop = [r for r in res if r[0] == 429]
        verifier(trop and n200 and n200 <= 100, f'140 demandes d\'un coup : {n200} servies, {len(trop)} refusées (429)',
                 f'{[r[0] for r in res]}')
        verifier(all(r[1].get('retry-after') == '1' and r[1].get('cache-control') == 'no-store' for r in trop),
                 '429 avec Retry-After: 1 et sans cache')
        time.sleep(1.2)
        st, _, _ = brut(h.port, '/points-de-montage')
        verifier(st == 200, 'servie de nouveau la seconde suivante', f'{st}')

        print('== 9. éteinte de nouveau')
        st, js = requete(h.port, 'PUT', R, {'enabled': False}, jeton=admin)
        verifier(st == 200 and js and js['enabled'] is False, 'réglage éteint', json.dumps(js))
        st, _, corps = brut(h.port, '/points-de-montage')
        verifier(st == 404 and corps == '', '404 tout de suite (cache oublié)', f'{st}')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'public_status_off'") == '1',
                 'extinction journalisée (journal de modération)')
        q("UPDATE settings SET value = '{\"enabled\": \"oui\"}' WHERE key = 'etat_public'")
        st, js = requete(h.port, 'GET', R, jeton=lect)
        verifier(st == 200 and js['enabled'] is False and js['setting_unreadable'] is True,
                 'valeur illisible : éteinte, signalée', json.dumps(js))
    finally:
        h.arreter()

    print('== 10. journal du hub')
    journal = h.chemin_journal.read_text(errors='replace')
    verifier('ERROR: AddressSanitizer' not in journal and 'runtime error' not in journal,
             'aucun rapport d\'assainisseur')
    verifier("page d'état publique : accord donné pour ACTIVE1" in journal
             and "page d'état publique : accord retiré pour LIGNE2" in journal, 'accords journalisés (journal du hub)')
    verifier("page d'état publique : allumée dans le back-office" in journal
             and "page d'état publique : éteinte dans le back-office" in journal, 'allumer et éteindre journalisés')
    lignes = [l for l in journal.splitlines() if "page d'état publique" in l]
    verifier(not any(s in l for l in lignes for s in ('admin', '127.0.0.1', 'proprietaire')), 'journal sans compte ni adresse', '\n'.join(lignes))
    # Niveau debug de l'essai (MH_LOG=debug) : le serveur note chaque requête « MÉTHODE chemin -> statut »,
    # sans adresse ; rien d'autre ne parle de la page.
    vues = [l for l in journal.splitlines() if '/points-de-montage' in l]
    verifier(vues and all(re.search(r'(GET|POST) /points-de-montage(\?lang=[^ ]*)? -> \d{3}$', l) for l in vues)
             and not any(re.search(r'\b\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}\b', l) for l in vues),
             'demandes de la page : seulement la ligne de débogage du serveur, sans adresse', '\n'.join(vues[:3]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, type=Path)
    a = ap.parse_args()
    base_url = socle.os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer par tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-etat-'))
    try:
        jouer(a.c.resolve(), base_url, racine)
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'\n{len(ECHECS)} échec(s)' + (' : ' + ', '.join(ECHECS) if ECHECS else ''))
    sys.exit(1 if ECHECS else 0)


if __name__ == '__main__':
    main()
