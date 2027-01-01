#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Politique de sécurité de contenu (CSP) du hub C, audit F-09 : preuve en service.

    python3 -I tools/verif_csp.py --rust BIN --c BIN [--sans-navigateur] [--captures DOSSIER] [--figer DOSSIER]
    python3 -I tools/verif_csp.py --reference DOSSIER --c BIN [--sans-navigateur] [--captures DOSSIER]

Sortie du Rust, étape 4 : --figer écrit, après un passage vert, chaque réponse du hub Rust (code,
en-têtes comparés, taille et SHA-256 du corps) dans DOSSIER avec son LISEZ-MOI ; --reference relit
ce jeu (vérifié par ses sommes) à la place du hub Rust. Les contrôles qui ne décrivent que le hub
Rust dans le navigateur (F-09 non corrigée dans le Rust : injection libre, mise en cadre, onglet
« Disponible avec le hub C ») ne comparent rien au C : faits au gel, ils ne sont plus rejoués.

Lance, dans l'espace réseau privé du banc (tools/verif_cadre.py : boucle locale seulement, rien ne
sort de la machine), le hub Rust et deux hubs C sur des copies de la même base : l'un dans le mode
par défaut (« rapport seulement »), l'autre avec MH_CSP_MODE=bloquant. Puis :

 1. parité : chaque page et chaque fichier communs ont le même code, le même type et le même corps,
    octet pour octet, sur les trois hubs (la politique ne change rien à ce qui est servi) ;
 2. en-têtes : le hub Rust n'en pose aucun (il n'est pas modifié) ;
    le hub C pose X-Content-Type-Options, X-Frame-Options, Referrer-Policy et la politique, sous
    le nom du mode, sur TOUTE réponse (pages, fichiers, API, erreurs, erreurs de protocole) ;
 3. empreintes : celles de chaque politique sont recalculées ici, par un autre chemin que le C
    (expressions régulières et hashlib), et doivent être exactement celles que le hub annonce ;
 4. réglage : une valeur inconnue de MH_CSP_MODE empêche le démarrage ;
 5. navigateur (scripts/test-hub-csp.cjs, Chromium par Playwright) : chaque page chargée et
    parcourue sans aucune violation en mode bloquant, injections refusées, mise en cadre refusée.

