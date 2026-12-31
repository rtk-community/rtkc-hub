#!/usr/bin/env python3
"""Vérification de bout en bout, étape 3, second volet : Station, rover et hub, tout en C.

Une pile tourne dans l'espace réseau privé de verif_cadre.py : caster, hub (mh-backoffice, mh-poller, mh-qc,
mh-transform), Station et rover. Chaque contrôle juge cette pile seule.

Le caster est le vrai caster du dépôt (caster C23 de la copie épinglée caster/, construit par
scripts/caster-c23.sh). L'adresse NTRIP publique du hub, que la Station
reçoit à l'appairage, est un relais devant ce caster (classe Relais : la sonde réseau du diagnostic
de la Station y est relevée, sans devenir une session du caster). Déroulé :
  0. la Station démarre seule ; par sa page « Relier au hub » : une demande annulée, une adresse où
     rien n'écoute, une machine intercalée entre la Station et le hub (certificat étranger à l'AC
     annoncée, puis AC remplacée), un hub qui a déjà trop de demandes en attente (429), puis la
     demande qui passe une fois la place rendue ;
  1. la Station demande à être reliée, l'opérateur du hub accepte ; la Station enregistre sa
     liaison, confirme, et sort avec le code 76 pour être relancée (contrat 20, voir plus bas) ;
  2. la télémétrie est activée par la page des réglages de la Station ;
  3. la Station pousse son flux au caster du hub avec les identifiants reçus ; s'y branchent : le
     rover (avec son faux récepteur NMEA), un client NTRIP, et la passerelle WebSocket du hub
     (ticket d'un appareil de rover) ;
  4. le faux récepteur de la Station parle : le flux descend toute la chaîne ;
  5. mise à jour de la Station par le hub (contrat 17) : version publiée et signée par le hub, plan
     de déploiement, rien d'installé avant l'accord donné sur la page de la Station, puis
     téléchargement, bascule (code 75), relance par le vrai lanceur
     (deploy/station/station-launcher.sh), confirmation au hub ;
  6. le hub s'arrête : la Station diffuse toujours, puis se relie seule à son retour ;
  7. le hub revient avec le certificat d'une autre AC : la Station le refuse sans lui montrer son
     jeton, et diffuse toujours ; puis le hub retrouve son AC ;
  8. une Station à trois récepteurs : une seule démarche, trois bases, sans rien saisir. Ils sont
     d'abord désactivés dans ses réglages : par code, elle les relie quand même ; par accord, elle
     refuse, et l'utilisateur les active.

Deux façons de relier, reconnues à la réponse de la page de la Station et écrites au journal :
  par accord : adresse et port des Stations (« 127.0.0.1:8443 », la forme que Vigie affiche), un
      clic « Accepter » sur le hub, aucun code ; la Station garde la demande et réessaie seule ;
  par code (Station 1.0.0-rc.2 et avant) : adresse du back-office telle qu'on la copie du
      navigateur, la Station trouve seule celle d'appairage ; l'opérateur saisit le code affiché.
      Limite de cette Station, pas du hub : elle ne relie pas l'adresse que Vigie affiche si son port
      n'est pas 8443, sauf avec « https:// » devant. L'essai lui donne donc cette forme.
La vraie Station publiée se donne telle quelle (programme de l'archive, signature vérifiée avant) :
    make verif-station-chaine-c STATION_C=…/rtkc-station

Vérifié : réponses de la page de la Station et de l'API du hub, octets reçus par le client NTRIP, par la
passerelle WebSocket et par le récepteur du rover, continuité de la réception fenêtre par fenêtre, de la
première époque jusqu'à la mise à jour de la Station, compteurs de la Station et du rover, ce que le hub sait de
la Station (jeton utilisé, télémétrie) et du rover (session, position).

Relevés, sans être jugés, dans build/verif-station-chaine/releve-c.json : états, réponses et tables, valeurs
propres à un passage masquées, pour lire deux passages l'un contre l'autre.

    python3 -I tools/verif_station_chaine.py --c-dir build --caster …/caster --station-c … --rover-c …
"""
import argparse
import collections
import contextlib
import datetime
import hashlib
import json
import math
import os
import re
import shutil
import socket
import ssl
import subprocess
import sys
import threading
import time
import traceback
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]

TOML_STATION = """[station]
name = "Station de la chaine"

[api]
listen = "127.0.0.1:{api}"

[[pipeline]]
id = "base"

[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:{rx}"

[[pipeline.output]]
kind = "tcp_server"
listen = "127.0.0.1:{tcp}"
max_clients = 2
"""

TOML_ROVER = """version = 1

[receiver]
kind = "tcp"
address = "127.0.0.1:{rx}"

[ntrip]
host = "127.0.0.1"
port = {ntrip}
mountpoint = "BASE"
version = 1
gga_interval_s = 1
wait_position_s = 20

[[nmea]]
kind = "tcp_server"
listen = "127.0.0.1:{nmea}"
max_clients = 2

[api]
listen = "127.0.0.1:{api}"

[hub]
url = "http://127.0.0.1:{hub}"
token_file = "{jeton}"
"""

TOML_TROIS = """mode = "pro"

[station]
name = "Station aux trois recepteurs"

[api]
listen = "127.0.0.1:{api}"
"""

TOML_TROIS_CHAINE = """
[[pipeline]]
id = "{id}"
enabled = false

[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:{rx}"

[pipeline.station]
receiver = "{id}"
llh = [44.61, 4.47, 300.0]

[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = {autre}
mountpoint = "{mp}"
password_file = "secrets/c-{mp}"
"""

# (identifiant de la chaîne et modèle du récepteur, nom de base repris de son caster actuel)
TROIS = [('septentrio-mosaic-x5', 'TROIS'), ('um980', 'TROIS2'), ('x20p', 'TROIS4')]
LANCEUR = ICI.parent.parent.parent / 'deploy' / 'station' / 'station-launcher.sh'


def par_accord(reponse):
    """La Station relie-t-elle par simple accord du hub ? Sa page rend alors l'état suivi de la
    demande (`message_code`) ; une Station 1.0.0-rc.2 rend un refus, ou la demande et son code."""
    return isinstance(reponse[1], dict) and 'message_code' in reponse[1]


def suivre(lire, fini, delai, pas=1.0):
    """Relit la page de la Station, comme un navigateur ouvert, jusqu'à ce que `fini(réponse)` soit
    vrai ou que `delai` secondes soient passées ; rend la dernière réponse."""
    limite = time.monotonic() + delai
    while True:
        r = lire()
        if fini(r) or time.monotonic() >= limite:
            return r
        time.sleep(pas)


def etat_demande(reponse):
    return reponse[1].get('state') if reponse[0] == 200 and isinstance(reponse[1], dict) else None


def sans_tirage(texte):
    """Noms des fichiers privés écrits par la Station (« pairing-… », « liaison-… ») sans leurs 32
    chiffres hexadécimaux tirés au hasard ; une empreinte ou un numéro plus long reste tel quel."""
    return re.sub(r'(?<![0-9a-f])[0-9a-f]{32}(?![0-9a-f])', '<identifiant>', texte)


class Emetteur(threading.Thread):
    """Le récepteur simulé des deux Stations, comme un vrai : une époque par seconde, sans trou, chacune
    envoyée à la seconde dont elle porte la date (le hub juge les corrections à son horloge). `envois` :
    (début de l'envoi, retard sur la date de l'époque), en secondes."""

    def __init__(self, epoques, debut, envoyer, pas=1.0):
        super().__init__(daemon=True)
        self.epoques, self.debut, self.envoyer, self.pas = epoques, debut, envoyer, pas
        self.envois, self.verrou, self.fin = [], threading.Lock(), threading.Event()

    def run(self):
        for k, octets in enumerate(self.epoques):
            date = self.debut + k * self.pas
            if self.fin.wait(max(0.0, date - time.time())):
                return
            with self.verrou:
                t = time.time()
                self.envoyer(octets)
                self.envois.append((t, t - date))

    @contextlib.contextmanager
    def silence(self, delai=1.2):
        """Retient les époques le temps d'un relevé, commencé `delai` secondes après la dernière : la
        Station refait sa vue du ciel une fois par seconde. Aucune n'est perdue, elles partent ensuite."""
        n = len(self.envois)
        while self.is_alive() and len(self.envois) == n:
            time.sleep(0.005)
        with self.verrou:
            time.sleep(delai)
            yield


def entre(octets, premiere, derniere):
    """Ce qui a été reçu de la trame `premiere` (comprise) à la trame `derniere` (non comprise) ; vide
    tant que l'une des deux manque."""
    a, b = octets.find(premiere), octets.find(derniere)
    return bytes(octets[a:b]) if 0 <= a < b else b''


def ecoutes(journal, base='BASE'):
    """Instants où le contrôle qualité du hub a commencé à écouter `base`, lus dans son journal."""
    return [datetime.datetime.fromisoformat(m[1]).timestamp() for m in re.finditer(
        rf'(?m)^(\S+Z) +INFO suivi QC de {re.escape(base)} \(', journal)]


def perte_a_la_reecoute(reecoute, fin, bilan, envois):
    """La seule époque absente de cette fenêtre, la première d'une réécoute commencée à `reecoute`, est-elle
    partie pendant que personne n'écoutait ? Il en faut une envoyée avant le début de la fenêtre, au plus une
    demi-seconde avant la réécoute, et que toutes celles envoyées depuis ce début soient comptées, bords
    compris : une époque perdue plus tard manque au compte. Dans le doute (époque envoyée au moment même où
    la fenêtre se ferme, et comptée dans la suivante), la perte n'est pas excusée."""
    recues, debut = bilan.get('recues'), fin - 10
    return (bilan.get('lacunes') == 1 and any(reecoute - 0.5 < t <= debut for t, _ in envois)
            and isinstance(recues, int) and recues >= sum(debut < t <= fin for t, _ in envois))


class Machine(threading.Thread):
    """Gels et charge de la machine d'essai : `gels` (fin, durée) des arrêts de plus d'une demi-seconde d'un fil
    qui ne fait que dormir, `charges` (instant, charge) chaque seconde."""

    def __init__(self, pas=0.05, seuil=0.5):
        super().__init__(daemon=True)
        self.pas, self.seuil, self.gels, self.charges, self.fin = pas, seuil, [], [], threading.Event()

    def run(self):
        avant = time.time()
        while not self.fin.wait(self.pas):
            t = time.time()
            if t - avant > self.pas + self.seuil:
                self.gels.append((t, t - avant - self.pas))
            if not self.charges or t - self.charges[-1][0] >= 1:
                self.charges.append((t, os.getloadavg()[0]))
            avant = t


def arrivees(morceaux, epoques):
    """Instant d'arrivée de chaque époque chez un client : `morceaux`, (instant, octets) reçus dans l'ordre ;
    `epoques`, la première trame de chacune. Rend {rang de l'époque: instant}."""
    recu, bornes = b''.join(x for _, x in morceaux), []
    for t, x in morceaux:
        bornes.append(((bornes[-1][0] if bornes else 0) + len(x), t))
    r, ou, m = {}, 0, 0
    for k, trame in enumerate(epoques):
        i = recu.find(trame, ou)
        if i >= 0:
            ou = i + len(trame)
            while bornes[m][0] < ou:
                m += 1
            r[k] = bornes[m][1]
    return r


def lenteurs(fin, envois, recues, gels, charges):
    """Ce qui a été mesuré de la chaîne et de la machine pendant la fenêtre close à `fin` et juste avant. Dit la
    cause possible d'une fenêtre rouge ; n'excuse rien."""
    # (avant la première époque que ce client a reçue, il n'était pas encore branché)
    ici = [(k, t) for k, (t, _) in enumerate(envois) if fin - 11 < t <= fin and k >= min(recues, default=0)]
    trajets = [recues[k] - t for k, t in ici if k in recues]
    retards = [r for t, r in envois if t - r <= fin and t > fin - 11]
    arrets = [d for t, d in gels if fin - 11 < t - d <= fin or fin - 11 < t <= fin]
    charge = max((c for t, c in charges if fin - 11 < t <= fin), default=None)
    return (f'mesuré : pilote en retard de {max(retards, default=0):.1f} s, trajet Station et caster '
            + (f'{max(trajets):.1f} s' if trajets else 'inconnu') + (f', {len(ici) - len(trajets)} époques jamais arrivées' if len(trajets) < len(ici) else '')
            + f', machine gelée {max(arrets, default=0):.1f} s, charge ' + ('inconnue' if charge is None else f'{charge:.1f}'))


def avant_reecoute(releve):
    """Secondes que personne ne juge : à la réécoute, le hub jette la fenêtre qu'il avait commencée."""
    fenetres = sorted(releve['fenetres'] or [])
    return sum(max(0.0, b - 10 - a) for a, b in zip(fenetres, fenetres[1:]) if any(a - 1 < t <= b - 10 + 0.1 for t in releve['ecoutes'][1:]))


