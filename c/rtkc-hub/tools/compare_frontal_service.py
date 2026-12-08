#!/usr/bin/env python3
"""Surveillance du frontal public en service : le back-office Rust et mh-backoffice (C) côte à côte.

Chaque scénario lance les deux hubs en même temps (le hub C avec son mh-poller, comme en
production), chacun sur sa copie de la base du banc
(banc.py preparer, PostgreSQL local) et avec son propre faux frontal public sur 127.0.0.1, qui suit
le même scénario des deux côtés. Les hubs font leurs passages comme le Rust les fait : 5 minutes
après le démarrage, puis toutes les 15 minutes ; la première heure passée, le passage suivant
(65 minutes) tient le certificat autosigné pour « provisoire en retard », puis plus rien avant 6 h.
Le faux frontal change de comportement à mi-chemin entre deux passages (12 min 30 s, 27 min 30 s,
42 min 30 s, 57 min 30 s) : chaque passage voit un état connu. Tous les scénarios tournent en
parallèle : environ 67 minutes en tout.

Comportements d'un faux frontal pour un passage : TLS (certificat par nom demandé dans le SNI, un
certificat par défaut pour les autres noms ; versions bornées), port fermé (refus de connexion),
réponse HTTP (mauvais protocole), remise à zéro, silence (délai de lecture de 10 s). Le port
fermé l'est par shutdown puis close (aucune connexion acceptée par une écoute en cours de
fermeture, quelle que soit la charge).

Comparés, hub par hub (le port du faux frontal, propre à chaque côté, est remplacé par
« {frontal} ») :
  - toutes les écritures de la table alerts pour les clés « frontal:% » (déclencheur posé dans
    chaque base : création, relèvement de niveau, résolution ; clé, niveau, source, base, message,
    données), dans l'ordre ; les mises à jour de la seule tâche d'envoi des alertes (colonnes
    *_notified_at, instant indépendant des passages) n'y entrent pas : l'état des envois de
    chaque alerte est comparé à la fin ;
  - les rapports du journal en base (error_reports) de code « rtkc_hub::frontal » : origine,
    émetteur, niveau, code, message, nombre ;
  - les lignes du journal du programme qui parlent du frontal (niveau et message ; horodatage et
    couleurs du Rust retirés), dans l'ordre ;
  - le SNI reçu par le faux frontal à chaque passage ;
  - l'arrêt du hub C (code 0, aucun rapport ASan/UBSan).

    python3 -I tools/compare_frontal_service.py --rust …/backoffice --c build/mh-backoffice-san [scénarios…]
"""
import argparse
import datetime
import json
import re
import shutil
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

from cryptography import x509  # noqa: E402
from cryptography.hazmat.primitives import hashes, serialization  # noqa: E402
from cryptography.hazmat.primitives.asymmetric import ec  # noqa: E402
from cryptography.x509.oid import NameOID  # noqa: E402

PASSAGES = [300, 1200, 2100, 3000, 3900]
BASCULES = [750, 1650, 2550, 3450]
FIN = 3900 + 90

API, NTRIP = 'api.essai.test', 'ntrip.essai.test'
LE = x509.Name([x509.NameAttribute(NameOID.COUNTRY_NAME, 'US'),
                x509.NameAttribute(NameOID.ORGANIZATION_NAME, "Let's Encrypt"),
                x509.NameAttribute(NameOID.COMMON_NAME, 'R11')])


# ----------------------------------------------------------------------------- certificats