Code de sortie : 0 si tout est vérifié ; 1 sinon (chaque échec est nommé).
Variables : VERIF_DIR (dossier du banc, effacé au début et à la fin), sinon BANC_DIR s'il est donné,
sinon /var/tmp/hubc-verif-csp (propre à cet essai) ; PG_BIN (comme banc.py) ; NODE (défaut : node).
"""
import argparse
import base64
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

ICI = Path(__file__).resolve().parent
RACINE = ICI.parents[2]
DOSSIER_DEFAUT = '/var/tmp/hubc-verif-csp'


def dossier_banc(env):
    """Dossier du banc de cet essai : VERIF_DIR, sinon BANC_DIR s'il est donné (celui de banc.py,
    réglé à la main), sinon un dossier propre à verif-csp (jamais celui que banc.py prend par
    défaut, /var/tmp/hubc-banc, qu'un autre banc peut employer au même moment). Valeur vide :
    comme absente."""
    return env.get('VERIF_DIR') or env.get('BANC_DIR') or DOSSIER_DEFAUT

# Pages (profil de politique propre) et fichiers communs aux deux hubs.
PAGES = ['/aide', '/help']
# Écarts voulus (déclarés comme au banc : banc/scenarios/aide.json et pages_statiques.json,
# « ecarts_voulus ») :
#  - le manuel français, /aide du Rust, est à /manuel sur le hub C (même page, octet pour octet) ;
#  - « / » : le hub Rust sert l'ancien back-office index.html ; le hub C mène à l'interface Vigie
#    (302 vers /vigie/accueil.html) : contrôlé à part (ACCUEIL_C) ;
#  - /help (manuel anglais) : son lien « Français » mène à /manuel?lang=fr sur le hub C, à /aide sur le Rust
#    (src/routes_help.c) : un seul lien ;
#  - /manuel et /help : le hub C remplace, dans la page rendue, l'ancien nom par celui du produit,
#    le retour « / » par l'accueil Vigie, et pose rel="noopener noreferrer" sur les liens extérieurs
#    (REMPLACEMENTS de src/routes_help.c, recopiés ici) : le corps du C est comparé, octet pour octet,
#    au corps du Rust auquel ces mêmes remplacements sont appliqués.
CHEMIN_C = {'/aide': '/manuel'}
LIENS_MANUEL = {'/help': (b'href="/manuel?lang=fr"', b'href="/aide"', 1)}
ACCUEIL_C = '/vigie/accueil.html'
REMPLACEMENTS_MANUEL = [
    (b'<header><b>Hub de RTK Community</b>', b'<header><b>RTKC Hub</b>'),
    (b'</a><a href="/">', b'</a><a href="/vigie/accueil.html">'),
    (b'<a href="https://', b'<a rel="noopener noreferrer" href="https://'),
    (b'<a href="http://', b'<a rel="noopener noreferrer" href="http://'),
    ('Hub de RTK Community'.encode(), b'RTKC Hub'), (b'Hub de RTK Community', b'RTKC Hub'),
    ('Station de RTK Community'.encode(), b'RTKC Station'), (b'Station de RTK Community', b'RTKC Station'),
    ('Rover de RTK Community'.encode(), b'RTKC Rover'), (b'Rover de RTK Community', b'RTKC Rover'),
]
# /rover, /aide et /vie-privee du hub C : pages publiques Vigie (éteintes par défaut, 404 « fonction
# éteinte »), qui divergent du hub Rust (ancienne application, manuel, ancienne page de vie privée) ;
# contrôlées à part, sans comparaison au Rust.
PAGES_C = ['/rover', '/aide', '/vie-privee']


def chemin_c(chemin):
    return CHEMIN_C.get(chemin, chemin)


def remplacer_manuel(corps):
    """Les remplacements du manuel, appliqués comme le hub C : un seul passage, à chaque position la
    première règle qui convient."""
    out, i = bytearray(), 0
    while i < len(corps):
        for de, vers in REMPLACEMENTS_MANUEL:
            if corps.startswith(de, i):
                out += vers
                i += len(de)
                break
        else:
            out.append(corps[i])
            i += 1
    return bytes(out)


def attendu_c(chemin, corps_rust, corps_c):
    """Corps que le hub C doit servir, tiré de celui du Rust par les écarts voulus déclarés, et nombre
    de liens du manuel menés à /manuel dans le corps du C (None : sans objet)."""
    if chemin not in ('/aide', '/help'):
        return corps_rust, None
    if chemin in LIENS_MANUEL:
        de, vers, _ = LIENS_MANUEL[chemin]
        corps_rust = corps_rust.replace(vers, de)
    return remplacer_manuel(corps_rust), (corps_c.count(LIENS_MANUEL[chemin][0]) if chemin in LIENS_MANUEL else None)
FICHIERS = ['/rover-app.js', '/rover-links.js', '/rover-sw.js', '/rover.webmanifest', '/rover-icon.svg',
            '/charte.css', '/i18n/en.json', '/vendor/leaflet/leaflet.js', '/vendor/leaflet/leaflet.css',
            '/vendor/leaflet/images/marker-icon.png', '/vendor/leaflet/LICENSE']
# Écart voulu : fichiers corrigés depuis le gel du Rust. Le hub C doit servir, octet pour octet, celui du
# dépôt ; et ce fichier doit bien différer du figé, sinon la déclaration est à retirer.
#  - /rover-app.js : une hauteur inconnue n'est plus prise pour zéro.
#  - /rover-links.js et /charte.css : commentaires seulement.
FICHIERS_CORRIGES = {'/rover-app.js': ICI.parent.parent.parent / 'crates/hub/static/rover-app.js',
                     '/rover-links.js': ICI.parent.parent.parent / 'crates/hub/static/rover-links.js',
                     '/charte.css': ICI.parent.parent.parent / 'crates/charte/charte.css'}
# Réponses qui ne sont pas des fichiers : seuls le code et les en-têtes sont comparés ici (leurs
# corps le sont par le banc d'équivalence, scénario par scénario).
AUTRES = [('GET', '/health'), ('GET', '/api/v1/bases'), ('GET', '/api/v1/inconnue'), ('GET', '/inconnu'),
          ('POST', '/aide'), ('HEAD', '/aide'), ('GET', '/api/v1/auth/forgot')]
# (POST et HEAD /aide : envoyés à /manuel sur le hub C, CHEMIN_C)

RAP = "; report-uri /api/v1/security/csp-reports"
FIN = "; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"
RIEN = "default-src 'none'" + FIN
FIXES = {'x-content-type-options': 'nosniff', 'x-frame-options': 'DENY', 'referrer-policy': 'no-referrer'}
BLOQUANT, RAPPORT = 'content-security-policy', 'content-security-policy-report-only'


def sha(texte):
    return "'sha256-" + base64.b64encode(hashlib.sha256(texte).digest()).decode() + "'"


def uniques(l):
    out = []
    for x in l:
        if x not in out:
            out.append(x)
    return out


def en_ligne(corps):
    """Ce qu'une page porte en ligne, relevé sans le code C : blocs <script> sans src, blocs
    <style>, attributs style du balisage (hors scripts et styles)."""
    scripts = [m.group(2) for m in re.finditer(rb'<script\b([^>]*)>(.*?)</script', corps, re.S | re.I)
               if not re.search(rb'\bsrc\s*=', m.group(1), re.I)]
    styles = [m.group(1) for m in re.finditer(rb'<style\b[^>]*>(.*?)</style', corps, re.S | re.I)]
    reste = re.sub(rb'<(script|style)\b.*?</\1\s*>', b'', corps, flags=re.S | re.I)
    reste = re.sub(rb'<!--.*?-->', b'', reste, flags=re.S)
    attrs = [m.group(1) for m in re.finditer(rb'<[a-zA-Z][^>]*?\sstyle="([^"]*)"', reste)]
    poignees = [m.group(1) for m in re.finditer(rb'<[a-zA-Z][^>]*?\son[a-z]+="([^"]*)"', reste)]
    return (uniques(map(sha, scripts)), uniques(map(sha, styles)), uniques(map(sha, attrs)),
            uniques(map(sha, poignees)))


def politique_attendue(chemin, corps):
    """Politique que le hub C doit annoncer pour une page, écrite ici une seconde fois d'après
    docs/securite/csp-hub-c.md (et non d'après le code C)."""
    scripts, styles, attrs, poignees = en_ligne(corps)
    sp = lambda l: ''.join(' ' + x for x in l)
    sa = "; script-src-attr" + ((" 'unsafe-hashes'" + sp(poignees)) if poignees else " 'none'")
    if chemin == '/':
        return ("default-src 'none'; script-src 'self'" + sp(scripts) + "; script-src-attr 'none'"
                + "; style-src 'self'" + sp(styles)
                + "; style-src-elem 'self'" + sp(styles) + "; style-src-attr 'unsafe-inline'"
                + "; img-src 'self' data: https://tile.openstreetmap.org; connect-src 'self'; font-src 'self'" + RAP + FIN)
    st = sp(styles) if styles else " 'none'"
    at = (" 'unsafe-hashes'" + sp(attrs)) if attrs else " 'none'"
    if chemin == '/rover':
        return ("default-src 'none'; script-src 'self'" + sp(scripts) + sa + "; style-src" + st + "; style-src-elem" + st
                + "; style-src-attr" + at
                + "; img-src 'self'; connect-src 'self'; manifest-src 'self'; worker-src 'self'" + RAP + FIN)
    if chemin in ('/aide', '/help'):
        return ("default-src 'none'; script-src 'self'" + sp(scripts) + sa + "; style-src" + st + "; style-src-elem" + st
                + "; style-src-attr" + at + "; img-src 'self'" + RAP + FIN)
    if chemin == '/rover-sw.js':
        return "default-src 'none'; connect-src 'self'" + RAP + FIN
    return RIEN


# En-têtes du hub Rust que les contrôles lisent : gardés au gel (noms en minuscules, comme le client).
ENTETES_RUST = ['content-type', 'cache-control'] + list(FIXES) + [BLOQUANT, RAPPORT]


def empreinte(octets):
    return hashlib.sha256(octets or b'').hexdigest()


# Réponses du Rust dont le corps entier est figé (pas seulement taille et empreinte) : le manuel, que le
# hub C sert avec ses écarts voulus (REMPLACEMENTS_MANUEL, LIENS_MANUEL), en est tiré au rejeu.
CORPS_FIGES = ('GET /aide', 'GET /help')


class ReponseFigee:
    """Réponse du hub Rust relue d'une référence figée : code, en-têtes lus, taille et empreinte du corps."""

    def __init__(self, d):
        self.statut, self.entetes = d['statut'], d['entetes']
        self.sha256, self.taille = d['sha256'], d['taille']
        # Corps gardé pour les seules pages que le hub C sert avec des écarts voulus (CORPS_FIGES) : le
        # corps attendu du C en est tiré ; vérifié contre la taille et l'empreinte figées.
        self.corps = base64.b64decode(d['corps_b64']) if 'corps_b64' in d else None
        # Copie publiée seulement (tools/export-public/exporter.py) : la marque et l'anonymisation ont
        # changé le texte du manuel, que le Rust avait rendu sous l'ancien nom ; le corps figé est retiré
        # et cette clé dit pourquoi. Jamais présente dans le dépôt de travail, où le corps est comparé.
        self.corps_copie = d.get('corps_copie')
        if self.corps_copie is not None and (self.corps is not None or not str(self.corps_copie).strip()):
            sys.exit('référence verif-csp abîmée : corps_copie avec un corps figé, ou sans raison')
        if self.corps is not None and (len(self.corps) != self.taille or empreinte(self.corps) != self.sha256):
            sys.exit('référence verif-csp abîmée : corps figé différent de sa taille ou de son empreinte')

    def h(self, nom):
        return self.entetes.get(nom)


class HubRust:
    """Le hub Rust, vivant (et noté pour le gel) ou relu d'une référence figée."""

    def __init__(self, er, hr, fige=None):
        self.er, self.hr, self.fige, self.vus = er, hr, fige, {}

    def http(self, methode, chemin, **kw):
        cle = f'{methode} {chemin}'
        if self.fige is not None:
            return ReponseFigee(self.fige.get(cle) or {'statut': -1, 'entetes': {}, 'sha256': '', 'taille': -1})
        r = self.er.http(self.hr, methode, chemin, relever=False, **kw)
        r.sha256, r.taille = empreinte(r.corps), len(r.corps or b'')
        self.vus[cle] = {'statut': r.statut, 'entetes': {k: r.h(k) for k in ENTETES_RUST if r.h(k) is not None},
                         'sha256': r.sha256, 'taille': r.taille}
        if cle in CORPS_FIGES:
            self.vus[cle]['corps_b64'] = base64.b64encode(r.corps or b'').decode()
        return r


class Bilan:
    def __init__(self):
        self.n, self.echecs, self.non_compares = 0, [], []

    def v(self, ok, quoi, detail=''):
        self.n += 1
        if not ok:
            self.echecs.append(f'{quoi} — {str(detail)[:500]}')
            print(f'  ÉCHEC {quoi} — {str(detail)[:500]}', flush=True)
        return bool(ok)


def controler_entetes(b, nom, r, mode, attendue):
    """Les quatre protections d'une réponse du hub C dans le mode donné."""
    for k, val in FIXES.items():
        b.v(r.hs(k) == [val], f'{nom} : {k} = {val}, une fois', r.hs(k))
    oui, non = (BLOQUANT, RAPPORT) if mode == 'bloquant' else (RAPPORT, BLOQUANT)
    b.v(r.hs(non) == [], f'{nom} : pas de {non} en mode {mode}', r.hs(non))
    b.v(r.hs(oui) == [attendue], f'{nom} : {oui} est la politique attendue', (r.hs(oui), attendue))


def protocole(cadre, port):
    """Réponse à une requête illisible (erreur de protocole, écrite par le fil réseau)."""
    return cadre.requete(port, b'GET / HTTP/9.9\r\n\r\n', delai=10)


RAPPORT_NAVIGATEUR = {'csp-report': {
    'document-uri': 'https://hub-prive.exemple.invalid/rover?jeton=FACTICE-123', 'referrer': 'https://webmail.invalid/boite/jean',
    'violated-directive': 'script-src-elem', 'effective-directive': 'script-src-elem',
    'original-policy': "default-src 'none'", 'disposition': 'report',
    'blocked-uri': 'https://pirate.invalid/vol.js?u=jean', 'script-sample': 'motdepasse=FACTICE',
    'source-file': 'https://hub-prive.exemple.invalid/rover', 'line-number': 3, 'status-code': 200}}
PRIVE = 'FACTICE|invalid|jean|pirate|webmail|127\\.0\\.0\\.1'


def reglage(b, rust, ec, h):
    """Routes /api/v1/security/csp et /api/v1/security/csp-reports sur le hub C `h` (démarré en mode
    rapport, sans réglage en base) ; le hub Rust ne les connaît pas."""
    import datetime
    adm, ope, pro = ec.jeton_admin(), ec.jeton_admin(role='operator'), ec.jeton_admin(role='owner')
    api = '/api/v1/security/csp'
    envoi = {'Content-Type': 'application/csp-report'}

    def rapport(corps):
        return ec.http(h, 'POST', api + '-reports', corps=corps, entetes=envoi, relever=False)

    def lire():
        r = ec.http(h, 'GET', api, jeton=adm, relever=False)
        return r.j if r.statut == 200 and isinstance(r.j, dict) else {}

    def mode_servi():
        r = ec.http(h, 'GET', '/manuel', relever=False)
        return 'bloquant' if r.h(BLOQUANT) is not None and r.h(RAPPORT) is None else \
            'rapport' if r.h(RAPPORT) is not None and r.h(BLOQUANT) is None else '?'

    # Hub Rust : routes inconnues (la page y affiche « Disponible avec le hub C »).
    for methode, chemin in (('GET', api), ('PUT', api), ('POST', api + '-reports')):
        rr = rust.http(methode, chemin, jeton=ec.jeton_admin(), json={'mode': 'bloquant'} if methode != 'GET' else None)
        b.v(rr.statut in (404, 405), f'hub Rust {methode} {chemin} : route inconnue', rr.statut)

    # Droits : sans compte 401 ; propriétaire de base 403 ; personnel : lecture seule.
    b.v(ec.http(h, 'GET', api, relever=False).statut == 401, 'réglage : lecture sans compte refusée (401)')
    b.v(ec.http(h, 'PUT', api, json={'mode': 'bloquant'}, relever=False).statut == 401, 'réglage : écriture sans compte refusée (401)')
    b.v(ec.http(h, 'GET', api, jeton=pro, relever=False).statut == 403, 'réglage : lecture refusée à un propriétaire de base (403)')
    b.v(ec.http(h, 'GET', api, jeton=ope, relever=False).statut == 200, 'réglage : lecture permise au personnel')
    r = ec.http(h, 'PUT', api, jeton=ope, json={'mode': 'bloquant'}, relever=False)
    b.v(r.statut == 403, 'réglage : écriture refusée à qui n\'est pas administrateur (403)', r.statut)
    b.v(mode_servi() == 'rapport', 'réglage : un refus ne change pas le mode servi')

    d = lire()
    b.v(d.get('mode') == 'rapport' and d.get('origin') == 'demarrage' and d.get('startup_mode') == 'rapport',
        'réglage : sans choix enregistré, mode du démarrage (rapport)', d)
    b.v(d.get('default_mode') == 'rapport' and d.get('recommended_mode') == 'rapport',
        'réglage : « rapport seulement » est le défaut et le choix recommandé', d)
    b.v(d.get('retention_days') == 182 and d.get('reports') == [] and d.get('reports_total') == 0,
        'réglage : relevé vide, conservation 182 jours', d)

    for mauvais in ({'mode': 'oui'}, {'mode': 'Bloquant'}, {'mode': 1}, {}, {'mode': None}):
        r = ec.http(h, 'PUT', api, jeton=adm, json=mauvais, relever=False)
        b.v(r.statut in (400, 422), f'réglage : {mauvais} refusé', r.statut)
    b.v(mode_servi() == 'rapport' and lire().get('origin') == 'demarrage', 'réglage : un mode inconnu ne change rien')

    # Passage en mode bloquant, à chaud ; puis retour.
    r = ec.http(h, 'PUT', api, jeton=adm, json={'mode': 'bloquant'}, relever=False)
    b.v(r.statut == 200 and r.j and r.j.get('mode') == 'bloquant' and r.j.get('origin') == 'reglage',
        'réglage : mode bloquant enregistré', (r.statut, r.corps[:200]))
    b.v(mode_servi() == 'bloquant', 'réglage : mode bloquant servi tout de suite, sans redémarrage')
    rc = ec.http(h, 'GET', '/api/v1/health', relever=False)
    controler_entetes(b, 'réglage bloquant, GET /api/v1/health', rc, 'bloquant', RIEN)
    b.v(ec.sql(h, "SELECT value::text FROM settings WHERE key = 'securite:csp'") == '{"mode": "bloquant"}',
        'réglage : gardé en base (settings, securite:csp), sans nom de compte')
    r = ec.http(h, 'PUT', api, jeton=adm, json={'mode': 'rapport'}, relever=False)
    b.v(r.statut == 200 and r.j and r.j.get('mode') == 'rapport' and r.j.get('origin') == 'reglage'
        and mode_servi() == 'rapport', 'réglage : retour au mode rapport seulement, à chaud', r.statut)

    # Rapports de violation : sans compte, toujours 204 ; seul un compte par jour est gardé.
    aujourdhui = datetime.datetime.now(datetime.timezone.utc).date()
    for _ in range(3):
        r = rapport(json.dumps(RAPPORT_NAVIGATEUR))
        b.v(r.statut == 204 and not r.corps, 'rapport de violation : 204 sans corps', (r.statut, r.corps[:80]))
    controler_entetes(b, 'rapport de violation', r, 'rapport', RIEN)
    d = lire()
    ligne = {'day': str(aujourdhui), 'page': 'rover', 'directive': 'script-src-elem', 'source': 'externe',
             'mode': 'rapport', 'count': 3}
    b.v(d.get('reports') == [ligne] and d.get('reports_total') == 3 and d.get('ignored_since_start') == 0,
        'relevé : trois rapports identiques, une ligne comptée 3', d)
    ignores = 0
    for nom, corps in (('illisible', 'pas du JSON'), ('vide', ''), ('autre forme', '[{"type":"csp-violation"}]'),
                       ('trop long', json.dumps({'csp-report': dict(RAPPORT_NAVIGATEUR['csp-report'], x='a' * 17000)}))):
        r = rapport(corps)
        ignores += 1
        b.v(r.statut == 204, f'rapport {nom} : 204 aussi (rien à apprendre)', r.statut)
    d = lire()
    b.v(d.get('reports') == [ligne] and d.get('ignored_since_start') == ignores,
        'relevé : les rapports illisibles ou trop longs sont ignorés et comptés comme tels', d)
    # Rien du rapport (adresses, référent, extrait, site refusé) ni du visiteur n'est en base ni au journal.
    n = ec.scalaire(h, f"SELECT count(*) FROM settings WHERE starts_with(key, 'securite:csp') AND (key || value::text) ~ '{PRIVE}'")
    b.v(n == 0, 'relevé : aucune adresse, aucun extrait, aucune adresse IP en base', n)
    journal = h.texte_journal()
    b.v(not re.search('FACTICE|pirate|webmail|hub-prive', journal), 'journal du hub : rien du contenu des rapports')
    b.v(not re.search(r'csp-reports', journal), 'journal du hub : aucune ligne par rapport reçu')

    # Débit : 120 rapports comptés par minute au plus (250 envoyés : au pire à cheval sur deux minutes).
    autre = json.dumps({'csp-report': {'document-uri': 'http://h/', 'effective-directive': 'img-src',
                                       'blocked-uri': 'data', 'disposition': 'enforce'}})
    for _ in range(250):
        rapport(autre)
    d = lire()
    comptes = sum(x['count'] for x in d.get('reports', []) if x['directive'] == 'img-src')
    # Six rapports de la même minute ont déjà pris une place (trois comptés, trois illisibles).
    b.v(114 <= comptes <= 240 and d.get('ignored_since_start') == ignores + 250 - comptes,
        'relevé : débit borné à 120 rapports par minute, le reste ignoré et compté', (comptes, d.get('ignored_since_start')))

    # Conservation : 182 jours (jamais 183), borne stricte. Un jour plus ancien est supprimé et jamais rendu ;
    # une ligne qui n'a pas la forme écrite par le hub n'est jamais rendue.
    limite, ancien = aujourdhui - datetime.timedelta(days=182), aujourdhui - datetime.timedelta(days=183)
    ec.sql(h, "INSERT INTO settings (key, value) VALUES "
              f"('securite:csp:releve:{ancien}', '{{\"backoffice|img-src|data|rapport\": 7}}'), "
              f"('securite:csp:releve:{limite}', '{{\"backoffice|img-src|data|rapport\": 4, \"x|y|z|w\": 9, "
              "\"jean@exemple.invalid\": 1, \"aide|img-src|hub|bloquant\": \"beaucoup\"}'), "
              "('securite:csp:releve:2020-01-01', '[1]')")
    d = lire()
    jours = sorted({x['day'] for x in d.get('reports', [])})
    b.v(jours == [str(limite), str(aujourdhui)], 'conservation : le jour limite est gardé, le jour d\'avant ne l\'est pas', jours)
    b.v(d.get('oldest_day') == str(limite), 'conservation : premier jour gardé = aujourd\'hui − 182 jours', d.get('oldest_day'))
    b.v([x for x in d.get('reports', []) if x['day'] == str(limite)]
        == [{'day': str(limite), 'page': 'backoffice', 'directive': 'img-src', 'source': 'data', 'mode': 'rapport', 'count': 4}],
        'relevé : seules les lignes de la forme écrite par le hub sont rendues', d.get('reports'))
    n = ec.scalaire(h, f"SELECT count(*) FROM settings WHERE starts_with(key, 'securite:csp:releve:') AND key < 'securite:csp:releve:{limite}'")
    b.v(n == 0, 'purge : les jours plus anciens que la borne sont supprimés de la base', n)
    b.v(ec.scalaire(h, "SELECT count(*) FROM settings WHERE key = 'securite:csp'") == 1, 'purge : le réglage du mode n\'est pas touché')

    # Au démarrage : un réglage enregistré l'emporte sur MH_CSP_MODE, dans les deux sens.
    pose = "INSERT INTO settings (key, value) VALUES ('securite:csp', '{\"mode\": \"%s\"}')"
    for demarrage, enregistre in (('rapport', 'bloquant'), ('bloquant', 'rapport')):
        hy = ec.hub(f'reglage-{enregistre}', env={'MH_CSP_MODE': demarrage}, sql=(pose % enregistre,))
        r = ec.http(hy, 'GET', '/', relever=False)
        b.v((r.h(BLOQUANT) is not None) == (enregistre == 'bloquant') and (r.h(RAPPORT) is not None) == (enregistre == 'rapport'),
            f'démarrage : réglage « {enregistre} » enregistré, MH_CSP_MODE={demarrage} : le réglage l\'emporte')
        r = ec.http(hy, 'GET', api, jeton=adm, relever=False)
        b.v(r.j and r.j.get('mode') == enregistre and r.j.get('origin') == 'reglage' and r.j.get('startup_mode') == demarrage,
            f'démarrage : le réglage « {enregistre} » est annoncé comme réglé dans le back-office', r.corps[:200])
    # Réglage illisible en base : mode du démarrage.
    hy = ec.hub('reglage-illisible', env={'MH_CSP_MODE': 'rapport'}, sql=(pose % 'tout-ouvert',))
    b.v(ec.http(hy, 'GET', '/', relever=False).h(RAPPORT) is not None, 'démarrage : réglage inconnu en base, mode du démarrage gardé')


POLICE = '/polices/BricolageGrotesque-variable.ttf'
POLICE_FICHIER = RACINE / 'crates' / 'charte' / 'polices' / 'BricolageGrotesque-variable.ttf'


def police(b, rust, ec, hubs_c, corps_pages):
    """Police des titres (charte commune) : font-src 'self' sur le back-office seulement, rien d'autre ;
    une seule police servie, par le hub C lui-même ; la charte n'en cite pas d'autre."""
    for mode, hc in hubs_c.items():
        for chemin in PAGES:
            p = ec.http(hc, 'GET', chemin_c(chemin), relever=False).h(BLOQUANT if mode == 'bloquant' else RAPPORT) or ''
            sources = re.findall(r"(?:^|; )font-src([^;]*)", p)
            b.v(sources == ([" 'self'"] if chemin == '/' else []),
                f"hub C ({mode}) {chemin} : font-src 'self' sur le back-office seulement, sans autre source", sources)
        r = ec.http(hc, 'GET', POLICE, relever=False)
        b.v(r.statut == 200 and r.h('content-type') == 'font/ttf' and r.corps == POLICE_FICHIER.read_bytes(),
            f'hub C ({mode}) GET {POLICE} : la police de crates/charte/polices, octet pour octet',
            (r.statut, r.h('content-type'), len(r.corps)))
        b.v(r.h('cache-control') == 'public, max-age=31536000', f'hub C ({mode}) {POLICE} : gardée un an',
            r.h('cache-control'))
        controler_entetes(b, f'hub C ({mode}) GET {POLICE}', r, mode, RIEN)
        r = ec.http(hc, 'GET', '/polices/OFL-BricolageGrotesque.txt', relever=False)
        b.v(r.statut == 200 and b'SIL OPEN FONT LICENSE' in r.corps, f'hub C ({mode}) : licence de la police servie',
            r.statut)
        # Aucune autre police, même présente dans le dépôt (maquettes) ; ni détour, ni autre dossier.
        for autre in ('/polices/IBMPlexSans-variable.ttf', '/polices/BricolageGrotesque-variable.woff2',
                      '/polices/..%2Fcharte.css', '/polices/../charte.css', '/polices/', '/polices',
                      '/polices/BricolageGrotesque-variable.ttf/x', '/polices/bricolagegrotesque-variable.ttf'):
            r = ec.http(hc, 'GET', autre, relever=False)
            b.v(r.statut == 404 or (autre == '/polices/../charte.css' and r.corps == corps_pages.get('/charte.css')),
                f'hub C ({mode}) GET {autre} : aucune autre police (404)', r.statut)
    r = rust.http('GET', POLICE)
    b.v(r.statut == 404, f'hub Rust GET {POLICE} : 404 (route propre au hub C ; la page garde la police du système)',
        r.statut)
    # La charte (fichier servi et bloc recopié dans la page) ne déclare que cette police, à cette adresse.
    for nom, texte in (('/charte.css', corps_pages['/charte.css']),):
        t = texte.decode('utf-8', 'replace')
        faces = re.findall(r'@font-face\s*\{([^}]*)\}', t)
        urls = re.findall(r'url\(\s*["\']?([^"\')]+)', ''.join(faces))
        b.v(len(faces) == 1 and urls == [POLICE], f'{nom} : une seule police déclarée, servie par le hub', urls)
        b.v('@import' not in t and 'fonts.googleapis' not in t and 'fonts.gstatic' not in t,
            f'{nom} : aucune police ni feuille extérieure', nom)


def verifier(args):
    # banc.py lit BANC_DIR à son import (par verif_cadre) : à régler avant.
    os.environ['BANC_DIR'] = dossier_banc(os.environ)
    sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]
    import verif_cadre as cadre
    import verif_essais as essais
    cadre.entrer_espace(__file__)
    fige = None
    if args.reference:
        if args.figer:
            sys.exit('--figer demande le hub Rust (--rust), pas une référence')
        ref = cadre.charger_reference(Path(args.reference).resolve())
        fige = json.loads((ref / 'reponses.json').read_text(encoding='utf-8'))
        args.rust = None
    else:
        args.rust = str(Path(args.rust).resolve())
    if args.figer:
        args.figer = str(Path(args.figer).resolve())
    args.c = str(Path(args.c).resolve())
    for x in (args.rust, args.c):
        if x and not Path(x).exists():
            sys.exit(f'{x} absent')
    pil = cadre.ouvrir(args, essais.REGLES_BASES, conteneur=False)
    b = Bilan()
    code_nav = None
    er = ec = None
    try:
        pil.n_essai += 1
        hr = None
        if fige is None:
            er = cadre.Essai(pil, 'rust', 'csp', 'pages')
            hr = er.hub('rust', sql=(essais.BASE_PPK,))
        rust = HubRust(er, hr, fige)
        pil.n_essai += 1
        ec = cadre.Essai(pil, 'c', 'csp', 'pages')
        hubs_c = {'rapport': ec.hub('rapport', sql=(essais.BASE_PPK,)),
                  'bloquant': ec.hub('bloquant', env={'MH_CSP_MODE': 'bloquant'}, sql=(essais.BASE_PPK,))}

        print('== parité des pages et des fichiers communs (Rust, C rapport, C bloquant)', flush=True)
        corps_pages = {}
        servis_c = {}  # corps servis par le hub C (index.html : liens du manuel à /manuel, empreintes en suivent)
        for chemin in PAGES + FICHIERS:
            rr = rust.http('GET', chemin)
            b.v(rr.statut == 200, f'hub Rust GET {chemin} : 200', rr.statut)
            for k in list(FIXES) + [BLOQUANT, RAPPORT]:
                b.v(rr.h(k) is None, f'hub Rust GET {chemin} : pas de {k} (le Rust n\'est pas modifié)', rr.h(k))
            for mode, hc in hubs_c.items():
                rc = ec.http(hc, 'GET', chemin_c(chemin), relever=False)
                nom = f'hub C ({mode}) GET {chemin_c(chemin)}'
                copie = getattr(rr, 'corps_copie', None) if rr.corps is None else None
                if copie is not None:
                    attendu = None
                    n_liens = rc.corps.count(LIENS_MANUEL[chemin][0]) if chemin in LIENS_MANUEL else None
                else:
                    attendu, n_liens = attendu_c(chemin, rr.corps, rc.corps)
                if n_liens is not None:
                    b.v(n_liens == LIENS_MANUEL[chemin][2],
                        f'{nom} : {LIENS_MANUEL[chemin][2]} lien(s) mené(s) au manuel (/manuel, écart voulu)', n_liens)
                b.v(rc.statut == rr.statut, f'{nom} : même code que le Rust', (rr.statut, rc.statut))
                b.v(rc.h('content-type') == rr.h('content-type'), f'{nom} : même type que le Rust',
                    (rr.h('content-type'), rc.h('content-type')))
                b.v(rc.h('cache-control') == rr.h('cache-control'), f'{nom} : même cache-control que le Rust',
                    (rr.h('cache-control'), rc.h('cache-control')))
                if copie is not None:
                    b.non_compares.append(f'{nom} : corps non comparé au Rust ({copie})')
                    print(f'  NON COMPARÉ {b.non_compares[-1]}', flush=True)
                elif chemin in FICHIERS_CORRIGES:
                    source = FICHIERS_CORRIGES[chemin].read_bytes()
                    fige = rr.sha256 if attendu is None else empreinte(attendu)
                    b.v(rc.corps == source and empreinte(source) != fige,
                        f'{nom} : même corps que le fichier du dépôt, octet pour octet (corrigé depuis le gel, écart voulu)',
                        f'{len(source)} octets au dépôt, {len(rc.corps)} en C')
                elif attendu is None:
                    # Fichier commun (référence figée : taille et SHA-256 seulement).
                    b.v(len(rc.corps) == rr.taille and empreinte(rc.corps) == rr.sha256,
                        f'{nom} : même corps que le Rust, octet pour octet (taille et SHA-256)',
                        f'{rr.taille} octets en Rust, {len(rc.corps)} en C')
                else:
                    b.v(rc.corps == attendu, f'{nom} : même corps que le Rust, octet pour octet'
                        + (' (écarts voulus du manuel appliqués au corps du Rust)' if chemin in ('/aide', '/help') else ''),
                        f'{len(attendu)} octets attendus, {len(rc.corps)} en C')
                controler_entetes(b, nom, rc, mode, politique_attendue(chemin, rc.corps))
                if mode == 'rapport':
                    corps_rapport = rc.corps
                    servis_c[chemin] = rc.corps
            # Corps lu pour les contrôles suivants : celui du Rust, ou (référence figée sans corps : fichiers
            # communs) celui du hub C, dont la taille et l'empreinte viennent d'être trouvées égales à celles du Rust.
            corps_pages[chemin] = rr.corps if rr.corps is not None else corps_rapport

        print('== « / » : ancien back-office sur le Rust, interface Vigie sur le hub C (écart voulu)', flush=True)
        for methode in ('GET', 'HEAD'):
            rr = rust.http(methode, '/')
            b.v(rr.statut == 200, f'hub Rust {methode} / : 200 (ancien back-office)', rr.statut)
            for mode, hc in hubs_c.items():
                rc = ec.http(hc, methode, '/', relever=False)
                nom = f'hub C ({mode}) {methode} /'
                b.v(rc.statut == 302 and rc.h('location') == ACCUEIL_C, f'{nom} : 302 vers {ACCUEIL_C}', (rc.statut, rc.h('location')))
                b.v(rc.h('cache-control') == 'no-store', f'{nom} : jamais gardé en cache', rc.h('cache-control'))
                b.v(rc.corps == b'', f'{nom} : aucun corps (rien de l\'ancien back-office)', len(rc.corps))
                controler_entetes(b, nom, rc, mode, RIEN)

        print('== pages propres au hub C (sans équivalent Rust)', flush=True)
        for chemin in PAGES_C:
            for mode, hc in hubs_c.items():
                rc = ec.http(hc, 'GET', chemin, relever=False)
                nom = f'hub C ({mode}) GET {chemin}'
                b.v(rc.statut == 404 and b'/vigie/publiques.css' in rc.corps and b'<script' not in rc.corps
                    and b' est \xc3\xa9teinte sur ce hub.' in rc.corps,
                    f'{nom} : éteinte par défaut, page Vigie « fonction éteinte » sans script', (rc.statut, rc.corps[:120]))
                # Pages publiques Vigie : politique toujours bloquante, quel que soit le mode réglé
                # (comme /points-de-montage, docs/securite/csp-hub-c.md) ; jamais « rapport seulement ».
                p = rc.h(BLOQUANT) or ''
                b.v(rc.h(RAPPORT) is None, f'{nom} : politique bloquante dans les deux modes (aucun en-tête '
                    '« report-only »)', rc.h(RAPPORT))
                b.v(p.startswith("default-src 'none'; script-src 'self';") and "'unsafe-eval'" not in p
                    and "'unsafe-inline'" not in re.sub(r"; style-src-attr [^;]*", '', p) and 'http' not in p,
                    f'{nom} : politique des pages Vigie (scripts du hub seulement, aucune origine extérieure)', p)

        print('== ce que les pages portent en ligne (relevé indépendant du C)', flush=True)
        for chemin in PAGES:
            scripts, styles, attrs, poignees = en_ligne(corps_pages[chemin])
            print(f'  {chemin} : {len(scripts)} script(s), {len(styles)} bloc(s) de style, {len(attrs)} valeur(s) '
                  f'd\'attribut style, {len(poignees)} gestionnaire(s) en ligne', flush=True)
            # Un seul gestionnaire en ligne dans tout le hub : le filtre du sommaire de l'aide (gabarit du
            # hub Rust), permis par son empreinte. Tout autre gestionnaire ferait échouer cet essai.
            b.v(len(poignees) == (1 if chemin in ('/aide', '/help') else 0),
                f'{chemin} : aucun gestionnaire en ligne (onclick…), sauf le filtre du sommaire de l\'aide', len(poignees))
            b.v(len(scripts) <= 16 and len(styles) <= 16 and len(attrs) <= 64,
                f'{chemin} : ce que la page porte en ligne tient dans les bornes de la politique',
                (len(scripts), len(styles), len(attrs)))
        for mode, hc in hubs_c.items():
            for chemin in PAGES:
                p = (ec.http(hc, 'GET', chemin_c(chemin), relever=False).h(BLOQUANT if mode == 'bloquant' else RAPPORT) or '')
                # 'unsafe-inline' : seulement pour les attributs style du back-office ; jamais pour un script.
                sans_attr = re.sub(r"; style-src-attr [^;]*", '', p)
                b.v(("'unsafe-hashes'" in re.sub(r"; style-src-attr [^;]*", '', p)) == (chemin in ('/aide', '/help')),
                    f'hub C ({mode}) {chemin} : empreinte de gestionnaire seulement sur les pages d\'aide', p)
                b.v("'unsafe-inline'" not in sans_attr and "'unsafe-eval'" not in p and 'wasm' not in p
                    and '*' not in p and 'blob:' not in p and 'http:' not in p,
                    f'hub C ({mode}) {chemin} : ni unsafe-inline (hors attributs style), ni unsafe-eval, ni wasm, '
                    'ni joker, ni blob:', p)
                # « data: » : seulement pour les images du back-office (Leaflet, ECharts).
                b.v(p.count('data:') == (1 if chemin == '/' else 0) and ('data:' not in re.sub(r"; img-src [^;]*", '', p)),
                    f'hub C ({mode}) {chemin} : data: seulement pour les images du back-office', p)
                b.v(("'unsafe-inline'" in p) == (chemin == '/'),
                    f'hub C ({mode}) {chemin} : unsafe-inline seulement pour les attributs style du back-office', p)
                externes = re.findall(r'https://[^ ;]+', p)
                b.v(externes == (['https://tile.openstreetmap.org'] if chemin == '/' else []),
                    f'hub C ({mode}) {chemin} : aucune origine extérieure, sauf les tuiles de la carte du '
                    'back-office', externes)

        print('== police des titres : la seule permise, servie par le hub C lui-même', flush=True)
        police(b, rust, ec, hubs_c, corps_pages)

        print('== autres réponses : API, erreurs, HEAD, erreur de protocole', flush=True)
        for methode, chemin in AUTRES:
            rr = rust.http(methode, chemin)
            for k in list(FIXES) + [BLOQUANT, RAPPORT]:
                b.v(rr.h(k) is None, f'hub Rust {methode} {chemin} : pas de {k}', rr.h(k))
            for mode, hc in hubs_c.items():
                rc = ec.http(hc, methode, chemin_c(chemin), relever=False)
                nom = f'hub C ({mode}) {methode} {chemin_c(chemin)}'
                b.v(rc.statut == rr.statut, f'{nom} : même code que le Rust', (rr.statut, rc.statut))
                attendue = politique_attendue(chemin, servis_c[chemin]) if methode == 'HEAD' else RIEN
                controler_entetes(b, nom, rc, mode, attendue)
        for mode, hc in hubs_c.items():
            rc = protocole(cadre, hc.port)
            b.v(rc.statut == 400, f'hub C ({mode}) requête illisible : 400', rc.statut)
            controler_entetes(b, f'hub C ({mode}) requête illisible', rc, mode, RIEN)
            # Passage en WebSocket refusé sans jeton : la réponse d'erreur porte les en-têtes.
            rc = ec.http(hc, 'GET', '/api/v1/ws', relever=False,
                         entetes={'Connection': 'Upgrade', 'Upgrade': 'websocket', 'Sec-WebSocket-Version': '13',
                                  'Sec-WebSocket-Key': 'dGhlIHNhbXBsZSBub25jZQ=='})
            b.v(rc.statut != 101, f'hub C ({mode}) WebSocket sans jeton : refusé', rc.statut)
            controler_entetes(b, f'hub C ({mode}) WebSocket refusé', rc, mode, RIEN)
            # Passage accepté (101) : aucun en-tête de plus sur la poignée de main.
            rc = ec.http(hc, 'GET', '/api/v1/ws?token=' + ec.jeton_admin(), relever=False,
                         entetes={'Connection': 'Upgrade', 'Upgrade': 'websocket', 'Sec-WebSocket-Version': '13',
                                  'Sec-WebSocket-Key': 'dGhlIHNhbXBsZSBub25jZQ=='})
            b.v(rc.statut == 101, f'hub C ({mode}) WebSocket avec jeton : 101', rc.statut)
            for k in list(FIXES) + [BLOQUANT, RAPPORT]:
                b.v(rc.h(k) is None, f'hub C ({mode}) poignée de main WebSocket (101) : pas de {k}', rc.h(k))

        print('== réglage MH_CSP_MODE inconnu : le hub C refuse de démarrer', flush=True)
        for valeur in ('oui', 'Bloquant', 'report'):
            try:
                hx = ec.hub(f'mode-{valeur}', env={'MH_CSP_MODE': valeur}, doit_demarrer=False)
            except RuntimeError:
                hx = ec.hubs[-1]   # un hub qui démarre quand même : le cadre attend ses tâches de fond
            try:
                code = hx.p.wait(timeout=10)
            except subprocess.TimeoutExpired:
                code = None
            b.v(code not in (None, 0), f'MH_CSP_MODE={valeur} : démarrage refusé', code)
            b.v('MH_CSP_MODE' in hx.texte_journal(), f'MH_CSP_MODE={valeur} : le journal nomme le réglage',
                hx.texte_journal()[-300:])
        hx = ec.hub('mode-rapport', env={'MH_CSP_MODE': 'rapport'})
        b.v(ec.http(hx, 'GET', '/manuel', relever=False).h(RAPPORT) is not None, 'MH_CSP_MODE=rapport : mode rapport seulement')

        print('== réglage du back-office (propre au hub C) : mode, relevé des violations, purge', flush=True)
        reglage(b, rust, ec, hx)

        if not args.sans_navigateur:
            print('== navigateur (Chromium, Playwright)', flush=True)
            if hr is None:
                print('  hub Rust absent (référence figée) : ses contrôles dans le navigateur, qui ne décrivent '
                      'que lui (F-09 non corrigée dans le Rust), ne sont pas rejoués', flush=True)
            env = dict(os.environ, CSP_HUB_RUST=f'http://127.0.0.1:{hr.port}' if hr else '',
                       CSP_HUB_RAPPORT=f'http://127.0.0.1:{hubs_c["rapport"].port}',
                       CSP_HUB_BLOQUANT=f'http://127.0.0.1:{hubs_c["bloquant"].port}',
                       CSP_ADMIN_PASSWORD=pil.st['admin_password'], CSP_BASE='CT01',
                       CSP_CAPTURES=str(Path(args.captures).resolve()) if args.captures else '')
            p = subprocess.run([os.environ.get('NODE', 'node'), str(RACINE / 'scripts' / 'test-hub-csp.cjs')],
                               env=env, timeout=1500)
            code_nav = p.returncode
            b.v(code_nav == 0, 'essai dans le navigateur (scripts/test-hub-csp.cjs)', f'code {code_nav}')
    finally:
        for e in (er, ec):
            if e is not None:
                e.terminer()
                for d in e.defauts:
                    # Les hubs lancés avec un réglage refusé s'arrêtent avec un code non nul : voulu.
                    if 'mode-' in d and 'arrêt avec le code' in d:
                        continue
                    b.v(False, f'défaut ({e.cote})', d)
        cadre.fermer(pil)
    if b.non_compares:
        print(f'corps de page non comparés au Rust (copie publiée, raison sur chaque ligne NON COMPARÉ) : '
              f'{len(b.non_compares)}', flush=True)
    print(f'TOTAL : {b.n} vérifications, {len(b.echecs)} échec(s)'
          + ('' if code_nav is not None else ' ; navigateur NON lancé (--sans-navigateur)')
          + (f' ; hub Rust : référence figée {args.reference}' if fige is not None else ''), flush=True)
    if args.figer:
        if b.echecs or code_nav is None:
            print(f'GEL REFUSÉ : passage pas vert ou navigateur non lancé, rien n\'est écrit dans {args.figer}')
            sys.exit(1)
        import shutil
        d = Path(args.figer)
        if d.exists():
            shutil.rmtree(d)
        d.mkdir(parents=True)
        (d / 'reponses.json').write_text(json.dumps(rust.vus, ensure_ascii=False, indent=1, sort_keys=True) + '\n',
                                         encoding='utf-8')
        cadre.signer_fige(d, 'make verif-csp-figer RUST=…/target/debug/backoffice',
                          note=f'{len(rust.vus)} réponses du hub Rust (code, en-têtes lus par les contrôles, taille et '
                               'SHA-256 du corps) : pages, fichiers communs, police, autres réponses, routes du '
                               'réglage. Au gel, le navigateur a aussi vérifié ce qui ne décrit que le Rust (F-09 non '
                               'corrigée : injection libre, mise en cadre, onglet « Disponible avec le hub C »). Relu '
                               'par make verif-csp (--reference).')
        print(f'GEL : {len(rust.vus)} réponses du hub Rust figées dans {d}')
    sys.exit(1 if b.echecs else 0)


def main():
    ap = argparse.ArgumentParser()
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument('--rust')
    g.add_argument('--reference', help='réponses figées du hub Rust (tests/reference-rust/verif-csp)')
    ap.add_argument('--figer', help='après un passage vert, écrit les réponses du hub Rust dans ce dossier')
    ap.add_argument('--c', required=True)
    ap.add_argument('--sans-navigateur', action='store_true')
    ap.add_argument('--captures')
    verifier(ap.parse_args())


if __name__ == '__main__':
    main()
