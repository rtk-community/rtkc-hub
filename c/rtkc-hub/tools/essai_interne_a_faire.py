#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""GET /api/v1/ia-interne/a-faire (page « Alertes › À faire », docs/hub-c/ia-interne.md), de bout en bout : le
hub C sur une base jetable, sur 127.0.0.1. Toutes les données sont inventées.

  1. hub vide : aucun dossier, mais la liste de ce que la page n'a pas pu voir ;
  2. droits : 401 sans compte ; 403 pour un compte IA ; lecteur, opérateur et administrateur voient tout ;
     un propriétaire ne voit que ses bases, et rien du serveur ;
  3. panne de groupe : un dossier ; clé inconnue : un dossier à elle seule ; plus de 20 dossiers dans une
     famille : 20 montrés, les autres comptés ; chaque alerte ouverte a une place et une seule ; la réponse fabriquée
     de l'essai Chromium a la forme et les codes de la vraie ; une demande acceptée n'est pas une panne finie ;
  4. 10 000 alertes de sécurité : un dossier, un compteur, et aucune adresse, clé ni message dans la réponse ; un
     « J'ai vu » en marque 200, les autres restent à voir ;
  5. textes venus d'ailleurs : une ligne, coupés, sans renversement de lecture ; un nom de base jamais coupé ;
  6. « J'ai vu » : seules les alertes affichées sont acquittées ; une alerte arrivée entre-temps reste à voir, et
     la deuxième personne est prévenue pour elle seule ; une alerte vue qui devient critique est à voir de nouveau ;
     une panne vue qui dure est comptée ;
  7. rien n'est écrit dans la base par la lecture ; une lecture en panne nomme l'erreur au journal ;
  8. fiches d'incident, passages du manuel et pages : chaque lien de la page s'ouvre ; une fiche absente de
     l'installation n'est ni proposée ni servie, et le hub démarre quand même ;
  9. durée de la réponse avec 300 bases ;
 10. une seule cause : la même sur « À faire », pour l'Accueil et la fiche (GET /api/v1/ia-interne/causes), dans le résumé des
     agents, et à l'écran (scripts/test-hub-vigie-une-cause.cjs) ; le propriétaire lit celle de l'équipe, sans les nombres du réseau ;
 11. la fiche d'une base qui va bien : base lente entre deux corrections, première mesure en cours, réception confirmée malgré
     un ancien compte rendu.

Lancé par « make essai-interne-a-faire » sous tools/base_jetable.sh.
"""
import argparse
import http.server
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_interne_page as page  # noqa: E402  (tables de vigie/a-faire.js)
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import login, requete  # noqa: E402

ROUTE = '/api/v1/ia-interne/a-faire'
CAUSES = '/api/v1/ia-interne/causes'
DB = 'essai_a_faire'
ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseEssaiFactice-0002'
JETON_HOTE = 'JetonHoteFactice-0003'
# Une réponse lente doit se voir : environ dix fois ce que prend le hub instrumenté sur une machine d'essai au repos.
DUREE_MAX_S = 1.5
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' + quoi) if cond else ('ÉCHEC ' + quoi))
    if not cond:
        ECHECS.append(quoi)


class Crochet(http.server.BaseHTTPRequestHandler):
    recus = []

    def do_POST(self):
        self.recus.append(json.loads(self.rfile.read(int(self.headers.get('Content-Length') or 0))))
        self.send_response(200)
        self.send_header('Content-Length', '0')
        self.end_headers()

    def log_message(self, *a):
        pass


def reunir(a, b):
    if isinstance(a, dict) and isinstance(b, dict):
        return {k: reunir(a[k], b[k]) if k in a and k in b else a.get(k, b.get(k)) for k in {**a, **b}}
    if isinstance(a, list) and isinstance(b, list):
        return [reunir(x, y) for x, y in zip(a, b)] or a or b
    return a if b == 'nul' else b


def forme(x):
    """Forme d'une réponse : clés et sortes de valeurs ; une liste est réduite à la réunion de ses éléments."""
    if isinstance(x, dict):
        return {k: forme(v) for k, v in x.items()}
    if isinstance(x, list):
        out = []
        for y in x:
            out = reunir(out, [forme(y)])
        return out
    return 'nul' if x is None else type(x).__name__


def codes_faux(d, table):
    """Codes d'une réponse que src/interne_*.c n'écrit jamais, ou pas ensemble. table : {sorte d'alerte: (famille, classe)}."""
    permis = {'sorte': page.codes_c('interne_dossiers.c', 'mh_interne_sorte_str'),
              'famille': page.codes_c('interne_regles.c', 'mh_interne_famille_str'),
              'classe': page.codes_c('interne_regles.c', 'mh_interne_classe_str'),
              'niveau': page.codes_c('interne_regles.c', 'mh_interne_niveau_str'),
              'devant': page.codes_c('interne_dossiers.c', 'mh_interne_devant_str') | {'masque'}}
    faux = [(k, x[k]) for x in d['dossiers'] for k in permis if x[k] not in permis[k]]
    quoi = {'cause': 'mh_interne_quoi_str', 'certitude': 'mh_interne_certitude_str', 'precision': 'mh_interne_precision_str'}
    quoi = {k: page.codes_c('interne_causes.c', f) for k, f in quoi.items()}
    preuves, manques = page.codes_c('interne_causes.c', 'mh_interne_preuve_str'), page.codes_c('interne_causes.c', 'mh_interne_manque_str')
    for c in [x['cause'] for x in d['dossiers'] + d['revenus']] + d['sans_alerte']:
        faux += [(k, c[k]) for k in quoi if c[k] is not None and c[k] not in quoi[k]]
        faux += [('preuve', p['code']) for p in c['preuves'] if p['code'] not in preuves] + [('manque', m) for m in c['manque'] if m not in manques]
    faux += [('sorte', x['sorte']) for x in d['revenus'] if x['sorte'] not in permis['sorte']]
    faux += [('famille', x['famille']) for x in d['autres'] if x['famille'] not in permis['famille']]
    for x in d['dossiers']:
        titre, alertes = x['formes'][0]['forme'], x['alertes']
        # La sorte de la première alerte donne la famille ; une alerte critique peut relever la classe.
        if titre in table and (table[titre][0] != x['famille'] or (x['classe'] != table[titre][1] and x['niveau'] != 'critical')):
            faux.append((titre, x['famille'], x['classe']))
        faux += [('sorte d\'alerte', y['forme']) for y in alertes if y['forme'] not in table and y['forme'] not in ('?', 'securite:?')]
        if x['vu'] != all(y['vue'] for y in alertes) or x['n_non_vues'] != sum(not y['vue'] for y in alertes) + max(0, x['n_alertes'] - 200):
            faux.append(('vu', titre))
        if (x['vu_par'] is None) != (x['vu_s'] == -1) or (x['vu_s'] == -1) != (not any(y['vue'] for y in alertes)):
            faux.append(('vu_par', titre))
    return faux


