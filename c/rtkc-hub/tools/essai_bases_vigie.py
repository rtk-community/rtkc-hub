#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Données des bases pour les maquettes Vigie (chantier « données B »), PROPRES AU HUB C, de bout
en bout : le hub C (assainisseurs) sur une base vide jetable, sur 127.0.0.1, avec un faux caster
local (API d'administration) ; rien ne sort de la machine.

Partie « bases qui diffusent » (GET /api/v1/bases-live) : comptes et liste d'après /livesources du
caster, filtres `live` et `origin`, droits (sans compte 401, propriétaire limité à ses bases),
caster injoignable (null partout, jamais de valeur devinée), paramètre illisible (400), rien
d'écrit en base.

Partie « journal des bases » (GET/PUT /api/v1/bases-settings, GET /api/v1/bases/{mp}/events) :
réglage désactivé par défaut (rien n'est noté), droits (lecture pour le personnel, réglage pour un
administrateur, propriétaire refusé), activation notée au journal de modération, auteur noté pour
un changement d'état, une position saisie et un levé adopté, auteur de la validation rendu,
évènements fusionnés et triés, limite, base inconnue, désactivation qui efface tout. La purge à
182 jours de base_journal est prouvée par « make essai-conservation ».

Partie « situation de l'antenne » (GET /api/v1/bases-extras, PUT /api/v1/bases/{mp}/situation) :
liste fermée, droits (équipe, propriétaire de la base seulement, lecteur refusé), base inconnue,
valeurs refusées sans rien changer, comptes par situation et filtres, effacement par null noté au
journal des bases, situation effacée avec la base.

Partie « hauteur des bases » (GET /api/v1/bases-extras) : hauteur ellipsoïdale calculée depuis la
position de référence (comparée à un calcul indépendant), null sans position plausible, filtres
alt_min et alt_max (bornes incluses, bases sans hauteur écartées), filtre illisible refusé.

Partie « Prévenir le propriétaire » (POST /api/v1/bases/{mp}/notify-owner), avec un faux serveur
SMTP local : désactivé par défaut (403, rien d'envoyé), activation journalisée, droits (équipe
seulement), messages refusés, base inconnue, sans propriétaire ou sans adresse, courriel reçu par le
propriétaire avec la base et le message, adresse jamais rendue ni journalisée, envoi noté, un envoi
par heure (429 et délai), échec d'envoi noté sans compter dans la limite, envois rendus dans les
évènements, désactivation qui efface les envois notés.

Partie « récepteurs d'une Station » (GET /api/v1/bases/{mp}/receivers) : base seule sans
appairage, groupe tiré de la demande d'appairage acceptée (ordre, base disparue écartée, demande
refusée ignorée), récepteur déclaré, dernière télémétrie, dernier ciel (C/N0 moyen), données
illisibles sans erreur, droits.

Partie « région des bases » (GET /api/v1/bases-extras) : pays, région et département déduits des
fonds de carte livrés avec le hub sur des lieux connus (Nantes, Paris, Bruxelles), rien en pleine
mer, filtre ?region=.

