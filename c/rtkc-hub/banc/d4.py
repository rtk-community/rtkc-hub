# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Écart voulu entre le hub Rust et le hub C : identifiants dans les alertes (audit de
conservation, décision D4 du propriétaire du 08/12/2026).

Le hub Rust écrit dans ses alertes l'adresse IP entière, le nom du compte et le texte tapé dans le
champ « identifiant ». Le hub C écrit l'adresse abrégée (« 198.51.100.x », « 2001:db8:1234::x »),
« compte n° N » et « compte inconnu ». Le banc ne masque pas ces champs : il réécrit ici ce que le
Rust a écrit selon la règle D4, par un calcul indépendant de celui du C (module `ipaddress` de
Python, numéros lus dans la table `users` du hub Rust), puis exige l'égalité stricte avec le C.
Une adresse mal abrégée, un mauvais numéro de compte, un nom qui reste : écart.

Rien d'autre n'est réécrit : tout texte qui ne suit pas exactement une des formes ci-dessous reste
tel quel et se compare au C comme avant.
"""
import ipaddress
import re

ILLISIBLE = 'adresse illisible'


def abreger(texte):
    """Adresse abrégée de D4 : dernier octet d'une IPv4 remplacé par « x » ; d'une IPv6, seuls
    les 48 premiers bits restent ; une IPv4 projetée (« ::ffff:a.b.c.d ») est une IPv4."""
    try:
        ip = ipaddress.ip_address(texte.strip())
    except ValueError:
        return ILLISIBLE
    if ip.version == 6 and ip.ipv4_mapped is not None:
        ip = ip.ipv4_mapped
    if ip.version == 4:
        o = ip.packed
        return f'{o[0]}.{o[1]}.{o[2]}.x'
    o = ip.packed
    return '%x:%x:%x::x' % (o[0] << 8 | o[1], o[2] << 8 | o[3], o[4] << 8 | o[5])


# Une adresse telle que le Rust l'écrit (IpAddr::fmt) : chiffres, lettres hexadécimales, « . », « : ».
IP = r'[0-9A-Fa-f:.]+'


# Mots qui annoncent une des formes réécrites : évite de lire la table des comptes pour rien.
MOTS = ("Rafale d'échecs", 'Identifiant piège', 'adresse jamais vue', 'compte administrateur',
        'rôle administrateur', 'Mot de passe du compte', 'Appareil suspect', 'Balayage de ports',
        'Station «', 'hors tunnel', 'alignée sur le réseau par', 'connexion:', 'leurre:', 'admin-nouvelle-adresse:', 'pare-feu:')


def concerne(texte):
    return any(m in texte for m in MOTS)


# Avec HUB_AUTH=off, l'auteur d'une action est le compte fictif « développement », numéro 0.
SANS_CONNEXION = 'développement'


class Regle:
    """Réécriture D4 d'un hub Rust. `comptes` : {nom du compte humain: numéro}, lu dans sa base."""

    def __init__(self, comptes):
        self.comptes = dict(comptes)

    def numero(self, nom):
        n = self.comptes.get(nom)
        if n is None and nom == SANS_CONNEXION:
            n = 0
        return f'n° {n}' if n is not None else None

    def compte(self, nom):
        """« compte n° N », ou « compte inconnu » (le texte tapé n'est le nom d'aucun compte)."""
        n = self.numero(nom)
        return f'compte {n}' if n else 'compte inconnu'

    def cle(self, k):
        """Clé d'une alerte (sans ou avec le préfixe « securite: »)."""
        if not isinstance(k, str):
            return k
        m = re.fullmatch(rf'((?:securite:)?connexion:ip:)({IP})', k)
        if m:
            return m.group(1) + abreger(m.group(2))
        m = re.fullmatch(r'((?:securite:)?connexion:compte:)(.*)', k, re.S)
        if m:
            n = self.comptes.get(m.group(2))
            return m.group(1) + (str(n) if n is not None else 'inconnu')
        m = re.fullmatch(rf'((?:securite:)?leurre:)({IP})', k)
        if m:
            return m.group(1) + abreger(m.group(2))
        m = re.fullmatch(rf'((?:securite:)?admin-nouvelle-adresse:\d+:)({IP})', k)
        if m:
            # Le C ajoute l'instant (millisecondes) pour garder une alerte par adresse nouvelle :
            # « :0 » ici, et la règle des clés qui portent l'heure masque les deux côtés.
            return m.group(1) + abreger(m.group(2)) + ':0'
        m = re.fullmatch(rf'((?:securite:)?pare-feu:[a-z]+:)({IP})(:\d{{10}})', k)
        if m:
            return m.group(1) + abreger(m.group(2)) + m.group(3)
        return k

    def message(self, t):
        """Message d'une alerte (ou tout texte qui en reprend un : réponse de l'API, courriel)."""
        if not isinstance(t, str):
            return t
        a = lambda m, i: abreger(m.group(i))  # noqa: E731
        t = re.sub(rf'(Rafale d\'échecs de connexion \(adresse )({IP})\)',
                   lambda m: m.group(1) + a(m, 2) + ')', t)
        t = re.sub(rf'(Rafale d\'échecs de connexion \()compte « (.*?) »(, dernière adresse )({IP})\)',
                   lambda m: m.group(1) + self.compte(m.group(2)) + m.group(3) + a(m, 4) + ')', t, flags=re.S)
        t = re.sub(rf'(Identifiant piège « [^»]* » essayé depuis )({IP})\. ',
                   lambda m: m.group(1) + a(m, 2) + '. ', t)
        t = re.sub(rf'(Connexion de l\'administrateur )« (.*?) »( depuis une adresse jamais vue : )({IP})\. ',
                   lambda m: m.group(1) + (self.numero(m.group(2)) or '« ? »') + m.group(3) + a(m, 4) + '. ',
                   t, flags=re.S)
        t = re.sub(r'(Nouveau compte administrateur )« (.*?) », créé par « (.*?) »\.(?= Cause probable : |$)',
                   lambda m: m.group(1) + (self.numero(m.group(2)) or '« ? »') + ', créé par le compte ' +
                   (self.numero(m.group(3)) or '« ? »') + '.', t, flags=re.S)
        t = re.sub(r'(Le compte n° \d+ reçoit le rôle administrateur, par )« (.*?) »\.(?= Cause probable : |$)',
                   lambda m: m.group(1) + 'le compte ' + (self.numero(m.group(2)) or '« ? »') + '.', t, flags=re.S)
        t = re.sub(rf'(Mot de passe du compte )« (.*?) »( réinitialisé par le lien envoyé par courriel, depuis )({IP}) ; ',
                   lambda m: m.group(1) + (self.numero(m.group(2)) or '« ? »') + m.group(3) + a(m, 4) + ' ; ',
                   t, flags=re.S)
        t = re.sub(r'(Mot de passe du compte )« (.*?) »( réinitialisé sur la machine du hub )',
                   lambda m: m.group(1) + (self.numero(m.group(2)) or '« ? »') + m.group(3), t, flags=re.S)
        t = re.sub(rf'(Appareil suspect sur le réseau local : )({IP})( a tenté )',
                   lambda m: m.group(1) + a(m, 2) + m.group(3), t)
        t = re.sub(rf'(Que faire : identifiez l\'appareil )({IP})( \(liste des appareils de la box\))',
                   lambda m: m.group(1) + a(m, 2) + m.group(3), t)
        t = re.sub(rf'(Balayage de ports depuis )({IP})( : ports )',
                   lambda m: m.group(1) + a(m, 2) + m.group(3), t)
        t = re.sub(rf'^((?:alerte close : )?(?:demande d\'appairage|validée automatiquement) : Station « .*? » \()({IP})\)',
                   lambda m: m.group(1) + a(m, 2) + ')', t, flags=re.S)
        t = re.sub(rf'^((?:alerte close : )?source refusée hors tunnel depuis )(.*)$',
                   lambda m: m.group(1) + abreger(m.group(2)), t, flags=re.S)
        t = re.sub(r'^((?:alerte close : )?référence alignée sur le réseau par )(.*?)(?= : E [+-])',
                   lambda m: m.group(1) + 'le compte ' + (self.numero(m.group(2)) or '« ? »'), t, flags=re.S)
        return t

    def ligne_alerte(self, r):
        """Ligne de la table `alerts` (dictionnaire) réécrite sur place."""
        if 'key' in r:
            r['key'] = self.cle(r['key'])
        if 'message' in r:
            r['message'] = self.message(r['message'])
        return r

    def ligne_evenement(self, r):
        """Ligne de la table `station_events` : son message reprend celui d'une alerte (ouverte,
        ou close : « alerte close : … ») ; `data.alert` reprend sa clé."""
        if 'message' in r:
            r['message'] = self.message(r['message'])
        if isinstance(r.get('data'), dict) and isinstance(r['data'].get('alert'), str):
            r['data']['alert'] = self.cle(r['data']['alert'])
        return r

    def json(self, v):
        """Valeur JSON (réponse de l'API, événement notifié) : chaque objet qui porte une alerte
        (« key » et « message ») est réécrit ; les autres textes ne sont pas touchés."""
        if isinstance(v, list):
            return [self.json(x) for x in v]
        if isinstance(v, dict):
            d = {k: self.json(x) for k, x in v.items()}
            if isinstance(d.get('message'), str):
                d['message'] = self.message(d['message'])
                if isinstance(d.get('key'), str):
                    d['key'] = self.cle(d['key'])
            return d
        return v
