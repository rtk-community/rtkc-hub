#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Essais de l'API d'administration en Protobuf (docs/contrats/admin-protobuf.md) contre le
binaire.

    python3 -I tests/admin_pb.py BINAIRE [LANCEUR…]     (LANCEUR : valgrind et ses options)

Instances lancées comme celles de tests/service.py (même module, mêmes contrôles d'arrêt et de
journaux). Messages Protobuf encodés et décodés à la main (le paquet `protobuf` n'est pas une
dépendance des essais). Clé `protobuf_api` absente : `POST /adm/api/pb/v1` reçoit exactement la
réponse d'avant (une source NTRIP 2 refusée). Clé présente : contrôles HTTP dans l'ordre du
contrat (no_adm 404, client annoncé par X-Forwarded-For ou PROXY 403, méthode 405, paramètres 400,
identifiants 401, type 415, chunked 411, taille 413, corps illisible ou non canonique 400) ;
lecture de l'état ; arrêt d'urgence (rover coupé, rover NEAR envoyé vers une autre base, base
servie comme absente, déjà fait, levée) ; quarantaine (source coupée, nouvelle source refusée en
NTRIP 1 et 2, fichier d'état 0600) ; révision (périmée, appliquée, journal avec SIGHUP) ;
événements `admin.action`, `source.down`/`acces.refus` « quarantaine » et
`rover.disconnect` « arret_urgence » vérifiés comme dans tests/evenements.py ; redémarrage avec
un fichier d'état ; fichier d'état illisible : démarrage refusé (code 1). Instance « commun » :
contrôle d'accès de l'API JSON (Basic, Bearer avec admin_header_auth, bannissement après deux
identités fausses, une illisible non comptée), écoute TLS, reload de l'API JSON au journal des
révisions, métriques, relais amont (source dans /net, quarantaine et arrêt d'urgence). Instance
« révision-hub » (contrat § 6.1, lot 9.3) : deux casters reçoivent la même révision du hub et la
montrent (lire_etat, métrique, événement) ; révision incohérente refusée en bloc (rien n'est
appliqué) ; redémarrage ; rechargement hors du hub (« modifie_localement ») ; sans `revision_hub`,
comportement d'avant. Ports : CASTER_ESSAI_PORT + 3, + 4, + 5, + 8 et + 9. Bibliothèque standard
seulement.
"""
import hashlib
import importlib.util
import os
import re
import signal
import socket
import stat
import subprocess
import sys
import threading
import time

_ici = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("evenements", os.path.join(_ici, "evenements.py"))
E = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(E)
S = E.S
verifie = S.verifie

PORT = E.PORT             # écoute ordinaire
PORT_SANS_ADM = E.PORT_B  # no_adm
PORT_PROXY = S.PORT + 3   # proxy_protocol
MDP_ADMIN = "mdp-essai-admin-pb"
CHEMIN = "/adm/api/pb/v1"
ETAT = "api.etat"

CONFIG = """listen:
  - port: %d
    ip: 127.0.0.1
  - port: %d
    ip: 127.0.0.1
    no_adm: true
  - port: %d
    ip: 127.0.0.1
    proxy_protocol: true
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
admin_user: chef
idle_max_delay: 60
ban_failures: 0
events_socket: evt/prise
events_key_file: cles
events_name: essai
trusted_http_proxy: [ "127.0.0.40" ]
trusted_http_ip_header: "X-Client-IP"
""" % (PORT, PORT_SANS_ADM, PORT_PROXY)
CLES_API = "protobuf_api: true\nprotobuf_api_state_file: %s\n" % ETAT
AUTH = S.AUTH + "chef:surveillant:%s\n" % MDP_ADMIN
DEMARRAGES = []  # identifiants de démarrage vus, un par instance : tous différents
SECRETS = [MDP_ADMIN, "mdp-essai-un", "mdp-essai-deux", "mdp-faux-admin"]

# Statut, Resultat, Origine (proto/caster_admin.proto).
OK, DEJA_FAIT, REVISION_PERIMEE, MONTAGE_VIRTUEL = 1, 2, 3, 7
COMPLET = 1
ORIGINE_SIGNAL, ORIGINE_API = 1, 2


# ---------------------------------------------------------------------------------------------
# Protobuf à la main : varint et champs « longueur » seulement (tout ce que le contrat emploie).

def varint(n):
    o = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            o.append(b | 0x80)
        else:
            o.append(b)
            return bytes(o)


def champ_v(num, n):
    return varint(num << 3) + varint(n) if n else b""


def champ_l(num, octets):
    return varint((num << 3) | 2) + varint(len(octets)) + octets


def lire_etat():
    return champ_l(1, b"")


def quarantaine(montage, active=True):
    return champ_l(2, champ_l(1, montage.encode()) + champ_v(2, 1 if active else 0))


def arret(montage, active=True):
    return champ_l(3, champ_l(1, montage.encode()) + champ_v(2, 1 if active else 0))


def revision(r, demarrage, hub=0):
    return champ_l(4, champ_v(1, r) + champ_v(2, demarrage) + champ_v(3, hub))


def decoder(o):
    """{numéro: [valeurs]} : entiers pour les varints, octets pour les champs « longueur »."""
    d = {}
    i = 0

    def lv():
        nonlocal i
        n, k = 0, 0
        while True:
            b = o[i]
            i += 1
            n |= (b & 0x7F) << k
            k += 7
            if not b & 0x80:
                return n
    while i < len(o):
        cle = lv()
        num, t = cle >> 3, cle & 7
        if t == 0:
            v = lv()
        elif t == 2:
            n = lv()
            v = bytes(o[i:i + n])
            if len(v) != n:
                raise ValueError("champ coupé")
            i += n
        else:
            raise ValueError("type de champ %d inattendu" % t)
        d.setdefault(num, []).append(v)
    return d


def un(d, num, defaut=0):
    return d.get(num, [defaut])[-1]


def reponse(o):
    """Reponse décodée en dict lisible."""
    d = decoder(o)
    r = {"statut": un(d, 1), "revision": un(d, 2), "rovers_coupes": un(d, 4), "resultat": un(d, 5),
         "demarrage": un(d, 6), "etat": None, "revision_hub": un(d, 7),
         "refuses": [g.decode() for g in d.get(8, [])]}
    if 3 in d:
        e = decoder(d[3][-1])
        journal = []
        for x in e.get(4, []):
            j = decoder(x)
            journal.append({"revision": un(j, 1), "heure_ms": un(j, 2), "origine": un(j, 3), "resultat": un(j, 4),
                            "ajoutes": un(j, 5), "retires": un(j, 6),
                            "gardes": [g.decode() for g in j.get(7, [])], "revision_hub": un(j, 8)})
        r["etat"] = {"revision": un(e, 1), "quarantaines": [m.decode() for m in e.get(2, [])],
                     "arrets": [m.decode() for m in e.get(3, [])], "journal": journal,
                     "revision_hub": un(e, 5), "modifie_localement": un(e, 6) == 1}
    return r


# ---------------------------------------------------------------------------------------------
# HTTP.

def compte(u="surveillant", p=MDP_ADMIN):
    return "Authorization: Basic %s\r\n" % S.b64(u, p)


def poster(corps, entetes=None, methode="POST", chemin=CHEMIN, port=PORT, src=None, avant=b"", morceaux=False,
           tls=False):
    """Envoie la requête (en TLS si `tls`) ; rend (en-tête, corps de la réponse, fin)."""
    if entetes is None:
        entetes = compte() + "Content-Type: application/x-protobuf\r\nContent-Length: %d\r\n" % len(corps)
    t = avant + ("%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\n%s\r\n" % (methode, chemin, entetes)).encode()
    if tls:
        s = S.contexte_client().wrap_socket(socket.create_connection(("127.0.0.1", port), timeout=5 * S.LENT))
        s.sendall(t + corps)
        d, e = S.lire_tls(s, 5)
        s.close()
        tete, _, c = d.partition(b"\r\n\r\n")
        return tete.decode("latin-1"), c, e
    s = S.cnx(port, src)
    if morceaux:
        s.sendall(t)
        for k in range(len(corps)):
            time.sleep(0.01)
            s.sendall(corps[k:k + 1])
    else:
        s.sendall(t + corps)
    d, e = S.lire(s, 5)
    s.close()
    tete, _, c = d.partition(b"\r\n\r\n")
    return tete.decode("latin-1"), c, e


def appeler(corps, **k):
    """Requête acceptée : 200, type Protobuf, longueur juste ; rend la réponse décodée (ou None)."""
    tete, c, e = poster(corps, **k)
    ok = tete.startswith("HTTP/1.1 200 OK\r\n") and "\r\nContent-Type: application/x-protobuf\r\n" in tete
    m = re.search(r"\r\nContent-Length: (\d+)(\r|$)", tete)
    ok = ok and m is not None and int(m.group(1)) == len(c) and e == "EOF"
    verifie(ok, "réponse 200 Protobuf, longueur juste (%r)" % tete[:80])
    if not ok:
        return None
    try:
        return reponse(c)
    except (ValueError, IndexError) as x:
        verifie(False, "réponse Protobuf lisible (%s)" % x)
        return None


def code(tete):
    return tete.split("\r\n")[0]


def source(montage, mdp):
    s, d = E.source_acceptee(montage, mdp)
    verifie(d == b"ICY 200 OK\r\n\r\n", "source %s acceptée (%r)" % (montage, d))
    return s


def rover(montage, gga=None):
    r = S.cnx(PORT)
    t = "GET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n" % montage
    if gga is not None:
        t += "Ntrip-GGA: %s\r\n" % gga
    r.sendall((t + "\r\n").encode())
    return r


def tete_rover(montage):
    r = rover(montage)
    d, _ = S.lire(r, 2, jusqua=b"\r\n\r\n")
    r.close()
    return S.tete(d)


def evt(travail, ecouteur):
    date, _, kq = E.cles(travail)
    E.verifier_messages("admin-pb", ecouteur.tous(), {date: kq})


# ---------------------------------------------------------------------------------------------
# Scénarios.

def controles_http(travail):
    corps = lire_etat()
    ct = "Content-Type: application/x-protobuf\r\n"
    cl = "Content-Length: %d\r\n" % len(corps)
    # no_adm : comme les autres pages d'administration.
    n_avant = S.journal(travail).count("administration API refused on this listener")
    t, _, _ = poster(corps, port=PORT_SANS_ADM)
    verifie(code(t) == "HTTP/1.1 404 Not Found", "écoute no_adm : 404 (%s)" % code(t))
    verifie(S.attendre_journal_n(travail, "administration API refused on this listener", n_avant + 1),
            "écoute no_adm : même ligne que l'API JSON")
    # Client annoncé par un mandataire : jamais local.
    t, _, _ = poster(corps, entetes=compte() + ct + cl + "X-Client-IP: 127.0.0.1\r\n", src="127.0.0.40")
    verifie(code(t) == "HTTP/1.1 403 Forbidden", "en-tête d'adresse d'un mandataire de confiance : 403 (%s)" % code(t))
    # Mandataire local non déclaré (127.0.0.1, hors trusted_http_proxy) : tout en-tête de relais,
    # même ignoré pour l'adresse, fait refuser (le client réel est ailleurs).
    for h in ("X-Client-IP: 127.0.0.1", "X-Forwarded-For: 127.0.0.1", "x-forwarded-for: ::1",
              "Forwarded: for=127.0.0.1", "X-Real-IP: 127.0.0.1"):
        t, _, _ = poster(corps, entetes=compte() + ct + cl + h + "\r\n")
        verifie(code(t) == "HTTP/1.1 403 Forbidden", "« %s » d'un pair non déclaré : 403 (%s)" % (h, code(t)))
    # PROXY envoyé par un mandataire de confiance, client annoncé 127.0.0.1 : refusé quand même.
    t, _, _ = poster(corps, port=PORT_PROXY, src="127.0.0.40", avant=b"PROXY TCP4 127.0.0.1 127.0.0.1 40000 80\r\n")
    verifie(code(t) == "HTTP/1.1 403 Forbidden", "en-tête PROXY : 403 (%s)" % code(t))
    # Méthode, paramètres.
    t, _, _ = poster(b"", entetes=compte(), methode="GET")
    verifie(code(t) == "HTTP/1.1 405 Method Not Allowed", "GET : 405 (%s)" % code(t))
    t, _, _ = poster(corps, chemin=CHEMIN + "?user=surveillant&password=" + MDP_ADMIN)
    verifie(code(t) == "HTTP/1.1 400 Bad Request", "paramètres dans l'adresse : 400 (%s)" % code(t))
    # Identifiants : en-tête seulement.
    t, _, _ = poster(corps, entetes=ct + cl)
    verifie(code(t) == "HTTP/1.1 401 Unauthorized" and '\r\nWWW-Authenticate: Basic realm="/adm"\r\n' in t,
            "sans identifiants : 401 avec défi (%s)" % code(t))
    t, _, _ = poster(corps, entetes=compte(p="mdp-faux-admin") + ct + cl)
    verifie(code(t) == "HTTP/1.1 401 Unauthorized", "mauvais mot de passe : 401 (%s)" % code(t))
    t, _, _ = poster(corps, entetes=compte(u="autre") + ct + cl)
    verifie(code(t) == "HTTP/1.1 401 Unauthorized", "autre utilisateur, bon mot de passe : 401 (%s)" % code(t))
    # Bearer juste sans admin_header_auth (cette instance ne le pose pas) : 401, et l'en-tête est
    # lu comme un Basic illisible : rien de compté pour le bannissement (aucune ligne « administration
    # authentication failed », écrite à chaque échec compté).
    j = S.journal(travail)
    n_illisible = j.count("Can't decode Authorization")
    n_echecs = j.count("administration authentication failed")
    t, _, _ = poster(corps, entetes="Authorization: Bearer %s\r\n" % MDP_ADMIN + ct + cl)
    verifie(code(t) == "HTTP/1.1 401 Unauthorized", "Bearer juste sans admin_header_auth : 401 (%s)" % code(t))
    verifie(S.attendre_journal_n(travail, "Can't decode Authorization", n_illisible + 1),
            "Bearer sans admin_header_auth : lu comme un Basic illisible")
    verifie(S.journal(travail).count("administration authentication failed") == n_echecs,
            "Bearer sans admin_header_auth : pas compté pour le bannissement")
    # Type, découpage, taille.
    t, _, _ = poster(corps, entetes=compte() + cl)
    verifie(code(t) == "HTTP/1.1 415 Unsupported Media Type", "sans Content-Type : 415 (%s)" % code(t))
    t, _, _ = poster(corps, entetes=compte() + "Content-Type: application/json\r\n" + cl)
    verifie(code(t) == "HTTP/1.1 415 Unsupported Media Type", "Content-Type JSON : 415 (%s)" % code(t))
    t, _, _ = poster(b"2\r\n" + corps + b"\r\n0\r\n\r\n", entetes=compte() + ct + "Transfer-Encoding: chunked\r\n")
    verifie(code(t) == "HTTP/1.1 411 Length Required", "chunked : 411 (%s)" % code(t))
    t, _, _ = poster(corps, entetes=compte() + ct)
    verifie(code(t) == "HTTP/1.1 411 Length Required", "sans Content-Length : 411 (%s)" % code(t))
    # Borne de 4 096 octets : un corps de 4 096 octets passe le contrôle de taille (il est lu, puis
    # refusé pour son champ inconnu) ; 4 097 octets : 413 sans être lu.
    bourrage = lire_etat() + champ_l(9, b"")
    g = lire_etat() + champ_l(9, b"x" * (4096 - len(bourrage) - 1))
    verifie(len(g) == 4096, "corps de 4 096 octets construit (%d)" % len(g))
    n_avant = S.journal(travail).count("Protobuf API: 400 (non-canonical message)")
    t, _, _ = poster(g)
    verifie(code(t) == "HTTP/1.1 400 Bad Request" and S.attendre_journal_n(travail, "Protobuf API: 400 (non-canonical message)", n_avant + 1),
            "corps de 4 096 octets : lu, puis refusé pour son contenu (%s)" % code(t))
    t, _, _ = poster(g + b"x")
    verifie(code(t) == "HTTP/1.1 413 Content Too Large", "corps de 4 097 octets : 413 (%s)" % code(t))
    # Corps refusés : illisible, non canonique, champ inconnu, sans opération, nom refusé.
    refuses = {
        "illisible": b"\x0a\x05\x00",
        "valeur par défaut écrite": champ_l(2, champ_l(1, b"BASE1") + b"\x10\x00"),
        "champs dans le désordre": champ_l(2, b"\x10\x01" + champ_l(1, b"BASE1")),
        "varint trop long": champ_l(4, b"\x08\x83\x00"),
        "champ inconnu": lire_etat() + champ_v(9, 1),
        "champ inconnu interne": champ_l(1, champ_v(3, 1)),
        "deux opérations": lire_etat() + revision(1, 1),
        "sans opération": b"",
        "nom vide": quarantaine(""),
        "nom avec /": quarantaine("A/B"),
        "nom de 101 octets": quarantaine("N" * 101),
        "nom coupé par un nul": champ_l(3, champ_l(1, b"BA\x00SE") + b"\x10\x01"),
    }
    for nom, c in refuses.items():
        t, _, _ = poster(c)
        verifie(code(t) == "HTTP/1.1 400 Bad Request", "corps %s : 400 (%s)" % (nom, code(t)))
    # Corps reçu octet par octet : lu jusqu'au bout.
    r = appeler(quarantaine("LENT", False), morceaux=True)
    verifie(r is not None and r["statut"] == DEJA_FAIT, "corps reçu par morceaux : lu (%r)" % r)
    # Corps plus court que Content-Length : pas de réponse avant la fin du corps.
    s = S.cnx(PORT)
    s.sendall(("POST %s HTTP/1.1\r\n%s%sContent-Length: 10\r\n\r\n" % (CHEMIN, compte(), ct)).encode() + corps)
    d, e = S.lire(s, 0.5)
    s.close()
    verifie(d == b"", "corps incomplet : rien répondu (%r)" % d[:40])


def scenarios(travail, proc):
    os.chmod(os.path.join(travail, "evt"), 0o700)
    ec = E.Ecouteur(os.path.join(travail, "evt", "prise"))
    try:
        jouer(travail, proc, ec)
        time.sleep(0.3 * S.LENT)
        evt(travail, ec)
    finally:
        ec.arreter()


def jouer(travail, proc, ec):
    verifie(ec.attendre(E.de_type("config.revision", reason_code="prise_connectee")) is not None,
            "prise des événements connectée")
    verifie(S.attendre_journal(travail, "%s absent, starting with no quarantine and no emergency stop" % ETAT),
            "démarrage : fichier absent dit (WARNING)")
    r = appeler(lire_etat())
    verifie(r is not None and r["statut"] == OK and r["etat"] is not None and r["etat"]["quarantaines"] == []
            and r["etat"]["arrets"] == [] and r["etat"]["journal"] == [] and r["etat"]["revision"] == r["revision"],
            "lire_etat : état vide (%r)" % r)
    rev0 = r["revision"] if r else 0
    r0 = r
    verifie(r is not None and r["demarrage"] > 0, "identifiant de démarrage donné (%r)" % r)
    controles_http(travail)
    verifie(not os.path.exists(os.path.join(travail, ETAT)), "aucun fichier d'état écrit par les refus")
    absente = tete_rover("BASE1")  # listée, sans source

    # Arrêt d'urgence de BASE1 : rover coupé, rover NEAR envoyé vers BASE2, source gardée.
    n0 = ec.nb()
    s1 = source("BASE1", "mdp-essai-un")
    s2 = source("BASE2", "mdp-essai-deux")
    position = S.trame(1005, 19)
    s1.sendall(position)
    time.sleep(0.3 * S.LENT)
    r1 = rover("BASE1")
    d, _ = S.lire(r1, 2, jusqua=b"\r\n\r\n")
    verifie(S.tete(d) == "HTTP/1.1 200 OK", "rover BASE1 servi")
    rn = rover("NEAR", E.nmea(48.86, 2.36))
    d, _ = S.lire(rn, 2, jusqua=b"\r\n\r\n")
    verifie(S.tete(d) == "HTTP/1.1 200 OK", "rover NEAR servi")
    verifie(S.attendre_journal(travail, "BASE1"), "NEAR : BASE1 choisie")
    cn = ec.attendre(E.de_type("rover.connect", montage="NEAR"), depuis=n0)
    c1 = ec.attendre(E.de_type("rover.connect", montage="BASE1"), depuis=n0)
    n1 = ec.nb()
    r = appeler(arret("BASE1"))
    verifie(r is not None and r["statut"] == OK and r["rovers_coupes"] == 1 and r["revision"] == rev0,
            "arret_urgence BASE1 : fait, 1 rover coupé (%r)" % r)
    d, e = S.lire(r1, 3)
    verifie(e == "EOF", "rover BASE1 coupé (%s)" % e)
    r1.close()
    f = ec.attendre(E.de_type("rover.disconnect", connexion=c1["connexion"] if c1 else -1), depuis=n1)
    verifie(f is not None and f["reason_code"] == "arret_urgence", "rover.disconnect arret_urgence (%r)" % f)
    b = ec.attendre(E.de_type("rover.bascule", connexion=cn["connexion"] if cn else -1), depuis=n1)
    verifie(b is not None and b["reason_code"] == "base_ecartee", "NEAR : rover.bascule base_ecartee (%r)" % b)
    verifie(S.attendre_journal(travail, "Switching virtual source from BASE1 to BASE2"), "NEAR : BASE2 choisie")
    t = S.trame(1077, 30)
    s2.sendall(t)
    d3, _ = S.lire(rn, 2, n=len(t))
    verifie(d3 == t, "NEAR : flux de BASE2 reçu sans reconnexion")
    a = ec.attendre(E.de_type("admin.action", reason_code="arret_urgence_pose"), depuis=n1)
    verifie(a is not None and a.get("montage") == "BASE1" and a.get("rovers_coupes") == 1 and "compte" in a
            and "adresse" in a and "connexion" in a, "admin.action arret_urgence_pose (%r)" % a)
    verifie(tete_rover("BASE1") == absente, "BASE1 arrêtée : servie comme une base absente (%s)" % absente)
    verifie(S.attendre_journal(travail, "BASE1 is under emergency stop, not served"), "journal : rover non servi")
    s1.sendall(position)
    d, e = S.lire(s1, 0.5)
    verifie(e == "DÉLAI", "source BASE1 gardée pendant l'arrêt (%s)" % e)
    r = appeler(arret("BASE1"))
    verifie(r is not None and r["statut"] == DEJA_FAIT and r["rovers_coupes"] == 0, "arrêt redemandé : déjà fait")
    r = appeler(lire_etat())
    verifie(r is not None and r["etat"]["arrets"] == ["BASE1"], "lire_etat : BASE1 arrêtée (%r)" % r)
    contenu = open(os.path.join(travail, ETAT)).read()
    verifie(contenu == "caster-api-etat-1\narret BASE1\n", "fichier d'état (%r)" % contenu)
    verifie(stat.S_IMODE(os.stat(os.path.join(travail, ETAT)).st_mode) == 0o600, "fichier d'état en 0600")
    n2 = ec.nb()
    r = appeler(arret("BASE1", False))
    verifie(r is not None and r["statut"] == OK, "arrêt levé (%r)" % r)
    verifie(ec.attendre(E.de_type("admin.action", reason_code="arret_urgence_leve", montage="BASE1"), depuis=n2)
            is not None, "admin.action arret_urgence_leve")
    verifie(tete_rover("BASE1") == "HTTP/1.1 200 OK", "BASE1 servie de nouveau")

    # Quarantaine de BASE2 : source coupée, le rover NEAR repart vers BASE1, source refusée.
    n3 = ec.nb()
    r = appeler(quarantaine("BASE2"))
    verifie(r is not None and r["statut"] == OK and r["rovers_coupes"] == 0, "quarantaine BASE2 : faite (%r)" % r)
    d, e = S.lire(s2, 3)
    verifie(e == "EOF", "source BASE2 coupée (%s)" % e)
    s2.close()
    dn = ec.attendre(E.de_type("source.down", montage="BASE2"), depuis=n3)
    verifie(dn is not None and dn["reason_code"] == "quarantaine", "source.down quarantaine (%r)" % dn)
    a = ec.attendre(E.de_type("admin.action", reason_code="quarantaine_posee"), depuis=n3)
    verifie(a is not None and a.get("montage") == "BASE2", "admin.action quarantaine_posee (%r)" % a)
    s, d = E.source1("BASE2", "mdp-essai-deux")
    s.close()
    verifie(d == b"ERROR - Mount Point Taken or Invalid\r\n", "source NTRIP 1 en quarantaine refusée (%r)" % d)
    s = S.cnx(PORT)
    s.sendall(("POST /BASE2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\nAuthorization: Basic %s\r\n\r\n"
               % S.b64("base2", "mdp-essai-deux")).encode())
    d, _ = S.lire(s, 2)
    s.close()
    verifie(S.tete(d) == "HTTP/1.1 404 Not Found", "source NTRIP 2 en quarantaine : 404 (%r)" % S.tete(d))
    rf = ec.attendre(E.de_type("acces.refus", reason_code="quarantaine"), depuis=n3)
    verifie(rf is not None and rf.get("montage") == "BASE2", "acces.refus quarantaine (%r)" % rf)
    verifie(S.attendre_journal(travail, "source refused: BASE2 is in quarantine"), "journal : source refusée")
    contenu = open(os.path.join(travail, ETAT)).read()
    verifie(contenu == "caster-api-etat-1\nquarantaine BASE2\n", "fichier d'état : quarantaine (%r)" % contenu)
    r = appeler(quarantaine("BASE2", False))
    verifie(r is not None and r["statut"] == OK, "quarantaine levée")
    s2 = source("BASE2", "mdp-essai-deux")
    s2.close()
    rn.close()
    s1.close()

    # Points de montage virtuels (ligne STR virtuelle) : refusés, rien d'écrit.
    for op in (arret, quarantaine):
        r = appeler(op("NEAR"))
        verifie(r is not None and r["statut"] == MONTAGE_VIRTUEL, "%s de NEAR : refusé, virtuel (%r)" % (op.__name__, r))
    r = appeler(lire_etat())
    verifie(r is not None and r["etat"]["arrets"] == [] and r["etat"]["quarantaines"] == [],
            "rien d'écrit pour NEAR (%r)" % r)
    verifie(S.attendre_journal(travail, "NEAR is a virtual mountpoint (no source), refused"), "journal : virtuel refusé")

    # Révision : périmée, appliquée, puis SIGHUP ; journal des deux.
    n4 = ec.nb()
    dem = r0["demarrage"] if r0 else 0
    DEMARRAGES.append(dem)
    r = appeler(revision(rev0, dem + 1))
    verifie(r is not None and r["statut"] == REVISION_PERIMEE and r["demarrage"] == dem,
            "révision d'un autre démarrage : périmée (%r)" % r)
    r = appeler(revision(rev0 + 5, dem))
    verifie(r is not None and r["statut"] == REVISION_PERIMEE and r["revision"] == rev0, "révision périmée (%r)" % r)
    r = appeler(revision(rev0, dem))
    verifie(r is not None and r["statut"] == OK and r["resultat"] == COMPLET and r["revision"] == rev0 + 1,
            "révision appliquée (%r)" % r)
    a = ec.attendre(E.de_type("admin.action", reason_code="revision_appliquee"), depuis=n4)
    verifie(a is not None and a.get("revision") == rev0 + 1 and "montage" not in a,
            "admin.action revision_appliquee (%r)" % a)
    verifie(S.recharger(travail, proc, "Reloading blocklist"), "SIGHUP")
    time.sleep(0.3 * S.LENT)
    r = appeler(lire_etat())
    j = r["etat"]["journal"] if r and r["etat"] else []
    verifie(len(j) == 2 and j[0]["origine"] == ORIGINE_API and j[0]["revision"] == rev0 + 1
            and j[1]["origine"] == ORIGINE_SIGNAL and j[1]["revision"] == rev0 + 2
            and all(x["resultat"] == COMPLET and x["heure_ms"] > 1.7e12 for x in j),
            "journal des révisions : API puis signal (%r)" % j)
    # Autre chemin d'administration en POST : inchangé (source NTRIP 2 refusée).
    t, _, _ = poster(lire_etat(), chemin="/adm/api/pb/v2")
    verifie(code(t) == "HTTP/1.1 401 Unauthorized", "POST /adm/api/pb/v2 : inchangé (%s)" % code(t))


def scenarios_eteint(travail, proc):
    """Sans la clé : la requête suit l'ancien chemin (source NTRIP 2), même réponse qu'un autre
    chemin, et rien n'est dit de l'API."""
    t1, c1, _ = poster(lire_etat())
    t2, c2, _ = poster(lire_etat(), chemin="/adm/api/pb/v2")
    sans_date = lambda t: re.sub(r"\r\nDate: [^\r]*", "", t)
    verifie(code(t1) == "HTTP/1.1 401 Unauthorized" and sans_date(t1) == sans_date(t2) and c1 == c2,
            "éteinte : même réponse qu'un autre chemin (%s)" % code(t1))
    verifie("Protobuf" not in S.journal(travail), "éteinte : rien au journal")


def preparer(cles_api, etat=None, mode=0o600):
    def p(travail):
        for nom, texte in (("caster.yaml", CONFIG + cles_api), ("sourcetable.dat", S.SOURCETABLE),
                           ("source.auth", AUTH)):
            with open(os.path.join(travail, nom), "w") as f:
                f.write(texte)
        if etat is not None:
            chemin = os.path.join(travail, ETAT)
            fd = os.open(chemin, os.O_WRONLY | os.O_CREAT | os.O_EXCL, mode)
            os.write(fd, etat.encode())
            os.close(fd)
            os.chmod(chemin, mode)
    return p


def scenarios_reprise(travail, proc):
    verifie(S.attendre_journal(travail, "Protobuf API: 1 quarantine(s), 1 emergency stop(s)"), "état relu au démarrage")
    r = appeler(lire_etat())
    verifie(r is not None and r["etat"]["arrets"] == ["BASE1"] and r["etat"]["quarantaines"] == ["BASE2"],
            "état relu (%r)" % r)
    verifie(r is not None and r["demarrage"] > 0 and r["demarrage"] not in DEMARRAGES,
            "nouvel identifiant de démarrage (%r, avant %r)" % (r and r["demarrage"], DEMARRAGES))
    absente = tete_rover("BASE1")  # listée, sans source
    verifie(absente == "HTTP/1.1 404 Not Found", "base listée sans source : 404 (%s)" % absente)
    s1 = source("BASE1", "mdp-essai-un")
    verifie(tete_rover("BASE1") == absente, "BASE1 toujours arrêtée après redémarrage : réponse d'une base absente")
    s, d = E.source1("BASE2", "mdp-essai-deux")
    s.close()
    verifie(d == b"ERROR - Mount Point Taken or Invalid\r\n", "BASE2 toujours en quarantaine (%r)" % d)
    s1.close()


def illisible(binaire, lanceur, nom, etat, mode, cles=CLES_API):
    """Fichier d'état illisible (ou absent dans un dossier absent) : le caster refuse de démarrer
    (code 1) et le dit."""
    travail = E.tempfile.mkdtemp(prefix="cpb-", dir="/tmp")
    os.mkdir(os.path.join(travail, "evt"), 0o700)
    try:
        preparer(cles, etat, mode)(travail)
        proc = S.lancer(binaire, lanceur, travail, [], PORT)
        try:
            c = proc.wait(30 * S.LENT)
        except subprocess.TimeoutExpired:
            proc.send_signal(signal.SIGTERM)
            c = proc.wait()
        proc.sortie.close()
        verifie(c == 1, "%s : démarrage refusé, code %s (attendu 1)" % (nom, c))
        verifie("refusing to start" in S.journal(travail), "%s : dit au journal" % nom)
        verifie("démarrage refusé" in S.journal(travail, "sortie.txt"), "%s : dit sur la sortie d'erreur" % nom)
    finally:
        E.shutil.rmtree(travail, ignore_errors=True)


# ---------------------------------------------------------------------------------------------
# Instance « admin-pb-commun » : ce que la fusion de main a apporté autour de l'API Protobuf.
# Contrôle d'accès de l'API JSON (admin_header_auth : Bearer admis), écoute TLS, reload de l'API
# JSON noté au journal des révisions, métriques, relais amont (type source dans /net, quarantaine
# et arrêt d'urgence), bannissement (acces_echec). Écoute TLS sur S.PORT + 3, faux caster amont
# sur S.PORT + 4.

PORT_TLS = S.PORT + 3
PORT_AMONT = S.PORT + 4
ORIGINE_API_JSON = 3
CONFIG_COMMUN = """listen:
  - port: %d
    ip: 127.0.0.1
  - port: %d
    ip: 127.0.0.1
    tls: true
    tls_full_certificate_chain: tls/chaine.pem
    tls_private_key: tls/cle.pem
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
admin_user: chef
admin_header_auth: true
metrics: true
idle_max_delay: 60
ban_failures: 2
ban_window: 60
relay:
  - host: 127.0.0.1
    port: %d
    mountpoint: AMONT
    local_mountpoint: RELAIS
    ntrip_version: 1
    retry_delay_min: 1
    retry_delay_max: 2
    silence_timeout: 30
""" % (PORT, PORT_TLS, PORT_AMONT)
SECRETS_COMMUN = list(SECRETS)
STR_RELAIS = "STR;RELAIS;Relais;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n"


class Amont:
    """Faux caster amont : à chaque connexion, « ICY 200 OK » puis une trame toutes les 0,2 s,
    jusqu'à ce que le caster ferme. Compte les connexions et les fermetures."""

    def __init__(self):
        self.connexions = 0
        self.fermees = 0
        self.fin = threading.Event()
        self.prise = socket.socket()
        self.prise.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.prise.bind(("127.0.0.1", PORT_AMONT))
        self.prise.listen(8)
        self.prise.settimeout(0.1)
        self.fils = []
        self.fil = threading.Thread(target=self.tourner, daemon=True)
        self.fil.start()

    def tourner(self):
        while not self.fin.is_set():
            try:
                c, _ = self.prise.accept()
            except OSError:
                continue
            self.connexions += 1
            t = threading.Thread(target=self.servir, args=(c,), daemon=True)
            t.start()
            self.fils.append(t)

    def servir(self, c):
        c.settimeout(0.2)
        brut = b""
        try:
            while b"\r\n\r\n" not in brut and not self.fin.is_set():
                try:
                    d = c.recv(4096)
                except socket.timeout:
                    continue
                if not d:
                    break
                brut += d
            c.sendall(b"ICY 200 OK\r\n\r\n")
            while not self.fin.is_set():
                c.sendall(S.trame(1005, 19))
                try:
                    if c.recv(4096) == b"":
                        break
                except socket.timeout:
                    continue
        except OSError:
            pass
        self.fermees += 1
        c.close()

    def arreter(self):
        self.fin.set()
        self.prise.close()
        for t in self.fils:
            t.join(5)
        self.fil.join(5)


def bearer(p=MDP_ADMIN):
    return "Authorization: Bearer %s\r\n" % p


def entetes_pb(corps, auth):
    return auth + "Content-Type: application/x-protobuf\r\nContent-Length: %d\r\n" % len(corps)


def api_json(chemin, auth, methode="GET", corps=""):
    """Requête de l'API JSON ; rend la réponse (jusqu'à la fin du corps annoncé)."""
    s = S.cnx(PORT)
    t = "%s /%s HTTP/1.1\r\nHost: 127.0.0.1\r\n%s" % (methode, chemin, auth)
    if methode == "POST":
        t += "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n" % len(corps)
    s.sendall((t + "\r\n" + corps).encode())
    d, _ = S.lire(s, 3, jusqua=b"\n}" if methode == "GET" else b"}\n")
    s.close()
    return d


def sources_net(montage):
    """Entrées de /adm/api/v1/net (Bearer) de type source sur `montage`."""
    d = api_json("adm/api/v1/net", bearer())
    _, _, c = d.partition(b"\r\n\r\n")
    try:
        net = E.json.loads(c.decode())
    except ValueError:
        verifie(False, "commun : /net lisible (%r)" % c[:60])
        return []
    return [x for x in net.values() if x.get("type") == "source" and x.get("mountpoint") == montage]


def attendre(cond, delai=10):
    fin = time.monotonic() + delai * S.LENT
    while time.monotonic() < fin:
        if cond():
            return True
        time.sleep(0.2)
    return cond()


def scenarios_commun(travail, proc):
    amont = scenarios_commun.amont
    # Contrôle de l'API JSON (admin_controler) : Basic et Bearer, en clair et en TLS.
    for nom, auth in (("Basic", compte()), ("Bearer", bearer())):
        r = appeler(lire_etat(), entetes=entetes_pb(lire_etat(), auth))
        verifie(r is not None and r["statut"] == OK, "commun : %s juste : lire_etat servi (%r)" % (nom, r))
        t, c, e = poster(lire_etat(), entetes=entetes_pb(lire_etat(), auth), port=PORT_TLS, tls=True)
        verifie(code(t) == "HTTP/1.1 200 OK" and reponse(c)["statut"] == OK,
                "commun : %s juste en TLS : servi (%s)" % (nom, code(t)))
    t, _, _ = poster(lire_etat(), entetes=entetes_pb(lire_etat(), ""), port=PORT_TLS, tls=True)
    verifie(code(t) == "HTTP/1.1 401 Unauthorized" and 'WWW-Authenticate: Basic realm="/adm"' in t,
            "commun : TLS sans identifiants : 401 avec défi (%s)" % code(t))
    # Relais amont : source dans /net de l'API JSON, quarantaine, arrêt d'urgence.
    verifie(attendre(lambda: len(sources_net("RELAIS")) == 1), "commun : relais amont : source RELAIS dans /net")
    rv = rover("RELAIS")
    d, _ = S.lire(rv, 3, jusqua=b"\r\n\r\n")
    verifie(S.tete(d) == "HTTP/1.1 200 OK", "commun : rover du relais servi (%r)" % d[:30])
    r = appeler(arret("RELAIS"), entetes=entetes_pb(arret("RELAIS"), bearer()))
    verifie(r is not None and r["statut"] == OK and r["rovers_coupes"] == 1, "commun : arrêt d'urgence du relais (%r)" % r)
    _, e = S.lire(rv, 3)
    verifie(e == "EOF", "commun : rover du relais coupé (%s)" % e)
    rv.close()
    verifie(len(sources_net("RELAIS")) == 1, "commun : arrêt d'urgence : la source amont reste")
    r = appeler(arret("RELAIS", False), entetes=entetes_pb(arret("RELAIS", False), bearer()))
    verifie(r is not None and r["statut"] == OK, "commun : arrêt du relais levé (%r)" % r)
    n_conn = amont.connexions
    r = appeler(quarantaine("RELAIS"), entetes=entetes_pb(quarantaine("RELAIS"), bearer()))
    verifie(r is not None and r["statut"] == OK, "commun : quarantaine du relais (%r)" % r)
    verifie(attendre(lambda: amont.fermees >= 1), "commun : quarantaine : connexion à l'amont fermée")
    verifie(S.attendre_journal(travail, "relay RELAIS: local mountpoint in quarantine, not connecting"),
            "commun : quarantaine : le relais ne se reconnecte pas")
    time.sleep(2.5 * S.LENT)
    verifie(amont.connexions == n_conn and sources_net("RELAIS") == [],
            "commun : quarantaine : aucune nouvelle connexion à l'amont (%d, %d)" % (amont.connexions, n_conn))
    r = appeler(quarantaine("RELAIS", False), entetes=entetes_pb(quarantaine("RELAIS", False), bearer()))
    verifie(r is not None and r["statut"] == OK, "commun : quarantaine du relais levée (%r)" % r)
    verifie(attendre(lambda: len(sources_net("RELAIS")) == 1), "commun : quarantaine levée : relais revenu")
    # Reload de l'API JSON : noté au journal des révisions de l'API Protobuf.
    d = api_json("adm/api/v1/reload", bearer(), "POST", "")
    verifie(d.endswith(b'{"result": 0}\n'), "commun : POST /adm/api/v1/reload (%r)" % d[-30:])
    r = appeler(lire_etat(), entetes=entetes_pb(lire_etat(), bearer()))
    j = r["etat"]["journal"] if r and r["etat"] else []
    verifie(len(j) == 1 and j[0]["origine"] == ORIGINE_API_JSON and j[0]["resultat"] == COMPLET,
            "commun : journal des révisions : reload de l'API JSON (%r)" % j)
    # Métriques : page servie au même contrôle (Bearer), requêtes Protobuf comptées « adm » et
    # quarantaine/arrêt d'urgence sous leurs propres étiquettes.
    d = api_json("adm/api/v1/metrics", bearer())
    p = d.decode("latin-1")
    verifie(p.startswith("HTTP/1.1 200 OK"), "commun : métriques servies avec Bearer (%r)" % p[:30])
    m = re.search(r'caster_connections_closed_total\{type="adm"\} (\d+)', p)
    verifie(m is not None and int(m.group(1)) >= 10, "commun : requêtes Protobuf comptées « adm » (%r)" % (m and m.group(0)))
    verifie(re.search(r'caster_disconnects_total\{type="source",reason="quarantaine"\} 1\b', p) is not None,
            "commun : métriques : source coupée par quarantaine")
    verifie(re.search(r'caster_disconnects_total\{type="client",reason="arret_urgence"\} 1\b', p) is not None,
            "commun : métriques : rover coupé par arrêt d'urgence")
    verifie(re.search(r'caster_http_error_responses_total\{code="401"\} 1\b', p) is not None,
            "commun : métriques : le 401 compté")
    # Bannissement (ban_failures: 2) : une identité illisible ne compte pas, une fausse compte.
    t, _, _ = poster(lire_etat(), entetes=entetes_pb(lire_etat(), "Authorization: Basic !!!\r\n"))
    verifie(code(t) == "HTTP/1.1 401 Unauthorized", "commun : Authorization illisible : 401 (%s)" % code(t))
    t, _, _ = poster(lire_etat(), entetes=entetes_pb(lire_etat(), bearer("mdp-faux-admin")))
    verifie(code(t) == "HTTP/1.1 401 Unauthorized" and "WWW-Authenticate" not in t,
            "commun : Bearer faux : 401 sans défi (%s)" % code(t))
    r = appeler(lire_etat(), entetes=entetes_pb(lire_etat(), bearer()))
    verifie(r is not None and r["statut"] == OK, "commun : un seul échec compté : pas banni (%r)" % r)
    t, _, _ = poster(lire_etat(), entetes=entetes_pb(lire_etat(), compte(p="mdp-faux-admin")))
    verifie(code(t) == "HTTP/1.1 401 Unauthorized", "commun : Basic faux : 401 (%s)" % code(t))
    t, c, _ = poster(lire_etat(), entetes=entetes_pb(lire_etat(), bearer()))
    verifie(t == "" and c == b"", "commun : deux échecs : adresse bannie, bon compte sans réponse (%r)" % t[:30])
    verifie(S.attendre_journal(travail, "banned"), "commun : bannissement au journal")


def preparer_commun(travail):
    chaine, cle = S.certificat("essai-pb.invalid")
    SECRETS_COMMUN.append(cle.splitlines()[1])  # clé privée : jamais aux journaux
    os.mkdir(os.path.join(travail, "tls"), 0o700)
    for nom, texte in (("caster.yaml", CONFIG_COMMUN + CLES_API), ("sourcetable.dat", S.SOURCETABLE + STR_RELAIS),
                       ("source.auth", AUTH), ("tls/chaine.pem", chaine), ("tls/cle.pem", cle)):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)
    os.chmod(os.path.join(travail, "tls/cle.pem"), 0o600)
    scenarios_commun.amont = Amont()


def jouer_commun(travail, proc):
    try:
        scenarios_commun(travail, proc)
    finally:
        scenarios_commun.amont.arreter()


# ---------------------------------------------------------------------------------------------
# Instance « admin-pb-gardes » : les huit fichiers qu'un rechargement peut garder (sourcetable,
# source.auth, host.auth, blocklist, rover_auth, certificat_tls, wasm_regle, wasm_filtre ;
# EVT_GARDES_MAX) rendus faux ensemble : le journal des révisions les montre tous les huit.
# Modules WebAssembly d'essai pris dans CASTER_WASM_DOSSIER (défaut build/wasm).

GARDES_TOUS = ["sourcetable", "host.auth", "source.auth", "blocklist", "rover_auth", "certificat_tls",
               "wasm_regle", "wasm_filtre"]
DOSSIER_WASM = os.environ.get("CASTER_WASM_DOSSIER", os.path.join(_ici, "..", "build", "wasm"))
RESULTAT_PARTIEL = 2
CONFIG_GARDES = """listen:
  - port: %d
    ip: 127.0.0.1
  - port: %d
    ip: 127.0.0.1
    tls: true
    tls_full_certificate_chain: tls/chaine.pem
    tls_private_key: tls/cle.pem
source_auth_file: source.auth
host_auth_file: host.auth
blocklist_file: blocklist
rover_auth_file: rover.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
admin_user: chef
idle_max_delay: 60
ban_failures: 0
""" % (PORT, PORT_TLS)
SECRETS_GARDES = list(SECRETS)


def cles_wasm_gardes(travail):
    h = {}
    for nom in ("regle", "filtre"):
        with open(os.path.join(DOSSIER_WASM, nom + ".wasm"), "rb") as f:
            octets = f.read()
        with open(os.path.join(travail, nom + ".wasm"), "wb") as f:
            f.write(octets)
        h[nom] = hashlib.sha256(octets).hexdigest()
    return ("wasm_access_rule_file: regle.wasm\nwasm_access_rule_sha256: %s\n"
            "wasm_rtcm_filter:\n  - file: filtre.wasm\n    sha256: %s\n    apply: BASE1\n") % (h["regle"], h["filtre"])


def preparer_gardes(travail):
    chaine, cle = S.certificat("essai-pb.invalid")
    SECRETS_GARDES.append(cle.splitlines()[1])
    os.mkdir(os.path.join(travail, "tls"), 0o700)
    for nom, texte in (("caster.yaml", CONFIG_GARDES + CLES_API + cles_wasm_gardes(travail)),
                       ("sourcetable.dat", S.SOURCETABLE),
                       ("source.auth", AUTH), ("host.auth", ""), ("blocklist", "127.0.0.9 0\n"),
                       ("rover.auth", ""), ("tls/chaine.pem", chaine), ("tls/cle.pem", cle)):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)
    os.chmod(os.path.join(travail, "tls/cle.pem"), 0o600)