Lancé par « make essai-bases-vigie » sous tools/base_jetable.sh.
"""
import argparse
import http.server
import json
import math
import os
import socket
import sys
import tempfile
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseFactice-0003'
ECHECS = []


def verifier(cond, quoi):
    print(('ok    ' if cond else 'ÉCHEC ') + quoi)
    if not cond:
        ECHECS.append(quoi)


class FauxCaster:
    """API d'administration du caster réduite à ce que l'essai lit : /adm/api/v1/<quoi>. `docs` :
    réponse JSON par nom ; `en_panne` : 500 partout."""

    def __init__(self):
        self.docs = {}
        self.en_panne = False
        self.vus = []
        fc = self

        class Gestion(http.server.BaseHTTPRequestHandler):
            def do_GET(self):  # noqa: N802
                quoi = self.path.split('?', 1)[0].rsplit('/', 1)[-1]
                fc.vus.append(quoi)
                if fc.en_panne or quoi not in fc.docs:
                    self.send_response(500 if fc.en_panne else 404)
                    self.send_header('Content-Length', '0')
                    self.end_headers()
                    return
                corps = json.dumps(fc.docs[quoi]).encode()
                self.send_response(200)
                self.send_header('Content-Type', 'application/json')
                self.send_header('Content-Length', str(len(corps)))
                self.end_headers()
                self.wfile.write(corps)

            do_POST = do_GET  # noqa: N815

            def log_message(self, *a):
                pass

        self.srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Gestion)
        self.port = self.srv.server_address[1]
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()

    def arreter(self):
        self.srv.shutdown()


def tables_ecrites(q):
    """Nombre de lignes de chaque table que l'essai ne remplit pas lui-même (rien ne doit s'y ajouter)."""
    return q("SELECT count(*) FROM settings") + '/' + q("SELECT count(*) FROM moderation_log")


def partie_bases_live(h, fc, q, admin, proprio, id_proprio):
    q("INSERT INTO bases (mountpoint, origin, state, owner_id, last_seen_at) VALUES"
      " ('QVNT', 'local', 'active', NULL, now()),"
      " ('BRSL', 'local', 'active', NULL, now() - interval '7 hours'),"
      f" ('MIEN', 'local', 'active', {id_proprio}, now() - interval '90 seconds'),"
      f" ('MIE2', 'local', 'validation', {id_proprio}, NULL),"
      " ('LOIN', 'remote', 'active', NULL, now()),"
      " ('VIEL', 'local', 'archived', NULL, now())")
    avant = tables_ecrites(q)
    fc.docs['livesources'] = {
        'LOCAL': {'hostname': 'caster', 'livesources': {
            'a': {'mountpoint': 'QVNT', 'state': 'RUNNING', 'type': 'source'},
            'b': {'mountpoint': 'MIEN', 'state': 'RUNNING'},
            'c': {'mountpoint': 'BRSL', 'state': 'INIT'},
            'd': {'mountpoint': 'VIEL', 'state': 'RUNNING'},
            'e': {'mountpoint': 'INCONNUE', 'state': 'RUNNING'}}},
        'NOEUD2': {'livesources': {'LOIN': {'state': 'RUNNING'}}}}

    st, js = requete(h.port, 'GET', '/api/v1/bases-live')
    verifier(st == 401, 'bases-live : sans compte, 401')

    st, js = requete(h.port, 'GET', '/api/v1/bases-live', jeton=admin)
    verifier(st == 200 and js is not None, 'bases-live : 200 pour un administrateur')
    js = js or {}
    verifier(js.get('caster_up') is True, 'caster joignable')
    verifier(js.get('bases_total') == 5, 'bases non archivées : 5 (VIEL archivée exclue)')
    verifier(js.get('bases_live') == 3, 'bases qui diffusent : 3 (QVNT, MIEN, LOIN ; BRSL en INIT ne compte pas)')
    verifier(js.get('bases_silent') == 2, 'bases muettes : 2 (BRSL, MIE2)')
    items = {i['mountpoint']: i for i in js.get('items', [])}
    verifier(sorted(items) == ['BRSL', 'LOIN', 'MIE2', 'MIEN', 'QVNT'], 'liste triée des bases non archivées, sans source inconnue')
    verifier([i['mountpoint'] for i in js.get('items', [])] == sorted(items), 'ordre alphabétique')
    verifier(items.get('QVNT', {}).get('live') is True and items['QVNT'].get('silent_s') is None,
             'QVNT diffuse, pas de durée de silence')
    b = items.get('BRSL', {})
    verifier(b.get('live') is False and isinstance(b.get('silent_s'), int) and 7 * 3600 - 5 <= b['silent_s'] <= 7 * 3600 + 120,
             f"BRSL muette depuis environ 7 h ({b.get('silent_s')} s)")
    verifier(items.get('MIE2', {}).get('live') is False and items['MIE2'].get('silent_s') is None,
             'MIE2 muette, jamais vue : durée inconnue (null)')
    verifier(items.get('LOIN', {}).get('origin') == 'remote' and items['LOIN'].get('live') is True,
             'base distante vue sur un autre nœud du caster')
    verifier(set(items.get('QVNT', {})) == {'mountpoint', 'origin', 'state', 'live', 'last_seen_at', 'silent_s'},
             'champs de chaque base')

    st, js = requete(h.port, 'GET', '/api/v1/bases-live?live=false', jeton=admin)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == ['BRSL', 'MIE2'] and js['bases_total'] == 5,
             'filtre live=false : les muettes seulement, totaux inchangés')
    st, js = requete(h.port, 'GET', '/api/v1/bases-live?live=true&origin=local', jeton=admin)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == ['MIEN', 'QVNT'] and js['bases_total'] == 4,
             'filtres live=true et origin=local')
    st, js = requete(h.port, 'GET', '/api/v1/bases-live?live=peut-etre', jeton=admin)
    verifier(st == 400, 'filtre live illisible : 400')

    st, js = requete(h.port, 'GET', '/api/v1/bases-live', jeton=proprio)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == ['MIE2', 'MIEN'] and js['bases_total'] == 2
             and js['bases_live'] == 1, 'propriétaire : ses bases seulement')

    fc.en_panne = True
    st, js = requete(h.port, 'GET', '/api/v1/bases-live', jeton=admin)
    fc.en_panne = False
    verifier(st == 200 and js['caster_up'] is False and js['bases_live'] is None and js['bases_silent'] is None
             and js['bases_total'] == 5 and all(i['live'] is None and i['silent_s'] is None for i in js['items']),
             'caster en panne : rien de deviné (null), total connu')
    st, js = requete(h.port, 'GET', '/api/v1/bases-live?live=false', jeton=admin)
    verifier(st == 200 and js['caster_up'] is True, 'caster revenu')
    fc.docs['livesources'] = ['pas', 'un', 'objet']
    st, js = requete(h.port, 'GET', '/api/v1/bases-live?live=false', jeton=admin)
    verifier(st == 200 and js['caster_up'] is False and js['items'] == [],
             'réponse illisible du caster : comme un caster injoignable, filtre sans résultat')
    verifier(tables_ecrites(q) == avant, 'rien d\'écrit en base (instantané)')


def partie_journal(h, q, admin, lecteur, proprio):
    nb = lambda: int(q("SELECT count(*) FROM base_journal"))  # noqa: E731
    st, js = requete(h.port, 'GET', '/api/v1/bases-settings', jeton=admin)
    verifier(st == 200 and js == {'journal': False, 'notify_owner': False, 'setting_unreadable': False},
             'réglages : journal et « Prévenir le propriétaire » désactivés par défaut')
    st, js = requete(h.port, 'GET', '/api/v1/bases-settings', jeton=lecteur)
    verifier(st == 200, 'réglages : lisibles par un lecteur')
    st, _ = requete(h.port, 'GET', '/api/v1/bases-settings', jeton=proprio)
    verifier(st == 403, 'réglages : refusés à un propriétaire')
    st, _ = requete(h.port, 'PUT', '/api/v1/bases-settings', {'journal': True}, jeton=lecteur)
    verifier(st == 403, 'réglage : refusé à un lecteur')
    st, _ = requete(h.port, 'PUT', '/api/v1/bases-settings', {'journal': 'oui'}, jeton=admin)
    verifier(st == 400, 'réglage : valeur illisible, 400')
    st, _ = requete(h.port, 'PUT', '/api/v1/bases-settings', {'journal': True, 'autre': 1}, jeton=admin)
    verifier(st == 400 and q("SELECT count(*) FROM settings WHERE key = 'bases:vigie'") == '0',
             'réglage : champ inconnu refusé, rien d\'écrit')

    # Désactivé : un changement d'état n'est pas noté.
    st, _ = requete(h.port, 'POST', '/api/v1/bases/QVNT/state', {'state': 'degraded'}, jeton=admin)
    verifier(st == 200 and nb() == 0, 'journal désactivé : changement d\'état non noté')
    st, js = requete(h.port, 'GET', '/api/v1/bases/QVNT/events', jeton=admin)
    ev = (js or {}).get('events', [])
    verifier(st == 200 and js['journal_enabled'] is False and any(
        e['source'] == 'station' and e['type'] == 'state_changed' for e in ev) and not any(e['source'] == 'journal' for e in ev),
        'évènements : changement d\'état de l\'API des stations, aucun du journal')

    st, js = requete(h.port, 'PUT', '/api/v1/bases-settings', {'journal': True}, jeton=admin)
    verifier(st == 200 and js == {'journal': True, 'notify_owner': False, 'setting_unreadable': False},
             'journal activé par un administrateur')
    verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'bases_settings' AND target = 'bases'"
               " AND details->>'journal' = 'true' AND actor = (SELECT id FROM users WHERE username = 'admin')") == '1',
             'activation notée au journal de modération, avec son auteur')
    st, _ = requete(h.port, 'PUT', '/api/v1/bases-settings', {}, jeton=admin)
    verifier(st == 200 and q("SELECT count(*) FROM moderation_log WHERE action = 'bases_settings'") == '1',
             'réglage inchangé : rien de plus au journal de modération')

    st, _ = requete(h.port, 'POST', '/api/v1/bases/QVNT/state', {'state': 'active'}, jeton=admin)
    verifier(st == 200 and q("SELECT kind || ' ' || (details->>'to') || ' ' || (SELECT username FROM users WHERE id = actor)"
                             " FROM base_journal") == 'state_set active admin', 'changement d\'état noté avec son auteur')
    st, _ = requete(h.port, 'POST', '/api/v1/bases/QVNT/state', {'state': 'inconnu'}, jeton=admin)
    verifier(st == 400 and nb() == 1, 'changement d\'état refusé : rien de noté')
    st, _ = requete(h.port, 'PATCH', '/api/v1/bases/QVNT', {'ref_x': 4201000.0, 'ref_y': 180000.0, 'ref_z': 4779000.0},
                    jeton=admin)
    verifier(st == 200 and q("SELECT count(*) FROM base_journal WHERE kind = 'reference_set'"
                             " AND details->>'source' = 'manual'") == '1', 'position saisie notée avec son auteur')
    st, _ = requete(h.port, 'PATCH', '/api/v1/bases/QVNT', {'identifier': 'Quatre-Vents'}, jeton=admin)
    verifier(st == 200 and nb() == 2, 'autre modification de la base : rien de noté')
    sid = q("INSERT INTO abs_surveys (mountpoint, ends_at, status, result) VALUES ('BRSL', now(), 'done',"
            " '{\"etrf2000\": {\"arp\": [4202000.5, 181000.25, 4778000.75]},"
            " \"itrf2020\": {\"arp\": [4202000.5, 181000.25, 4778000.75]}}') RETURNING id")
    st, js = requete(h.port, 'POST', f'/api/v1/surveys/{sid}/adopt', {'point': 'arp'}, jeton=admin)
    verifier(st == 200 and q("SELECT count(*) FROM base_journal WHERE mountpoint = 'BRSL' AND kind = 'reference_adopted'"
                             f" AND (details->>'survey_id')::bigint = {sid} AND details->>'point' = 'arp'") == '1',
             'levé adopté : validation notée avec son auteur')

    st, js = requete(h.port, 'GET', '/api/v1/bases/BRSL/events', jeton=lecteur)
    js = js or {}
    rv = js.get('reference_validation') or {}
    verifier(st == 200 and js.get('mountpoint') == 'BRSL' and js.get('journal_enabled') is True,
             'évènements de BRSL lisibles par un lecteur')
    verifier(rv.get('by') == 'admin' and rv.get('source') == f'levé absolu {sid}' and rv.get('at'),
             f"validation de la position : par admin, levé absolu {sid}, avec sa date ({rv})")
    ev = js.get('events', [])
    sources = {e['source'] for e in ev}
    verifier({'station', 'journal', 'survey'} <= sources, f'évènements fusionnés (sources {sorted(sources)})')
    verifier([e['at'] for e in ev] == sorted((e['at'] for e in ev), reverse=True), 'du plus récent au plus ancien')
    verifier(all(set(e) == {'at', 'source', 'type', 'severity', 'message', 'by', 'data'} for e in ev), 'champs de chaque évènement')
    st, js = requete(h.port, 'GET', '/api/v1/bases/QVNT/events?limit=2', jeton=admin)
    verifier(st == 200 and len(js['events']) == 2 and js['reference_validation']['by'] == 'admin'
             and js['reference_validation']['source'] == 'manual', 'limite de 2 ; validation manuelle par admin')
    st, _ = requete(h.port, 'GET', '/api/v1/bases/QVNT/events?limit=deux', jeton=admin)
    verifier(st == 400, 'limite illisible : 400')
    st, _ = requete(h.port, 'GET', '/api/v1/bases/NULLE/events', jeton=admin)
    verifier(st == 404, 'base inconnue : 404')
    st, _ = requete(h.port, 'GET', '/api/v1/bases/QVNT/events', jeton=proprio)
    verifier(st == 403, 'évènements : refusés à un propriétaire')
    st, _ = requete(h.port, 'GET', '/api/v1/bases/QVNT/events')
    verifier(st == 401, 'évènements : sans compte, 401')

    n = nb()
    st, js = requete(h.port, 'PUT', '/api/v1/bases-settings', {'journal': False}, jeton=admin)
    verifier(st == 200 and js.get('journal') is False and js.get('erased') == n and nb() == 0,
             f'désactivé : les {n} évènements gardés sont effacés')
    st, js = requete(h.port, 'GET', '/api/v1/bases/BRSL/events', jeton=admin)
    verifier(st == 200 and js['reference_validation']['by'] is None and js['reference_validation']['at']
             and not any(e['source'] == 'journal' for e in js['events']), 'après effacement : date gardée, auteur oublié')
    st, _ = requete(h.port, 'POST', '/api/v1/bases/QVNT/state', {'state': 'degraded'}, jeton=admin)
    verifier(st == 200 and nb() == 0, 'désactivé de nouveau : plus rien de noté')
    verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'bases_settings'") == '2', 'désactivation notée')
    verifier('journal des bases activé' in h.texte() and 'journal des bases désactivé' in h.texte(),
             'changements de réglage au journal du hub')


def partie_situation(h, q, admin, lecteur, proprio):
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras', jeton=lecteur)
    tous = {'roof', 'ground_mast', 'pylon', 'coast', 'mountain', 'offshore', 'mobile', 'unset'}
    verifier(st == 200 and set(js['by_situation']) == tous and js['by_situation']['unset'] == 5
             and all(v == 0 for k, v in js['by_situation'].items() if k != 'unset')
             and [i['mountpoint'] for i in js['items']] == ['BRSL', 'LOIN', 'MIE2', 'MIEN', 'QVNT']
             and all(i['situation'] is None and i['situation_at'] is None for i in js['items']),
             'données en plus : situation non renseignée partout, bases archivées exclues')
    st, js = requete(h.port, 'PUT', '/api/v1/bases/QVNT/situation', {'situation': 'roof'}, jeton=admin)
    verifier(st == 200 and js['mountpoint'] == 'QVNT' and js['situation'] == 'roof' and js['situation_at'],
             'situation « toit » saisie par l\'équipe')
    st, js = requete(h.port, 'PUT', '/api/v1/bases/MIEN/situation', {'situation': 'offshore'}, jeton=proprio)
    verifier(st == 200 and js['situation'] == 'offshore', 'situation « en mer » saisie par le propriétaire de la base')
    st, _ = requete(h.port, 'PUT', '/api/v1/bases/QVNT/situation', {'situation': 'pylon'}, jeton=proprio)
    verifier(st == 403, 'propriétaire : refusé sur la base d\'un autre')
    st, _ = requete(h.port, 'PUT', '/api/v1/bases/NULLE/situation', {'situation': 'pylon'}, jeton=proprio)
    verifier(st == 403, 'propriétaire : base inconnue, 403 (rien appris)')
    st, _ = requete(h.port, 'PUT', '/api/v1/bases/QVNT/situation', {'situation': 'pylon'}, jeton=lecteur)
    verifier(st == 403, 'lecteur : refusé')
    st, _ = requete(h.port, 'PUT', '/api/v1/bases/QVNT/situation', {'situation': 'pylon'})
    verifier(st == 401, 'sans compte : 401')
    st, _ = requete(h.port, 'PUT', '/api/v1/bases/NULLE/situation', {'situation': 'pylon'}, jeton=admin)
    verifier(st == 404, 'base inconnue : 404')
    for corps in ({'situation': 'Toit'}, {'situation': 'toit'}, {'situation': 3}, {}, {'situation': 'roof', 'x': 1}):
        st, _ = requete(h.port, 'PUT', '/api/v1/bases/QVNT/situation', corps, jeton=admin)
        verifier(st in (400, 422) and q("SELECT situation FROM base_situation WHERE mountpoint = 'QVNT'") == 'roof',
                 f'situation refusée {corps} ({st}), rien de changé')
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras', jeton=admin)
    bs = js['by_situation']
    verifier(st == 200 and bs['roof'] == 1 and bs['offshore'] == 1 and bs['unset'] == 3, f'comptes par situation ({bs})')
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras?situation=offshore', jeton=admin)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == ['MIEN'] and js['by_situation'] == bs,
             'filtre ?situation=offshore (les comptes restent ceux de toutes les bases)')
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras?situation=unset', jeton=admin)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == ['BRSL', 'LOIN', 'MIE2'], 'filtre ?situation=unset')
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras?origin=remote', jeton=admin)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == ['LOIN'], 'filtre ?origin=remote')
    st, _ = requete(h.port, 'GET', '/api/v1/bases-extras?situation=toit', jeton=admin)
    verifier(st == 400, 'filtre de situation inconnu : 400')
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras', jeton=proprio)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == ['MIE2', 'MIEN']
             and js['by_situation']['offshore'] == 1 and js['by_situation']['roof'] == 0,
             'propriétaire : seulement ses bases, et leurs comptes')
    st, _ = requete(h.port, 'GET', '/api/v1/bases-extras')
    verifier(st == 401, 'données en plus : sans compte, 401')

    # Journal des bases activé : le changement de situation est noté avec son auteur.
    requete(h.port, 'PUT', '/api/v1/bases-settings', {'journal': True}, jeton=admin)
    st, js = requete(h.port, 'PUT', '/api/v1/bases/QVNT/situation', {'situation': None}, jeton=admin)
    verifier(st == 200 and js['situation'] is None and js['situation_at'] is None
             and q("SELECT count(*) FROM base_situation WHERE mountpoint = 'QVNT'") == '0', 'situation effacée (null)')
    verifier(q("SELECT kind || ' ' || coalesce(details->>'situation', 'null') || ' '"
               " || (SELECT username FROM users WHERE id = actor) FROM base_journal") == 'situation_set null admin',
             'effacement noté au journal des bases avec son auteur')
    requete(h.port, 'PUT', '/api/v1/bases-settings', {'journal': False}, jeton=admin)
    q("DELETE FROM bases WHERE mountpoint = 'MIEN'")
    verifier(q("SELECT count(*) FROM base_situation") == '0', 'base supprimée : sa situation part avec elle')


def hauteur_attendue(x, y, z):
    """Hauteur au-dessus de l'ellipsoïde GRS80 (calcul indépendant, méthode de Bowring itérée)."""
    a, f = 6378137.0, 1 / 298.257222101
    e2 = f * (2 - f)
    p = math.hypot(x, y)
    lat = math.atan2(z, p * (1 - e2))
    for _ in range(20):
        n = a / math.sqrt(1 - e2 * math.sin(lat) ** 2)
        h = p / math.cos(lat) - n
        lat = math.atan2(z, p * (1 - e2 * n / (n + h)))
    return h