def jusqua(cond, delai=60):
    fin = time.time() + delai
    while time.time() < fin and not cond():
        time.sleep(0.5)
    return cond()


def jouer(a, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
    h = socle.Hub(a.c, base_url, DB, racine / 'a', {'ADMIN_PASSWORD': ADMIN, 'HOST_AGENT_TOKEN': JETON_HOTE, 'ALERT_WEBHOOK_PRIVE': '1'})
    regles = [l.split('\t') for l in subprocess.run([str(a.moteur), '--table'], capture_output=True, text=True, check=True).stdout.splitlines()]
    table = {l[0]: (l[1], l[2]) for l in regles}

    def lire(jeton):
        st, js = requete(h.port, 'GET', ROUTE, jeton=jeton)
        return st, js if isinstance(js, dict) else {}

    def alerte(cle, base=None, niveau='critical', age_min=120, message='essai'):
        return q("INSERT INTO alerts (key, level, source, mountpoint, message, opened_at) VALUES"
                 f" ($t${cle}$t$, '{niveau}', 'essai', {'NULL' if base is None else repr(base)}, $t${message}$t$,"
                 f" now() - interval '{age_min} minutes') RETURNING id")

    def vu(d, role='operator'):
        """« J'ai vu » sur chaque dossier de la réponse, comme la page : les alertes affichées et pas encore vues."""
        ids = [y['id'] for x in d['dossiers'] for y in x['alertes'] if not y['vue']]
        return [requete(h.port, 'POST', f'/api/v1/alerts/{i}/ack', jeton=jetons[role])[0] for i in ids]

    vider = lambda: q('DELETE FROM alerts')  # noqa: E731
    lance = time.monotonic()
    try:
        verifier(h.attendre(), 'le hub démarre')
        jetons = {'admin': login(h.port, 'admin', ADMIN, None)[1]['token']}
        for role in ('operator', 'viewer', 'owner'):
            requete(h.port, 'POST', '/api/v1/users', {'username': f'essai.{role}', 'password': MDP, 'role': role}, jeton=jetons['admin'])
            jetons[role] = (login(h.port, f'essai.{role}', MDP, None)[1] or {}).get('token', '')
        proprio = q("SELECT id FROM users WHERE username = 'essai.owner'")

        print('== 1. Hub vide')
        vider()
        st, d = lire(jetons['admin'])
        codes = [x['code'] for x in d.get('pas_vu', [])]
        verifier(st == 200 and d['dossiers'] == [] and d['dossiers_ouverts'] == 0 and d['alertes'] == 0, f'aucun dossier ({st})')
        verifier({'machine', 'sans_alerte', 'panne_totale'} <= set(codes), f'ce que la page n\'a pas pu voir est dit ({codes})')
        verifier(codes[-2:] == ['sans_alerte', 'panne_totale'], 'les deux limites toujours vraies finissent la liste')

        print('== 2. Droits')
        q("INSERT INTO bases (mountpoint, origin, state, owner_id, identifier, qc_enabled, last_seen_at)"
          " SELECT 'ESSAI' || lpad(i::text, 3, '0'), 'remote', 'active', CASE WHEN i <= 2 THEN " + proprio + " END, 'Base fictive ' || i,"
          " i % 2 = 0, now() FROM generate_series(1, 300) i")
        q("INSERT INTO base_watch (mountpoint, verdict, evidence, updated_at) SELECT mountpoint, 'ok', json_build_object('ppp_n', 5,"
          " 'ppp_dh_med', 0.01, 'ppp_du_med', 0.01, 'ppp_off_ratio', 0.1), now() FROM bases WHERE mountpoint <= 'ESSAI100'")
        alerte('qc:latency:ESSAI001', 'ESSAI001', 'warning')
        alerte('qc:latency:ESSAI003', 'ESSAI003', 'warning')
        alerte('host:disk', None, 'warning')
        st, _ = requete(h.port, 'GET', ROUTE)
        verifier(st == 401, f'sans compte : 401 ({st})')
        ia = requete(h.port, 'POST', '/api/v1/agents', {'name': 'essai', 'missions': 'essai', 'expires_days': 1}, jeton=jetons['admin'])[1]['token']
        st, _ = requete(h.port, 'GET', ROUTE, jeton=ia)
        verifier(st == 403, f'compte IA extérieur : 403 ({st})')
        for role, acquitte in (('admin', True), ('operator', True), ('viewer', False)):
            st, d = lire(jetons[role])
            verifier(st == 200 and d['alertes'] == 3 and d['dossiers_ouverts'] == 3 and d['mes_bases'] == 300,
                     f'{role} : voit tout ({st}, {d.get("alertes")} alertes)')
            verifier(d['peut_acquitter'] is acquitte and d['escalade'] == {'allumee': False, 'delai_min': 30, 'critiques_seules': True},
                     f'{role} : « J\'ai vu » {"permis" if acquitte else "refusé"}, escalade éteinte dite')
        manque = {x['code']: (x['n'], x['sur']) for x in d['pas_vu']}
        verifier(manque.get('position') == (200, 300) and manque.get('qualite') == (150, 300) and manque.get('stations') == (300, 300),
                 f'mesures absentes comptées ({manque})')
        st, d = lire(jetons['owner'])
        brut = json.dumps(d)
        verifier(st == 200 and d['alertes'] == 1 and d['mes_bases'] == 2 and [x['bases'] for x in d['dossiers']] == [[{'nom': 'ESSAI001',
                 'ident': 'Base fictive 1'}]], f'propriétaire : ses bases seulement ({brut[:300]})')
        codes = {x['code'] for x in d['pas_vu']}
        verifier('ESSAI003' not in brut and 'host:' not in brut and d['escalade'] is None and not d['peut_acquitter']
                 and 'reseau' in codes and not codes & {'machine', 'surveillance_arretee', 'surveillance_eteinte'},
                 f'propriétaire : rien du serveur ni des autres ({codes})')

        print('== 3. Une panne, un dossier')
        vider()
        # 200 bases du hub, et 100 d'un autre caster, qui ne comptent pas dans une panne de groupe.
        q("UPDATE bases SET last_seen_at = now() - interval '2 hours' WHERE mountpoint <= 'ESSAI100'; UPDATE bases SET origin = 'local' WHERE mountpoint <= 'ESSAI200'")
        q("INSERT INTO alerts (key, level, source, mountpoint, message, opened_at) SELECT p || mountpoint, 'critical', 'essai', mountpoint,"
          " 'aucune source connectée', now() - interval '119 minutes' FROM bases, unnest(ARRAY['base:silent:', 'qc:unreachable:']) p"
          " WHERE mountpoint <= 'ESSAI100'")
        for i in range(201, 226):
            alerte(f'qc:latency:ESSAI{i}', f'ESSAI{i}', 'warning')
        alerte('zorglub:nouvelle', 'ESSAI300', 'warning', message='sorte jamais vue')
        alerte('base:state:ESSAI299:active:1', 'ESSAI299', 'info')
        q("INSERT INTO alerts (key, level, source, mountpoint, message, opened_at, resolved_at) VALUES ('base:silent:ESSAI298', 'critical',"
          " 'essai', 'ESSAI298', 'essai', now() - interval '3 hours', now() - interval '2 hours'),"
          " ('pairing:essai', 'warning', 'pairing', NULL, 'essai', now() - interval '3 hours', now() - interval '1 hour')")
        st, d = lire(jetons['viewer'])
        g = d['dossiers'][0]
        verifier(g['sorte'] == 'groupe' and g['n_bases'] == 100 and g['n_alertes'] == 200 and len(g['bases']) == 30
                 and g['classe'] == 'rovers', f'100 bases tombées ensemble : un dossier, en premier ({g["sorte"]}, {g["n_bases"]})')
        verifier([x['sorte'] for x in d['dossiers']].count('groupe') == 1, 'un seul dossier de groupe')
        flux = [x for x in d['dossiers'] if x['famille'] == 'flux']
        verifier(len(flux) == 20 and d['autres'] == [{'famille': 'flux', 'n': 5}], f'25 liaisons : 20 dossiers montrés et 5 comptés ({d["autres"]})')
        inconnu = [x for x in d['dossiers'] if x['sorte'] == 'inconnue']
        verifier(len(inconnu) == 1 and inconnu[0]['n_alertes'] == 1 and inconnu[0]['alertes'][0]['cle'] == 'zorglub:nouvelle',
                 'clé inconnue : un dossier à elle seule, montrée telle quelle')
        vues = [y['id'] for x in d['dossiers'] for y in x['alertes']]
        verifier(len(vues) == len(set(vues)) and sum(x['n_alertes'] for x in d['dossiers']) + 5 + d['n_rien'] == d['alertes'] == 227,
                 f'chaque alerte ouverte a une place et une seule ({d["alertes"]})')
        verifier(d['n_rien'] == 1 and d['n_revenus'] == 1 and d['revenus'][0]['bases'][0]['nom'] == 'ESSAI298'
                 and 7100 < d['revenus'][0]['ferme_s'] < 7400, 'ligne de journal et panne finie : à part ; une demande acceptée n\'est pas une panne finie')
        # L'essai de la page dans Chromium travaille sur une réponse fabriquée : même forme que la vraie.
        # (une alerte vue et l'escalade allumée, pour que « vu_par » et « deuxieme » soient écrits)
        q("UPDATE alerts SET acked_at = now(), acked_by = 'essai.operator' WHERE key = 'zorglub:nouvelle'")
        escalade = {'enabled': True, 'delay_min': 30, 'critical_only': True, 'email': '', 'webhook': 'http://127.0.0.1:9/essai'}
        requete(h.port, 'PUT', '/api/v1/alert-escalation', escalade, jeton=jetons['admin'])
        e = lire(jetons['viewer'])[1]
        requete(h.port, 'PUT', '/api/v1/alert-escalation', {**escalade, 'enabled': False}, jeton=jetons['admin'])
        verifier(e['escalade']['allumee'] and all(y['deuxieme'] == {'fait': False, 's': 0} for y in e['dossiers'][0]['alertes']),
                 'message à la deuxième personne en retard : dit pour chaque alerte critique')
        exemple = subprocess.run(['node', str(page.DEPOT / 'scripts' / 'test-hub-vigie-a-faire.cjs'), '--exemple'], capture_output=True,
                                 text=True, timeout=60)
        fausse = json.loads(exemple.stdout or '{}')
        verifier(codes_faux(e, table) == [], f'codes de la vraie réponse : ceux des tables ({codes_faux(e, table)})')
        verifier(codes_faux(fausse, table) == [], f'codes de la réponse fabriquée : ceux du vrai hub ({codes_faux(fausse, table)})')
        # Une cause a toujours les mêmes champs, mais ni preuve, ni manque, ni précision dans chaque dossier : ses champs à part.
        formes_cause = {tuple(sorted(c)) + tuple(sorted({tuple(sorted(p)) for p in c['preuves']})) for x in (e, fausse)
                        for c in [y.pop('cause') for y in x['dossiers'] + x['revenus']] if c['preuves']}
        verifier(formes_cause == {('cause', 'certitude', 'manque', 'precision', 'preuves', ('code', 'n', 'sur'))}, f'cause : mêmes champs ({formes_cause})')
        vraie, fabriquee = forme(e), forme(fausse)
        for x in (vraie, fabriquee):
            x.pop('proches', None), x.pop('sans_alerte')
        ecarts = [k for k in set(vraie) | set(fabriquee) if vraie.get(k) != fabriquee.get(k)]
        verifier(not ecarts, f'réponse fabriquée de l\'essai Chromium : même forme que la vraie ({[(vraie.get(k), fabriquee.get(k)) for k in ecarts]})')
        ordre = ['rovers', 'risque', 'degrade', 'admin']
        rangs = [ordre.index(x['classe']) for x in d['dossiers']]
        verifier(rangs == sorted(rangs) and all(x['devant'] in ('classe', 'niveau', 'bases', 'age', 'vu', 'masque', 'dernier') for x in d['dossiers']),
                 'ordre par classes, chaque dossier dit pourquoi il est là')
        verifier(flux[-1]['devant'] in ('masque', 'classe', 'niveau') and 'masque' in [x['devant'] for x in d['dossiers']],
                 'un dossier suivi d\'un dossier caché ne se compare pas à lui')
        verifier(d['dossiers'][0]['cause']['certitude'] == 'possible', 'sans comptes rendus, groupe seulement possible')
        q("INSERT INTO telemetry (mountpoint, at, data) SELECT mountpoint, last_seen_at - interval '1 second', '{}'::jsonb"
          " FROM bases WHERE mountpoint <= 'ESSAI100'")
        d = lire(jetons['viewer'])[1]
        g = lire(jetons['owner'])[1]
        verifier(all(b['nom'] in ('ESSAI001', 'ESSAI002') for x in g['dossiers'] for b in x['bases']) and len(g['dossiers']) == 2,
                 'propriétaire : 2 bases sur 300, pas de « panne de groupe »')
        verifier(all(x['continuite'] is None for x in g['dossiers']), 'aucun détail du réseau pour le propriétaire')
        verifier(len(d['dossiers'][0]['continuite']['bases']) == 30, 'chronologie limitée aux bases affichées')
        groupe = lambda n, sur: {'cause': 'panne_groupe', 'certitude': 'tres_probable', 'precision': None, 'manque': [],  # noqa: E731
                                 'preuves': [{'code': 'groupe', 'n': n, 'sur': sur}]}
        verifier(d['dossiers'][0]['cause'] == groupe(100, 200) and all(x['cause'] == groupe(-1, -1) for x in g['dossiers']),
                 f'le propriétaire lit la même cause que l\'équipe, sans le nombre de bases des autres ({g["dossiers"][0]["cause"]})')
        vider()
        q("DELETE FROM telemetry WHERE mountpoint <= 'ESSAI100'")
        alerte('caster:down', None)
        g = lire(jetons['viewer'])[1]['dossiers']
        verifier(len(g) == 1 and g[0]['sorte'] == 'caster', 'caster injoignable : un dossier')

        q("INSERT INTO sessions (caster_id, kind, mountpoint, virtual_mountpoint, started_at, last_seen_at) VALUES"
          " (900011,'client','ESSAI001','ESSAI001',now(),now()), (900012,'client','ESSAI001','ESSAI002',now(),now())")
        verifier(lire(jetons['viewer'])[1]['dossiers'][0]['continuite']['sessions'] == 2, 'caster sans double comptage')
        vider()
        alerte('base:silent:ESSAI001', 'ESSAI001')
        temoin = lire(jetons['viewer'])[1]['dossiers'][0]['continuite']['bases'][0]
        verifier(temoin['nom'] == 'ESSAI001' and temoin['sessions'] == 2 and temoin['mesure_s'] == -1
                 and not temoin['recues'], 'une session ouverte ne prouve aucune réception')
        verifier(temoin['mobiles'] == q("SELECT id FROM sessions WHERE caster_id IN (900011,900012) ORDER BY id").splitlines(),
                 'liens vers les deux sessions concernées sans doublon')
        q("DELETE FROM sessions WHERE caster_id IN (900011,900012)")

        print('== 3 bis. Une seule cause')
        vider()
        q("UPDATE bases SET last_seen_at = now() + interval '45 seconds'")  # branchées pour toute la durée de l'essai
        q("INSERT INTO bases (mountpoint, origin, state, owner_id, identifier, last_seen_at) SELECT 'CAUSE' || i, 'local', 'active',"
          f" CASE WHEN i = 1 THEN {proprio} END, 'Cause fictive ' || i, now() - (3000 + 1000 * i) * interval '1 second' FROM generate_series(1, 5) i")
        q("INSERT INTO telemetry (mountpoint, at, data) VALUES"
          " ('CAUSE1', now() + interval '1 hour', '{\"receiver\":{\"last_byte_age_s\":1},\"network\":{\"outputs\":[{\"connected\":true}]}}'),"
          " ('CAUSE2', now() - interval '5010 seconds', '{\"receiver\":{\"last_byte_age_s\":1}}'),"
          " ('CAUSE4', now() + interval '1 hour', '{\"receiver\":{\"last_byte_age_s\":900}}'),"
          " ('CAUSE5', now() + interval '1 hour', '{\"receiver\":{\"last_byte_age_s\":1},\"host\":{\"uptime_s\":60}}')")
        q("UPDATE bases SET last_seen_at = now() + interval '45 seconds' WHERE mountpoint = 'CAUSE5'")
        for i in range(1, 5):
            alerte(f'base:silent:CAUSE{i}', f'CAUSE{i}', age_min=48)
        alerte('watch:silent:CAUSE1', 'CAUSE1', message='station hors ligne depuis 1.0 h : micro-ordinateur, alimentation ou accès internet')
        q("INSERT INTO alerts (key, level, source, mountpoint, message, opened_at, resolved_at) VALUES ('base:silent:CAUSE5', 'critical', 'essai',"
          " 'CAUSE5', 'essai', now() - interval '3 hours', now() - interval '1 hour')")
        # D'un autre caster, muette comme lui ; et en quarantaine : le hub refuse sa source, sa Station marche.
        q("INSERT INTO bases (mountpoint, origin, state, identifier, qc_enabled, last_seen_at) VALUES"
          " ('CAUSE6', 'proxy', 'active', 'Cause fictive 6', true, now() - interval '15 minutes'),"
          " ('CAUSE7', 'local', 'quarantine', 'Cause fictive 7', true, now() - interval '15 minutes');"
          "INSERT INTO telemetry (mountpoint, at, data) VALUES ('CAUSE7', now() + interval '1 hour', '{\"receiver\":{\"last_byte_age_s\":1}}')")
        alerte('qc:unreachable:CAUSE6', 'CAUSE6', 'warning', age_min=14)
        alerte('base:silent:CAUSE7', 'CAUSE7', age_min=14)
        # Revenues : {base: (minutes de coupure, la Station a rendu compte pendant)}. Elle rend compte chaque minute, et
        # n'a jamais redémarré. Seule la dernière prouve qu'internet ou son logiciel manquait.
        coupures = {'CAUSEA': (3, True), 'CAUSEB': (5, True), 'CAUSEC': (20, True), 'CAUSED': (3, False), 'CAUSEE': (20, False)}
        for b, (minutes, rendu) in coupures.items():
            q(f"INSERT INTO bases (mountpoint, origin, state, last_seen_at) VALUES ('{b}', 'local', 'active', now() + interval '45 seconds');"
              "INSERT INTO telemetry (mountpoint, at, data)"
              f" SELECT '{b}', t, '{{\"host\":{{\"uptime_s\":900000}}}}' FROM (SELECT now() - i * interval '1 minute' - interval '7 seconds' AS t"
              f" FROM generate_series(50, 100) i UNION ALL SELECT now() + interval '1 hour') x WHERE {rendu} OR t > now() - interval '1 hour'"
              f" OR t < now() - interval '{60 + minutes} minutes';"
              "INSERT INTO alerts (key, level, source, mountpoint, message, opened_at, resolved_at) VALUES"
              f" ('base:silent:{b}', 'critical', 'essai', '{b}', 'essai', now() - interval '{59 + minutes} minutes', now() - interval '1 hour')")
        attendues = {'CAUSE1': 'sortie_ntrip', 'CAUSE2': 'station_coupee', 'CAUSE3': 'indecidable', 'CAUSE4': 'recepteur_cable',
                     'CAUSE6': 'hors_table', 'CAUSE7': 'hors_table'}
        d = lire(jetons['viewer'])[1]
        a_faire = {x['bases'][0]['nom']: x['cause'] for x in d['dossiers']}
        verifier({b: c['cause'] for b, c in a_faire.items()} == attendues, f'« À faire » : {({b: c["cause"] for b, c in a_faire.items()})}')
        verifier(all(c['certitude'] == ('aucune' if c['cause'] in ('indecidable', 'hors_table') else 'tres_probable') for c in a_faire.values())
                 and a_faire['CAUSE3']['manque'] == ['telemetrie'], 'sans compte rendu de la Station : aucune cause, et ce qui manque')
        messages = [y['message'] for x in d['dossiers'] for y in x['alertes'] if y['forme'] == 'watch:silent:*']
        verifier(messages == ['station hors ligne depuis 1.0 h'], f'la cause générale du message de l\'alerte n\'est pas montrée ({messages})')
        for b, fait in (('CAUSE6', 'relayee'), ('CAUSE7', 'quarantaine')):
            verifier([p['code'] for p in a_faire[b]['preuves']] == [fait, 'source_absente'] and a_faire[b]['manque'] == [],
                     f'{b}, {fait} : ni cause de Station, ni compte rendu à attendre ({a_faire[b]})')
        revenus = {x['bases'][0]['nom']: (x['cause']['cause'], x['cause']['precision']) for x in d['revenus']}
        verifier(revenus.pop('CAUSE5', None) == ('station_coupee', 'station_redemarree'), f'une base revenue : la Station a redémarré ({d["revenus"]})')
        for b, (minutes, rendu) in coupures.items():
            attendu = ('station_coupee', 'reseau_ou_logiciel') if minutes > 7 and not rendu else ('indecidable', None)
            verifier(revenus.get(b) == attendu, f'revenue après {minutes} min, compte rendu {"continu" if rendu else "absent"} pendant la coupure : {revenus.get(b)}')
        st, tous = requete(h.port, 'GET', CAUSES, jeton=jetons['viewer'])
        accueil = {x['mountpoint']: x['causes'] for x in tous['items']}
        verifier(st == 200 and accueil == {b: [c] for b, c in a_faire.items()}, f'pour l\'Accueil : les mêmes, au mot près ({st}, {sorted(accueil)})')
        for b in [*attendues, 'CAUSE5']:
            st, une = requete(h.port, 'GET', f'{CAUSES}?mountpoint={b}', jeton=jetons['viewer'])
            verifier(st == 200 and len(une['items']) == 1 and une['items'][0]['causes'] == accueil.get(b, []) and len(une['items'][0]['trajet']) == 4,
                     f'pour la fiche de {b} : la même ({une["items"][0]["constat"]}, {une["items"][0]["trajet"]})')
        st, resume = requete(h.port, 'GET', '/api/v1/agent/brief', jeton=ia)
        brief = {b['mountpoint']: b['causes'] for b in resume['bases']}
        verifier(st == 200 and {b: c for b, c in brief.items() if c} == accueil and None not in brief.values(), f'dans le résumé des agents : les mêmes ({st})')
        st, _ = requete(h.port, 'GET', CAUSES, jeton=ia)
        verifier(st == 403 and requete(h.port, 'GET', CAUSES)[0] == 401, 'les pages : ni compte IA, ni sans compte')
        st, siennes = requete(h.port, 'GET', CAUSES, jeton=jetons['owner'])
        refus = [requete(h.port, 'GET', f'{CAUSES}?mountpoint={b}', jeton=jetons['owner'])[0] for b in ('CAUSE1', 'CAUSE2', 'INCONNUE')]
        verifier([x['mountpoint'] for x in siennes['items']] == ['CAUSE1'] and siennes['items'][0]['causes'] == accueil['CAUSE1'] and refus == [200, 404, 404],
                 f'propriétaire : sa base seulement, et la même cause ({refus})')
        captures = ['--captures', os.environ['CAPTURES_CAUSES']] if os.environ.get('CAPTURES_CAUSES') else []
        ecran = subprocess.run(['node', str(page.DEPOT / 'scripts' / 'test-hub-vigie-une-cause.cjs'), '--hub', f'http://127.0.0.1:{h.port}',
                                '--compte', 'essai.operator', '--mdp', MDP, '--bases', json.dumps(attendues), *captures], capture_output=True, text=True, timeout=300)
        print(ecran.stdout[-6000:], end='')
        verifier(ecran.returncode == 0, 'à l\'écran : « À faire », Accueil et fiche disent la même cause' + ecran.stderr[-1500:])
        # Des Stations qui cessent ensemble de rendre compte, leurs corrections arrivant toujours : aucune alerte, et la page le dit.
        q("DELETE FROM telemetry; INSERT INTO telemetry (mountpoint, at, data) SELECT mountpoint, now() - interval '1 hour', '{}' FROM bases WHERE mountpoint <= 'ESSAI004' AND mountpoint > 'ESSAI'")
        vider()
        d, g = lire(jetons['viewer'])[1], lire(jetons['owner'])[1]
        verifier([(x['cause'], x['certitude'], x['n_bases']) for x in d['sans_alerte']] == [('service_hub', 'possible', 4)] and g['sans_alerte'] == [],
                 f'sans alerte, dit à l\'équipe seulement ({d["sans_alerte"]})')
        q("DELETE FROM telemetry; DELETE FROM bases WHERE mountpoint LIKE 'CAUSE%'; UPDATE bases SET last_seen_at = CASE WHEN mountpoint <= 'ESSAI100' THEN now() - interval '2 hours' ELSE now() END")

        print('== 4. 10 000 alertes de sécurité')
        vider()
        q("INSERT INTO alerts (key, level, source, message, opened_at) SELECT 'securite:connexion:ip:203.0.' || i / 256 || '.' || i % 256,"
          " 'warning', 'securite', 'essais depuis 203.0.' || i / 256 || '.' || i % 256, now() - interval '1 hour' FROM generate_series(1, 9999) i")
        alerte('securite:leurre:203.0.113.x', None, message='compte piège essayé depuis 203.0.113.9')
        st, d = lire(jetons['operator'])
        brut = json.dumps(d, ensure_ascii=False)
        verifier(st == 200 and len(d['dossiers']) == 1 and d['dossiers'][0]['sorte'] == 'securite' and d['dossiers'][0]['n_alertes'] == 10000
                 and d['dossiers'][0]['n_non_vues'] == 10000, f'un dossier, compteur à 10 000 ({st}, {len(d.get("dossiers", []))})')
        verifier(not re.search(r'203\.0|piège|essais', brut) and all(set(y) == {'id', 'forme', 'niveau', 'ouverte_s', 'vue', 'deuxieme'}
                 for y in d['dossiers'][0]['alertes']), 'aucune adresse, aucune clé, aucun message')
        verifier(len(d['dossiers'][0]['alertes']) == 200 and d['dossiers'][0]['alertes'][0]['forme'] == 'securite:leurre:*',
                 '200 affichées, la plus grave d\'abord')
        verifier('alertes_coupees' not in {x['code'] for x in d['pas_vu']}, 'toutes lues')
        t = []
        for _ in range(5):
            debut = time.monotonic()
            lire(jetons['operator'])
            t.append(time.monotonic() - debut)
        verifier(statistics.median(t) < DUREE_MAX_S, f'300 bases, 10 000 alertes : réponse en {statistics.median(t) * 1000:.0f} ms (médiane de 5)')
        t = []
        for _ in range(5):
            debut = time.monotonic()
            requete(h.port, 'GET', CAUSES + '?mountpoint=ESSAI001', jeton=jetons['operator'])
            t.append(time.monotonic() - debut)
        verifier(statistics.median(t) < DUREE_MAX_S, f'la cause d\'une base, relue par sa fiche toutes les 10 s : {statistics.median(t) * 1000:.0f} ms')
        st = vu(d)
        d, x = lire(jetons['operator'])[1], d['dossiers'][0]
        y = d['dossiers'][0]
        verifier(set(st) == {200} and len(st) == 200 and d['a_voir'] == 1 and not y['vu'] and y['n_non_vues'] == 9800,
                 f'« J\'ai vu » une fois : 200 alertes marquées, le dossier reste à voir ({y["n_non_vues"]} pas vues)')
        verifier(not any(z['vue'] for z in y['alertes']) and not {z['id'] for z in y['alertes']} & {z['id'] for z in x['alertes']},
                 'puis la page montre les 200 suivantes')
        q("UPDATE alerts SET acked_at = now(), acked_by = 'essai.operator' WHERE acked_at IS NULL")
        d = lire(jetons['operator'])[1]
        verifier(d['a_voir'] == 0 and d['dossiers'][0]['vu'] and d['vus_en_cours'] == 0, 'toutes vues : dossier vu, et pas compté comme une panne qui dure')

        print('== 5. Textes venus d\'ailleurs')
        vider()
        q("UPDATE bases SET identifier = E'<img src=x onerror=alert(1)> \\u00bb\\n\\u202Efin' WHERE mountpoint = 'ESSAI150'")
        alerte('qc:latency:ESSAI150', 'ESSAI150', 'warning', message='<script>alert(1)</script> » \u202e' + 'long ' * 400)
        x = lire(jetons['viewer'])[1]['dossiers'][0]
        m, ident = x['alertes'][0]['message'], x['bases'][0]['ident']
        verifier(len(m) == 241 and m.endswith('…') and m.startswith('<script>alert(1)</script> " long'), f'message coupé à 240 caractères ({len(m)})')
        verifier(ident == '<img src=x onerror=alert(1)> " fin', f'nom : une ligne, ni guillemet fermant ni renversement ({ident!r})')

        long = 'L' + 'o' * 98 + 'G'
        q(f"INSERT INTO bases (mountpoint, origin, state, last_seen_at) VALUES ('{long}', 'remote', 'active', now())")
        vider()
        alerte('qc:latency:' + long, long, 'warning')
        x = lire(jetons['viewer'])[1]['dossiers'][0]
        verifier(x['bases'][0]['nom'] == long and x['alertes'][0]['base'] == long, f'nom de base de 100 caractères : entier, son lien reste bon ({x["bases"]})')
        q(f"DELETE FROM alerts; DELETE FROM bases WHERE mountpoint = '{long}'")

        print('== 6. « J\'ai vu »')
        for p in ('base:silent:', 'qc:unreachable:', 'regle:muette:'):
            alerte(p + 'ESSAI010', 'ESSAI010', 'warning' if p[0] == 'r' else 'critical')
        alerte('host:temp', None, 'warning', message='température du processeur 78 °C')
        d = lire(jetons['operator'])[1]
        verifier([(x['sorte'], x['famille'], x['n_alertes'], x['vu'], x['vu_par'], x['vu_s']) for x in d['dossiers']] ==
                 [('simple', 'muette', 3, False, None, -1), ('simple', 'serveur', 1, False, None, -1)] and d['a_voir'] == 2, 'une base muette et une machine chaude : deux dossiers à voir')
        vu(d)
        d = lire(jetons['operator'])[1]
        verifier(d['a_voir'] == 0 and all(x['vu'] and x['vu_par'] == 'essai.operator' and 0 <= x['vu_s'] < 60 for x in d['dossiers'])
                 and d['vus_en_cours'] == 2, f'« J\'ai vu » : deux dossiers vus, par qui et quand, et comptés tant qu\'ils durent ({d["vus_en_cours"]})')
        # Le vrai hub relève l'alerte : même clé, de « avertissement » à « critique ».
        st, _ = socle_page(h.port, '/api/v1/host/report', {'temp_c': 95}, {'X-Host-Token': JETON_HOTE})
        niveau = q("SELECT level || ' ' || (acked_at IS NULL) || ' ' || count(*) OVER () FROM alerts WHERE key = 'host:temp'")
        d = lire(jetons['operator'])[1]
        verifier(st == 200 and niveau == 'critical true 1', f'avertissement déjà vu, devenu critique : « vue » s\'efface ({st}, {niveau})')
        verifier(d['a_voir'] == 1 and [(x['famille'], x['niveau'], x['vu']) for x in d['dossiers']] == [('serveur', 'critical', False), ('muette', 'critical', True)],
                 f'et son dossier est à voir de nouveau ({d["a_voir"]})')
        vider()
        for avant, apres in [('info', 'warning'), ('warning', 'critical')]:
            ident = alerte('essai:aggravee', niveau=avant)
            q(f"UPDATE alerts SET level = '{apres}' WHERE id = {ident}")
            url = f'/api/v1/alerts/{ident}/ack'
            st, _ = requete(h.port, 'POST', url, {'niveau': avant}, jeton=jetons['operator'])
            verifier(st == 409 and q(f'SELECT count(*) FROM alerts WHERE id = {ident} AND acked_at IS NULL') == '1',
                     f'alerte aggravée {avant} vers {apres} non acquittée ({st})')
            st, _ = requete(h.port, 'POST', url, {'niveau': apres}, jeton=jetons['operator'])
            verifier(st == 200 and q(f'SELECT count(*) FROM alerts WHERE id = {ident} AND acked_at IS NOT NULL') == '1',
                     'acquittement après relecture du niveau')
            vider()
        q("UPDATE bases SET last_seen_at = now() + interval '1 hour' WHERE mountpoint = 'ESSAI001'")
        st, futur = requete(h.port, 'GET', '/api/v1/ia-interne/causes?mountpoint=ESSAI001', jeton=jetons['admin'])
        verifier(st == 200 and any(c['cause'] == 'horloge' for b in futur['items'] for c in b['causes']),
                 'date de présence future signalée comme problème d’heure')
        verifier(any(c['cause'] == 'horloge' for c in lire(jetons['admin'])[1]['sans_alerte']),
                 'date future visible aussi dans À faire')
        q("UPDATE bases SET last_seen_at = now() WHERE mountpoint = 'ESSAI001'")
        ids = [alerte('essai:a'), alerte('essai:b')]
        st, d = lire(jetons['operator'])
        affichees = [y['id'] for x in d['dossiers'] for y in x['alertes'] if not y['vue']]
        verifier(sorted(map(str, affichees)) == sorted(ids) and d['a_voir'] == 2, 'deux alertes affichées')
        tard = alerte('essai:tard')
        for role in ('viewer', 'owner'):
            st, _ = requete(h.port, 'POST', f'/api/v1/alerts/{affichees[0]}/ack', jeton=jetons[role])
            verifier(st == 403, f'{role} : ne peut pas marquer comme vue ({st})')
        for i in affichees:
            requete(h.port, 'POST', f'/api/v1/alerts/{i}/ack', jeton=jetons['operator'])
        verifier(q('SELECT string_agg(key, \',\' ORDER BY key) FROM alerts WHERE acked_at IS NOT NULL') == 'essai:a,essai:b',
                 'seules les alertes affichées sont acquittées')
        st, d = lire(jetons['operator'])
        verifier(d['a_voir'] == 1 and d['dossiers'][0]['alertes'][0]['id'] == int(tard) and not d['dossiers'][0]['vu']
                 and [x['vu'] for x in d['dossiers']] == [False, True, True] and d['dossiers'][0]['devant'] == 'vu',
                 'l\'alerte arrivée entre-temps reste à voir, les vues passent après')

        print('== 7. Rien n\'est écrit')
        # Les compteurs de PostgreSQL, table par table. Les tâches de fond du hub écrivent parfois au même moment : cinq
        # fenêtres au plus, une seule sans aucune écriture suffit (une lecture qui écrit se verrait dans toutes).
        def ecrits():
            time.sleep(1.5)
            lire(jetons['operator'])  # la connexion publie ses compteurs à la requête suivante
            time.sleep(1.5)
            return dict(l.split(':') for l in q("SELECT relname || ':' || n_tup_ins + n_tup_upd + n_tup_del FROM pg_stat_user_tables"
                                                " WHERE relname <> 'user_sessions'").splitlines())

        tables, vues = ecrits(), []
        for _ in range(5):
            avant = ecrits()
            for _ in range(5):
                lire(jetons['operator'])
                requete(h.port, 'GET', CAUSES, jeton=jetons['operator'])
            apres = ecrits()
            vues.append(sorted(t for t in apres if apres[t] != avant.get(t)))
            if not vues[-1]:
                break
        verifier(vues[-1] == [] and set(apres) == set(tables) and not any('interne' in t for t in apres),
                 f'aucune ligne écrite par la lecture, aucune table à elle ({vues})')

        for sorte, table_sql in (('état du hub', 'base_watch'), ('alertes', 'alert_level_rises'), ('bases', 'telemetry')):
            q(f'ALTER TABLE {table_sql} RENAME TO ecartee')
            st, corps = requete(h.port, 'GET', ROUTE, jeton=jetons['operator'])
            q(f'ALTER TABLE ecartee RENAME TO {table_sql}')
            ligne = [x for x in h.texte().splitlines() if f'page « À faire », {sorte} : ' in x and table_sql in x]
            verifier(st == 500 and len(ligne) == 1 and table_sql not in json.dumps(corps), f'lecture « {sorte} » en panne : 500, et l\'erreur de PostgreSQL au journal seulement ({st}, {ligne})')
        verifier(lire(jetons['operator'])[0] == 200, 'la lecture suivante marche')

        print('== 8. Chaque lien s\'ouvre')
        js = (page.HUB / 'vigie' / 'a-faire.js').read_text()
        sortes, manuel = page.bloc(js, 'SORTES'), page.bloc(js, 'MANUEL')
        servies = d['fiches']
        verifier(sorted(servies) == sorted(p.stem for p in page.FICHES.glob('*.md') if p.stem != 'README'), f'toutes les fiches sont servies ({servies})')
        for f in servies:
            st, corps = socle_page(h.port, f'/manuel/incidents/{f}')
            liens = set(re.findall(r'href="(/[^"#]*)', corps))
            morts = [x for x in liens if socle_page(h.port, x)[0] not in (200, 303)] + re.findall(r'href="([^"]*\.md[^"]*)"', corps)
            verifier(st == 200 and '<h1' in corps and not morts, f'fiche {f} : s\'ouvre, et tous ses liens internes ({morts})')
        for lg, rang in (('fr', 0), ('en', 2)):
            corps = socle_page(h.port, f'/manuel?lang={lg}')[1]
            absents = [v[rang] for v in manuel.values() if f'id="{v[rang]}"' not in corps]
            verifier(not absents, f'manuel {lg} : chaque passage existe ({absents})')
        pages = {s[3] for s in sortes.values() if s[3]} | {'base.html', 'accueil.html', 'a-faire.html', 'a-faire.js', 'causes.js'}
        absentes = [p for p in pages if socle_page(h.port, f'/vigie/{p}')[0] != 200]
        verifier(not absentes, f'pages du hub : {len(pages)} ouvertes ({absentes})')
        for f in ('inconnue', 'README', '..%2F..%2Fmanuel%2Ffr%2Fmanuel', 'base-muette.md'):
            st, _ = socle_page(h.port, f'/manuel/incidents/{f}')
            verifier(st == 404, f'fiche « {f} » : 404 ({st})')

        print('== 9. La fiche d\'une base qui va bien')
        # Pendant les trois premières minutes, le hub dit « première mesure » à toute base qui diffuse sans être mesurée.
        time.sleep(max(0, 185 - (time.monotonic() - lance)))
        q("INSERT INTO bases (mountpoint, origin, state, last_seen_at) SELECT 'FICHE' || i, 'local', 'active', now() + interval '45 seconds'"
          " FROM generate_series(1, 7) i;"
          "INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at) SELECT 990000 + i, 'source', 'FICHE' || i,"
          " now() - CASE WHEN i = 3 THEN interval '20 seconds' ELSE interval '1 day' END, now() FROM generate_series(1, 7) i;"
          "INSERT INTO sessions (caster_id, kind, mountpoint, started_at, last_seen_at) VALUES (990010, 'client', 'FICHE3', now() - interval '2 days', now());"
          "INSERT INTO telemetry (mountpoint, at, data) SELECT m, now() - interval '100 seconds', '{\"receiver\":{\"last_byte_age_s\":40}}'"
          " FROM unnest(ARRAY['FICHE1', 'FICHE5', 'FICHE6']) m;"
          # (base, état, depuis combien de secondes) ; l'heure gardée est le début d'une fenêtre de 10 s (migration 0197)
          "INSERT INTO vigie_reception_jour (mp, jour, dernier, depuis, etat, mesure, sain, recues, lacunes, dernier_bilan)"
          " SELECT m, (now() AT TIME ZONE 'UTC')::date, t - 12, t - 2 - d, e, 0, 0, 0, 0, jsonb_build_object('recues', CASE WHEN e = 'ok' THEN 9 ELSE 0 END)"
          " FROM (VALUES ('FICHE1', 'attente', 300), ('FICHE2', 'attente', 40), ('FICHE5', 'ok', 300), ('FICHE6', 'silence', 300), ('FICHE7', 'attente', 76))"
          " v(m, e, d), (SELECT floor(extract(epoch FROM now()))::bigint AS t) x")
        fiches = {f'FICHE{i}': requete(h.port, 'GET', f'{CAUSES}?mountpoint=FICHE{i}', jeton=jetons['viewer'])[1]['items'][0] for i in range(1, 8)}
        vu_ = {b: (x['constat'], *x['trajet']) for b, x in fiches.items()}
        verifier(vu_ == {'FICHE1': ('ok', 'inconnu', 'ok', 'ok', 'ok'), 'FICHE2': ('attente', 'inconnu', 'inconnu', 'ok', 'inconnu'),
                         'FICHE3': ('premiere', 'inconnu', 'inconnu', 'ok', 'inconnu'), 'FICHE4': ('non_lue', 'inconnu', 'inconnu', 'ok', 'inconnu'),
                         'FICHE5': ('ok', 'inconnu', 'ok', 'ok', 'ok'), 'FICHE6': ('recepteur_muet', 'arret', 'inconnu', 'inconnu', 'inconnu'),
                         'FICHE7': ('ok', 'inconnu', 'inconnu', 'ok', 'ok')},
                 f'base lente, base neuve, ancien compte rendu : ni panne, ni contrôle qualité accusé à tort ({vu_})')
        verifier([b for b, x in fiches.items() if x['causes']] == ['FICHE6'], f'une cause pour la seule base en panne ({fiches})')
        q("DELETE FROM sessions WHERE mountpoint LIKE 'FICHE%'; DELETE FROM telemetry WHERE mountpoint LIKE 'FICHE%'; DELETE FROM bases WHERE mountpoint LIKE 'FICHE%'")
    finally:
        code = h.arreter()
    verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')

    print('== 6 bis. La deuxième personne est prévenue pour l\'alerte arrivée après l\'affichage')
    srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Crochet)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    # Une installation sans les fiches : seulement le manuel.
    shutil.copytree(page.DEPOT / 'docs' / 'manuel', racine / 'image' / 'manuel')
    h = socle.Hub(a.c, base_url, DB, racine / 'b', {'ADMIN_PASSWORD': ADMIN, 'MH_POLLER': str(a.poller), 'ALERT_WEBHOOK_PRIVE': '1',
                                                    'MH_MANUEL_DIR': str(racine / 'image' / 'manuel')})
    try:
        verifier(h.attendre(), 'le hub démarre sans les fiches d\'incident')
        jeton = login(h.port, 'admin', ADMIN, None)[1]['token']
        d = lire(jeton)[1]
        verifier(d['fiches'] == [] and socle_page(h.port, '/manuel/incidents/base-muette')[0] == 404
                 and 'fiche d\'incident non servie' in h.texte(), 'fiches absentes : ni proposées ni servies, dit au journal')
        st, _ = requete(h.port, 'PUT', '/api/v1/alert-escalation', {'enabled': True, 'delay_min': 30, 'critical_only': True, 'email': '',
                        'webhook': f'http://127.0.0.1:{srv.server_address[1]}/essai'}, jeton=jeton)
        verifier(st == 200 and lire(jeton)[1]['escalade'] == {'allumee': True, 'delai_min': 30, 'critiques_seules': True},
                 f'escalade allumée, et la page le sait ({st})')
        recente = alerte('essai:recente', age_min=10)
        appelees = lambda: q("SELECT coalesce(string_agg(a.key, ',' ORDER BY a.key), '') FROM alert_escalations x"  # noqa: E731
                             " JOIN alerts a ON a.id = x.alert_id WHERE a.key LIKE 'essai:%'")
        verifier(jusqua(lambda: appelees() != ''), 'la deuxième personne est prévenue')
        verifier(appelees() == 'essai:tard', f'pour l\'alerte jamais affichée, pas pour les deux vues ({appelees()})')
        dit = {y['cle']: y['deuxieme'] for x in lire(jeton)[1]['dossiers'] for y in x['alertes'] if y.get('cle', '').startswith('essai:')}
        parti, prevu = dit.get('essai:tard') or {}, dit.get('essai:recente') or {}
        verifier(set(dit) == {'essai:a', 'essai:b', 'essai:tard', 'essai:recente'} and dit['essai:a'] is None and dit['essai:b'] is None
                 and parti.get('fait') is True and 0 <= parti['s'] < 90, f'la page dit que le message est parti, et rien pour les deux vues ({dit})')
        verifier(prevu.get('fait') is False and 1100 < prevu['s'] <= 1200, f'et dans combien de temps le suivant peut partir ({prevu})')
        requete(h.port, 'POST', f'/api/v1/alerts/{recente}/ack', jeton=jeton)
        dit = {y['cle']: y['deuxieme'] for x in lire(jeton)[1]['dossiers'] for y in x['alertes'] if y.get('cle', '').startswith('essai:')}
        verifier(dit['essai:recente'] is None, 'une fois vue, plus de message prévu pour elle')
        # Le poller a pu ouvrir les mêmes alertes pendant le contrôle de l'escalade.
        # Réinstaller en une transaction le seul incident étudié dans cette base jetable.
        q("DELETE FROM alerts; DELETE FROM telemetry;"
          " UPDATE bases SET last_seen_at = CASE WHEN mountpoint <= 'ESSAI100' THEN now() - interval '2 hours' ELSE now() END;"
          " INSERT INTO alerts (key, level, source, mountpoint, message, opened_at)"
          " SELECT 'base:silent:' || mountpoint, 'critical', 'essai', mountpoint, 'aucune source connectée',"
          " now() - interval '119 minutes' FROM bases WHERE mountpoint <= 'ESSAI100'")
        groupes = [x for x in lire(jeton)[1]['dossiers'] if x['sorte'] == 'groupe']
        verifier(len(groupes) == 1 and groupes[0]['cause']['certitude'] == 'possible',
                 'groupe sans comptes rendus avec le poller en service')
        q("INSERT INTO alerts (key, level, source, message, opened_at, resolved_at) VALUES"
          " ('caster:down', 'critical', 'essai', 'caster', now() - interval '121 minutes', now() - interval '8 seconds')")
        dossiers = lire(jeton)[1]['dossiers']
        verifier(not any(x['sorte'] == 'groupe' for x in dossiers) and any(
            x['sorte'] == 'caster' and x['n_bases'] == 100 and any(p['code'] == 'rebranchement' for p in x['cause']['preuves'])
            for x in dossiers), 'retour du caster avec le poller en service, attendre les Stations')
    finally:
        code = h.arreter()
        srv.shutdown()
        srv.server_close()
    verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du second hub')


def socle_page(port, chemin, envoi=None, tetes=None):
    """(statut, corps en texte) d'une page, sans compte. envoi : corps JSON d'un POST."""
    import urllib.error
    import urllib.request

    class SansSuivre(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, *a):
            return None
    try:
        r = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', data=None if envoi is None else json.dumps(envoi).encode(),
                                   headers={'Content-Type': 'application/json', **(tetes or {})})
        with urllib.request.build_opener(SansSuivre).open(r, timeout=60) as r:
            return r.status, r.read().decode()
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode(errors='replace')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, type=lambda s: Path(s).resolve(), help='mh-backoffice (assainisseurs)')
    ap.add_argument('--poller', required=True, type=lambda s: Path(s).resolve(), help='mh-poller')
    ap.add_argument('--moteur', required=True, type=lambda s: Path(s).resolve(), help='mh-interne-essai (table des sortes)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    with tempfile.TemporaryDirectory(prefix='essai-a-faire-') as d:
        jouer(a, base_url, Path(d))
    echecs = ECHECS + socle.ECHECS
    print(f'page « À faire » : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
