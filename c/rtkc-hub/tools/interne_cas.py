#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Cas fabriqués de l'IA interne du hub : réglage, et contrôle d'un fichier de cas.
Protocole : docs/hub-c/ia-interne-protocole.md (format § 4, indices § 5, comptes § 7, alertes en annexe).

    ************************************************************************************
    AUTEUR DES CAS D'ÉPREUVE : NE LISEZ PAS LA SUITE DE CE FICHIER. Elle montre comment nous
    imaginons chaque cause. Vous pouvez LANCER ce programme sur votre fichier sans l'ouvrir :
        python3 -I tools/interne_cas.py --verifier MON_FICHIER.json --epreuve
    ************************************************************************************

    python3 -I tools/interne_cas.py --ecrire      refait tests/donnees/interne_cas_reglage.json
    python3 -I tools/interne_cas.py --verifier    ce fichier est à jour et tient le format
    python3 -I tools/interne_cas.py --graine N --sortie FICHIER    autres cas de réglage

Rien ici n'est l'IA : aucune règle qui irait des indices à une cause. Chaque scénario part de ce
qui s'est vraiment passé, puis écrit À LA MAIN les alertes, les mesures et l'état attendu de chaque
indice. Le contrôle recalcule ensuite les états depuis les mesures, avec les définitions du § 5 :
deux écritures séparées, qui doivent dire la même chose.

Même graine, même fichier à l'octet près, quelle que soit la version de Python : tirages faits ici
(splitmix64, entiers seulement), aucun nombre à virgule, aucune horloge, aucun réseau. Bases,
adresses et serveurs sont inventés (adresses réservées aux documentations, RFC 5737 et RFC 3849).
"""
import argparse
import json
import re
import sys
from pathlib import Path

FICHIER = Path(__file__).resolve().parents[1] / 'tests' / 'donnees' / 'interne_cas_reglage.json'
GRAINE = 20261227
FORMAT = 1
M64 = (1 << 64) - 1
JOUR = 86400

# ------------------------------------------------------------------ vocabulaire du format (§ 3 à 5)

CAUSES = ('hub_redemarre', 'caster_non_joint', 'service_hub', 'panne_groupe', 'station_coupee', 'sortie_ntrip',
          'recepteur_cable', 'liaison_instable', 'antenne_signal', 'position', 'horloge', 'corrections_calculees')
GENRES = ('cause', 'melange', 'indecidable', 'hors_table', 'sans_alerte', 'sans_panne')
CERTITUDES = ('tres_probable', 'possible', 'aucune')
PRECISIONS = (None, 'station_redemarree', 'reseau_ou_logiciel')
MENTIONS = (None, 'cause_commune_possible')
NIVEAUX = ('info', 'warning', 'critical')
ETATS = ('oui', 'non', 'inconnu')
RECEPTIONS = ('ok', 'fige', 'silence', 'pertes', 'retard', 'irregulier', 'degrade', 'invalide', 'inconnu', 'mesure',
              'attente', 'horloge')
ETATS_BASE = ('validation', 'active', 'degraded', 'quarantine', 'archived')
SUIVIES = ('active', 'degraded', 'quarantine')
INDICES_HUB = ('hub_demarre_recemment', 'caster_injoignable', 'qc_recoit_encore', 'machine_en_alerte',
               'horloge_hub_fausse', 'panne_de_groupe', 'corrections_en_alerte', 'surveillance_allumee')
INDICES_BASE = ('source_branchee', 'reception_saine', 'telemetrie_fraiche', 'recepteur_parle', 'sortie_branchee',
                'reconnexions_nombreuses', 'latence_haute', 'trames_abimees', 'epoques_manquantes',
                'satellites_en_baisse', 'position_ecartee', 'position_declaree_ecartee', 'date_hors_tolerance',
                'changee_par_une_personne', 'station_redemarree')
# Mesures : nom et type (entier, vrai/faux, ou liste de mots) ; toutes peuvent être null (« pas de mesure »).
MESURES_HUB = {'demarre_s': int, 'qc_s': int, 'agent_s': int, 'horloge_ok': bool, 'decalage_commun': bool,
               'surveillance': bool, 'ssr_suivi': bool}
MESURES_BASE = {'etat': ETATS_BASE, 'vue_s': int, 'source_ouverte': bool, 'connexions_1h': int, 'reception': RECEPTIONS,
                'reception_s': int, 'decalage_ms': int, 'telemetrie_s': int, 'octet_s': int, 'sortie': bool,
                'marche_s': int, 'latence_ms': int, 'latence_24h_ms': int, 'crc_pm': int, 'trous_pm': int,
                'sats': int, 'sats_24h': int, 'solutions': int, 'ecart_h_mm': int, 'ecart_v_mm': int, 'part_pm': int,
                'ecart_1005_mm': int, 'changee_s': int, 'coupure_debut_s': int, 'coupure_fin_s': int}
# Nombres de cas demandés (§ 6) : par cause, et par genre.
MIN_CAUSE, MIN_SANS_PANNE, MIN_HORS_TABLE, MIN_MELANGE, MIN_INDECIDABLE = 14, 42, 10, 14, 10
# Cas sans panne qui ont une alerte encore ouverte ; situations différentes par cause, et sans panne (§ 6).
MIN_OUVERTE_SANS_PANNE, MIN_SITUATIONS = 14, 4
# Dossiers ouverts montrés au plus pour une même famille d'alertes ; le reste est dit en nombre.
MAX_AFFICHES = 20

# Les alertes que le hub ouvre : l'annexe du protocole, contrôlée contre elle et contre src/ par l'essai.
# Famille | clé (« * » : ce qui change) | niveaux | source | vie : « journal » (ouverte et fermée aussitôt) ou
# « reste » (le hub ne la ferme jamais de lui-même) ; rien : elle se ferme quand le fait cesse.
ALERTES = '''
muette | base:silent:* | critical | base
muette | regle:muette:* | warning | base
muette | qc:unreachable:* | critical | qc
muette | watch:silent:* | critical info | surveillance
muette | fleet:hub.silent | critical | agents
muette | bases:silence | critical | caster
caster | caster:down | critical | caster
caster | caster:fichier_refuse | critical | caster
caster | caster:taille_fichiers | warning | caster
caster | caster:lot_incomplet | critical | caster
flux | qc:latency:* | warning | qc
flux | watch:network:* | warning info | surveillance
flux | base:unstable:* | critical | base
flux | fleet:flux.* | critical warning | agents
materiel | qc:crc:* | warning | qc
materiel | qc:score:* | warning | qc
materiel | qc:duplicate:* | warning | qc
materiel | watch:equipment:* | warning info | surveillance
materiel | osnma:* | critical warning | osnma
materiel | station:recording:* | warning | station
materiel | receiver:update:* | warning | récepteurs
materiel | receiver:update-stalled:* | warning | récepteurs
materiel | decipede:pps:* | warning | decipede
materiel | fleet:materiel.* | warning info | agents
materiel | fleet:signal.* | warning info | agents
position | watch:moved:* | critical warning | surveillance
position | watch:declared:* | info | surveillance
position | watch:action:* | warning info | surveillance | reste
position | ppp:offset:* | warning | ppp
position | rtk:motion:* | critical warning | gnss-ppp
position | hybrid:inconsistent:* | warning | gnss-ppp
position | qc:position:* | warning | qc
position | near:antennes | warning | watch
position | fleet:position | critical | agents
position | decipede:tilt:* | warning | decipede | reste
position | bench:spread:* | warning | banc
position | adoption:* | warning | adoption
position | base:state:* | info | base | journal
position | network:adopt:* | info | réseau | journal
serveur | hub:qc_stalled | critical | hub
serveur | hub:transform_stalled | warning | hub
serveur | hub:poller | critical | hub
serveur | hub:archives | critical | hub
serveur | host:agent | warning | serveur
serveur | host:disk | warning | serveur
serveur | host:reserve:* | critical | serveur
serveur | host:disk_missing:* | critical | serveur
serveur | host:archive_days:* | warning | serveur
serveur | host:mem | warning | serveur
serveur | host:temp | critical | serveur
serveur | host:throttled | critical | serveur
serveur | host:container:* | critical | serveur
serveur | host:storage:* | critical warning | serveur
serveur | host:backup:offsite | warning | serveur
serveur | frontal:down | warning | frontal
serveur | frontal:cert:* | critical warning | frontal
serveur | dns-repartition:* | critical warning | dns_repartition
corrections | ssr:source:* | warning | ssr
corrections | ssr:failover:* | warning | ssr
corrections | ssr:publish | warning | ssr
corrections | ssr:crs:* | warning | ssr
corrections | ginan:silent | warning | ginan
corrections | ppp:silent:* | warning | ppp
corrections | transform:* | warning | relais
corrections | service:probe:* | critical warning | service
corrections | vbs:probe:silent:* | warning | vbs
demandes | pairing:* | warning | pairing
demandes | pairing-auto:* | warning | pairing
demandes | base:register:* | warning | inscription | reste
demandes | survey-request:* | warning | station
demandes | update-offer:* | info | maj
demandes | agent:proposal:* | info | ia
demandes | vpn:outside:* | warning | vpn
demandes | privacy:rovers | warning | vie privée
securite | securite:connexion:ip:* | warning | securite | reste
securite | securite:connexion:compte:* | warning | securite | reste
securite | securite:leurre:* | critical | securite | reste
securite | securite:pare-feu:* | critical warning | securite | reste
securite | securite:admin-nouvelle-adresse:* | warning | securite | reste
securite | securite:admin:* | warning | securite | reste
securite | securite:version-station:* | warning | securite | reste
securite | securite:pair-wireguard:* | warning | securite | reste
securite | securite:reinitialisation:* | warning | securite | reste
securite | securite:reinitialisation-locale:* | warning | securite | reste
securite | securite:demarrage:courriel-* | warning | securite
securite | securite:demarrage:* | critical | securite | reste
'''
ALERTES = {x[1]: {'famille': x[0], 'niveaux': tuple(x[2].split()), 'source': x[3], 'vie': x[4] if len(x) > 4 else ''}
           for x in (tuple(m.strip() for m in ligne.split('|')) for ligne in ALERTES.strip().splitlines())}
# Champs de `donnees` que le hub remplit (§ 4) ; il n'en met pas pour les autres clés. `_pm` : en millièmes.
SURVEILLANCE = ('confidence_pm', 'notify_owner', 'owner_id', 'verdict')
DONNEES = {
    'watch:': SURVEILLANCE, 'fleet:': ('family', 'count', 'total', 'mountpoints', 'sources'),
    'qc:score:': ('bandes_pm', 'completude_pm', 'disponibilite_pm', 'latence_pm', 'position_pm', 'satellites_pm'),
    'qc:unreachable:': ('host', 'port'), 'qc:duplicate:': ('other', 'common', 'equal'),
    'ppp:offset:': ('de_pm', 'dn_pm', 'du_pm', 'sigma_enu_pm', 'frame_hint'),
    'rtk:motion:': ('culprit', 'jump_enu_m_pm', 'link'),
    'hybrid:inconsistent:': ('rtk_reference', 'score_pm', 'threshold_pm'),
    'frontal:cert:': ('name', 'not_after_unix', 'issuer'), 'osnma:': ('reason', 'osnma'),
    'service:probe:': ('probe', 'mountpoint', 'public_path', 'endpoint', 'reasons'),
    'receiver:update-stalled:': ('receiver_update_id',), 'receiver:update:': ('receiver_update_id', 'state'),
    'pairing-auto:': ('id', 'mountpoint'), 'pairing:': ('id',), 'agent:proposal:': ('proposal', 'kind')}


def forme(cle):
    """La ligne de l'annexe qui décrit cette clé (la plus précise), ou None : une sorte d'alerte inconnue."""
    trouvees = [f for f in ALERTES if cle == f or (f.endswith('*') and cle.startswith(f[:-1]) and len(cle) >= len(f))]
    return max(trouvees, key=len, default=None)


def famille(cle):
    f = forme(cle)
    return ALERTES[f]['famille'] if f else 'autre'


# ------------------------------------------------------------------ définitions des indices (§ 5)

def trois(v):
    return 'inconnu' if v is None else 'oui' if v else 'non'


def ouvertes(cas, *debuts):
    return [x for x in cas['alertes'] if x['fermee_s'] is None and x['cle'].startswith(debuts)]


def etats_base(m):
    """État de chaque indice d'une base, d'après ses mesures."""
    frais = m['reception_s'] is not None and m['reception_s'] < 25
    recu = None
    if frais and m['reception'] in ('ok', 'irregulier'):
        recu = True
    elif frais and m['reception'] in ('fige', 'silence', 'pertes', 'retard', 'degrade', 'invalide'):
        recu = False
    t = m['telemetrie_s']
    tele = None if t is None else t < 180
    if tele and m['source_ouverte'] is False and m['vue_s'] is not None and t >= m['vue_s']:
        tele = None    # partie avant la coupure : elle ne dit rien de l'état présent
    lat, usuelle = m['latence_ms'], m['latence_24h_ms']
    sats, usuels = m['sats'], m['sats_24h']
    pos = None
    if m['solutions'] is not None and m['solutions'] >= 3:
        loin = abs(m['ecart_h_mm']) > 50 or abs(m['ecart_v_mm']) > 50
        if loin == (m['part_pm'] >= 800):
            pos = loin
    d = m['decalage_ms']
    return {
        'source_branchee': trois(m['source_ouverte']),
        'reception_saine': trois(recu),
        'telemetrie_fraiche': trois(tele),
        'recepteur_parle': trois(m['octet_s'] < 30 if tele and m['octet_s'] is not None else None),
        'sortie_branchee': trois(m['sortie'] if tele else None),
        'reconnexions_nombreuses': trois(None if m['connexions_1h'] is None else m['connexions_1h'] >= 4),
        'latence_haute': trois(None if lat is None else lat > 2000 or
                               (usuelle is not None and usuelle > 0 and lat > 3 * usuelle and lat > 500)),
        'trames_abimees': trois(None if m['crc_pm'] is None else m['crc_pm'] >= 10),
        'epoques_manquantes': trois(None if m['trous_pm'] is None else m['trous_pm'] >= 200),
        'satellites_en_baisse': trois(None if sats is None or usuels is None or usuels < 8 else 10 * sats < 6 * usuels),
        'position_ecartee': trois(pos),
        'position_declaree_ecartee': trois(None if m['ecart_1005_mm'] is None else m['ecart_1005_mm'] > 500),
        'date_hors_tolerance': trois(None if not frais or d is None else d < -1500 or d > 3000),
        'changee_par_une_personne': trois(m['changee_s'] is not None and m['changee_s'] < JOUR),
        'station_redemarree': trois(None if not tele or m['marche_s'] is None or m['coupure_debut_s'] is None
                                    else m['marche_s'] < m['coupure_debut_s']),
    }


def tombees_ensemble(cas):
    """Plus grand nombre de bases suivies dont la source a disparu dans les mêmes 10 minutes."""
    ages = sorted(g['mesures']['vue_s'] for g in cas['bases'] for _ in g['noms'] if g['mesures']['etat'] in SUIVIES
                  and g['mesures']['source_ouverte'] is False and g['mesures']['vue_s'] is not None)
    return max((sum(1 for y in ages if x <= y <= x + 600) for x in ages), default=0)


def horloge_fausse(synchro, commun):
    """Deux sources : la machine se dit synchronisée (ou pas), les bases sont toutes décalées pareil (ou
    pas). « Pas synchronisée » ne veut pas dire « fausse », et deux sources qui se contredisent ne disent rien."""
    if commun:
        return None if synchro else True
    if synchro:
        return False
    return False if commun is False and synchro is None else None


def etats_hub(cas):
    """État de chaque indice du hub."""
    h = cas['hub']
    caster = bool(ouvertes(cas, 'caster:down'))
    k, n = tombees_ensemble(cas), cas['reseau']['bases_suivies']
    machine = [x for x in ouvertes(cas, 'host:', 'hub:', 'frontal:')
               if x['cle'] not in ('host:agent', 'host:backup:offsite')]
    suivie = h['agent_s'] is not None and h['agent_s'] < 600
    corr = ouvertes(cas, 'ssr:', 'ginan:', 'ppp:silent:')
    return {
        'hub_demarre_recemment': trois(None if h['demarre_s'] is None else h['demarre_s'] < 600),
        'caster_injoignable': trois(caster),
        'qc_recoit_encore': trois(None if h['qc_s'] is None else h['qc_s'] < 25),
        'machine_en_alerte': trois(True if machine else False if suivie else None),
        'horloge_hub_fausse': trois(horloge_fausse(h['horloge_ok'], h['decalage_commun'])),
        'panne_de_groupe': trois(None if caster else k >= 2 and 10 * k >= 3 * n),
        'corrections_en_alerte': trois(True if corr else False if h['ssr_suivi'] else None),
        'surveillance_allumee': trois(h['surveillance']),
    }


# ------------------------------------------------------------------ contrôle d'un fichier (§ 4)

NOM_BASE = re.compile(r'^ESSAI[0-9]{3}\Z')
CLES_CAS = ('nom', 'genre', 'recit', 'reseau', 'hub', 'bases', 'alertes', 'attendu')
CLES_ALERTE = ('id', 'cle', 'niveau', 'source', 'base', 'ouverte_s', 'fermee_s', 'donnees')
CLES_ATTENDU = ('cause', 'nombre_dossiers', 'nombre_affiches', 'mention', 'dossiers', 'rien_a_faire', 'constats',
                'indices_hub', 'indices_bases')
CLES_DOSSIER = ('etat', 'alertes', 'bases', 'cause', 'certitude', 'precision')
# Ce qui ressemble à une vraie donnée. Un nom de personne ou de lieu ne se reconnaît pas ainsi : relire.
IPV4 = re.compile(r'(?<![\d.])(\d{1,3}\.\d{1,3}\.\d{1,3})\.(?:\d{1,3}|x)(?![\d.])')
IPV6 = re.compile(r'(?<![0-9a-f:])[0-9a-f]{1,4}(?::[0-9a-f]{0,4}){2,}')
DOC_V4 = ('192.0.2', '198.51.100', '203.0.113')
SERVEUR = re.compile(r'(?<![\w.-])(?:[A-Za-z0-9-]+\.)+([A-Za-z]{2,24})(?![\w-]|\.\w)')
FLOTTE = re.compile(r'(?:fleet:)?(?:hub|flux|materiel|signal)\.[a-z_0-9]+(?:\.\w+)?\Z')
COORDONNEE = re.compile(r'\d[.,]\d{4,}|\d\s*°\s*\d')
TELEPHONE = re.compile(r'(?<![\w.+-])(?:\+\d|00\d|0[1-9])(?:[ .-]?\d){8,}')
ADRESSE = re.compile(r'\b\d{1,4}(?:\s*(?:bis|ter))?,?\s+(?:rue|avenue|boulevard|chemin|route|impasse|place|allée|quai)\b', re.I)
CHAMPS_INTERDITS = {'lat', 'lon', 'lng', 'latitude', 'longitude', 'ecef', 'x', 'y', 'z', 'email', 'telephone', 'phone'}


class Refus(Exception):
    pass


def exiger(cond, texte):
    if not cond:
        raise Refus(texte)


def cles(o, attendues, ou):
    exiger(isinstance(o, dict), f'{ou} : objet attendu')
    manque = [k for k in attendues if k not in o]
    trop = [k for k in o if k not in attendues]
    exiger(not manque, f'{ou} : il manque {", ".join(manque)}')
    exiger(not trop, f'{ou} : en trop {", ".join(trop)}')


def entier(v):
    return isinstance(v, int) and not isinstance(v, bool)


def controler_mesures(m, types, ou):
    cles(m, types, ou)
    for k, t in types.items():
        v = m[k]
        if v is None:
            continue
        ok = entier(v) if t is int else isinstance(v, bool) if t is bool else v in t
        exiger(ok, f'{ou} : {k} = {v!r} n\'est pas permis')


def controler_etats(donnes, calcules, ou):
    cles(donnes, calcules, ou)
    for k, v in donnes.items():
        exiger(v in ETATS, f'{ou} : {k} = {v!r}, « oui », « non » ou « inconnu » attendu')
        exiger(v == calcules[k], f'{ou} : {k} est écrit « {v} », les mesures donnent « {calcules[k]} » (§ 5)')


def feuilles(o):
    """Chaque valeur simple d'un objet, à toute profondeur, noms des champs compris."""
    if isinstance(o, dict):
        for k, v in o.items():
            exiger(str(k).lower() not in CHAMPS_INTERDITS, f'champ « {k} » : aucune coordonnée, aucune donnée de personne')
            yield k
            yield from feuilles(v)
    elif isinstance(o, list):
        for v in o:
            yield from feuilles(v)
    else:
        yield o