def scenarios_gardes(travail, proc):
    # S.lancer rend la main dès que la première écoute (en clair) accepte ; l'écoute TLS, ouverte
    # ensuite, lit alors seulement sa chaîne et sa clé. Rien n'est rendu faux avant la fin du
    # démarrage (écoute TLS ouverte, requête servie) : sinon le caster lirait la chaîne fausse au
    # démarrage et refuserait, à raison, de démarrer.
    verifie(S.attendre_journal(travail, "Opening listener 127.0.0.1:%d (TLS)" % PORT_TLS),
            "gardes : écoute TLS ouverte au démarrage")
    r = appeler(lire_etat())
    verifie(r is not None and r["statut"] == OK and r["etat"]["journal"] == [],
            "gardes : démarrage fini, journal des révisions vide (%r)" % r)
    for nom, texte in (("sourcetable.dat", "STR;sans-assez-de-champs\n"), ("source.auth", "ligne sans deux-points\n"),
                       ("host.auth", "ligne sans deux-points\n"), ("blocklist", "pas-une-adresse 0\n"),
                       ("rover.auth", "ligne-fausse\n"), ("tls/chaine.pem", "pas un certificat\n"),
                       ("regle.wasm", "pas un module\n"), ("filtre.wasm", "pas un module\n")):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)
    verifie(S.recharger(travail, proc, "Reloading blocklist"), "gardes : rechargement (SIGHUP)")
    verifie(S.attendre_journal(travail, "Can't reload TLS certificate"), "gardes : certificat TLS gardé")
    r = appeler(lire_etat())
    j = r["etat"]["journal"] if r and r["etat"] else []
    verifie(len(j) == 1 and j[0]["resultat"] == RESULTAT_PARTIEL and j[0]["origine"] == ORIGINE_SIGNAL,
            "gardes : rechargement partiel au journal des révisions (%r)" % j)
    g = j[0]["gardes"] if j else []
    verifie(len(g) == 8 and sorted(g) == sorted(GARDES_TOUS), "gardes : les huit fichiers gardés, aucun coupé (%r)" % g)
    # Révision du hub avec ces huit fichiers en défaut (contrat § 6.1) : le contrôle préalable les
    # nomme tous les huit, et rien n'est rechargé.
    relus = S.journal(travail).count("Reloading ")
    r = appeler(revision(r["revision"], r["demarrage"], 7))
    verifie(r is not None and r["statut"] == REVISION_INCOHERENTE and r["resultat"] == RESULTAT_REFUSE
            and r["revision"] == 1 and r["revision_hub"] == 0, "gardes : révision du hub refusée en bloc (%r)" % r)
    verifie(r is not None and len(r["refuses"]) == 8 and sorted(r["refuses"]) == sorted(GARDES_TOUS),
            "gardes : révision du hub : les huit fichiers refusés nommés (%r)" % (r and r["refuses"]))
    verifie(S.journal(travail).count("Reloading ") == relus, "gardes : révision du hub : aucun fichier rechargé")
    verifie(not os.path.exists(os.path.join(travail, ETAT)), "gardes : révision du hub refusée : fichier d'état non écrit")