def partie_hauteur(h, q, admin, proprio):
    # QVNT a la position saisie et BRSL celle du levé adopté dans la partie « journal ».
    q("UPDATE bases SET ref_x = 0, ref_y = 0, ref_z = 0 WHERE mountpoint = 'LOIN'")
    q("UPDATE bases SET ref_x = 4321000.0, ref_y = -135000.0, ref_z = 4663000.0 WHERE mountpoint = 'MIE2'")
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras', jeton=admin)
    par = {i['mountpoint']: i['ellipsoidal_height_m'] for i in (js or {}).get('items', [])}
    attendu = {'QVNT': hauteur_attendue(4201000.0, 180000.0, 4779000.0),
               'BRSL': hauteur_attendue(4202000.5, 181000.25, 4778000.75),
               'MIE2': hauteur_attendue(4321000.0, -135000.0, 4663000.0)}
    verifier(st == 200 and all(par.get(m) is not None and abs(par[m] - v) < 0.002 for m, v in attendu.items()),
             f'hauteur ellipsoïdale calculée ({par} ≈ {attendu})')
    verifier('LOIN' in par and par['LOIN'] is None, 'position de référence nulle : hauteur null')
    hs = sorted(attendu, key=lambda m: par.get(m) or 0)
    st, js = requete(h.port, 'GET', f'/api/v1/bases-extras?alt_min={par[hs[0]] + 0.001}', jeton=admin)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == sorted(hs[1:]),
             'filtre alt_min : les bases plus basses et celles sans hauteur sont écartées')
    bas = par[hs[0]]
    st, js = requete(h.port, 'GET', f'/api/v1/bases-extras?alt_min={bas}&alt_max={bas}', jeton=admin)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == [hs[0]], 'bornes incluses')
    for mauvais in ('alt_min=haut', 'alt_max=nan', 'alt_min=inf'):
        st, _ = requete(h.port, 'GET', f'/api/v1/bases-extras?{mauvais}', jeton=admin)
        verifier(st == 400, f'filtre de hauteur illisible ({mauvais}) : 400')
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras?alt_max=100000', jeton=proprio)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == ['MIE2'], 'propriétaire : seulement ses bases')


