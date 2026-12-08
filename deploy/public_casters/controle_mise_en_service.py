#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Contrôle À BLANC de la mise en service des casters publics (docs/exploitation/mise-en-service-casters-publics.md).

Ne change RIEN : ni DNS, ni certificat, ni pare-feu, ni routeur, ni fichier. Il lit et compare :

  1. noms : les deux noms (NTRIP et API) sont donnés, différents, et ne sont pas les noms
     d'exemple de la documentation ;
  2. adresse publique : selon le cas choisi par l'installateur (--cas) :
       vps, dedie : adresse publique fixe, ni privée, ni partagée (CGNAT), ni réservée ;
       maison     : adresse publique de la box (même règle : une adresse CGNAT rend toute
                    redirection de port impossible) et adresse locale de la machine, privée ;
  3. DNS : chaque nom donne exactement l'adresse publique attendue (enregistrement A) ; un
     enregistrement AAAA vers une autre machine est signalé ;
  4. ports : 80 (défi ACME) et 443 (NTRIP en TLS, API des rovers) ouverts. Vu depuis le serveur
     (ou depuis la maison), un port ouvert reste « À VÉRIFIER » : le pare-feu de l'hébergeur ou
     le routeur ne sont pas traversés ; seul un contrôle lancé de l'extérieur (--depuis exterieur)
     le prouve. Cas maison : le port est aussi essayé sur l'adresse locale de la machine ;
  5. certificat : sur 443, pour chaque nom (SNI) : chaîne de confiance (magasin du système ou
     --ca), nom couvert, dates ; certificat d'essai (ACME de préproduction) signalé ; moins de
     14 jours : « À VÉRIFIER » (renouvellement) ;
  6. NTRIP : sur 443, le nom NTRIP répond comme un caster.