def controler_vie_privee(cas):
    for v in feuilles(cas):
        exiger(not isinstance(v, float), f'nombre à virgule {v!r} : des entiers seulement (§ 4)')
        if not isinstance(v, str):
            continue
        exiger('@' not in v, 'adresse de courriel ou « @ »')
        for x in IPV4.findall(v):
            exiger(x in DOC_V4, f'adresse {x}.… hors des adresses réservées aux documentations')
        for x in IPV6.findall(v):
            exiger(x.startswith('2001:db8:'), f'adresse {x} hors de 2001:db8::/32')
        for quoi, modele in (('des coordonnées', COORDONNEE), ('un téléphone', TELEPHONE), ('une adresse postale', ADRESSE)):
            m = modele.search(v)
            exiger(not m, f'« {m and m.group()} » ressemble à {quoi}')
        for x in SERVEUR.finditer('' if FLOTTE.match(v) else v):
            exiger(x.group(1) == 'invalid', f'« {x.group()} » ressemble à un nom de serveur hors de .invalid')


def controler_alerte(x, ou):
    """Une clé connue a le niveau, la source, la vie et les données que le code du hub lui donne (annexe)."""
    f = forme(x['cle'])
    if f is None:
        return
    a = ALERTES[f]
    exiger(x['niveau'] in a['niveaux'], f'{ou} : niveau {x["niveau"]} ; pour {f}, le hub écrit {" ou ".join(a["niveaux"])}')
    exiger(x['source'] == a['source'], f'{ou} : source {x["source"]!r} ; pour {f}, le hub écrit {a["source"]!r}')
    exiger(a['vie'] != 'journal' or x['fermee_s'] == x['ouverte_s'], f'{ou} : {f} s\'ouvre et se ferme aussitôt')
    exiger(a['vie'] != 'reste' or x['fermee_s'] is None, f'{ou} : le hub ne ferme jamais {f}')
    if x['donnees'] is not None:
        champs = next((c for d, c in DONNEES.items() if x['cle'].startswith(d)), ())
        exiger(set(x['donnees']) == set(champs), f'{ou} : donnees ; pour {f}, le hub remplit {", ".join(champs) or "null"}')


def nombre_affiches(dossiers, ids):
    """Dossiers ouverts montrés un par un : 20 au plus par famille, celle de la plus ancienne alerte ouverte."""
    n = {}
    for d in dossiers:
        vives = [ids[i] for i in d['alertes'] if ids[i]['fermee_s'] is None]
        if vives:
            f = famille(min(vives, key=lambda x: (x['ouverte_s'], x['id']))['cle'])
            n[f] = n.get(f, 0) + 1
    return sum(min(MAX_AFFICHES, k) for k in n.values())


