# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Règle de comparaison de l'écart voulu « conservation » (audit de conservation, écarts G1 et G2 ;
décisions D1 et D3 du propriétaire du 08/12/2026).

Le hub C purge, au plafond de 182 jours (jamais 183), sept sortes de lignes que le hub Rust garde
sans fin : adresses de connexion (`login_seen`), sessions du navigateur (`user_sessions`), blocages
levés ou échus (`ip_blocks`), appareils Décipède vus (`decipede_seen`), demandes d'appairage closes
ou échues (`pairing_requests`), journal de modération (`moderation_log`), alertes jamais résolues
(`alerts`). Le hub Rust n'est pas modifié.

Dans le banc, la purge du hub C passe au démarrage (mh-poller) : ce que le Rust garde et que le C
devait effacer est retiré du côté Rust SEULEMENT, puis tout est comparé strictement. Le calcul est
écrit ici, à part du C (dates lues en Python, conditions recopiées de l'audit, pas du code C) :
une ligne que le C aurait dû effacer et qu'il garde fait toujours un écart ; une ligne que le C
efface à tort aussi.

Contrôlé par banc/essai_conservation_banc.py (make banc-controle).
"""
import datetime

PLAFOND_JOURS = 182
TABLES = ('login_seen', 'user_sessions', 'ip_blocks', 'decipede_seen', 'pairing_requests', 'moderation_log',
          'alerts')
CLOSES = ('done', 'refused', 'expired', 'cancelled')


def date(v):
    """Horodatage d'une ligne (texte ISO 8601 de PostgreSQL ou de l'API), ou None."""
    if not isinstance(v, str) or not v:
        return None
    s = v.strip().replace(' ', 'T', 1)
    if s.endswith('Z'):
        s = s[:-1] + '+00:00'
    # PostgreSQL : « +00 » au lieu de « +00:00 » ; fractions de 1 à 9 chiffres.
    if len(s) >= 3 and s[-3] in '+-' and s[-2:].isdigit():
        s += ':00'
    if '.' in s:
        tete, reste = s.split('.', 1)
        i = 0
        while i < len(reste) and reste[i].isdigit():
            i += 1
        frac = (reste[:i] + '000000')[:6]
        s = f'{tete}.{frac}{reste[i:]}'
    d = datetime.datetime.fromisoformat(s)
    if d.tzinfo is None:
        raise ValueError(f'horodatage sans fuseau : {v!r}')
    return d


def limite(maintenant, jours=PLAFOND_JOURS):
    return maintenant - datetime.timedelta(days=jours)


def avant(v, borne):
    d = date(v)
    return d is not None and d < borne


def a_effacer(table, ligne, maintenant, jours=PLAFOND_JOURS):
    """Vrai si la purge du hub C doit avoir effacé cette ligne (`ligne` : colonnes de la table)."""
    b = limite(maintenant, jours)
    g = ligne.get
    if table == 'login_seen':
        return avant(g('last_seen'), b)
    if table == 'user_sessions':
        return avant(g('last_seen'), b) or avant(g('revoked_at'), b)
    if table == 'ip_blocks':
        if g('lifted_at') is not None:
            return avant(g('lifted_at'), b)
        return avant(g('expires_at'), b)
    if table == 'decipede_seen':
        return avant(g('last_seen_at'), b)
    if table == 'pairing_requests':
        return (g('state') in CLOSES and avant(g('updated_at'), b)) or avant(g('expires_at'), b)
    if table == 'moderation_log':
        return avant(g('at'), b)
    if table == 'alerts':
        return g('resolved_at') is None and avant(g('opened_at'), b)
    return False


def lignes(table, bruts, maintenant):
    """Lignes d'une table du hub Rust, sans celles que le C devait effacer."""
    if table not in TABLES:
        return bruts
    return [r for r in bruts if not a_effacer(table, r, maintenant)]


def est_alerte(o):
    return isinstance(o, dict) and 'key' in o and 'opened_at' in o and 'resolved_at' in o


def alertes(brut, maintenant):
    """Alertes que le C devait effacer, trouvées dans le corps JSON `brut` d'une réponse du hub
    Rust (telle que reçue, dates lisibles), dans l'ordre où elles y sont."""
    out = []
    if isinstance(brut, list):
        for x in brut:
            if est_alerte(x) and a_effacer('alerts', x, maintenant):
                out.append(x)
            else:
                out += alertes(x, maintenant)
    elif isinstance(brut, dict):
        for x in brut.values():
            out += alertes(x, maintenant)
    return out


def retirer(norme, cibles):
    """`norme` (corps tel que le banc le compare) sans une occurrence de chaque objet de `cibles`
    (les mêmes alertes, sous la même forme), cherchées dans toutes ses listes."""
    reste = list(cibles)

    def f(v):
        if isinstance(v, list):
            out = []
            for x in v:
                if x in reste:
                    reste.remove(x)
                else:
                    out.append(f(x))
            return out
        if isinstance(v, dict):
            return {k: f(x) for k, x in v.items()}
        return v
    return f(norme), reste
