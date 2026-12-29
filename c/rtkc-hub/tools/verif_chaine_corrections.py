#!/usr/bin/env python3
"""Vérification de bout en bout, étape 4 : la chaîne complète des corrections, tout en C.

    récepteurs (réseau simulé, rejoué) → Station → caster → station virtuelle (VRS) → rover
                                                         └→ base la plus proche (NEAR) → client

Une pile tourne dans un espace réseau privé (rien ne sort de la machine) :

  rejeu (gnss-vrs) → Station → caster → service VRS (gnss-vrs) → rover

Le caster est le vrai caster du dépôt (caster C23 de la copie épinglée caster/, construit par
scripts/caster-c23.sh), avec deux points de
montage virtuels : VRS (il demande la station virtuelle au service) et NEAR (base la plus proche).
Les mêmes fichiers d'un réseau simulé de quatre bases (`gnss-sim network`, reproductible) sont
rejoués, à une horloge accélérée (une époque de 30 s toutes les 0,5 s) :

  1. `gnss-vrs repetition rejeu` joue les quatre récepteurs : il remet le flux RTCM de chaque base
     au pilote, qui le sert à la Station comme le ferait un récepteur sur son port ;
  2. la Station (mode pro, quatre chaînes) publie les quatre bases au caster ;
  3. le service de station virtuelle (`gnss-vrs repetition reseau`) s'abonne aux quatre bases sur le
     caster, fixe le réseau, puis répond au caster pour chaque rover ;
  4. le rover (faux récepteur NMEA) s'abonne au point de montage VRS : le caster relaie sa position
     au service et lui rend la station virtuelle ; un client NTRIP s'abonne à NEAR.

Vérifié : les quatre bases passent par la Station et le caster ; le réseau est fixé et servi sans interruption ;
la station virtuelle reçue par le récepteur du rover (trames entières, placée à la position du rover, une époque
toutes les 30 s sans trou) ; la base la plus
proche reçue par le client, trame pour trame celle que son récepteur a émise ; l'état de la Station et du rover ; l'arrêt propre de chaque programme.

    python3 -I tools/verif_chaine_corrections.py --sim …/gnss-sim --caster …/caster \\
        --vrs-c …/gnss-vrs --station-c … --rover-c …
"""
import argparse
import calendar
import json
import math
import os
import shutil
import socket
import subprocess
import sys
import threading
import time
import traceback
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path[:0] = [str(ICI.parent / 'banc'), str(ICI)]

# Réseau serré, en losange (liaisons de 8 km), celui de scripts/e2e-repli-vrs.sh. Le rover est à
# 2,7 km de V1 (dans la fenêtre de la station virtuelle : 1 à 50 km) ; le client « NEAR » à 0,9 km de V3.
BASES = {'V1': (46.0, 4.05, 300), 'V2': (46.035, 4.14, 250), 'V3': (46.07, 4.05, 400), 'V4': (46.035, 3.96, 350)}
ROVER = (46.02, 4.03, 280)
PROCHE = (46.075, 4.06, 300)
VITESSE, PAS = 60, 30          # une époque de 30 s toutes les 0,5 s d'horloge
FIXE_AU_PLUS_TARD, MESURE_S = 150, 60
# Codes d'arrêt admis quand ce n'est pas 0 : gnss-vrs et le rover n'interceptent pas SIGTERM. Leurs fuites de mémoire
# ne se voient donc pas ici (LeakSanitizer ne parle qu'à une fin normale).
ARRETS = {'rejeu': (0, -15), 'service': (0, -15), 'rover': (0, -15)}

ANTEX_VIDE = ('     1.4            M                                       ANTEX VERSION / SYST\n'
              'A                                                           PCV TYPE / REFANT\n'
              '                                                            END OF HEADER\n')

