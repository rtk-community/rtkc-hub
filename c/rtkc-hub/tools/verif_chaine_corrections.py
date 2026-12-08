#!/usr/bin/env python3
"""Vérification de bout en bout, étape 4 : la chaîne complète des corrections, en C comme en Rust.

    récepteurs (réseau simulé, rejoué) → Station → caster → station virtuelle (VRS) → rover
                                                         └→ base la plus proche (NEAR) → client

Deux piles tournent côte à côte dans un espace réseau privé (rien ne sort de la machine) :

  pile Rust : rejeu (gnss-vrs Rust) → Station Rust → caster → service VRS (gnss-vrs Rust) → rover Rust
  pile C    : rejeu (gnss-vrs C)    → Station C    → caster → service VRS (gnss-vrs C)    → rover C

Le caster est le vrai caster du dépôt (caster C23 de la copie épinglée caster/, construit par
scripts/caster-c23.sh), le même des deux côtés, avec deux points de
montage virtuels : VRS (il demande la station virtuelle au service) et NEAR (base la plus proche).
Les mêmes fichiers d'un réseau simulé de quatre bases (`gnss-sim network`, reproductible) sont
rejoués des deux côtés, à la même horloge (une époque de 30 s toutes les 0,5 s) :

  1. `gnss-vrs repetition rejeu` joue les quatre récepteurs : il remet le flux RTCM de chaque base
     au pilote, qui le sert à la Station comme le ferait un récepteur sur son port ;
  2. la Station (mode pro, quatre chaînes) publie les quatre bases au caster ;
  3. le service de station virtuelle (`gnss-vrs repetition reseau`) s'abonne aux quatre bases sur le
     caster, fixe le réseau, puis répond au caster pour chaque rover ;
  4. le rover (faux récepteur NMEA) s'abonne au point de montage VRS : le caster relaie sa position
     au service et lui rend la station virtuelle ; un client NTRIP s'abonne à NEAR.

Vérifié sur chaque pile, et comparé entre les deux : ce que la Station publie (trames des quatre
bases), la station virtuelle reçue par le récepteur du rover et la base la plus proche reçue par
le client (époque par époque, à l'octet près), le journal du service (réseau fixé, satellites),
l'état de la Station et du rover.

Variante « Station C seule » (`--station-c-seule`, `make verif-chaine-corrections-c`) : la Station C
prend aussi la place de la Station Rust dans la pile Rust (gnss-vrs et rover Rust inchangés). Preuve
de référence depuis la décision du propriétaire du 16/12/2026 (la Station passe sans Rust) : chaque
contrôle de chaque pile reste fait, et la comparaison mesure toujours gnss-vrs C et le rover C
contre leurs versions Rust, avec la même Station ; la parité de la Station elle-même avec la Station
Rust n'est plus mesurée ici (dernier résultat : c_port/docs/station-parite-instantane.md).

    python3 -I tools/verif_chaine_corrections.py --sim …/gnss-sim --caster …/caster \\
        --vrs-rust …/gnss-vrs --vrs-c …/gnss-vrs --station-rust … --station-c … \\
        --rover-rust … --rover-c … [--temoin]
"""
import argparse
import calendar
import json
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


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--sim', required=True, help='gnss-sim (réseau simulé écrit en fichiers, les mêmes pour les deux piles)')
    ap.add_argument('--caster', required=True)
    ap.add_argument('--vrs-rust', required=True)
    ap.add_argument('--vrs-c', required=True)
    ap.add_argument('--station-rust', help='inutile avec --station-c-seule')
    ap.add_argument('--station-c', required=True)
    ap.add_argument('--rover-rust', required=True)
    ap.add_argument('--rover-c', required=True)
    ap.add_argument('--temoin', action='store_true', help='pile Rust contre une seconde pile Rust (réglage des masques)')
    ap.add_argument('--station-c-seule', action='store_true',
                    help='la Station C dans les deux piles (sans la Station Rust)')
    args = ap.parse_args()
    if not args.station_c_seule and not args.station_rust:
        ap.error('--station-rust est demandé, sauf avec --station-c-seule')
    if args.station_c_seule and args.temoin:
        ap.error('--temoin et --station-c-seule s\'excluent')
    if args.station_c_seule:
        args.station_rust = args.station_c
        print('Station C seule : la Station C dans les deux piles ; parité de la Station avec le Rust NON VÉRIFIÉE ici')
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
    binaires = {
        'rust': {'vrs': args.vrs_rust, 'station': args.station_rust, 'rover': args.rover_rust},
        'c': {'vrs': args.vrs_rust if args.temoin else args.vrs_c,
              'station': args.station_rust if args.temoin else args.station_c,
              'rover': args.rover_rust if args.temoin else args.rover_c}}
    for cote in binaires:
        for k in binaires[cote]:
            binaires[cote][k] = str(Path(binaires[cote][k]).resolve())
    caster = str(Path(args.caster).resolve())

    class Recepteur(vs.Ecoute):
        """Port d'un récepteur de la Station : le pilote y sert le flux que le rejeu lui remet."""

        def __init__(self, port):
            self.conn, self.remis = None, 0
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
            self.remis += len(octets)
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
        ce que le rover lui écrit (les corrections reçues du caster)."""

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

    piles, ecarts, fini = [], [], False
    try:
        # Le réseau simulé : les mêmes fichiers pour les deux piles.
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

        for cote in ('rust', 'c'):
            piles.append(Pile(cote))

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
            p.station = p.programme('station', [binaires[p.cote]['station'], '--config', ds / 'station.toml'], ds)
            p.verifier(http_ok(p.ports['api'], '/health'), 'la Station (mode pro, quatre récepteurs) démarre', p.station.texte()[-400:])
        tous(socle)

        # Rejeu des récepteurs et service de station virtuelle, à la même horloge dans les deux piles.
        depart = int(time.time()) + 6
        horloge = ['--decalage', str(depart - debut_unix), '--vitesse', str(VITESSE), '--depart-mur', str(depart)]

        def chaine(p):
            vrs = binaires[p.cote]['vrs']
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
            p.rover = p.programme('rover', [binaires[p.cote]['rover'], '--config', d / 'rover.toml'], d)
            p.verifier(http_ok(p.ports['rover_api'], '/api/v1/status'), 'le rover démarre', p.rover.texte()[-300:])
            p.proche = vhc.Rover(p.ports['caster'], 'NEAR', vhc.gga(PROCHE[0], PROCHE[1]))
        tous(clients)
        servis = attendre('rover servi par la station virtuelle, client servi par la base la plus proche',
                          lambda p: len(p.rover_rx.recu) > 2000 and len(p.proche.recu) > 2000, 60)
        time.sleep(MESURE_S)
        # États relevés sans leurs compteurs (octets, trames, positions envoyées) : le flux coule pendant
        # la lecture, et chaque rover s'est branché à sa seconde.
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

        recus = {}
        for p in piles:
            p.proche.fermer()
            virtuelle, autres_v = par_epoque(p.rover_rx.recu)
            proche, autres_p = par_epoque(p.proche.recu)
            recus[p.cote] = {'la station virtuelle reçue par le récepteur du rover': (virtuelle, autres_v),
                             'la base la plus proche reçue par le client NEAR': (proche, autres_p)}
            # (le flux coule encore : la dernière trame peut être en cours d'écriture)
            entieres, tout = b''.join(qcs.trames(bytes(p.rover_rx.recu))), bytes(p.rover_rx.recu)
            p.verifier(servis and len(virtuelle) >= MESURE_S and tout.startswith(entieres) and len(tout) - len(entieres) < 1500,
                       'le rover reçoit la station virtuelle et l\'écrit à son récepteur (trames RTCM entières)',
                       (len(virtuelle), len(p.rover_rx.recu), p.rover.texte()[-300:]))
            types_v = sorted({epoque_de(t)[0] for ts in virtuelle.values() for t in ts} | {epoque_de(t)[0] for t in autres_v})
            p.verifier({1005, 1006} & set(types_v) and any(1071 <= m <= 1127 for m in types_v),
                       'station virtuelle : position de référence et observations MSM', types_v)
            p.note('types de messages de la station virtuelle', types_v)
            p.verifier(len(proche) >= MESURE_S, 'le client NEAR reçoit la base la plus proche', (len(proche), p.proche.reponse[:80]))
            p.note('types de messages de la base la plus proche',
                   sorted({epoque_de(t)[0] for ts in proche.values() for t in ts} | {epoque_de(t)[0] for t in autres_p}))
            j = journal(p)
            p.verifier(sum(1 for l in j if l.get('sonde') == 'SERT') >= MESURE_S, 'le service sert sans interruption pendant la mesure',
                       j[-3:] if j else None)
            p.verifier(not any(m in p.station.texte() + p.rover.texte() + p.service.texte() + p.rejeu.texte()
                               for m in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:')),
                       'aucun rapport d\'assainisseur (Station, rover, service, rejeu)')
            for prog in (p.rejeu, p.service, p.station, p.rover, p.caster):
                p.verifier(prog.vivant(), f'{prog.nom} : toujours en marche à la fin de la mesure', prog.texte()[-300:])
        if len(piles) == 2:
            a, b = piles
            for quoi in recus[a.cote]:
                (ea, xa), (eb, xb) = recus[a.cote][quoi], recus[b.cote][quoi]
                communes = sorted(set(ea) & set(eb))[1:-1]     # sans la première ni la dernière (peut-être coupées)
                differentes = [e for e in communes if ea[e] != eb[e]]
                if len(communes) < MESURE_S // 2:
                    ecarts.append(f'{quoi} : {len(communes)} époques communes seulement ({len(ea)} côté Rust, {len(eb)} côté C)')
                if differentes:
                    ecarts.append(f'{quoi} : {len(differentes)} époque(s) sur {len(communes)} diffèrent entre Rust et C '
                                  f'(première : {differentes[0]} ms)')
                if xa != xb:
                    ecarts.append(f'{quoi} : messages hors observations différents ({len(xa - xb)} seulement côté Rust, '
                                  f'{len(xb - xa)} seulement côté C)')
                for p in piles:
                    p.note(f'{quoi} : époques comparées', len(communes) > 0)
                print(f'{quoi} : {len(communes)} époques communes comparées, {len(differentes)} différente(s)', flush=True)
            # Journal du service : pour les époques traitées des deux côtés une fois le réseau fixé.
            ja = {l['sod']: l for l in journal(a) if l.get('sonde') == 'SERT'}
            jb = {l['sod']: l for l in journal(b) if l.get('sonde') == 'SERT'}
            cles = ('bases', 'liaisons', 'sats_fermes', 'echecs', 'sonde', 'sonde_n_sat', 'sonde_fermes_min')
            sods = sorted(set(ja) & set(jb), key=float)
            diff = [s for s in sods if any(ja[s].get(k) != jb[s].get(k) for k in cles)]
            if diff:
                ecarts.append(f'journal du service : {len(diff)} époque(s) sur {len(sods)} diffèrent '
                              f'(première : {diff[0]} : {[(k, ja[diff[0]].get(k), jb[diff[0]].get(k)) for k in cles]})')
            print(f'journal du service : {len(sods)} époques communes comparées, {len(diff)} différente(s)', flush=True)
            for i, ((na, va), (nb, vb)) in enumerate(zip(a.releve, b.releve)):
                if na != nb or va != vb:
                    ecarts.append(f'relevé {i} « {na} » : Rust {json.dumps(va, ensure_ascii=False)[:500]} ≠ C {json.dumps(vb, ensure_ascii=False)[:500]}')
        fini = True
    except Exception:
        ecarts.append('pilote interrompu : ' + traceback.format_exc(limit=8))
    finally:
        for p in piles:
            for prog in reversed(p.progs):
                prog.arreter()
        sortie = ICI.parent / 'build' / 'verif-chaine-corrections'
        shutil.rmtree(sortie, ignore_errors=True)
        sortie.mkdir(parents=True, exist_ok=True)
        for p in piles:
            shutil.copytree(p.d, sortie / p.cote, ignore=shutil.ignore_patterns('*.obs', 'secrets'))
            (sortie / f'releve-{p.cote}.json').write_text(json.dumps(p.releve, ensure_ascii=False, indent=1, default=str))
        (sortie / 'ecarts.txt').write_text('\n'.join(ecarts) + '\n')
        shutil.rmtree(racine, ignore_errors=True)
    for p in piles:
        for x in p.defauts:
            print(f'DÉFAUT ({p.cote}) {x[:700]}')
    for x in ecarts[:40]:
        print(f'ÉCART {x[:1200]}')
    n_v = len(piles[0].verifs) if piles else 0
    print(f'TOTAL (chaîne des corrections{", Station C seule" if args.station_c_seule else ""}) : {n_v} contrôles par pile, {len(piles[0].releve) if piles else 0} relevés comparés, '
          f'{len(ecarts)} écart(s) Rust / C, {sum(len(p.defauts) for p in piles)} défaut(s)')
    return 1 if not fini or ecarts or any(p.defauts for p in piles) else 0


if __name__ == '__main__':
    sys.exit(main())
