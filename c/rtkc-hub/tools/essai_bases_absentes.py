#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Bases « proxy » absentes de la table des sources (propres au hub C, migration 0185), de bout en bout.

Le hub C (assainisseurs) démarre sur une base vide jetable, sur 127.0.0.1, avec son mh-poller et un
faux caster (tools/faux_caster.c). La table des sources du faux caster contient 3 bases locales
(table « LOCAL », LOC1 et LOC2 diffusent, LOC3 est muette) et 50 entrées relayées d'un caster amont
fictif (R001 à R050, « amont.exemple.invalid », jamais contacté). Chaque phase relance le hub, dont
le poller fait son premier tour tout de suite ; l'horloge d'essai du poller
(MH_ESSAI_DECALAGE_HORLOGE_S) avance le temps sans attendre.

  1. par défaut : aucune entrée relayée enregistrée comme base (0 base proxy) ; « 3 bases » ;
     réglage annoncé (relayees faux, 7 jours, défaut) ; droits du réglage (sans compte 401, lecteur
     403, opérateur 403) ; corps refusés (0 jour, 366 jours, texte, champ inconnu) ;
  2. ancien comportement allumé par l'administrateur (journal de modération) : 50 bases proxy
     enregistrées, toutes présentes ; « 53 bases » ; des alertes ouvertes sur R001 à R005 ;
  3. relais coupé (table des sources : les 3 locales seulement) : rien d'absent tout de suite ; à
     J+8 avec une durée réglée à 10 jours : toujours rien ; durée remise à 7 jours : les 50 deviennent
     absentes, leurs alertes sont closes avec leur raison, elles sortent de « bases du réseau »
     (bases-live : 3 bases, 50 absentes), de la disponibilité et de la surveillance ; rien n'est
     supprimé ; GET /api/v1/bases-absentes les liste avec leur dernière présence ;
  4. archivage d'un clic (DELETE) puis rétablissement (POST …/state) d'une absente ; elle reste
     dans la liste des absentes ;
  5. retour : R002 réapparaît dans la table des sources → n'est plus absente, comptée de nouveau ;
  6. alertes d'une base archivée : réglage « fermer_alertes » coupé (comportement du Rust) puis
     rallumé ; par l'application (LOC3, alerte « base:silent » ouverte) → close
     tout de suite avec la raison « base archivée », compteurs à jour ; par du SQL direct (LOC2,
     alerte ouverte) → close au tour suivant du poller ; LOC3 remise en service → la surveillance
     reprend (nouvelle alerte « base:silent:LOC3 ») ;
  7. Vigie (Chromium, français et anglais) : scripts/test-hub-vigie-bases-absentes.cjs.

Lancé par « make essai-bases-absentes » sous tools/base_jetable.sh. Rien ne sort de la machine.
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

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402
from essai_journaux_d4 import requete, login  # noqa: E402
from essai_donnees_simultanes import faux_caster, attendre_lignes  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0007'
DB = 'essai_bases_absentes'
ECHECS = []
JOUR = 86400
DEPOT = Path(__file__).resolve().parents[3]


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


def table_sources(relayees):
    locales = {f'LOC{i}': {'str': f'STR;LOC{i};Locale {i};RTCM 3.3;;2;GPS;RES;FRA;45.{i};5.0;0;0', 'lat': 45.0 + i / 10,
                           'lon': 5.0} for i in (1, 2, 3)}
    tables = [{'host': 'LOCAL', 'port': 2101, 'mountpoints': locales}]
    if relayees:
        tables.append({'host': 'amont.exemple.invalid', 'port': 2101, 'mountpoints': {
            m: {'str': f'STR;{m};Amont {m};RTCM 3.2;;2;GPS;AMONT;BEL;50.5;4.25;0;0', 'lat': 50.5, 'lon': 4.25}
            for m in relayees}})
    return tables