def controler_cas(cas):
    cles(cas, CLES_CAS, 'cas')
    exiger(cas['genre'] in GENRES, f'genre {cas["genre"]!r} inconnu')
    exiger(isinstance(cas['recit'], str) and len(cas['recit']) >= 10, 'recit : une phrase dit ce qui s\'est passé')
    controler_vie_privee(cas)
    cles(cas['reseau'], ('bases_suivies',), 'reseau')
    n = cas['reseau']['bases_suivies']
    exiger(entier(n) and 1 <= n <= 999, 'bases_suivies : de 1 à 999')
    controler_mesures(cas['hub'], MESURES_HUB, 'hub')
    noms, suivies = [], 0
    for g in cas['bases']:
        cles(g, ('groupe', 'noms', 'mesures'), 'bases')
        exiger(g['noms'], f'groupe {g["groupe"]} : aucun nom')
        noms += g['noms']
        controler_mesures(g['mesures'], MESURES_BASE, f'groupe {g["groupe"]}')
        m = g['mesures']
        exiger(m['solutions'] is None or None not in (m['ecart_h_mm'], m['ecart_v_mm'], m['part_pm']),
               f'groupe {g["groupe"]} : des solutions sans écart')
        exiger(m['etat'] is not None, f'groupe {g["groupe"]} : etat est obligatoire')
        suivies += len(g['noms']) if m['etat'] in SUIVIES else 0
    for x in noms:
        exiger(isinstance(x, str) and NOM_BASE.match(x), f'base {x!r} : ESSAI et trois chiffres attendus')
    exiger(suivies <= n, f'{suivies} bases suivies décrites, bases_suivies en annonce {n}')
    exiger(len(set(noms)) == len(noms), 'une base dans deux groupes')
    ids, cles_ouvertes = {}, set()
    for x in cas['alertes']:
        cles(x, CLES_ALERTE, 'alerte')
        ou = f'alerte {x["id"]}'
        exiger(entier(x['id']) and x['id'] not in ids, f'{ou} : numéro absent ou en double')
        ids[x['id']] = x
        exiger(isinstance(x['cle'], str) and x['cle'] and isinstance(x['source'], str), f'{ou} : clé ou source')
        exiger(x['niveau'] in NIVEAUX, f'{ou} : niveau {x["niveau"]!r}')
        exiger(x['base'] is None or x['base'] in noms, f'{ou} : base {x["base"]!r} absente de « bases »')
        exiger(entier(x['ouverte_s']) and x['ouverte_s'] <= 0, f'{ou} : ouverte_s, en secondes avant l\'instant du cas')
        f = x['fermee_s']
        if f is None:
            exiger(x['cle'] not in cles_ouvertes, f'{ou} : deux alertes ouvertes avec la clé {x["cle"]}')
            cles_ouvertes.add(x['cle'])
        else:
            exiger(entier(f) and x['ouverte_s'] <= f <= 0 and f > -JOUR, f'{ou} : fermee_s, moins de 24 h avant')
        exiger(x['donnees'] is None or isinstance(x['donnees'], dict), f'{ou} : donnees')
        controler_alerte(x, ou)
    att = cas['attendu']
    exiger(isinstance(att, dict) and att.get('cause'), 'aucune cause attendue')
    cles(att, CLES_ATTENDU, 'attendu')
    exiger(att['cause'] in CAUSES + ('plusieurs', 'indecidable', 'hors_table', 'aucune'),
           f'cause attendue {att["cause"]!r} inconnue')
    exiger(att['mention'] in MENTIONS, f'mention {att["mention"]!r} inconnue')
    places, ouverts, vues = {}, 0, []
    for i, d in enumerate(att['dossiers'], 1):
        ou = f'dossier {i}'
        cles(d, CLES_DOSSIER, ou)
        exiger(d['alertes'], f'{ou} : aucune alerte')
        exiger(d['cause'] in CAUSES + ('indecidable', 'hors_table'), f'{ou} : aucune cause attendue ({d["cause"]!r})')
        exiger(d['certitude'] in CERTITUDES and d['precision'] in PRECISIONS, f'{ou} : certitude ou précision')
        exiger((d['certitude'] == 'aucune') == (d['cause'] not in CAUSES),
               f'{ou} : certitude « aucune » si, et seulement si, la cause n\'est pas l\'une des douze')
        exiger(all(b in noms for b in d['bases']), f'{ou} : base absente de « bases »')
        vives = False
        for x in d['alertes']:
            exiger(x in ids and x not in places, f'{ou} : alerte {x} inconnue ou déjà dans un dossier')
            places[x] = i
            vives = vives or ids[x]['fermee_s'] is None
        exiger(d['etat'] == ('ouvert' if vives else 'revenu'), f'{ou} : état {d["etat"]!r}')
        vues.append(d['cause'])
        ouverts += vives
    for x in att['rien_a_faire']:
        exiger(x in ids and x not in places, f'rien_a_faire {x} : alerte inconnue ou déjà dans un dossier')
        places[x] = 0
    exiger(len(places) == len(ids), f'alertes sans place : {sorted(set(ids) - set(places))}')
    exiger(att['nombre_dossiers'] == ouverts, f'nombre_dossiers : {ouverts} dossiers ouverts')
    montres = nombre_affiches(att['dossiers'], ids)
    exiger(att['nombre_affiches'] == montres, f'nombre_affiches : {montres} attendu')
    for k in att['constats']:
        cles(k, ('bases', 'cause', 'certitude'), 'constat')
        exiger(k['cause'] in CAUSES and k['certitude'] in CERTITUDES[:2] and all(b in noms for b in k['bases']),
               'constat : cause, certitude ou base')
    g, c = cas['genre'], att['cause']
    accord = {'cause': c in CAUSES and set(vues) == {c} and len(vues) == 1,
              'melange': c == 'plusieurs' and len(vues) >= 2,
              'indecidable': c == 'indecidable' and vues == ['indecidable'],
              'hors_table': c == 'hors_table' and vues == ['hors_table'],
              'sans_alerte': c in CAUSES and not vues,
              'sans_panne': c == 'aucune' and not vues and not att['constats']}
    exiger(accord[g], f'genre « {g} » : cause attendue « {c} » et dossiers {vues} ne vont pas ensemble')
    controler_etats(att['indices_hub'], etats_hub(cas), 'indices_hub')
    cles(att['indices_bases'], [x['groupe'] for x in cas['bases']], 'indices_bases')
    for x in cas['bases']:
        controler_etats(att['indices_bases'][x['groupe']], etats_base(x['mesures']), f'indices de {x["groupe"]}')


def compter(doc):
    n = {c: 0 for c in CAUSES}
    n.update({'sans_panne': 0, 'hors_table': 0, 'melange': 0, 'indecidable': 0, 'sans_alerte': 0})
    for cas in doc['cas']:
        n[cas['attendu']['cause'] if cas['genre'] == 'cause' else cas['genre']] += 1
    return n


def signature(cas):
    """Ce que l'IA voit d'un cas, chaque base remplacée par son rang : deux cas de même signature n'en font qu'un."""
    rangs = {}
    vu = json.dumps([cas['reseau'], cas['hub'], [[g['noms'], g['mesures']] for g in cas['bases']],
                     [[x[k] for k in CLES_ALERTE] for x in cas['alertes']]], ensure_ascii=False, sort_keys=True)
    return re.sub(r'ESSAI\d{3}(?!\d)', lambda m: 'B%d' % rangs.setdefault(m.group(), len(rangs)), vu)


def situation(cas):
    """Un cas sans ses nombres : l'état des indices, et les sortes d'alertes, leur niveau, ouvertes ou fermées."""
    att = cas['attendu']
    return json.dumps([att['indices_hub'], sorted({json.dumps(e, sort_keys=True) for e in att['indices_bases'].values()}),
                       sorted({(forme(x['cle']) or 'autre', x['niveau'], x['fermee_s'] is None) for x in cas['alertes']})],
                      sort_keys=True)


def controler(doc, deja=()):
    """Liste des défauts d'un fichier de cas ; vide s'il tient le format et les nombres de cas. `deja` :
    signatures des cas d'un autre fichier, qu'il ne doit pas reprendre."""
    defauts = []
    try:
        cles(doc, ('format', 'nature', 'graine', 'cas'), 'fichier')
        exiger(doc['format'] == FORMAT, f'format {doc["format"]!r} : {FORMAT} attendu')
        exiger(doc['nature'] in ('reglage', 'epreuve'), 'nature : « reglage » ou « epreuve »')
        exiger(entier(doc['graine']) if doc['nature'] == 'reglage' else doc['graine'] is None,
               'graine : un entier pour un réglage, null pour une épreuve (des cas écrits à la main)')
        exiger(isinstance(doc['cas'], list), 'cas : liste attendue')
    except Refus as e:
        return [str(e)]
    vus, signatures = set(), dict.fromkeys(deja, 'le réglage')
    for i, cas in enumerate(doc['cas'], 1):
        nom = cas.get('nom') if isinstance(cas, dict) else None
        ou = nom if isinstance(nom, str) else f'cas n° {i}'
        if not isinstance(nom, str) or not re.fullmatch(r'[a-z0-9-]{3,60}', nom) or nom in vus:
            defauts.append(f'{ou} : nom absent, en double ou mal écrit (a-z, 0-9, tiret)')
        vus.add(nom)
        try:
            controler_cas(cas)
            s = signature(cas)
            exiger(s not in signatures, f'mêmes mesures et mêmes alertes que {signatures.get(s)}')
            signatures[s] = ou
        except Refus as e:
            defauts.append(f'{ou} : {e}')
        except (KeyError, TypeError, AttributeError) as e:
            defauts.append(f'{ou} : forme illisible ({type(e).__name__} {e})')
    if not defauts:
        n = compter(doc)
        for c, mini in [(c, MIN_CAUSE) for c in CAUSES] + [
                ('sans_panne', MIN_SANS_PANNE), ('hors_table', MIN_HORS_TABLE), ('melange', MIN_MELANGE),
                ('indecidable', MIN_INDECIDABLE)]:
            if n[c] < mini:
                defauts.append(f'{c} : {n[c]} cas, {mini} au moins')
        for c in CAUSES + ('aucune',):
            k = len({situation(x) for x in doc['cas'] if x['attendu']['cause'] == c and x['genre'] in ('cause', 'sans_panne')})
            if k < MIN_SITUATIONS:
                defauts.append(f'{c} : {k} situations différentes, {MIN_SITUATIONS} au moins')
        k = sum(1 for x in doc['cas'] if x['genre'] == 'sans_panne' and ouvertes(x, ''))
        if k < MIN_OUVERTE_SANS_PANNE:
            defauts.append(f'sans_panne : {k} cas avec une alerte encore ouverte, {MIN_OUVERTE_SANS_PANNE} au moins')
    return defauts


# ------------------------------------------------------------------ la réponse de l'IA, comparée à l'attendu (§ 7)

def juger(cas, reponse):
    """Compte les fautes d'une réponse : {'dossiers': [{'etat', 'alertes', 'cause', 'certitude'}…], 'rien_a_faire':
    [numéros]}. Ce sont les définitions du § 7, rien de plus : aucun seuil ici."""
    att, alertes = cas['attendu'], {x['id']: x for x in cas['alertes']}
    attendus, faits = att['dossiers'], reponse['dossiers']
    de = {i: k for k, d in enumerate(attendus) for i in d['alertes']}
    ou = {i: {k for k, d in enumerate(faits) if i in d['alertes']} for i in alertes}
    r = {'fondues': sum(1 for d in faits if len({de[i] for i in d['alertes'] if i in de}) > 1),
         'coupees': sum(1 for d in attendus if len(set().union(*(ou[i] for i in d['alertes']))) > 1),
         'mal_rangees': sum(1 for i, x in alertes.items() if x['fermee_s'] is None and not ou[i]
                            and (i in de or i not in reponse['rien_a_faire'])),
         'non_montrees': sum(1 for d in attendus if d['etat'] == 'ouvert' and
                             not any(faits[k]['etat'] == 'ouvert' for i in d['alertes'] for k in ou[i])),
         'faux_dossiers': 0, 'causes': [], 'tres_probables': 0, 'tres_probables_faux': 0}
    dites = {c['cause'] for c in att['constats']}
    for d in faits:
        touches = {de[i] for i in d['alertes'] if i in de}
        # Sans alerte, un dossier n'est juste que s'il dit un des constats attendus.
        vraies = {attendus[k]['cause'] for k in touches} if d['alertes'] else dites
        ouverts = any(attendus[k]['etat'] == 'ouvert' for k in touches) if d['alertes'] else dites
        if d['etat'] == 'ouvert' and not ouverts:
            r['faux_dossiers'] += 1
        if d['certitude'] == 'tres_probable':
            r['tres_probables'] += 1
            r['tres_probables_faux'] += vraies != {d['cause']} or d['cause'] not in CAUSES
    for d in attendus:
        if d['cause'] in CAUSES:
            premiere = min((alertes[i] for i in d['alertes']), key=lambda x: (x['ouverte_s'], x['id']))['id']
            f = next((faits[k] for k in sorted(ou[premiere])), {'cause': None, 'certitude': None})
            r['causes'].append((d['cause'], d['certitude'], f['cause'] == d['cause'], f['certitude']))
    return r


