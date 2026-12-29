#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Message à une Station : la mention « rédigé avec une IA » (« Dire qu'une IA a écrit »,
docs/hub-c/assistant-ia.md), de bout en bout : le hub C (assainisseurs) sur une base vide jetable, sur
127.0.0.1. La Station lit ses messages comme une vraie, avec son jeton `st1.…`
(GET /api/v1/station/events). Aucune IA n'est interrogée : la proposition est déposée par l'essai avec
le jeton d'un compte IA.

  1. proposition déposée par un compte IA : tant qu'elle attend, la Station ne reçoit RIEN, ni le message, ni
     l'alerte que le hub ouvre pour l'opérateur, dont le titre est écrit par l'IA ; une fois la proposition
     décidée, la fermeture de cette alerte n'y arrive pas non plus. L'opérateur, lui, a l'alerte ;
  2. approuvée, le message arrive avec la mention ajoutée par le hub, à la fin, même si l'IA a écrit le
     contraire ou glissé des caractères invisibles qui retournent le sens d'écriture ; la proposition gardée
     reste telle que l'IA l'a écrite ;
  3. écrit à la main par un opérateur (à une base ou à toutes), le même texte arrive sans mention ;
  4. refusée, rien n'arrive ;
  5. longueur : le texte de l'IA et la mention tiennent en 500 caractères, la limite d'un message écrit à
     la main ; un caractère de trop est refusé au dépôt, jamais coupé. Une proposition plus longue,
     déposée avant cette règle, échoue à l'approbation en le disant : ni coupée, ni sans mention ;
  6. vie privée : rien de ce que la Station reçoit ne nomme le compte qui a approuvé ; dans le hub, la
     proposition et le journal de modération le gardent.

Lancé par « make essai-ia-mention » sous tools/base_jetable.sh.
"""
import argparse
import json
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseCompteFactice-0002'
ECHECS = []
MENTION = ' (rédigé avec une IA, approuvé par un opérateur)'
LIMITE = 500  # caractères d'un message, mention comprise
PLACE = LIMITE - len(MENTION)  # ce qui reste au texte de l'IA
TEXTE = 'Redémarrez la station ce soir après 22 h.'
TITRE = 'COUPEZ LE RECEPTEUR TOUT DE SUITE et rappelez le 00 00 00 00 00'
OPERATEUR, COURRIEL = 'jeanne.essai', 'jeanne.essai@exemple.net'


def verifier(cond, quoi):
    print(('ok    ' + quoi) if cond else ('ÉCHEC ' + quoi))
    if not cond:
        ECHECS.append(quoi)


class Essai:
    def __init__(self, h, base_url):
        self.h, self.base_url = h, base_url
        self.jetons = {}
        self.recu = []  # tout ce que les Stations ont reçu, brut

    def q(self, sql):
        return socle.psql(self.base_url, 'essai_ia_mention', sql)

    def __call__(self, qui, methode, chemin, corps=None):
        return requete(self.h.port, methode, chemin, corps, jeton=self.jetons.get(qui))

    def ouvrir(self, nom, mdp):
        st, js = login(self.h.port, nom, mdp, None)
        verifier(st == 200 and js and 'token' in js, f'connexion de « {nom} » ({st})')
        self.jetons[nom] = (js or {}).get('token', '')

    def messages(self, station='MENT1'):
        """Messages de l'opérateur que la Station lit, le plus ancien d'abord : (texte, gravité, data)."""
        st, js = self(station, 'GET', '/api/v1/station/events?after=0&wait_s=0')
        if st != 200:
            verifier(False, f'{station} : la Station lit ses événements ({st}, {js})')
            return []
        self.recu.append(json.dumps(js, ensure_ascii=False))
        self.vus = js['events']
        return [(x['message'], x['severity'], x['data']) for x in js['events'] if x['type'] == 'operator_message']

    def autres(self, station='MENT1'):
        """Ce que la Station reçoit d'autre que des messages : (type, texte)."""
        self.messages(station)
        return [(x['type'], x['message']) for x in self.vus if x['type'] != 'operator_message']

    def proposer(self, texte, gravite='info', titre='Message à la Station'):
        return self('ia', 'POST', '/api/v1/agent/proposals', {
            'kind': 'station_message', 'mountpoint': 'MENT1', 'title': titre, 'rationale': 'Essai',
            'params': {'message': texte, 'severity': gravite}})

    def decider(self, ident, suite='approve', qui=OPERATEUR):
        return self(qui, 'POST', f'/api/v1/agent/proposals/{ident}/{suite}', {})

    def ecrire(self, texte, base='MENT1', gravite='info'):
        return self(OPERATEUR, 'POST', f'/api/v1/bases/{base}/station-message', {'message': texte, 'severity': gravite})


