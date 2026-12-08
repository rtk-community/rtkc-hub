#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Validation des bases dans le hub C, de bout en bout (défaut de l'audit Vigie du 16/12/2026) : le
hub C (assainisseurs) sur une base vide jetable, sur 127.0.0.1 ; rien ne sort de la machine.

Une base « à valider » (state = validation) ne devient « active » que par l'action de validation :
POST /api/v1/bases/{mp}/state {"state": "active"} par un opérateur ou un administrateur, ALORS QUE la
base est « à valider ». Essais :

- pause puis remise en service : une base jamais validée mise en pause (quarantaine) ou archivée ne
  repasse ni « active » ni « dégradée » (409, rien de changé) ; elle retourne « à valider » ; une
  base validée retrouve l'état d'avant sa pause (active ou dégradée), même après plusieurs pauses
  enchaînées (quarantaine puis archivage) ;
- « à valider » → « dégradée » refusé (on ne contourne pas la validation par l'état dégradé) ;
- droits : lecteur et propriétaire refusés (403) ; la validation par un opérateur est notée au
  journal des bases avec l'état de départ ;
- évènements purgés : une base en pause dont on ne sait plus l'état d'avant retourne « à valider » ;
- proposition d'un compte IA (set_state active) : ne valide jamais une base, même approuvée ;
- surveillance automatique : remettre une base « à valider » oublie l'état d'avant noté par la
  surveillance (base_watch.prior_state), qui ne peut donc plus la rétablir « active » ;
- GET /api/v1/bases/{mp}/events rend « resume_state », l'état que rendrait la remise en service
  (la page Vigie d'une base en tire le libellé du bouton).

Lancé par « make essai-validation-bases » sous tools/base_jetable.sh.
"""
import argparse
import os
import sys
import tempfile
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


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_valid')
    q = lambda sql: socle.psql(base_url, 'essai_valid', sql)  # noqa: E731
    h = socle.Hub(binaire, base_url, 'essai_valid', racine / 'a', {'ADMIN_PASSWORD': ADMIN})
    try:
        verifier(h.attendre(), 'le hub démarre')
        st, js = login(h.port, 'admin', ADMIN, None)
        admin = js['token'] if st == 200 and js else ''
        jetons = {}
        for nom, role in (('oper', 'operator'), ('lecteur', 'viewer'), ('proprio', 'owner')):
            st, _ = requete(h.port, 'POST', '/api/v1/users', {'username': nom, 'password': MDP, 'role': role},
                            jeton=admin)
            st2, js = login(h.port, nom, MDP, None)
            verifier(st == 200 and st2 == 200, f'compte {nom} ({role}) créé et connecté')
            jetons[nom] = js['token'] if js else ''
        oper = jetons['oper']
        id_proprio = q("SELECT id FROM users WHERE username = 'proprio'")
        q("INSERT INTO bases (mountpoint, origin, state, owner_id) VALUES"
          " ('VALA', 'local', 'validation', " + id_proprio + "), ('VALB', 'local', 'validation', NULL),"
          " ('VALC', 'local', 'validation', NULL), ('ACTA', 'local', 'validation', NULL),"
          " ('PURG', 'local', 'validation', NULL), ('AGNT', 'local', 'validation', NULL),"
          " ('SURV', 'local', 'validation', NULL)")
        etat = lambda mp: q(f"SELECT state FROM bases WHERE mountpoint = '{mp}'")  # noqa: E731

        def poser(mp, s, jeton=oper):
            return requete(h.port, 'POST', f'/api/v1/bases/{mp}/state', {'state': s}, jeton=jeton)

        def reprise(mp):
            st, js = requete(h.port, 'GET', f'/api/v1/bases/{mp}/events?limit=1', jeton=oper)
            return js.get('resume_state') if st == 200 and js else None

        # 1. Le défaut : pause puis remise en service d'une base jamais validée.
        st, _ = poser('VALA', 'quarantine')
        verifier(st == 200 and etat('VALA') == 'quarantine', 'base à valider mise en pause (quarantaine)')
        verifier(reprise('VALA') == 'validation', 'évènements : resume_state « validation » (jamais validée)')
        st, js = poser('VALA', 'active')
        verifier(st == 409 and etat('VALA') == 'quarantine',
                 f'remise en service directe « active » refusée (409), base toujours en pause (reçu {st})')
        st, _ = poser('VALA', 'degraded')
        verifier(st == 409 and etat('VALA') == 'quarantine', 'remise en service « dégradée » refusée (409)')
        st, _ = poser('VALA', 'active', admin)
        verifier(st == 409 and etat('VALA') == 'quarantine', 'même un administrateur ne saute pas la validation')
        st, _ = poser('VALA', 'validation')
        verifier(st == 200 and etat('VALA') == 'validation', 'remise « à valider » acceptée')

        # 2. « à valider » → « dégradée » : refusé ; droits de la validation.
        st, _ = poser('VALA', 'degraded')
        verifier(st == 409 and etat('VALA') == 'validation', '« à valider » → « dégradée » refusé (409)')
        for nom in ('lecteur', 'proprio'):
            st, _ = poser('VALA', 'active', jetons[nom])
            verifier(st == 403 and etat('VALA') == 'validation', f'validation refusée à {nom} (403)')
        st, _ = requete(h.port, 'PUT', '/api/v1/bases-settings', {'journal': True}, jeton=admin)
        verifier(st == 200, 'journal des bases activé')
        st, _ = poser('VALA', 'active')
        verifier(st == 200 and etat('VALA') == 'active', 'validation par un opérateur : « à valider » → « active »')
        verifier(q("SELECT (details->>'from') || ' ' || (details->>'to') || ' ' || message || ' '"
                   " || (SELECT username FROM users WHERE id = actor) FROM base_journal"
                   " WHERE mountpoint = 'VALA' ORDER BY id DESC LIMIT 1") == 'validation active base validée oper',
                 'validation notée au journal des bases : départ, arrivée, auteur')

        # 3. Base validée : la remise en service rend l'état d'avant la pause.
        st, _ = poser('VALA', 'quarantine')
        verifier(st == 200 and reprise('VALA') == 'active', 'base validée en pause : resume_state « active »')
        st, _ = poser('VALA', 'active')
        verifier(st == 200 and etat('VALA') == 'active', 'base validée : remise en service « active » acceptée')
        poser('VALA', 'degraded')
        poser('VALA', 'quarantine')
        st, _ = poser('VALA', 'archived')
        verifier(st == 200 and reprise('VALA') == 'degraded',
                 'dégradée → quarantaine → archivée : resume_state « degraded » (état d\'avant la première pause)')
        st, _ = poser('VALA', 'active')
        verifier(st == 200 and etat('VALA') == 'active', 'base validée désarchivée « active »')

        # 4. Pauses enchaînées d'une base jamais validée.
        poser('VALB', 'quarantine')
        st, _ = requete(h.port, 'DELETE', '/api/v1/bases/VALB', jeton=oper)
        verifier(st == 200 and etat('VALB') == 'archived', 'base à valider en pause puis archivée')
        verifier(reprise('VALB') == 'validation', 'archivée sans validation : resume_state « validation »')
        for s in ('active', 'degraded'):
            st, _ = poser('VALB', s)
            verifier(st == 409 and etat('VALB') == 'archived', f'archivée jamais validée → {s} refusé (409)')
        st, _ = poser('VALB', 'quarantine')
        verifier(st == 200 and reprise('VALB') == 'validation', 'archivée → quarantaine : toujours jamais validée')
        st, _ = poser('VALB', 'validation')
        verifier(st == 200 and etat('VALB') == 'validation', 'retour « à valider »')
        st, _ = poser('VALC', 'archived')
        st2, _ = poser('VALC', 'active')
        verifier(st == 200 and st2 == 409, 'à valider → archivée → active refusé (409)')

        # 5. Base créée par un opérateur directement « active » (création, pas transition) puis pausée.
        st, _ = poser('ACTA', 'active')
        poser('ACTA', 'quarantine')
        verifier(reprise('ACTA') == 'active' and poser('ACTA', 'active')[0] == 200,
                 'base validée puis en pause : remise en service rendue « active »')
        verifier(reprise('ACTA') is None, 'base en service : resume_state null (pas de pause)')

        # 6. Évènements purgés : on ne sait plus l'état d'avant la pause → « à valider ».
        poser('PURG', 'active')
        poser('PURG', 'quarantine')
        q("DELETE FROM station_events WHERE mountpoint = 'PURG'")
        verifier(reprise('PURG') == 'validation', 'évènements purgés : resume_state « validation » (prudence)')
        st, _ = poser('PURG', 'active')
        verifier(st == 409, 'évènements purgés : remise directe « active » refusée (409)')

        # 7. Proposition d'un compte IA : ne valide jamais une base.
        st, js = requete(h.port, 'POST', '/api/v1/agents', {'name': 'essai'}, jeton=admin)
        ia = js.get('token', '') if st == 200 and js else ''
        verifier(bool(ia), 'compte IA créé')
        st, js = requete(h.port, 'POST', '/api/v1/agent/proposals',
                         {'kind': 'set_state', 'mountpoint': 'AGNT', 'params': {'state': 'active'},
                          'title': 'activer', 'rationale': 'essai'}, jeton=ia)
        pid = js.get('id') if js else None
        verifier(st == 200 and pid is not None, f'proposition IA « active » déposée (reçu {st})')
        st, js = requete(h.port, 'POST', f'/api/v1/agent/proposals/{pid}/approve', {}, jeton=oper)
        verifier(etat('AGNT') == 'validation', f'proposition IA approuvée : la base reste « à valider » (reçu {st})')
        verifier(q(f"SELECT status || ' ' || (result->>'error') FROM agent_proposals WHERE id = {int(pid or 0)}")
                 == "failed base à valider : seule l'équipe la valide",
                 'proposition IA notée « failed » avec le refus')

        # 8. Surveillance automatique : retour « à valider » = état d'avant oublié.
        poser('SURV', 'active')
        q("INSERT INTO base_watch (mountpoint, verdict, last_action, prior_state) VALUES"
          " ('SURV', 'ok', 'quarantine', 'active')")
        poser('SURV', 'quarantine')
        st, _ = poser('SURV', 'validation')
        verifier(st == 200 and q("SELECT coalesce(prior_state, 'nul') || ' ' || coalesce(last_action, 'nul')"
                                 " FROM base_watch WHERE mountpoint = 'SURV'") == 'nul nul',
                 'retour « à valider » : état d\'avant de la surveillance oublié')
        verifier(etat('SURV') == 'validation', 'surveillance : base restée « à valider »')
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
    with tempfile.TemporaryDirectory(prefix='essai-valid-') as d:
        jouer(Path(a.c).resolve(), base_url, Path(d))
    echecs = ECHECS + socle.ECHECS
    print(f'essai de la validation des bases : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