# ------------------------------------------------------------------ tirages

def fnv(texte):
    h = 0xCBF29CE484222325
    for o in texte.encode('utf-8'):
        h = ((h ^ o) * 0x100000001B3) & M64
    return h


class Alea:
    """splitmix64, entiers seulement. Un cas a ses propres tirages (graine et nom du cas) : en ajouter
    un ne change pas les autres."""

    def __init__(self, graine, nom):
        self.x = (graine * 0x9E3779B97F4A7C15 ^ fnv(nom)) & M64

    def __call__(self, a, b):
        """Entier de a à b, bornes comprises."""
        self.x = (self.x + 0x9E3779B97F4A7C15) & M64
        z = self.x
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & M64
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & M64
        z ^= z >> 31
        return a + (z * (b - a + 1) >> 64)

    def un(self, liste):
        return liste[self(0, len(liste) - 1)]


# ------------------------------------------------------------------ pièces des scénarios

class Base:
    """Mesures et états attendus d'un groupe de bases ; au départ, tout va bien."""

    def __init__(self, a, telemetrie=True, ppp=False):
        lat, sats = a(140, 420), a(26, 44)
        self.m = dict.fromkeys(MESURES_BASE)
        self.m.update(etat='active', vue_s=a(0, 9), source_ouverte=True, connexions_1h=0, reception='ok',
                      reception_s=a(0, 14), decalage_ms=lat + a(0, 60), latence_ms=lat, latence_24h_ms=lat + a(-40, 40),
                      crc_pm=0, trous_pm=a(0, 6), sats=sats, sats_24h=sats + a(-2, 2), ecart_1005_mm=a(0, 12))
        self.e = {'source_branchee': 'oui', 'reception_saine': 'oui', 'telemetrie_fraiche': 'inconnu',
                  'recepteur_parle': 'inconnu', 'sortie_branchee': 'inconnu', 'reconnexions_nombreuses': 'non',
                  'latence_haute': 'non', 'trames_abimees': 'non', 'epoques_manquantes': 'non',
                  'satellites_en_baisse': 'non', 'position_ecartee': 'inconnu', 'position_declaree_ecartee': 'non',
                  'date_hors_tolerance': 'non', 'changee_par_une_personne': 'non', 'station_redemarree': 'inconnu'}
        if telemetrie:
            self.met(dict(telemetrie_s=a(2, 65), octet_s=a(0, 2), sortie=True, marche_s=a(3 * JOUR, 200 * JOUR)),
                     telemetrie_fraiche='oui', recepteur_parle='oui', sortie_branchee='oui')
        if ppp:
            self.met(dict(solutions=a(7, 10), ecart_h_mm=a(3, 25), ecart_v_mm=a(-30, 30), part_pm=a(0, 90)),
                     position_ecartee='non')

    def met(self, mesures, **etats):
        self.m.update(mesures)
        self.e.update(etats)
        return self

    def coupee(self, a, depuis, telemetrie='ancienne'):
        """Plus aucune source au caster depuis `depuis` secondes (180 au moins si la télémétrie est ancienne)."""
        self.met(dict(vue_s=depuis, source_ouverte=False, reception='silence', reception_s=depuis - a(0, 15),
                      solutions=None, ecart_h_mm=None, ecart_v_mm=None, part_pm=None),
                 source_branchee='non', reception_saine='inconnu', date_hors_tolerance='inconnu',
                 position_ecartee='inconnu')
        if depuis > 600:
            self.sans_qc()
        if telemetrie == 'ancienne':
            self.met(dict(telemetrie_s=depuis + a(0, 59)), telemetrie_fraiche='non', recepteur_parle='inconnu',
                     sortie_branchee='inconnu')
        elif telemetrie == 'fraiche':
            self.met(dict(sortie=False), sortie_branchee='non')
        return self

    def sans_qc(self):
        """Rien reçu par le contrôle qualité depuis plus de 10 minutes."""
        return self.met(dict.fromkeys(('latence_ms', 'crc_pm', 'trous_pm', 'sats', 'ecart_1005_mm')),
                        latence_haute='inconnu', trames_abimees='inconnu', epoques_manquantes='inconnu',
                        satellites_en_baisse='inconnu', position_declaree_ecartee='inconnu')


class Cas:
    def __init__(self, graine, nom, genre, n):
        self.a = Alea(graine, nom)
        self.nom, self.genre, self.n, self.recit = nom, genre, n, ''
        self.libres, self.dehors = list(range(1, n + 1)), n
        self.alertes, self.groupes, self.dossiers, self.rien, self.constats = [], [], [], [], []
        self.mention = None
        a = self.a
        self.h = {'demarre_s': a(2 * JOUR, 40 * JOUR), 'qc_s': a(0, 9), 'agent_s': a(2, 45), 'horloge_ok': True,
                  'decalage_commun': False if n >= 3 else None, 'surveillance': True, 'ssr_suivi': False}
        self.eh = {'hub_demarre_recemment': 'non', 'caster_injoignable': 'non', 'qc_recoit_encore': 'oui',
                   'machine_en_alerte': 'non', 'horloge_hub_fausse': 'non', 'panne_de_groupe': 'non',
                   'corrections_en_alerte': 'inconnu', 'surveillance_allumee': 'oui'}

    def hub(self, mesures, **etats):
        self.h.update(mesures)
        self.eh.update(etats)

    def sans_agent(self, depuis=None):
        """Aucune nouvelle de la machine : seules trois bases au moins peuvent encore dire que l'heure est juste."""
        self.hub(dict(agent_s=depuis, horloge_ok=None), machine_en_alerte='inconnu',
                 horloge_hub_fausse='non' if self.n >= 3 else 'inconnu')

    def prendre(self, k=1):
        """k bases encore libres, au hasard, dans l'ordre des noms."""
        return ['ESSAI%03d' % x for x in sorted(self.libres.pop(self.a(0, len(self.libres) - 1)) for _ in range(k))]

    def non_suivie(self):
        """Une base que le hub ne suit pas (en validation, archivée) : numéro au-delà du réseau."""
        self.dehors += 1
        return 'ESSAI%03d' % self.dehors

    def groupe(self, noms, base):
        self.groupes.append((noms, base))
        return noms

    def alerte(self, cle, niveau, source, base=None, il_y_a=60, fermee=None, donnees=None):
        x = {'id': 0, 'cle': cle, 'niveau': niveau, 'source': source, 'base': base, 'ouverte_s': -il_y_a,
             'fermee_s': None if fermee is None else -fermee, 'donnees': donnees}
        self.alertes.append(x)
        return x

    def surveille(self, sorte, niveau, mp, il_y_a, confiance, verdict=None):
        """Une alerte `watch:`, avec les données que la surveillance y joint."""
        cle = f'watch:{sorte}:{mp}' + (f':{1900000000 - il_y_a}' if sorte == 'action' else '')
        return self.alerte(cle, niveau, 'surveillance', mp, il_y_a, donnees={
            'confidence_pm': confiance, 'notify_owner': True, 'owner_id': None, 'verdict': verdict or sorte})

    def dossier(self, alertes, bases, cause, certitude, precision=None):
        self.dossiers.append((alertes, bases, cause, certitude, precision))

    def rendre(self):
        """Le cas, clés dans l'ordre du format, alertes numérotées de la plus ancienne à la plus récente."""
        if not self.groupes:
            self.groupe(self.prendre(), Base(self.a))
        self.alertes.sort(key=lambda x: (x['ouverte_s'], x['cle']))
        for i, x in enumerate(self.alertes, 1):
            x['id'] = i
        dossiers = []
        for al, bases, cause, certitude, precision in self.dossiers:
            vif = any(x['fermee_s'] is None for x in al)
            dossiers.append({'etat': 'ouvert' if vif else 'revenu', 'alertes': sorted(x['id'] for x in al),
                             'bases': sorted(bases), 'cause': cause, 'certitude': certitude, 'precision': precision})
        dossiers.sort(key=lambda d: d['alertes'][0])
        if self.genre == 'cause':
            cause = dossiers[0]['cause']
        else:
            cause = {'melange': 'plusieurs', 'sans_panne': 'aucune', 'sans_alerte': getattr(self, 'vraie', None)
                     }.get(self.genre, self.genre)
        lettres = [chr(97 + i) for i in range(len(self.groupes))] if len(self.groupes) <= 26 else \
            ['g%02d' % (i + 1) for i in range(len(self.groupes))]
        return {
            'nom': self.nom, 'genre': self.genre, 'recit': self.recit, 'reseau': {'bases_suivies': self.n},
            'hub': self.h,
            'bases': [{'groupe': g, 'noms': noms, 'mesures': b.m} for g, (noms, b) in zip(lettres, self.groupes)],
            'alertes': self.alertes,
            'attendu': {'cause': cause, 'nombre_dossiers': sum(1 for d in dossiers if d['etat'] == 'ouvert'),
                        'nombre_affiches': nombre_affiches(dossiers, {x['id']: x for x in self.alertes}),
                        'mention': self.mention, 'dossiers': dossiers,
                        'rien_a_faire': sorted(x['id'] for x in self.rien), 'constats': self.constats,
                        'indices_hub': self.eh, 'indices_bases': {g: b.e for g, (_, b) in zip(lettres, self.groupes)}},
        }


def alertes_muette(c, mp, depuis, commune=None, qc=True):
    """Alertes que le hub ouvre pour une base sans source, dans l'ordre et aux délais du code :
    base:silent (60 s, vu à la minute), qc:unreachable (60 s d'échecs), watch:silent (600 s, deux
    passages de suite). `commune` : âge de l'alerte fleet:hub.silent ; watch:silent est alors « info »
    et s'ouvre dans la foulée de celle-ci, sauf si elle l'était déjà."""
    a = c.a
    r = [c.alerte('base:silent:' + mp, 'critical', 'base', mp, depuis - a(61, 118))]
    if qc:
        r.append(c.alerte('qc:unreachable:' + mp, 'critical', 'qc', mp, depuis - a(66, 125),
                          donnees={'host': 'caster.example.invalid', 'port': 2101}))
    if depuis > 800:
        t = depuis - a(665, 780)
        if commune is not None and depuis - commune < 800:
            t = min(commune - 1, depuis - a(601, 659))
        r.append(c.surveille('silent', 'info' if commune else 'critical', mp, t, 800))
    return r


def alerte_flotte(c, famille_flotte, niveau, bases, il_y_a, sources=('hub',), total=None):
    return c.alerte('fleet:' + famille_flotte, niveau, 'agents', None, il_y_a, donnees={
        'family': famille_flotte, 'count': len(bases), 'total': total or c.n, 'mountpoints': list(bases),
        'sources': list(sources)})