class FauxSmtp:
    """Serveur SMTP local en clair, réduit au dialogue d'un envoi ; garde chaque message reçu.
    `refus` : répond 554 à DATA (envoi en échec)."""

    def __init__(self):
        self.recus = []
        self.refus = False
        self.sock = socket.socket()
        self.sock.bind(('127.0.0.1', 0))
        self.sock.listen(8)
        self.port = self.sock.getsockname()[1]
        threading.Thread(target=self._boucle, daemon=True).start()

    def _boucle(self):
        while True:
            try:
                c, _ = self.sock.accept()
            except OSError:
                return
            threading.Thread(target=self._session, args=(c,), daemon=True).start()

    def _session(self, c):
        f = c.makefile('rb')
        envoi = lambda t: c.sendall(t.encode() + b'\r\n')  # noqa: E731
        try:
            envoi('220 faux.smtp ESMTP')
            rcpt = []
            while True:
                ligne = f.readline()
                if not ligne:
                    return
                cmd = ligne.decode(errors='replace').strip()
                haut = cmd.upper()
                if haut.startswith('EHLO') or haut.startswith('HELO'):
                    envoi('250 faux.smtp')
                elif haut.startswith('MAIL FROM'):
                    rcpt = []
                    envoi('250 ok')
                elif haut.startswith('RCPT TO'):
                    rcpt.append(cmd.split(':', 1)[1].strip().strip('<>'))
                    envoi('250 ok')
                elif haut == 'DATA':
                    if self.refus:
                        envoi('554 refusé')
                        continue
                    envoi('354 suite')
                    corps = b''
                    while True:
                        l2 = f.readline()
                        if not l2 or l2 in (b'.\r\n', b'.\n'):
                            break
                        corps += l2
                    self.recus.append((rcpt, corps.decode(errors='replace')))
                    envoi('250 reçu')
                elif haut == 'QUIT':
                    envoi('221 au revoir')
                    return
                else:
                    envoi('250 ok')
        finally:
            c.close()

    def arreter(self):
        self.sock.close()