def defauts_continuite(releve, envois, mesurer=None):
    """Continuité de la réception d'une base qui émet sans trou, telle que Vigie la montre. `releve` : ce
    que le hub a en base à `instant` (état, première époque, époques, secondes, incidents et leur début, fin
    de chaque fenêtre de 10 s), `suivi`, l'état et le bilan de chaque fenêtre par son début, relevés tout au
    long de l'essai (le hub ne garde que le dernier), et `ecoutes` (voir la fonction) ; `envois` : voir
    Emetteur. Rend les défauts ; `mesurer(fin)` : texte joint à une fenêtre en défaut (voir lenteurs).

    Chaque fenêtre doit être là, à la suite de la précédente, et « ok ». Exceptions, fenêtre par fenêtre :
      - la première, si l'écoute a commencé plus de 2,4 s avant la première époque (cadence encore inconnue) ;
      - celles que le pilote a lui-même servies en retard (machine d'essai chargée) : retard, irrégularité,
        cadence, silence s'il n'y a rien envoyé ; jamais une perte ni une erreur ;
      - la première après la réécoute : le hub recommence l'écoute d'une base qui reçoit sa référence. Il peut
        y perdre une époque, une seule, partie à cet instant, et l'annoncer. Une seule réécoute.
    Le retard excusé est borné par celui que le pilote a mesuré, une seconde de trajet en plus. Une lenteur née
    après lui, dans la Station, le caster ou le hub, reste un défaut. Ne sont pas jugées : les secondes d'avant la
    réécoute (avant_reecoute, dix au plus), et ce qui suit ce relevé (mise à jour, coupures du hub)."""
    absentes = [c for c in ('instant', 'etat', 'premier', 'recues', 'lacunes', 'mesure', 'sain', 'incidents', 'fenetres', 'suivi',
                            'ecoutes') if c not in releve]
    if absentes:
        return [f'relevé sans {", ".join(absentes)}']
    if not releve['fenetres'] or releve['recues'] is None or not releve['suivi']:
        return ['aucune mesure']
    fenetres, suivi = sorted(releve['fenetres']), releve['suivi']
    debuts = [math.ceil(round(f, 3)) - 10 for f in fenetres]   # arrondi de vigie_relever, migration 0197
    r = []

    # Réécoute : première fenêtre de chaque écoute recommencée pendant l'essai.
    reecoutes = {}
    for t in releve['ecoutes'][1:]:
        if t > fenetres[0] - 12 and (apres := [f for f in fenetres if f - 10 >= t - 0.1]):
            reecoutes[apres[0]] = t
    if len(reecoutes) > 1:
        r.append(f'base réécoutée {len(reecoutes)} fois, une seule réécoute est attendue')

    # Les fenêtres se suivent, de la première époque à l'instant du relevé.
    if fenetres[0] - 10 - envois[0][0] > 90:   # le hub essaie de nouveau une base sans source au plus tard après 60 s
        r.append(f'écoute commencée {fenetres[0] - 10 - envois[0][0]:.0f} s après la première époque')
    for k, (a, b) in enumerate(zip(fenetres, fenetres[1:]), 2):
        t = reecoutes.get(b)
        if abs(b - a - 10) > 2 and not (t is not None and t - a < 12 and b - 10 - t < 3):
            r.append(f'{b - a - 10:.0f} s sans mesure avant la fenêtre {k}')
    if releve['instant'] - fenetres[-1] > 15:
        r.append(f'aucune fenêtre depuis {releve["instant"] - fenetres[-1]:.0f} s')

    # Chaque fenêtre : son état, ses pertes, ses erreurs, ses répétitions, ses dates en avance, sa cadence.
    admis, fautes_vues, sans_bilan, lacunes_admises, attendu, non_saines = {}, [], [], 0, 0, 0
    for k, (debut, f) in enumerate(zip(debuts, fenetres)):
        b = suivi.get(debut)
        duree = 9 if k and debut - debuts[k - 1] == 9 else 10
        # Époques en route pendant cette fenêtre (une demi-seconde de trajet au plus) : le plus long retard.
        tard = max((retard for t, retard in envois if t - retard < f and t > f - 10.5), default=0)
        etats = admis[debut] = {'ok'}
        # Irrégulier : plus de 2,5 s entre deux époques. Le retard du pilote s'ajoute à leur seconde ; sur une
        # machine chargée le trajet peut en prendre une de plus, jamais davantage.
        borne = b is not None and (b.get('intervalle_ms') or 0) <= 2000 + 1000 * tard
        if tard > 0.5 and borne:
            etats |= {'irregulier'}
        if tard > 2 and not any(f - 10.5 < t <= f for t, _ in envois):
            etats |= {'silence', 'attente'}
        elif tard > 2 and borne and (b.get('decalage_ms') or 0) <= 1000 + 1000 * tard:
            etats |= {'retard'}
        partielle = k == 0 and releve['premier'] is not None and releve['premier'] > f - 7.6
        if partielle:
            etats |= {'mesure', 'degrade'}
        if b is None:
            sans_bilan.append(k + 1)
            attendu += duree
            continue
        perte = f in reecoutes and perte_a_la_reecoute(reecoutes[f], f, b, envois)
        if perte:
            etats |= {'pertes'}
            lacunes_admises += 1
        fautes = {c: b.get(c) for c in ('crc', 'repetitions', 'futures') if b.get(c) != 0}
        if b.get('etat') not in etats:
            fautes['etat'] = b.get('etat')
        if b.get('lacunes', 'absentes') != 0 and not perte and not (partielle and 'lacunes' in b and b['lacunes'] is None):
            fautes['lacunes'] = b.get('lacunes', 'absentes')
        if b.get('pas') != 1000 and k > 0 and tard <= 2:   # cadence apprise pendant la première fenêtre
            fautes['pas'] = b.get('pas')
        if fautes:
            fautes_vues.append(f'fenêtre {k + 1} : {fautes}' + (f' ({mesurer(f)})' if mesurer else ''))
        if b.get('etat') not in ('mesure', 'attente'):   # états que le hub ne compte pas dans le temps mesuré
            attendu += duree
            non_saines += duree if b.get('etat') in etats - {'ok', 'irregulier'} else 0

    if releve['etat'] != 'ok':
        r.append(f'état « {releve["etat"]} » au lieu de « ok » (décalage {releve.get("decalage_ms")} ms)')
    envoyees = sum(any(f - 10 < t <= f for f in fenetres) for t, _ in envois)
    if abs(releve['recues'] - envoyees) > 3:   # bords des fenêtres
        r.append(f'{releve["recues"]} époques comptées pour {envoyees} envoyées')
    if releve['lacunes'] != lacunes_admises:
        r.append(f'{releve["lacunes"]} époques manquantes, {lacunes_admises or "aucune"} à la réécoute')
    if releve['mesure'] < 60 or abs(releve['mesure'] - attendu) > 1:
        r.append(f'{releve["mesure"]} s mesurées pour {attendu} s de fenêtres')
    if releve['sain'] < releve['mesure'] - non_saines:
        r.append(f'{releve["sain"]} s saines sur {releve["mesure"]} s mesurées')
    if autres := [x for x in releve['incidents'] or [] if x[0] not in admis.get(x[1], ())]:
        r.append(f'incidents : {autres}')
    if sans_bilan:
        r.append(f'fenêtres sans bilan : {sans_bilan}')
    if inconnues := sorted(set(suivi) - set(debuts)):
        r.append(f'bilans sans fenêtre : {inconnues}')
    return r + fautes_vues


def defauts_surveillance(mesures, instant, fenetres):
    """Satellites et époques absentes que la surveillance du hub retient pour une base (`mesures`), à `instant` :
    ce doivent être les moyennes des fenêtres du contrôle qualité des dix minutes d'avant, `fenetres` :
    (fin, satellites, époques, durée). La dernière close peut ne pas y être encore. Rend les défauts."""
    vues = [f for f in sorted(fenetres) if instant - 600 < f[0] <= instant]
    for n in (len(vues), len(vues) - 1):
        if n > 0:
            sats = sum(f[1] for f in vues[:n]) / n
            trous = max(0.0, 1 - sum(f[2] for f in vues[:n]) / sum(f[3] for f in vues[:n]))
            if all(isinstance(x, (int, float)) and abs(x - voulu) < 1e-6 for x, voulu in (
                    (mesures.get('sats'), sats), (mesures.get('epoch_gap_ratio'), trous))):
                return []
    return [f'{mesures} pour les fenêtres {vues[-3:]} ({len(vues)} en tout)']


def type_rtcm(trame):
    return (trame[3] << 4) | (trame[4] >> 4)


def defauts_corrections(etat, envoyees, servis, tete=0):
    """Compteurs de corrections du rover. `envoyees` : trames émises jusqu'à cet instant par le récepteur de la
    Station, dans l'ordre ; `servis` : octets que le caster dit avoir servis à ce rover, dont `tete` octets
    d'en-têtes. Le rover reçoit tout ce qui part après son branchement : il doit avoir compté exactement les
    dernières trames émises, à la dernière époque près. Rend les défauts ; sans défaut, remplace ces compteurs
    (« <vérifié> ») : le nombre d'époques reçues dépend de l'instant du branchement."""
    try:
        c, r = etat['corrections'], etat['receiver']
        n, octets, types = c['frames_in'], c['bytes_in'], c['types']
        k = max(i for i, t in enumerate(envoyees) if type_rtcm(t) == 1077)   # début de la dernière époque
        epoque = sum(map(len, envoyees[k:]))
        defauts = []
        if not any(0 < n <= fin and sum(map(len, envoyees[fin - n:fin])) == octets
                   and collections.Counter(str(type_rtcm(t)) for t in envoyees[fin - n:fin]) == types for fin in (len(envoyees), k)):
            defauts.append(f'{n} trames, {octets} octets, types {types} : pas les dernières trames émises')
        if servis is None or servis - tete - octets not in (0, epoque):
            defauts.append(f'{octets} octets reçus pour {servis} servis par le caster, dont {tete} d\'en-têtes')
        for quoi, combien, total, marge in (('trames transmises', c['frames_forwarded'], n, len(envoyees) - k),
                                            ('trames écrites', r['rtcm_frames_written'], n, len(envoyees) - k),
                                            ('octets écrits', r['rtcm_bytes_written'], octets, epoque)):
            if not 0 <= total - combien <= marge:
                defauts.append(f'{combien} {quoi} pour {total} reçus')
    except (KeyError, TypeError, ValueError) as x:
        return [f'état du rover incomplet : {x!r}']
    if not defauts:
        for ou, cles in ((c, ('frames_in', 'bytes_in', 'types', 'frames_forwarded')), (r, ('rtcm_frames_written', 'rtcm_bytes_written'))):
            ou.update(dict.fromkeys(cles, '<vérifié>'))
    return defauts


def defauts_charge(etat):
    """Avis de la Station sur la charge de sa machine, ici celle de l'essai : il doit être là si, et seulement
    si, la charge qu'elle donne passe une fois et demie le nombre de cœurs, et la citer. Rend les défauts ;
    sans défaut, retire cet avis de l'état, et avec lui le niveau qu'il était seul à donner."""
    try:
        cap = etat['capacity']
        charge, coeurs = cap['machine']['load1'], cap['machine']['cores']
        avis = [x for x in cap['reasons'] if x.startswith('processeur saturé')]
        m = re.fullmatch(r'processeur saturé : charge (\d+\.\d) pour (\d+) cœur\(s\)', avis[0]) if len(avis) == 1 else None
        voulu = isinstance(charge, (int, float)) and charge / max(coeurs, 1) > 1.5
        if len(avis) != voulu or (avis and (not m or abs(float(m[1]) - charge) > 0.051 or int(m[2]) != coeurs)):
            return [f'charge {charge} pour {coeurs} cœurs, avis {avis}']
        if avis:
            if cap['level'] == 'ok' or cap['title'] == 'La machine suffit' or not cap['recommendation']:
                return [f'avis {avis} sans niveau, titre ou conseil']
            cap['reasons'] = [x for x in cap['reasons'] if x not in avis]
            if not cap['reasons']:
                cap.update(level='ok', title='La machine suffit', recommendation=None)
    except (KeyError, TypeError, AttributeError) as x:
        return [f'état de la Station incomplet : {x!r}']
    return []


class Suivi(threading.Thread):
    """Relève le dernier bilan de réception du hub plus souvent qu'il ne change (toutes les 10 s) : `lire`
    rend (début de la fenêtre, bilan), ou None. `bilans` les garde tous, par début. Une lecture qui échoue
    n'arrête pas le relevé ; une fenêtre manquée se voit dans defauts_continuite."""

    def __init__(self, lire, pas=3.0):
        super().__init__(daemon=True)
        self.lire, self.pas, self.bilans, self.fin = lire, pas, {}, threading.Event()

    def run(self):
        while not self.fin.is_set():
            try:
                vu = self.lire()
            except (RuntimeError, subprocess.TimeoutExpired) as x:
                print(f'bilan de réception non lu : {x}', flush=True)
                vu = None
            if vu:
                self.bilans[vu[0]] = vu[1]
            self.fin.wait(self.pas)