# ---------------------------------------------------------------------------------------------
# Instance « admin-pb-révision-hub » : révision donnée par le hub (contrat § 6.1 ; lot 9.3 de
# docs/conception-secours.md). Deux casters sur 127.0.0.1 : A (PORT, lancé par E.instance) et B
# (PORT_HUB_B, lancé et arrêté ici). Le « hub » de l'essai écrit les fichiers dans le dossier de
# chaque caster, puis appelle appliquer_revision avec le numéro. Les points de montage ajoutés
# sont virtuels : la sourcetable servie les montre sans source, ce qui prouve quelle sourcetable
# est en service. Rien n'attend un délai fixe : chaque étape attend une réponse, une ligne du
# journal ou un événement.

PORT_HUB_B = S.PORT + 5
REVISION_INCOHERENTE, ETAT_NON_ECRIT = 8, 6
RESULTAT_REFUSE = 3
CONFIG_HUB = """listen:
  - port: %d
    ip: 127.0.0.1
source_auth_file: source.auth
host_auth_file: host.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
admin_user: chef
metrics: true
idle_max_delay: 60
ban_failures: 0
events_socket: evt/prise
events_key_file: cles
events_name: essai
"""
STR_HUB = "STR;%s;Hub;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;\n"
HOST_AUTH_FAUX = "ligne sans deux-points\n"