def partie_prevenir(h, q, smtp, admin, lecteur, proprio):
    corps = {'message': 'Votre base ne diffuse plus depuis 7 h.\nPouvez-vous vérifier son alimentation ?'}
    st, js = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', corps, jeton=admin)
    verifier(st == 403 and (js or {}).get('code') == 'feature_disabled' and not smtp.recus
             and q("SELECT count(*) FROM base_owner_notices") == '0', 'désactivé par défaut : 403, rien d\'envoyé ni de noté')
    st, js = requete(h.port, 'PUT', '/api/v1/bases-settings', {'notify_owner': True}, jeton=admin)
    verifier(st == 200 and js == {'journal': False, 'notify_owner': True, 'setting_unreadable': False},
             '« Prévenir le propriétaire » activé par un administrateur')
    verifier(q("SELECT count(*) FROM moderation_log WHERE action = 'bases_settings'"
               " AND details->>'notify_owner' = 'true'") == '1', 'activation notée au journal de modération')
    st, _ = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', corps, jeton=lecteur)
    verifier(st == 403, 'lecteur : refusé')
    st, _ = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', corps, jeton=proprio)
    verifier(st == 403, 'propriétaire : refusé')
    st, _ = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', corps)
    verifier(st == 401, 'sans compte : 401')
    for mauvais in ({'message': ''}, {'message': ' \n '}, {'message': 'a\r\nb'}, {'message': 'x' * 2001},
                    {'message': 3}, {}, {'message': 'ok', 'autre': 1}):
        st, _ = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', mauvais, jeton=admin)
        verifier(st in (400, 422) and not smtp.recus, f'message refusé ({str(mauvais)[:40]}) : {st}')
    st, _ = requete(h.port, 'POST', '/api/v1/bases/NULLE/notify-owner', corps, jeton=admin)
    verifier(st == 404, 'base inconnue : 404')
    st, js = requete(h.port, 'POST', '/api/v1/bases/QVNT/notify-owner', corps, jeton=admin)
    verifier(st == 409 and 'propriétaire' in (js or {}).get('error', ''), 'base sans propriétaire : 409')
    q("UPDATE users SET email = NULL WHERE username = 'proprio'")
    st, js = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', corps, jeton=admin)
    verifier(st == 409 and 'adresse' in (js or {}).get('error', ''), 'propriétaire sans adresse : 409')
    q("UPDATE users SET email = 'proprio@exemple.invalid' WHERE username = 'proprio'")
    verifier(q("SELECT count(*) FROM base_owner_notices") == '0', 'refus : rien de noté')

    st, js = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', corps, jeton=admin)
    verifier(st == 200 and js.get('mountpoint') == 'MIE2' and js.get('status') == 'sent' and js.get('at'),
             f'courriel envoyé ({js})')
    recu = smtp.recus[-1] if smtp.recus else ([], '')
    verifier(recu[0] == ['proprio@exemple.invalid'], 'adressé au propriétaire de la base')
    texte = recu[1].replace('=\r\n', '').replace('=\n', '')
    verifier('MIE2' in texte and 'alimentation' in texte, 'le courriel porte la base et le message')
    verifier('proprio@exemple.invalid' not in json.dumps(js) and 'proprio@exemple.invalid' not in h.texte(),
             'adresse jamais rendue ni journalisée')
    verifier(q("SELECT n.status || ' ' || s.username || ' ' || r.username FROM base_owner_notices n"
               " JOIN users s ON s.id = n.sender JOIN users r ON r.id = n.recipient") == 'sent admin proprio',
             'envoi noté : état, auteur, destinataire')
    st, js = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', corps, jeton=admin)
    verifier(st == 429 and 3500 <= (js or {}).get('retry_after_s', 0) <= 3600 and len(smtp.recus) == 1,
             f'second envoi dans l\'heure : 429, réessayer dans {(js or {}).get("retry_after_s")} s')
    q("UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'proprio') WHERE mountpoint = 'QVNT'")
    st, js = requete(h.port, 'POST', '/api/v1/bases/QVNT/notify-owner', corps, jeton=admin)
    verifier(st == 429 and 3500 <= (js or {}).get('retry_after_s', 0) <= 3600 and len(smtp.recus) == 1
             and q("SELECT count(*) FROM base_owner_notices WHERE mountpoint = 'QVNT'") == '0',
             f'autre base du même propriétaire dans l\'heure : 429, un courriel par propriétaire ({st})')
    q("UPDATE bases SET owner_id = NULL WHERE mountpoint = 'QVNT'")
    q("UPDATE base_owner_notices SET at = at - interval '61 minutes'")
    smtp.refus = True
    st, js = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', corps, jeton=admin)
    verifier(st == 200 and js.get('status') == 'failed', 'serveur de courriel qui refuse : état « failed »')
    smtp.refus = False
    st, js = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', corps, jeton=admin)
    verifier(st == 200 and js.get('status') == 'sent', 'un échec ne compte pas dans la limite')
    st, js = requete(h.port, 'GET', '/api/v1/bases/MIE2/events', jeton=admin)
    ev = [e for e in (js or {}).get('events', []) if e['source'] == 'notice']
    verifier(st == 200 and len(ev) == 3 and all(e['by'] == 'admin' and e['type'] == 'owner_notified' for e in ev)
             and sorted(e['data']['status'] for e in ev) == ['failed', 'sent', 'sent']
             and any(e['severity'] == 'warning' for e in ev), 'envois rendus dans les évènements de la base')
    st, js = requete(h.port, 'PUT', '/api/v1/bases-settings', {'notify_owner': False}, jeton=admin)
    verifier(st == 200 and js.get('notify_owner') is False and js.get('erased') == 3
             and q("SELECT count(*) FROM base_owner_notices") == '0', 'désactivé : les 3 envois notés sont effacés')
    st, _ = requete(h.port, 'POST', '/api/v1/bases/MIE2/notify-owner', corps, jeton=admin)
    verifier(st == 403, 'désactivé de nouveau : 403')
    verifier('prévenu par courriel par le compte n°' in h.texte()
             and '« Prévenir le propriétaire » activé' in h.texte()
             and '« Prévenir le propriétaire » désactivé' in h.texte(), 'envoi et réglage au journal du hub')


