#!/usr/bin/env python3
"""Relais transformateur en service : gnss-transform (Rust) et mh-transform (C) comparés.

Chaque programme tourne sur sa copie de la base du banc (banc.py preparer, PostgreSQL local) et
parle à son propre faux caster NTRIP (ci-dessous, 127.0.0.1 seulement) : même scénario des deux
côtés, lancés au même instant. Le faux caster sert le point de montage source (morceaux d'un
script, rejoués à chaque connexion à des instants donnés depuis l'ouverture, puis fin ou
silence), refuse ce qu'on lui dit de refuser (sourcetable, 401, 409), et reçoit la source
publiée sous le point de montage cible (corps « chunked » relu).

Comparés : requêtes reçues par le faux caster (méthode, chemin, en-têtes, identifiants), octets
publiés par connexion de la source cible (à l'octet près), suite de TOUTES les écritures du
statut de transform_rules (déclencheur posé dans chaque base de l'essai, table banc_statuts ;
répétitions consécutives fusionnées, horodatage hors comparaison), alertes (clé, niveau, source,
base, message, close ou non).

L'état initial (statut NULL) n'est pas une écriture : il n'est pas compté. Avant le 28/11, les
statuts étaient relevés toutes les 0,2 s, et l'état initial n'était vu que si le premier relevé
précédait la première écriture du relais : écart intermittent du scénario « rechargement »
(« 1| » d'un côté seulement), dû au banc et non aux programmes.

Scénarios : relais nominal (filtrage, décimation, réécriture des 1005/1006, SSR et types
propriétaires laissés passer, trames coupées et CRC faux), messages de transformation avec et
sans grille de géoïde, attente de la position de référence, règles invalides, fin du flux et
reprise, source muette, rechargement des règles, refus du caster (mot de passe, point de montage
inconnu, déjà alimenté), base distante (remote_host).

    python3 -I tools/compare_transform_service.py --rust …/gnss-transform --c build/mh-transform-san [scénarios…]
"""
import argparse
import base64
import json
import os
import random
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402  (PostgreSQL du banc : etat, psql, url_base)

sys.path.insert(0, str(ICI))
from compare_transform import frame, payload_of, SSR  # noqa: E402


# ----------------------------------------------------------------------------- faux caster

class FauxCaster:
    """Faux caster NTRIP d'un côté. `script` : {point de montage: [connexion, …]} où une connexion
    est {"morceaux": [[délai_s, hex], …], "fin": "fermer"|"silence", "reponse": "icy"|"http"|
    "chunked"|"sourcetable"|"404"} ; la dernière connexion d'une liste sert aux suivantes.
    `cibles` : {point de montage: {"mot_de_passe": …, "refus": None|"401"|"409"}}."""

    def __init__(self, script, cibles):
        self.script, self.cibles = script, cibles
        self.requetes = []      # (méthode, chemin, en-têtes normalisés)
        self.publications = []  # [cible, bytearray] par connexion de source
        self.connexions = {}
        self.lock = threading.Lock()
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(16)
        self.port = self.s.getsockname()[1]
        self.ouvertes = []
        self.arret = False
        threading.Thread(target=self._accepter, daemon=True).start()

    def _accepter(self):
        while not self.arret:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            self.ouvertes.append(c)
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    def couper(self):
        """Ferme toutes les connexions ouvertes (caster redémarré)."""
        for c in list(self.ouvertes):
            try:
                c.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass

    def _tete(self, c):
        d = b''
        while b'\r\n\r\n' not in d and len(d) < 16384:
            x = c.recv(1)
            if not x:
                return None, b''
            d += x
        return d.decode('latin-1'), b''

    def _servir(self, c):
        try:
            c.settimeout(120)
            tete, _ = self._tete(c)
            if tete is None:
                return
            lignes = tete.split('\r\n')
            meth, chemin = lignes[0].split(' ')[0], lignes[0].split(' ')[1]
            ent = []
            for l in lignes[1:]:
                if ':' in l:
                    k, v = l.split(':', 1)
                    ent.append((k.strip().lower(), v.strip()))
            with self.lock:
                self.requetes.append((meth, chemin, sorted(ent)))
            mp = chemin.lstrip('/')
            if meth == 'GET':
                self._source(c, mp)
            elif meth == 'POST':
                self._cible(c, mp, dict(ent))
        except OSError:
            pass
        finally:
            try:
                c.close()
            except OSError:
                pass

    def _source(self, c, mp):
        conns = self.script.get(mp)
        if not conns:
            c.sendall(b'SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\nENDSOURCETABLE\r\n')
            return
        with self.lock:
            k = self.connexions.get(mp, 0)
            self.connexions[mp] = k + 1
        cn = conns[min(k, len(conns) - 1)]
        rep = cn.get('reponse', 'icy')
        if rep == 'sourcetable':
            c.sendall(b'SOURCETABLE 200 OK\r\n\r\nENDSOURCETABLE\r\n')
            return
        if rep == '404':
            c.sendall(b'HTTP/1.1 404 Not Found\r\n\r\n')
            return
        chunked = rep == 'chunked'
        if rep == 'icy':
            c.sendall(b'ICY 200 OK\r\n\r\n')
        else:
            c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nContent-Type: gnss/data\r\n' +
                      (b'Transfer-Encoding: chunked\r\n' if chunked else b'') + b'\r\n')
        t0 = time.time()
        for delai, h in cn.get('morceaux', []):
            time.sleep(max(0.0, t0 + delai - time.time()))
            b = bytes.fromhex(h)
            if chunked:
                c.sendall(f'{len(b):x}\r\n'.encode() + b + b'\r\n' if b else b'')
            else:
                c.sendall(b)
        if cn.get('fin', 'fermer') == 'silence':
            time.sleep(cn.get('silence_s', 30))

    def _cible(self, c, mp, ent):
        cib = self.cibles.get(mp)
        attendu = 'Basic ' + base64.b64encode(f'hub:{cib["mot_de_passe"]}'.encode()).decode() if cib else None
        if not cib or ent.get('authorization') != attendu or cib.get('refus') == '401':
            c.sendall(b'HTTP/1.1 401 Unauthorized\r\n\r\n')
            return
        if cib.get('refus') == '409':
            c.sendall(b'HTTP/1.1 409 Conflict\r\n\r\n')
            return
        c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n')
        pub = [mp, bytearray()]
        with self.lock:
            self.publications.append(pub)
        f = c.makefile('rb')
        while True:
            l = f.readline()
            if not l:
                return
            n = int(l.strip().split(b';')[0] or b'0', 16)
            if n == 0:
                return
            d = f.read(n)
            f.read(2)
            with self.lock:
                pub[1] += d

    def fermer(self):
        self.arret = True
        self.s.close()
        self.couper()