def preparer_hub(port):
    def p(travail):
        for nom, texte in (("caster.yaml", CONFIG_HUB % port + CLES_API), ("sourcetable.dat", S.SOURCETABLE),
                           ("source.auth", AUTH), ("host.auth", "")):
            with open(os.path.join(travail, nom), "w") as f:
                f.write(texte)
    return p


def table_servie(port):
    s = S.cnx(port)
    s.sendall(b"GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nNtrip-Version: Ntrip/2.0\r\nUser-Agent: NTRIP essai\r\n\r\n")
    d, _ = S.lire(s, 3)
    s.close()
    return d


def metriques_hub(port):
    """(caster_config_revision, caster_config_modified_locally) de la page des métriques."""
    s = S.cnx(port)
    s.sendall(("GET /adm/api/v1/metrics HTTP/1.1\r\nHost: 127.0.0.1\r\n%s\r\n" % compte()).encode())
    d, _ = S.lire(s, 3)
    s.close()
    p = d.decode("latin-1")
    a = re.search(r"\ncaster_config_revision (\d+)\n", p)
    b = re.search(r"\ncaster_config_modified_locally (\d+)\n", p)
    return (int(a.group(1)) if a else None, int(b.group(1)) if b else None)


def etat_hub(port):
    """(revision_hub, modifie_localement, journal) lus par lire_etat."""
    r = appeler(lire_etat(), port=port)
    if r is None or r["etat"] is None:
        return None, None, []
    return r["etat"]["revision_hub"], r["etat"]["modifie_localement"], r["etat"]["journal"]


def fichier_etat(travail):
    chemin = os.path.join(travail, ETAT)
    return open(chemin).read() if os.path.exists(chemin) else None


def appliquer_hub(port, hub):
    """appliquer_revision avec la révision et le démarrage lus à l'instant, et la révision du hub."""
    r0 = appeler(lire_etat(), port=port)
    if r0 is None:
        return None, None
    return appeler(revision(r0["revision"], r0["demarrage"], hub), port=port), r0


def scenarios_hub(travail, proc):
    binaire, lanceur = scenarios_hub.binaire, scenarios_hub.lanceur
    travail_b = E.tempfile.mkdtemp(prefix="cpb-b-", dir="/tmp")
    os.mkdir(os.path.join(travail_b, "evt"), 0o700)
    os.chmod(os.path.join(travail, "evt"), 0o700)
    ec = E.Ecouteur(os.path.join(travail, "evt", "prise"))
    ec_b = E.Ecouteur(os.path.join(travail_b, "evt", "prise"))
    proc_b = None
    try:
        preparer_hub(PORT_HUB_B)(travail_b)
        proc_b = S.lancer(binaire, lanceur, travail_b, [], PORT_HUB_B)
        verifie(proc_b.poll() is None, "hub : démarrage du second caster")
        if proc_b.poll() is None:
            proc_b = jouer_hub(travail, proc, ec, travail_b, proc_b, ec_b, binaire, lanceur)
        evt(travail, ec)
        date, _, kq = E.cles(travail_b)
        # Second caster : une suite d'événements par démarrage (instance et seq repartent) ; trois
        # démarrages, coupés là où l'instance change.
        suites = []
        for m in ec_b.tous():
            i = E.json.loads(m).get("instance")
            if not suites or suites[-1][0] != i:
                suites.append((i, []))
            suites[-1][1].append(m)
        verifie(len(suites) == 3, "hub B : trois démarrages dans les événements (%d)" % len(suites))
        for k, (_, messages) in enumerate(suites):
            E.verifier_messages("admin-pb-hub-b-%d" % k, messages, {date: kq})
    finally:
        if proc_b is not None:
            arreter_b(travail_b, proc_b)
        ec.arreter()
        ec_b.arreter()
        if S.echecs:
            print("---- journaux (second caster) ----\n%s" % (S.journal(travail_b) + S.journal(travail_b, "sortie.txt")))
        E.shutil.rmtree(travail_b, ignore_errors=True)


def arreter_b(travail_b, proc_b):
    if proc_b.poll() is None:
        proc_b.send_signal(signal.SIGTERM)
    try:
        c = proc_b.wait(60 * S.LENT)
    except subprocess.TimeoutExpired:
        proc_b.kill()
        c = proc_b.wait()
    proc_b.sortie.close()
    verifie(c == 0, "hub : arrêt du second caster, code %s (attendu 0)" % c)
    j = S.journal(travail_b) + S.journal(travail_b, "access.log") + S.journal(travail_b, "sortie.txt")
    for x in SECRETS:
        verifie(x not in j, "hub : second caster : « %s » absent des journaux" % x)