def partie_recepteurs(h, q, admin, lecteur, proprio):
    st, js = requete(h.port, 'GET', '/api/v1/bases/QVNT/receivers', jeton=lecteur)
    verifier(st == 200 and js['grouped_by'] is None and len(js['receivers']) == 1
             and js['receivers'][0]['mountpoint'] == 'QVNT' and js['receivers'][0]['model'] is None
             and js['receivers'][0]['cn0_mean_dbhz'] is None, 'sans appairage ni données : la base seule, champs vides')
    q("INSERT INTO pairing_requests (id, state, station_pub, commitment, hub_nonce, ca_fp, peer_ip, expires_at,"
      " reveal_before, links) VALUES ('pr1', 'done', 'pub', 'c', 'n', 'fp', '192.0.2.1', now(), now(),"
      " '[{\"pipeline\": \"principal\", \"mountpoint\": \"QVNT\"},"
      " {\"pipeline\": \"secours\", \"mountpoint\": \"BRSL\"},"
      " {\"pipeline\": \"parti\", \"mountpoint\": \"ABSENTE\"},"
      " {\"pipeline\": \"autre\", \"mountpoint\": \"MIE2\"}]'),"
      " ('pr0', 'refused', 'pub', 'c', 'n', 'fp', '192.0.2.1', now(), now(),"
      " '[{\"pipeline\": \"x\", \"mountpoint\": \"LOIN\"}]')")
    q("INSERT INTO station_metadata (mountpoint, doc) VALUES"
      " ('QVNT', '{\"receiver\": {\"model\": \"UM980\", \"firmware\": \"11833\", \"serial\": null}}'),"
      " ('BRSL', '{\"receiver\": \"illisible\"}')")
    q("INSERT INTO telemetry (mountpoint, at, data) VALUES"
      " ('QVNT', now() - interval '2 minutes', '{\"receiver\": {\"inputs\": 1}}'),"
      " ('QVNT', now(), '{\"receiver\": {\"inputs\": 2, \"active_input\": 0, \"active_kind\": \"série\","
      " \"switches\": 3, \"switches_last_hour\": 1, \"last_byte_age_s\": 0.4}}')")
    q("INSERT INTO stream_sky (mountpoint, window_s, sats, suite) VALUES"
      " ('QVNT', 60, '[{\"cnr\": {\"1C\": 40, \"2W\": 44}}, {\"cnr\": {\"1C\": 45, \"5Q\": \"x\"}}, {\"cnr\": 3}]', '{}'),"
      " ('BRSL', 60, '\"pas un tableau\"', '{}')")
    st, js = requete(h.port, 'GET', '/api/v1/bases/BRSL/receivers', jeton=admin)
    rec = (js or {}).get('receivers', [])
    verifier(st == 200 and js['grouped_by'] == 'pairing' and [(r['slot'], r['mountpoint'], r['pipeline']) for r in rec]
             == [(1, 'QVNT', 'principal'), (2, 'BRSL', 'secours'), (4, 'MIE2', 'autre')],
             'groupe de l\'appairage : ordre des récepteurs, base disparue écartée, demande refusée ignorée')
    r1 = rec[0] if rec else {}
    verifier(r1.get('model') == 'UM980' and r1.get('firmware') == '11833' and r1.get('serial') is None
             and r1.get('inputs') == 2 and r1.get('active_input') == 0 and r1.get('active_kind') == 'série'
             and r1.get('switches') == 3 and r1.get('switches_last_hour') == 1 and r1.get('last_byte_age_s') == 0.4
             and r1.get('telemetry_at'), f'récepteur déclaré et dernière télémétrie ({r1})')
    verifier(r1.get('satellites') == 3 and r1.get('cn0_mean_dbhz') == 43.0 and r1.get('signal_at'),
             'dernier ciel : 3 satellites, C/N0 moyen 43,0 dB-Hz (valeurs non numériques écartées)')
    r2 = rec[1] if len(rec) > 1 else {}
    verifier(r2.get('model') is None and r2.get('satellites') is None and r2.get('cn0_mean_dbhz') is None,
             'données illisibles : champs vides, pas d\'erreur')
    st, js = requete(h.port, 'GET', '/api/v1/bases/MIE2/receivers', jeton=proprio)
    verifier(st == 200 and [r['mountpoint'] for r in js['receivers']] == ['MIE2'],
             'propriétaire : seulement ses bases du groupe')
    st, _ = requete(h.port, 'GET', '/api/v1/bases/QVNT/receivers', jeton=proprio)
    verifier(st == 403, 'propriétaire : base d\'un autre, 403')
    st, _ = requete(h.port, 'GET', '/api/v1/bases/NULLE/receivers', jeton=admin)
    verifier(st == 404, 'base inconnue : 404')
    st, _ = requete(h.port, 'GET', '/api/v1/bases/QVNT/receivers')
    verifier(st == 401, 'sans compte : 401')


