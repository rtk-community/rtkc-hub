#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Décision d'une proposition d'un compte IA, de bout en bout : le hub C (assainisseurs) sur une base vide
jetable, sur 127.0.0.1. Aucune IA n'est interrogée : les propositions sont déposées par l'essai.

  1. une proposition est décidée une seule fois, même quand plusieurs opérateurs répondent ensemble : le geste
     est fait une fois si elle est acceptée, jamais si elle est refusée, et un seul reçoit une réponse 200 ;
  2. sept jours après son dépôt, ou une fois son compte IA échu ou retiré, elle n'est plus acceptée ; la page
     la montre périmée ;
  3. le hub s'arrête entre la décision et le geste : la proposition n'est pas rejouée, et la page dit que le
     résultat est à vérifier ;
  4. acquitter une alerte : l'opérateur voit son niveau, sa base et son texte, donnés par le hub. Une alerte
     qu'un compte IA ne lit pas répond comme un numéro inconnu, au dépôt comme à l'approbation.

Lancé par « make essai-ia-gestes » sous tools/base_jetable.sh.
"""
import argparse
import os
import sys
import tempfile
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_ia_mention as mention  # noqa: E402
import essai_premier_mdp as socle  # noqa: E402

verifier = mention.verifier
BASE = 'essai_ia_gestes'
TOURS = 12


class Essai(mention.Essai):
    def q(self, sql):
        return socle.psql(self.base_url, BASE, sql)

    def deposer(self, genre, **corps):
        st, js = self('ia', 'POST', '/api/v1/agent/proposals',
                      {'kind': genre, 'title': 'Essai', 'rationale': 'Essai', **corps})
        (js or {}).pop('request_id', None)  # propre à chaque requête
        return st, js

    def etat(self, ident):
        return self.q(f'SELECT status FROM agent_proposals WHERE id = {int(ident)}')

    def liste(self, ident, qui=mention.OPERATEUR):
        st, js = self(qui, 'GET', '/api/v1/agent/proposals?limit=100')
        return next((p for p in (js or {}).get('proposals') or [] if p['id'] == ident), {}) if st == 200 else {}

    def ouverte(self, ident):
        """Alertes encore ouvertes de cette proposition."""
        return int(self.q(f"SELECT count(*) FROM alerts WHERE key = 'agent:proposal:{int(ident)}' AND resolved_at IS NULL"))

    def faits(self, ident):
        """Messages partis à la Station pour cette proposition."""
        return int(self.q("SELECT count(*) FROM station_events WHERE type = 'operator_message' "
                          f"AND data->>'proposal' = '{int(ident)}'"))


def ensemble(e):
    print('== 1. Plusieurs réponses en même temps')
    for tour in range(TOURS):
        ident = e.proposer(f'Message du tour {tour}.')[1]['id']
        suites = ['approve'] * 7 + ['reject']
        depart, rendus = threading.Barrier(len(suites)), [None] * len(suites)

        def repondre(i, suite):
            depart.wait()
            rendus[i] = e.decider(ident, suite, 'admin' if i % 2 else mention.OPERATEUR)

        fils = [threading.Thread(target=repondre, args=x) for x in enumerate(suites)]
        for f in fils:
            f.start()
        for f in fils:
            f.join()
        codes, etat = sorted(r[0] for r in rendus), e.etat(ident)
        verifier(codes == [200] + [409] * 7 and etat in ('approved', 'rejected') and e.faits(ident) == (etat == 'approved'),
                 f'tour {tour + 1} : une seule réponse retenue ({etat}), geste fait {e.faits(ident)} fois ({codes})')


def perimees(e):
    print('== 2. Propositions périmées')
    vieille = e.proposer('Message de la semaine dernière.')[1]['id']
    e.q(f"UPDATE agent_proposals SET created_at = now() - interval '8 days' WHERE id = {vieille}")
    st, js = e.decider(vieille)
    verifier(st == 409 and 'périmée' in (js or {}).get('error', '') and e.faits(vieille) == 0, f'huit jours après son dépôt : refusée (409), rien ne part ({st}, {js})')
    verifier(e.etat(vieille) == 'expired', f'elle est marquée périmée ({e.etat(vieille)})')
    verifier(e.ouverte(vieille) == 0, 'son alerte est close')
    # périmée par une version d'avant, alerte restée ouverte et encore attachée à sa base
    avant = e.proposer('Message périmé depuis longtemps.')[1]['id']
    e.q(f"UPDATE agent_proposals SET status = 'expired', decided_at = now() WHERE id = {avant}")
    e.q(f"UPDATE alerts SET mountpoint = 'MENT1' WHERE key = 'agent:proposal:{avant}'")
    vus = e.autres()
    e.liste(avant)
    verifier(e.ouverte(avant) == 0 and e.autres() == vus, 'déjà périmée avant cette version : son alerte est close à la lecture, sans rien envoyer à la Station')
    # une autre lecture tient déjà l'alerte : celle-ci n'attend pas, et l'alerte se ferme à la suivante
    tenue = e.proposer('Message dont une autre lecture ferme l\'alerte.')[1]['id']
    e.q(f"UPDATE agent_proposals SET status = 'expired', decided_at = now() WHERE id = {tenue}")
    verrou = threading.Thread(target=lambda: e.q(f"BEGIN; SELECT id FROM alerts WHERE key = 'agent:proposal:{tenue}' FOR UPDATE; SELECT pg_sleep(4); COMMIT"))
    verrou.start()
    socle.time.sleep(1)
    debut = socle.time.monotonic()
    p = e.liste(tenue)
    duree = socle.time.monotonic() - debut
    verifier(p.get('status') == 'expired' and duree < 2, f'alerte tenue par une autre lecture : la liste répond sans attendre ({p.get("status")}, {duree:.1f} s)')
    verrou.join()
    e.liste(tenue)
    verifier(e.ouverte(tenue) == 0, 'puis son alerte est close à la lecture suivante')
    for quoi, sql in (('échu', "UPDATE ai_agents SET expires_at = now() - interval '1 minute'"),
                      ('retiré', 'UPDATE ai_agents SET revoked_at = now()')):
        for lire in (False, True):
            ident = e.proposer(f'Message d\'un compte {quoi}.')[1]['id']
            e.q(sql)
            if lire:
                p = e.liste(ident)
                verifier(p.get('status') == 'expired', f'compte {quoi} : la page montre la proposition périmée ({p.get("status")})')
            st, js = e.decider(ident)
            verifier(st == 409 and e.faits(ident) == 0 and e.etat(ident) == 'expired', f'compte {quoi} : approbation refusée (409), rien ne part ({st}, {js}, {e.etat(ident)})')
            verifier(e.ouverte(ident) == 0, f'compte {quoi} : son alerte est close')
            e.q("UPDATE ai_agents SET revoked_at = NULL, expires_at = now() + interval '1 day'")
    # compte retiré par l'administrateur : ses propositions et leurs alertes se ferment avec lui
    st, js = e('admin', 'POST', '/api/v1/agents', {'name': 'IA retirée', 'missions': '', 'expires_days': 1})
    garde, e.jetons['ia'] = e.jetons['ia'], js['token']
    ident = e.proposer('Message d\'un compte que l\'administrateur retire.')[1]['id']
    st, _ = e('admin', 'DELETE', f'/api/v1/agents/{js["id"]}')
    e.jetons['ia'] = garde
    verifier(st == 200 and e.etat(ident) == 'expired' and e.ouverte(ident) == 0, f'compte retiré par l\'administrateur : proposition périmée, alerte close ({st}, {e.etat(ident)}, {e.ouverte(ident)})')
    ident = e.proposer('Message du jour.')[1]['id']
    e.q(f"UPDATE agent_proposals SET created_at = now() - interval '6 days' WHERE id = {ident}")
    st, js = e.decider(ident)
    verifier(st == 200 and e.faits(ident) == 1 and e.ouverte(ident) == 0, f'témoin : six jours après son dépôt, elle est encore acceptée ({st}, {js})')


def acquitter(e):
    print('== 4. Acquitter une alerte')
    e.q("INSERT INTO alerts (key, level, source, mountpoint, message) VALUES "
        "('essai:batterie', 'warning', 'surveillance', 'MENT1', 'MENT1 : batterie à 11,2 V'), "
        "('securite:essai', 'critical', 'securite', NULL, 'Essais de mot de passe'), "
        "('essai:source', 'warning', 'pairing', NULL, 'Station à relier')")
    num = {k: int(e.q(f"SELECT id FROM alerts WHERE key = '{k}'")) for k in ('essai:batterie', 'securite:essai', 'essai:source')}
    inconnu = e.deposer('ack_alert', params={'alert_id': 987654})
    verifier(inconnu[0] == 400, f'numéro inconnu : refusé au dépôt ({inconnu})')
    for k in ('securite:essai', 'essai:source'):
        r = e.deposer('ack_alert', params={'alert_id': num[k]})
        verifier(r == inconnu, f'alerte que le compte IA ne lit pas : même réponse qu\'un numéro inconnu ({r})')
    st, js = e.deposer('ack_alert', params={'alert_id': num['essai:batterie']})
    ident = (js or {}).get('id') or 0
    vue = {k: (e.liste(ident).get('alert') or {}).get(k) for k in ('level', 'mountpoint', 'message', 'open')}
    verifier(vue == {'level': 'warning', 'mountpoint': 'MENT1', 'message': 'MENT1 : batterie à 11,2 V', 'open': True},
             f'l\'opérateur voit niveau, base et texte de l\'alerte ({vue})')
    verifier('alert' not in e.liste(ident, 'ia'), 'le compte IA, lui, ne reçoit que ce qu\'il a écrit')
    # proposition gardée d'avant cette règle
    vieux = {}
    for k in ('securite:essai', 'essai:source'):
        vieux[k] = e.deposer('note')[1]['id']
        e.q(f"UPDATE agent_proposals SET kind = 'ack_alert', params = '{{\"alert_id\": {num[k]}}}' WHERE id = {vieux[k]}")
        st, js = e.decider(vieux[k])
        verifier(st == 200 and js.get('status') == 'failed' and js['result'].get('error') == inconnu[1]['error'],
                 f'à l\'approbation aussi : échec, comme un numéro inconnu ({st}, {js})')
        verifier(e.q(f'SELECT acked_at IS NULL FROM alerts WHERE id = {num[k]}') == 't', 'l\'alerte reste à acquitter')
    st, js = e.decider(ident)
    verifier(st == 200 and js.get('result') == {'acked': True} and
             e.q(f"SELECT acked_by FROM alerts WHERE id = {num['essai:batterie']}") == mention.OPERATEUR,
             f'témoin : une alerte ordinaire est acquittée au nom de l\'opérateur ({st}, {js})')


def arret(e):
    """Le hub est arrêté net pendant que le geste attend un verrou de la base."""
    print('== 3. Arrêt entre la décision et le geste')
    ident = e.proposer('Message interrompu.')[1]['id']
    verrou = threading.Thread(target=lambda: e.q('BEGIN; LOCK TABLE station_events IN ACCESS EXCLUSIVE MODE; SELECT pg_sleep(4); COMMIT'))
    verrou.start()
    socle.time.sleep(1)
    def approuver():
        try:
            e.decider(ident)
        except Exception:  # noqa: BLE001  (liaison coupée par l'arrêt : attendu)
            pass
    a = threading.Thread(target=approuver)
    a.start()
    socle.time.sleep(1)
    r = e.q(f"SELECT status, decided_by IS NOT NULL, result->>'error' FROM agent_proposals WHERE id = {ident}")
    verifier(r.startswith('failed|t|') and 'vérifier' in r, f'pendant le geste, la proposition est déjà prise, son résultat dit à vérifier ({r})')
    e.h.p.kill()
    a.join()
    verrou.join()
    return ident


def jouer(binaire, base_url, racine):
    socle.psql(base_url, 'postgres', f'CREATE DATABASE {BASE}')
    env = {'ADMIN_PASSWORD': mention.ADMIN}
    h = socle.Hub(binaire, base_url, BASE, racine / 'a', env)
    verifier(h.attendre(), 'le hub démarre')
    e = Essai(h, base_url)
    mention.preparer(e)
    ensemble(e)
    perimees(e)
    acquitter(e)
    ident = arret(e)
    h.p.wait()
    socle.sans_rapport_assainisseur(h.texte(), 'journal du hub')
    e.h = h = socle.Hub(binaire, base_url, BASE, racine / 'b', env)
    try:
        verifier(h.attendre(), 'le hub redémarre')
        fait = e.faits(ident)
        st, js = e.decider(ident)
        verifier(st == 409 and e.faits(ident) == fait and fait <= 1, f'après le redémarrage, elle n\'est pas rejouée ({st}, {js}, {fait})')
        p = e.liste(ident)
        verifier('vérifier' in str((p.get('result') or {}).get('error')), f'la page dit que le résultat est à vérifier ({p.get("status")}, {p.get("result")})')
        verifier(e.q(f"SELECT count(*) FROM alerts WHERE key = 'agent:proposal:{ident}' AND resolved_at IS NULL") == '0', 'son alerte est close')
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
    with tempfile.TemporaryDirectory(prefix='essai-ia-gestes-') as d:
        jouer(Path(a.c).resolve(), base_url, Path(d))
    echecs = mention.ECHECS + socle.ECHECS
    print(f'essai des propositions d\'un compte IA : {"OK" if not echecs else str(len(echecs)) + " échec(s)"}')
    for x in echecs:
        print('  - ' + x)
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