def jouer_hub(travail, proc, ec, travail_b, proc_b, ec_b, binaire, lanceur):
    """Rend le processus du second caster (relancé en cours d'essai)."""
    casters = (("A", PORT, travail, ec), ("B", PORT_HUB_B, travail_b, ec_b))
    for nom, port, t, e in casters:
        verifie(e.attendre(E.de_type("config.revision", reason_code="prise_connectee")) is not None,
                "hub %s : prise des événements connectée" % nom)

    # (5) Sans revision_hub : comportement d'avant. Rien de nouveau dans la réponse, le fichier
    # d'état, le journal, les événements ; métriques à 0.
    n = ec.nb()
    r, r0 = appliquer_hub(PORT, 0)
    verifie(r is not None and r["statut"] == OK and r["resultat"] == COMPLET and r["revision"] == r0["revision"] + 1
            and r["revision_hub"] == 0 and r["refuses"] == [], "hub : sans revision_hub : appliquée comme avant (%r)" % r)
    a = ec.attendre(E.de_type("config.revision", reason_code="rechargement"), depuis=n)
    verifie(a is not None and "revision_hub" not in a, "hub : sans revision_hub : événement sans le champ (%r)" % a)
    verifie(etat_hub(PORT)[:2] == (0, False), "hub : sans revision_hub : lire_etat sans révision du hub")
    verifie(fichier_etat(travail) is None, "hub : sans revision_hub : fichier d'état non écrit")
    verifie(metriques_hub(PORT) == (0, 0), "hub : sans revision_hub : métriques à 0 (%r)" % (metriques_hub(PORT),))
    verifie(S.recharger(travail, proc, "Reloading blocklist"), "hub : SIGHUP sans révision du hub")
    verifie(ec.attendre(E.de_type("config.revision", reason_code="rechargement", revision=r0["revision"] + 2))
            is not None, "hub : SIGHUP sans révision du hub : rechargé")
    verifie("ub revision" not in S.journal(travail) and "outside the hub" not in S.journal(travail),
            "hub : sans revision_hub : rien au journal")
    verifie(fichier_etat(travail) is None and etat_hub(PORT)[:2] == (0, False),
            "hub : SIGHUP sans révision du hub : ni fichier d'état ni drapeau")

    # (1) Deux casters reçoivent la même révision du hub (41) et la montrent.
    for nom, port, t, e in casters:
        S.ecrire(t, "sourcetable.dat", S.SOURCETABLE + STR_HUB % "NEARH1")
        n = e.nb()
        r, r0 = appliquer_hub(port, 41)
        verifie(r is not None and r["statut"] == OK and r["resultat"] == COMPLET and r["revision_hub"] == 41
                and r["revision"] == r0["revision"] + 1 and r["refuses"] == [],
                "hub %s : révision 41 adoptée (%r)" % (nom, r))
        hub, modifie, j = etat_hub(port)
        verifie(hub == 41 and modifie is False, "hub %s : lire_etat montre la révision 41 (%r, %r)" % (nom, hub, modifie))
        verifie(len(j) >= 1 and j[-1]["revision_hub"] == 41 and j[-1]["resultat"] == COMPLET
                and j[-1]["origine"] == ORIGINE_API and all(x["revision_hub"] == 0 for x in j[:-1]),
                "hub %s : journal des révisions : entrée avec la révision 41 (%r)" % (nom, j))
        verifie(metriques_hub(port) == (41, 0), "hub %s : métrique caster_config_revision 41 (%r)" % (nom, metriques_hub(port)))
        a = e.attendre(E.de_type("config.revision", reason_code="rechargement", revision_hub=41), depuis=n)
        verifie(a is not None and a.get("montages_ajoutes") == 1, "hub %s : événement config.revision avec revision_hub 41 (%r)" % (nom, a))
        verifie(fichier_etat(t) == "caster-api-etat-1\nrevision_hub 41\n", "hub %s : fichier d'état (%r)" % (nom, fichier_etat(t)))
        verifie(stat.S_IMODE(os.stat(os.path.join(t, ETAT)).st_mode) == 0o600, "hub %s : fichier d'état en 0600" % nom)
        verifie(b"STR;NEARH1;" in table_servie(port), "hub %s : nouvelle sourcetable servie" % nom)
        verifie(S.attendre_journal(t, "Protobuf API: hub revision 41 in force"), "hub %s : journal : révision en vigueur" % nom)
    # Le même numéro renvoyé : accepté (idempotent), le fichier d'état ne change pas.
    r, r0 = appliquer_hub(PORT, 41)
    verifie(r is not None and r["statut"] == OK and r["revision_hub"] == 41 and r["revision"] == r0["revision"] + 1,
            "hub : même révision renvoyée : acceptée (%r)" % r)
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 41\n", "hub : même révision : fichier d'état inchangé")

    # (2) Révision incohérente : sourcetable nouvelle et valide, host.auth cassé. Refusée en bloc :
    # rien n'est appliqué (l'ancienne sourcetable reste servie), révisions inchangées.
    S.ecrire(travail, "sourcetable.dat", S.SOURCETABLE + STR_HUB % "NEARH1" + STR_HUB % "NEARH2")
    S.ecrire(travail, "host.auth", HOST_AUTH_FAUX)
    n = ec.nb()
    relus = S.journal(travail).count("Reloading ")
    r, r0 = appliquer_hub(PORT, 42)
    verifie(r is not None and r["statut"] == REVISION_INCOHERENTE, "hub : révision incohérente : statut (%r)" % r)
    verifie(r is not None and r["refuses"] == ["host.auth"], "hub : révision incohérente : fichiers_refuses (%r)" % r)
    verifie(r is not None and r["resultat"] == RESULTAT_REFUSE and r["revision"] == r0["revision"]
            and r["revision_hub"] == 41, "hub : révision incohérente : rien n'a changé de révision (%r)" % r)
    t = table_servie(PORT)
    verifie(b"STR;NEARH1;" in t and b"STR;NEARH2;" not in t, "hub : révision incohérente : ancienne sourcetable toujours servie")
    verifie(S.journal(travail).count("Reloading ") == relus, "hub : révision incohérente : aucun fichier rechargé")
    hub, modifie, j = etat_hub(PORT)
    verifie(hub == 41 and modifie is False, "hub : révision incohérente : révision du hub gardée (%r, %r)" % (hub, modifie))
    verifie(len(j) >= 1 and j[-1]["resultat"] == RESULTAT_REFUSE and j[-1]["revision"] == r0["revision"]
            and j[-1]["revision_hub"] == 41 and j[-1]["origine"] == ORIGINE_API,
            "hub : révision incohérente : entrée REFUSE au journal des révisions (%r)" % j[-1:])
    a = ec.attendre(E.de_type("config.revision", reason_code="rechargement_refuse"), depuis=n)
    verifie(a is not None and a.get("revision") == r0["revision"] and "revision_hub" not in a,
            "hub : révision incohérente : événement rechargement_refuse (%r)" % a)
    verifie(S.attendre_journal(travail, "Protobuf API: hub revision 42 refused as a whole (1 file(s) in error), nothing changed"),
            "hub : révision incohérente : dite au journal")
    verifie(S.attendre_journal(travail, "Hub revision check: host.auth refused"), "hub : révision incohérente : fichier nommé au journal")
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 41\n", "hub : révision incohérente : fichier d'état inchangé")
    verifie(metriques_hub(PORT) == (41, 0), "hub : révision incohérente : métriques inchangées")
    # caster.yaml illisible : refusée de même, « caster.yaml » nommé.
    yaml = open(os.path.join(travail, "caster.yaml")).read()
    S.ecrire(travail, "caster.yaml", yaml + "ceci n'est pas une ligne de configuration\n")
    r, r0 = appliquer_hub(PORT, 42)
    verifie(r is not None and r["statut"] == REVISION_INCOHERENTE and r["refuses"] == ["caster.yaml"]
            and r["revision"] == r0["revision"] and r["revision_hub"] == 41,
            "hub : caster.yaml illisible : refusée, caster.yaml nommé (%r)" % r)
    S.ecrire(travail, "caster.yaml", yaml)
    # Le fichier réparé : la même révision 42 est adoptée, la nouvelle sourcetable servie.
    S.ecrire(travail, "host.auth", "")
    r, r0 = appliquer_hub(PORT, 42)
    verifie(r is not None and r["statut"] == OK and r["revision_hub"] == 42 and r["revision"] == r0["revision"] + 1,
            "hub : révision 42 réparée : adoptée (%r)" % r)
    verifie(b"STR;NEARH2;" in table_servie(PORT), "hub : révision 42 : nouvelle sourcetable servie")
    # Un numéro plus petit (retour arrière décidé par le hub) : accepté.
    r, _ = appliquer_hub(PORT, 40)
    verifie(r is not None and r["statut"] == OK and r["revision_hub"] == 40, "hub : numéro plus petit : accepté (%r)" % r)
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 40\n", "hub : numéro plus petit : fichier d'état")

    # (4) Rechargement hors du hub (SIGHUP) : modifie_localement, dit une fois ; une nouvelle
    # révision du hub le remet à faux.
    AVERTI = "configuration reloaded outside the hub, hub revision 40 marked as locally modified"
    # Les événements sont rangés par le fil d'écoute de l'essai avec un retard : attendre celui de
    # la révision 40 avant de compter, sinon celui de la révision 42 (ou 40) pourrait être pris
    # pour celui du SIGHUP (course vue en CI le 06/12/2026).
    verifie(ec.attendre(E.de_type("config.revision", reason_code="rechargement", revision_hub=40)) is not None,
            "hub : révision 40 : événement reçu avant le SIGHUP")
    n = ec.nb()
    verifie(S.recharger(travail, proc, AVERTI), "hub : SIGHUP : révision du hub notée modifiée (journal WARNING)")
    a = ec.attendre(E.de_type("config.revision", reason_code="rechargement"), depuis=n)
    verifie(a is not None and a.get("revision_hub") == 40, "hub : SIGHUP : l'événement garde revision_hub (%r)" % a)
    hub, modifie, j = etat_hub(PORT)
    verifie(hub == 40 and modifie is True, "hub : SIGHUP : modifie_localement vrai (%r, %r)" % (hub, modifie))
    verifie(j and j[-1]["origine"] == ORIGINE_SIGNAL and j[-1]["revision_hub"] == 40, "hub : SIGHUP : journal des révisions (%r)" % j[-1:])
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 40\nmodifie_localement\n",
            "hub : SIGHUP : fichier d'état (%r)" % fichier_etat(travail))
    verifie(metriques_hub(PORT) == (40, 1), "hub : SIGHUP : métrique caster_config_modified_locally 1")
    n = ec.nb()
    verifie(S.recharger(travail, proc, "Reloading blocklist"), "hub : second SIGHUP")
    verifie(ec.attendre(E.de_type("config.revision", reason_code="rechargement"), depuis=n) is not None,
            "hub : second SIGHUP : rechargé")
    verifie(S.journal(travail).count("marked as locally modified") == 1, "hub : avertissement écrit une seule fois")
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 40\nmodifie_localement\n",
            "hub : second SIGHUP : fichier d'état inchangé")
    # Quarantaine : les lignes de la révision restent en tête du fichier d'état.
    r = appeler(quarantaine("BASE2"))
    verifie(r is not None and r["statut"] == OK and r["revision_hub"] == 40, "hub : quarantaine : réponse avec la révision du hub (%r)" % r)
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 40\nmodifie_localement\nquarantaine BASE2\n",
            "hub : quarantaine : fichier d'état (%r)" % fichier_etat(travail))
    r, _ = appliquer_hub(PORT, 44)
    verifie(r is not None and r["statut"] == OK and r["revision_hub"] == 44, "hub : nouvelle révision 44 adoptée (%r)" % r)
    hub, modifie, _ = etat_hub(PORT)
    verifie(hub == 44 and modifie is False, "hub : nouvelle révision : modifie_localement remis à faux (%r, %r)" % (hub, modifie))
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 44\nquarantaine BASE2\n",
            "hub : nouvelle révision : fichier d'état (%r)" % fichier_etat(travail))
    verifie(metriques_hub(PORT) == (44, 0), "hub : nouvelle révision : métriques")
    # Numéro au-delà de 2⁵³ − 1 (2⁵³, 2⁶⁴ − 1) : refusé dès la lecture (400), rien contrôlé ni changé.
    MOTIF_TROP_GRAND = "Protobuf API: 400 (hub revision above 2^53 - 1)"
    for trop in (2 ** 53, 2 ** 64 - 1):
        r0 = appeler(lire_etat())
        n_journal = S.journal(travail).count(MOTIF_TROP_GRAND)
        n_relus = S.journal(travail).count("Reloading configuration")
        t, _, _ = poster(revision(r0["revision"], r0["demarrage"], trop))
        verifie(code(t) == "HTTP/1.1 400 Bad Request", "hub : révision %d : 400 (%s)" % (trop, code(t)))
        verifie(S.attendre_journal_n(travail, MOTIF_TROP_GRAND, n_journal + 1), "hub : révision %d : dit au journal" % trop)
        r1 = appeler(lire_etat())
        verifie(r1 is not None and r1["revision"] == r0["revision"] and etat_hub(PORT)[:2] == (44, False)
                and fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 44\nquarantaine BASE2\n"
                and metriques_hub(PORT) == (44, 0), "hub : révision %d : rien n'a changé" % trop)
        # Configuration non relue : un rechargement écrit cette ligne avant toute réponse. (Le
        # contrôle préalable, lui, n'écrit rien quand les fichiers sont bons : il n'est pas prouvé ici.)
        verifie(S.journal(travail).count("Reloading configuration") == n_relus,
                "hub : révision %d : configuration non relue" % trop)
    # Fichier d'état impossible à écrire (un dossier tient la place du fichier temporaire) : la
    # configuration est rechargée, mais la révision 45 n'est pas adoptée.
    os.mkdir(os.path.join(travail, ETAT + ".tmp"))
    r, r0 = appliquer_hub(PORT, 45)
    verifie(r is not None and r["statut"] == ETAT_NON_ECRIT and r["revision_hub"] == 44 and r["resultat"] == COMPLET
            and r["revision"] == r0["revision"] + 1, "hub : fichier d'état non écrit : révision 45 non adoptée (%r)" % r)
    verifie(S.attendre_journal(travail, "Protobuf API: hub revision 45 not adopted (state file not written)"),
            "hub : fichier d'état non écrit : dit au journal")
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 44\nquarantaine BASE2\n",
            "hub : fichier d'état non écrit : fichier inchangé")
    verifie(etat_hub(PORT)[:2] == (44, True), "hub : fichier d'état non écrit : révision 44 notée modifiée en mémoire")
    verifie(S.attendre_journal(travail, "can't write state file %s" % os.path.join(travail, ETAT)) and
            S.journal(travail).count("can't write state file") == 1 and
            S.journal(travail).count("configuration reloaded, hub revision not adopted") == 1,
            "hub : fichier d'état non écrit : une seule ligne d'échec d'écriture, sans « nothing changed »")
    verifie(S.attendre_journal(travail, "hub revision 45 not adopted (state file not written), "
                                        "hub revision 44 marked as locally modified in memory only"),
            "hub : fichier d'état non écrit : drapeau en mémoire dit au journal")
    verifie("outside the hub, hub revision 44" not in S.journal(travail),
            "hub : fichier d'état non écrit : pas dit « hors du hub »")
    os.rmdir(os.path.join(travail, ETAT + ".tmp"))
    r, _ = appliquer_hub(PORT, 45)
    verifie(r is not None and r["statut"] == OK and r["revision_hub"] == 45, "hub : fichier d'état de nouveau écrit : 45 adoptée (%r)" % r)
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 45\nquarantaine BASE2\n"
            and etat_hub(PORT)[:2] == (45, False), "hub : révision 45 : fichier d'état et drapeau")
    # appliquer_revision sans revision_hub, une révision du hub en vigueur : rechargement hors du hub.
    r, _ = appliquer_hub(PORT, 0)
    verifie(r is not None and r["statut"] == OK and r["revision_hub"] == 45, "hub : appliquer_revision sans numéro (%r)" % r)
    verifie(etat_hub(PORT)[:2] == (45, True), "hub : appliquer_revision sans numéro : modifie_localement vrai")
    # Le plus grand numéro admis, 2⁵³ − 1 : adopté, montré exact partout (réponse, état, fichier,
    # métriques, événement).
    GRAND = 2 ** 53 - 1
    n = ec.nb()
    r, _ = appliquer_hub(PORT, GRAND)
    verifie(r is not None and r["statut"] == OK and r["revision_hub"] == GRAND, "hub : révision 2⁵³ − 1 adoptée (%r)" % r)
    verifie(etat_hub(PORT)[:2] == (GRAND, False) and metriques_hub(PORT) == (GRAND, 0)
            and fichier_etat(travail) == "caster-api-etat-1\nrevision_hub %d\nquarantaine BASE2\n" % GRAND,
            "hub : révision 2⁵³ − 1 : état, métriques et fichier d'état exacts")
    a = ec.attendre(E.de_type("config.revision", reason_code="rechargement", revision_hub=GRAND), depuis=n)
    verifie(a is not None, "hub : révision 2⁵³ − 1 : événement exact")
    # Révision du hub appliquée en partie, rechargement refusé, reload de l'API JSON : instance
    # « admin-pb-hub-partiel » plus bas.

    # (3) Redémarrage du second caster : la révision du hub est relue (sans drapeau, puis avec).
    for tour, attendu_modifie in ((1, False), (2, True)):
        if tour == 2:
            verifie(S.recharger(travail_b, proc_b, "hub revision 41 marked as locally modified"),
                    "hub B : SIGHUP avant le second redémarrage")
            # Le caster écrit la ligne de journal avant le fichier d'état : attendre le fichier
            # (sous valgrind, la lecture tout de suite après la ligne pouvait le trouver ancien).
            attendu = "caster-api-etat-1\nrevision_hub 41\nmodifie_localement\n"
            verifie(attendre(lambda: fichier_etat(travail_b) == attendu),
                    "hub B : fichier d'état avec le drapeau (%r)" % fichier_etat(travail_b))
        proc_b.send_signal(signal.SIGTERM)
        try:
            c = proc_b.wait(60 * S.LENT)
        except subprocess.TimeoutExpired:
            proc_b.kill()
            c = proc_b.wait()
        proc_b.sortie.close()
        verifie(c == 0, "hub B : arrêt %d avant redémarrage, code %s" % (tour, c))
        n = ec_b.nb()
        proc_b = S.lancer(binaire, lanceur, travail_b, [], PORT_HUB_B)
        verifie(proc_b.poll() is None, "hub B : redémarrage %d" % tour)
        if proc_b.poll() is not None:
            return proc_b
        ligne = "Protobuf API: hub revision 41 in force" + (" (locally modified)" if attendu_modifie else "")
        verifie(S.journal(travail_b).count(ligne + "\n") >= 1 or S.attendre_journal(travail_b, ligne + "\n"),
                "hub B : redémarrage %d : révision relue (journal)" % tour)
        r = appeler(lire_etat(), port=PORT_HUB_B)
        verifie(r is not None and r["revision"] == 0 and r["revision_hub"] == 41 and r["etat"]["revision_hub"] == 41
                and r["etat"]["modifie_localement"] is attendu_modifie and r["etat"]["journal"] == [],
                "hub B : redémarrage %d : révision du hub relue (%r)" % (tour, r))
        verifie(metriques_hub(PORT_HUB_B) == (41, 1 if attendu_modifie else 0), "hub B : redémarrage %d : métriques" % tour)
        a = ec_b.attendre(E.de_type("config.revision", reason_code="prise_connectee"), depuis=n, delai=15)
        verifie(a is not None and a.get("revision_hub") == 41 and a.get("revision") == 0,
                "hub B : redémarrage %d : prise_connectee avec revision_hub (%r)" % (tour, a))
        verifie(b"STR;NEARH1;" in table_servie(PORT_HUB_B), "hub B : redémarrage %d : sourcetable de la révision servie" % tour)
    return proc_b