CASTER_YAML = """listen:
  - port: {pc}
    ip: 127.0.0.1
    no_adm: true
host_auth_file: {d}/host.auth
blocklist_file: {d}/blocklist
source_auth_file: {d}/source.auth
sourcetable_file: {d}/sourcetable.dat
log: {d}/caster.log
access_log: {d}/access.log
log_level: INFO
admin_user: admin
vbs:
  - host: 127.0.0.1
    port: {pv}
    vbs_min_km: 1
    vbs_max_km: 50
    hysteresis_m: 500
    vbs_mountpoint: VRS
"""

TOML_STATION = """mode = "pro"

[station]
name = "Station du reseau"

[api]
listen = "127.0.0.1:{api}"
"""

TOML_CHAINE = """
[[pipeline]]
id = "{id}"

[[pipeline.input]]
kind = "tcp"
address = "127.0.0.1:{rx}"

[[pipeline.output]]
kind = "ntrip"
host = "127.0.0.1"
port = {pc}
mountpoint = "{mp}"
version = 2
user = "{mp}"
password_file = "secrets/{mp}"
"""

TOML_ROVER = """version = 1

[receiver]
kind = "tcp"
address = "127.0.0.1:{rx}"

[ntrip]
host = "127.0.0.1"
port = {pc}
mountpoint = "VRS"
version = 1
gga_interval_s = 1
wait_position_s = 20

[[nmea]]
kind = "tcp_server"
listen = "127.0.0.1:{nmea}"
max_clients = 2

[api]
listen = "127.0.0.1:{api}"
"""


def phrase(corps):
    cs = 0
    for b in corps.encode():
        cs ^= b
    return f'${corps}*{cs:02X}\r\n'.encode()


def dm(v, pos, neg, n):
    h = pos if v >= 0 else neg
    v = abs(v)
    d = int(v)
    return f'{d:0{n}d}{(v - d) * 60:08.5f},{h}'


def epoque_de(trame):
    """(numéro de message, époque en ms) d'une trame RTCM MSM (1071 à 1127) ; (numéro, None) sinon."""
    if len(trame) < 14:
        return (0, None)
    n = int.from_bytes(trame[3:11], 'big')
    msg = n >> 52
    if 1071 <= msg <= 1127:
        return (msg, (n >> 10) & 0x3FFFFFFF)
    return (msg, None)