class Essai:
    def __init__(self, args, base_url, racine):
        self.args, self.base_url, self.racine = args, base_url, racine
        self.q = lambda sql: socle.psql(base_url, DB, sql)  # noqa: E731
        self.journaux = []
        self.h = None
        self.dossier_fc = racine / 'caster-faux'

    def caster(self, relayees):
        (self.dossier_fc / 'sourcetables').write_text(json.dumps(table_sources(relayees)))

    def lectures(self):
        j = self.racine / 'faux-caster.journal'
        return j.read_text(errors='replace').count('GET sourcetables') if j.exists() else 0

    def hub(self, decalage=0):
        """(Re)lance le hub et attend le premier tour de la boucle de la minute de son poller : une
        nouvelle lecture de /sourcetables au faux caster, puis le temps d'écrire en base."""
        if self.h:
            self.arreter()
        avant = self.lectures()
        extra = {'ADMIN_PASSWORD': ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32',
                 'CASTER_ADM_PORT': str(self.port_fc), 'MH_POLLER': str(Path(self.args.poller).resolve())}
        if decalage:
            extra['MH_ESSAI_DECALAGE_HORLOGE_S'] = str(decalage)
        self.h = socle.Hub(Path(self.args.c).resolve(), self.base_url, DB, self.racine / f'hub{len(self.journaux)}', extra)
        self.journaux.append(self.h)
        verifier(self.h.attendre(), f'le hub démarre (horloge d\'essai +{decalage // JOUR} j)')
        fin = time.time() + 60
        while time.time() < fin and self.lectures() <= avant:
            time.sleep(0.2)
        verifier(self.lectures() > avant, 'le poller a lu la table des sources')
        time.sleep(5)

    def arreter(self):
        code = self.h.arreter()
        verifier(code == 0, f'arrêt propre du hub (code {code})')
        self.h = None


