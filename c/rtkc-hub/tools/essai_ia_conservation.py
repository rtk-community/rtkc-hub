#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Ce que le hub garde des demandes à l'assistant IA (« Ne rien garder de trop »,
docs/hub-c/assistant-ia.md), de bout en bout : le hub C (assainisseurs) sur une base vide jetable, sur
127.0.0.1, avec un faux fournisseur d'IA local ; rien ne sort de la machine, aucune vraie clé.

  1. la question est gardée après protection : un courriel et une adresse IP tapés dans une question
     sont masqués dans la table ai_requests, qui garde la question telle qu'elle est partie ; le
     courriel n'est nulle part dans la base ni dans le journal du hub ;
  2. l'empreinte SHA-256 du résumé joint (context_sha256) est celle du résumé reçu par le faux
     fournisseur ; une demande refusée (rien n'est parti) n'en a pas ;
  3. GET /api/v1/ai/requests : le lecteur ne reçoit ni question, ni réponse, ni message d'erreur, ni
     empreinte (« text_restricted ») ; témoin : l'opérateur et l'administrateur les reçoivent. Puis
     TOUTES les routes GET de src/routes_table.c, appelées par un lecteur et par un propriétaire de
     base : aucune ne rend le texte d'une demande ; témoin : l'administrateur le retrouve, et
     seulement dans GET /api/v1/ai/requests. Poser une question et voir l'aperçu leur sont refusés ;
  4. une demande restée « en cours » plus de 10 minutes ne compte plus dans le plafond du mois : la
     demande suivante part, et l'ancienne passe en échec ; GET /api/v1/ai/budget ne la compte pas
     non plus ; témoin : une demande en cours depuis 2 minutes compte, et la demande suivante est
     refusée ;
  5. purge (mh-hubctl purge, même code que la purge horaire de mh-poller), 30 jours sans réglage :
     une demande de 31 jours est effacée, une de 29 jours est gardée entière ; entre 30 et 31 jours,
     le texte est effacé et les chiffres restent ; une demande en échec part avec son texte ;
  6. GET et PUT /api/v1/ai/requests/settings : durée réglée par l'administrateur seul, de 1 à 182
     jours ; raccourcir efface tout de suite ; le compte du mois ne bouge pas ; journal de
     modération ; le plafond de conservation l'emporte.

Lancé par « make essai-ia-conservation » sous tools/base_jetable.sh.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import essai_premier_mdp as socle  # noqa: E402  (Hub, psql, base jetable)
from essai_journaux_d4 import requete, login  # noqa: E402
from essai_ia_apercu import FauxFournisseur  # noqa: E402
from essai_portee_ia import appel, chemin, routes_get  # noqa: E402  (toutes les routes GET du hub)

ADMIN = 'MotDePasseAdminFactice-0001'
MDP = 'MotDePasseCompteFactice-0002'
CLE = 'cle-essai-factice-0123456789'
ECHECS = []
COURRIEL, ADRESSE = 'paul.martin@exemple.net', '192.0.2.44'
QUESTION = f'Pourquoi la base coupe-t-elle ? Écrire à {COURRIEL}, le relais {ADRESSE} ne répond plus'
PROTEGEE = 'Pourquoi la base coupe-t-elle ? Écrire à [courriel], le relais [adresse IP] ne répond plus'
REPONSE = 'Avis : vérifier l’alimentation.'  # réponse du faux fournisseur (essai_ia_apercu.py)
DEBUT, FIN = 'Résumé de situation du hub (JSON) :\n\n', '\n\nQuestion de l\'opérateur : '
REGL, DUREE, DEMANDES = '/api/v1/ai/reglages', '/api/v1/ai/requests/settings', '/api/v1/ai/requests'
MARGE = 60  # secondes de part et d'autre d'une borne
JOUR = 86400


def verifier(cond, quoi):
    print(('ok    ' + quoi) if cond else ('ÉCHEC ' + quoi))
    if not cond:
        ECHECS.append(quoi)


class Essai:
    def __init__(self, h, ff, hubctl, base_url):
        self.h, self.ff, self.hubctl, self.base_url = h, ff, hubctl, base_url
        self.jetons = {}

    def q(self, sql):
        return socle.psql(self.base_url, 'essai_ia_garde', sql)

    def ouvrir(self, nom, mdp):
        st, js = login(self.h.port, nom, mdp, None)
        verifier(st == 200 and js and 'token' in js, f'connexion de « {nom} » ({st})')
        return (js or {}).get('token', '')

    def __call__(self, qui, methode, chemin, corps=None):
        return requete(self.h.port, methode, chemin, corps, jeton=self.jetons.get(qui))

    def mois(self):
        """Demandes et coût du mois, tels que le plafond les compte (GET /api/v1/ai/reglages)."""
        st, js = self('admin', 'GET', REGL)
        m = (js or {}).get('mois') or {}
        return m.get('demandes'), m.get('cout')

    def budget(self):
        """Demandes du mois selon GET /api/v1/ai/budget (forme du hub Rust)."""
        return ((self('admin', 'GET', '/api/v1/ai/budget')[1]) or {}).get('requests_month')

    def ligne(self, age_s, etat='done', texte='REP-TEXTE', cout='0.002', depuis_mois=False):
        """Une demande vieille de `age_s` secondes, avec tout ce qu'une vraie ligne porte. Rend son id."""
        quand = f"clock_timestamp() - make_interval(secs => {age_s})"
        if depuis_mois:  # jamais avant le début du mois : la ligne compte dans le mois quel que soit le jour
            quand = f"greatest(date_trunc('month', now(), 'UTC'), {quand})"
        reponse = f"'{texte} réponse'" if etat == 'done' else 'NULL'
        vide, etat = etat == 'vide', 'failed' if etat == 'vide' else etat  # réponse sans texte : échec, mais facturé
        erreur = f"'{texte} erreur'" if etat in ('failed', 'refused') else 'NULL'
        jetons = '900, 20' if etat == 'done' or vide else 'NULL, NULL'
        return self.q(
            "INSERT INTO ai_requests (created_at, created_by, kind, mountpoint, question, model, context_chars, status, "
            "answer, error, input_tokens, output_tokens, cost_usd, provider, finished_at, context_sha256) "
            f"VALUES ({quand}, (SELECT id FROM users WHERE username = 'operateur.garde'), 'ask', 'GARDE1', "
            f"'{texte} question', 'modele-essai', 1234, '{etat}', {reponse}, {erreur}, {jetons}, "
            f"{cout if vide or etat in ('done', 'pending') else 'NULL'}, 'anthropic', "
            f"{'NULL' if etat == 'pending' else quand}, {'NULL' if etat == 'refused' else chr(39) + 'ab' * 32 + chr(39)}) "
            "RETURNING id")

    def lue(self, ident):
        """La ligne `ident` en JSON, ou None si elle n'existe plus."""
        v = self.q(f"SELECT row_to_json(r) FROM ai_requests r WHERE id = {ident}")
        return json.loads(v) if v else None

    def purger(self, titre):
        r = subprocess.run([str(self.hubctl), 'purge'], env=dict(self.h.env_hubctl), capture_output=True, timeout=180,
                           stdin=subprocess.DEVNULL)
        verifier(r.returncode == 0, f'{titre} : mh-hubctl purge réussit ({r.returncode} {r.stderr.decode(errors="replace")[-300:]})')

    def demander(self, qui='operateur', question=QUESTION):
        return self(qui, 'POST', '/api/v1/ai/ask', {'question': question})


def entiere(x, texte='REP-TEXTE'):
    return bool(x) and x['question'] == f'{texte} question' and x['answer'] == f'{texte} réponse' and x['mountpoint'] == 'GARDE1' \
        and x['created_by'] is not None and x['context_sha256'] == 'ab' * 32


def sans_texte(x, etat='done'):
    """Texte effacé, chiffres gardés (ce que le plafond du mois compte)."""
    return bool(x) and x['question'] == '' and x['answer'] is None and x['error'] is None and x['mountpoint'] is None \
        and x['created_by'] is None and x['context_sha256'] is None and x['status'] == etat \
        and x['model'] == 'modele-essai' and x['input_tokens'] == 900 and x['output_tokens'] == 20 \
        and x['cost_usd'] == 0.002 and x['provider'] == 'anthropic'


def question_gardee(e):
    print('== 1. La question est gardée après protection ; 2. empreinte du résumé envoyé')
    st, rep = e.demander()
    verifier(st == 200 and (rep or {}).get('status') == 'done', f'demande : 200, répondue ({st}, {rep})')
    ident = (rep or {}).get('id') or 0
    x = e.lue(ident) or {}
    verifier(x.get('question') == PROTEGEE, f'table ai_requests : courriel et adresse IP masqués ({x.get("question")!r})')
    brut = json.dumps(x, ensure_ascii=False)
    verifier(COURRIEL not in brut and ADRESSE not in brut and 'exemple.net' not in brut,
             'table ai_requests : ni le courriel ni l\'adresse IP tapés, dans aucune colonne')
    verifier(len(e.ff.recus) == 1, f'une requête reçue par le faux fournisseur ({len(e.ff.recus)})')
    contenu = json.loads(e.ff.recus[-1]['corps'])['messages'][0]['content'] if e.ff.recus else ''
    verifier(contenu.startswith(DEBUT) and FIN in contenu, 'message reçu : résumé puis question')
    resume, _, partie = contenu[len(DEBUT):].rpartition(FIN)
    verifier(partie == x.get('question'), 'la question gardée est exactement celle qui est partie')
    empreinte = hashlib.sha256(resume.encode()).hexdigest()
    verifier(x.get('context_sha256') == empreinte,
             f'empreinte gardée = SHA-256 du résumé reçu par le fournisseur ({x.get("context_sha256")} / {empreinte})')
    verifier(x.get('context_chars') == len(resume.encode()), f'taille du résumé gardée ({x.get("context_chars")})')
    copie = socle.copie_base(e.base_url, 'essai_ia_garde')
    verifier(COURRIEL not in copie and 'exemple.net' not in copie, 'copie de toute la base : le courriel tapé n\'y est nulle part')
    return ident


def lecteur(e, ident):
    print('== 3. Le lecteur ne reçoit pas le texte')
    e.ligne(120, 'failed', 'REP-ECHEC')
    st, _ = e(None, 'GET', DEMANDES)
    verifier(st == 401, f'sans compte : 401 ({st})')
    st, js = e('lecteur', 'GET', DEMANDES)
    lignes = (js or {}).get('requests') or []
    brut = json.dumps(js, ensure_ascii=False)
    verifier(st == 200 and len(lignes) == 2, f'lecteur : 200, les 2 demandes listées ({st}, {len(lignes)})')
    verifier(all(x.get('question') is None and x.get('answer') is None and x.get('error') is None
                 and 'context_sha256' not in x for x in lignes) and len(lignes) > 0,
             'lecteur : ni question, ni réponse, ni message d\'erreur, ni empreinte')
    verifier(not any(t in brut for t in ('[courriel]', 'Pourquoi', REPONSE, 'REP-ECHEC', 'Avis')),
             'lecteur : aucun texte de question ni de réponse dans toute la réponse')
    verifier((js or {}).get('text_restricted') is True, 'lecteur : la réponse dit que le texte est réservé (text_restricted)')
    moi = next((x for x in lignes if x.get('id') == ident), {})
    verifier(moi.get('status') == 'done' and moi.get('model') == 'modele-essai' and moi.get('input_tokens') == 900
             and moi.get('by') == 'operateur.garde', f'lecteur : date, auteur, modèle, jetons et état restent lisibles ({moi})')
    for qui in ('operateur', 'admin'):
        st, js = e(qui, 'GET', DEMANDES)
        lignes = (js or {}).get('requests') or []
        moi = next((x for x in lignes if x.get('id') == ident), {})
        verifier(st == 200 and moi.get('question') == PROTEGEE and moi.get('answer') == REPONSE
                 and len(moi.get('context_sha256') or '') == 64, f'témoin, {qui} : question protégée, réponse et empreinte ({moi})')
        verifier('text_restricted' not in (js or {}) and any(x.get('error') == 'REP-ECHEC erreur' for x in lignes),
                 f'témoin, {qui} : message d\'erreur lisible, rien de réservé')


def toutes_les_routes(e):
    print('== 3 bis. Aucune autre route ne rend le texte des demandes')
    repere = 'REPTOUTES'
    lignes = [e.ligne(60, 'done', repere), e.ligne(60, 'failed', repere)]
    marques = (repere, 'ab' * 32, 'le relais [adresse IP] ne répond plus', REPONSE)
    chemins = [chemin(m) for m, _ in routes_get()] + [f'/api/v1/search?q={q}' for q in (repere, 'GARDE1', 'relais')]
    verifier(len(chemins) > 250, f'routes GET lues dans src/routes_table.c ({len(chemins)})')
    # au moins tant de lectures servies (200) : sinon l'essai ne parcourt rien
    for qui, servies in (('lecteur', 100), ('proprietaire', 30), ('admin', 100)):
        ouvertes, trouvees = 0, []
        for c in chemins:
            st, corps = appel(e.h.port, 'GET', c, e.jetons[qui])
            ouvertes += st == 200
            # la recherche rend la question posée (« q ») : elle vient du demandeur
            if any(m in corps.replace(f'"q":"{repere}"', '') for m in marques):
                trouvees.append(c)
        if qui == 'admin':
            verifier(trouvees == [DEMANDES] and ouvertes >= servies, f'témoin, admin : le texte est retrouvé, dans {DEMANDES} seulement ({trouvees})')
        else:
            verifier(not trouvees and ouvertes >= servies,
                     f'{qui} : aucune des {len(chemins)} lectures ({ouvertes} servies) ne rend le texte d\'une demande ({trouvees})')
            for voie in ('ask', 'apercu'):
                st, _ = e(qui, 'POST', f'/api/v1/ai/{voie}', {'question': QUESTION})
                verifier(st == 403, f'{qui} : POST /api/v1/ai/{voie} refusé ({st})')
    e.q(f"DELETE FROM ai_requests WHERE id IN ({', '.join(lignes)})")


def en_cours(e):
    print('== 4. Une demande restée « en cours » ne compte plus')
    d0, c0 = e.mois()
    b0 = e.budget()
    verifier(d0 == 1 and b0 == 1, f'avant : 1 demande ce mois ({d0}, budget {b0})')
    vieille = e.ligne(11 * 60, 'pending', 'REP-ANCIENNE', cout='19.99')
    d1, c1 = e.mois()
    verifier(d1 == d0 and c1 == c0, f'en cours depuis 11 minutes : ni comptée ni son coût ({d0}, {c0} → {d1}, {c1})')
    verifier(e.budget() == b0, f'en cours depuis 11 minutes : pas comptée non plus par GET /api/v1/ai/budget ({b0} → {e.budget()})')
    n = len(e.ff.recus)
    st, rep = e.demander()
    verifier(st == 200 and (rep or {}).get('status') == 'done' and len(e.ff.recus) == n + 1,
             f'la demande suivante part, le plafond n\'est pas atteint ({st}, {rep})')
    x = e.lue(vieille) or {}
    verifier(x.get('status') == 'failed' and 'abandonnée' in (x.get('error') or '') and x.get('cost_usd') is None
             and x.get('finished_at') is not None, f'l\'ancienne demande est passée en échec ({x.get("status")}, {x.get("error")})')
    jeune = e.ligne(2 * 60, 'pending', 'REP-RECENTE', cout='19.99', depuis_mois=True)
    d2, c2 = e.mois()
    verifier(d2 == d0 + 2 and c2 is not None and c2 > 19.9, f'témoin, en cours depuis 2 minutes : comptée, avec son coût ({d2}, {c2})')
    verifier(e.budget() == b0 + 2, f'témoin, en cours depuis 2 minutes : comptée aussi par GET /api/v1/ai/budget ({e.budget()})')
    n = len(e.ff.recus)
    st, rep = e.demander()
    verifier(st == 409 and 'budget mensuel épuisé' in json.dumps(rep, ensure_ascii=False) and len(e.ff.recus) == n,
             f'témoin : la demande suivante est refusée, rien ne part ({st}, {rep})')
    refus = json.loads(e.q("SELECT row_to_json(r) FROM ai_requests r WHERE status = 'refused' ORDER BY id DESC LIMIT 1") or '{}')
    verifier(refus.get('question') == PROTEGEE and refus.get('context_sha256') is None,
             f'demande refusée : question protégée elle aussi, pas d\'empreinte ({refus.get("question")!r}, {refus.get("context_sha256")})')
    verifier((e.lue(jeune) or {}).get('status') == 'pending', 'témoin : la demande en cours depuis 2 minutes le reste')
    e.q(f"DELETE FROM ai_requests WHERE id = {jeune}")
    oubliee = e.ligne(15 * 60, 'pending', 'REP-OUBLIEE', cout='0.5')
    e.purger('demande en cours oubliée')
    verifier((e.lue(oubliee) or {}).get('status') == 'failed', 'la purge passe en échec une demande restée en cours')


def purge_defaut(e):
    print('== 5. Purge, 30 jours sans réglage')
    for qui in ('lecteur', 'operateur'):
        st, js = e(qui, 'GET', DUREE)
        js = js or {}
        verifier(st == 200 and js.get('days') == 30 and js.get('origin') == 'defaut' and js.get('setting_days') is None
                 and js.get('default_days') == 30 and js.get('min_days') == 1 and js.get('max_days') == 182
                 and js.get('row_days') == 31 and js.get('capped') is False, f'{qui} : 30 jours sans réglage ({st}, {js})')
    verifier(e(None, 'GET', DUREE)[0] == 401, 'durée gardée sans compte : 401')
    j31, j29 = e.ligne(31 * JOUR), e.ligne(29 * JOUR)
    j31m, j30p, j30m = e.ligne(31 * JOUR - MARGE), e.ligne(30 * JOUR + MARGE), e.ligne(30 * JOUR - MARGE)
    echec = e.ligne(30 * JOUR + MARGE, 'failed')
    refus = e.ligne(30 * JOUR + MARGE, 'refused')
    echec_jeune = e.ligne(29 * JOUR, 'failed')
    vide, vide_vieille = e.ligne(30 * JOUR + MARGE, 'vide'), e.ligne(31 * JOUR + MARGE, 'vide')
    e.purger('30 jours')
    verifier(e.lue(j31) is None, 'une demande de 31 jours est effacée')
    verifier(entiere(e.lue(j29)), 'une demande de 29 jours est gardée entière')
    verifier(entiere(e.lue(j30m)), f'30 jours − {MARGE} s : gardée entière')
    for nom, ident in ((f'30 jours + {MARGE} s', j30p), (f'31 jours − {MARGE} s', j31m)):
        verifier(sans_texte(e.lue(ident)), f'{nom} : texte effacé, chiffres gardés ({e.lue(ident)})')
    verifier(e.lue(echec) is None and e.lue(refus) is None, 'en échec ou refusée, plus de 30 jours : la ligne part avec son texte')
    verifier((e.lue(echec_jeune) or {}).get('error') == 'REP-TEXTE erreur', 'en échec, 29 jours : gardée')
    verifier(sans_texte(e.lue(vide), 'failed') and e.lue(vide_vieille) is None,
             f'réponse vide (échec facturé) : comme une répondue, chiffres gardés 31 jours ({e.lue(vide)})')
    st, js = e('operateur', 'GET', DEMANDES)
    eff = [x for x in (js or {}).get('requests') or [] if x.get('id') in (int(j30p), int(j31m))]
    verifier(len(eff) == 2 and all(x.get('text_erased') is True and x.get('question') == '' and x.get('answer') is None for x in eff),
             f'liste : une demande au texte effacé le dit (text_erased) ({eff})')
    verifier(not any('text_erased' in x for x in (js or {}).get('requests') or [] if x.get('id') == int(j29)),
             'liste : une demande entière ne porte pas text_erased')


def reglage(e):
    print('== 6. Durée réglée par l\'administrateur')
    for qui in ('lecteur', 'operateur'):
        verifier(e(qui, 'PUT', DUREE, {'days': 7})[0] == 403, f'réglage par « {qui} » refusé')
    verifier(e(None, 'PUT', DUREE, {'days': 7})[0] == 401, 'réglage sans compte : 401')
    for mauvais in (183, 0, -1, 365, '30', 30.5, None):
        st, _ = e('admin', 'PUT', DUREE, {'days': mauvais})
        verifier(st == 400, f'durée {mauvais!r} refusée ({st})')
    st, js = e('admin', 'PUT', DUREE, {'days': 183})
    verifier(st == 400 and '182' in str((js or {}).get('error')), f'183 : refus qui dit 182 ({js})')
    verifier(e('admin', 'PUT', DUREE, {'days': 7, 'autre': 1})[0] == 400, 'champ inconnu refusé')
    verifier(e.q("SELECT count(*) FROM settings WHERE key = 'ia:demandes_jours'") == '0', 'aucun refus gardé')

    huit, six = e.ligne(8 * JOUR, depuis_mois=True), e.ligne(6 * JOUR)
    echec = e.ligne(8 * JOUR, 'failed')
    d0, c0 = e.mois()
    st, js = e('admin', 'PUT', DUREE, {'days': 7})
    js = js or {}
    verifier(st == 200 and js.get('days') == 7 and js.get('setting_days') == 7 and js.get('origin') == 'reglage'
             and js.get('row_days') == 31, f'7 jours acceptés ({st}, {js})')
    # « huit » est ramenée au début du mois si le mois a moins de 8 jours : son texte reste alors à effacer plus tard
    vieux = e.q(f"SELECT created_at < now() - make_interval(secs => {7 * JOUR}) FROM ai_requests WHERE id = {huit}") == 't'
    if vieux:
        verifier(js.get('erased_texts', 0) >= 1 and sans_texte(e.lue(huit)),
                 f'durée raccourcie : le texte de plus de 7 jours part tout de suite, sans attendre la purge ({e.lue(huit)})')
    else:
        print('note  mois de moins de 8 jours : effacement immédiat vérifié sur la seule demande en échec')
    verifier(js.get('erased_rows', 0) >= 1 and e.lue(echec) is None, 'durée raccourcie : la demande en échec de 8 jours part tout de suite')
    verifier(entiere(e.lue(six)), 'une demande de 6 jours est gardée entière')
    d1, c1 = e.mois()
    verifier(d1 == d0 and c1 == c0 and d0 >= 3, f'le compte du mois ne bouge pas : les chiffres restent ({d0}, {c0} → {d1}, {c1})')
    det = e.q("SELECT details::text FROM moderation_log WHERE action = 'ai_requests_settings' ORDER BY id DESC LIMIT 1")
    verifier('"days": 7' in det and '"previous_days": 30' in det, f'journal de modération : 7 jours, 30 avant ({det})')

    st, js = e('admin', 'PUT', DUREE, {'days': 60})
    verifier(st == 200 and (js or {}).get('days') == 60 and (js or {}).get('row_days') == 60, f'60 jours acceptés ({st}, {js})')
    j59, j61 = e.ligne(60 * JOUR - MARGE), e.ligne(60 * JOUR + MARGE)
    e.purger('60 jours')
    verifier(entiere(e.lue(j59)), f'réglage 60 jours : 60 jours − {MARGE} s gardée entière')
    verifier(e.lue(j61) is None, f'réglage 60 jours : 60 jours + {MARGE} s effacée')

    e.q("INSERT INTO settings (key, value) VALUES ('conservation:jours', '{\"jours\": 10}')")
    st, js = e('operateur', 'GET', DUREE)
    verifier(st == 200 and (js or {}).get('days') == 10 and (js or {}).get('capped') is True and (js or {}).get('cap_days') == 10,
             f'plafond de conservation de 10 jours : il l\'emporte ({js})')
    j11, j9 = e.ligne(10 * JOUR + MARGE), e.ligne(10 * JOUR - MARGE)
    e.purger('plafond de 10 jours')
    verifier(sans_texte(e.lue(j11)) and entiere(e.lue(j9)), 'plafond de 10 jours : texte effacé au-delà, gardé en deçà')
    e.q("DELETE FROM settings WHERE key = 'conservation:jours'")
    e.q("UPDATE settings SET value = '{\"jours\": \"beaucoup\"}' WHERE key = 'ia:demandes_jours'")
    st, js = e('operateur', 'GET', DUREE)
    verifier(st == 200 and (js or {}).get('days') == 30 and (js or {}).get('setting_unreadable') is True,
             f'réglage illisible : 30 jours, et c\'est dit ({js})')


def jouer(binaire, hubctl, base_url, racine):
    socle.psql(base_url, 'postgres', 'CREATE DATABASE essai_ia_garde')
    ff = FauxFournisseur()
    h = socle.Hub(binaire, base_url, 'essai_ia_garde', racine / 'a',
                  {'ADMIN_PASSWORD': ADMIN, 'ANTHROPIC_API_KEY': CLE, 'ANTHROPIC_API_URL': f'http://127.0.0.1:{ff.port}/'})
    e = Essai(h, ff, hubctl, base_url)
    try:
        verifier(h.attendre(), 'le hub démarre')
        e.jetons['admin'] = e.ouvrir('admin', ADMIN)
        for nom, role in (('operateur', 'operator'), ('lecteur', 'viewer'), ('proprietaire', 'owner')):
            st, _ = e('admin', 'POST', '/api/v1/users', {'username': f'{nom}.garde', 'password': MDP, 'role': role})
            verifier(st == 200, f'compte {nom} créé ({st})')
            e.jetons[nom] = e.ouvrir(f'{nom}.garde', MDP)
        ident = question_gardee(e)
        lecteur(e, ident)
        toutes_les_routes(e)
        en_cours(e)
        purge_defaut(e)
        reglage(e)
    finally:
        code = h.arreter()
        ff.arreter()
    verifier(code == 0, f'le hub s\'arrête proprement (code {code})')
    journal = h.texte()
    socle.ECHECS.clear()
    socle.sans_rapport_assainisseur(journal, 'journal du hub')
    ECHECS.extend(socle.ECHECS)
    verifier(COURRIEL not in journal and 'exemple.net' not in journal, 'journal du hub : le courriel tapé n\'y est pas')
    verifier('assistant IA : texte des demandes gardé 7 jours' in journal, 'journal du hub : réglage de la durée noté')
    verifier('operateur.garde' not in journal and CLE not in journal, 'journal du hub : ni compte ni clé')


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    ap.add_argument('--c', required=True, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--hubctl', required=True, help='mh-hubctl (assainisseurs)')
    a = ap.parse_args()
    base_url = os.environ.get('MH_PUB_DB_URL')
    if not base_url:
        sys.exit('MH_PUB_DB_URL absent : lancer sous tools/base_jetable.sh')
    with tempfile.TemporaryDirectory(prefix='essai-ia-garde-') as d:
        jouer(Path(a.c).resolve(), Path(a.hubctl).resolve(), base_url, Path(d))
    print(f'essai de ce qui est gardé des demandes à l\'assistant IA : {"OK" if not ECHECS else str(len(ECHECS)) + " échec(s)"}')
    return 1 if ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