# ---------------------------------------------------------------------------------------------
# Instance « admin-pb-hub-partiel » : ce qui empêche d'adopter une révision du hub (contrat
# § 6.1). Module WebAssembly à l'empreinte juste mais impossible à charger (règle d'accès puis
# filtre RTCM, sans module précédent, puis avec) : refusé par le contrôle préalable, rien n'est
# rechargé. Écoute impossible à ouvrir (192.0.2.77 n'est pas une adresse de la machine : rien ne
# sort) : la configuration est rechargée, la révision n'est pas adoptée. Rechargement refusé
# (caster.yaml illisible) : le drapeau modifie_localement ne bouge pas ; reload de l'API JSON :
# il se lève.

CONFIG_PARTIEL = """source_auth_file: source.auth
sourcetable_file: sourcetable.dat
access_log: access.log
log: caster.log
log_level: INFO
admin_user: chef
admin_header_auth: true
metrics: true
idle_max_delay: 60
ban_failures: 0
""" + CLES_API
ECOUTE_PARTIEL = "listen:\n  - port: %d\n    ip: 127.0.0.1\n" % PORT
ECOUTE_IMPOSSIBLE = "  - port: %d\n    ip: 192.0.2.77\n" % (S.PORT + 6)
FAUX_MODULE = b"pas un module\n"


def preparer_partiel(travail):
    for nom, texte in (("caster.yaml", ECOUTE_PARTIEL + CONFIG_PARTIEL), ("sourcetable.dat", S.SOURCETABLE),
                       ("source.auth", AUTH)):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)


def module_partiel(travail, nom, octets=None):
    """Écrit le module (celui des essais, ou `octets`) dans le dossier du caster ; rend son empreinte."""
    if octets is None:
        with open(os.path.join(DOSSIER_WASM, nom), "rb") as f:
            octets = f.read()
    with open(os.path.join(travail, nom), "wb") as f:
        f.write(octets)
    return hashlib.sha256(octets).hexdigest()


def scenarios_partiel(travail, proc):
    def yaml(regle=None, filtre=None, ecoute=""):
        t = ECOUTE_PARTIEL + ecoute + CONFIG_PARTIEL
        if regle:
            t += "wasm_access_rule_file: regle.wasm\nwasm_access_rule_sha256: %s\n" % regle
        if filtre:
            t += "wasm_rtcm_filter:\n  - file: filtre.wasm\n    sha256: %s\n    apply: BASE1\n" % filtre
        S.ecrire(travail, "caster.yaml", t)

    def refusee(quoi, hub, nom, en_vigueur):
        relus = S.journal(travail).count("Reloading ")
        etat = fichier_etat(travail)
        r, r0 = appliquer_hub(PORT, hub)
        verifie(r is not None and r["statut"] == REVISION_INCOHERENTE and r["resultat"] == RESULTAT_REFUSE
                and r["refuses"] == [nom] and r["revision"] == r0["revision"] and r["revision_hub"] == en_vigueur,
                "partiel : %s : révision %d refusée, %s nommé (%r)" % (quoi, hub, nom, r))
        verifie(etat_hub(PORT)[:2] == (en_vigueur, False), "partiel : %s : révision du hub inchangée" % quoi)
        verifie(fichier_etat(travail) == etat, "partiel : %s : fichier d'état inchangé" % quoi)
        verifie(S.journal(travail).count("Reloading ") == relus, "partiel : %s : rien n'est rechargé" % quoi)
        verifie("hub revision %d in force" % hub not in S.journal(travail), "partiel : %s : jamais dite en vigueur" % quoi)

    def adoptee(quoi, hub):
        r, r0 = appliquer_hub(PORT, hub)
        verifie(r is not None and r["statut"] == OK and r["resultat"] == COMPLET and r["refuses"] == []
                and r["revision_hub"] == hub and r["revision"] == r0["revision"] + 1,
                "partiel : %s : révision %d adoptée (%r)" % (quoi, hub, r))
        verifie(etat_hub(PORT)[:2] == (hub, False) and fichier_etat(travail) == "caster-api-etat-1\nrevision_hub %d\n" % hub,
                "partiel : %s : révision %d au fichier d'état, sans drapeau" % (quoi, hub))

    adoptee("sans module", 1)
    # Module configuré pour la première fois, empreinte juste, contenu impossible à charger.
    yaml(regle=module_partiel(travail, "regle.wasm", FAUX_MODULE))
    refusee("règle d'accès non chargeable, sans précédent", 7, "wasm_regle", 1)
    yaml(filtre=module_partiel(travail, "filtre.wasm", FAUX_MODULE))
    refusee("filtre RTCM non chargeable, sans précédent", 7, "wasm_filtre", 1)
    verifie("can't load" not in S.journal(travail).replace("Hub revision check: can't load", ""),
            "partiel : aucun chargement tenté hors du contrôle préalable")
    # Les vrais modules : adoptée. Puis les mêmes rendus impossibles à charger, un module précédent
    # en place : refusée de même.
    bons = {"regle": module_partiel(travail, "regle.wasm"), "filtre": module_partiel(travail, "filtre.wasm")}
    yaml(regle=bons["regle"], filtre=bons["filtre"])
    adoptee("vrais modules", 2)
    yaml(regle=module_partiel(travail, "regle.wasm", FAUX_MODULE), filtre=bons["filtre"])
    refusee("règle d'accès non chargeable, précédente en place", 8, "wasm_regle", 2)
    module_partiel(travail, "regle.wasm")
    yaml(regle=bons["regle"], filtre=module_partiel(travail, "filtre.wasm", FAUX_MODULE))
    refusee("filtre RTCM non chargeable, précédent en place", 8, "wasm_filtre", 2)
    module_partiel(travail, "filtre.wasm")
    yaml(regle=bons["regle"], filtre=bons["filtre"])
    adoptee("vrais modules remis", 3)

    # Écoute impossible à ouvrir : le contrôle préalable ne peut pas le savoir. La configuration
    # est rechargée (résultat COMPLET, aucun fichier gardé), la révision 9 n'est pas adoptée et la
    # révision 3 ne décrit plus ce qui est servi.
    yaml(regle=bons["regle"], filtre=bons["filtre"], ecoute=ECOUTE_IMPOSSIBLE)
    r, r0 = appliquer_hub(PORT, 9)
    verifie(r is not None and r["statut"] == REVISION_INCOHERENTE and r["resultat"] == COMPLET
            and r["refuses"] == ["caster.yaml"] and r["revision"] == r0["revision"] + 1 and r["revision_hub"] == 3,
            "partiel : écoute impossible : rechargée, révision 9 non adoptée, caster.yaml nommé (%r)" % r)
    verifie(S.attendre_journal(travail, "Can't open listener 192.0.2.77:%d" % (S.PORT + 6)),
            "partiel : écoute impossible : dite au journal")
    verifie(S.attendre_journal(travail, "Protobuf API: hub revision 9 applied in part only, "
                                        "hub revision 3 marked as locally modified"),
            "partiel : écoute impossible : révision 3 notée modifiée (journal)")
    verifie("outside the hub" not in S.journal(travail), "partiel : écoute impossible : pas dite « hors du hub »")
    verifie("hub revision 9 in force" not in S.journal(travail), "partiel : écoute impossible : 9 jamais dite en vigueur")
    hub, modifie, j = etat_hub(PORT)
    verifie(hub == 3 and modifie is True, "partiel : écoute impossible : modifie_localement vrai (%r, %r)" % (hub, modifie))
    verifie(j and j[-1]["resultat"] == COMPLET and j[-1]["revision_hub"] == 3 and j[-1]["gardes"] == [],
            "partiel : écoute impossible : journal des révisions (%r)" % j[-1:])
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 3\nmodifie_localement\n",
            "partiel : écoute impossible : fichier d'état (%r)" % fichier_etat(travail))
    yaml(regle=bons["regle"], filtre=bons["filtre"])
    adoptee("écoute retirée", 11)

    # Rechargement refusé (caster.yaml illisible, SIGHUP) : rien n'a changé, le drapeau ne bouge pas.
    bon = open(os.path.join(travail, "caster.yaml")).read()
    S.ecrire(travail, "caster.yaml", bon + "ceci n'est pas une ligne de configuration\n")
    verifie(S.recharger(travail, proc, "Can't parse configuration from"), "partiel : SIGHUP, caster.yaml illisible : refusé")
    hub, modifie, j = etat_hub(PORT)
    verifie(j and j[-1]["resultat"] == RESULTAT_REFUSE and j[-1]["origine"] == ORIGINE_SIGNAL,
            "partiel : rechargement refusé : au journal des révisions (%r)" % j[-1:])
    verifie(hub == 11 and modifie is False, "partiel : rechargement refusé : modifie_localement reste faux (%r, %r)" % (hub, modifie))
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 11\n", "partiel : rechargement refusé : fichier d'état inchangé")
    verifie(S.journal(travail).count("marked as locally modified") == 1, "partiel : rechargement refusé : rien de plus au journal")
    S.ecrire(travail, "caster.yaml", bon)

    # Reload de l'API JSON, une révision du hub en vigueur : rechargement hors du hub.
    d = api_json("adm/api/v1/reload", bearer(), "POST", "")
    verifie(d.endswith(b'{"result": 0}\n'), "partiel : POST /adm/api/v1/reload (%r)" % d[-30:])
    hub, modifie, j = etat_hub(PORT)
    verifie(hub == 11 and modifie is True, "partiel : reload de l'API JSON : modifie_localement vrai (%r, %r)" % (hub, modifie))
    verifie(j and j[-1]["origine"] == ORIGINE_API_JSON and j[-1]["resultat"] == COMPLET and j[-1]["revision_hub"] == 11,
            "partiel : reload de l'API JSON : journal des révisions (%r)" % j[-1:])
    verifie(S.attendre_journal(travail, "configuration reloaded outside the hub, hub revision 11 marked as locally modified"),
            "partiel : reload de l'API JSON : dit au journal")
    verifie(fichier_etat(travail) == "caster-api-etat-1\nrevision_hub 11\nmodifie_localement\n",
            "partiel : reload de l'API JSON : fichier d'état (%r)" % fichier_etat(travail))