class Certs:
    """Certificats d'un passage de banc, créés une fois et servis aux deux hubs."""

    def __init__(self, d):
        self.d = d
        self.n = 0
        self.cle_ac = ec.generate_private_key(ec.SECP256R1())
        self.t0 = datetime.datetime.now(datetime.timezone.utc)

    def cert(self, cn, jours, autosigne=False):
        """Échéance à `jours` (+ 12 h) du DÉBUT du banc, loin des frontières de jour."""
        k = ec.generate_private_key(ec.SECP256R1())
        sujet = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])
        na = self.t0 + datetime.timedelta(days=jours, hours=12)
        nb = min(self.t0 - datetime.timedelta(days=1), na - datetime.timedelta(days=1))
        c = (x509.CertificateBuilder().subject_name(sujet).issuer_name(sujet if autosigne else LE)
             .public_key(k.public_key()).serial_number(x509.random_serial_number())
             .not_valid_before(nb).not_valid_after(na)
             .add_extension(x509.SubjectAlternativeName([x509.DNSName(cn)]), critical=False)
             .sign(k if autosigne else self.cle_ac, hashes.SHA256()))
        self.n += 1
        cf, kf = self.d / f'c{self.n}.pem', self.d / f'c{self.n}.key'
        cf.write_bytes(c.public_bytes(serialization.Encoding.PEM))
        kf.write_bytes(k.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                       serialization.NoEncryption()))
        return (str(cf), str(kf))


# ----------------------------------------------------------------------------- faux frontal

class FauxFrontal:
    """Un faux frontal public : `phases[i]` est le comportement pendant le passage i."""

    def __init__(self, phases, t0):
        self.phases, self.t0 = phases, t0
        self.sni = []  # (passage, nom demandé)
        self.lock = threading.Lock()
        self.s = None
        self.port = None
        self._ouvrir()
        self.arret = False
        threading.Thread(target=self._gerer, daemon=True).start()

    def phase(self):
        t = time.time() - self.t0
        return sum(1 for b in BASCULES if t >= b)

    def _ouvrir(self):
        s = socket.socket()
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.bind(('127.0.0.1', self.port or 0))
        s.listen(16)
        self.port = s.getsockname()[1]
        self.s = s
        threading.Thread(target=self._accepter, args=(s,), daemon=True).start()

    def _gerer(self):
        while not self.arret:
            p = self.phases[self.phase()]
            with self.lock:
                if p == 'ferme' and self.s:
                    self._fermer_ecoute()
                elif p != 'ferme' and not self.s:
                    self._ouvrir()
            time.sleep(0.5)

    def _accepter(self, s):
        while True:
            try:
                c, _ = s.accept()
            except OSError:
                return
            threading.Thread(target=self._un, args=(c,), daemon=True).start()

    def _un(self, c):
        i = self.phase()
        p = self.phases[i]
        try:
            c.settimeout(20)
            if isinstance(p, dict):
                ctxs = {}
                for k, (cf, kf) in p['certs'].items():
                    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                    if p.get('tls1'):
                        ctx.set_ciphers('DEFAULT:@SECLEVEL=0')
                        ctx.minimum_version = ctx.maximum_version = ssl.TLSVersion.TLSv1
                    ctx.load_cert_chain(cf, kf)
                    ctxs[k] = ctx
                base = ctxs[None]

                def choix(sock, name, _ctx):
                    with self.lock:
                        self.sni.append((i, name))
                    if name in ctxs:
                        sock.context = ctxs[name]
                base.sni_callback = choix
                try:
                    t = base.wrap_socket(c, server_side=True)
                    try:
                        t.recv(100)
                    except (OSError, ssl.SSLError):
                        pass
                    t.close()
                except (OSError, ssl.SSLError):
                    c.close()
                return
            try:
                c.recv(65536)
            except OSError:
                pass
            if p == 'http':
                c.sendall(b'HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')
            elif p == 'rst':
                c.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
            elif p == 'silence':
                time.sleep(15)
            c.close()
        except OSError:
            pass

    def _fermer_ecoute(self):
        # shutdown avant close : un close seul, pendant que le fil d'_accepter attend dans
        # accept(), laisse l'écoute vivante dans le noyau jusqu'au retour de cet accept (la
        # première connexion suivante est acceptée, et celles qui arrivent avant que le fil ne
        # reprenne la main sont remises à zéro) ; shutdown réveille accept et ferme l'écoute tout
        # de suite : toute connexion de la phase « ferme » est refusée.
        try:
            self.s.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.s.close()
        self.s = None

    def fermer(self):
        self.arret = True
        with self.lock:
            if self.s:
                self._fermer_ecoute()


# ----------------------------------------------------------------------------- scénarios