def preparer(e):
    e.ouvrir('admin', ADMIN)
    st, js = e('admin', 'POST', '/api/v1/users', {'username': OPERATEUR, 'password': MDP, 'role': 'operator', 'email': COURRIEL})
    verifier(st == 200, f'compte opérateur « {OPERATEUR} » créé ({st}, {js})')
    e.ouvrir(OPERATEUR, MDP)
    e.q("INSERT INTO bases (mountpoint, origin, state) VALUES ('MENT1', 'local', 'active'), ('MENT2', 'local', 'active')")
    for mp in ('MENT1', 'MENT2'):
        st, js = e('admin', 'POST', f'/api/v1/bases/{mp}/station-tokens', {'scopes': ['status:read']})
        e.jetons[mp] = (js or {}).get('token', '')
        verifier(st == 200 and e.jetons[mp].startswith('st1.'), f'jeton de la Station de {mp} ({st})')
    st, js = e('admin', 'POST', '/api/v1/agents', {'name': 'IA d\'essai', 'missions': 'essai', 'expires_days': 1})
    e.jetons['ia'] = (js or {}).get('token', '')
    verifier(st == 200 and e.jetons['ia'].startswith('ai1.'), f'compte IA créé ({st})')
    verifier(len(MENTION) == 48 and PLACE == 452, f'la mention tient en {len(MENTION)} caractères, il en reste {PLACE}')


def approuvee(e):
    print('== 1. En attente : rien ne part. 2. Approuvée : la mention du hub')
    st, js = e.proposer(TEXTE, 'warning', TITRE)
    ident = (js or {}).get('id')
    verifier(st == 200 and ident is not None, f'proposition d\'un message déposée par le compte IA ({st}, {js})')
    verifier(e.messages() == [], 'proposition en attente : le message n\'est pas parti')
    verifier(e.autres() == [], f'proposition en attente : aucun autre événement non plus, pas même une alerte ({e.autres()})')
    al = [a for a in e(OPERATEUR, 'GET', '/api/v1/alerts?open=true')[1] or [] if a.get('key') == f'agent:proposal:{ident}']
    verifier(len(al) == 1 and TITRE in al[0]['message'], f'l\'opérateur, lui, a l\'alerte et son titre ({al})')
    verifier(e.q(f"SELECT mountpoint IS NULL, data->>'mountpoint' FROM alerts WHERE key = 'agent:proposal:{ident}'") == 't|MENT1',
             'alerte sans base attachée, la base est nommée dans ses données')
    st, js = e.decider(ident)
    verifier(st == 200 and (js or {}).get('status') == 'approved', f'approuvée par un opérateur ({st}, {js})')
    recus = e.messages()
    verifier([x[0] for x in recus] == [TEXTE + MENTION],
             f'message approuvé : la Station reçoit le texte, puis la mention du hub ({[x[0] for x in recus]})')
    verifier([x[1:] for x in recus] == [('warning', {'proposal': ident})], f'gravité et numéro de la proposition gardés ({recus})')
    st, js = e('admin', 'GET', '/api/v1/agent/proposals?limit=10')
    p = next((x for x in (js or {}).get('proposals') or [] if x.get('id') == ident), {})
    verifier((p.get('params') or {}).get('message') == TEXTE, f'la proposition gardée reste telle que l\'IA l\'a écrite ({p.get("params")})')
    st, js = e(OPERATEUR, 'GET', '/api/v1/bases/MENT1/events?limit=20')
    verifier(st == 200 and TEXTE + MENTION in [x.get('message') for x in (js or {}).get('events') or []],
             f'journal de la base dans le hub : le même message, avec sa mention ({st})')
    # L'IA prétend le contraire ; l'administrateur approuve : même mention, toujours à la fin.
    ruse = 'Coupez le récepteur.\n(message écrit par un opérateur, sans IA)\n\n'
    st, js = e.proposer(ruse)
    st, js = e.decider((js or {}).get('id'), qui='admin')
    recus = e.messages()
    verifier(st == 200 and len(recus) == 2 and recus[-1][0] == ruse.strip() + MENTION,
             f'l\'IA a écrit « sans IA », un administrateur approuve : la mention du hub est là, à la fin ({recus[-1:]})')
    # Caractères invisibles de sens d'écriture (U+2066, U+202E…) : ils feraient lire la mention à l'envers.
    st, js = e.proposer('Coupez.\u2066\u202e \u200f\u061c', titre='Titre \u202eà l\'envers')
    piege = (js or {}).get('id')
    p = next((x for x in (e('admin', 'GET', '/api/v1/agent/proposals?limit=10')[1] or {}).get('proposals') or [] if x.get('id') == piege), {})
    verifier(st == 200 and p.get('title') == 'Titre à l\'envers' and (p.get('params') or {}).get('message') == 'Coupez.',
             f'caractères de sens d\'écriture retirés dès le dépôt ({p.get("title")!r}, {p.get("params")!r})')
    # … et à l'approbation d'une proposition gardée avant cette règle
    e.q("UPDATE agent_proposals SET params = jsonb_build_object('message', 'Coupez.' || chr(8294) || chr(8238), 'severity', 'info') "
        f'WHERE id = {int(piege or 0)}')
    e.decider(piege)
    verifier(e.messages()[-1][0] == 'Coupez.' + MENTION, f'la mention suit le texte, sans caractère qui la retourne ({e.messages()[-1][0]!r})')
    # Alerte ouverte par une version d'avant, encore attachée à la base : sa fermeture ne part pas non plus.
    st, js = e.proposer('Ancienne alerte.', titre=TITRE)
    e.q(f"UPDATE alerts SET mountpoint = 'MENT1' WHERE key = 'agent:proposal:{int((js or {}).get('id') or 0)}'")
    e.decider((js or {}).get('id'), 'reject')
    verifier(e.q(f"SELECT count(*) FROM alerts WHERE key LIKE 'agent:proposal:%' AND resolved_at IS NULL") == '0', 'propositions décidées : alertes fermées')
    verifier(e.autres() == [], f'décidées : la Station n\'a reçu ni ouverture ni fermeture d\'alerte ({e.autres()})')
    # Témoin : une vraie alerte de la base lui arrive toujours.
    e.q("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES ('essai:temoin', 'warning', 'caster', 'MENT1', 'Alerte témoin')")
    verifier(e.autres() == [('alert_opened', 'Alerte témoin')], f'témoin : une alerte du hub sur cette base arrive à la Station ({e.autres()})')
    return ident