def jouer(args, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {DB}')
    e = Essai(args, base_url, racine)
    q = e.q
    relayees = [f'R{i:03d}' for i in range(1, 51)]
    source = lambda i, mp: {'id': i, 'type': 'source', 'mountpoint': mp, 'ip': f'192.0.2.{i}',  # noqa: E731
                            'received_bytes': 10, 'start': '2026-11-20T01:00:00Z'}
    fc, e.port_fc, log_fc = faux_caster(Path(args.c).resolve().parent / 'faux-caster', e.dossier_fc,
                                        {'41': source(41, 'LOC1'), '42': source(42, 'LOC2')})
    (e.dossier_fc / 'rtcm').write_text('{}')
    (e.dossier_fc / 'livesources').write_text(json.dumps({'LOCAL': {'hostname': 'caster', 'livesources': {
        'a': {'mountpoint': 'LOC1', 'state': 'RUNNING'}, 'b': {'mountpoint': 'LOC2', 'state': 'RUNNING'}}}}))
    e.caster(relayees)
    try:
        e.hub()
        st, js = login(e.h.port, 'admin', ADMIN, '198.51.100.50')
        admin = js['token'] if st == 200 and js else ''
        verifier(bool(admin), 'connexion de l\'administrateur')
        for nom, role in (('lecteur.ba', 'viewer'), ('equipe.ba', 'operator')):
            st, _ = requete(e.h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role}, jeton=admin)
            verifier(st == 200, f'compte {nom} ({role}) créé ({st})')
        q("INSERT INTO bases (mountpoint, origin, state, country, lat, lon) VALUES"
          " ('LOC1', 'local', 'active', 'FRA', 45.1, 5.0), ('LOC2', 'local', 'active', 'FRA', 45.2, 5.0),"
          " ('LOC3', 'local', 'active', 'FRA', 45.3, 5.0)")
        q("INSERT INTO settings (key, value) VALUES ('collecte:disponibilite', '{\"actif\": true}')")
        e.hub()
        jt = lambda nom: (login(e.h.port, nom, MDP, '198.51.100.51')[1] or {}).get('token', '')  # noqa: E731
        admin = (login(e.h.port, 'admin', ADMIN, '198.51.100.50')[1] or {}).get('token', '')
        lect, oper = jt('lecteur.ba'), jt('equipe.ba')

        print('== 1. par défaut : aucune entrée relayée enregistrée comme base')
        verifier(q("SELECT count(*) FROM bases WHERE origin = 'proxy'") == '0',
                 'aucune base proxy créée depuis les 50 entrées relayées')
        verifier(q("SELECT count(*) FROM base_sourcetable_presence") == '0', 'aucune présence à suivre')
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-live', jeton=admin)
        verifier(st == 200 and js.get('bases_total') == 3 and js.get('absentes') == 0 and js.get('absentes_mp') == [],
                 f'bases-live : 3 bases, 0 absente ({st}, {js and {k: js.get(k) for k in ("bases_total", "absentes")}})')
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-absentes', jeton=lect)
        verifier(st == 200 and js == {'reglage': {'relayees': False, 'absence_jours': 7, 'fermer_alertes': True, 'origine': 'defaut',
                                                  'illisible': False},
                                      'total': 0, 'items': []}, f'bases-absentes : réglage par défaut, liste vide ({st}, {js})')
        st, _ = requete(e.h.port, 'GET', '/api/v1/bases-absentes')
        verifier(st == 401, f'liste sans compte : 401 ({st})')
        R = '/api/v1/bases-absentes/settings'
        st, _ = requete(e.h.port, 'PUT', R, {'relayees': True})
        verifier(st == 401, f'réglage sans compte : 401 ({st})')
        for qui, j in (('lecteur', lect), ('opérateur', oper)):
            st, _ = requete(e.h.port, 'PUT', R, {'relayees': True}, jeton=j)
            verifier(st == 403, f'réglage par un {qui} : 403 ({st})')
        for corps in ({'absence_jours': 0}, {'absence_jours': 366}, {'absence_jours': 'sept'}, {'relayees': 'oui'},
                      {'fermer_alertes': 1}, {'autre': 1}, {'absence_jours': 2.5}, [1]):
            st, _ = requete(e.h.port, 'PUT', R, corps, jeton=admin)
            verifier(st in (400, 422), f'corps {corps} refusé ({st})')
        verifier(q("SELECT count(*) FROM settings WHERE key = 'bases:table_sources'") == '0', 'aucun réglage écrit par les refus')

        print('== 2. ancien comportement allumé : entrées relayées enregistrées')
        st, js = requete(e.h.port, 'PUT', R, {'relayees': True}, jeton=admin)
        verifier(st == 200 and js == {'relayees': True, 'absence_jours': 7, 'fermer_alertes': True, 'origine': 'reglage', 'illisible': False},
                 f'réglage allumé ({st}, {js})')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'bases_table_sources'"
                   " AND details->'apres'->>'relayees' = 'true'") == '1', 'réglage noté au journal de modération')
        e.hub()
        v = attendre_lignes(q, "SELECT count(*) FROM base_sourcetable_presence WHERE absent_since IS NULL",
                            lambda v: v == '50', delai=30)
        verifier(q("SELECT count(*) FROM bases WHERE origin = 'proxy' AND state = 'active'") == '50',
                 '50 bases proxy enregistrées (ancien comportement)')
        verifier(v == '50', f'50 présences notées, aucune absente ({v})')
        verifier(q("SELECT count(*) FROM bases WHERE origin = 'proxy' AND mountpoint LIKE 'LOC%'") == '0',
                 'les entrées de la table LOCAL ne deviennent jamais des bases proxy')
        q("INSERT INTO alerts (key, level, source, mountpoint, message) SELECT 'essai:' || mountpoint, 'warning', 'essai',"
          " mountpoint, 'alerte d''essai' FROM bases WHERE mountpoint IN ('R001', 'R002', 'R003', 'R004', 'R005')")
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-live', jeton=admin)
        verifier(st == 200 and js.get('bases_total') == 53 and js.get('absentes') == 0, f'bases-live : 53 bases ({js and js.get("bases_total")})')

        print('== 3. relais coupé : absentes après la durée réglée')
        e.caster(None)
        e.hub()
        verifier(q("SELECT count(*) FROM base_sourcetable_presence WHERE absent_since IS NOT NULL") == '0',
                 'tout de suite : aucune absente')
        st, js = requete(e.h.port, 'PUT', R, {'absence_jours': 10}, jeton=admin)
        verifier(st == 200 and js.get('relayees') is True and js.get('absence_jours') == 10, f'durée réglée à 10 jours ({js})')
        e.hub(8 * JOUR)
        verifier(q("SELECT count(*) FROM base_sourcetable_presence WHERE absent_since IS NOT NULL") == '0',
                 'J+8, durée 10 jours : aucune absente')
        st, js = requete(e.h.port, 'PUT', R, {'absence_jours': 7}, jeton=admin)
        verifier(st == 200 and js.get('absence_jours') == 7, 'durée remise à 7 jours')
        ouvertes_avant = q("SELECT count(*) FROM alerts WHERE resolved_at IS NULL")
        e.hub(8 * JOUR)
        v = attendre_lignes(q, "SELECT count(*) FROM base_sourcetable_presence WHERE absent_since IS NOT NULL",
                            lambda v: v == '50', delai=60)
        verifier(v == '50', f'J+8, durée 7 jours : les 50 entrées relayées sont absentes ({v})')
        verifier(q("SELECT count(*) FROM bases WHERE origin = 'proxy'") == '50'
                 and q("SELECT count(*) FROM bases WHERE origin = 'proxy' AND state = 'active'") == '50',
                 'rien n\'est supprimé ni archivé automatiquement')
        v = attendre_lignes(q, "SELECT count(*) FROM alerts WHERE key LIKE 'essai:R%' AND resolved_at IS NULL",
                            lambda v: v == '0', delai=30)
        verifier(v == '0', f'alertes des absentes closes ({v} ouvertes)')
        verifier(q("SELECT count(*) FROM alerts WHERE key LIKE 'essai:R%' AND data->'fermeture'->>'raison'"
                   " = 'base absente de la table des sources'") == '5', 'raison de la fermeture notée')
        print(f'      (alertes ouvertes avant : {ouvertes_avant}, après : {q("SELECT count(*) FROM alerts WHERE resolved_at IS NULL")})')
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-live', jeton=admin)
        verifier(st == 200 and js.get('bases_total') == 3 and js.get('absentes') == 50 and len(js.get('absentes_mp') or []) == 50
                 and not any(str(i.get('mountpoint')).startswith('R') for i in js.get('items') or [])
                 and js.get('bases_live') == 2 and js.get('bases_silent') == 1,
                 f'bases-live : 3 bases (2 diffusent, 1 muette), 50 absentes à part ({js and {k: js.get(k) for k in ("bases_total", "bases_live", "bases_silent", "absentes")}})')
        st, ov = requete(e.h.port, 'GET', '/api/v1/overview?unacked=true', jeton=admin)
        verifier(st == 200 and ov.get('bases_comptees') == 3,
                 f'en-tête de Vigie : 3 bases, comme l’accueil, sans les 50 absentes ({ov and ov.get("bases_comptees")})')
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-absentes', jeton=lect)
        it = (js or {}).get('items') or []
        verifier(st == 200 and js.get('total') == 50 and [i['mountpoint'] for i in it] == relayees
                 and all(i['listed_at'] and i['absent_since'] and i['state'] == 'active' and i['country'] == 'BEL' for i in it),
                 f'bases-absentes : 50 entrées, dernière présence et date d\'absence ({st}, {js and js.get("total")})')
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-compact?seuil=1', jeton=admin)
        verifier(st == 200 and js.get('grand') == 1 and js.get('bases_total') == 3 and js.get('absentes') == 50,
                 f'bases-compact (grand réseau) : absentes hors des lignes ({js and {k: js.get(k) for k in ("bases_total", "absentes")}})')
        av = q("SELECT COALESCE(sum(polls), 0) FROM base_activity_15min WHERE mountpoint LIKE 'R%'")
        lv = q("SELECT COALESCE(sum(polls), 0) FROM base_activity_15min WHERE mountpoint = 'LOC1'")
        time.sleep(12)
        verifier(q("SELECT COALESCE(sum(polls), 0) FROM base_activity_15min WHERE mountpoint LIKE 'R%'") == av
                 and int(q("SELECT COALESCE(sum(polls), 0) FROM base_activity_15min WHERE mountpoint = 'LOC1'")) > int(lv),
                 'disponibilité : les absentes ne sont plus relevées, les locales si')
        st, js = requete(e.h.port, 'GET', '/api/v1/stats/availability?hours=24', jeton=admin)
        pays = [c.get('country') for c in (js or {}).get('by_country') or []]
        verifier(st == 200 and 'BEL' not in pays and 'FRA' in pays, f'disponibilité du réseau sans les absentes ({st}, {pays})')
        verifier('base(s) proxy absente(s)' in e.h.texte(), 'passage en absente journalisé par le poller')

        print('== 4. archiver et rétablir une absente')
        st, _ = requete(e.h.port, 'DELETE', '/api/v1/bases/R001', jeton=lect)
        verifier(st == 403, f'archivage par un lecteur : 403 ({st})')
        st, js = requete(e.h.port, 'DELETE', '/api/v1/bases/R001', jeton=admin)
        verifier(st == 200 and js.get('state') == 'archived', f'R001 archivée d\'un clic ({st})')
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-absentes', jeton=admin)
        r1 = [i for i in (js or {}).get('items') or [] if i['mountpoint'] == 'R001']
        verifier(js.get('total') == 50 and r1 and r1[0]['state'] == 'archived', 'R001 reste dans la liste, « archivée »')
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-live', jeton=admin)
        verifier(js.get('absentes') == 49 and js.get('bases_total') == 3, f'bases-live : 49 absentes non archivées ({js.get("absentes")})')
        st, js = requete(e.h.port, 'POST', '/api/v1/bases/R001/state', {'state': 'active'}, jeton=admin)
        verifier(st == 200 and js.get('state') == 'active', f'R001 rétablie ({st})')
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-live', jeton=admin)
        verifier(js.get('absentes') == 50 and js.get('bases_total') == 3, 'rétablie, elle reste absente (hors des comptes)')

        print('== 5. retour dans la table des sources')
        e.caster(['R002'])
        # Alerte laissée ouverte par un mh-poller arrêté pendant la panne du caster.
        q("INSERT INTO alerts (key, level, source, message) VALUES ('caster:down', 'critical', 'caster', 'caster injoignable : essai')")
        e.hub(8 * JOUR)
        v = attendre_lignes(q, "SELECT count(*) FROM alerts WHERE key = 'caster:down' AND resolved_at IS NULL",
                            lambda v: v == '0', delai=30)
        verifier(v == '0', 'caster revenu pendant l\'arrêt du hub : son alerte se ferme au démarrage')
        v = attendre_lignes(q, "SELECT count(*) FROM base_sourcetable_presence WHERE absent_since IS NOT NULL",
                            lambda v: v == '49', delai=60)
        verifier(v == '49' and q("SELECT absent_since IS NULL FROM base_sourcetable_presence WHERE mountpoint = 'R002'") == 't',
                 f'R002 de retour : plus absente ({v})')
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-live', jeton=admin)
        verifier(js.get('bases_total') == 4 and js.get('absentes') == 49, f'bases-live : 4 bases, 49 absentes ({js.get("bases_total")})')
        verifier('de retour' in e.h.texte(), 'retour journalisé par le poller')

        print('== 6. alertes d\'une base archivée')
        v = attendre_lignes(q, "SELECT count(*) FROM alerts WHERE key = 'base:silent:LOC3' AND resolved_at IS NULL",
                            lambda v: v == '1', delai=60)
        verifier(v == '1', 'LOC3 (locale muette) : alerte « base:silent » ouverte')
        q("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES"
          " ('essai:LOC3', 'warning', 'essai', 'LOC3', 'alerte d''essai'),"
          " ('essai:LOC2', 'critical', 'essai', 'LOC2', 'alerte d''essai')")
        # Réglage « fermer_alertes » coupé (comportement du hub Rust, celui du banc) : l'archivage
        # laisse les alertes ouvertes ; rallumé (défaut), le tour suivant du poller les ferme.
        q("INSERT INTO bases (mountpoint, origin, state) VALUES ('LOC9', 'local', 'active')")
        q("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES"
          " ('essai:LOC9', 'warning', 'essai', 'LOC9', 'alerte d''essai')")
        st, js = requete(e.h.port, 'PUT', R, {'fermer_alertes': False}, jeton=admin)
        verifier(st == 200 and js.get('fermer_alertes') is False and js.get('relayees') is True, f'fermeture des alertes coupée ({js})')
        st, _ = requete(e.h.port, 'DELETE', '/api/v1/bases/LOC9', jeton=admin)
        verifier(st == 200 and q("SELECT count(*) FROM alerts WHERE key = 'essai:LOC9' AND resolved_at IS NULL") == '1',
                 'réglage coupé : LOC9 archivée, son alerte reste ouverte (comme le Rust)')
        st, js = requete(e.h.port, 'PUT', R, {'fermer_alertes': True}, jeton=admin)
        verifier(st == 200 and js.get('fermer_alertes') is True, 'fermeture des alertes rallumée')
        verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'bases_table_sources'"
                   " AND details->'apres'->>'fermer_alertes' = 'false'") == '1', 'coupure notée au journal de modération')
        e.hub()
        v = attendre_lignes(q, "SELECT count(*) FROM alerts WHERE key = 'essai:LOC9' AND resolved_at IS NULL",
                            lambda v: v == '0', delai=60)
        verifier(v == '0' and q("SELECT data->'fermeture'->>'raison' FROM alerts WHERE key = 'essai:LOC9'") == 'base archivée',
                 'réglage rallumé : alerte de LOC9 close au tour du poller, raison notée')
        v = attendre_lignes(q, "SELECT count(*) FROM alerts WHERE key = 'base:silent:LOC3' AND resolved_at IS NULL",
                            lambda v: v == '1', delai=60)
        st, ov = requete(e.h.port, 'GET', '/api/v1/overview', jeton=admin)
        avant = sum((ov or {}).get('alerts_open', {}).values()) if st == 200 else -1
        st, js = requete(e.h.port, 'DELETE', '/api/v1/bases/LOC3', jeton=oper)
        verifier(st == 200 and js.get('state') == 'archived', f'LOC3 archivée par l\'application ({st})')
        verifier(q("SELECT count(*) FROM alerts WHERE mountpoint = 'LOC3' AND resolved_at IS NULL") == '0',
                 'LOC3 : plus aucune alerte ouverte, tout de suite')
        verifier(q("SELECT count(*) FROM alerts WHERE key IN ('base:silent:LOC3', 'essai:LOC3')"
                   " AND resolved_at IS NOT NULL AND data->'fermeture'->>'raison' = 'base archivée'") == '2',
                 'fermeture datée, raison « base archivée »')
        st, ov = requete(e.h.port, 'GET', '/api/v1/overview', jeton=admin)
        apres = sum((ov or {}).get('alerts_open', {}).values())
        verifier(apres == avant - 2, f'compteur des alertes ouvertes à jour ({avant} → {apres})')
        st, al = requete(e.h.port, 'GET', '/api/v1/alerts?open=true&limit=200', jeton=admin)
        verifier(st == 200 and not any(a.get('mountpoint') == 'LOC3' for a in al or []), 'cloche : aucune alerte de LOC3')
        q("BEGIN; SELECT set_config('hub.actor', 'operator', true), set_config('hub.reason', 'essai SQL', true);"
          " UPDATE bases SET state = 'archived', updated_at = now() WHERE mountpoint = 'LOC2'; COMMIT;")
        verifier(q("SELECT data->>'by' FROM station_events WHERE mountpoint = 'LOC2' AND type = 'state_changed'"
                   " ORDER BY seq DESC LIMIT 1") == 'operator', 'archivage SQL direct vu par le déclencheur (station_on_base_update)')
        e.hub()
        v = attendre_lignes(q, "SELECT count(*) FROM alerts WHERE mountpoint = 'LOC2' AND resolved_at IS NULL",
                            lambda v: v == '0', delai=60)
        verifier(v == '0' and q("SELECT data->'fermeture'->>'raison' FROM alerts WHERE key = 'essai:LOC2'") == 'base archivée',
                 f'LOC2 archivée par du SQL direct : alerte close par le poller, raison notée ({v})')
        st, js = requete(e.h.port, 'POST', '/api/v1/bases/LOC3/state', {'state': 'active'}, jeton=oper)
        verifier(st == 200 and js.get('state') == 'active', f'LOC3 remise en service ({st})')
        e.hub()
        v = attendre_lignes(q, "SELECT count(*) FROM alerts WHERE key = 'base:silent:LOC3' AND resolved_at IS NULL",
                            lambda v: v == '1', delai=60)
        verifier(v == '1', 'LOC3 remise en service : la surveillance reprend (alerte « base:silent » rouverte)')
        q("UPDATE bases SET state = 'active' WHERE mountpoint = 'LOC2'")

        print('== 7. Vigie (Chromium, français et anglais)')
        nav = os.environ.get('CSP_CHROME') or shutil.which('google-chrome') or ''
        env = dict(os.environ, CSP_CHROME=nav) if nav else dict(os.environ)
        r = subprocess.run(['node', str(DEPOT / 'scripts' / 'test-hub-vigie-bases-absentes.cjs'), '--hub',
                            f'http://127.0.0.1:{e.h.port}', '--mdp', ADMIN], env=env, timeout=300)
        verifier(r.returncode == 0, f'Vigie : Accueil et Bases, français et anglais (code {r.returncode})')
        st, js = requete(e.h.port, 'GET', '/api/v1/bases-absentes', jeton=admin)
        verifier(js and js.get('total') == 49, 'après Vigie : toujours 49 absentes, rien supprimé')
    finally:
        if e.h:
            e.arreter()
        fc.send_signal(signal.SIGTERM)
        try:
            fc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            fc.kill()
        log_fc.close()
    for i, h in enumerate(e.journaux):
        socle.ECHECS.clear()
        socle.sans_rapport_assainisseur(h.texte(), f'journal du hub et du poller ({i + 1})')
        ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--poller', required=True, help='mh-poller (assainisseurs)')
    args = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    racine = Path(tempfile.mkdtemp(prefix='essai-bases-absentes-'))
    try:
        jouer(args, base_url, racine)
    finally:
        if ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_bases_absentes : {len(ECHECS)} échec(s)')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