# ---------------------------------------------------------------------------------------------
# Instance « admin-pb-adresses-bloquées » : blocklist_drop_on_reload (auth.md § 4.2). Une
# révision du hub (puis un SIGHUP) qui bloque une adresse coupe ses connexions déjà ouvertes :
# source (et les rovers de sa base, d'où qu'ils viennent), rover, connexion qui n'a encore rien
# envoyé. Les autres adresses ne sont pas touchées. Clé retirée : comme l'actuel, rien n'est coupé.

BLOQUEE, BLOQUEE_2, LIBRE = "127.0.0.20", "127.0.0.22", "127.0.0.21"
CLE_BLOQUEES = "blocklist_file: blocklist\nblocklist_drop_on_reload: true\n"
MOTIF_BLOQUEE = "address blocked by the blocklist after reload, dropping"


def preparer_bloquees(travail):
    yaml = (CONFIG_HUB % PORT).replace("listen:\n", "listen:\n  - port: %d\n    ip: 127.0.0.1\n    proxy_protocol: true\n"
                                       % PORT_PROXY, 1) + 'trusted_http_proxy: [ "127.0.0.40" ]\n'
    for nom, texte in (("caster.yaml", yaml + CLES_API + CLE_BLOQUEES),
                       ("sourcetable.dat", S.SOURCETABLE), ("source.auth", AUTH), ("host.auth", ""),
                       ("blocklist", "192.0.2.1 0\n")):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)


def metrique(port, serie):
    s = S.cnx(port)
    s.sendall(("GET /adm/api/v1/metrics HTTP/1.1\r\nHost: 127.0.0.1\r\n%s\r\n" % compte()).encode())
    d, _ = S.lire(s, 3)
    s.close()
    m = re.search(r"\n%s (\d+)\n" % re.escape(serie), d.decode("latin-1"))
    return int(m.group(1)) if m else None


def rover_de(montage, src, quoi="bloquées"):
    r = E.rover(montage, src=src)
    d, _ = S.lire(r, 2, jusqua=b"\r\n\r\n")
    verifie(d.startswith(b"HTTP/1.1 200 OK"), "%s : rover %s depuis %s servi (%r)" % (quoi, montage, src, d[:40]))
    return r


def source_de(montage, mdp, src):
    s, d = E.source1(montage, mdp, src=src)
    verifie(d == b"ICY 200 OK\r\n\r\n", "bloquées : source %s depuis %s acceptée (%r)" % (montage, src, d))
    return s


def passe(source, rover, g):
    """Une trame envoyée par `source` arrive-t-elle à `rover` ?"""
    tr = S.trame(1077, 30, g)
    source.sendall(tr)
    d, _ = S.lire(rover, 3, jusqua=tr)  # les trames d'avant, pas encore lues, passent devant
    return tr in d


def ferme(s):
    d, e = S.lire(s, 3)
    return e == "EOF"


def scenarios_bloquees(travail, proc):
    os.chmod(os.path.join(travail, "evt"), 0o700)
    ec = E.Ecouteur(os.path.join(travail, "evt", "prise"))
    try:
        jouer_bloquees(travail, proc, ec)
        evt(travail, ec)
    finally:
        ec.arreter()


def jouer_bloquees(travail, proc, ec):
    verifie(S.attendre_journal(travail, "Events: connected"), "bloquées : prise des événements branchée")
    # Coupure allumée, API Protobuf, sans hub_addresses : alerte dès le démarrage (auth.md § 4.3).
    verifie(S.journal(travail).count(MOTIF_SANS_HUB) == 1, "bloquées : alerte sans hub_addresses au démarrage")
    src1 = source_de("BASE1", "mdp-essai-un", BLOQUEE)       # base d'une adresse bientôt bloquée
    src2 = source_de("BASE2", "mdp-essai-deux", LIBRE)
    r_libre_b1 = rover_de("BASE1", LIBRE)                    # rover libre sur la base bloquée
    r_bloque_b2 = rover_de("BASE2", BLOQUEE)                 # rover bloqué sur une base libre
    r_libre_b2 = rover_de("BASE2", LIBRE)
    r_bloque_b1 = rover_de("BASE1", BLOQUEE)                 # rover bloqué sur la base bloquée
    muette = S.cnx(PORT, BLOQUEE)                            # n'a encore rien envoyé
    # Rover derrière un mandataire de confiance (127.0.0.40), qui annonce l'adresse bloquée.
    r_mandataire = S.cnx(PORT_PROXY, "127.0.0.40")
    r_mandataire.sendall(("PROXY TCP4 %s 127.0.0.1 40000 80\r\nGET /BASE2 HTTP/1.1\r\n"
                          "Ntrip-Version: Ntrip/2.0\r\n\r\n" % BLOQUEE).encode())
    d, _ = S.lire(r_mandataire, 2, jusqua=b"\r\n\r\n")
    verifie(d.startswith(b"HTTP/1.1 200 OK"), "bloquées : rover derrière le mandataire servi (%r)" % d[:40])
    verifie(passe(src1, r_libre_b1, 1) and passe(src2, r_libre_b2, 2) and passe(src1, r_bloque_b1, 7),
            "bloquées : flux servis avant")
    n = ec.nb()
    # Révision du hub qui bloque 127.0.0.20 : appliquée, puis les cinq connexions de .20 coupées
    # (source, deux rovers, connexion muette, rover du mandataire ; le rover libre de BASE1 part
    # avec sa source), sans attendre qu'elles se reconnectent.
    S.ecrire(travail, "blocklist", "192.0.2.1 0\n%s 0\n" % BLOQUEE)
    r, _ = appliquer_hub(PORT, 1)
    verifie(r is not None and r["statut"] == OK and r["revision_hub"] == 1, "bloquées : révision 1 adoptée (%r)" % r)
    verifie(S.attendre_journal(travail, "blocklist: 5 connection(s) of blocked addresses dropped after reload"),
            "bloquées : cinq connexions de l'adresse bloquée coupées (journal)")
    verifie(S.journal(travail).count(MOTIF_BLOQUEE) == 5, "bloquées : une ligne par connexion coupée")
    verifie(ferme(src1) and ferme(r_bloque_b2) and ferme(muette), "bloquées : source, rover et connexion muette fermés")
    verifie(ferme(r_mandataire), "bloquées : rover annoncé par le mandataire fermé")
    verifie(ferme(r_bloque_b1), "bloquées : rover bloqué de la base bloquée fermé")
    verifie(ferme(r_libre_b1), "bloquées : le rover libre de la base coupée l'est avec elle")
    verifie(passe(src2, r_libre_b2, 3), "bloquées : la base et le rover libres servent encore")
    a = ec.attendre(E.de_type("source.down", reason_code="adresse_bloquee", montage="BASE1"), depuis=n)
    # Rovers fermés avant les sources : le rover bloqué de BASE1 n'est plus abonné quand sa
    # source part ; seul le rover libre est coupé avec elle.
    verifie(a is not None and a.get("rovers_coupes") == 1, "bloquées : événement source.down adresse_bloquee (%r)" % a)
    a = ec.attendre(E.de_type("rover.disconnect", reason_code="adresse_bloquee", montage="BASE1"), depuis=n)
    verifie(a is not None, "bloquées : rover bloqué de BASE1 : rover.disconnect adresse_bloquee (rovers d'abord)")
    a = ec.attendre(E.de_type("rover.disconnect", reason_code="adresse_bloquee", montage="BASE2"), depuis=n)
    verifie(a is not None, "bloquées : événement rover.disconnect adresse_bloquee")
    a = ec.attendre(E.de_type("rover.disconnect", reason_code="source_partie", montage="BASE1"), depuis=n)
    verifie(a is not None, "bloquées : le rover libre de BASE1 : rover.disconnect source_partie")
    verifie(metrique(PORT, 'caster_disconnects_total{type="source",reason="adresse_bloquee"}') == 1
            and metrique(PORT, 'caster_disconnects_total{type="client",reason="adresse_bloquee"}') == 3,
            "bloquées : métriques adresse_bloquee (source 1, clients 3)")
    # Une nouvelle connexion de l'adresse bloquée : refusée à l'ouverture, comme avant.
    s = S.cnx(PORT, BLOQUEE)
    verifie(ferme(s), "bloquées : nouvelle connexion de l'adresse bloquée fermée sans réponse")
    for x in (src1, r_libre_b1, r_bloque_b1, r_bloque_b2, muette, r_mandataire, s):
        x.close()

    # SIGHUP, même clé : un rover d'une autre adresse bloquée à son tour est coupé.
    r2 = rover_de("BASE2", BLOQUEE_2)
    verifie(passe(src2, r2, 4), "bloquées : rover de %s servi" % BLOQUEE_2)
    S.ecrire(travail, "blocklist", "%s 0\n%s 0\n" % (BLOQUEE, BLOQUEE_2))
    verifie(S.recharger(travail, proc, "blocklist: 1 connection(s) of blocked addresses dropped after reload"),
            "bloquées : SIGHUP : le rover de %s coupé" % BLOQUEE_2)
    verifie(ferme(r2), "bloquées : SIGHUP : rover fermé")
    verifie(passe(src2, r_libre_b2, 5), "bloquées : SIGHUP : la base libre sert encore")
    r2.close()

    # Clé retirée (défaut : éteinte) : l'adresse libre bloquée à son tour garde ses connexions
    # ouvertes, comme l'actuel ; seules les nouvelles sont refusées.
    S.ecrire(travail, "caster.yaml", CONFIG_HUB % PORT + CLES_API + "blocklist_file: blocklist\n")
    S.ecrire(travail, "blocklist", "%s 0\n%s 0\n%s 0\n" % (BLOQUEE, BLOQUEE_2, LIBRE))
    coupes = S.journal(travail).count(MOTIF_BLOQUEE)
    verifie(S.recharger(travail, proc, "Reloading blocklist"), "bloquées : clé retirée : rechargement")
    # Une requête servie après le rechargement : la coupure, si elle était prévue, aurait eu lieu.
    verifie(appeler(lire_etat()) is not None, "bloquées : clé retirée : le caster répond")
    verifie(passe(src2, r_libre_b2, 6), "bloquées : clé retirée : connexions de %s gardées" % LIBRE)
    verifie(S.journal(travail).count(MOTIF_BLOQUEE) == coupes, "bloquées : clé retirée : rien coupé")
    s = S.cnx(PORT, LIBRE)
    verifie(ferme(s), "bloquées : clé retirée : nouvelle connexion de %s refusée" % LIBRE)
    for x in (src2, r_libre_b2, s):
        x.close()


# Instance « admin-pb-hub-protégé » : hub_addresses (auth.md § 4.3, règle du propriétaire du
# 06/12/2026). La liste de blocage ne s'applique pas à l'adresse du hub : ses connexions ouvertes
# ne sont pas coupées, une nouvelle est acceptée, et des lignes WARNING le disent ; les autres
# adresses bloquées sont coupées et refusées comme avant. Sans hub_addresses, une ligne WARNING le
# signale au chargement, et le hub est coupé et refusé.

HUB = "127.0.0.30"
MOTIF_HUB = "hub address (hub_addresses) blocked by the blocklist after reload, connection kept"
MOTIF_SANS_HUB = "blocklist_drop_on_reload is on without hub_addresses"
MOTIF_HUB_LIMITE = ("blocklist: hub address " + HUB + "/31 (hub_addresses) is limited by the blocklist (max %d), "
                    "the blocklist is not applied to it")
MOTIF_HUB_ACCEPTE = "hub address (hub_addresses) over the blocklist quota"


def preparer_hub_protege(travail):
    # Un préfixe (127.0.0.30/31) : la liste en lit aussi. Écoute PROXY derrière un mandataire de
    # confiance (127.0.0.40). La liste de blocage limite déjà le hub (5) : alerte au démarrage.
    yaml = (CONFIG_HUB % PORT).replace("listen:\n", "listen:\n  - port: %d\n    ip: 127.0.0.1\n    proxy_protocol: true\n"
                                       % PORT_PROXY, 1) + 'trusted_http_proxy: [ "127.0.0.40" ]\n'
    yaml += CLES_API + CLE_BLOQUEES + 'hub_addresses: [ "%s/31" ]\n' % HUB
    for nom, texte in (("caster.yaml", yaml), ("sourcetable.dat", S.SOURCETABLE), ("source.auth", AUTH),
                       ("host.auth", ""), ("blocklist", "192.0.2.1 0\n%s 5\n" % HUB)):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)


def mandataire_vers(montage, adresse):
    """Rover derrière le mandataire de confiance 127.0.0.40, qui annonce `adresse` (ligne PROXY)."""
    m = S.cnx(PORT_PROXY, "127.0.0.40")
    m.sendall(("PROXY TCP4 %s 127.0.0.1 40000 80\r\nGET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"
               % (adresse, montage)).encode())
    return m