def scenarios(ce):
    def tls(api, ntrip=None, defaut=None, tls1=False):
        d = {'certs': {None: defaut or api, API: api}}
        if ntrip:
            d['certs'][NTRIP] = ntrip
        if tls1:
            d['tls1'] = True
        return d
    long_ = ce.cert(NTRIP, 3650)
    v90 = ce.cert(API, 90)
    return {
        'valide': {'phases': [tls(v90, long_)] * 5},
        'seuils': {'phases': [tls(ce.cert(API, 25), long_), tls(ce.cert(API, 20), long_), tls(ce.cert(API, 10), long_),
                              tls(ce.cert(API, 6), long_), tls(ce.cert(API, 25), long_)]},
        'critique_puis_avertissement': {'phases': [tls(ce.cert(API, 3), long_), tls(ce.cert(API, 15), long_),
                                                   tls(ce.cert(API, 0), long_), tls(ce.cert(API, 40), long_),
                                                   tls(ce.cert(API, 40), long_)]},
        'expire': {'phases': [tls(ce.cert(API, -3), ce.cert(NTRIP, -40)), tls(v90, long_), tls(ce.cert(API, -1), long_),
                              tls(ce.cert(API, -1), long_), tls(v90, long_)]},
        'provisoire': {'phases': [tls(ce.cert(API, 90, autosigne=True), ce.cert(NTRIP, 90, autosigne=True))] * 5},
        'provisoire_proche': {'phases': [tls(ce.cert(API, 5, autosigne=True), long_)] * 4 +
                                        [tls(ce.cert(API, 90, autosigne=True), long_)]},
        'injoignable_et_retour': {'phases': ['ferme', 'ferme', tls(v90, long_), 'http', tls(v90, long_)]},
        'mauvais_protocole': {'phases': ['http', 'rst', tls(v90, long_, tls1=True), 'silence', tls(v90, long_)]},
        'mauvais_nom': {'phases': [tls(ce.cert('autre.test', 90), None, ce.cert('autre.test', 90))] * 2 +
                                  [tls(ce.cert('autre.test', 4), None, ce.cert('autre.test', 4))] * 3},
        'nom_refuse': {'env': {'PUBLIC_API_NAME': 'api essai'},
                       'phases': [tls(v90, long_), 'ferme', tls(v90, ce.cert(NTRIP, 2)), tls(v90, long_), tls(v90, long_)]},
        'un_seul_nom': {'env': {'PUBLIC_NTRIP_NAME': None},
                        'phases': ['silence', 'rst', tls(ce.cert(API, 12), None), tls(ce.cert(API, -2), None), 'ferme']},
        'adresse_invalide': {'env': {'HUB_FRONTAL_CHECK': 'pas-une-adresse'}, 'phases': ['ferme'] * 5},
        'sans_frontal': {'env': {'HUB_FRONTAL_CHECK': None}, 'phases': [tls(v90, long_)] * 5},
        'noms_vides': {'env': {'PUBLIC_API_NAME': '  ', 'PUBLIC_NTRIP_NAME': ''}, 'phases': [tls(v90, long_)] * 5},
        'blancs_unicode': {'env': {'HUB_FRONTAL_CHECK': '　{addr} ', 'PUBLIC_API_NAME': ' ' + API + ' '},
                           'phases': [tls(ce.cert(API, 8), long_)] * 5},
    }


# ----------------------------------------------------------------------------- comparaison