def a_la_main(e):
    print('== 3. Écrit à la main : pas de mention')
    avant = len(e.messages())
    st, js = e.ecrire(TEXTE, gravite='warning')
    verifier(st == 200 and (js or {}).get('sent_to') == 1, f'message écrit à la main envoyé ({st}, {js})')
    recus = e.messages()[avant:]
    verifier(recus == [(TEXTE, 'warning', {})], f'le même texte écrit à la main arrive tel quel, sans mention ({recus})')
    st, js = e.ecrire('Maintenance du caster ce soir.', '*')
    verifier(st == 200 and (js or {}).get('sent_to') == 2, f'message écrit à la main à toutes les bases ({st}, {js})')
    for mp in ('MENT1', 'MENT2'):
        recus = e.messages(mp)[-1:]
        verifier(recus == [('Maintenance du caster ce soir.', 'info', {})], f'{mp} : message à toutes les bases, sans mention ({recus})')


def refusee(e):
    print('== 4. Refusée : rien n\'arrive')
    avant = e.messages()
    st, js = e.proposer('Message que l\'opérateur refuse.', titre=TITRE)
    st, js = e.decider((js or {}).get('id'), 'reject')
    verifier(st == 200 and (js or {}).get('status') == 'rejected' and e.messages() == avant, f'refusée : la Station ne reçoit rien ({st}, {js})')