def scenarios_hub_protege(travail, proc):
    verifie(MOTIF_SANS_HUB not in S.journal(travail), "hub protégé : pas d'alerte avec hub_addresses")
    verifie(S.journal(travail).count(MOTIF_HUB_LIMITE % 5) == 1, "hub protégé : alerte au démarrage (hub limité à 5)")
    src = source_de("BASE2", "mdp-essai-deux", LIBRE)
    r_hub = rover_de("BASE2", HUB)                   # rover venu de l'adresse du hub
    muette = S.cnx(PORT, HUB)                        # connexion du hub qui n'a encore rien envoyé
    r_bloque = rover_de("BASE2", BLOQUEE)            # une autre adresse, bloquée en même temps
    verifie(passe(src, r_hub, 1) and passe(src, r_bloque, 2), "hub protégé : flux servis avant")
    S.ecrire(travail, "blocklist", "192.0.2.1 0\n%s 0\n%s 0\n" % (HUB, BLOQUEE))
    r, _ = appliquer_hub(PORT, 1)
    verifie(r is not None and r["statut"] == OK and r["revision_hub"] == 1, "hub protégé : révision adoptée (%r)" % r)
    verifie(S.attendre_journal(travail, "blocklist: 1 connection(s) of blocked addresses dropped after reload"),
            "hub protégé : la connexion de l'autre adresse bloquée est coupée")
    verifie(S.attendre_journal(travail, "blocklist: 2 connection(s) of the hub kept although its address is "
                                        "blocked (hub_addresses: the blocklist is not applied to it)"),
            "hub protégé : ligne claire au journal (connexions du hub gardées)")
    lignes = [x for x in S.journal(travail).splitlines() if MOTIF_HUB in x]
    verifie(len(lignes) == 2 and all((" %s:" % HUB) in x for x in lignes),
            "hub protégé : une ligne par connexion du hub gardée, avec son adresse (%r)" % lignes)
    verifie(ferme(r_bloque), "hub protégé : rover de l'autre adresse bloquée fermé")
    verifie(passe(src, r_hub, 3), "hub protégé : le rover du hub sert encore")
    muette.sendall(("GET /adm/api/v1/metrics HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n%s\r\n"
                    % compte()).encode())
    d, _ = S.lire(muette, 3)
    verifie(d.startswith(b"HTTP/1.1 200 OK"), "hub protégé : la connexion ouverte du hub est servie (%r)" % d[:40])
    # Alerte au rechargement : la liste de blocage limite une adresse du hub, non appliquée.
    verifie(S.attendre_journal(travail, MOTIF_HUB_LIMITE % 0), "hub protégé : alerte au rechargement (hub limité à 0)")
    # Nouvelle connexion (décision du propriétaire du 06/12/2026) : celle du hub bloqué est
    # acceptée et servie, avec une ligne au journal ; celle d'une autre adresse bloquée est refusée.
    acceptes = S.journal(travail).count(MOTIF_HUB_ACCEPTE)
    r_hub2 = rover_de("BASE2", HUB)
    verifie(passe(src, r_hub2, 4), "hub protégé : nouvelle connexion du hub bloqué acceptée et servie")
    verifie(S.attendre_journal_n(travail, MOTIF_HUB_ACCEPTE, acceptes + 1),
            "hub protégé : ligne au journal pour la nouvelle connexion du hub acceptée")
    s = S.cnx(PORT, BLOQUEE)
    verifie(ferme(s), "hub protégé : nouvelle connexion d'une autre adresse bloquée refusée")
    # Derrière le mandataire de confiance : l'adresse annoncée du hub bloqué est acceptée (avec
    # sa ligne), celle d'une autre adresse bloquée est refusée.
    acceptes = S.journal(travail).count(MOTIF_HUB_ACCEPTE)
    m_hub = mandataire_vers("BASE2", HUB)
    d, _ = S.lire(m_hub, 2, jusqua=b"\r\n\r\n")
    verifie(d.startswith(b"HTTP/1.1 200 OK"), "hub protégé : hub bloqué annoncé par le mandataire servi (%r)" % d[:40])
    verifie(passe(src, m_hub, 5), "hub protégé : flux vers le hub annoncé par le mandataire")
    verifie(S.attendre_journal_n(travail, MOTIF_HUB_ACCEPTE, acceptes + 1) and
            [x for x in S.journal(travail).splitlines() if MOTIF_HUB_ACCEPTE in x][-1].count(" %s:0 " % HUB) == 1,
            "hub protégé : ligne au journal pour le hub annoncé par le mandataire")
    m_bloque = mandataire_vers("BASE2", BLOQUEE)
    verifie(ferme(m_bloque), "hub protégé : autre adresse bloquée annoncée par le mandataire refusée")
    for x in (muette, r_bloque, s, r_hub2, m_hub, m_bloque):
        x.close()

    # hub_addresses retiré : une ligne WARNING le signale, et la connexion du hub est coupée.
    S.ecrire(travail, "caster.yaml", CONFIG_HUB % PORT + CLES_API + CLE_BLOQUEES)
    verifie(S.recharger(travail, proc, "blocklist: 1 connection(s) of blocked addresses dropped after reload"),
            "hub protégé : sans hub_addresses, le rover du hub est coupé")
    verifie(MOTIF_SANS_HUB in S.journal(travail), "hub protégé : alerte sans hub_addresses")
    verifie(ferme(r_hub), "hub protégé : sans hub_addresses, rover du hub fermé")
    verifie(len([x for x in S.journal(travail).splitlines() if MOTIF_HUB in x]) == 2,
            "hub protégé : sans hub_addresses, aucune connexion gardée")
    s = S.cnx(PORT, HUB)
    verifie(ferme(s), "hub protégé : sans hub_addresses, nouvelle connexion du hub refusée")
    s.close()
    for x in (src, r_hub):
        x.close()


# Instance « admin-pb-blocage-suite » : cas de blocklist_drop_on_reload (auth.md § 4.2) relevés
# comme non essayés par la PR 96. Rover d'un point de montage virtuel (NEAR) venu d'une adresse
# bloquée ; adresses annoncées par un mandataire de confiance en IPv6 (règle d'une adresse :
# sa voisine du même /64 n'est pas touchée) et en IPv4 écrite en IPv6 (::ffff:a.b.c.d, la même
# adresse que a.b.c.d) ; hôte VBS exempté du quota, jamais coupé ; révision appliquée par l'API
# depuis une adresse qu'elle bloque : adoptée, puis la connexion de l'API est coupée elle aussi,
# sa réponse partie ou non (auth.md § 4.2 ; d'où hub_addresses, § 4.3).

HOTE_VBS = "127.0.0.5"
V6_BLOQUEE, V6_VOISINE = "2001:db8::1", "2001:db8::2"


def preparer_blocage_suite(travail):
    yaml = (CONFIG_HUB % PORT).replace("listen:\n", "listen:\n  - port: %d\n    ip: 127.0.0.1\n    proxy_protocol: true\n"
                                       % PORT_PROXY, 1) + 'trusted_http_proxy: [ "127.0.0.40" ]\n'
    # Caster VBS jamais joint (port fermé) : seule compte l'exemption de son adresse.
    yaml += ("vbs:\n  - host: %s\n    port: %d\n    vbs_min_km: 13\n    vbs_max_km: 60\n    vbs_mountpoint: VBS\n"
             % (HOTE_VBS, PORT_PROXY + 1))
    yaml += CLES_API + CLE_BLOQUEES
    for nom, texte in (("caster.yaml", yaml), ("sourcetable.dat", S.SOURCETABLE), ("source.auth", AUTH),
                       ("host.auth", ""), ("blocklist", "192.0.2.1 0\n")):
        with open(os.path.join(travail, nom), "w") as f:
            f.write(texte)


def rover_near_de(src, lat, lon):
    r = S.cnx(PORT, src)
    r.sendall(b"GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n")
    d, _ = S.lire(r, 2, jusqua=b"\r\n\r\n")
    verifie(d.startswith(b"HTTP/1.1 200 OK"), "blocage suite : rover NEAR depuis %s servi (%r)" % (src, d[:40]))
    r.sendall(S.gga_vbs(lat, lon))
    return r


def mandataire6_vers(montage, adresse):
    """Rover derrière le mandataire de confiance 127.0.0.40, qui annonce `adresse` (PROXY TCP6)."""
    m = S.cnx(PORT_PROXY, "127.0.0.40")
    m.sendall(("PROXY TCP6 %s ::1 40000 80\r\nGET /%s HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n"
               % (adresse, montage)).encode())
    d, _ = S.lire(m, 2, jusqua=b"\r\n\r\n")
    verifie(d.startswith(b"HTTP/1.1 200 OK"), "blocage suite : rover annoncé %s servi (%r)" % (adresse, d[:40]))
    return m


def scenarios_blocage_suite(travail, proc):
    verifie(S.attendre_journal(travail, "vbs: %s (%s) exempted from the connection quota" % (HOTE_VBS, HOTE_VBS)),
            "blocage suite : hôte VBS exempté du quota")
    src1 = source_de("BASE1", "mdp-essai-un", LIBRE)
    src2 = source_de("BASE2", "mdp-essai-deux", LIBRE)
    near_bloque = rover_near_de(BLOQUEE, 48.86, 2.36)       # près de BASE1 (Paris)
    near_libre = rover_near_de(LIBRE, 48.86, 2.36)
    v6 = mandataire6_vers("BASE2", V6_BLOQUEE)
    v6_voisine = mandataire6_vers("BASE2", V6_VOISINE)        # même /64, sans règle
    v4_en_v6 = mandataire6_vers("BASE2", "::ffff:%s" % BLOQUEE_2)
    r_vbs = rover_de("BASE2", HOTE_VBS, "blocage suite")                     # adresse de l'hôte VBS, exemptée
    verifie(passe(src1, near_bloque, 1) and passe(src1, near_libre, 2), "blocage suite : rovers NEAR servis par BASE1")
    verifie(passe(src2, v6, 3) and passe(src2, v6_voisine, 4) and passe(src2, v4_en_v6, 5) and passe(src2, r_vbs, 6),
            "blocage suite : rovers de BASE2 servis avant")
    # État lu depuis l'adresse bientôt bloquée, puis révision appliquée depuis elle.
    r0 = appeler(lire_etat(), src=BLOQUEE)
    verifie(r0 is not None, "blocage suite : état lu depuis %s" % BLOQUEE)
    coupes = S.journal(travail).count(MOTIF_BLOQUEE)
    S.ecrire(travail, "blocklist", "192.0.2.1 0\n%s 0\n%s 0\n%s 0\n%s 0\n"
             % (BLOQUEE, BLOQUEE_2, V6_BLOQUEE, HOTE_VBS))
    if r0 is not None:
        poster(revision(r0["revision"], r0["demarrage"], 1), src=BLOQUEE)  # réponse partie ou non
    verifie(S.attendre_journal(travail, "blocklist: 4 connection(s) of blocked addresses dropped after reload"),
            "blocage suite : rover NEAR, rover IPv6, rover ::ffff: et connexion de l'API coupés")
    verifie(S.attendre_journal(travail, "Protobuf API: configuration revision 1 applied"),
            "blocage suite : révision appliquée depuis l'adresse qu'elle bloque")
    r = appeler(lire_etat(), src=LIBRE)
    verifie(r is not None and r["revision_hub"] == 1, "blocage suite : révision 1 adoptée (%r)" % r)
    lignes = [x for x in S.journal(travail).splitlines() if MOTIF_BLOQUEE in x][coupes:]
    verifie(len([x for x in lignes if " %s:" % BLOQUEE in x]) == 2,
            "blocage suite : lignes du rover NEAR et de la connexion de l'API bloqués (%r)" % lignes)
    verifie(any(V6_BLOQUEE in x for x in lignes), "blocage suite : ligne du rover IPv6 bloqué (%r)" % lignes)
    verifie(any(" %s:0 " % BLOQUEE_2 in x for x in lignes),
            "blocage suite : ::ffff:%s compté comme %s (%r)" % (BLOQUEE_2, BLOQUEE_2, lignes))
    verifie(not any(V6_VOISINE in x or HOTE_VBS in x for x in lignes),
            "blocage suite : ni la voisine IPv6 ni l'hôte VBS coupés (%r)" % lignes)
    verifie(ferme(near_bloque) and ferme(v6) and ferme(v4_en_v6), "blocage suite : rovers bloqués fermés")
    verifie(passe(src1, near_libre, 7), "blocage suite : rover NEAR libre servi encore")
    verifie(passe(src2, v6_voisine, 8), "blocage suite : voisine IPv6 du même /64 servie encore")
    verifie(passe(src2, r_vbs, 9), "blocage suite : rover de l'hôte VBS exempté servi encore")
    for x in (src1, src2, near_bloque, near_libre, v6, v6_voisine, v4_en_v6, r_vbs):
        x.close()


def principal():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    binaire = os.path.abspath(sys.argv[1])
    lanceur = sys.argv[2:]
    if lanceur:
        S.LENT = 8
    E.instance(binaire, lanceur, "admin-pb-éteinte", preparer(""), scenarios_eteint, SECRETS)
    E.instance(binaire, lanceur, "admin-pb", preparer(CLES_API), scenarios, SECRETS)
    E.instance(binaire, lanceur, "admin-pb-commun", preparer_commun, jouer_commun, SECRETS_COMMUN)
    E.instance(binaire, lanceur, "admin-pb-gardes", preparer_gardes, scenarios_gardes, SECRETS_GARDES)
    scenarios_hub.binaire, scenarios_hub.lanceur = binaire, lanceur
    E.instance(binaire, lanceur, "admin-pb-révision-hub", preparer_hub(PORT), scenarios_hub, SECRETS)
    E.instance(binaire, lanceur, "admin-pb-hub-partiel", preparer_partiel, scenarios_partiel, SECRETS)
    E.instance(binaire, lanceur, "admin-pb-adresses-bloquées", preparer_bloquees, scenarios_bloquees, SECRETS)
    E.instance(binaire, lanceur, "admin-pb-hub-protégé", preparer_hub_protege, scenarios_hub_protege, SECRETS)
    E.instance(binaire, lanceur, "admin-pb-blocage-suite", preparer_blocage_suite, scenarios_blocage_suite, SECRETS)
    E.instance(binaire, lanceur, "admin-pb-reprise",
               preparer(CLES_API, "caster-api-etat-1\nquarantaine BASE2\narret BASE1\n"), scenarios_reprise, SECRETS)
    illisible(binaire, lanceur, "admin-pb-mode-0644", "caster-api-etat-1\n", 0o644)
    illisible(binaire, lanceur, "admin-pb-dossier-absent", None, 0o600,
              "protobuf_api: true\nprotobuf_api_state_file: absent/%s\n" % ETAT)
    illisible(binaire, lanceur, "admin-pb-texte-faux", "caster-api-etat-1\nsuspendu BASE1\n", 0o600)
    illisible(binaire, lanceur, "admin-pb-drapeau-sans-révision", "caster-api-etat-1\nmodifie_localement\n", 0o600)
    print("admin-pb : %d vérification(s), %d échec(s)" % (S.nb, len(S.echecs)))
    sys.exit(1 if S.echecs else 0)


if __name__ == "__main__":
    principal()