class Intercalee:
    """Machine intercalée entre la Station et le hub : elle termine le TLS avec son propre
    certificat (sa propre AC) et relaie chaque requête au vrai hub. `reecrire` : elle remplace aussi
    l'AC annoncée par le hub par la sienne, pour que son certificat soit accepté. Garde la liste des
    requêtes que la Station lui a confiées."""

    def __init__(self, dossier, port_hub, reecrire):
        self.port_hub, self.reecrire, self.appels, self.fin = port_hub, reecrire, [], threading.Event()
        dossier.mkdir(parents=True, exist_ok=True)
        d = str(dossier)

        def run(*a):
            subprocess.run(list(a), check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        run('openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', f'{d}/ac.key', '-out', f'{d}/ac.pem',
            '-days', '2', '-subj', '/CN=AC de la machine intercalee')
        run('openssl', 'req', '-newkey', 'rsa:2048', '-nodes', '-keyout', f'{d}/f.key', '-out', f'{d}/f.csr', '-subj', '/CN=127.0.0.1')
        (dossier / 'ext.cnf').write_text('subjectAltName=IP:127.0.0.1\nbasicConstraints=critical,CA:FALSE\n'
                                         'keyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n')
        run('openssl', 'x509', '-req', '-in', f'{d}/f.csr', '-CA', f'{d}/ac.pem', '-CAkey', f'{d}/ac.key', '-CAcreateserial',
            '-out', f'{d}/f.pem', '-days', '2', '-extfile', f'{d}/ext.cnf')
        self.ca_pem = (dossier / 'ac.pem').read_text()
        der = ssl.PEM_cert_to_DER_cert(self.ca_pem)
        self.empreinte = hashlib.sha256(der).hexdigest()
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.ctx.load_cert_chain(f'{d}/f.pem', f'{d}/f.key')
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(16)
        self.s.settimeout(0.3)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.fin.is_set():
            try:
                c, _ = self.s.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    @staticmethod
    def _message(lire):
        """Tête et corps (Content-Length) d'un message HTTP ; None si la connexion se ferme avant."""
        x = b''
        while b'\r\n\r\n' not in x:
            y = lire(65536)
            if not y:
                return None
            x += y
        tete, _, corps = x.partition(b'\r\n\r\n')
        n = 0
        for l in tete.split(b'\r\n')[1:]:
            k, _, v = l.partition(b':')
            if k.strip().lower() == b'content-length':
                n = int(v.strip())
        while len(corps) < n:
            y = lire(65536)
            if not y:
                break
            corps += y
        return tete, corps[:n]

    def _servir(self, c):
        try:
            c.settimeout(20)
            tls = self.ctx.wrap_socket(c, server_side=True)
        except (OSError, ssl.SSLError):
            c.close()
            return
        try:
            while not self.fin.is_set():
                m = self._message(tls.recv)
                if m is None:
                    return
                tete, corps = m
                lignes = tete.split(b'\r\n')
                methode, chemin = lignes[0].split(b' ')[:2]
                self.appels.append(f'{methode.decode()} {chemin.decode()}')
                # Relais au vrai hub, une connexion par requête.
                en_tetes = [l for l in lignes[1:] if l.split(b':')[0].strip().lower() not in (b'connection', b'host')]
                en_tetes += [f'Host: 127.0.0.1:{self.port_hub}'.encode(), b'Connection: close']
                amont = ssl._create_unverified_context().wrap_socket(
                    socket.create_connection(('127.0.0.1', self.port_hub), timeout=20), server_hostname='127.0.0.1')
                amont.sendall(lignes[0] + b'\r\n' + b'\r\n'.join(en_tetes) + b'\r\n\r\n' + corps)
                r = self._message(amont.recv)
                amont.close()
                if r is None:
                    return
                rt, rc = r
                try:
                    j = json.loads(rc)
                except ValueError:
                    j = None
                if isinstance(j, dict) and isinstance(j.get('pairing_url'), str):
                    # Annonce du hub : la machine intercalée s'y présente comme l'adresse d'appairage.
                    j['pairing_url'] = f'https://127.0.0.1:{self.port}'
                    rc = json.dumps(j).encode()
                if self.reecrire:
                    if isinstance(j, dict) and 'ca_pem' in j:
                        avant = str(j.get('ca_fingerprint_sha256') or '')
                        e = self.empreinte
                        if ':' in avant:
                            e = ':'.join(e[i:i + 2] for i in range(0, len(e), 2))
                        if avant.upper() == avant and avant.lower() != avant:
                            e = e.upper()
                        j['ca_pem'], j['ca_fingerprint_sha256'] = self.ca_pem, e
                        rc = json.dumps(j).encode()
                rl = [l for l in rt.split(b'\r\n') if l.split(b':')[0].strip().lower() not in (b'content-length', b'connection')]
                tls.sendall(b'\r\n'.join(rl) + f'\r\nContent-Length: {len(rc)}\r\n\r\n'.encode() + rc)
        except (OSError, ssl.SSLError, ValueError):
            pass
        finally:
            try:
                tls.close()
            except OSError:
                pass

    def fermer(self):
        self.fin.set()
        self.s.close()


class Relais:
    """Relais TCP entre la Station et le caster de sa pile (adresse NTRIP publique du hub,
    HUB_PUBLIC_CASTER_PORT, que l'appairage donne à la Station). Une connexion qui envoie des octets
    est transmise telle quelle au caster, dans les deux sens. Une connexion fermée sans un octet,
    la sonde réseau du diagnostic de la Station (st_diag.c, toutes les 60 s : connexion TCP vide),
    est comptée ici et ne va pas au caster : celui-ci la listait comme un client sans point de
    montage le temps de lire sa fin, et le relevé des 5 s du hub la gardait ou non selon l'instant
    (sessions « client » fermées en plus dans une pile, verif-station-chaine du 17/12/2026). Le
    pilote vérifie que la sonde est bien arrivée (`vides`)."""

    def __init__(self):
        self.amont = None
        self.vides = self.transmises = 0
        self.verrou = threading.Lock()
        self.fin = threading.Event()
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(64)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.fin.is_set():
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    @staticmethod
    def _pomper(a, b):
        try:
            while True:
                x = a.recv(65536)
                if not x:
                    break
                b.sendall(x)
        except OSError:
            pass
        try:
            b.shutdown(socket.SHUT_WR)
        except OSError:
            pass

    def _servir(self, c):
        u = None
        try:
            premier = c.recv(65536)
            if not premier:
                with self.verrou:
                    self.vides += 1
                return
            u = socket.create_connection(('127.0.0.1', self.amont), timeout=20)
            u.settimeout(None)
            u.sendall(premier)
            with self.verrou:
                self.transmises += 1
            t = threading.Thread(target=self._pomper, args=(u, c), daemon=True)
            t.start()
            self._pomper(c, u)
            t.join()
        except OSError:
            pass
        finally:
            for x in (c, u):
                if x is not None:
                    try:
                        x.close()
                    except OSError:
                        pass

    def fermer(self):
        self.fin.set()
        self.s.close()


def phrase(corps):
    cs = 0
    for b in corps.encode():
        cs ^= b
    return f'${corps}*{cs:02X}\r\n'.encode()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--c-dir', required=True, help='programmes du hub (build)')
    ap.add_argument('--caster', required=True)
    ap.add_argument('--station-c', required=True)
    ap.add_argument('--rover-c', required=True)
    ap.add_argument('--secondes', type=int, default=30, help='durée du flux mesuré (une époque par seconde)')
    args = ap.parse_args()
    os.environ['BANC_DIR'] = os.environ.get('VERIF_DIR', '/var/tmp/hubc-verif4')
    import banc
    import compare_qc_service as qcs
    import verif_cadre as cadre
    import verif_hub_complet as vhc
    import verif_station as vs
    import essai_publication as pub
    cadre.entrer_espace(__file__)

    class RecepteurRover(vs.Ecoute):
        """Faux récepteur du rover : une position NMEA (RMC et GGA, solution fixe) par seconde ;
        garde ce que le rover lui écrit (les corrections RTCM reçues du caster)."""

        def __init__(self, port):
            self.recu, self.secondes, self.octets = bytearray(), 0, 0
            super().__init__(port)

        def servir(self, c):
            c.settimeout(0.2)
            k, prochain = 0, time.time()
            while not self.fin.is_set():
                if time.time() >= prochain:
                    t = f'1200{k % 60:02d}.00'
                    deux = (phrase(f'GNRMC,{t},A,4500.60000,N,00300.60000,E,0.010,,281126,,,R,V')
                            + phrase(f'GNGGA,{t},4500.60000,N,00300.60000,E,4,12,0.60,310.000,M,48.000,M,1.0,0001'))
                    self.octets = len(deux)
                    self.secondes += 1
                    c.sendall(deux)
                    k += 1
                    prochain += 1.0
                try:
                    x = c.recv(65536)
                except socket.timeout:
                    continue
                if not x:
                    return
                self.recu += x

    class Temoin(vhc.Rover):
        """Client NTRIP du pilote, branché jusqu'au bout : note l'instant de chaque morceau reçu."""

        def __init__(self, *a):
            self.morceaux = []
            super().__init__(*a)

        def _lire(self):
            while not self.arret:
                try:
                    x = self.s.recv(65536)
                except socket.timeout:
                    continue
                except OSError:
                    return
                if not x:
                    return
                self.morceaux.append((time.time(), x))

    class RecepteurStation(vs.Ecoute):
        """Faux récepteur de la Station, piloté : le pilote lui confie chaque morceau, envoyé à la
        connexion en cours (la Station se rebranche à chaque relance)."""

        def __init__(self, port):
            self.conn = None
            super().__init__(port)

        def servir(self, c):
            self.conn = c
            c.settimeout(0.5)
            try:
                while not self.fin.is_set() and self.conn is c:
                    try:
                        if not c.recv(4096):
                            return
                    except socket.timeout:
                        continue
            finally:
                if self.conn is c:
                    self.conn = None

        def envoyer(self, octets):
            # Quatre trames à la fois, 5 ms entre deux envois : comme un récepteur sur sa liaison série,
            # pas un paquet d'un coup (le rover écarte des trames quand sa file déborde).
            fr = qcs.trames(octets)
            try:
                for i in range(0, len(fr), 4):
                    if self.conn:
                        self.conn.sendall(b''.join(fr[i:i + 4]))
                    time.sleep(0.005)
            except OSError:
                pass

    class Programme:
        """La Station ou le rover d'une pile, relançable (la Station sort avec le code 76, ou 75
        après une mise à jour, quand elle demande à être relancée)."""

        def __init__(self, nom, cmd, dossier):
            self.nom, self.cmd, self.d, self.proc = nom, [str(c) for c in cmd], dossier, None
            self.env = {'PATH': '/usr/bin:/bin', 'HOME': str(dossier), 'RUST_LOG': 'info',
                        'STATION_BASE_DIR': str(dossier), 'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1',
                        'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1', **vs.HORLOGE}

        def lancer(self):
            self.journal = (self.d / f'{self.nom}.log').open('ab')
            self.proc = subprocess.Popen(self.cmd, cwd=self.d, stdout=self.journal, stderr=subprocess.STDOUT, env=self.env)

        def attendre_fin(self, delai):
            try:
                return self.proc.wait(timeout=delai)
            except subprocess.TimeoutExpired:
                return None

        def arreter(self):
            if self.proc and self.proc.poll() is None:
                self.proc.terminate()
                try:
                    self.proc.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
                    self.proc.wait(timeout=5)
            return self.proc.returncode if self.proc else None

        def texte(self):
            f = self.d / f'{self.nom}.log'
            return f.read_text(errors='replace') if f.exists() else ''

    def attendre_http(port, chemin='/health', delai=30):
        fin = time.time() + delai
        while time.time() < fin:
            if vs.http(port, 'GET', chemin, delai=2)[0]:
                return True
            time.sleep(0.1)
        return False

    d_c = Path(args.c_dir).resolve()
    args.c = str(d_c / vhc.PROGRAMMES['c']['backoffice'])
    args.rust_dir, args.rust, args.hub_c_partout = None, args.c, True   # lus par verif_cadre et verif_hub_complet
    args.caster = str(Path(args.caster).resolve())
    args.poller = args.hubctl_rust = args.hubctl_c = None
    args.sans_poller = args.temoin = False
    programme_station, programme_rover = Path(args.station_c).resolve(), Path(args.rover_c).resolve()
    # Tout est sur 127.0.0.1 : aucune adresse de pair posée sur la boucle locale.
    pil = cadre.ouvrir(args, {}, conteneur=False, pairs=False)
    pil.rg_bases['tables_fond'] = list(pil.rg_bases['tables_fond']) + vhc.TABLES_HORLOGE + ['station_advice_state']
    AMORCE, SUITE, RESTE = 60, 330, 900   # secondes laissées à chaque étape du flux, au plus
    piles, progs, interrompu = [], [], None
    fini = False

    def verifier(p, ok, quoi, detail=''):
        p.e.verifs.append((quoi, bool(ok), quoi, '' if ok else str(detail)[:500]))
        if not ok:
            p.defauts.append(f'{quoi} — {str(detail)[:500]}')

    def sans_reponses_du_hub(v):
        """État de la Station : les réponses du hub qu'elle garde (`resources`) portent des mesures
        du contrôle qualité et des numéros de session du caster, propres à l'instant ; n'en reste ici
        que la liste. Événements reçus du hub :
        sans les « constats du flux », recalculés chaque minute, ni les numéros qu'ils décalent."""
        if isinstance(v, dict):
            r = {}
            for k, x in v.items():
                if k == 'resources' and isinstance(x, dict):
                    r[k] = sorted(x)
                elif k == 'events' and isinstance(x, list):
                    r[k] = [dict(sans_reponses_du_hub(ev), seq='<compte>') for ev in x
                            if isinstance(ev, dict) and ev.get('type') != 'advice_changed']
                elif k == 'event_cursor':
                    r[k] = '<compte>'
                elif k == 'hub_notices' and isinstance(x, list):
                    # Avis du hub montrés par la Station : mêmes « constats du flux » écartés (affichés
                    # au journal, voir plus bas) ; `since` : instant de l'avis.
                    r[k] = [dict(a, since='<instant>') for a in x if isinstance(a, dict) and a.get('kind') != 'advice']
                else:
                    r[k] = sans_reponses_du_hub(x)
            return r
        if isinstance(v, list):
            return [sans_reponses_du_hub(x) for x in v]
        return v

    def port_neuf(p):
        """Un port libre que cette pile n'a pas déjà donné à un autre rôle (les ports sont remplacés
        par leur rôle dans les relevés : deux rôles ne partagent pas un numéro)."""
        while True:
            port = vs.port_libre()
            if port not in p.ports.values() and port not in (p.h.port, p.h.port_tls, p.ntrip, p.relais.port):
                return port

    def page(p, chemin, corps=None, delai=40, api=None):
        """Une action sur la page locale de la Station (session ouverte)."""
        return vs.http(api or p.ports['api'], 'POST', chemin, corps if corps is not None else {}, auth=True, delai=delai)

    def sans_code(r):
        if isinstance(r[1], dict) and isinstance(r[1].get('code'), str) and re.fullmatch(r'[0-9A-Z]{4}-[0-9A-Z]{4}', r[1]['code']):
            return (r[0], dict(r[1], code='<code>'))
        return r

    def demander_liaison(p, adresse, **corps):
        """Le bouton « Relier » de la page de la Station, avec l'adresse tapée."""
        api = corps.pop('api', None)
        return page(p, '/api/pairing/start', dict({'url': adresse}, **(corps or {'pipeline': 'base'})), delai=60, api=api)

    def adresse_stations(p):
        """L'adresse et le port que Vigie donne à taper sur les Stations."""
        return f'127.0.0.1:{p.h.port_tls}'

    def suivi(p, fini, delai, api=None):
        """Suit la demande sur la page de la Station jusqu'à `fini(état)`, ou jusqu'à ce qu'elle réponde
        autre chose que 200."""
        return suivre(lambda: page(p, '/api/pairing/poll', api=api), lambda r: r[0] != 200 or fini(etat_demande(r)), delai)

    def liaison_enregistree(p, api=None):
        """L'opérateur vient d'accepter : la Station vient chercher sa liaison. Par accord, elle relit le
        hub toutes les trois secondes au plus vite, tant que sa page est ouverte."""
        return suivi(p, lambda etat: etat not in ('pending', 'waiting', 'confirming'), 60 if p.accord else 0, api)

    def refuser_les_demandes(p, quand):
        """L'opérateur refuse tout ce qui attend."""
        ids = p.e.sql(p.h, "SELECT id FROM pairing_requests WHERE state = 'pending' ORDER BY created_at, name")
        for k, ident in enumerate(i for i in ids.split('\n') if i):
            p.e.http(p.h, 'POST', f'/api/v1/pairing/{ident}/refuse', jeton=p.jwt, json={}, masques=('id',),
                     nom=f'{quand} : refus par l\'opérateur de la demande en attente n° {k + 1}')
        demandes(p, f'{quand}, après les refus de l\'opérateur')

    def demandes(p, quand):
        """Les demandes d'appairage vues par le hub : état, qui a décidé, aléa de la Station révélé ou
        non, code calculé ou non."""
        v = p.e.sql(p.h, "SELECT concat_ws(' | ', name, state, coalesce(decided_by, '-'), "
                         "CASE WHEN station_nonce IS NULL THEN 'aléa non révélé' ELSE 'aléa révélé' END, "
                         "CASE WHEN code IS NULL THEN 'sans code' ELSE 'code calculé' END) "
                         "FROM pairing_requests ORDER BY created_at, name")
        p.e.note(f'{quand} : demandes d\'appairage vues par le hub', v.split('\n') if v else [])
        return v.split('\n') if v else []

    def liaison_vue(p):
        r = vs.http(p.ports['api'], 'GET', '/api/status', auth=True, delai=10)
        hub = r[1].get('hub') if isinstance(r[1], dict) else None
        return hub if isinstance(hub, dict) else {}

    def sortie_caster(p):
        """État de la sortie de la Station vers le caster du hub."""
        r = vs.http(p.ports['api'], 'GET', '/api/status', auth=True, delai=10)
        try:
            return next(o.get('state') for o in r[1]['pipelines'][0]['outputs'] if o.get('kind') == 'ntrip')
        except (KeyError, IndexError, StopIteration, TypeError):
            return None

    def flux_servi(p, secondes=6):
        """Octets reçus par un client NTRIP neuf du caster du hub pendant `secondes`."""
        c = vhc.Rover(p.ntrip, 'BASE', vhc.gga(45.02, 3.02))
        time.sleep(secondes)
        c.fermer()
        return len(c.recu)

    def note(p, nom, valeur):
        ports = dict(p.ports, hub=p.h.port, hub_tls=p.h.port_tls, caster=p.ntrip, caster_public=p.relais.port)
        v = vs.masquer(vs.sans_taille_gzip(sans_reponses_du_hub(json.loads(json.dumps(valeur)))))
        # Valeurs propres à un passage :
        # (clé de publication et identité du hub : tirées par chaque hub ; `backup` : nom de la copie
        # des réglages, daté ; `sentences_sent` : phrases NMEA servies jusqu'à l'instant de la lecture)
        # (`mem_available_mb`, `load1` : mémoire libre et charge de la machine d'essai à l'instant de la
        # lecture ; `gga_sent` : positions envoyées au caster par le rover, une par seconde, jusqu'à cet instant)
        v = cadre.masquer_valeurs(v, cles_en_plus=('backup', 'sentences_sent', 'hub_instance_id', 'mem_available_mb', 'load1',
                                                   'gga_sent'))
        p.e.note(nom, vs.roles(v, ports))

    try:
        pil.n_essai += 1
        # Adresse NTRIP publique du hub : le relais, devant son caster (voir Relais).
        relais = Relais()
        piles.append(vhc.Pile(pil, cadre, banc, 'c', args, tls='127.0.0.1', nom='station_rover',
                              env={'HUB_TLS_SANS': '127.0.0.1', 'HUB_PUBLIC_CASTER_PORT': str(relais.port),
                                   'ESSAI_PUBLICATION': pub.PUBLIQUE}))
        relais.amont = piles[0].ntrip
        piles[0].relais = relais
        # Contrôle qualité et relais du hub, comme en service : la Station lit l'état de son flux au
        # hub (`/station/status`), que le contrôle qualité alimente, et n'envoie sa télémétrie qu'ensuite.
        for p in piles:
            p.lancer_services()
        time.sleep(6)   # premier tour des tâches de fond passé (voir verif_hub_complet.py)

        # 1. La Station démarre seule, puis demande à être reliée par sa page locale (HTTPS du hub).
        def station(p):
            d = p.e.racine / 'station'
            d.mkdir()
            p.ports = {k: vs.port_libre() for k in ('api', 'rx', 'tcp', 'rover_rx', 'rover_api', 'rover_nmea')}
            (d / 'station.toml').write_text(TOML_STATION.format(**p.ports))
            p.rx = RecepteurStation(p.ports['rx'])
            p.station = Programme('station', [programme_station, '--config', d / 'station.toml'], d)
            # Seule la cible de banc de la Station lit cette clé publique d'essai.
            if programme_station.name == 'rtkc-station-publication':
                p.station.env['ESSAI_PUBLICATION'] = pub.PUBLIQUE
            progs.append(p.station)
            p.station.lancer()
            verifier(p, attendre_http(p.ports['api']), 'la Station démarre', p.station.texte()[-300:])
            api = p.ports['api']
            note(p, 'Station : premier mot de passe', vs.http(api, 'POST', '/api/login/setup', {'password': vs.MDP}))
            r = p.e.http(p.h, 'POST', '/api/v1/auth/login', json={'username': 'admin', 'password': pil.st['admin_password']})
            p.jwt = r.g('token')
        vhc.tous(piles, station)

        # 0 a. Demande annulée sur la Station : le hub en est prévenu (essai Rust
        #      `annuler_sur_la_station_previent_le_hub`). La première réponse dit comment cette Station
        #      se relie : par accord, ou avec un code à recopier (voir l'en-tête).
        def annulation(p):
            r = demander_liaison(p, f'https://{adresse_stations(p)}')
            p.accord = par_accord(r)
            print(f'liaison de la Station : ' + ('par accord' if p.accord else 'par code'), flush=True)
            verifier(p, etat_demande(r) == 'pending', 'demande ouverte depuis l\'adresse HTTPS et le port des Stations', r)
            verifier(p, isinstance(r[1], dict) and ('code' in r[1]) != p.accord,
                     'la Station ne montre un code à recopier que si le hub doit le demander', r)
            note(p, 'annulation : demande ouverte', sans_code(r))
            r = page(p, '/api/pairing/cancel')
            verifier(p, etat_demande(r) == 'cancelled', 'annulation sur la Station : « cancelled »', r)
            note(p, 'annulation : réponse de la Station', r)
            vues = demandes(p, 'après l\'annulation')
            verifier(p, len(vues) == 1 and '| cancelled | station |' in vues[0], 'le hub a reçu l\'annulation, décidée par la Station', vues)
            r = page(p, '/api/pairing/poll')
            verifier(p, r[0] == 404 and isinstance(r[1], dict) and r[1].get('code') == 'no_pairing', 'suivi après annulation : 404 no_pairing', r)
            note(p, 'annulation : suivi ensuite', r)
            # Adresse sans « https:// » : celle des Stations, ou celle du back-office quand la Station
            # sait en déduire l'autre.
            for quoi, adresse in ([('adresse et port des Stations', adresse_stations(p))] if p.accord else
                                  [('adresse du back-office (la Station trouve l\'adresse d\'appairage)', f'127.0.0.1:{p.h.port}'),
                                   ('adresse du back-office avec http://', f'http://127.0.0.1:{p.h.port}')]):
                r = demander_liaison(p, adresse)
                verifier(p, etat_demande(r) == 'pending', f'demande ouverte depuis : {quoi}', r)
                t0 = time.time()
                r2 = page(p, '/api/pairing/cancel')
                verifier(p, etat_demande(r2) == 'cancelled' and time.time() - t0 < 8,
                         f'demande annulée aussitôt (moins de 8 s) : {quoi}', (r2, round(time.time() - t0, 1)))
                note(p, f'annulation : {quoi}, demande puis annulation', (sans_code(r), r2))
            vues = demandes(p, 'après toutes les annulations')
            verifier(p, len(vues) == (2 if p.accord else 3) and all('| cancelled | station |' in v for v in vues),
                     'le hub a reçu chaque annulation', vues)
            if p.accord:
                r = demander_liaison(p, f'http://127.0.0.1:{p.h.port}/#/bases/appairages')
                verifier(p, r[0] == 422 and isinstance(r[1], dict) and r[1].get('code') == 'hub_address_invalid',
                         'adresse non chiffrée : la Station la refuse et le dit', r)
                note(p, 'adresse non chiffrée', r)
                verifier(p, demandes(p, 'après l\'adresse non chiffrée') == vues, 'adresse non chiffrée : rien n\'est envoyé au hub')
            # Rien n'écoute à l'adresse tapée : refus en clair.
            # (port réservé sans écoute, gardé jusqu'à la fin : aucun autre rôle ne reçoit ce numéro)
            p.personne = socket.socket()
            p.personne.bind(('127.0.0.1', 0))
            p.ports['personne'] = p.personne.getsockname()[1]
            r = demander_liaison(p, f'127.0.0.1:{p.ports["personne"]}')
            note(p, 'adresse où rien n\'écoute', r)
            if p.accord:
                # La demande reste sur la Station, qui réessaie seule ; l'annuler ne demande pas le hub.
                verifier(p, etat_demande(r) == 'waiting' and r[1].get('message_code') == 'retry'
                         and str(r[1].get('message', '')).startswith('Hub injoignable') and r[1].get('saved') is False,
                         'adresse sans écoute : la Station dit que le hub est injoignable et qu\'elle réessaie', r)
                r = page(p, '/api/pairing/cancel')
                verifier(p, etat_demande(r) == 'cancelled', 'adresse sans écoute : demande abandonnée sur la Station', r)
                return
            attendu = f'aucun RTKC Hub ne répond à « 127.0.0.1:{p.ports["personne"]} »'
            verifier(p, r[0] == 502 and isinstance(r[1], dict) and r[1].get('code') == 'hub_not_found'
                     and str(r[1].get('error', '')).startswith(attendu),
                     'adresse sans écoute : erreur explicite du Hub et adresse saisie', r)
        vhc.tous(piles, annulation)

        # 0 b. Machine intercalée (essais Rust `la_station_ne_revele_rien_a_une_machine_intercalee` et
        #      `la_station_abandonne_si_le_code_du_hub_n_est_pas_le_sien`) : entre la Station et le vrai hub.
        def intercalee(p, reecrire, nom):
            m = Intercalee(p.e.racine / f'intercalee-{nom}', p.h.port_tls, reecrire)
            p.ports[f'intercalee_{nom}'] = m.port
            r = demander_liaison(p, f'https://127.0.0.1:{m.port}')
            verifier(p, etat_demande(r) != 'pending' and (not p.accord or etat_demande(r) == 'error'
                     and r[1].get('message_code') == ('bad_reply' if reecrire else 'identity') and r[1].get('saved') is False),
                     f'machine intercalée ({nom}) : la Station refuse la demande', r)
            note(p, f'machine intercalée ({nom}) : réponse de la Station', sans_code(r))
            time.sleep(1.0)
            appels = [re.sub(r'pr1\.[A-Za-z0-9]+', '<id>', a) for a in m.appels]
            p.e.note(f'machine intercalée ({nom}) : requêtes que la Station lui a confiées', appels)
            appels = [a for a in appels if a != 'GET /.well-known/rtkc-hub']   # lecture de l'annonce publique
            vues = demandes(p, f'machine intercalée ({nom})')
            if not reecrire:
                verifier(p, appels == ['POST /api/v1/pairing'] and vues and 'aléa non révélé' in vues[-1] and 'sans code' in vues[-1],
                         'certificat étranger à l\'AC annoncée : rien n\'est révélé (une seule requête, aléa gardé)', (appels, vues))
            else:
                verifier(p, 'POST /api/v1/pairing/<id>/reveal' in appels and not any(a.endswith('/confirm') for a in appels),
                         'AC remplacée par la machine intercalée : le code du hub n\'est pas celui de la Station, abandon', (appels, vues))
            note(p, f'machine intercalée ({nom}) : remise à zéro de la page', page(p, '/api/pairing/cancel'))
            refuser_les_demandes(p, f'machine intercalée ({nom})')
            m.fermer()
        vhc.tous(piles, lambda p: intercalee(p, False, 'certificat étranger'))
        vhc.tous(piles, lambda p: intercalee(p, True, 'AC remplacée'))

        # 0 c. Hub saturé (essai Rust `hub_sature_la_station_dit_quoi_faire`) : le vrai hub refuse au-delà
        #      de trois demandes en attente par adresse ; la Station dit quoi faire.
        def sature(p):
            ouvertes, refus = [], None
            for k in range(6):
                try:
                    ouvertes.append(cadre.Session(p.e, p.h, f'Pilote {k}'))
                except cadre.Abandon as x:
                    refus = x
                    break
            verifier(p, refus is not None and refus.http == 429, 'le hub refuse une demande de trop (429)', refus)
            p.e.note('demandes ouvertes par le pilote avant le refus du hub', len(ouvertes))
            r = demander_liaison(p, f'https://{adresse_stations(p)}')
            if p.accord:
                verifier(p, etat_demande(r) == 'waiting' and r[1].get('message_code') == 'rate_limit'
                         and 'faites-les refuser' in str(r[1].get('message')) and r[1].get('saved') is False,
                         'hub saturé : la Station garde sa demande et dit quoi faire', r)
            else:
                verifier(p, r[0] == 429 and isinstance(r[1], dict) and r[1].get('code') == 'hub_busy',
                         'hub saturé : la Station répond 429 hub_busy et dit quoi faire', r)
            note(p, 'hub saturé : réponse de la Station', r)
            refuser_les_demandes(p, 'hub saturé')
            # La place se libère : tout de suite pour une demande refusée, au bout de deux minutes pour
            # une demande ouverte sans suite. Par accord, la Station revient seule au délai donné par
            # le hub ; par code, l'utilisateur redemande.
            t0 = time.monotonic()
            if p.accord:
                r = suivi(p, lambda etat: etat != 'waiting', 150)
            else:
                r = suivre(lambda: demander_liaison(p, f'https://{adresse_stations(p)}'), lambda r: r[0] != 429, 150, 5.0)
            print(f'hub saturé : demande passée après {time.monotonic() - t0:.0f} s', flush=True)
            verifier(p, etat_demande(r) == 'pending', 'hub saturé puis libéré : la demande de la Station passe', r)
            note(p, 'hub libéré : demande de la Station', sans_code(r))
            attente = [v for v in demandes(p, 'hub libéré') if '| pending |' in v]
            verifier(p, len(attente) == 1 and attente[0].startswith('Station de la chaine |'),
                     'hub libéré : le hub montre cette seule demande', attente)
            r = page(p, '/api/pairing/cancel')
            verifier(p, etat_demande(r) == 'cancelled', 'hub libéré : demande annulée par la Station', r)
        vhc.tous(piles, sature)

        # 1. La Station demande à être reliée. Par accord : adresse et port des Stations. Par code :
        #    adresse du back-office, copiée du navigateur (essai Rust
        #    `la_station_trouve_le_hub_sans_connaitre_le_port`).
        def demander(p):
            r = demander_liaison(p, adresse_stations(p) if p.accord else f'http://127.0.0.1:{p.h.port}/#/bases/appairages')
            p.code = r[1].get('code') if isinstance(r[1], dict) else None
            verifier(p, etat_demande(r) == 'pending' and bool(p.code) != p.accord,
                     'page « Relier au hub » : demande ouverte en HTTPS' + ('' if p.accord else ', code affiché'), r)
            note(p, "Station : demande d'appairage", sans_code(r))
        vhc.tous(piles, demander)

        # 2. L'opérateur du hub voit la demande et l'accepte : d'un clic, ou avec le code lu sur la Station.
        def accepter(p):
            e, h = p.e, p.h
            r = e.http(h, 'GET', '/api/v1/pairing', jeton=p.jwt, relever=False)
            vue = next((x for x in r.g('requests') or [] if x.get('name') == 'Station de la chaine' and x.get('state') == 'pending'), {})
            p.e.note('la demande de la Station vue par l\'opérateur du hub',
                     {k: vue.get(k) for k in ('name', 'state', 'proposed', 'pipelines', 'receivers', 'edition')})
            verifier(p, vue.get('state') == 'pending' and vue.get('proposed') == ['BASE'],
                     'le hub montre la demande de la Station et le nom de base proposé', vue)
            r = e.http(h, 'POST', f'/api/v1/pairing/{vue.get("id")}/accept', jeton=p.jwt,
                       json=dict({'mountpoints': ['BASE'], 'create': True}, **({'code': p.code} if p.code else {})))
            verifier(p, r.statut == 200, 'acceptation par l\'opérateur' + ('' if p.accord else ' avec le code de la Station')
                     + ' : base créée', (r.statut, r.j))
        vhc.tous(piles, accepter)

        # 3. La Station reçoit sa liaison, l'enregistre, confirme, et demande à être relancée (code 76).
        def liaison(p):
            api = p.ports['api']
            r = liaison_enregistree(p)
            verifier(p, etat_demande(r) == 'done' and r[1].get('saved') is True,
                     'la Station enregistre sa liaison et confirme au hub', r)
            note(p, 'Station : liaison enregistrée', r)
            fin = p.station.attendre_fin(15)
            # correction::EXIT_RESTART = 76 : relance après un changement de réglages (75 : mise à jour)
            verifier(p, fin == 76, 'la Station sort avec le code 76 (relance demandée à son lanceur)', fin)
            toml = (p.station.d / 'station.toml').read_text()
            verifier(p, '[[hub]]' in toml and f'port = {p.relais.port}' in toml and 'mountpoint = "BASE"' in toml,
                     'réglages réécrits : liaison au hub et sortie vers le caster du hub (adresse publique)', toml[-700:])
            p.station.lancer()   # ce que fait le lanceur
            verifier(p, attendre_http(api), 'la Station relancée répond', p.station.texte()[-300:])
        vhc.tous(piles, liaison)

        # 4. Télémétrie activée par la page des réglages (l'appairage la laisse coupée).
        def telemetrie(p):
            api = p.ports['api']
            r = vs.http(api, 'POST', '/api/settings/apply', {'change': {
                'op': 'hub_set', 'pipeline': 'base', 'url': f'https://127.0.0.1:{p.h.port_tls}', 'telemetry': True}},
                auth=True, delai=30)
            note(p, 'Station : télémétrie activée par la page des réglages', r)
            verifier(p, r[0] in (200, 202), 'réglage « télémétrie » accepté', r)
            fin = p.station.attendre_fin(15)
            verifier(p, fin == 76, 'la Station sort avec le code 76 après le réglage', fin)
            p.station.lancer()
            verifier(p, attendre_http(api), 'la Station relancée répond', p.station.texte()[-300:])
        vhc.tous(piles, telemetrie)

        # 5. Le récepteur parle, et ne s'arrête plus : ses époques sont datées de
        #    l'instant. La Station ne connecte sa source au caster qu'à la première donnée. Quand la
        #    source est sur le caster, le rover, un client NTRIP et la passerelle
        #    WebSocket du hub s'y branchent ; le flux mesuré commence quand ils sont tous servis.
        def sur(p, genre, combien):
            net = p.caster_adm('net') or {}
            return sum(1 for s in net.values() if isinstance(s, dict) and s.get('type') == genre
                       and s.get('mountpoint') == 'BASE') >= combien

        def clients(p):
            e, h = p.e, p.h
            r = e.http(h, 'POST', '/api/v1/rover/devices', jeton=p.jwt, json={'name': 'rover de la chaine'},
                       masques=('id', 'user', 'password'))
            rv = r.g('token') or ''
            d = p.e.racine / 'rover'
            (d / 'secrets').mkdir(parents=True)
            (d / 'secrets' / 'jeton').write_text(rv + '\n')
            os.chmod(d / 'secrets' / 'jeton', 0o600)
            p.rover_rx = RecepteurRover(p.ports['rover_rx'])
            (d / 'rover.toml').write_text(TOML_ROVER.format(rx=p.ports['rover_rx'], ntrip=p.ntrip, nmea=p.ports['rover_nmea'],
                                                           api=p.ports['rover_api'], hub=h.port, jeton=d / 'secrets' / 'jeton'))
            p.rover = Programme('rover', [programme_rover, '--config', d / 'rover.toml'], d)
            progs.append(p.rover)
            p.rover.lancer()
            verifier(p, attendre_http(p.ports['rover_api'], '/api/v1/status'), 'le rover démarre', p.rover.texte()[-300:])
            p.client = vhc.Rover(p.ntrip, 'BASE', vhc.gga(45.02, 3.02))
            p.temoin = Temoin(p.ntrip, 'BASE', vhc.gga(45.02, 3.02))
            r = e.http(h, 'POST', '/api/v1/rover/ws-ticket', jeton=rv, masques=('ticket',))
            verifier(p, r.statut == 200 and r.g('ticket'), "ticket de la passerelle WebSocket remis à l'appareil", (r.statut, r.j))
            p.ws = banc.ClientWs(h.port, (
                f'GET /api/v1/rover/ntrip/BASE?ticket={r.g("ticket")} HTTP/1.1\r\nHost: 127.0.0.1:{h.port}\r\n'
                'Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n'
                'Sec-WebSocket-Version: 13\r\nSec-WebSocket-Protocol: ntrip.v2.rtkc\r\n\r\n').encode())
            verifier(p, p.ws.reponse['statut'] == 101, 'passerelle WebSocket ouverte (101)', p.ws.reponse['statut'])
            p.nmea = vs.Client(p.ports['rover_nmea'])

        vhc.attendre(piles, 'la Station se branche sur son récepteur', lambda p: p.rx.conn is not None, 30)
        debut = int(time.time()) + 6   # le temps de simuler
        tout = vs.simuler(ICI.parent / 'build' / 'mh-gnss', pil.dossier, AMORCE + args.secondes + SUITE + RESTE, qcs,
                          par_epoque=True, t0=debut)
        trames_envoyees = set(qcs.trames(b''.join(tout)))
        premieres = [qcs.trames(m)[0] for m in tout]
        # (le premier morceau n'a que la position et les éphémérides : la première époque suit)
        emetteur = Emetteur(tout, debut - 1, lambda m: [p.rx.envoyer(m) for p in piles])
        emetteur.start()
        machine = Machine()
        machine.start()

        def dernier_bilan(p):
            x = p.e.sql(p.h, "SELECT json_build_array(dernier, dernier_bilan || jsonb_build_object('etat', etat)) FROM vigie_reception_jour WHERE mp = 'BASE' ORDER BY jour DESC LIMIT 1")
            return json.loads(x) if x else None
        for p in piles:
            p.suivi = Suivi(lambda p=p: dernier_bilan(p))
            p.suivi.start()
        phase, limite = 'source', debut + AMORCE
        while time.time() < limite:
            time.sleep(1.0)
            if phase == 'source' and all(sur(p, 'source', 1) for p in piles):
                vhc.tous(piles, clients)
                phase = 'clients'
            elif phase == 'clients' and all(sur(p, 'client', 4) for p in piles) and \
                    all(p.client.recu and p.rover_rx.recu and any(op == 2 for op, _ in list(p.ws.trames)) for p in piles):
                phase = 'prêt'
                break
        for p in piles:
            verifier(p, phase == 'prêt', 'source de la Station sur le caster du hub ; rover, client NTRIP et passerelle servis',
                     f'{phase} après {AMORCE} s de flux')
        k0 = len(emetteur.envois) + 2   # première époque du flux mesuré, pas encore partie

        # 6. Le flux mesuré : le récepteur de la Station parle, le flux descend toute la chaîne.
        def lectures(p, quand):
            for chemin, masques, ajuster in (
                    # (last_qc : dernière fenêtre du contrôle qualité, dont le contenu dépend de l'instant
                    # où il s'est branché sur le flux)
                    ('/api/v1/bases/BASE', ('created_at', 'updated_at', 'last_qc', 'last_seen_at', 'last_qc_at'), None),
                    ('/api/v1/sessions', vhc.SESSION, vhc.sessions),
                    ('/api/v1/rover/devices', ('id', 'last_used_at', 'created_at', 'last_seen_at'), None),
                    ('/api/v1/alerts', ('id',), vhc.trier)):
                r = p.e.http(p.h, 'GET', chemin, jeton=p.jwt, masques=masques, nom=f'{quand} : GET {chemin}')
                if chemin == '/api/v1/sessions' and isinstance(r.j, list):
                    # Connexions à l'API d'administration du caster (le relevé /net des 5 s du hub
                    # et ses rechargements) : le caster les liste comme des clients sans point de
                    # montage, que le relevé du hub voit ou non selon l'instant. Écartées par leur
                    # numéro lu dans le journal d'accès du caster, comme verif-hub-complet (voir
                    # verif_hub_complet.Pile.connexions_adm) ; toutes les autres sessions restent.
                    adm, _ = p.connexions_adm()
                    # Écoutes finies du contrôle qualité : il relit la liste des bases toutes les 30 s et
                    # recommence l'écoute d'une base qui reçoit sa référence, donnée par une tâche de 60 s ;
                    # selon l'instant de l'acceptation, il l'écoute une ou deux fois. Celle en cours reste.
                    def ecoute_finie(s):
                        return s.get('kind') == 'hub' and s.get('ended_at') is not None
                    _, v = p.e.releve[-1]
                    if isinstance(v['corps'], list) and len(v['corps']) == len(r.j):
                        v['corps'] = [m for s, m in zip(r.j, v['corps'])
                                      if not (isinstance(s, dict) and (s.get('caster_id') in adm or ecoute_finie(s)))]
                if ajuster:
                    _, v = p.e.releve[-1]
                    v['corps'] = ajuster(v['corps'])
                    v.pop('texte', None)
            etat = vs.http(p.ports['api'], 'GET', '/api/status', auth=True)
            fautes = defauts_charge(etat[1])
            verifier(p, not fautes, f'{quand} : l\'avis de la Station sur la charge de la machine suit la charge qu\'elle mesure', fautes)
            note(p, f'{quand} : état de la Station', etat)
            # Phrases lues par le rover, une paire par seconde depuis son branchement : vérifiées contre
            # ce que son faux récepteur a envoyé, à la paire en route près, puis masquées dans le relevé.
            avant = p.rover_rx.secondes
            etat = vs.http(p.ports['rover_api'], 'GET', '/api/v1/status')
            position = vs.http(p.ports['rover_api'], 'GET', '/api/v1/position')
            lues, apres = -1, p.rover_rx.secondes
            try:
                rx, fix = etat[1]['receiver'], position[1]['fix']
                lues = rx['sentences']['GGA']
                ok = (max(avant - 1, 1) <= lues <= apres and rx['sentences']['RMC'] == lues
                      and rx['demux']['nmea_sentences'] == 2 * lues and rx['bytes_in'] == lues * p.rover_rx.octets
                      and fix['utc_time'] in [f'12:00:{k % 60:02d}.00' for k in range(lues - 1, apres)])
                rx['sentences']['GGA'] = rx['sentences']['RMC'] = rx['demux']['nmea_sentences'] = rx['bytes_in'] = '<vérifié>'
                fix['utc_time'] = '<vérifiée>'
            except (KeyError, TypeError, IndexError) as x:
                ok = False
                lues = repr(x)
            verifier(p, ok, f'{quand} : le rover a lu chaque phrase de son récepteur, et rien d\'autre',
                     (avant, lues, apres, etat, position))
            # Corrections reçues par le rover : de même, vérifiées contre ce que le récepteur de la Station a émis
            # et ce que le caster a servi à ce rover, à une époque près, puis masquées.
            servi = [s.get('sent_bytes') for s in (p.caster_adm('net') or {}).values() if isinstance(s, dict) and s.get('type') == 'client'
                     and str(s.get('user_agent')).startswith('NTRIP RtkcRover/')]
            fautes = defauts_corrections(etat[1], qcs.trames(b''.join(tout[:len(emetteur.envois)])), servi[0] if len(servi) == 1 else None,
                                         len(p.client.reponse))
            verifier(p, not fautes, f'{quand} : le rover a reçu et transmis chaque correction servie depuis son branchement', fautes)
            note(p, f'{quand} : état du rover', etat)
            note(p, f'{quand} : position du rover', position)
        # Le relevé « flux en cours » se fait une fois que la Station a lu la première analyse du contrôle
        # qualité du hub (`/station/status` lu sans refus : ressource « status » de sa liaison) : avant cette
        # première fenêtre d'une minute, le hub répond « pas encore d'analyse » (409 no_observation) et la
        # Station espace ses lectures.
        def analyse_lue(p):
            code, etat = vs.http(p.ports['api'], 'GET', '/api/status', auth=True)
            if code != 200 or not isinstance(etat, dict):
                return False
            liaisons = [etat.get('hub')] + list(etat.get('hubs') or [])
            return all(isinstance(h, dict) and 'status' in (h.get('resources') or []) for h in liaisons)

        # Le contrôle qualité publie aussi les éphémérides du simulateur. La
        # collecte des sessions peut survenir juste avant ou après cette connexion.
        # Exiger sa présence avant de relever la liste complète.
        def ephemerides_visibles(p):
            r = p.e.http(p.h, 'GET', '/api/v1/sessions', jeton=p.jwt, relever=False)
            return r.statut == 200 and isinstance(r.j, list) and any(
                isinstance(s, dict) and s.get('kind') == 'source' and s.get('mountpoint') == 'EPH'
                and s.get('ended_at') is None for s in r.j)

        # Une Station lit les ressources du hub l'une après l'autre, une par seconde, et le hub rend son
        # premier avis de position (`watch`) à la minute de sa propre tâche. La note de qualité attend
        # aussi les premières éphémérides lues depuis le dernier branchement du contrôle qualité. Relever
        # quand rien de neuf n'est arrivé depuis trois secondes.
        def point_atteint(p):
            etat = vs.http(p.ports['api'], 'GET', '/api/status', auth=True)[1]
            liaisons = etat.get('hubs') if isinstance(etat, dict) else None
            base = p.e.http(p.h, 'GET', '/api/v1/bases/BASE', jeton=p.jwt, relever=False)
            return ([(sorted(h.get('resources') or []), h.get('reports_sent'), [ev.get('type') for ev in h.get('events') or [] if ev.get('type') != 'advice_changed'])
                     for h in liaisons or []], base.g('watch') is not None, base.g('health_detail'))

        def etat_pose(quand):
            """Attend que la Station et le hub aient tout lu l'un de l'autre, SUITE secondes au plus."""
            inchange, dernier, t0 = 0, None, time.monotonic()
            while time.monotonic() < t0 + SUITE:
                etats = [(analyse_lue(p), ephemerides_visibles(p), point_atteint(p)) for p in piles]
                if etats != dernier:
                    print(f'{quand}, attente de {time.monotonic() - t0:.0f} s : ' + ', '.join(
                        f'analyse={int(analyse)} EPH={int(eph)} lues={sum(len(res) for res, *_ in point[0])} avis={int(point[1])}'
                        f' note={sum((point[2] or {}).values()):g}'
                        for p, (analyse, eph, point) in zip(piles, etats)), flush=True)
                inchange = inchange + 1 if etats == dernier else 0
                dernier = etats
                if inchange >= 3 and all(analyse and eph for analyse, eph, _ in etats):
                    return
                time.sleep(1.0)

        time.sleep(args.secondes)
        etat_pose('flux en cours')
        for p in piles:
            verifier(p, analyse_lue(p), 'la Station a lu la première analyse du contrôle qualité du hub avant le relevé '
                     '« flux en cours »')
            verifier(p, ephemerides_visibles(p), 'la source EPH du simulateur figure dans les sessions actives')
        with emetteur.silence():
            vhc.tous(piles, lambda p: lectures(p, 'flux en cours'))

        # 7. Ce que chacun a reçu.
        k1 = len(emetteur.envois) + 2   # première époque après le flux mesuré
        premiere, derniere = (qcs.trames(tout[k])[0] for k in (k0, k1))

        def mesures(p):
            """Le flux mesuré, tel que chacun l'a reçu."""
            return {'le client NTRIP du caster': entre(p.client.recu, premiere, derniere),
                    'la passerelle WebSocket du hub': entre(b''.join(c for op, c in list(p.ws.trames) if op == 2), premiere, derniere),
                    'le récepteur du rover': entre(p.rover_rx.recu, premiere, derniere)}
        vhc.attendre(piles, 'le flux mesuré est reçu en entier par chacun', lambda p: all(mesures(p).values()), 20)
        for p in piles:
            # Sonde réseau du diagnostic de la Station (connexion vide vers l'adresse du caster,
            # dès que la Station est reliée au hub, puis toutes les 60 s) : arrivée au relais.
            verifier(p, p.relais.vides >= 1 and p.relais.transmises >= 1,
                     'la sonde réseau du diagnostic de la Station atteint l\'adresse du caster (connexion vide, '
                     'relevée par le relais) ; son flux passe par le même relais',
                     (p.relais.vides, p.relais.transmises))
            p.e.note('sonde réseau du diagnostic de la Station reçue à l\'adresse du caster (connexion vide)',
                     p.relais.vides >= 1)
            p.client.fermer()
            direct, passerelle, au_recepteur = mesures(p).values()
            nmea = p.nmea.fermer()
            servies = qcs.trames(direct)
            verifier(p, len(direct) > sum(map(len, tout[k0:k1])) // 2 and b''.join(servies) == direct and set(servies) <= trames_envoyees,
                     'client NTRIP du caster du hub : le flux de la Station, trames du récepteur intactes', len(direct))
            verifier(p, passerelle == direct, "passerelle WebSocket du hub : le même flux, à l'octet près", (len(passerelle), len(direct)))
            verifier(p, au_recepteur == direct, "le rover écrit à son récepteur le même flux, à l'octet près",
                     (len(au_recepteur), len(direct)))
            verifier(p, b'GGA' in nmea and b'RMC' in nmea, 'le rover sert le NMEA de son récepteur (serveur TCP)', len(nmea))
            p.e.note('octets reçus (client NTRIP, passerelle, récepteur du rover)', [len(direct), len(passerelle), len(au_recepteur)])

        # 8. Ce que le hub sait de la Station et du rover, une fois la télémétrie arrivée et
        #    la première fenêtre d'une minute rendue par le contrôle qualité. La Station n'envoie sa
        #    télémétrie qu'une fois l'état de son flux lu au hub : celui-ci répond « pas encore
        #    d'analyse » (409) jusqu'à cette première fenêtre, et la Station espace ses nouvelles
        #    lectures : deux à quatre minutes après le début du flux, selon le tirage.
        def telemetrie_arrivee():
            return all(p.e.scalaire(p.h, "SELECT count(*) FROM telemetry WHERE mountpoint = 'BASE'") >= 1
                       and p.e.scalaire(p.h, "SELECT count(*) FROM stream_sky WHERE mountpoint = 'BASE'") >= 1 for p in piles)
        limite = time.monotonic() + SUITE
        while not (arrivee := telemetrie_arrivee()) and time.monotonic() < limite:
            time.sleep(1.0)
        for p in piles:
            verifier(p, arrivee, 'la télémétrie de la Station arrive au hub, et le contrôle qualité rend une fenêtre d\'une minute',
                     p.station.texte()[-400:])
            # Le flux de la Station vu par le contrôle qualité du hub : signaux mesurés dans la première
            # fenêtre d'une minute.
            ciel = json.loads(p.e.sql(p.h, "SELECT suite->'sigqc' FROM stream_sky WHERE mountpoint = 'BASE' ORDER BY id LIMIT 1") or 'null')
            p.e.note('signaux mesurés par le contrôle qualité du hub sur le flux de la Station',
                     sorted((ciel or {}).get('mp_rms_m') or {}))
        def vues(p):
            e, h = p.e, p.h
            r = e.http(h, 'GET', '/api/v1/bases/BASE/station-tokens', jeton=p.jwt, masques=('last_used_at', 'created_at', 'expires_at'))
            jetons = r.g('tokens') or []
            verifier(p, len(jetons) == 1 and isinstance(jetons[0].get('last_used_at'), str), 'hub : jeton de la Station utilisé', jetons)
            # (âge du dernier octet et état de la machine d'essai : lus à l'instant de l'échantillon)
            r = e.http(h, 'GET', '/api/v1/bases/BASE/receiver', jeton=p.jwt,
                       masques=('last_byte_age_s', 'uptime_s', 'load_1', 'mem_used_pct', 'cpu_temp_c', 'uplink_bytes', 'sessions'))
            verifier(p, isinstance(r.g('telemetry_at'), str), 'hub : télémétrie de la Station reçue', r.j)
            verifier(p, e.scalaire(h, "SELECT count(*) FROM telemetry WHERE mountpoint = 'BASE'") >= 1, 'hub : télémétrie en base')
            lectures(p, 'après le flux')
        etat_pose('après le flux')
        with emetteur.silence():
            vhc.tous(piles, vues)

        # Continuité de la réception (fiche de la base et Signal dans Vigie) : une base qui émet sans
        # trou, à l'heure, est saine, et ses époques sont toutes comptées. Le
        # relevé que l'on vient de faire peut avoir retardé une fenêtre : attendre la suivante.
        def continuite(p):
            bilans = dict(p.suivi.bilans)   # avant les fenêtres : aucun bilan plus récent qu'elles
            r = json.loads(p.e.sql(p.h, """SELECT json_build_object('instant', extract(epoch FROM now()), 'premier', extract(epoch FROM min(premier)),
                'dernier', (array_agg(json_build_array(dernier, dernier_bilan || jsonb_build_object('etat', etat)) ORDER BY jour DESC))[1],
                'etat', (array_agg(etat ORDER BY jour DESC))[1], 'decalage_ms', (array_agg(dernier_bilan->'decalage_ms' ORDER BY jour DESC))[1],
                'recues', sum(recues), 'lacunes', sum(lacunes), 'mesure', sum(mesure), 'sain', sum(sain),
                'incidents', (SELECT json_agg(json_build_array(etat, instant) ORDER BY instant) FROM vigie_reception_incident WHERE mp = 'BASE'),
                'fenetres', (SELECT json_agg(extract(epoch FROM at) ORDER BY at) FROM stream_qc WHERE mountpoint = 'BASE'))
                FROM vigie_reception_jour WHERE mp = 'BASE'"""))
            if (dernier := r.pop('dernier')):
                p.suivi.bilans[dernier[0]] = bilans[dernier[0]] = dernier[1]
            r['suivi'], r['ecoutes'] = bilans, ecoutes((p.rc / 'qc.log').read_text(errors='replace'))
            envois = list(emetteur.envois)
            recues = arrivees(list(p.temoin.morceaux), premieres[:len(envois)])
            return r, defauts_continuite(r, envois, lambda fin: lenteurs(fin, envois, recues, machine.gels, machine.charges))
        limite = time.monotonic() + 30
        jugees = [continuite(p) for p in piles]
        while any(fautes for _, fautes in jugees) and time.monotonic() < limite:
            time.sleep(1.0)
            jugees = [continuite(p) for p in piles]
        for p, (r, fautes) in zip(piles, jugees):
            verifier(p, not fautes, 'continuité de la réception : la base est saine, à l\'heure, sans perte, erreur ni répétition, et chaque époque envoyée est comptée',
                     ' ; '.join(fautes))
            print(f'continuité de la réception, secondes non jugées avant la réécoute : {avant_reecoute(r):.1f}', flush=True)
            retenues = [(round(t - emetteur.envois[0][0]), round(x, 2)) for t, x in emetteur.envois if x > 0.5]
            print(f'époques parties en retard (seconde du flux, retard) : {retenues}', flush=True)
            if hors := {k + 1: r['suivi'][d] for k, d in enumerate(sorted(r['suivi'])) if r['suivi'][d].get('etat') != 'ok'}:
                print(f'continuité de la réception, fenêtres qui ne sont pas « ok » : ' + json.dumps(hors, ensure_ascii=False), flush=True)
            print(f'continuité de la réception : ' + json.dumps({k: v for k, v in r.items() if k not in ('fenetres', 'suivi')}, ensure_ascii=False)
                  + f', {len(r["fenetres"] or [])} fenêtres, {len(r["suivi"])} bilans ; pilote en retard de {max(x for _, x in emetteur.envois):.1f} s au plus', flush=True)
            p.suivi.fin.set()
            p.temoin.fermer()
        machine.fin.set()
        # Fenêtres d'une minute du contrôle qualité (ciel et signaux) : ce dont le hub tire ses
        # « constats du flux ». Affichées pour lecture.
        for p in piles:
            ciel = p.e.sql(p.h, "SELECT concat_ws(' ', to_char(at, 'HH24:MI:SS.MS'), suite->'sigqc'->>'epochs', suite->'sigqc'->'mp_rms_m') "
                                "FROM stream_sky WHERE mountpoint = 'BASE' ORDER BY id")
            print(f'ciel : ' + ' | '.join(ciel.split('\n')), flush=True)
            for quoi, sql in (('constats', "SELECT concat_ws(' ', to_char(at, 'HH24:MI:SS.MS'), codes) FROM station_advice_state"),
                              ('fenêtres de 10 s', "SELECT concat_ws(' ', count(*), to_char(min(at), 'HH24:MI:SS.MS'), to_char(max(at), 'HH24:MI:SS.MS'), to_char(now(), 'HH24:MI:SS.MS')) FROM stream_qc WHERE mountpoint = 'BASE'")):
                print(f'{quoi} : ' + ' | '.join(p.e.sql(p.h, sql).split('\n')), flush=True)
            avis = vs.http(p.ports['api'], 'GET', '/api/status', auth=True)[1]
            avis = avis.get('hub_notices') if isinstance(avis, dict) else None
            print(f'avis du hub montrés par la Station : ' + json.dumps(avis, ensure_ascii=False), flush=True)
        def surveillance(p):
            x = json.loads(p.e.sql(p.h, """SELECT json_build_array(evidence, extract(epoch FROM updated_at), (SELECT json_agg(json_build_array(extract(epoch FROM at),
                (SELECT sum(v::text::float8) FROM jsonb_each(sats) x(k, v)), epochs, window_s)) FROM stream_qc WHERE mountpoint = 'BASE' AND frames > 0))
                FROM base_watch WHERE mountpoint = 'BASE'""") or 'null')
            fautes = defauts_surveillance(*x) if x else ['aucun avis']
            verifier(p, not fautes, 'surveillance de la base : satellites et époques absentes sont les moyennes de ses fenêtres', fautes)
        with emetteur.silence():
            vhc.tous(piles, surveillance)
        for p in piles:
            p.ws.fermer(0)

        # 9. Mise à jour de la Station par le hub (contrat 17). La version publiée est l'exécutable
        #    de la Station lui-même (sans ses symboles, pour tenir sous la taille permise), annoncé
        #    sous un numéro plus grand : ce qui est vérifié est le chemin complet, du dépôt sur le hub
        #    à la confirmation par la Station relancée.
        # Partir de la version en service : l'offre doit être strictement plus récente.
        # La plateforme du paquet est celle que la Station annonce (programme publié : « musl »,
        # construction locale : « gnu ») : une Station refuse une version d'une autre plateforme.
        versions = []
        for p in piles:
            code, etat = vs.http(p.ports['api'], 'GET', '/api/update', auth=True)
            p.arch = etat.get('arch') if code == 200 and isinstance(etat, dict) else None
            if not isinstance(p.arch, str) or not p.arch.startswith('x86_64-'):
                raise RuntimeError(f'plateforme de la Station illisible ({code}, {etat!r})')
            code, etat = vs.http(p.ports['api'], 'GET', '/api/status', auth=True)
            version = etat.get('version') if isinstance(etat, dict) else None
            m = re.fullmatch(r'(\d+)\.(\d+)\.(\d+)(?:[-+].+)?', str(version))
            if code != 200 or not m:
                raise RuntimeError(f'numéro de version de la Station illisible ({code}, {version!r})')
            p.version_initiale = version
            versions.append(tuple(map(int, m.groups())))
        majeur, mineur, correctif = max(versions)
        version_proposee = f'{majeur}.{mineur}.{correctif + 1}'

        def publier(p):
            e, h, d = p.e, p.h, p.station.d
            (d / 'installe').mkdir()
            p.installe = d / 'installe' / 'rtkc-station'
            subprocess.run(['strip', '-o', str(p.installe), str(programme_station)], check=True)
            binaire = p.installe.read_bytes()
            p.sha = hashlib.sha256(binaire).hexdigest()
            r = e.http(h, 'POST', '/api/v1/bases/BASE/state', jeton=p.jwt, json={'state': 'active'},
                       masques=('created_at', 'updated_at', 'last_qc', 'last_seen_at', 'last_qc_at', 'clients_now'))
            verifier(p, r.statut == 200, 'la base est mise en service par l\'opérateur', (r.statut, r.j))
            doc = pub.preuve(version_proposee, p.arch, fichier=binaire)
            r = e.http(h, 'POST', '/api/v1/updates/releases/upload', jeton=p.jwt, corps=binaire, delai=180,
                       entetes={'X-Version': version_proposee, 'X-Edition': 'station', 'X-Arch': p.arch,
                                'X-Notes': 'essai de la chaine', 'X-Project-Manifest': pub.b64(json.dumps(doc).encode())},
                       masques=('size', 'sha256', 'signature', 'signing_key', 'published_at_utc', 'hub_instance_id'))
            p.version = r.g('id')
            toml = (d / 'station.toml').read_text()
            verifier(p, r.g('manifest', 'project') == doc, 'preuve du projet reprise dans le manifeste du hub', r.statut)
            verifier(p, r.statut == 200 and r.g('sha256') == p.sha and isinstance(r.g('signing_key'), str)
                     and f'update_signing_key = "{r.g("signing_key")}"' in toml,
                     'version publiée et signée par le hub, avec la clé remise à la Station à l\'appairage', (r.statut, str(r.j)[:300]))
            fichier = re.search(r'token_file = "([^"]+)"', toml).group(1)
            contact = e.http(h, 'GET', '/api/v1/station/update', jeton=(d / fichier).read_text().strip(), relever=False)
            verifier(p, contact.statut == 204, 'premier contact sans plan pour la Station', contact.statut)
            maintenant = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(time.time() - 5))
            r = e.http(h, 'POST', '/api/v1/updates/rollouts', jeton=p.jwt,
                       json={'release_id': p.version, 'name': 'essai de la chaine', 'select': {'mountpoints': ['BASE']},
                             'batches': [{'at_utc': maintenant}], 'jitter_min': 0, 'window_min': 60},
                       masques=('at_utc', 'not_before_utc', 'not_after_utc', 'created_at', 'updated_at'))
            p.plan = r.g('id')
            verifier(p, r.statut == 200 and p.plan, 'plan de déploiement créé pour la base de la Station', (r.statut, r.j))
            # La Station passe sous son vrai lanceur, mises à jour permises dès le démarrage.
            p.station.arreter()
            verifier(p, 'update = false' in toml, 'l\'appairage laisse les mises à jour coupées', toml[-300:])
            (d / 'station.toml').write_text(toml.replace('update = false', 'update = true\nupdate_min_uptime_s = 0'))
            p.station.cmd = ['/bin/bash', str(LANCEUR), str(p.installe), '--config', str(d / 'station.toml')]
            p.station.lancer()
            verifier(p, attendre_http(p.ports['api']), 'la Station lancée par son lanceur répond', p.station.texte()[-400:])
        vhc.tous(piles, publier)

        def accord_station(p):
            # La Station C attend par défaut le bouton « Installer ». Exercer la
            # page locale sans modifier la politique des mises à jour suivantes.
            chemin = '/api/vigie/maj'
            offre = None
            limite = time.monotonic() + 60
            while time.monotonic() < limite:
                code, vue = vs.http(p.ports['api'], 'GET', chemin, auth=True)
                offre = vue.get('offer') if code == 200 and isinstance(vue, dict) else None
                if offre is not None:
                    break
                time.sleep(0.5)
            ident = offre.get('update_id') if isinstance(offre, dict) else None
            if type(ident) is not int or ident <= 0 or offre.get('version') != version_proposee:
                verifier(p, False, 'la Station présente la version proposée par le hub', offre)
                return
            # Ici le lanceur vient de démarrer sur le binaire installé. L’offre
            # seule ne doit ni arrêter ce processus ni faire basculer le disque.
            # La Station regarde s'il y a une mise à jour à prendre toutes les 30 s.
            time.sleep(35)
            code, etat = vs.http(p.ports['api'], 'GET', '/api/status', auth=True)
            version = etat.get('version') if isinstance(etat, dict) else None
            b = p.station.d / 'bin'
            presents = [nom for nom in ('current', 'pending.json', version_proposee)
                        if os.path.lexists(b / nom)]
            fin = p.station.proc.poll()
            avant = code == 200 and version == p.version_initiale and fin is None and not presents
            verifier(p, avant, 'avant « Installer », la Station tourne encore sans version installée par le hub',
                     (code, version, fin, presents))
            if not avant:
                return
            code, vue = page(p, chemin, {'action': 'installer', 'update_id': ident})
            prefs = vue.get('prefs') if isinstance(vue, dict) else None
            accord = prefs.get('maj_accord') if isinstance(prefs, dict) else None
            verifier(p, code == 200 and accord == {'update_id': ident, 'version': version_proposee, 'creneau': None},
                     'accord immédiat de la Station pour cette offre', (code, accord))

        def bascule(p):
            d = p.station.d
            limite = time.monotonic() + 240
            accord_station(p)
            fin = p.station.attendre_fin(max(0, limite - time.monotonic()))
            verifier(p, fin == 75, 'la Station télécharge, installe et sort avec le code 75 (relance après mise à jour)',
                     (fin, p.station.texte()[-500:]))
            b = d / 'bin'
            lien = lambda x: os.readlink(b / x) if (b / x).is_symlink() else None
            nouveau = b / version_proposee / 'rtkc-station'
            verifier(p, lien('current') == version_proposee and nouveau.is_file()
                     and hashlib.sha256(nouveau.read_bytes()).hexdigest() == p.sha and os.access(nouveau, os.X_OK),
                     'nouvelle version installée (empreinte de la version publiée) et désignée comme version courante',
                     (lien('current'), sorted(x.name for x in b.iterdir()) if b.is_dir() else None))
            try:
                attente = json.loads((b / 'pending.json').read_text())
            except (OSError, ValueError) as x:
                attente = str(x)
            verifier(p, isinstance(attente, dict) and attente.get('version') == version_proposee and attente.get('sha256') == p.sha,
                     'marqueur de mise à jour à confirmer écrit pour le lanceur', attente)
            p.e.note('mise à jour : dossier des versions après la bascule',
                     {'current': lien('current'), 'previous': re.sub(r'system-.*', 'system-<identifiant>', lien('previous') or ''),
                      'marqueur': {k: ('<valeur>' if k in ('sha256', 'applied_at_utc') else v) for k, v in attente.items()}
                      if isinstance(attente, dict) else attente})
            p.station.lancer()   # ce que fait systemd : le lanceur choisit la version courante
            verifier(p, attendre_http(p.ports['api']), 'la nouvelle version, lancée par le lanceur, répond', p.station.texte()[-400:])
        vhc.tous(piles, bascule)
        vhc.attendre(piles, 'mise à jour confirmée par la Station relancée',
                     lambda p: p.e.sql(p.h, "SELECT state FROM station_updates WHERE mountpoint = 'BASE'") == 'confirmed', 240)

        def apres_mise_a_jour(p):
            e, h, b = p.e, p.h, p.station.d / 'bin'
            temps = ('at_utc', 'not_before_utc', 'not_after_utc', 'created_at', 'updated_at', 'served_at', 'reported_at',
                     'duration_s', 'stream_gap_s', 'published_at_utc', 'published_at', 'size', 'sha256', 'signature',
                     'signing_key', 'hub_instance_id', 'not_before', 'not_after')
            for chemin in (f'/api/v1/updates/rollouts/{p.plan}', '/api/v1/updates/fleet', '/api/v1/updates/releases'):
                e.http(h, 'GET', chemin, jeton=p.jwt, masques=temps, nom=f'après la mise à jour : GET {chemin}')
            e.note('après la mise à jour : états en base du hub', {
                'entrée': e.sql(h, "SELECT concat_ws(' | ', state, coalesce(reason, '-')) FROM station_updates WHERE mountpoint = 'BASE'"),
                'plan': e.sql(h, "SELECT concat_ws(' | ', state, failures) FROM update_rollouts"),
                'version connue': e.sql(h, "SELECT concat_ws(' | ', edition, arch, version, source) FROM station_versions WHERE mountpoint = 'BASE'"),
                'événements de la base': e.sql(h, "SELECT string_agg(type, ' ' ORDER BY seq) FROM station_events "
                                                  "WHERE mountpoint = 'BASE' AND type LIKE 'update%'")})
            verifier(p, not (b / 'pending.json').exists() and (b / 'history').is_dir() and any((b / 'history').iterdir()),
                     'marqueur archivé après la confirmation', sorted(x.name for x in b.iterdir()))
            verifier(p, liaison_vue(p).get('state') == 'ok', 'Station mise à jour : liaison au hub en marche', liaison_vue(p))
            # État de la Station relancée : ce qui porte sur la mise à jour et sur la liaison. Le reste de
            # l'état (compteurs de trames, ressources déjà lues au hub, événements reçus) dépend de la
            # seconde où elle a redémarré, juste avant cette lecture ; il est relevé pendant et après le flux.
            etat = vs.http(p.ports['api'], 'GET', '/api/status', auth=True)
            st = etat[1] if isinstance(etat[1], dict) else {}
            note(p, 'après la mise à jour : état de la Station',
                 {'statut': etat[0], 'version': st.get('version'), 'edition': st.get('edition'),
                  'liaison': {k: liaison_vue(p).get(k) for k in ('state', 'last_error', 'last_error_code', 'update', 'url', 'pipeline')}})
            r = e.http(h, 'GET', '/api/v1/station/update', relever=False,
                       jeton=(p.station.d / re.search(r'token_file = "([^"]+)"', (p.station.d / 'station.toml').read_text()).group(1)).read_text().strip())
            verifier(p, r.statut == 204, 'plus rien à proposer à cette Station (204)', r.statut)
        vhc.tous(piles, apres_mise_a_jour)

        # 10. Le hub s'arrête (essai Rust `tunnel_coupe_la_station_diffuse_toujours_puis_se_relie_seule`).
        def instant(p):
            return p.e.sql(p.h, "SELECT now()::text")

        def utilise_depuis(p, t):
            return p.e.scalaire(p.h, f"SELECT count(*) FROM station_tokens WHERE last_used_at > '{t}'")

        def couper(p):
            code = p.h.arreter()
            p.e._controle_arret(p.h, code)
        vhc.tous(piles, couper)
        vhc.attendre(piles, 'la Station voit que le hub ne répond plus', lambda p: liaison_vue(p).get('last_error_code') == 'network', 180)

        def hub_absent(p):
            l = liaison_vue(p)
            verifier(p, l.get('last_error_code') == 'network', 'hub arrêté : erreur « réseau » sur la liaison', l)
            note(p, 'hub arrêté : liaison vue par la Station',
                 {k: l.get(k) for k in ('state', 'last_error_code', 'last_error', 'events_state')})
            servi = flux_servi(p)
            verifier(p, sortie_caster(p) == 'connected' and servi > 0,
                     'hub arrêté : la Station diffuse toujours (sortie vers le caster connectée, client servi)', (sortie_caster(p), servi))
        vhc.tous(piles, hub_absent)

        def retablir(p):
            p.h = p.e.relancer(p.h)
            p.t_retour = instant(p)
        vhc.tous(piles, retablir)
        vhc.attendre(piles, 'la Station se relie seule au retour du hub',
                     lambda p: liaison_vue(p).get('state') == 'ok' and liaison_vue(p).get('last_error_code') is None
                     and utilise_depuis(p, p.t_retour) == 1 and sortie_caster(p) == 'connected', 240)

        def hub_revenu(p):
            l = liaison_vue(p)
            verifier(p, l.get('state') == 'ok' and l.get('last_error') is None and l.get('last_error_code') is None,
                     'hub revenu : liaison rétablie, erreur effacée', l)
            verifier(p, sortie_caster(p) == 'connected', 'hub revenu : sortie vers le caster restée connectée', sortie_caster(p))
            note(p, 'hub revenu : liaison vue par la Station', {k: l.get(k) for k in ('state', 'last_error_code', 'last_error')})
        vhc.tous(piles, hub_revenu)

        # 11. Le hub revient avec le certificat d'une autre AC (essais Rust
        #     `liaison_signale_un_certificat_etranger_sans_cesser_de_diffuser` et
        #     `la_station_refuse_un_certificat_etranger_a_l_ac_enregistree`).
        def autre_ac(p):
            code = p.h.arreter()
            p.e._controle_arret(p.h, code)
            tls = p.h.racine / 'tls'
            tls.rename(p.h.racine / 'tls-d-origine')
            p.h = p.e.relancer(p.h)
            p.t_ac = instant(p)
        vhc.tous(piles, autre_ac)
        vhc.attendre(piles, 'la Station refuse le certificat de l\'autre AC',
                     lambda p: liaison_vue(p).get('last_error_code') == 'certificate' and sortie_caster(p) == 'connected', 240)

        def certificat_etranger(p):
            l = liaison_vue(p)
            verifier(p, l.get('state') == 'error' and l.get('last_error_code') == 'certificate'
                     and 'certificat du hub refusé' in str(l.get('last_error')),
                     'autre AC : liaison en erreur « certificat du hub refusé »', l)
            note(p, 'autre AC : liaison vue par la Station', {k: l.get(k) for k in ('state', 'last_error_code', 'last_error')})
            servi = flux_servi(p, 20)
            verifier(p, sortie_caster(p) == 'connected' and servi > 0, 'autre AC : la Station diffuse toujours', (sortie_caster(p), servi))
            verifier(p, utilise_depuis(p, p.t_ac) == 0, 'autre AC : le jeton de la Station n\'a jamais été présenté à ce hub',
                     p.e.sql(p.h, "SELECT last_used_at::text FROM station_tokens"))
        vhc.tous(piles, certificat_etranger)

        def ac_d_origine(p):
            code = p.h.arreter()
            p.e._controle_arret(p.h, code)
            shutil.rmtree(p.h.racine / 'tls')
            (p.h.racine / 'tls-d-origine').rename(p.h.racine / 'tls')
            p.h = p.e.relancer(p.h)
        vhc.tous(piles, ac_d_origine)
        vhc.attendre(piles, 'la Station se relie quand le hub retrouve son AC',
                     lambda p: liaison_vue(p).get('state') == 'ok' and liaison_vue(p).get('last_error_code') is None, 300)
        for p in piles:
            verifier(p, liaison_vue(p).get('state') == 'ok', 'AC d\'origine revenue : liaison rétablie', liaison_vue(p))
        emetteur.fin.set()

        # 12. Station à trois récepteurs (essai Rust `trois_recepteurs_une_demarche_trois_bases_sans_saisie`) :
        #     une seule demande, une seule réponse de l'opérateur, trois bases créées, réglages écrits
        #     sans rien saisir.
        ids, noms = [i for i, _ in TROIS], [m for _, m in TROIS]

        def trois(p):
            e, h = p.e, p.h
            d = e.racine / 'station3'
            (d / 'secrets').mkdir(parents=True)
            api = p.ports['api3'] = port_neuf(p)
            p.ports['autre_caster'] = port_neuf(p)
            texte = TOML_TROIS.format(api=api)
            for k, (ident, mp) in enumerate(TROIS):
                p.ports[f'rx3_{k}'] = port_neuf(p)
                (d / 'secrets' / f'c-{mp}').write_text('pw\n')
                os.chmod(d / 'secrets' / f'c-{mp}', 0o600)
                texte += TOML_TROIS_CHAINE.format(id=ident, rx=p.ports[f'rx3_{k}'], autre=p.ports['autre_caster'], mp=mp)
            (d / 'station.toml').write_text(texte)
            p.station3 = Programme('station', [programme_station, '--config', d / 'station.toml'], d)
            progs.append(p.station3)
            p.station3.lancer()
            verifier(p, attendre_http(api), 'la Station à trois récepteurs démarre', p.station3.texte()[-300:])
            vs.http(api, 'POST', '/api/login/setup', {'password': vs.MDP})
            r = demander_liaison(p, f'https://{adresse_stations(p)}', pipelines=ids, api=api)
            if p.accord:
                verifier(p, r[0] == 422 and isinstance(r[1], dict) and r[1].get('code') == 'pipeline_invalid',
                         'trois récepteurs désactivés : la Station refuse la demande', r)
                note(p, 'trois récepteurs désactivés : réponse de la Station', r)
                verifier(p, not any(v.startswith('Station aux trois recepteurs |') for v in demandes(p, 'trois récepteurs désactivés')),
                         'trois récepteurs désactivés : rien n\'est envoyé au hub')
                p.station3.arreter()
                (d / 'station.toml').write_text(texte.replace('enabled = false\n', ''))
                p.station3.lancer()
                verifier(p, attendre_http(api), 'la Station répond une fois ses trois récepteurs activés', p.station3.texte()[-300:])
                r = demander_liaison(p, f'https://{adresse_stations(p)}', pipelines=ids, api=api)
            code = r[1].get('code') if isinstance(r[1], dict) else None
            verifier(p, etat_demande(r) == 'pending' and par_accord(r) == p.accord and bool(code) != p.accord,
                     'trois récepteurs : une seule demande' + ('' if p.accord else ', un seul code'), r)
            note(p, 'trois récepteurs : demande', sans_code(r))
            r = e.http(h, 'GET', '/api/v1/pairing', jeton=p.jwt, relever=False)
            vue = next((x for x in r.g('requests') or [] if x.get('name') == 'Station aux trois recepteurs'), {})
            e.note('trois récepteurs : la demande vue par l\'opérateur du hub',
                   {k: vue.get(k) for k in ('name', 'state', 'proposed', 'pipelines', 'receivers', 'edition')})
            verifier(p, vue.get('proposed') == noms and vue.get('pipelines') == ids and vue.get('receivers') == ids and vue.get('code') is None,
                     'le hub propose les trois noms repris des casters de la Station, et lit les modèles des récepteurs', vue)
            r = e.http(h, 'POST', f'/api/v1/pairing/{vue.get("id")}/accept', jeton=p.jwt, masques=('id',),
                       json=dict({'mountpoints': noms, 'create': True}, **({'code': code} if code else {})),
                       nom='trois récepteurs : acceptation telle quelle')
            verifier(p, r.statut == 200 and r.g('mountpoints') == noms, 'acceptation telle quelle : trois bases', (r.statut, r.j))
            e.note('trois récepteurs : bases et jetons créés par le hub', e.sql(
                h, "SELECT concat_ws(' | ', b.mountpoint, b.state, b.source_password IS NOT NULL, "
                   "(SELECT count(*) FROM station_tokens t WHERE t.mountpoint = b.mountpoint AND t.revoked_at IS NULL)) "
                   "FROM bases b WHERE b.mountpoint LIKE 'TROIS%' ORDER BY 1").split('\n'))
            r = liaison_enregistree(p, api)
            verifier(p, etat_demande(r) == 'done' and r[1].get('saved') is True,
                     'la Station enregistre ses trois liaisons et confirme', r)
            note(p, 'trois récepteurs : liaisons enregistrées', r)
            fin = p.station3.attendre_fin(15)
            verifier(p, fin == 76, 'la Station à trois récepteurs sort avec le code 76', fin)
            ecrit = (d / 'station.toml').read_text()
            verifier(p, ecrit.count('[[hub]]') == 3 and all(f'mountpoint = "{m}"' in ecrit for m in noms),
                     'réglages réécrits : trois liaisons au hub', ecrit[-900:])
            # Réglages écrits, relevés : ports remplacés par leur rôle, noms de fichiers
            # tirés au hasard et clé de publication (propre à chaque hub) masqués.
            lisible = re.sub(r'ed25519:[A-Za-z0-9+/=]+', 'ed25519:<clé>', sans_tirage(ecrit))
            note(p, 'trois récepteurs : réglages écrits par la Station', lisible.split('\n'))
            e.note('trois récepteurs : secrets écrits (nom, droits)', sorted(
                (sans_tirage(f.name), oct(f.stat().st_mode & 0o777))
                for f in (d / 'secrets').iterdir() if f.name != 'sessions.json'))
        vhc.tous(piles, trois)
        time.sleep(1.0)
        fini = True
    except Exception:
        interrompu = 'pilote interrompu : ' + traceback.format_exc(limit=8)
    finally:
        if 'emetteur' in locals():
            emetteur.fin.set()
        for p in piles:
            if hasattr(p, 'relais'):
                p.relais.fermer()
        codes = [(x.nom, x.arreter()) for x in progs]
        for p in piles:
            # 76 : la Station à trois récepteurs, sortie d'elle-même (contrôlé plus haut). Le rover n'intercepte pas SIGTERM.
            p.defauts += [f'{nom} : arrêt avec le code {code}' for nom, code in codes
                          if code not in (0, {'rover': -15, 'station': 76}.get(nom))]
            for srv in ('rx', 'rover_rx'):
                if hasattr(p, srv):
                    getattr(p, srv).fin.set()
            for nom in ('station', 'rover', 'station3'):
                prog = getattr(p, nom, None)
                if prog and any(m in prog.texte() for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:')):
                    p.defauts.append(f"{nom} : rapport d'assainisseur dans son journal")
            try:
                p.arreter_services()
            except Exception:
                p.defauts.append('arrêt des services : ' + traceback.format_exc(limit=5))
            p.e.terminer()
        sortie = ICI.parent / 'build' / 'verif-station-chaine'
        sortie.mkdir(parents=True, exist_ok=True)
        for p in piles:
            shutil.rmtree(sortie / p.cote, ignore_errors=True)
            shutil.copytree(p.e.racine, sortie / p.cote, ignore=shutil.ignore_patterns('archive', 'tls', 'tls-d-origine', 'bin', 'installe', 'updates', '*.rtcm3', '*.key'))
            (sortie / f'releve-{p.cote}.json').write_text(json.dumps(p.e.releve, ensure_ascii=False, indent=1, default=str))
        cadre.fermer(pil)
    defauts = ([interrompu] if interrompu else []) + [x for p in piles for x in p.defauts]
    for x in defauts:
        print(f'DÉFAUT {x[:1500]}')
    n_v = sum(len(p.e.verifs) for p in piles)
    print(f'TOTAL (Station, rover et hub, tout en C) : {n_v} contrôles, {len(defauts)} défaut(s)')
    return 1 if not fini or defauts else 0


if __name__ == '__main__':
    sys.exit(main())