def alerte_ppp(c, mp, h, v, il_y_a):
    """ppp:offset ; h (mm) est un multiple de 5 : est = 3/5, nord = 4/5, écart exact sans virgule."""
    a = c.a
    return c.alerte('ppp:offset:' + mp, 'warning', 'ppp', mp, il_y_a, donnees={
        'de_pm': 3 * h // 5, 'dn_pm': 4 * h // 5, 'du_pm': v, 'sigma_enu_pm': [a(3, 9), a(3, 9), a(8, 20)], 'frame_hint': None})


def changement(c, mp, etat, il_y_a):
    """base:state : une ligne de journal, ouverte et fermée aussitôt."""
    return c.alerte(f'base:state:{mp}:{etat}:{1900000000 - il_y_a}', 'info', 'base', mp, il_y_a, il_y_a)


def toutes(c, base):
    return c.groupe(c.prendre(c.n), base)


def age_coupure(a, long):
    return a(1000, 6 * 3600) if long else a(200, 590)


# ------------------------------------------------------------------ les douze causes

def hub_redemarre(c, v):
    a = c.a
    marche, arret = a(26, 50), a(340, 1500) if v in (1, 3) else a(170, 280)
    if v == 3:
        marche = a(75, 115)
    c.hub(dict(demarre_s=marche), hub_demarre_recemment='oui')
    if v in (0, 1, 3):
        b = Base(a).met(dict(reception='mesure'), reception_saine='inconnu')
        if v == 3:
            c.hub(dict(qc_s=arret + marche), qc_recoit_encore='non')
            b.met(dict(reception='ok', reception_s=arret + marche), date_hors_tolerance='inconnu')
        noms = toutes(c, b)
        al = [c.alerte('base:silent:' + x, 'critical', 'base', x, marche - 2, None if v < 3 else marche - 62)
              for x in noms]
        if v:
            al.append(c.alerte('hub:qc_stalled', 'critical', 'hub', None, marche - 3))
            c.hub({}, machine_en_alerte='oui')
        c.recit = f'Le hub a redémarré après {arret} s d\'arrêt ; aucune base n\'est en panne.'
    else:
        k = 1 if c.n == 1 else max(2, (2 * c.n + 4) // 5)
        dehors = c.groupe(c.prendre(k), Base(a).coupee(a, arret + marche))
        noms = list(dehors)
        if c.n > k:
            noms += c.groupe(c.prendre(c.n - k),
                             Base(a).met(dict(connexions_1h=1, reception='mesure'), reception_saine='inconnu'))
        al = [c.alerte('base:silent:' + x, 'critical', 'base', x, marche - 2) for x in sorted(noms)]
        c.hub({}, panne_de_groupe='oui' if k > 1 else 'non')
        c.recit = f'Le hub et son caster ont redémarré ensemble ; {k} Station(s) pas encore revenue(s).'
    c.dossier(al, noms, 'hub_redemarre', 'tres_probable')


def caster_non_joint(c, v, sauf=0):
    a = c.a
    d = (a(30, 55), a(200, 540), a(200, 560), a(900, 5400))[v]
    c.hub({}, caster_injoignable='oui', panne_de_groupe='inconnu')
    b = Base(a).met(dict(vue_s=d, source_ouverte=None), source_branchee='inconnu')
    if v != 1:
        c.hub(dict(qc_s=d), qc_recoit_encore='non')
        b.met(dict(reception='silence', reception_s=d, sortie=False), reception_saine='inconnu',
              date_hors_tolerance='inconnu', sortie_branchee='non')
        if v == 3:
            b.sans_qc()
    noms = c.groupe(c.prendre(c.n - sauf), b)
    al = [c.alerte('caster:down', 'critical', 'caster', None, d - 9)]
    commune = d - a(665, 780) if v == 3 and c.n >= 2 else None
    if v:
        for x in noms:
            al += alertes_muette(c, x, d, commune, qc=v != 1)
    if v == 2:
        al.append(c.alerte('host:container:caster', 'critical', 'serveur', None, d - a(5, 40)))
        c.hub({}, machine_en_alerte='oui')
    if commune:
        al.append(alerte_flotte(c, 'hub.silent', 'critical', noms, commune))
    c.recit = ('Le caster vient de s\'arrêter.',
               'Le nom du caster ne se résout plus dans le réseau du hub ; le caster sert toujours ses rovers.',
               'Le conteneur du caster est arrêté.', 'Le caster est arrêté depuis plus d\'un quart d\'heure.')[v]
    c.dossier(al, noms if v else [], 'caster_non_joint', 'tres_probable')


def service_hub(c, v):
    a, t = c.a, c.a(120, 5 * 3600)
    c.hub({}, machine_en_alerte='oui')
    al, certitude = [], 'tres_probable'

    def mettre(cle, niveau, source='serveur', il_y_a=t, donnees=None):
        al.append(c.alerte(cle, niveau, source, None, il_y_a, donnees=donnees))

    if v == 0:
        mettre('host:disk', 'warning')
        mettre('host:storage:fill', 'critical', il_y_a=t - 30)
        c.recit = 'Le disque du hub est presque plein.'
    elif v == 1:
        s = a.un(('ppp', 'ssr', 'transform', 'frontal', 'backup'))
        mettre('host:container:' + s, 'critical')
        c.recit = f'Le service « {s} » du hub est arrêté.'
    elif v == 2:
        mettre('host:container:qc', 'critical')
        mettre('hub:qc_stalled', 'critical', 'hub', max(5, t - a(20, 100)))
        c.hub(dict(qc_s=t + 320), qc_recoit_encore='non')
        c.groupe(c.prendre(), Base(a).sans_qc().met(dict(reception_s=t + 320), reception_saine='inconnu',
                                                    date_hors_tolerance='inconnu'))
        c.recit = 'Le contrôle qualité du hub est arrêté ; les bases diffusent toujours.'
    elif v == 3:
        mettre('host:temp', 'critical')
        c.recit = 'Le ventilateur du serveur est arrêté, le processeur chauffe.'
    elif v == 4:
        mettre('host:mem', 'warning')
        c.recit = 'La mémoire du serveur est presque pleine.'
    elif v == 5:
        mettre('host:throttled', 'critical')
        c.recit = 'L\'alimentation du serveur est trop faible, le processeur est bridé.'
    elif v == 6:
        mettre('frontal:cert:hub.example.invalid', 'critical', 'frontal', donnees={
            'name': 'hub.example.invalid', 'not_after_unix': 1900000000 + a(3600, 2 * JOUR), 'issuer': 'Autorité d\'essai'})
        c.recit = 'Le certificat public du hub n\'a pas été renouvelé.'
    elif v == 7:
        mettre('frontal:down', 'warning', 'frontal')
        c.recit = 'Le frontal public ne répond plus.'
    elif v == 8:
        mettre('host:storage:smart', 'critical')
        c.recit = 'Un disque du serveur annonce des défauts.'
    elif v == 9:
        mettre('hub:transform_stalled', 'warning', 'hub')
        c.recit = 'Le service des transformations ne rend plus compte.'
    else:
        mettre('host:agent', 'warning')
        c.sans_agent(t + 610)
        certitude = 'possible'
        c.recit = 'L\'agent qui surveille la machine du hub est arrêté.'
    c.dossier(al, [], 'service_hub', certitude)


def panne_groupe(c, v, reste=0):
    a, n = c.a, c.n
    mini = max(2, (3 * n + 9) // 10)
    k = min(n - reste, mini + a(0, n // 5))
    arretees = 0
    socle = a(1000, 5000) if v == 1 else 0
    noms, al, tombees = c.prendre(k), [], []
    for i, part in enumerate((noms[0::3], noms[1::3], noms[2::3])):
        if part:
            d = socle + a(200, 590)
            tele = i == 0 or n % 2 == 1 or (i == 2 and a.un((True, False)))    # certaines Stations n'en envoient pas
            if v >= 2:
                tele = v == 2
            etat = 'fraiche' if v == 2 else 'ancienne' if tele else 'absente'
            if etat == 'ancienne':
                arretees += len(part)
            c.groupe(part, Base(a, tele).coupee(a, d, etat))
            tombees += [(d, x) for x in part]
    tombees.sort(key=lambda x: (-x[0], x[1]))
    # Le hub parle de panne commune à la minute où 30 % des bases sont dites muettes.
    commune = tombees[mini - 1][0] - a(665, 780) if v == 1 else None
    for d, x in tombees:
        al += alertes_muette(c, x, d, commune)
    if v == 1:
        al.append(alerte_flotte(c, 'hub.silent', 'critical', noms, commune))
    c.hub({}, panne_de_groupe='oui')
    c.recit = f'Une panne commune a coupé {k} bases sur {n} en quelques minutes.'
    if v >= 2:
        c.recit += ' Les Stations répondent encore.' if v == 2 else ' Aucun compte rendu disponible.'
    c.dossier(al, noms, 'panne_groupe', 'tres_probable' if k < n and 2 * arretees > k else 'possible')


def station_coupee(c, v, depuis=None):
    """La Station envoie d'habitude sa télémétrie, et elle s'est tue : sinon, voir muette_sans_telemetrie."""
    a, mp = c.a, c.prendre()[0]
    if v in (2, 3, 6):    # revenue : les alertes sont fermées
        fin = a(9000, 12000) if v == 6 else a(200, 900)
        debut = fin + a(1900, 3000) if v == 6 else fin + a(1200, 20000)
        marche = a(5 * JOUR, 60 * JOUR) if v == 3 else fin + a(20, 90)
        c.groupe([mp], Base(a).met(dict(connexions_1h=0 if v == 6 else 1, coupure_debut_s=debut, coupure_fin_s=fin,
                                        marche_s=marche), station_redemarree='non' if v == 3 else 'oui'))
        al = alertes_muette(c, mp, debut)
        for x in al:
            x['fermee_s'] = -(fin - a(5, 60))
        c.recit = ('La box internet de la Station a été coupée ; la Station n\'a pas redémarré.' if v == 3 else
                   'Coupure de courant chez la Station ; elle a redémarré puis elle est revenue.')
        c.dossier(al, [mp], 'station_coupee', 'tres_probable', 'reseau_ou_logiciel' if v == 3 else 'station_redemarree')
        return
    d = depuis or (a(2400, 5 * 3600) if v == 4 else a(2 * JOUR, 20 * JOUR) if v == 5 else age_coupure(a, v == 1))
    b = Base(a).coupee(a, d)
    al = alertes_muette(c, mp, d)
    if v == 4:
        t = d - a(1801, 1860)
        al.append(c.alerte('regle:muette:' + mp, 'warning', 'base', mp, t))
        c.rien.append(changement(c, mp, 'degraded', t))
        b.met(dict(etat='degraded'))
    c.groupe([mp], b)
    c.recit = ('La Station n\'a plus de courant.', 'La Station n\'a plus internet.', '', '',
               'La Station est arrêtée ; la règle « muette 30 min » est allumée.',
               'La Station est débranchée depuis des jours.')[v]
    c.dossier(al, [mp], 'station_coupee', 'tres_probable')


def muette_sans_telemetrie(c, d, tot=False):
    """Une base muette, et rien d'autre : courant, sortie NTRIP ou câble donnent la même image vue du hub."""
    a, mp = c.a, c.prendre()[0]
    b = Base(a, telemetrie=tot).coupee(a, d, 'tot' if tot else 'absente')
    if tot:    # le dernier compte rendu est parti juste avant la coupure, le suivant n'est pas encore attendu
        b.met(dict(telemetrie_s=d + a(0, 15)), telemetrie_fraiche='inconnu', recepteur_parle='inconnu',
              sortie_branchee='inconnu')
    c.groupe([mp], b)
    c.dossier(alertes_muette(c, mp, d), [mp], 'indecidable', 'aucune')


def sortie_ntrip(c, v, depuis=None):
    a, mp = c.a, c.prendre()[0]
    d = depuis or age_coupure(a, v >= 2)
    b = Base(a).coupee(a, d, 'fraiche')
    if v == 1:
        b.met(dict(sortie=True), sortie_branchee='oui')
    if v == 3:
        b.met(dict(changee_s=d + a(20, 200)), changee_par_une_personne='oui')
    c.groupe([mp], b)
    c.recit = ('La sortie NTRIP de la Station a été arrêtée.', 'La Station envoie ses corrections à un autre serveur.',
               'Le port du hub a été mal recopié dans la Station.',
               'Le mot de passe de la base a été changé dans le hub, pas dans la Station.')[v]
    c.dossier(alertes_muette(c, mp, d), [mp], 'sortie_ntrip', 'tres_probable')


def recepteur_cable(c, v):
    a, mp = c.a, c.prendre()[0]
    if v in (0, 1):
        d = age_coupure(a, v == 1)
        b = Base(a).coupee(a, d, 'fraiche').met(dict(octet_s=d + a(0, 20)), recepteur_parle='non')
        al = alertes_muette(c, mp, d)
        c.recit = 'Le câble USB du récepteur est débranché ; la Station marche et a internet.'
    else:
        t = a(120, 9000)
        b = Base(a, v != 4)
        if v == 3:
            b.met(dict(trous_pm=a(250, 600), reception='pertes'), epoques_manquantes='oui', reception_saine='non')
            c.recit = 'Le micro-ordinateur n\'arrive plus à lire le récepteur assez vite.'
        else:
            b.met(dict(crc_pm=a(15, 90), reception='degrade'), trames_abimees='oui', reception_saine='non')
            c.recit = 'Le câble série du récepteur est abîmé.'
        al = [c.surveille('equipment', 'warning', mp, t, 600)]
        if v != 3:
            al.append(c.alerte('qc:crc:' + mp, 'warning', 'qc', mp, t + a(5, 50)))
    c.groupe([mp], b)
    c.dossier(al, [mp], 'recepteur_cable', 'possible' if v >= 3 else 'tres_probable')


def liaison_instable(c, v):
    a, mp, t = c.a, c.prendre()[0], c.a(120, 3000)
    b = Base(a, telemetrie=v != 3)
    al = [c.surveille('network', 'warning', mp, t, 850 if v in (1, 4) else 650)]
    if v not in (2, 5):
        b.met(dict(connexions_1h=a(5, 22), reception=a.un(('irregulier', 'ok'))), reconnexions_nombreuses='oui')
    if v in (1, 4, 5):    # au-delà de 3 s, le hub dit la réception « en retard »
        x = a(2300, 2900) if v == 1 else a(3200, 25000)
        b.met(dict(latence_ms=x, latence_24h_ms=a(140, 400), decalage_ms=x + a(0, 60)), latence_haute='oui')
        if v != 1:
            b.met(dict(reception='retard'), reception_saine='non', date_hors_tolerance='oui')
        al.append(c.alerte('qc:latency:' + mp, 'warning', 'qc', mp, t + a(5, 40)))
    elif v == 2:
        x = a(720, 1900)
        b.met(dict(latence_ms=x, latence_24h_ms=a(110, 230), decalage_ms=x + a(0, 60)), latence_haute='oui')
    elif v == 3:
        for k in (a(5000, 7000), a(2000, 3500)):
            al.append(c.alerte('base:silent:' + mp, 'critical', 'base', mp, k, k - a(70, 180)))
    c.groupe([mp], b)
    c.recit = ('La 4G de la Station décroche sans arrêt.', 'La 4G de la Station décroche et sature.',
               'La liaison internet de la Station est saturée.', 'Le wifi de la Station tombe et revient.',
               'La 4G de la Station décroche, et ses corrections arrivent avec plusieurs secondes de retard.',
               'La liaison de la Station garde les corrections en file : elles arrivent toutes, mais trop tard.')[v]
    c.dossier(al, [mp], 'liaison_instable', 'possible' if v in (2, 5) else 'tres_probable')


def antenne_signal(c, v):
    a, mp, t = c.a, c.prendre()[0], c.a(120, 9000)
    b, al = Base(a, telemetrie=v != 1), []
    if v < 3:
        b.met(dict(sats=a(6, 14), sats_24h=a(30, 42)), satellites_en_baisse='oui')
        al.append(c.surveille('equipment', 'warning', mp, t, 600))
    if v >= 2:
        raison, refuses = ('usurpation', ['E05', 'E24', 'E31']) if v == 2 else ('echec', [])
        al.append(c.alerte('osnma:' + mp, 'critical' if v == 2 else 'warning', 'osnma', mp, t + a(5, 50), donnees={
            'reason': raison, 'osnma': {'alert': {'active': True, 'reason': raison}, 'spoofed_sats': refuses}}))
    c.groupe([mp], b)
    c.recit = ('Un échafaudage cache la moitié du ciel de l\'antenne.', 'Le câble d\'antenne prend l\'eau.',
               'Un brouilleur passe près de l\'antenne.', 'Le récepteur n\'authentifie plus les satellites Galileo.')[v]
    c.dossier(al, [mp], 'antenne_signal', 'possible' if v == 3 else 'tres_probable')


def position(c, v):
    a, mp, t = c.a, c.prendre()[0], c.a(120, 9000)
    b, al = Base(a, telemetrie=a(0, 1) == 1), []
    if v in (0, 1, 3, 5, 6):
        dh, dv = 5 * (a(52, 180) if a(0, 1) else a(14, 36)), a(-60, 60)
        sur = 950 if dh > 200 else 800
        b.met(dict(solutions=a(7, 10), ecart_h_mm=dh, ecart_v_mm=dv, part_pm=1000), position_ecartee='oui')
        al.append(alerte_ppp(c, mp, dh, dv, t + a(700, 1300)))
        if v == 3:
            al.append(c.surveille('declared', 'info', mp, t, sur, 'moved'))
        else:
            al.append(c.surveille('moved', 'critical' if sur > 900 else 'warning', mp, t, sur))
        if v in (5, 6):    # la règle « antenne déplacée » (éteinte d'origine) dégrade la base ; l'alerte reste ouverte
            b.met(dict(etat='degraded'))
            al.append(c.surveille('action', 'warning', mp, t, sur, 'moved'))
            c.rien.append(changement(c, mp, 'degraded', t))
        if v in (1, 6):
            voisine = c.groupe(c.prendre(), Base(a))[0]
            al.append(c.alerte('rtk:motion:' + mp, 'critical', 'gnss-ppp', mp, t + a(1300, 1500), donnees={
                'culprit': 'base', 'jump_enu_m_pm': [3 * dh // 5, 4 * dh // 5, dv], 'link': f'{mp} <- {voisine}'}))
    else:
        x = a(700, 4000) if v == 2 else a(70, 450)
        b.met(dict(ecart_1005_mm=x), position_declaree_ecartee='oui' if v == 2 else 'non')
        al.append(c.alerte('qc:position:' + mp, 'warning', 'qc', mp, t + a(5, 50)))
        if v == 2:
            al.append(c.surveille('moved', 'warning', mp, t, 600))
    c.groupe([mp], b)
    c.recit = ('Le mât de l\'antenne a été déplacé pendant des travaux.', 'L\'antenne a été heurtée.',
               'Une nouvelle position a été saisie dans la Station, pas dans le hub.',
               'La Station a annoncé qu\'elle changeait de position.',
               'La position saisie dans la Station est fausse de quelques décimètres.',
               'Le mât de l\'antenne a été déplacé ; la règle du hub a dégradé la base.',
               'L\'antenne a été heurtée ; la règle du hub a dégradé la base.')[v]
    c.dossier(al, [mp], 'position', 'possible' if v in (2, 4) else 'tres_probable')


def toutes_en_retard(c, t):
    """Toutes les corrections sont datées de plusieurs secondes dans le passé, avec le même écart partout."""
    a, x = c.a, c.a(4000, 55000)
    noms = toutes(c, Base(a).met(dict(reception='retard', decalage_ms=x, latence_ms=x), reception_saine='non',
                                 date_hors_tolerance='oui', latence_haute='oui'))
    commune, al = c.n >= 2, []
    for mp in noms:
        al.append(c.alerte('qc:latency:' + mp, 'warning', 'qc', mp, t + 59 + a(5, 50)))
        al.append(c.surveille('network', 'info' if commune else 'warning', mp, t + 59, 650))
    if commune:    # la minute suivante : le hub lit les verdicts du passage d'avant
        al.append(alerte_flotte(c, 'flux.latency', 'warning', noms, t))
    return al, noms


def horloge(c, v):
    al, noms = toutes_en_retard(c, c.a(200, 9000))
    trois_bases = c.n >= 3
    if v:
        c.sans_agent()
    c.hub(dict(horloge_ok=None if v else False, decalage_commun=True if trois_bases else None),
          horloge_hub_fausse='oui' if trois_bases else 'inconnu')
    c.recit = ('L\'horloge du hub avance : sa machine n\'est plus synchronisée ; les bases vont bien.',
               'L\'horloge du hub avance, et personne ne surveille la machine ; les bases vont bien.')[v]
    c.dossier(al, noms, 'horloge', 'tres_probable' if trois_bases else 'possible')


def corrections_calculees(c, v):
    a, t, n = c.a, c.a(200, 9000), c.n
    c.hub(dict(ssr_suivi=True), corrections_en_alerte='oui')
    al, noms = [], []
    if v == 0:
        al.append(c.alerte('ssr:source:SSRESSAI1', 'warning', 'ssr', None, t))
        al.append(c.alerte('ssr:failover:groupe-essai', 'warning', 'ssr', None, t - a(15, 40)))
        c.recit = 'Une source SSR s\'est arrêtée ; le hub est passé à la suivante.'
    elif v == 1:
        al.append(c.alerte('ginan:silent', 'warning', 'ginan', None, t))
        c.recit = 'Ginan ne publie plus.'
    elif v in (2, 3):
        t += 1800
        noms = c.groupe(c.prendre(min(n, a(2, 6))), Base(a).met(dict(solutions=0, ecart_h_mm=0, ecart_v_mm=0, part_pm=0)))
        if v == 2:
            al.append(c.alerte('ssr:publish', 'warning', 'ssr', None, t))
        al += [c.alerte('ppp:silent:' + mp, 'warning', 'ppp', mp, t - 1800 + a(0, 60)) for mp in noms]
        c.recit = 'Les corrections SSR se sont arrêtées ; plus aucun calcul PPP n\'aboutit.'
    elif v == 4:
        dh, dv = 5 * a(16, 80), a(-90, 90)
        noms = c.groupe(c.prendre(max(2, (n + 1) // 2)), Base(a).met(
            dict(solutions=a(7, 10), ecart_h_mm=dh, ecart_v_mm=dv, part_pm=1000), position_ecartee='oui'))
        al.append(alerte_flotte(c, 'position', 'critical', noms, t))
        # Une minute plus tôt : chaque base jugée à part, puis NEAR qui n'y croit pas et se tait dès la panne commune.
        al += [c.surveille('moved', 'warning', mp, t + 59, 950 if dh > 200 else 800) for mp in noms]
        al.append(c.alerte('near:antennes', 'warning', 'watch', None, t + 58, t - 2))
        al += [alerte_ppp(c, mp, dh, dv, t + a(700, 1300)) for mp in noms]
        c.hub({}, corrections_en_alerte='non')
        c.recit = 'Les corrections SSR sont fausses ; aucune antenne n\'a bougé.'
    else:
        al.append(c.alerte('ssr:crs:SSRESSAI2', 'warning', 'ssr', None, t))
        c.recit = 'Une source SSR annonce un autre repère que celui attendu.'
    c.dossier(al, noms, 'corrections_calculees', 'tres_probable')


# ------------------------------------------------------------------ les autres genres

def hors_table(c, v):
    a, t = c.a, c.a(300, 20 * 3600)
    mp = None
    simples = (
        ('pairing:pr1.ESSAI0000001', 'warning', 'pairing', False, 'Une Station inconnue demande à être reliée.',
         {'id': 'pr1.ESSAI0000001'}),
        ('vpn:outside:', 'warning', 'vpn', True, 'Une Station se connecte hors du VPN demandé pour sa base.', None),
        ('receiver:update:', 'warning', 'récepteurs', True, 'La mise à jour du récepteur a échoué.',
         {'receiver_update_id': 12, 'state': 'failed'}),
        ('receiver:update-stalled:', 'warning', 'récepteurs', True, 'L\'ordre de mise à jour du récepteur est resté sans suite.',
         {'receiver_update_id': 13}),
        ('host:backup:offsite', 'warning', 'serveur', False, 'Aucune sauvegarde récente hors de la machine.', None),
        ('dns-repartition:essai:serveur-b', 'critical', 'dns_repartition', False,
         'Le serveur de secours ne répond plus au contrôle DNS.', None),
        ('adoption:', 'warning', 'adoption', True, 'Une position adoptée n\'est pas encore diffusée.', None),
        ('transform:', 'warning', 'relais', True,
         'La position de référence ne peut pas être diffusée : hauteur d\'antenne inconnue.', None),
        ('service:probe:essai-near', 'critical', 'service', False, 'La sonde de NEAR ne reçoit rien.',
         {'probe': 'essai-near', 'mountpoint': 'NEAR', 'public_path': True, 'endpoint': 'caster.example.invalid:2101',
          'reasons': ['aucune trame reçue']}),
        ('privacy:rovers', 'warning', 'vie privée', False, 'Des données de rovers ont dépassé leur durée de conservation.', None),
        ('nouveaute:essai:1', 'warning', 'essai', False, 'Une alerte d\'une sorte que l\'IA ne connaît pas.', None),
        ('base:register:', 'warning', 'inscription', True, 'Une nouvelle base attend sa validation.', None),
        ('update-offer:7', 'info', 'maj', True, 'Une mise à jour est proposée à une Station.', None),
        ('agent:proposal:3', 'info', 'ia', True, 'Un compte IA extérieur a déposé une proposition.',
         {'proposal': 3, 'kind': 'station_message'}),
        ('vbs:probe:silent:essai-vbs', 'warning', 'vbs', False, 'La sonde de la station virtuelle ne reçoit rien.', None),
        ('survey-request:4', 'warning', 'station', True, 'Une Station demande qu\'on relance la moyenne de sa position.', None),
        ('pairing-auto:pr1.ESSAI0000003', 'warning', 'pairing', True,
         'Une Station a été reliée toute seule à une nouvelle base ; il reste à le vérifier.', {'id': 'pr1.ESSAI0000003'}))
    if v < len(simples):
        cle, niveau, source, sur_base, c.recit, donnees = simples[v]
        if sur_base:
            nouvelle = cle.startswith(('base:register:', 'pairing-auto:'))
            mp = c.non_suivie() if nouvelle else c.prendre()[0]
            b = Base(a).met(dict(etat='validation' if nouvelle else 'active'))
            c.groupe([mp], b)
        if cle.startswith('pairing-auto:'):
            donnees['mountpoint'] = mp
        al = [c.alerte(cle + mp if cle.endswith(':') else cle, niveau, source, mp, t, donnees=donnees)]
    elif v == len(simples):
        al = tentatives(c, 40, t)
        c.recit = 'Un robot essaie des mots de passe depuis des dizaines d\'adresses.'
    elif v == len(simples) + 1:
        x, y = c.groupe(c.prendre(2), Base(a))
        al = [c.alerte('qc:duplicate:' + z, 'warning', 'qc', z, t - i, donnees={'other': w, 'common': 31, 'equal': 31})
              for i, (z, w) in enumerate(((x, y), (y, x)))]
        c.dossier(al, [x, y], 'hors_table', 'aucune')
        c.recit = 'Le même récepteur est branché sous deux noms.'
        return
    else:
        mp = c.prendre()[0]
        c.groupe([mp], Base(a, False).coupee(a, 700, 'absente').met(
            dict(vue_s=None, reception=None, reception_s=None, latence_24h_ms=None, sats_24h=None, decalage_ms=None)))
        al = [c.alerte('base:silent:' + mp, 'critical', 'base', mp, t)]
        c.recit = 'La base vient d\'être créée ; sa Station n\'a jamais été branchée.'
    c.dossier(al, [mp] if mp else [], 'hors_table', 'aucune')


def tentatives(c, k, t):
    a = c.a
    al = [c.alerte(f'securite:connexion:ip:2001:db8:{i + 1:x}::x', 'warning', 'securite', None, t + a(0, 3000))
          for i in range(k - 2)]
    al.append(c.alerte('securite:leurre:203.0.113.x', 'critical', 'securite', None, t))
    al.append(c.alerte('securite:connexion:compte:inconnu', 'warning', 'securite', None, t + 5))
    return al


def indecidable(c, v):
    a, t = c.a, c.a(200, 9000)
    if v == 5:
        x = c.groupe(c.prendre(2), Base(a))
        al = [alerte_flotte(c, 'flux.internet', 'warning', x, t, ('stations',), total=2)]
        c.recit = 'Deux Stations annoncent une panne d\'internet que le hub ne voit pas.'
        c.dossier(al, x, 'indecidable', 'aucune')
        return
    if v in (6, 7):
        al, noms = toutes_en_retard(c, t)
        if v == 6:
            c.sans_agent()
            c.recit = 'Une ou deux bases en retard, aucune nouvelle de la machine du hub : la liaison ou l\'horloge du hub.'
        else:
            c.hub(dict(decalage_commun=True), horloge_hub_fausse='inconnu')
            c.recit = 'Toutes les bases ont le même retard, mais la machine du hub se dit à l\'heure : les deux se contredisent.'
        c.dossier(al, noms, 'indecidable', 'aucune')
        return
    if v >= 8:
        muette_sans_telemetrie(c, a(130, 160) if v == 11 else age_coupure(a, v != 8), tot=v == 11)
        c.recit = ('La Station, qui n\'envoie pas de télémétrie, n\'a plus de courant.',
                   'La sortie NTRIP de la Station a été arrêtée ; la Station n\'envoie pas de télémétrie.',
                   'Le câble USB du récepteur est débranché ; la Station n\'envoie pas de télémétrie.',
                   'La Station vient de perdre le courant, il y a deux minutes : sa dernière télémétrie est d\'avant.')[v - 8]
        return
    mp = c.prendre()[0]
    b = Base(a, telemetrie=v == 0)
    if v == 0:
        b.met(dict(octet_s=a(40, 400), trous_pm=a(250, 500)), recepteur_parle='non', epoques_manquantes='oui')
        al = [c.surveille('equipment', 'warning', mp, t, 600)]
        c.recit = 'La Station dit que son récepteur se tait, le hub reçoit pourtant ses corrections.'
    elif v == 1:
        b.met(dict(crc_pm=a(20, 60), sats=a(7, 12), sats_24h=a(30, 40), reception='degrade'), trames_abimees='oui',
              satellites_en_baisse='oui', reception_saine='non')
        al = [c.surveille('equipment', 'warning', mp, t, 800),
              c.alerte('qc:crc:' + mp, 'warning', 'qc', mp, t + a(5, 50))]
        c.recit = 'Trames abîmées et satellites perdus ensemble : le câble ou l\'antenne, impossible à dire.'
    elif v == 2:
        voisine = c.groupe(c.prendre(), Base(a))[0]
        b.met(dict(solutions=a(7, 10), ecart_h_mm=a(70, 160), ecart_v_mm=a(-30, 30), part_pm=a(400, 700)))
        al = [c.alerte('hybrid:inconsistent:' + mp, 'warning', 'gnss-ppp', mp, t, donnees={
            'rtk_reference': voisine, 'score_pm': a(20000, 60000), 'threshold_pm': 16266})]
        c.recit = 'Les deux calculs de position se contredisent.'
    elif v == 3:
        # Barème de src/qc.c : 30 (des trames) + 10 (latence de 1 à 2 s) + 5 (aucune position annoncée) + 15 × sats/24.
        sats = a(5, 7)
        lat = a(1050, 1900)
        c.hub(dict(surveillance=False), surveillance_allumee='non')
        b.met(dict(sats=sats, sats_24h=7, latence_ms=lat, latence_24h_ms=lat - a(20, 300), decalage_ms=lat + a(0, 60),
                   ecart_1005_mm=None), satellites_en_baisse='inconnu', position_declaree_ecartee='inconnu')
        al = [c.alerte('qc:score:' + mp, 'warning', 'qc', mp, t, donnees={
            'bandes_pm': 0, 'completude_pm': 0, 'disponibilite_pm': 30000, 'latence_pm': 10000, 'position_pm': 5000,
            'satellites_pm': 15000 * sats // 24})]
        c.recit = 'La note est basse pour plusieurs petites raisons à la fois, et la surveillance est éteinte.'
    else:
        voisine = c.groupe(c.prendre(), Base(a))[0]
        al = [c.alerte('rtk:motion:' + mp, 'warning', 'gnss-ppp', mp, t, donnees={
            'culprit': 'either', 'jump_enu_m_pm': [a(30, 90), a(-90, -30), a(-40, 40)], 'link': f'{mp} <- {voisine}'})]
        c.recit = 'Un saut entre deux bases : le hub ne sait pas laquelle a bougé.'
    c.groupe([mp], b)
    c.dossier(al, [mp], 'indecidable', 'aucune')


def sans_alerte(c, v):
    a = c.a
    if v == 0:
        noms = toutes(c, Base(a).met(dict(reception='horloge', decalage_ms=-a(6000, 3600000), latence_ms=None),
                                     reception_saine='inconnu', latence_haute='inconnu', date_hors_tolerance='oui'))
        c.hub(dict(horloge_ok=False, decalage_commun=True), horloge_hub_fausse='oui')
        c.recit = 'L\'horloge du hub retarde : les corrections semblent venir du futur, et le hub n\'ouvre aucune alerte.'
        c.vraie, certitude = 'horloge', 'tres_probable'
    elif v == 1:
        noms = toutes(c, Base(a).met(dict(telemetrie_s=a(1000, 20000)), telemetrie_fraiche='non', recepteur_parle='inconnu',
                                     sortie_branchee='inconnu'))
        c.recit = ('Le certificat HTTPS réservé aux Stations a expiré et n\'a pas pu être refait : plus aucune télémétrie '
                   'n\'arrive, les corrections passent toujours.')
        c.vraie, certitude = 'service_hub', 'possible'
    else:
        c.sans_agent()
        c.groupe(c.prendre(), Base(a))
        c.recit = 'Le disque du hub se remplit, mais aucun agent ne surveille la machine : le hub ne peut pas le voir.'
        c.vraie = 'service_hub'
        return
    c.constats.append({'bases': noms, 'cause': c.vraie, 'certitude': certitude})


def sans_panne(c, v):
    a, mp = c.a, c.non_suivie() if v == 6 else c.prendre()[0]
    b = Base(a, telemetrie=v != 3, ppp=v in (0, 7, 8, 9))
    vieux = a(3 * JOUR, 60 * JOUR)
    c.recit = ('Tout va bien.', 'Tout va bien, mais chaque mesure est au bord de son seuil.',
               'Une personne a validé une nouvelle base et changé ses réglages ; l\'alerte d\'inscription reste ouverte.',
               'Tout va bien, mais presque rien n\'est mesuré.',
               'La machine du hub a redémarré sans incident ; elle ne se dit pas encore synchronisée, l\'heure est juste.',
               'Une base à cadence lente ; le hub attend la prochaine correction.',
               'Une base archivée et une base en attente de validation, toutes deux arrêtées.',
               'Le hub a corrigé tout seul une position, il y a des jours ; son alerte reste ouverte, tout va bien.',
               'Une antenne remise en place il y a des jours, base rétablie ; deux alertes restent ouvertes, tout va bien.',
               'Une antenne a été touchée il y a des jours, sa position est restée bonne ; l\'alerte reste ouverte.')[v]
    if v == 1:
        b.met(dict(telemetrie_s=179, octet_s=29, connexions_1h=3, latence_ms=499, latence_24h_ms=100, crc_pm=9,
                   trous_pm=199, sats=24, sats_24h=40, solutions=10, ecart_h_mm=50, ecart_v_mm=-50, part_pm=799,
                   ecart_1005_mm=50, decalage_ms=3000, reception_s=24, changee_s=JOUR), position_ecartee='non')
        c.hub(dict(demarre_s=600, qc_s=24, agent_s=599))
    elif v == 2:
        t = a(60, 3000)
        b.met(dict(changee_s=t), changee_par_une_personne='oui')
        c.rien += [changement(c, mp, 'active', t),
                   c.alerte(f'network:adopt:{mp}:{1900000000 - t}', 'info', 'réseau', mp, t, t),
                   c.alerte('base:register:' + mp, 'warning', 'inscription', mp, t + a(600, JOUR))]
    elif v == 3:
        c.sans_agent()
    elif v == 4:
        c.hub(dict(demarre_s=a(130, 590), horloge_ok=False), hub_demarre_recemment='oui', horloge_hub_fausse='inconnu')
    elif v == 5:
        b.met(dict(reception=a.un(('attente', 'mesure'))), reception_saine='inconnu')
    elif v == 6:
        b.met(dict(etat='archived')).coupee(a, a(30 * JOUR, 90 * JOUR))
        c.groupe([c.non_suivie()], Base(a, False).met(dict(etat='validation')).coupee(a, a(900, 90000), 'absente'))
    elif v == 7:
        c.rien.append(c.surveille('action', 'warning', mp, vieux, 950, 'moved'))
    elif v == 8:
        c.rien += [c.surveille('action', 'warning', mp, vieux, 800, 'moved'),
                   c.surveille('action', 'info', mp, vieux - a(20000, 2 * JOUR), 900, 'ok')]
    elif v == 9:
        c.rien.append(c.alerte('decipede:tilt:' + mp, 'warning', 'decipede', mp, vieux))
    c.groupe([mp], b)


def melange(c, v):
    a = c.a
    if v in (0, 1):
        station_coupee(c, 0, a(200, 590))
        muette_sans_telemetrie(c, a(1500, 2400))
        if v:
            sortie_ntrip(c, 2, a(4000, 9000))
        c.recit = f'{2 + v} bases en panne chacune pour sa propre raison, à plus de 10 minutes d\'écart.'
    elif v == 2:
        station_coupee(c, 1)
        service_hub(c, 0)
        c.recit = 'Une Station sans internet et, sans rapport, le disque du hub presque plein.'
    elif v == 3:
        station_coupee(c, 0)
        c.dossier(tentatives(c, 12, a(100, 3000)), [], 'hors_table', 'aucune')
        c.recit = 'Une Station sans courant pendant qu\'un robot essaie des mots de passe.'
    elif v == 4:
        sortie_ntrip(c, 0)
        position(c, 5)
        c.recit = 'Une Station qui n\'envoie plus et, sur une autre base, une antenne déplacée.'
    elif v == 5:
        d = a(20000, 80000)
        station_coupee(c, 1, d)
        c.groupes[0][1].met(dict(source_ouverte=None), source_branchee='inconnu')    # le caster ne le dit plus
        caster_non_joint(c, 2, sauf=1)
        c.recit = 'Une Station muette depuis des heures ; puis le caster s\'arrête.'
    elif v == 6:
        station_coupee(c, 0)
        c.dossier([c.alerte('pairing:pr1.ESSAI0000002', 'warning', 'pairing', None, a(300, 3000),
                            donnees={'id': 'pr1.ESSAI0000002'})], [], 'hors_table', 'aucune')
        c.recit = 'Une base sur deux est muette (ce n\'est pas une panne de groupe) et une Station demande à être reliée.'
    elif v == 7:
        for i in range(20):
            if i % 3 == 2:
                muette_sans_telemetrie(c, a(300, 480))
            else:
                station_coupee(c, 0, a(300, 480))
        c.mention = 'cause_commune_possible'
        c.recit = '20 bases sur 100 tombées en 3 minutes : trop peu pour une panne de groupe, mais le fait est dit.'
    elif v == 8:
        for i in range(27):
            (sortie_ntrip if i % 9 in (1, 3, 5, 7) else station_coupee)(c, 0, 1000 + 700 * i + a(0, 60))
        c.recit = '15 Stations coupées et 12 sorties NTRIP arrêtées, une à une, sur 300 bases : 20 montrées, 7 en nombre.'
    elif v == 9:
        recepteur_cable(c, 2)
        liaison_instable(c, 0)
        c.recit = 'Un câble série abîmé sur une base, une 4G qui décroche sur une autre.'
    elif v == 10:
        panne_groupe(c, 0, reste=1)
        station_coupee(c, 1, a(5000, 9000))
        c.recit = 'Une base muette depuis plus d\'une heure ; puis une panne extérieure en coupe plusieurs autres.'
    elif v == 11:
        antenne_signal(c, 0)
        service_hub(c, 3)
        c.recit = 'Une antenne masquée et, sans rapport, le serveur du hub qui chauffe.'
    elif v == 12:
        muette_sans_telemetrie(c, a(20000, 80000))
        t = a(26, 50)
        c.hub(dict(demarre_s=t), hub_demarre_recemment='oui')
        autres = c.groupe(c.prendre(c.n - 1), Base(a).met(dict(reception='mesure'), reception_saine='inconnu'))
        c.dossier([c.alerte('base:silent:' + x, 'critical', 'base', x, t - 2) for x in autres], autres, 'hub_redemarre',
                  'tres_probable')
        c.recit = 'Une base vraiment muette depuis des heures ; puis le hub redémarre et croit les autres muettes.'
    elif v == 13:
        station_coupee(c, 0)
        corrections_calculees(c, 1)
        c.recit = 'Une Station sans courant et, sans rapport, Ginan qui ne publie plus.'
    else:
        station_coupee(c, 0)
        recepteur_cable(c, 2)
        x, y = c.groupe(c.prendre(2), Base(a))
        c.rien += [c.alerte('base:register:' + x, 'warning', 'inscription', x, a(3 * JOUR, 40 * JOUR)),
                   c.surveille('action', 'warning', y, a(3 * JOUR, 40 * JOUR), 950, 'moved')]
        c.recit = 'Une Station sans courant, un câble abîmé ailleurs, et deux vieilles alertes qui ne demandent plus rien.'


# ------------------------------------------------------------------ le plan : quel scénario, sur quel réseau

TAILLES = (1, 2, 4, 5, 10, 100, 300)
PLAN = {
    # cause : (scénario, nombre de bases), 14 cas chacune
    hub_redemarre: ((0, 1), (1, 2), (2, 4), (3, 5), (0, 10), (1, 100), (2, 300), (3, 1), (0, 2), (1, 4), (2, 5), (3, 10),
                    (2, 1), (0, 5)),
    caster_non_joint: ((0, 1), (1, 2), (2, 4), (3, 5), (0, 300), (1, 100), (2, 1), (3, 2), (0, 5), (1, 10), (2, 10),
                       (3, 1), (1, 4), (0, 100)),
    service_hub: tuple((v, TAILLES[(3 * v + 1) % 7]) for v in range(11)) + ((0, 1), (1, 300), (2, 10)),
    panne_groupe: ((0, 2), (1, 4), (0, 5), (1, 10), (0, 100), (1, 300), (1, 2), (0, 4), (1, 5), (0, 10), (1, 100), (0, 300),
                   (1, 7), (0, 3), (2, 5), (3, 10), (2, 2)),
    station_coupee: ((0, 1), (1, 2), (2, 4), (3, 10), (4, 100), (5, 300), (6, 1), (0, 300), (1, 5), (2, 100), (3, 2),
                     (4, 5), (5, 10), (1, 100)),
    sortie_ntrip: tuple((i % 4, TAILLES[i % 7]) for i in range(14)),
    recepteur_cable: tuple((i % 5, TAILLES[i % 7]) for i in range(14)),
    liaison_instable: tuple((i % 6, TAILLES[(i + 2) % 7]) for i in range(14)),
    antenne_signal: tuple((i % 4, TAILLES[(i + 4) % 7]) for i in range(14)),
    position: ((0, 1), (1, 2), (2, 4), (3, 5), (4, 10), (5, 100), (6, 300), (0, 300), (1, 10), (2, 1), (3, 100), (4, 2),
               (5, 1), (6, 4)),
    horloge: ((0, 1), (0, 2), (1, 4), (0, 5), (1, 10), (0, 100), (1, 300), (1, 3), (0, 4), (1, 5), (0, 10), (1, 7),
              (0, 7), (0, 3)),
    corrections_calculees: ((0, 1), (1, 2), (2, 4), (3, 5), (4, 10), (5, 100), (0, 300), (1, 1), (2, 2), (3, 100), (4, 4),
                            (5, 5), (3, 10), (4, 5)),
}
AUTRES = {
    melange: tuple(enumerate((5, 5, 10, 10, 10, 10, 2, 100, 300, 4, 10, 5, 4, 10, 5))),
    indecidable: ((0, 2), (1, 5), (2, 10), (3, 100), (4, 4), (5, 5), (6, 1), (7, 4), (8, 1), (9, 2), (10, 5), (11, 10),
                  (0, 300), (1, 1), (2, 2), (3, 1), (4, 100), (5, 300), (6, 2), (7, 10), (8, 300), (9, 10), (10, 100),
                  (11, 1)),
    hors_table: tuple((i, (10, 5, 2, 100)[i % 4]) for i in range(20)),
    sans_alerte: ((0, 4), (1, 5), (2, 10), (0, 100), (1, 10), (2, 1)),
    sans_panne: tuple((i % 10, (1, 2, 5, 10, 100, 300)[(i + i // 10) % 6]) for i in range(42)),
}


def fabriquer(graine):
    cas = []
    for genre, plan in [('cause', PLAN), (None, AUTRES)]:
        for f, lignes in plan.items():
            for i, (v, n) in enumerate(lignes, 1):
                nom = f'{f.__name__.replace("_", "-")}-{i:02d}'
                c = Cas(graine, nom, genre or f.__name__, n)
                f(c, v)
                cas.append(c.rendre())
    return {'format': FORMAT, 'nature': 'reglage', 'graine': graine, 'cas': cas}


# ------------------------------------------------------------------ écriture

def texte(doc):
    """JSON à écriture fixe : une ligne par alerte, par groupe de bases et par dossier."""
    def j(o):
        return json.dumps(o, ensure_ascii=False, separators=(', ', ': '))

    def liste(titre, elements, fin, marge='  '):
        if not elements:
            return [f'{marge}{j(titre)}: []{fin}']
        return ([f'{marge}{j(titre)}: ['] + [f'{marge} {j(x)}{"," if i < len(elements) - 1 else ""}'
                                            for i, x in enumerate(elements)] + [f'{marge}]{fin}'])

    out = ['{'] + [f' {j(k)}: {j(doc[k])},' for k in ('format', 'nature', 'graine')] + [' "cas": [']
    for i, cas in enumerate(doc['cas']):
        out.append('  {"nom": ' + j(cas['nom']) + ', "genre": ' + j(cas['genre']) + ',')
        out += [f'  {j(k)}: {j(cas[k])},' for k in ('recit', 'reseau', 'hub')]
        out += liste('bases', cas['bases'], ',') + liste('alertes', cas['alertes'], ',')
        att = cas['attendu']
        out.append('  "attendu": {')
        out += [f'   {j(k)}: {j(att[k])},' for k in ('cause', 'nombre_dossiers', 'nombre_affiches', 'mention')]
        out += liste('dossiers', att['dossiers'], ',', '   ')
        out += [f'   {j(k)}: {j(att[k])},' for k in ('rien_a_faire', 'constats', 'indices_hub')]
        out.append('   "indices_bases": {')
        gs = list(att['indices_bases'].items())
        out += [f'    {j(g)}: {j(e)}{"," if k < len(gs) - 1 else ""}' for k, (g, e) in enumerate(gs)]
        out.append('   }}}' + (',' if i < len(doc['cas']) - 1 else ''))
    return '\n'.join(out + [' ]', '}']) + '\n'


def main():
    ap = argparse.ArgumentParser(description='Cas fabriqués de l\'IA interne (docs/hub-c/ia-interne-protocole.md)')
    ap.add_argument('--ecrire', action='store_true', help='refait le fichier de réglage du dépôt')
    ap.add_argument('--verifier', nargs='?', const='', metavar='FICHIER', help='contrôle un fichier de cas')
    ap.add_argument('--epreuve', action='store_true', help='avec --verifier : le fichier doit être une épreuve')
    ap.add_argument('--graine', type=int, default=GRAINE)
    ap.add_argument('--sortie', metavar='FICHIER', help='écrit des cas de réglage ailleurs')
    o = ap.parse_args()
    if sum((o.ecrire, o.verifier is not None, o.sortie is not None)) != 1:
        ap.error('un seul de --ecrire, --verifier, --sortie')
    if o.ecrire and o.graine != GRAINE:
        ap.error('--ecrire garde la graine du dépôt ; autre graine : --sortie')
    if o.epreuve and not o.verifier:
        ap.error('--epreuve va avec --verifier FICHIER')
    if o.verifier is not None:
        chemin = Path(o.verifier) if o.verifier else FICHIER
        lu = chemin.read_bytes().decode('utf-8')
        if not o.verifier and lu != texte(fabriquer(GRAINE)):
            sys.exit('interne_cas : fichier de réglage périmé ou retouché à la main ; refaire avec --ecrire')
        try:
            doc = json.loads(lu)
        except ValueError as e:
            sys.exit(f'interne_cas : {chemin} illisible : {e}')
    else:
        doc = fabriquer(o.graine)
    if o.epreuve and not (isinstance(doc, dict) and doc.get('nature') == 'epreuve'):
        sys.exit('interne_cas : nature : « epreuve » attendu ; des cas de réglage ne sont pas une épreuve')
    deja = ()
    if o.epreuve:    # aucun cas du réglage, même sous un autre nom
        deja = [signature(c) for c in json.loads(FICHIER.read_bytes().decode('utf-8'))['cas']]
    defauts = controler(doc, deja)
    if defauts:
        sys.exit('interne_cas : ' + '\n  '.join([f'{len(defauts)} défaut(s)'] + defauts[:40]))
    if o.verifier is None:
        (FICHIER if o.ecrire else Path(o.sortie)).write_bytes(texte(doc).encode('utf-8'))
    print(f'interne_cas : {len(doc["cas"])} cas ; ' + ', '.join(f'{k} {v}' for k, v in compter(doc).items()))


if __name__ == '__main__':
    main()