# ----------------------------------------------------------------------------- scénarios

def morceau(*types, coupe=False, crc_faux=False):
    b = b''
    for t in types:
        n = 19 if t == 1005 else 21 if t == 1006 else random.randrange(8, 120)
        b += frame(payload_of(t, n), corrupt=crc_faux and t == types[-1])
    return b


def flux_nominal(n, pas=1.3):
    """n morceaux à `pas` s d'intervalle : 1005, 1033, 1230, MSM, SSR, 4076, propriétaires ;
    trames coupées entre deux morceaux, un CRC faux, des octets parasites."""
    random.seed(n)
    out = b''.join(morceau(1005, 1033, 1230, 1077, random.choice(SSR), 4076, random.randrange(4001, 4096),
                           crc_faux=(k == 3)) + (b'\x00\xd3\x01' if k == 5 else b'') for k in range(n))
    tranches = []
    i = 0
    taille = max(1, len(out) // n)
    for k in range(n):
        j = len(out) if k == n - 1 else i + taille + random.randrange(-7, 8)
        tranches.append([0.5 + k * pas, out[i:j].hex()])
        i = j
    return tranches


REF = (4627851.0, 119640.0, 4372993.0)

SCENARIOS = {
    'nominal': {
        'duree': 20,
        'regles': [{'id': 1, 'source': 'SRC', 'cible': 'SRC_C',
                    'regles': {'rewrite_position': [4627851.1, 119640.2, 4372993.3], 'drop_types': [1230],
                               'min_interval_s': {'1033': 3}}}],
        'script': {'SRC': [{'morceaux': flux_nominal(12), 'fin': 'silence', 'reponse': 'chunked'}]},
    },
    'transformation': {
        'duree': 24,
        'base_ref': True,
        'geoide': True,
        'regles': [{'id': 1, 'source': 'SRC', 'cible': 'SRC_C',
                    'regles': {'position_from_reference': True, 'keep_types': [1005, 1006, 1021, 1023, 1026, 1077, 1033],
                               'coordinate_transformation': {'interval_s': 5, 'projection': 'CC46',
                                                             'ngf_heights': True}}},
                   {'id': 2, 'source': 'SRC', 'cible': 'SRC_L93',
                    'regles': {'coordinate_transformation': {'interval_s': 7}}}],
        'script': {'SRC': [{'morceaux': flux_nominal(14), 'fin': 'silence', 'reponse': 'icy'}]},
    },
    'transformation_sans_grille': {
        'duree': 12,
        'base_ref': True,
        'regles': [{'id': 1, 'source': 'SRC', 'cible': 'SRC_C',
                    'regles': {'coordinate_transformation': {'ngf_heights': True}}}],
        'script': {'SRC': [{'morceaux': flux_nominal(4), 'fin': 'silence'}]},
    },
    'attente_reference': {
        'duree': 34,
        'regles': [{'id': 1, 'source': 'SRC', 'cible': 'SRC_C', 'regles': {'position_from_reference': True}}],
        'sql_a': [[4, "UPDATE bases SET ref_x = 4627851.0, ref_y = 119640.0, ref_z = 4372993.0 WHERE mountpoint = 'SRC'"]],
        'script': {'SRC': [{'morceaux': flux_nominal(10), 'fin': 'silence'}]},
    },
    'regles_invalides': {
        'duree': 20,
        'regles': [{'id': 1, 'source': 'SRC', 'cible': 'SRC_C', 'regles': {'min_interval_s': {'01': 3}}},
                   {'id': 2, 'source': 'SRC', 'cible': 'SRC_D', 'regles': {'inconnu': True}},
                   {'id': 3, 'source': 'SRC', 'cible': 'SRC_E', 'regles': {'drop_types': [1230]}, 'enabled': False}],
        'script': {'SRC': [{'morceaux': flux_nominal(3), 'fin': 'silence'}]},
    },
    'fin_et_reprise': {
        'duree': 22,
        'regles': [{'id': 1, 'source': 'SRC', 'cible': 'SRC_C', 'regles': {'drop_types': [1230]}}],
        'script': {'SRC': [{'morceaux': flux_nominal(3), 'fin': 'fermer'},
                           {'reponse': 'sourcetable'},
                           {'morceaux': flux_nominal(5), 'fin': 'silence', 'reponse': 'http'}]},
    },
    'source_muette': {
        'duree': 20,
        'env': {'ALERT_SILENT_AFTER_S': '3'},
        'regles': [{'id': 1, 'source': 'SRC', 'cible': 'SRC_C', 'regles': {}}],
        'script': {'SRC': [{'morceaux': flux_nominal(2), 'fin': 'silence', 'silence_s': 60}]},
    },
    'rechargement': {
        'duree': 36,
        'regles': [{'id': 1, 'source': 'SRC', 'cible': 'SRC_C', 'regles': {'drop_types': [1230]}}],
        'sql_a': [[8, "UPDATE transform_rules SET rules = '{\"drop_types\": [1033, 1077]}' WHERE id = 1"],
                  [24, "UPDATE transform_rules SET enabled = false WHERE id = 1"]],
        'script': {'SRC': [{'morceaux': flux_nominal(20), 'fin': 'silence'}]},
    },
    'refus_caster': {
        'duree': 12,
        'regles': [{'id': 1, 'source': 'SRC', 'cible': 'SRC_C', 'regles': {}, 'mot_de_passe_faux': True},
                   {'id': 2, 'source': 'INCONNU', 'cible': 'INC_C', 'regles': {}},
                   {'id': 3, 'source': 'SRC', 'cible': 'PRIS_C', 'regles': {}, 'refus': '409'},
                   {'id': 4, 'source': 'B404', 'cible': 'B404_C', 'regles': {}}],
        'script': {'SRC': [{'morceaux': flux_nominal(2), 'fin': 'silence'}], 'B404': [{'reponse': '404'}]},
    },
    'base_distante': {
        'duree': 12,
        'distante': True,
        'regles': [{'id': 1, 'source': 'DIST', 'cible': 'DIST_C', 'regles': {'drop_types': [1230]}}],
        'script': {'DIST': [{'morceaux': flux_nominal(5), 'fin': 'silence', 'reponse': 'chunked'}]},
    },
}


# ----------------------------------------------------------------------------- un scénario

def grille_texte(d):
    lignes = [f'{52.0 - 0.2 * i:.1f} {-6.0 + 0.2 * j:.1f} {45 + 0.3 * (52.0 - 0.2 * i - 46):.4f}'
              for i in range(61) for j in range(81)]
    f = d / 'geoide.txt'
    f.write_text('\n'.join(lignes) + '\n')
    return f


def un_scenario(st, args, n, nom, sc):
    random.seed(1000 + n)
    with tempfile.TemporaryDirectory(prefix='hubc-relais-') as td:
        td = Path(td)
        cotes = []
        for cote, binaire in (('rust', args.rust), ('c', args.c)):
            db = f'tr_{cote}_{n}'
            banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {db} WITH (FORCE)')
            banc.psql(st, 'postgres', f'CREATE DATABASE {db} TEMPLATE modele OWNER hub')
            cibles = {}
            for r in sc['regles']:
                cibles[r['cible']] = {'mot_de_passe': f'mdp-{r["id"]}', 'refus': r.get('refus')}
            fc = FauxCaster(json.loads(json.dumps(sc['script'])), cibles)
            distant = FauxCaster(json.loads(json.dumps(sc['script'])), {}) if sc.get('distante') else None
            sql = ["INSERT INTO bases (mountpoint, origin, state) VALUES ('SRC', 'local', 'active') ON CONFLICT DO NOTHING"]
            if sc.get('base_ref'):
                sql.append(f"UPDATE bases SET ref_x = {REF[0]}, ref_y = {REF[1]}, ref_z = {REF[2]}, ref_frame = 'ITRF2020' WHERE mountpoint = 'SRC'")
            if distant:
                sql.append(f"INSERT INTO bases (mountpoint, origin, state, remote_host, remote_port, remote_user, remote_password) VALUES ('DIST', 'remote', 'active', '127.0.0.1', {distant.port}, 'lecteur', 'mdp-amont')")
            for r in sc['regles']:
                pw = 'faux' if r.get('mot_de_passe_faux') else f'mdp-{r["id"]}'
                sql.append(
                    "INSERT INTO transform_rules (id, name, source_mount, target_mount, rules, enabled, target_password) "
                    f"VALUES ({r['id']}, 'r{r['id']}', '{r['source']}', '{r['cible']}', "
                    f"'{json.dumps(r['regles'])}', {str(r.get('enabled', True)).lower()}, '{pw}')")
            # Historique de chaque écriture du statut (déclencheur) : la comparaison porte sur
            # toutes les écritures, pas sur des relevés périodiques (qui manquaient l'état
            # initial, statut NULL, quand un côté écrivait « actif » avant le premier relevé).
            sql.append("CREATE TABLE banc_statuts (n bigserial PRIMARY KEY, id bigint, status text, at timestamptz DEFAULT clock_timestamp())")
            # SECURITY DEFINER : la table appartient au super-utilisateur du banc, les programmes
            # écrivent en « hub » ; sans cela l'insertion refusée ferait échouer leur UPDATE.
            sql.append("CREATE FUNCTION banc_statut() RETURNS trigger LANGUAGE plpgsql SECURITY DEFINER AS $$ BEGIN "
                       "IF NEW.status IS DISTINCT FROM OLD.status OR NEW.status_at IS DISTINCT FROM OLD.status_at THEN "
                       "INSERT INTO banc_statuts (id, status) VALUES (NEW.id, NEW.status); END IF; RETURN NEW; END $$")
            sql.append("CREATE TRIGGER banc_statut AFTER UPDATE ON transform_rules FOR EACH ROW EXECUTE FUNCTION banc_statut()")
            for q in sql:
                banc.psql(st, db, q)
            env = {
                'PATH': '/usr/bin:/bin', 'LANG': 'C.UTF-8', 'HOME': str(td),
                'DATABASE_URL': banc.url_base(st, db), 'JWT_SECRET': st['jwt_secret'],
                'MAPI_PASSWORD': st['mapi_password'], 'CASTER_HOST': '127.0.0.1',
                'CASTER_PORT': str(fc.port), 'CASTER_ADM_PORT': str(st['port_ferme']),
                'RUST_LOG': 'info', 'MH_LOG': 'info',
                'ASAN_OPTIONS': 'detect_leaks=1:abort_on_error=1', 'UBSAN_OPTIONS': 'print_stacktrace=1:halt_on_error=1',
            }
            if sc.get('geoide'):
                env['RTCM_TRANSFO_GEOIDE'] = str(grille_texte(td))
            env.update(sc.get('env', {}))
            cotes.append({'nom': cote, 'db': db, 'fc': fc, 'distant': distant, 'env': env, 'binaire': binaire,
                          'journal': (td / f'{cote}.log').open('wb'), 'statuts': [], 'proc': None})
        for c in cotes:
            c['debut'] = banc.psql(st, c['db'], "SELECT extract(epoch FROM clock_timestamp())").strip()
            c['proc'] = subprocess.Popen([str(Path(c['binaire']).resolve())], env=c['env'], stdout=c['journal'],
                                         stderr=subprocess.STDOUT)
        t0 = time.time()
        sql_a = list(sc.get('sql_a', []))
        while time.time() - t0 < sc['duree']:
            while sql_a and time.time() - t0 >= sql_a[0][0]:
                q = sql_a.pop(0)[1]
                for c in cotes:
                    banc.psql(st, c['db'], q)
            time.sleep(0.2)
        codes = []
        for c in cotes:
            c['proc'].terminate()
            try:
                c['proc'].wait(timeout=10)
            except subprocess.TimeoutExpired:
                c['proc'].kill()
                c['proc'].wait()
            codes.append(c['proc'].returncode)
            c['journal'].close()
            c['fc'].fermer()
            if c['distant']:
                c['distant'].fermer()
        res = []
        for c in cotes:
            # Suite des statuts écrits, par relais (répétitions consécutives fusionnées : un même
            # statut récrit à chaque tour n'est compté qu'une fois).
            h = banc.psql(st, c['db'], "SELECT id, status, extract(epoch FROM at) FROM banc_statuts ORDER BY n")
            par = {}
            premier = None
            for l in h.splitlines():
                i, stt, at = l.split('|', 2)
                premier = premier if premier is not None else float(at) - float(c['debut'])
                suite = par.setdefault(i, [])
                if not suite or suite[-1] != stt:
                    suite.append(stt)
            c['statuts'] = [f'{i}|{x}' for i in sorted(par, key=int) for x in par[i]]
            c['premier_statut_s'] = premier
            if args.verbeux:
                print(f'  {c["nom"]} : première écriture du statut {premier if premier is None else round(premier, 3)} s après le lancement')
            al = banc.psql(st, c['db'], "SELECT key, level, source, coalesce(mountpoint, ''), message, resolved_at IS NOT NULL FROM alerts WHERE key LIKE 'transform:%' ORDER BY key")
            req = sorted(set((m, p, json.dumps(e)) for m, p, e in
                             c['fc'].requetes + (c['distant'].requetes if c['distant'] else [])))
            # Relais indépendants lancés ensemble (ordre d'un HashMap dans le Rust) : publications
            # regroupées par point de montage cible, l'ordre de chacune gardé.
            pubs = sorted(((m, bytes(b).hex()) for m, b in c['fc'].publications), key=lambda x: x[0])
            res.append({'statuts': c['statuts'], 'alertes': al, 'requetes': req, 'publications': pubs})
            journal = Path(c['journal'].name).read_text(errors='replace')
            c['texte_journal'] = journal
        ecarts = []
        for k in ('requetes', 'publications', 'statuts', 'alertes'):
            if res[0][k] != res[1][k]:
                ecarts.append(f'{k} : Rust {json.dumps(res[0][k], ensure_ascii=False)[:1500]}\n      C    {json.dumps(res[1][k], ensure_ascii=False)[:1500]}')
        # mh-transform s'arrête proprement sur SIGTERM (code 0) ; le Rust n'a pas de gestionnaire et
        # meurt du signal : contrôle sauté quand le banc compare le Rust à lui-même.
        if codes[1] != 0 and Path(args.c).resolve() != Path(args.rust).resolve():
            ecarts.append(f'mh-transform : arrêt avec le code {codes[1]}')
        for motif in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
            if motif in cotes[1]['texte_journal']:
                ecarts.append(f'mh-transform : rapport « {motif} »')
        if ecarts and args.verbeux:
            print(cotes[1]['texte_journal'][-3000:])
        for c in cotes:
            banc.psql(st, 'postgres', f'DROP DATABASE IF EXISTS {c["db"]} WITH (FORCE)')
        octets = sum(len(h) // 2 for _, h in res[0]['publications'])
        return ecarts, {'publications': len(res[0]['publications']), 'octets': octets,
                        'statuts': len(res[0]['statuts']), 'requetes': len(res[0]['requetes']),
                        'alertes': res[0]['alertes'].count('\n') + (1 if res[0]['alertes'] else 0)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rust', required=True)
    ap.add_argument('--c', required=True)
    ap.add_argument('-v', '--verbeux', action='store_true')
    ap.add_argument('scenarios', nargs='*')
    a = ap.parse_args()
    st = banc.etat()
    total = 0
    for n, nom in enumerate(a.scenarios or SCENARIOS):
        e, s = un_scenario(st, a, n, nom, SCENARIOS[nom])
        print(f'== {nom} : {s["requetes"]} requêtes au caster, {s["publications"]} connexions de la cible '
              f'({s["octets"]} octets publiés), {s["statuts"]} statuts successifs, {s["alertes"]} alerte(s) : '
              f'{"identiques" if not e else str(len(e)) + " ÉCART(S)"}')
        for x in e:
            print('  ÉCART ' + x)
        total += len(e)
    print(f'TOTAL : {len(a.scenarios or SCENARIOS)} scénarios, {total} écart(s)')
    return 1 if total else 0


if __name__ == '__main__':
    sys.exit(main())