# Écritures de la surveillance seulement : une mise à jour qui ne touche que les colonnes
# d'envoi (notified_at, owner_notified_at, resolve_notified_at) vient de la tâche d'envoi des
# alertes (alerts::dispatch toutes les 10 s, dans le back-office Rust ou dans mh-poller), dont
# l'instant ne dépend pas du passage : son rang parmi les écritures de la surveillance n'est pas
# déterminé (deux INSERT d'un passage, une UPDATE d'envoi entre les deux ou après). Elle n'est
# pas comptée dans la suite ordonnée ; l'état des envois est comparé à la fin (`envois`).
TRIGGER = [
    "CREATE TABLE banc_alertes (n bigserial PRIMARY KEY, op text, key text, level text, source text, mountpoint text,"
    " message text, data jsonb, resolu boolean)",
    "CREATE FUNCTION banc_alerte() RETURNS trigger LANGUAGE plpgsql SECURITY DEFINER AS $$ BEGIN "
    "IF NEW.key LIKE 'frontal:%' AND (TG_OP = 'INSERT' OR "
    "(OLD.key, OLD.level, OLD.source, OLD.mountpoint, OLD.message, OLD.data, OLD.opened_at, OLD.resolved_at) "
    "IS DISTINCT FROM (NEW.key, NEW.level, NEW.source, NEW.mountpoint, NEW.message, NEW.data, NEW.opened_at, NEW.resolved_at)) "
    "THEN INSERT INTO banc_alertes (op, key, level, source, mountpoint, message, data, resolu) "
    "VALUES (TG_OP, NEW.key, NEW.level, NEW.source, NEW.mountpoint, NEW.message, NEW.data, NEW.resolved_at IS NOT NULL); "
    "END IF; RETURN NEW; END $$",
    "CREATE TRIGGER banc_alerte AFTER INSERT OR UPDATE ON alerts FOR EACH ROW EXECUTE FUNCTION banc_alerte()",
]

ANSI = re.compile(r'\x1b\[[0-9;]*m')
HORO = re.compile(r'^\S+Z\s+')
CIBLE = re.compile(r'^(ERROR|WARN|INFO|DEBUG)\s+(rtkc_hub::[a-z_:]+|backoffice): ')


def lignes_frontal(texte):
    out = []
    for l in texte.splitlines():
        if 'frontal' not in l:
            continue
        l = HORO.sub('', ANSI.sub('', l).strip())
        l = re.sub(r'^(ERROR|WARN|INFO|DEBUG)\s+', r'\1 ', l)
        l = CIBLE.sub(r'\1 ', l)
        out.append(l)
    return out


def preparer_pg(st):
    n = int(banc.psql(st, 'postgres', 'SHOW max_connections').strip())
    if n >= 400:
        return
    banc.psql(st, 'postgres', 'ALTER SYSTEM SET max_connections = 400')
    subprocess.run(banc.pg_cmd([str(banc.PG_BIN / 'pg_ctl'), '-D', str(banc.BANC_DIR / 'pg'), '-w', '-m', 'fast',
                                'restart']), check=True, stdout=subprocess.DEVNULL, timeout=120)


def lancer(st, args, n, nom, sc, t0, racine):
    cotes = []
    for cote, binaire in (('rust', args.rust), ('c', args.c)):
        db = f'fr_{cote}_{n}'
        banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
        banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
        for q in TRIGGER:
            banc.psql(st, db, q)
        ff = FauxFrontal(sc['phases'], t0)
        rc = racine / f'{nom}-{cote}'
        rc.mkdir(parents=True)
        port = banc.port_libre()
        env = banc.env_hub(st, db, port, rc)
        env.update({'HUB_FRONTAL_CHECK': f'127.0.0.1:{ff.port}', 'PUBLIC_API_NAME': API, 'PUBLIC_NTRIP_NAME': NTRIP})
        for k, v in sc.get('env', {}).items():
            if v is None:
                env.pop(k, None)
            else:
                env[k] = v.replace('{addr}', f'127.0.0.1:{ff.port}')
        if cote == 'c':
            # Tâches de fond du hub C (mh-poller, lancé par mh-backoffice comme spawn_all) : comme
            # en production ; le Rust les fait tourner dans le back-office (dont l'envoi des alertes,
            # qui écrit dans alerts).
            env['MH_POLLER'] = str(Path(args.poller or Path(args.c).resolve().parent / 'mh-poller-san').resolve())
        h = banc.Hub(cote, Path(binaire).resolve(), env, port, rc)
        cotes.append({'nom': cote, 'db': db, 'ff': ff, 'hub': h})
    return cotes