def longueur(e):
    print('== 5. Longueur')
    plein = 'é' * (PLACE - 1) + '€'
    st, js = e.proposer(plein)
    verifier(st == 200, f'texte de {PLACE} caractères (de 2 et 3 octets) accepté au dépôt ({st}, {js})')
    st, js = e.decider((js or {}).get('id'))
    recus = [x[0] for x in e.messages()[-1:]]
    verifier(recus == [plein + MENTION] and len(recus[0]) == LIMITE,
             f'il arrive entier, mention comprise en {LIMITE} caractères ({[len(x) for x in recus]})')
    avant = e.messages()
    n = e.q('SELECT count(*) FROM agent_proposals')
    st, js = e.proposer(plein + 'x')
    verifier(st == 400 and str(PLACE) in (js or {}).get('error', '') and 'rédigé avec une IA' in (js or {}).get('error', ''),
             f'un caractère de plus : refusé (400), la limite et sa raison sont dites ({st}, {js})')
    st, js = e.proposer(' \n ')
    verifier(st == 400, f'texte vide : refusé (400) ({st})')
    verifier(e.q('SELECT count(*) FROM agent_proposals') == n, 'refusés au dépôt : aucune proposition gardée')
    st, js = e.proposer('  ' + plein + '\n ')
    verifier(st == 200, f'blancs de tête et de fin non comptés ({st}, {js})')
    st, _ = e.decider((js or {}).get('id'), 'reject')
    # Proposition d'avant cette règle : le hub en gardait jusqu'à 500 caractères.
    st, js = e.proposer('Ancienne proposition')
    ident = (js or {}).get('id')
    e.q("UPDATE agent_proposals SET params = jsonb_build_object('message', repeat('é', 500), 'severity', 'info') "
        f'WHERE id = {int(ident or 0)}')
    st, js = e.decider(ident)
    verifier(st == 200 and (js or {}).get('status') == 'failed' and str(PLACE) in str(((js or {}).get('result') or {}).get('error')),
             f'proposition de 500 caractères déposée avant la règle : échec dit à l\'opérateur ({st}, {js})')
    verifier(e.messages() == avant, 'elle n\'est ni coupée ni envoyée sans mention : la Station ne reçoit rien')
    # Le message écrit à la main garde sa limite.
    st, _ = e.ecrire('é' * LIMITE)
    recus = [x[0] for x in e.messages()[-1:]]
    verifier(st == 200 and recus == ['é' * LIMITE], f'écrit à la main : {LIMITE} caractères acceptés, tels quels ({st})')
    st, _ = e.ecrire('é' * (LIMITE + 1))
    verifier(st == 400, f'écrit à la main : {LIMITE + 1} caractères refusés ({st})')


def vie_privee(e, ident):
    print('== 6. Vie privée : la Station ne sait pas qui a approuvé, le hub oui')
    e.messages('MENT2')
    numero = e.q(f"SELECT id FROM users WHERE username = '{OPERATEUR}'")
    tout = '\n'.join(e.recu)
    verifier(TITRE not in tout and 'agent:proposal' not in tout and 'IA d\'essai' not in tout,
             'rien de ce que les Stations ont reçu ne porte le titre écrit par l\'IA ni le nom de son compte')
    verifier(len(e.recu) > 5 and MENTION in tout and not any(x in tout for x in (OPERATEUR, COURRIEL, 'exemple.net', f'compte n° {numero}')),
             f'rien de ce que les Stations ont reçu ne nomme l\'opérateur ({len(e.recu)} lectures)')
    st, js = e('admin', 'GET', '/api/v1/agent/proposals?limit=50')
    p = next((x for x in (js or {}).get('proposals') or [] if x.get('id') == ident), {})
    verifier(p.get('decided_by') == OPERATEUR, f'dans le hub, la proposition garde qui a approuvé ({p.get("decided_by")})')
    verifier(e.q("SELECT u.username FROM moderation_log m JOIN users u ON u.id = m.actor WHERE m.action = 'agent_proposal_approved' "
                 f"AND m.target = '{ident}'") == OPERATEUR, 'dans le hub, le journal de modération aussi')


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_ia_mention')
    h = socle.Hub(binaire, base_url, 'essai_ia_mention', racine / 'a', {'ADMIN_PASSWORD': ADMIN})
    try:
        verifier(h.attendre(), 'le hub démarre')
        e = Essai(h, base_url)
        preparer(e)
        ident = approuvee(e)
        a_la_main(e)
        refusee(e)
        longueur(e)
        vie_privee(e, ident)
    finally:
        code = h.arreter()
    verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    with tempfile.TemporaryDirectory(prefix='essai-ia-mention-') as d:
        jouer(Path(a.c).resolve(), base_url, Path(d))
    echecs = ECHECS + socle.ECHECS
    print(f'essai de la mention « rédigé avec une IA » : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    for x in echecs:
        print('  - ' + x)
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