Usage :
  controle_mise_en_service.py --cas vps|dedie|maison --nom-ntrip NOM --nom-api NOM
      --ip-publique IP [--ip-locale IP (maison)] [--depuis serveur|exterieur]
      [--resolveur IP[:PORT]] [--joindre IP] [--port-http 80] [--port-tls 443] [--ca FICHIER]
      [--delai S] [--json]

  --joindre IP : adresse à laquelle se connecter pour les ports et le certificat (par défaut
  l'adresse publique) ; sert aux essais sur 127.0.0.1.

Sortie : une ligne par contrôle (OK, À VÉRIFIER, ÉCHEC). Code 0 si aucun ÉCHEC, 1 sinon, 2 pour
une erreur d'usage. Aucun secret n'est lu ni affiché.
"""
import argparse
import datetime
import ipaddress
import json
import random
import re
import socket
import ssl
import struct
import sys

CAS = ('vps', 'dedie', 'maison')
NOMS_EXEMPLE = re.compile(r'(^|\.)(exemple\.(fr|com|org|net)|example\.(com|org|net)|exemple|example)\.?$', re.I)
NOM_DNS = re.compile(r'^(?=.{1,253}\.?$)([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z]{2,63}\.?$', re.I)
RENOUVELLEMENT_J = 14
OK, A_VERIFIER, ECHEC = 'OK', 'À VÉRIFIER', 'ÉCHEC'


class Resultat:
    def __init__(self):
        self.lignes = []

    def noter(self, etat, quoi, detail=''):
        self.lignes.append((etat, quoi, detail))

    def echecs(self):
        return [l for l in self.lignes if l[0] == ECHEC]


def classe_adresse(texte):
    """'publique', 'privee', 'cgnat', 'bouclage', 'documentation', 'reservee' ou 'invalide'."""
    try:
        ip = ipaddress.ip_address(texte)
    except ValueError:
        return 'invalide'
    if ip.is_loopback:
        return 'bouclage'
    if ip.version == 4 and ip in ipaddress.ip_network('100.64.0.0/10'):
        return 'cgnat'
    doc = ['192.0.2.0/24', '198.51.100.0/24', '203.0.113.0/24', '2001:db8::/32']
    if any(ip in ipaddress.ip_network(n) for n in doc if ipaddress.ip_network(n).version == ip.version):
        return 'documentation'
    if ip.is_private or ip.is_link_local:
        return 'privee'
    if ip.is_global:
        return 'publique'
    return 'reservee'


# --- DNS : client minimal (question A ou AAAA, réponse lue avec bornes) ---------------------------

def _nom_fil(nom):
    o = b''
    for etiquette in nom.rstrip('.').split('.'):
        e = etiquette.encode('ascii')
        if not 0 < len(e) < 64:
            raise ValueError('nom DNS invalide')
        o += bytes([len(e)]) + e
    return o + b'\0'


def _sauter_nom(m, i):
    sauts = 0
    while True:
        if i >= len(m):
            raise ValueError('réponse tronquée')
        l = m[i]
        if l == 0:
            return i + 1
        if l & 0xC0 == 0xC0:
            if i + 1 >= len(m):
                raise ValueError('réponse tronquée')
            return i + 2
        if l & 0xC0:
            raise ValueError('étiquette inconnue')
        i += 1 + l
        sauts += 1
        if sauts > 128:
            raise ValueError('nom trop long')


def question_dns(nom, type_, serveur, port=53, delai=3.0):
    """Liste des adresses (texte) du type demandé (1 = A, 28 = AAAA) ; lève en cas d'erreur."""
    ident = random.randrange(65536)
    q = struct.pack('!HHHHHH', ident, 0x0100, 1, 0, 0, 0) + _nom_fil(nom) + struct.pack('!HH', type_, 1)
    famille = socket.AF_INET6 if ':' in serveur else socket.AF_INET
    with socket.socket(famille, socket.SOCK_DGRAM) as s:
        s.settimeout(delai)
        s.sendto(q, (serveur, port))
        m, _ = s.recvfrom(4096)
    if len(m) < 12:
        raise ValueError('réponse trop courte')
    rid, drapeaux, qd, an, _, _ = struct.unpack('!HHHHHH', m[:12])
    if rid != ident or not drapeaux & 0x8000:
        raise ValueError('réponse inattendue')
    if drapeaux & 0x0200:
        raise ValueError('réponse tronquée (TC)')
    rcode = drapeaux & 0xF
    if rcode == 3:
        return []
    if rcode != 0:
        raise ValueError(f'erreur du serveur DNS (rcode {rcode})')
    i = 12
    for _ in range(qd):
        i = _sauter_nom(m, i) + 4
    adresses = []
    for _ in range(min(an, 64)):
        i = _sauter_nom(m, i)
        if i + 10 > len(m):
            raise ValueError('réponse tronquée')
        t, c, _, l = struct.unpack('!HHIH', m[i:i + 10])
        i += 10
        if i + l > len(m):
            raise ValueError('réponse tronquée')
        donnees = m[i:i + l]
        i += l
        if c == 1 and t == type_ == 1 and l == 4:
            adresses.append(socket.inet_ntop(socket.AF_INET, donnees))
        elif c == 1 and t == type_ == 28 and l == 16:
            adresses.append(socket.inet_ntop(socket.AF_INET6, donnees))
    return adresses


def resolveur_systeme():
    try:
        with open('/etc/resolv.conf', encoding='ascii', errors='replace') as f:
            for ligne in f:
                m = re.match(r'\s*nameserver\s+(\S+)', ligne)
                if m:
                    return m.group(1), 53
    except OSError:
        pass
    return '127.0.0.53', 53


# --- Ports, certificat, NTRIP ---------------------------------------------------------------------

def port_ouvert(hote, port, delai):
    try:
        with socket.create_connection((hote, port), timeout=delai):
            return True, ''
    except OSError as e:
        return False, e.strerror or str(e)


def certificat(hote, port, nom, ca, delai):
    """(ok, détail, jours restants ou None, émetteur)."""
    ctx = ssl.create_default_context(cafile=ca) if ca else ssl.create_default_context()
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    try:
        with socket.create_connection((hote, port), timeout=delai) as brut:
            with ctx.wrap_socket(brut, server_hostname=nom.rstrip('.')) as s:
                c = s.getpeercert()
    except ssl.SSLCertVerificationError as e:
        return False, f'refusé : {e.verify_message}', None, ''
    except (OSError, ssl.SSLError) as e:
        return False, f'pas de TLS : {e}', None, ''
    fin = datetime.datetime.fromtimestamp(ssl.cert_time_to_seconds(c['notAfter']), datetime.timezone.utc)
    jours = (fin - datetime.datetime.now(datetime.timezone.utc)).total_seconds() / 86400
    emetteur = ', '.join('='.join(x) for r in c.get('issuer', ()) for x in r)
    return True, f'valide jusqu\'au {fin:%d/%m/%Y}', jours, emetteur


def ntrip_repond(hote, port, nom, ca, delai):
    ctx = ssl.create_default_context(cafile=ca) if ca else ssl.create_default_context()
    try:
        with socket.create_connection((hote, port), timeout=delai) as brut:
            with ctx.wrap_socket(brut, server_hostname=nom.rstrip('.')) as s:
                s.sendall(f'GET / HTTP/1.1\r\nHost: {nom.rstrip(".")}\r\nNtrip-Version: Ntrip/2.0\r\n'
                          'User-Agent: NTRIP controle-mise-en-service\r\nConnection: close\r\n\r\n'.encode())
                debut = s.recv(64)
    except (OSError, ssl.SSLError) as e:
        return False, str(e)
    ligne = debut.split(b'\r\n', 1)[0].decode('latin-1')
    if ligne.startswith(('HTTP/1.', 'SOURCETABLE ', 'ICY ')):
        return True, ligne
    return False, f'réponse inattendue : {ligne[:40]!r}'


# --- Contrôles -------------------------------------------------------------------------------------

def controler(a):
    r = Resultat()
    # 1. Noms
    noms = [('NTRIP', a.nom_ntrip), ('API', a.nom_api)]
    for quoi, nom in noms:
        if not NOM_DNS.match(nom):
            r.noter(ECHEC, f'nom {quoi}', f'« {nom} » n\'est pas un nom DNS complet')
        elif NOMS_EXEMPLE.search(nom):
            r.noter(ECHEC, f'nom {quoi}', f'« {nom} » est un nom d\'exemple de la documentation : mettre le vrai nom')
        else:
            r.noter(OK, f'nom {quoi}', nom)
    if a.nom_ntrip.rstrip('.').lower() == a.nom_api.rstrip('.').lower():
        r.noter(ECHEC, 'noms distincts', 'le frontal aiguille par le nom : NTRIP et API doivent différer')
    # 2. Adresses selon le cas
    c = classe_adresse(a.ip_publique)
    if c == 'publique':
        r.noter(OK, 'adresse publique', a.ip_publique)
    elif c == 'cgnat':
        r.noter(ECHEC, 'adresse publique', f'{a.ip_publique} est partagée par l\'opérateur (CGNAT, 100.64/10) : '
                'aucune redirection de port possible ; demander une adresse IPv4 dédiée')
    else:
        r.noter(ECHEC, 'adresse publique', f'{a.ip_publique} n\'est pas une adresse publique ({c})')
    if a.cas == 'maison':
        cl = classe_adresse(a.ip_locale or '')
        if cl == 'privee':
            r.noter(OK, 'adresse locale de la machine', f'{a.ip_locale} (réservation DHCP sur la box conseillée)')
        else:
            r.noter(ECHEC, 'adresse locale de la machine', f'« {a.ip_locale} » : adresse privée du réseau local attendue')
        r.noter(A_VERIFIER, 'adresse de la box fixe', 'une adresse qui change casse le nom DNS : '
                'adresse fixe chez l\'opérateur, ou mise à jour du nom (hors de ce contrôle)')
    else:
        r.noter(A_VERIFIER, 'adresse fixe', 'confirmer chez l\'hébergeur que l\'adresse est fixe (pas d\'adresse '
                'qui change au redémarrage)')
    # 3. DNS
    serveur, port_dns = a.resolveur
    for quoi, nom in noms:
        try:
            v4 = question_dns(nom, 1, serveur, port_dns, a.delai)
        except (OSError, ValueError) as e:
            r.noter(ECHEC, f'DNS {quoi}', f'{nom} : lecture impossible ({e})')
            continue
        if v4 == [a.ip_publique]:
            r.noter(OK, f'DNS {quoi}', f'{nom} → {a.ip_publique}')
        elif not v4:
            r.noter(ECHEC, f'DNS {quoi}', f'{nom} : aucun enregistrement A (à créer chez le registraire '
                    f'ou l\'hébergeur du nom, vers {a.ip_publique})')
        else:
            r.noter(ECHEC, f'DNS {quoi}', f'{nom} → {", ".join(v4)} ; attendu {a.ip_publique} seul')
        try:
            v6 = question_dns(nom, 28, serveur, port_dns, a.delai)
        except (OSError, ValueError):
            v6 = []
        if v6:
            r.noter(A_VERIFIER, f'DNS {quoi} (IPv6)', f'{nom} a aussi {", ".join(v6)} : ce doit être la même '
                    'machine, sinon retirer l\'enregistrement AAAA')
    # 4. Ports
    cible = a.joindre or a.ip_publique
    lieux = [('adresse publique', cible)]
    if a.cas == 'maison' and a.ip_locale and a.joindre is None:
        lieux.append(('adresse locale', a.ip_locale))
    passage = 'le pare-feu de l\'hébergeur' if a.cas in ('vps', 'dedie') else 'le routeur (redirection de port)'
    for port, role in ((a.port_http, 'défi ACME'), (a.port_tls, 'NTRIP TLS et API')):
        for lieu, hote in lieux:
            ouvert, err = port_ouvert(hote, port, a.delai)
            quoi = f'port {port} ({role}), {lieu}'
            if not ouvert:
                r.noter(ECHEC, quoi, f'{hote}:{port} fermé ({err})')
            elif a.depuis == 'exterieur' or lieu == 'adresse locale':
                r.noter(OK, quoi, f'{hote}:{port} ouvert')
            else:
                r.noter(A_VERIFIER, quoi, f'ouvert vu d\'ici, sans traverser {passage} : refaire ce '
                        'contrôle depuis l\'extérieur (--depuis exterieur, par exemple un téléphone en 4G '
                        'qui partage sa connexion)')
    # 5. Certificat
    for quoi, nom in noms:
        ok, detail, jours, emetteur = certificat(cible, a.port_tls, nom, a.ca, a.delai)
        if not ok:
            r.noter(ECHEC, f'certificat {quoi}', f'{nom} : {detail}')
        elif 'staging' in emetteur.lower() or '(STAGING)' in emetteur:
            r.noter(ECHEC, f'certificat {quoi}', f'{nom} : certificat d\'essai (ACME de préproduction), '
                    'pas reconnu par les rovers')
        elif jours is not None and jours < RENOUVELLEMENT_J:
            r.noter(A_VERIFIER, f'certificat {quoi}', f'{nom} : {detail}, moins de {RENOUVELLEMENT_J} jours '
                    '(le renouvellement automatique doit passer)')
        else:
            r.noter(OK, f'certificat {quoi}', f'{nom} : {detail}')
    # 6. NTRIP
    ok, detail = ntrip_repond(cible, a.port_tls, a.nom_ntrip, a.ca, a.delai)
    r.noter(OK if ok else ECHEC, 'caster NTRIP en TLS', detail)
    return r


def adresse_port(texte):
    """« IP », « IPv4:PORT » ou « [IPv6]:PORT » ; port 53 par défaut."""
    m = re.match(r'^\[([^\]]+)\](?::(\d{1,5}))?$', texte)
    if m:
        hote, port = m.group(1), int(m.group(2) or 53)
    elif texte.count(':') == 1:
        hote, _, p = texte.partition(':')
        port = int(p) if p.isdigit() and len(p) <= 5 else 0
    else:
        hote, port = texte, 53
    if not 0 < port < 65536 or classe_adresse(hote) == 'invalide':
        raise argparse.ArgumentTypeError('IP[:PORT] attendu')
    return hote, port


def analyser(argv):
    p = argparse.ArgumentParser(description='Contrôle à blanc de la mise en service des casters publics '
                                '(ne change rien).')
    p.add_argument('--cas', choices=CAS, required=True,
                   help='vps : serveur loué chez un hébergeur ; dedie : serveur dédié ; '
                        'maison : machine à la maison derrière un routeur (Raspberry Pi ou PC)')
    p.add_argument('--nom-ntrip', required=True)
    p.add_argument('--nom-api', required=True)
    p.add_argument('--ip-publique', required=True)
    p.add_argument('--ip-locale', help='cas maison : adresse de la machine sur le réseau local')
    p.add_argument('--depuis', choices=('serveur', 'exterieur'), default='serveur')
    p.add_argument('--resolveur', type=adresse_port, default=None)
    p.add_argument('--joindre', help='adresse à joindre pour les ports et le certificat (essais)')
    p.add_argument('--port-http', type=int, default=80)
    p.add_argument('--port-tls', type=int, default=443)
    p.add_argument('--ca', help='magasin de confiance (PEM) à la place de celui du système')
    p.add_argument('--delai', type=float, default=5.0)
    p.add_argument('--json', action='store_true')
    a = p.parse_args(argv)
    if a.cas == 'maison' and not a.ip_locale:
        p.error('--cas maison demande --ip-locale (adresse de la machine sur le réseau local)')
    if a.cas != 'maison' and a.ip_locale:
        p.error('--ip-locale ne sert qu\'au cas maison')
    for port in (a.port_http, a.port_tls):
        if not 0 < port < 65536:
            p.error('port hors bornes')
    if a.resolveur is None:
        a.resolveur = resolveur_systeme()
    return a


def afficher(r, en_json):
    if en_json:
        print(json.dumps([{'etat': e, 'controle': q, 'detail': d} for e, q, d in r.lignes], ensure_ascii=False))
        return
    for e, q, d in r.lignes:
        print(f'{e:11} {q}' + (f' : {d}' if d else ''))
    n = len(r.echecs())
    print(f'\n{len(r.lignes)} contrôle(s), {n} échec(s), '
          f'{sum(1 for l in r.lignes if l[0] == A_VERIFIER)} à vérifier. Rien n\'a été changé.')


def main(argv=None):
    a = analyser(sys.argv[1:] if argv is None else argv)
    r = controler(a)
    afficher(r, a.json)
    return 1 if r.echecs() else 0


if __name__ == '__main__':
    sys.exit(main())