def resultat(st, c):
    al = banc.psql(st, c['db'], "SELECT op, key, level, source, coalesce(mountpoint, ''), message, coalesce(data::text, ''),"
                                " resolu FROM banc_alertes ORDER BY n")
    # état des envois à la fin (la tâche d'envoi tourne toutes les 10 s ; le dernier passage est à
    # 65 min, la fin à 66 min 30 s) : chaque alerte notifiée, et notifiée de sa résolution
    en = banc.psql(st, c['db'], "SELECT key, resolved_at IS NOT NULL, notified_at IS NOT NULL, "
                                "resolve_notified_at IS NOT NULL FROM alerts WHERE key LIKE 'frontal:%' "
                                "ORDER BY key, opened_at")
    er = banc.psql(st, c['db'], "SELECT origin, reporter, level, code, message, count FROM error_reports "
                                "WHERE code = 'rtkc_hub::frontal' ORDER BY message, hour")
    journal = Path(c['hub'].journal.name).read_text(errors='replace')
    # le port du faux frontal diffère d'un côté à l'autre : remplacé par « {frontal} » partout
    adr = f'127.0.0.1:{c["ff"].port}'
    fx = lambda l: l.replace(adr, '{frontal}')
    return {'alertes': [fx(l) for l in al.splitlines()], 'envois': en.splitlines(), 'rapports': [fx(l) for l in er.splitlines()],
            'journal': [fx(l) for l in lignes_frontal(journal)], 'sni': sorted(c['ff'].sni)}, journal


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rust', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('--poller', help='mh-poller du hub C (défaut : build/mh-poller-san à côté de --c)')
    ap.add_argument('-v', '--verbeux', action='store_true')
    ap.add_argument('scenarios', nargs='*')
    a = ap.parse_args()
    st = banc.etat()
    preparer_pg(st)
    with tempfile.TemporaryDirectory(prefix='hubc-frontal-certs-') as dc:
        ce = Certs(Path(dc))
        tous = scenarios(ce)
        noms = a.scenarios or list(tous)
        racine = banc.BANC_DIR / 'essais-frontal'
        if racine.exists():
            shutil.rmtree(racine)
        racine.mkdir(parents=True)
        t0 = time.time()
        lances = {}
        for n, nom in enumerate(noms):
            lances[nom] = lancer(st, a, n, nom, tous[nom], t0, racine)
        # La fin se compte depuis le dernier hub lancé (ses passages partent de son démarrage) : sous
        # une forte charge, le lancement des 30 hubs peut durer, et le dernier passage (65 min)
        # puis la tâche d'envoi qui le suit (10 s) doivent avoir eu lieu chez tous.
        t_lances = time.time()
        print(f'{len(noms)} scénarios lancés ({2 * len(noms)} hubs, en {int(t_lances - t0)} s) ; fin dans {FIN} s',
              flush=True)
        while time.time() - t_lances < FIN:
            time.sleep(10)
            if a.verbeux and int(time.time() - t0) % 600 < 10:
                print(f'  {int(time.time() - t0)} s', flush=True)
        total = 0
        for nom in noms:
            cotes = lances[nom]
            codes = [c['hub'].arreter() for c in cotes]
            for c in cotes:
                c['ff'].fermer()
            (rr, _), (rc, jc) = resultat(st, cotes[0]), resultat(st, cotes[1])
            ecarts = [f'{k} : Rust {json.dumps(rr[k], ensure_ascii=False)[:2500]}\n      C    {json.dumps(rc[k], ensure_ascii=False)[:2500]}'
                      for k in rr if rr[k] != rc[k]]
            if codes[1] != 0:
                ecarts.append(f'mh-backoffice : arrêt avec le code {codes[1]}')
            for motif in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
                if motif in jc:
                    ecarts.append(f'mh-backoffice : rapport « {motif} »')
            print(f'== {nom} : {len(rr["alertes"])} écritures d\'alertes, {len(rr["rapports"])} rapports, '
                  f'{len(rr["journal"])} lignes du journal, {len(rr["sni"])} connexions TLS : '
                  f'{"identiques" if not ecarts else str(len(ecarts)) + " ÉCART(S)"}')
            if a.verbeux:
                for k in ('alertes', 'rapports', 'journal'):
                    for l in rr[k]:
                        print(f'     {k} : {l[:300]}')
            for e in ecarts:
                print('  ÉCART ' + e)
            total += len(ecarts)
            for c in cotes:
                banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {c["db"]} WITH (FORCE)')
        print(f'TOTAL : {len(noms)} scénarios, {total} écart(s)')
        return 1 if total else 0


if __name__ == '__main__':
    sys.exit(main())