def position_de(trame):
    """Position ECEF (m) d'une trame RTCM 1005 ou 1006."""
    n = int.from_bytes(trame[3:22], 'big')   # 152 bits
    def signe(debut):
        v = (n >> (152 - debut - 38)) & ((1 << 38) - 1)
        return (v - (1 << 38) if v >> 37 else v) * 1e-4
    return signe(34), signe(74), signe(114)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--sim', required=True, help='gnss-sim (réseau simulé écrit en fichiers)')
    ap.add_argument('--caster', required=True)
    ap.add_argument('--vrs-c', required=True)
    ap.add_argument('--station-c', required=True)
    ap.add_argument('--rover-c', required=True)
    args = ap.parse_args()
    os.environ.setdefault('BANC_DIR', os.environ.get('VERIF_DIR', '/var/tmp/hubc-verif6') + '-banc')
    import compare_qc_service as qcs
    import verif_cadre as cadre
    import verif_hub_complet as vhc
    import verif_station as vs
    cadre.entrer_espace(__file__)
    subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)

    racine = Path(os.environ.get('VERIF_DIR', '/var/tmp/hubc-verif6'))
    shutil.rmtree(racine, ignore_errors=True)
    racine.mkdir(parents=True)
    binaires = {k: str(Path(v).resolve()) for k, v in (('vrs', args.vrs_c), ('station', args.station_c), ('rover', args.rover_c))}
    caster = str(Path(args.caster).resolve())

    class Recepteur(vs.Ecoute):
        """Port d'un récepteur de la Station : le pilote y sert le flux que le rejeu lui remet."""

        def __init__(self, port):
            self.conn, self.remis = None, bytearray()
            super().__init__(port)

        def servir(self, c):
            self.conn = c
            c.settimeout(0.5)
            while not self.fin.is_set() and self.conn is c:
                try:
                    if not c.recv(4096):
                        return
                except socket.timeout:
                    continue

        def remettre(self, octets):
            self.remis += octets
            c = self.conn
            if c:
                try:
                    c.sendall(octets)
                except OSError:
                    pass

    class Collecte(vs.Ecoute):
        """Ce que le rejeu prend pour un caster : il y dépose chaque base (NTRIP 1, « SOURCE mot de
        passe /base ») ; le pilote remet les octets au port du récepteur de cette base."""

        def __init__(self, port, recepteurs):
            self.recepteurs, self.depots = recepteurs, []
            super().__init__(port)

        def servir(self, c):
            c.settimeout(30)
            tete = b''
            while b'\r\n\r\n' not in tete:
                x = c.recv(1)
                if not x:
                    return
                tete += x
            mots = tete.split(b'\r\n')[0].decode('latin-1').split()
            base = mots[2].lstrip('/') if len(mots) >= 3 and mots[0] == 'SOURCE' else None
            self.depots.append(tete.split(b'\r\n')[0].decode('latin-1'))
            if base not in self.recepteurs:
                c.sendall(b'ERROR - Bad Mountpoint\r\n\r\n')
                return
            c.sendall(b'ICY 200 OK\r\n\r\n')
            c.settimeout(0.5)
            while not self.fin.is_set():
                try:
                    x = c.recv(65536)
                except socket.timeout:
                    continue
                if not x:
                    return
                self.recepteurs[base].remettre(x)

    class RecepteurRover(vs.Ecoute):
        """Faux récepteur du rover : sa position (RMC et GGA, solution fixe) chaque seconde ; garde
        ce que le rover lui écrit (les corrections recues du caster)."""

        def __init__(self, port):
            self.recu = bytearray()
            super().__init__(port)

        def servir(self, c):
            c.settimeout(0.2)
            k, prochain = 0, time.time()
            la, lo = dm(ROVER[0], 'N', 'S', 2), dm(ROVER[1], 'E', 'W', 3)
            while not self.fin.is_set():
                if time.time() >= prochain:
                    t = f'1200{k % 60:02d}.00'
                    c.sendall(phrase(f'GNRMC,{t},A,{la},{lo},0.010,,281126,,,R,V')
                              + phrase(f'GNGGA,{t},{la},{lo},4,12,0.60,{ROVER[2] - 48:.3f},M,48.000,M,1.0,0001'))
                    k += 1
                    prochain += 1.0
                try:
                    x = c.recv(65536)
                except socket.timeout:
                    continue
                if not x:
                    return
                self.recu += x

    class Programme:
        def __init__(self, nom, cmd, dossier):
            self.nom, self.cmd, self.d, self.proc = nom, [str(c) for c in cmd], dossier, None
            self.env = {'PATH': '/usr/bin:/bin', 'HOME': str(dossier), 'RUST_LOG': 'info', 'STATION_BASE_DIR': str(dossier),
                        'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1', 'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1'}

        def lancer(self):
            self.journal = (self.d / f'{self.nom}.log').open('ab')
            self.proc = subprocess.Popen(self.cmd, cwd=self.d, stdout=self.journal, stderr=subprocess.STDOUT, env=self.env)

        def vivant(self):
            return self.proc is not None and self.proc.poll() is None

        def arreter(self):
            if self.vivant():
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

    class Pile:
        def __init__(self, cote):
            self.cote, self.d = cote, racine / cote
            self.d.mkdir()
            self.verifs, self.releve, self.defauts, self.progs = [], [], [], []
            self.ports = {k: vs.port_libre() for k in ('caster', 'service', 'collecte', 'api', 'rover_rx', 'rover_api', 'rover_nmea',
                                                         'rx_V1', 'rx_V2', 'rx_V3', 'rx_V4')}

        def verifier(self, ok, quoi, detail=''):
            self.verifs.append((quoi, bool(ok)))
            if not ok:
                self.defauts.append(f'{quoi} — {str(detail)[:500]}')

        def note(self, nom, valeur):
            self.releve.append((nom, vs.roles(vs.masquer(json.loads(json.dumps(valeur))), self.ports)))

        def programme(self, nom, cmd, dossier=None):
            p = Programme(nom, cmd, dossier or self.d)
            self.progs.append(p)
            p.lancer()
            return p

    def attendre(quoi, cond, delai):
        fin = time.time() + delai
        while time.time() < fin:
            if all(cond(p) for p in piles):
                return True
            time.sleep(0.5)
        for p in piles:
            if not cond(p):
                p.defauts.append(f'attente dépassée ({delai} s) : {quoi}')
        return False

    def tous(f):
        fils = []
        for p in piles:
            def un(p=p):
                try:
                    f(p)
                except Exception:
                    p.defauts.append('étape interrompue : ' + traceback.format_exc(limit=5))
            t = threading.Thread(target=un)
            t.start()
            fils.append(t)
        for t in fils:
            t.join()

    def http_ok(port, chemin, delai=30):
        fin = time.time() + delai
        while time.time() < fin:
            if vs.http(port, 'GET', chemin, delai=2)[0]:
                return True
            time.sleep(0.1)
        return False

    def journal(p):
        """Lignes du journal du service de station virtuelle (une par époque traitée)."""
        f = p.d / 'reseau.csv'
        if not f.exists():
            return []
        lignes = f.read_text(errors='replace').split('\n')
        cles = lignes[0].split(',') if lignes else []
        return [dict(zip(cles, l.split(','))) for l in lignes[1:] if l.count(',') == len(cles) - 1]

    piles, interrompu, fini = [], None, False
    try:
        # Le réseau simulé : rejoué par le pilote.
        duree_s = (FIXE_AU_PLUS_TARD + MESURE_S + 90) * VITESSE
        donnees = racine / 'reseau'
        r = subprocess.run([str(Path(args.sim).resolve()), 'network', str(donnees), str(duree_s), str(PAS), '7',
                            'lat=46.035', 'lon=4.05', 'h=300'] + [f'base={b}@{la},{lo},{h}' for b, (la, lo, h) in BASES.items()],
                           capture_output=True, text=True, timeout=900)
        if r.returncode != 0:
            raise RuntimeError(f'gnss-sim network : {r.stderr[-400:]}')
        debut_unix = debut_h = None
        for ligne in (donnees / 'V1.obs').open():
            if ligne.startswith('>'):
                m = ligne.split()
                a, mo, j, h, mi = (int(x) for x in m[1:6])
                s = float(m[6])
                debut_unix = calendar.timegm((a, mo, j, h, mi, 0)) + int(s) - 18
                debut_h = '%.6f' % ((h * 3600 + mi * 60 + s) / 3600)
                break
        if debut_unix is None:
            raise RuntimeError('début du réseau simulé illisible')
        (racine / 'vide.atx').write_text(ANTEX_VIDE)

        piles.append(Pile('c'))

        # Caster, récepteurs du pilote, Station.
        def socle(p):
            d = p.d
            (d / 'source.auth').write_text(''.join(f'{b}:{b}:mdp-{b}\n' for b in BASES))
            (d / 'host.auth').write_text('# vide\n')
            (d / 'blocklist').write_text('127.0.0.1 -1\n')
            table = ['STR;NEAR;NEAR;RTCM 3.3;1005(10),1077(1),1097(1);2;GPS+GAL;RTKC-HUB;FRA;46.000;4.000;1;0;RTK Community-NEAR;none;B;N;;',
                     'STR;VRS;VRS;RTCM 3.3;1005(10),1077(1),1097(1);2;GPS+GAL;RTKC-HUB;FRA;46.000;4.000;1;0;RTK Community-VBS;none;B;N;;']
            table += [f'STR;{b};{b};RTCM 3.3;1005(10),1077(1),1097(1);2;GPS+GAL;RTKC-HUB;FRA;{la};{lo};0;0;RtkcHub;none;B;N;;'
                      for b, (la, lo, _) in BASES.items()]
            (d / 'sourcetable.dat').write_text('\n'.join(table) + '\n')
            (d / 'caster.yaml').write_text(CASTER_YAML.format(pc=p.ports['caster'], pv=p.ports['service'], d=d))
            p.caster = p.programme('caster', [caster, '-c', d / 'caster.yaml'])
            p.rx = {b: Recepteur(p.ports[f'rx_{b}']) for b in BASES}
            p.collecte = Collecte(p.ports['collecte'], p.rx)
            ds = d / 'station'
            (ds / 'secrets').mkdir(parents=True)
            texte = TOML_STATION.format(api=p.ports['api'])
            for b in BASES:
                (ds / 'secrets' / b).write_text(f'mdp-{b}\n')
                os.chmod(ds / 'secrets' / b, 0o600)
                texte += TOML_CHAINE.format(id=b.lower(), rx=p.ports[f'rx_{b}'], pc=p.ports['caster'], mp=b)
            (ds / 'station.toml').write_text(texte)
            p.station = p.programme('station', [binaires['station'], '--config', ds / 'station.toml'], ds)
            p.verifier(http_ok(p.ports['api'], '/health'), 'la Station (mode pro, quatre récepteurs) démarre', p.station.texte()[-400:])
        tous(socle)

        # Rejeu des récepteurs et service de station virtuelle, à la même horloge.
        depart = int(time.time()) + 6
        horloge = ['--decalage', str(depart - debut_unix), '--vitesse', str(VITESSE), '--depart-mur', str(depart)]

        def chaine(p):
            vrs = binaires['vrs']
            p.rejeu = p.programme('rejeu', [vrs, 'repetition', 'rejeu', '--simule', donnees, '--caster', f'127.0.0.1:{p.ports["collecte"]}',
                                            '--mdp', ','.join(f'{b}=mdp-{b}' for b in BASES), '--debut-h', debut_h,
                                            '--heures', str(duree_s // 3600 + 1)] + horloge)
            p.service = p.programme('service', [vrs, 'repetition', 'reseau', '--caster', f'127.0.0.1:{p.ports["caster"]}',
                                                '--bases', ','.join(BASES), '--atx', racine / 'vide.atx',
                                                '--ecoute', f'127.0.0.1:{p.ports["service"]}',
                                                '--sonde', ','.join(str(x) for x in ROVER), '--journal', p.d / 'reseau.csv',
                                                '--attente-s', '60'] + horloge)
        tous(chaine)

        def sert(p):
            j = journal(p)
            return bool(j) and j[-1].get('sonde') == 'SERT'
        fixe = attendre('réseau fixé : le service peut servir la position du rover', sert, FIXE_AU_PLUS_TARD)
        for p in piles:
            p.verifier(fixe and p.rejeu.vivant() and p.service.vivant() and p.station.vivant(),
                       'les quatre bases passent par la Station et le caster ; le service de station virtuelle fixe le réseau',
                       (p.service.texte()[-300:], p.rejeu.texte()[-200:]))
            p.note('dépôts du rejeu (les quatre récepteurs)', sorted(p.collecte.depots))

        # Le rover (station virtuelle) et un client (base la plus proche).
        def clients(p):
            d = p.d / 'rover'
            d.mkdir()
            p.rover_rx = RecepteurRover(p.ports['rover_rx'])
            (d / 'rover.toml').write_text(TOML_ROVER.format(rx=p.ports['rover_rx'], pc=p.ports['caster'], api=p.ports['rover_api'],
                                                           nmea=p.ports['rover_nmea']))
            p.rover = p.programme('rover', [binaires['rover'], '--config', d / 'rover.toml'], d)
            p.verifier(http_ok(p.ports['rover_api'], '/api/v1/status'), 'le rover démarre', p.rover.texte()[-300:])
            p.proche = vhc.Rover(p.ports['caster'], 'NEAR', vhc.gga(PROCHE[0], PROCHE[1]))
        tous(clients)
        for p in piles:
            p.avant = len(journal(p))   # lignes du service écrites avant la mesure
        servis = attendre('rover servi par la station virtuelle, client servi par la base la plus proche',
                          lambda p: len(p.rover_rx.recu) > 2000 and len(p.proche.recu) > 2000, 60)
        time.sleep(MESURE_S)
        # États relevés sans leurs compteurs (octets, trames, positions envoyées) : le flux coule pendant
        # la lecture, et le rover s'est branché à sa seconde.
        def etats(p):
            st = vs.http(p.ports['api'], 'GET', '/api/status')
            chaines = st[1].get('pipelines') if isinstance(st[1], dict) else None
            p.note('état de la Station : ses quatre chaînes', [
                {'id': c.get('id'), 'entrées': [i.get('state') for i in c.get('inputs') or []],
                 'sorties': [(o.get('kind'), o.get('state'), o.get('label')) for o in c.get('outputs') or []],
                 'types': sorted(c.get('types') or {})} for c in chaines or []])
            p.verifier(isinstance(chaines, list) and len(chaines) == 4 and all(
                any(o.get('state') == 'connected' for o in c.get('outputs') or []) for c in chaines),
                'Station : ses quatre chaînes publient au caster', st)
            rv = vs.http(p.ports['rover_api'], 'GET', '/api/v1/status')
            cor = rv[1].get('corrections') if isinstance(rv[1], dict) else None
            p.note('état du rover : corrections', {k: (cor or {}).get(k) for k in (
                'state', 'mountpoint', 'label', 'last_error', 'base_station_id', 'crc_errors', 'frames_dropped', 'enabled')})
            p.verifier(isinstance(cor, dict) and cor.get('state') == 'connected' and cor.get('frames_dropped') == 0
                       and cor.get('crc_errors') == 0, 'rover : connecté au point de montage VRS, aucune trame perdue ni abîmée', cor)
        tous(etats)

        # Ce que chacun a reçu, époque par époque.
        def par_epoque(octets):
            """{époque: trames MSM de cette époque, dans l'ordre} et l'ensemble des autres trames."""
            epoques, autres = {}, set()
            for t in qcs.trames(bytes(octets)):
                msg, ep = epoque_de(t)
                if ep is None:
                    autres.add(bytes(t))
                else:
                    epoques.setdefault(ep, []).append(bytes(t))
            return epoques, autres

        for p in piles:
            p.proche.fermer()
            virtuelle, autres_v = par_epoque(p.rover_rx.recu)
            proche, autres_p = par_epoque(p.proche.recu)
            # (le flux coule encore : la dernière trame peut être en cours d'écriture)
            entieres, tout = b''.join(qcs.trames(bytes(p.rover_rx.recu))), bytes(p.rover_rx.recu)
            p.verifier(servis and len(virtuelle) >= MESURE_S and tout.startswith(entieres) and len(tout) - len(entieres) < 1500,
                       'le rover reçoit la station virtuelle et l\'écrit à son récepteur (trames RTCM entières)',
                       (len(virtuelle), len(p.rover_rx.recu), p.rover.texte()[-300:]))
            types_v = sorted({epoque_de(t)[0] for ts in virtuelle.values() for t in ts} | {epoque_de(t)[0] for t in autres_v})
            p.verifier({1005, 1006} & set(types_v) and any(1071 <= m <= 1127 for m in types_v),
                       'station virtuelle : position de référence et observations MSM', types_v)
            p.note('types de messages de la station virtuelle', types_v)
            # Placée là où est le rover, à la finesse près de sa phrase GGA (position à 2 cm, altitude au millimètre).
            places = {position_de(t) for t in autres_v if epoque_de(t)[0] in (1005, 1006)}
            ecarts_m = [math.dist(x, qcs.ecef(*ROVER)) for x in places]
            p.verifier(ecarts_m and max(ecarts_m) < 0.05, 'station virtuelle : à la position du rover, à 5 cm près', ecarts_m)
            suivies = sorted(virtuelle)
            trous = [(a, b) for a, b in zip(suivies, suivies[1:]) if b - a != PAS * 1000]
            p.verifier(not trous, f'station virtuelle : une époque toutes les {PAS} s, sans trou', trous[:5])
            p.verifier(len(proche) >= MESURE_S, 'le client NEAR reçoit la base la plus proche', (len(proche), p.proche.reponse[:80]))
            # Le client NEAR est à 0,9 km de V3 : il reçoit chaque époque telle que le récepteur de V3 l'a émise.
            # (sans la première ni la dernière, peut-être coupées ; la Station retire une partie des autres trames)
            emise, _ = par_epoque(p.rx['V3'].remis)
            suite = sorted(emise)
            bornes = [suite.index(e) for e in (min(proche, default=None), max(proche, default=None)) if e in emise]
            milieu = suite[bornes[0] + 1:bornes[1]] if len(bornes) == 2 else []
            fausses = [e for e in milieu if proche.get(e) != emise[e]]
            p.verifier(len(milieu) >= MESURE_S // 2 and not fausses and set(proche) <= set(emise),
                       'la base la plus proche est V3, chaque époque telle que son récepteur l\'a émise, sans perte',
                       (len(milieu), len(fausses), fausses[:3], len(set(proche) - set(emise))))
            p.note('types de messages de la base la plus proche',
                   sorted({epoque_de(t)[0] for ts in proche.values() for t in ts} | {epoque_de(t)[0] for t in autres_p}))
            j = journal(p)[p.avant:]
            refus = [l for l in j if l.get('sonde') != 'SERT']
            p.verifier(len(j) >= MESURE_S and not refus, 'le service sert sans interruption pendant la mesure', (len(j), refus[:3]))
            for prog in (p.rejeu, p.service, p.station, p.rover, p.caster):
                p.verifier(prog.vivant(), f'{prog.nom} : toujours en marche à la fin de la mesure', prog.texte()[-300:])
        fini = True
    except Exception:
        interrompu = 'pilote interrompu : ' + traceback.format_exc(limit=8)
    finally:
        for p in piles:
            for prog in reversed(p.progs):
                code = prog.arreter()
                # Après l'arrêt : les fuites de mémoire ne sont dites qu'à ce moment-là.
                rapport = [m for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:') if m in prog.texte()]
                p.verifier(code in ARRETS.get(prog.nom, (0,)) and not rapport, f'{prog.nom} : arrêt propre, aucun rapport d\'assainisseur',
                           (code, rapport, prog.texte()[-300:]))
        sortie = ICI.parent / 'build' / 'verif-chaine-corrections'
        shutil.rmtree(sortie, ignore_errors=True)
        sortie.mkdir(parents=True, exist_ok=True)
        for p in piles:
            shutil.copytree(p.d, sortie / p.cote, ignore=shutil.ignore_patterns('*.obs', 'secrets'))
            (sortie / f'releve-{p.cote}.json').write_text(json.dumps(p.releve, ensure_ascii=False, indent=1, default=str))
        shutil.rmtree(racine, ignore_errors=True)
    defauts = ([interrompu] if interrompu else []) + [x for p in piles for x in p.defauts]
    for x in defauts:
        print(f'DÉFAUT {x[:1500]}')
    print(f'TOTAL (chaîne des corrections, tout en C) : {sum(len(p.verifs) for p in piles)} contrôles, {len(defauts)} défaut(s)')
    return 1 if not fini or defauts else 0


if __name__ == '__main__':
    sys.exit(main())