def partie_region(h, q, admin, proprio):
    q("UPDATE bases SET lat = 47.218, lon = -1.554 WHERE mountpoint = 'QVNT'")  # Nantes
    q("UPDATE bases SET lat = 48.857, lon = 2.352 WHERE mountpoint = 'BRSL'")   # Paris
    q("UPDATE bases SET lat = 50.85, lon = 4.35 WHERE mountpoint = 'LOIN'")     # Bruxelles
    q("UPDATE bases SET lat = 46.0, lon = -20.0 WHERE mountpoint = 'MIE2'")     # Atlantique
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras', jeton=admin)
    par = {i['mountpoint']: i for i in (js or {}).get('items', [])}
    qv = par.get('QVNT', {})
    verifier(st == 200 and js.get('regions_available') is True
             and qv.get('country') == {'id': 'FRA', 'name': 'France'}
             and qv.get('region') == {'id': '52', 'name': 'Pays de la Loire'}
             and (qv.get('department') or {}).get('id') == '44', f'Nantes : France, Pays de la Loire, 44 ({qv.get("department")})')
    br = par.get('BRSL', {})
    verifier((br.get('region') or {}).get('id') == '11' and (br.get('department') or {}).get('id') == '75',
             'Paris : Île-de-France, 75')
    lo = par.get('LOIN', {})
    verifier((lo.get('country') or {}).get('id') == 'BEL' and lo.get('region') is not None and lo.get('department') is None,
             f'Bruxelles : Belgique, une région, pas de département ({lo.get("region")})')
    mi = par.get('MIE2', {})
    verifier(mi.get('country') is None and mi.get('region') is None and mi.get('department') is None,
             'en plein Atlantique : rien de deviné')
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras?region=52', jeton=admin)
    verifier(st == 200 and [i['mountpoint'] for i in js['items']] == ['QVNT'], 'filtre ?region=52')
    st, js = requete(h.port, 'GET', '/api/v1/bases-extras?region=ZZ', jeton=admin)
    verifier(st == 200 and js['items'] == [], 'région inconnue : aucune base')


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_vigie')
    q = lambda sql: socle.psql(base_url, 'essai_vigie', sql)  # noqa: E731
    fc = FauxCaster()
    smtp = FauxSmtp()
    h = socle.Hub(binaire, base_url, 'essai_vigie', racine / 'a',
                  {'ADMIN_PASSWORD': ADMIN, 'CASTER_ADM_PORT': str(fc.port),
                   'SMTP_URL': f'smtp://127.0.0.1:{smtp.port}', 'SMTP_FROM': 'Hub <hub@exemple.invalid>'})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, None)
        verifier(st == 200 and js and 'token' in js, 'connexion de « admin »')
        admin = js['token'] if js else ''
        st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'proprio', 'password': MDP, 'role': 'owner'},
                        jeton=admin)
        verifier(st == 200, 'compte propriétaire créé')
        id_proprio = q("SELECT id FROM users WHERE username = 'proprio'")
        st, js = login(h.port, 'proprio', MDP, None)
        proprio = js['token'] if js else ''
        st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': 'lecteur', 'password': MDP, 'role': 'viewer'},
                        jeton=admin)
        st, js = login(h.port, 'lecteur', MDP, None)
        lecteur = js['token'] if js else ''
        partie_bases_live(h, fc, q, admin, proprio, id_proprio)
        partie_journal(h, q, admin, lecteur, proprio)
        partie_situation(h, q, admin, lecteur, proprio)
        partie_hauteur(h, q, admin, proprio)
        partie_prevenir(h, q, smtp, admin, lecteur, proprio)
        partie_recepteurs(h, q, admin, lecteur, proprio)
        partie_region(h, q, admin, proprio)
    finally:
        code = h.arreter()
        fc.arreter()
        smtp.arreter()
    verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    with tempfile.TemporaryDirectory(prefix='essai-vigie-') as d:
        jouer(Path(a.c).resolve(), base_url, Path(d))
    echecs = ECHECS + socle.ECHECS
    print(f'essai des bases (Vigie) : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
