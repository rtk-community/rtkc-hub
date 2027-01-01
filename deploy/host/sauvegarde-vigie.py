#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Adaptateur de déploiement de rtkc-hub-host.sh. Le descripteur 9 tient .maj.verrou.
Les deux lecteurs C fonctionnent sans réseau, sans montage et sans accès à Docker.
Seule une copie privée, jamais le dépôt du navigateur, peut servir à la restauration."""
from contextlib import contextmanager
import datetime
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess as sp
import sys
import tarfile
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
sys.dont_write_bytecode = True
import reserve_disque  # noqa: E402

HUB = Path.cwd()
HOST = HUB / 'data/host'
PRIVE = HUB / 'data/backup/.vigie'
TRAVAIL = PRIVE / 'travail'
DEPOT = HUB / 'data/updates/.sauvegarde'
WG = Path('/etc/wireguard')
CLE = 'etc/wireguard/hub-server.key'
MAX = 9 << 30
MIO = 1 << 20
VERSION = (HUB / 'c/rtkc-hub/VERSION').read_text().strip()
IMAGE = ['docker', 'run', '--rm', '-i', '--network=none', '--read-only', '--cap-drop=ALL',
         '--security-opt=no-new-privileges', '--memory=256m', 'rtkc-hub/hub:local']
DB = ['docker', 'compose', 'exec', '-T', 'db']
DUMP = DB + ['pg_dump', '-U', 'hub', '-d', 'hub', '--no-owner']
SQL = DB + ['psql', '-XAtq', '-v', 'ON_ERROR_STOP=1', '-U', 'hub', '-d', 'hub', '-c']
CATALOGUE = """
SELECT 'COPY public.' || quote_ident(c.relname) || ' (' ||
       string_agg(quote_ident(a.attname), ', ' ORDER BY a.attnum) || ') FROM stdin;'
FROM pg_catalog.pg_class c JOIN pg_catalog.pg_attribute a ON c.oid = a.attrelid
WHERE c.relnamespace = 'public'::regnamespace AND c.relkind = 'r'
AND a.attnum > 0 AND NOT a.attisdropped AND a.attgenerated = '' GROUP BY c.oid
UNION ALL SELECT 'SEQUENCE public.' || quote_ident(relname)
FROM pg_catalog.pg_class WHERE relnamespace = 'public'::regnamespace AND relkind = 'S';
"""
etat = {}
uid = 10001 if os.getuid() == 0 else os.getuid()


class Refus(Exception):
    pass


def exiger(ok, raison='invalid'):
    if not ok:
        raise Refus(raison)


def utc(t):
    return datetime.datetime.fromtimestamp(t, datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')


@contextmanager
def dossier(p, creation=None):
    """Descendre depuis la racine locale, sans jamais rouvrir le chemin obtenu."""
    flags = os.O_DIRECTORY | os.O_NOFOLLOW | os.O_RDONLY
    if p == DEPOT and p.parent == Path('/proc/self/fd'):
        fd, elements = os.dup(int(p.name)), ()
    else:
        racine = WG if p.is_relative_to(WG) else HUB
        elements = p.relative_to(racine).parts
        exiger(not set(elements).intersection(('.', '..', 'caster', 'firmware')))
        fd = os.open(racine, flags)
    try:
        for part in elements:
            try:
                suivant = os.open(part, flags, dir_fd=fd)
            except FileNotFoundError:
                if creation is None:
                    raise
                os.mkdir(part, mode=0o700, dir_fd=fd)
                suivant = os.open(part, flags, dir_fd=fd)
                os.fchown(suivant, creation, -1)
                os.fsync(fd)
            os.close(fd)
            fd = suivant
        yield fd
    finally:
        os.close(fd)


def regulier(p, plafond=MAX):
    with dossier(p.parent) as parent:
        fd = os.open(p.name, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW, dir_fd=parent)
    f = os.fdopen(fd, 'rb')
    st = os.fstat(fd)
    if not stat.S_ISREG(st.st_mode) or st.st_nlink != 1 or st.st_size > plafond:
        f.close()
        raise Refus('large' if st.st_size > plafond else 'invalid')
    return f


def present(p):
    try:
        with dossier(p.parent) as parent:
            os.stat(p.name, dir_fd=parent, follow_symlinks=False)
        return True
    except FileNotFoundError:
        return False



def repertoire(p):
    p.mkdir(mode=0o700, exist_ok=True)
    exiger(stat.S_ISDIR(p.lstat().st_mode))


def synchroniser(d):
    fd = os.open(d, os.O_DIRECTORY | os.O_RDONLY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def ecrire(p, contenu, proprietaire=None, mode=0o600, groupe=-1):
    """Publication atomique, sans suivre un lien de destination."""
    fd, tmp = tempfile.mkstemp(dir=p.parent, prefix='.sauvegarde-tmp-')
    try:
        with os.fdopen(fd, 'wb') as f:
            if isinstance(contenu, bytes):
                f.write(contenu)
            else:
                shutil.copyfileobj(contenu, f, MIO)
            f.flush()
            if proprietaire is not None:
                os.fchown(fd, proprietaire, groupe)
            os.fchmod(fd, mode)
            os.fsync(fd)
        os.replace(tmp, p)
        synchroniser(p.parent)
    finally:
        Path(tmp).unlink(missing_ok=True)


def noter(**champs):
    etat['at'] = int(time.time())
    if champs:
        etat['task'].update(champs)
    b = json.dumps(etat, separators=(',', ':')).encode()
    ecrire(PRIVE / 'etat.json', b)
    ecrire(HOST / 'sauvegarde.json', b, uid)


def commande(args, **kw):
    r = sp.run(args, stderr=sp.DEVNULL, stdout=sp.PIPE, check=True, **kw)
    return r.stdout


def tuyau(args, sortie=None):
    """Uniquement des arguments fixes. Contrôler chaque maillon, y compris gzip."""
    processus = []
    try:
        precedent = None
        for i, a in enumerate(args):
            dernier = i == len(args) - 1
            p = sp.Popen(a, stdin=precedent or sp.DEVNULL, stderr=sp.DEVNULL,
                         stdout=sortie if dernier and sortie else sp.PIPE)
            processus.append(p)
            if precedent:
                precedent.close()
            precedent = p.stdout
        resultat = processus[-1].communicate()[0]
        codes = [p.wait() for p in processus]
        if codes[-1] and '/usr/local/bin/mh-sauvegarde' in args[-1]:
            raise Refus({2: 'invalid', 3: 'incomplete', 4: 'newer', 5: 'large'}.get(codes[-1], 'failed'))
        for outils, code in zip(args, codes):
            if code and '/usr/local/bin/mh-sauvegarde-sql' in outils:
                raise Refus('large' if code == 5 else 'incomplete')
        exiger(not any(codes), 'invalid')
        return resultat
    finally:
        for p in processus:
            if p.poll() is None:
                p.kill()
                p.wait()


def fichiers():
    """Même périmètre que la copie age. Les enregistrements et les firmwares restent sur place."""
    for nom in ['.env', '.env.ssr', 'docker-compose.override.yml', 'data/backup/backup.conf',
                'data/backup/recipients.txt', CLE]:
        p = emplacement(nom)
        if present(p):
            yield nom, p

    def parcourir(d, sous):
        with dossier(d) as fd:
            for nom in sorted(os.listdir(fd)):
                if nom in ('firmware', 'caster') or nom.startswith('.sauvegarde-tmp-'):
                    continue
                if sous == 'antex' and (not nom.endswith('.atx') or nom == 'igs20.atx'):
                    continue
                if sous == 'updates' and not nom.startswith('signing.key'):
                    continue
                p = d / nom
                if stat.S_ISDIR(os.stat(nom, dir_fd=fd, follow_symlinks=False).st_mode):
                    if sous not in ('antex', 'updates'):
                        yield from parcourir(p, sous)
                else:
                    yield str(p.relative_to(HUB)), p

    for sous in ['tls', 'wireguard', 'caster-conf', 'decipede', 'antex', 'updates']:
        d = HUB / 'data' / sous
        if present(d):
            with dossier(d.parent) as fd:
                st = os.stat(d.name, dir_fd=fd, follow_symlinks=False)
            if stat.S_ISDIR(st.st_mode):
                yield from parcourir(d, sous)
            else:
                yield str(d.relative_to(HUB)), d



def libre():
    return min(shutil.disk_usage(p).free for p in (PRIVE, HOST, DEPOT, HUB / 'backups'))


def plafond(nom):
    if nom == 'base.sql.gz':
        return MAX
    return (128 if nom.startswith('data/antex/') else 4) * MIO


def admissible(nom):
    if nom.startswith('data/') and nom.count('/') < 2:
        return False
    if not re.fullmatch(r'[A-Za-z0-9 ._+@/-]+', nom) or nom == 'data/antex/.atx':
        return False
    if any(x.strip() != x or x in ('', '.', '..', 'caster', 'firmware') for x in nom.split('/')):
        return False
    try:
        tarfile.TarInfo(nom).tobuf(format=tarfile.USTAR_FORMAT)
        return True
    except ValueError:
        return False


def reserve():
    """Ce que le hub garde libre (deploy/reserve_disque.py) : le plus exigeant des disques de libre()."""
    return max(reserve_disque.reserve(shutil.disk_usage(p).total) for p in (PRIVE, HOST, DEPOT, HUB / 'backups'))


def place_restauration(octets, meta):
    # La nouvelle base et les index sont créés sur le volume de PostgreSQL.
    ligne = commande(DB + ['sh', '-c', 'df -Pk "$PGDATA"']).splitlines()[-1]
    libre_pg = int(ligne.split()[3]) * 1024
    besoin_pg = 2 * meta['sql_bytes'] + 128 * MIO + reserve_disque.reserve(int(ligne.split()[1]) * 1024)
    if libre_pg < besoin_pg:
        return libre_pg, besoin_pg
    # Archive déjà reçue. Extraction, données filtrées et copie de retour sur le hub.
    return libre(), 2 * octets + etat['needed']


COPIE = re.compile(r'(?:[0-9]{8}-[0-9]{4}|avant-(?:maj|restauration)-[0-9]{8}-[0-9]{6})')


# Le cache de surveillance conserve les latences individuelles utilisées
# pour les médianes. Après une reprise sans mesures, il doit lui aussi repartir vide.
DETAIL = ('stream_qc', 'stream_sky')


def profil(p):
    fichier = p.with_name('.profil-' + p.name)
    if not present(fichier):
        return None, None
    with regulier(fichier, 80) as f:
        marque = re.fullmatch(rb'([01]) ([a-f0-9]{64})\n', f.read())
    exiger(marque, 'incomplete')
    return marque[1] == b'1', marque[2].decode('ascii')


def inventaire(avec_mesures=False):
    nuits = []
    for p in (HUB / 'backups').glob('hub-*.sql.gz'):
        nom = p.name[4:-7]
        st = p.lstat()
        if COPIE.fullmatch(nom) and stat.S_ISREG(st.st_mode) and st.st_nlink == 1:
            genre = ('before_update' if nom.startswith('avant-maj-') else
                     'before_restore' if nom.startswith('avant-restauration-') else 'nightly')
            try:
                detail, _ = profil(p)
            except (OSError, Refus):
                detail = None
            nuits.append(dict(id=nom, size=st.st_size, date=utc(st.st_mtime), kind=genre, measurements=detail,
                              settings=genre == 'before_restore' and (PRIVE / nom / 'liste.json').is_file()))
    etat['nightly'] = sorted(nuits, key=lambda x: x['date'], reverse=True)
    db, migration = commande(SQL + ["SELECT pg_database_size('hub'), max(version) FROM _sqlx_migrations WHERE success"]).split(b'|')
    config = 0
    for nom, p in fichiers():
        with dossier(p.parent) as fd:
            st = os.stat(p.name, dir_fd=fd, follow_symlinks=False)
        if stat.S_ISREG(st.st_mode) and st.st_size <= plafond(nom) and admissible(nom):
            config += st.st_size
    taille = next((x['size'] for x in etat['nightly'] if x['kind'] == 'nightly'), int(db) // 3)
    # Une petite copie de nuit ne permet pas de prévoir le volume avec
    # les mesures. Au minimum, reprendre l'estimation de première copie,
    # dans la limite de la taille que le format permet effectivement.
    if avec_mesures:
        taille = max(taille, min(int(db) // 3, 8192 * MIO))
    etat.update(free=libre(), needed=3 * taille + 2 * config + 128 * MIO + reserve())
    t = etat.get('task')
    if t and t['state'] == 'done' and t['action'] == 'preview':
        t['free'], t['needed'] = place_restauration(t['size'], t['metadata'])
    return int(migration)



def place(supplement=0):
    etat['needed'] += supplement
    if etat['free'] < etat['needed']:
        noter(free=etat['free'], needed=etat['needed'])
        raise Refus('space')


def reglages(source):
    if source.startswith('avant-restauration-') and (PRIVE / source / 'liste.json').is_file():
        avant = PRIVE / source
        for nom in json.loads((avant / 'liste.json').read_text())['copies']:
            yield nom, avant / nom
    else:
        yield from fichiers()


def fabriquer(archive, source, detail=False):
    noter(step='database', percent=10)
    base = TRAVAIL / 'base.sql.gz'
    date = utc(time.time())
    if source:
        nuit = next((x for x in etat['nightly'] if x['id'] == source), None)
        exiger(nuit and COPIE.fullmatch(source), 'expired')
        date = nuit['date']
        chemin = HUB / 'backups' / ('hub-' + source + '.sql.gz')
        detail, empreinte = profil(chemin)
        with regulier(chemin) as f:
            exiger(os.fstat(f.fileno()).st_size < 8192 * MIO, 'large')
            ecrire(base, f)
        if empreinte:
            with base.open('rb') as f:
                h = hashlib.sha256()
                for bloc in iter(lambda: f.read(MIO), b''):
                    h.update(bloc)
            exiger(h.hexdigest() == empreinte, 'incomplete')
    else:
        with base.open('xb') as f:
            options = []
            if not detail:
                options = ['--exclude-table-data=public.' + nom + suffixe
                           for suffixe in ('', '_part_*') for nom in DETAIL]
                options.append('--exclude-table-data=public.watch_hour')
            tuyau([DUMP + options + ['-Z', '6']], f)
    exiger(base.stat().st_size < 8192 * MIO, 'large')
    chiffres = tuyau([['gzip', '-dc', base], IMAGE + ['/usr/local/bin/mh-sauvegarde-sql', '--inventaire']])
    bases, comptes, migration = map(int, chiffres.split())
    noter(step='files', percent=50)
    sommes = {}
    with tarfile.open(archive, 'x:gz', format=tarfile.USTAR_FORMAT, compresslevel=1) as tar:
        ignores = []
        total = 0
        for nom, p in [('base.sql.gz', base), *reglages(source)]:
            try:
                exiger(admissible(nom))
                ouvert = regulier(p, plafond(nom))
            except (Refus, OSError):
                if nom in ('base.sql.gz', '.env', CLE, 'data/tls/ca.pem', 'data/tls/ca-bundle.json',
                           'data/updates/signing.key'):
                    raise
                ignores.append(nom)
                continue
            with ouvert as f:
                if nom != 'base.sql.gz':
                    total += os.fstat(f.fileno()).st_size
                    exiger(total <= 512 * MIO, 'large')
                # Empreintes du contenu effectivement copié. Aucun uid, nom de machine ou chemin local.
                info = tarfile.TarInfo(nom)
                info.mode = 0o600
                info.size = os.fstat(f.fileno()).st_size
                h = hashlib.sha256()
                class Lecture:
                    def read(self, n):
                        bloc = f.read(n)
                        h.update(bloc)
                        return bloc
                tar.addfile(info, Lecture())
                sommes[nom] = h.hexdigest()
        etat['task']['skipped'] = ignores
        doc = dict(format=1, version=VERSION, migration=migration, date=date, bases=bases,
                   comptes=comptes, sha256=sommes)
        if detail is not None:
            doc['measurements'] = detail
        manifeste = TRAVAIL / 'manifeste.json'
        manifeste.write_text(json.dumps(doc))
        tar.add(manifeste, 'manifeste.json', recursive=False)
    base.unlink()
    manifeste.unlink()


def verifier(archive, migration):
    exiger(archive.stat().st_size <= MAX, 'large')
    return json.loads(tuyau([['gzip', '-dc', archive],
                             IMAGE + ['/usr/local/bin/mh-sauvegarde', VERSION, str(migration)]]))


def reconstruire(version, migration, detail=None):
    # Pour une copie ancienne, retrouver le catalogue de sa version à partir des seuls
    # fichiers SQL locaux. Cette base vide ne sert qu'à produire le schéma.
    ancienne = version < migration
    if ancienne:
        admin = DB + ['psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-U', 'hub', '-d', 'postgres', '-c']
        commande(admin + ['DROP DATABASE IF EXISTS hub_restauration WITH (FORCE)', '-c',
                          'CREATE DATABASE hub_restauration OWNER hub'])
    try:
        if ancienne:
            commande(['docker', 'compose', 'exec', '-T', 'backoffice', '/usr/local/bin/hubctl',
                      'migrate-restore', 'prepare', str(version)])
        return assembler('hub_restauration' if ancienne else 'hub', version, detail)
    finally:
        if ancienne:
            commande(admin + ['DROP DATABASE hub_restauration WITH (FORCE)'])


def assembler(base, version, detail=None):
    # Jamais de psql alimenté par l'archive. Les deux parties du schéma et le catalogue
    # viennent de la même base locale. Le filtre ne rend que les COPY et les compteurs.
    sql = DB + ['psql', '-XAtq', '-v', 'ON_ERROR_STOP=1', '-U', 'hub', '-d', base, '-c']
    dump = DB + ['pg_dump', '-U', 'hub', '-d', base, '--no-owner']
    source = TRAVAIL / 'contenu/base.sql.gz'
    catalogue = TRAVAIL / 'catalogue'
    modele = commande(sql + [CATALOGUE])
    vide = b''
    if detail is False:
        # Un COPY vide par table physique, déduit exclusivement du schéma local.
        # Le filtre exige toujours chaque table exactement une fois. Une table
        # de mesures inattendue dans le fichier ferait donc refuser le doublon.
        noms = DETAIL + ('watch_hour',) if version >= 203 else DETAIL
        for nom in noms:
            prefixe = b'COPY public.' + nom.encode()
            entetes = {l.split(b' (', 1)[0]: l for l in modele.splitlines()
                       if re.match(prefixe + rb'(?:_part_(?:avant|reste|[0-9]{8}))? \(', l)}
            exiger(set(entetes) == {prefixe} or
                   (prefixe not in entetes and prefixe + b'_part_avant' in entetes
                    and prefixe + b'_part_reste' in entetes), 'incomplete')
            for entete in entetes.values():
                vide += entete + b'\n\\.\n'
    catalogue.write_bytes(modele + b'\n' + vide)
    donnees = TRAVAIL / 'donnees.gz'
    with donnees.open('xb') as f:
        tuyau([['bash', '-eo', 'pipefail', '-c', 'cat "$1"; gzip -dc "$2"', 'copie', catalogue, source],
               IMAGE + ['/usr/local/bin/mh-sauvegarde-sql', '--donnees'], ['gzip', '-1']], f)
    cible = TRAVAIL / 'pret.sql.gz'
    with cible.open('xb') as f:
        tuyau([dump + ['--section=pre-data'], ['gzip', '-1']], f)
        with donnees.open('rb') as d:
            shutil.copyfileobj(d, f, MIO)
        tuyau([dump + ['--section=post-data'], ['gzip', '-1']], f)
    donnees.unlink()
    (TRAVAIL / 'migration').write_text(str(version) + '\n')
    return cible

# L'installation cible garde ses accès à PostgreSQL et ses choix d'exécution.
LOCAUX = {'HUB_BACKUP_DETAIL', 'DB_PASSWORD', 'DOCKER_GID', 'COMPOSE_PROFILES', 'ADMIN_PASSWORD', 'HUB_AUTH', 'HUB_MFA',
          'HUB_ALLOWED_HOSTS', 'HUB_ALLOWED_ORIGINS', 'HUB_TRUSTED_PROXIES', 'HUB_TLS_ADMIN',
          'HUB_ADMIN_NETWORKS', 'HUB_HTTP_BIND', 'HUB_LAN_ADDR', 'HUB_TLS_PUBLISH_LAN',
          'HUB_TLS_PUBLISH_TUNNEL', 'HUB_HTTP_PORT', 'HUB_TLS_PORT', 'CASTER_BIND', 'VBS_EXTRA_ARGS',
          # Réseau du frontal : ces adresses vont avec HUB_TRUSTED_PROXIES.
          'FRONTAL_SUBNET_PREFIX', 'HUB_FRONTAL_CHECK',
          # Serveur météo inclus : refusé ou forcé selon cette machine.
          'HUB_METEO', 'HUB_VBS', 'HUB_VBS_MEMORY'}
# Images et fichiers installés ici, processeurs et mémoire donnés aux services de cette machine.
PROPRES = ('_IMAGE', '_FILE', '_CPUS', '_MEMORY', '_THREADS')
# Adresses données aux bases, aux rovers et dans les courriels.
PUBLIQUES = ('WG_ENDPOINT', 'HUB_PUBLIC_URL', 'HUB_PUBLIC_CASTER_HOST')
# Mêmes plages que deploy/adresse-stations.py.
RESEAUX_LOCAUX = tuple(map(ipaddress.ip_network, (
    '10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16', '127.0.0.0/8',
    '169.254.0.0/16', '100.64.0.0/10', '::1/128', 'fc00::/7', 'fe80::/10')))


def environnement(entree, local):
    valeurs = {}
    for ligne in entree.decode().split('\n'):
        ligne = ligne.strip(' \t\r')
        if not ligne or ligne.startswith('#'):
            continue
        cle, sep, valeur = ligne.partition('=')
        cle = cle.strip()

        def invalide():
            # Ne jamais reprendre le texte de la ligne dans un message.
            if re.fullmatch('[A-Z][A-Z_0-9]{0,100}', cle):
                etat['task']['setting'] = cle
            raise Refus('setting')

        if not sep or not re.fullmatch('[A-Z][A-Z_0-9]{0,100}', cle):
            invalide()
        valeur = valeur.strip()
        if re.search(r'[\x00-\x1f\x7f]', valeur):
            invalide()
        if valeur.startswith(("'", '"')):
            quote = valeur[0]
            m = re.fullmatch(r"""(['"])((?:\\.|(?!\1)[^\\])*)\1\s*(?:#.*)?""", valeur)
            if not m:
                invalide()
            if quote == '"':
                v = re.sub(r'\\(["\\$])|\$\$', lambda x: x[1] or '$', m[2])
            else:
                v = m[2].replace("\\'", "'")
        else:
            # Hors apostrophes, Compose lit « $$ » comme un seul « $ ».
            v = re.split(r'\s+#', valeur, maxsplit=1)[0].rstrip().replace('$$', '$')
        # Les valeurs importées sont littérales. Ne pas développer les variables
        # Compose et conserver telles quelles les expressions propres à la cible.
        if local:
            valeurs[cle] = valeur
        elif re.fullmatch('[a-zA-Z0-9:/@+=.,_-]*', v):
            valeurs[cle] = v
        elif v.endswith('\\') or "'" in v:
            valeurs[cle] = '"' + v.replace('\\', '\\\\').replace('"', '\\"').replace('$', '$$') + '"'
        else:
            valeurs[cle] = "'" + v + "'"
    return valeurs


def lire(valeurs, cle):
    """Valeur sans guillemets ni commentaire, vide si elle manque."""
    return environnement(f'{cle}={valeurs.get(cle, "")}'.encode(), False)[cle].strip('"\'')


def adresses(liste):
    return [s.strip() for s in liste.split(',') if s.strip()]


def ip(texte):
    """Adresse IP, avec ou sans crochets. None pour un nom."""
    try:
        return ipaddress.ip_address(texte.strip('[]'))
    except ValueError:
        return None


def hote(valeurs, cle):
    """Hôte d'une adresse publique, tel qu'il est écrit. Une IPv6 seule peut être sans crochets."""
    return re.match(r'(?i:https?://)?(\[[^]]*\]|[^:/]*:[^:/]*:[^/]*|[^:/]*)', lire(valeurs, cle))[1]


def adresse_machine(valeurs):
    """Adresse publiée par la machine, comme deploy/adresse-stations.py."""
    publiees = (lire(valeurs, k).strip('[]') for k in ('HUB_TLS_PUBLISH_LAN', 'HUB_LAN_ADDR'))
    return next((s for s in publiees if s and not s.startswith('127.') and s not in ('0.0.0.0', '::')), '')


def adresses_propres(copie):
    """Adresses IP de l'ancienne machine : celle qu'elle publiait, et celles du réseau local dans son
    certificat. Une autre adresse du certificat est celle d'une box. Sans adresse publiée connue, toutes
    celles du certificat sont les siennes."""
    publiee = ip(adresse_machine(copie))
    certificat = {ip(s) for s in adresses(lire(copie, 'HUB_TLS_SANS'))} - {None}
    if publiee:
        certificat = {a for a in certificat if any(a in r for r in RESEAUX_LOCAUX)} | {publiee}
    return certificat


def adresses_stations(ici, copie):
    """Adresses du certificat. La première est annoncée aux Stations : celles de cette machine d'abord,
    puis les noms DNS de la copie et l'adresse de sa box, que des Stations déjà reliées emploient."""
    locales = adresses(lire(ici, 'HUB_TLS_SANS')) or [adresse_machine(ici), '127.0.0.1', '10.88.0.1']
    box = {ip(hote(copie, k)) for k in PUBLIQUES} - adresses_propres(copie)
    suivent = [s for s in adresses(lire(copie, 'HUB_TLS_SANS'))
               if ip(s) in box or not re.fullmatch(r'[0-9.]+|.*:.*', s)]
    return ','.join(dict.fromkeys(s for s in locales + suivent if s))


def adresse_publique(cle, ici, copie):
    """Une adresse IP de l'ancienne machine devient celle de cette machine. Un nom DNS, ou l'adresse
    publique d'une box, suit la copie."""
    ancien = hote(copie, cle)
    # Les adresses communes (boucle locale, tunnel) restent.
    communes = {ip(s) for s in adresses(adresses_stations(ici, copie))}
    if ip(ancien) not in adresses_propres(copie) - communes:
        return copie[cle]
    # Déjà réglée ici : garder aussi le port et « https ». Le port du tunnel vient de la copie.
    if lire(ici, cle) and cle != 'WG_ENDPOINT':
        return ici[cle]
    neuf = hote(ici, cle).strip('[]') or adresse_machine(ici)
    if not neuf:
        return copie[cle]
    if ':' in neuf and lire(copie, cle) != ancien:
        neuf = f'[{neuf}]'
    return copie[cle].replace(ancien, neuf, 1)


def parametres(contenu):
    with regulier(HUB / '.env', 4 * MIO) as f:
        ici = environnement(f.read(), True)
    source = environnement((contenu / '.env').read_bytes(), False)
    exiger(all(source.get(k) for k in ('JWT_SECRET', 'MAPI_PASSWORD', 'DB_PASSWORD')), 'incomplete')
    for nom in ('data/tls/ca.pem', 'data/tls/ca-bundle.json', 'data/updates/signing.key'):
        if present(HUB / nom):
            exiger((contenu / nom).is_file() and (contenu / nom).stat().st_size, 'incomplete')
    if source.get('WG_ENABLE') == '1':
        exiger((contenu / CLE).is_file() and (contenu / 'data/wireguard/peers.conf').is_file(), 'incomplete')
        # La liaison d'écoute est publiée par Docker sur l'interface créée à l'installation.
        reseau = source.get('WG_SUBNET') or '10.88.0'
        exiger(ici.get('WG_ENABLE') == '1' and (ici.get('WG_SUBNET') or '10.88.0') == reseau, 'tunnel')
    autorises = set(re.findall(r'\$\{([A-Z][A-Z_0-9]+)', (HUB / 'docker-compose.yml').read_text()))
    autorises.update(re.findall(r'^([A-Z][A-Z_0-9]+)=', (HUB / '.env.example').read_text(), re.M))
    repris = {k: v for k, v in source.items() if k in autorises and k not in LOCAUX and not k.endswith(PROPRES)}
    for k in repris:
        if k == 'HUB_TLS_SANS':
            repris[k] = adresses_stations(ici, source)
        elif k in PUBLIQUES:
            repris[k] = adresse_publique(k, ici, source)
    caster = repris.get('HUB_PUBLIC_CASTER_HOST')
    if caster != source.get('HUB_PUBLIC_CASTER_HOST') and caster == ici.get('HUB_PUBLIC_CASTER_HOST'):
        repris.pop('HUB_PUBLIC_CASTER_PORT', None)  # l'adresse gardée d'ici garde aussi son port
    ici.update(repris)
    exiger(ici.get('DB_PASSWORD'), 'incomplete')
    resultat = {'.env': ''.join(f'{k}={v}\n' for k, v in ici.items()).encode()}
    if (contenu / '.env.ssr').exists():
        ssr = environnement((contenu / '.env.ssr').read_bytes(), False)
        for k in ssr:
            if not k.startswith('SSR_'):
                etat['task']['setting'] = k
                raise Refus('setting')
        resultat['.env.ssr'] = ''.join(f'{k}={v}\n' for k, v in ssr.items()).encode()
    # Tunnel éteint dans la copie et jamais installé ici : rien à préparer pour sa clé.
    if (contenu / CLE).exists() and (source.get('WG_ENABLE') == '1' or present(WG / 'wghub.base')):
        cle = (contenu / CLE).read_bytes().strip()
        exiger(re.fullmatch(rb'[A-Za-z0-9+/]{43}=', cle))
        exiger(present(WG / 'wghub.base'), 'tunnel')
        with regulier(WG / 'wghub.base', 4 * MIO) as f:
            configuration, n = re.subn(rb'(?m)^PrivateKey[ \t]*=[^\n]*', b'PrivateKey = ' + cle, f.read())
            exiger(n == 1)
            if source.get('WG_ENABLE') == '1':
                port = source.get('WG_PORT') or '51820'
                exiger(re.fullmatch('[0-9]{1,5}', port) and 1 <= int(port) <= 65535)
                configuration, n = re.subn(rb'(?m)^ListenPort[ \t]*=[^\n]*', b'ListenPort = ' + port.encode(),
                                           configuration)
                exiger(n == 1, 'tunnel')
            resultat['etc/wireguard/wghub.base'] = configuration
    return resultat


def emplacement(nom):
    if nom in (CLE, 'etc/wireguard/wghub.base'):
        return WG / Path(nom).name
    return HUB / nom


def poser_fichier(p, contenu, proprietaire, mode, groupe):
    with dossier(p.parent, creation=proprietaire) as fd:
        cible = Path('/proc/self/fd') / str(fd) / p.name
        if contenu is None:
            cible.unlink(missing_ok=True)
            os.fsync(fd)
        else:
            ecrire(cible, contenu, proprietaire, mode, groupe)


JOURNAL = PRIVE / 'reprise.json'
COMPOSE = ['docker', 'compose']
ADMIN = DB + ['psql', '-XAtq', '-v', 'ON_ERROR_STOP=1', '-U', 'hub', '-d', 'postgres', '-c']
CRITIQUES = ['backoffice', 'caster']
ANNEXES = ['qc', 'transform', 'ppp', 'ssr', 'vbsd', 'host', 'ginan']


def etape(j, phase):
    j['phase'] = phase
    ecrire(JOURNAL, json.dumps(j).encode())


def commencer():
    copie = HUB / sys.argv[2]
    avant = copie.name[4:-7]
    exiger(COPIE.fullmatch(avant) and avant.startswith('avant-restauration-'))
    services = sys.argv[3:]
    exiger(set(CRITIQUES) <= set(services) <= set(CRITIQUES + ANNEXES))
    # Les OID ne changent pas lors du renommage, même si la confirmation de
    # COMMIT est perdue. Seul PostgreSQL décide quel état est en service.
    ids = commande(ADMIN + ["SELECT oid FROM pg_database WHERE datname IN "
                           "('hub','hub_restauration') ORDER BY datname"]).split()
    exiger(len(ids) == 2)
    with regulier(copie) as f:
        os.fsync(f.fileno())
    synchroniser(copie.parent)
    etape(dict(avant=avant, services=services, ancien=int(ids[0]), nouveau=int(ids[1])), 'arret')


def annuler(avant):
    for nom, *droits in reversed(json.loads((avant / 'liste.json').read_text())['pose']):
        copie = avant / nom
        poser_fichier(emplacement(nom), copie.read_bytes() if copie.exists() else None, *droits)


def mode_initial(nom):
    if (nom.startswith(('data/antex/', 'data/decipede/', 'data/caster-conf/')) or
            nom.startswith('data/tls/') and (nom.endswith(('.crt', '.cer', '.pub')) or
            Path(nom).name in ('ca.pem', 'cert.pem', 'chain.pem', 'fullchain.pem', 'server.pem'))):
        return 0o644
    return 0o600


def poser():
    j = json.loads(JOURNAL.read_text())
    contenu = TRAVAIL / 'contenu'
    objets = parametres(contenu)
    retour = PRIVE / j['avant']
    retour.mkdir(mode=0o700)
    noms = set(json.loads((contenu / 'manifeste.json').read_text())['sha256']) - {'base.sql.gz'}
    reserves = {'docker-compose.override.yml', 'data/backup/backup.conf', 'data/backup/recipients.txt'}
    if 'etc/wireguard/wghub.base' not in objets:
        reserves.add(CLE)
    for nom in noms & reserves:
        dest = retour / 'import' / nom
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(contenu / nom, dest)
    actifs = (noms - reserves) | objets.keys()
    anciens = dict(fichiers())
    retirer = {x for x in anciens if x.startswith(('data/tls/', 'data/updates/signing.key'))} - actifs
    ordre = sorted(actifs | retirer, key=lambda x: (x.endswith('peers.conf'), x))
    liste, copies = [], []
    # Conserver aussi les réglages non remplacés pour la copie avant restauration.
    for nom in ordre + sorted(anciens.keys() - set(ordre)):
        p = emplacement(nom)
        if present(p):
            try:
                exiger(admissible(nom))
                with regulier(p, plafond(nom)) as f:
                    st = os.fstat(f.fileno())
                    dest = retour / nom
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    ecrire(dest, f)
                droits = [st.st_uid, st.st_mode & 0o777, st.st_gid]
                if nom in anciens:
                    copies.append(nom)
            except (OSError, Refus):
                if nom in actifs:
                    raise
                if nom in retirer:
                    retirer.remove(nom)
                continue
        else:
            droits = [uid if nom.startswith('data/') else os.getuid(), mode_initial(nom), -1]
        if nom in actifs or nom in retirer:
            liste.append([nom, *droits])
    for racine, _, _ in os.walk(retour, topdown=False):
        synchroniser(racine)
    ecrire(retour / 'liste.json', json.dumps(dict(pose=liste, copies=copies)).encode())
    # La liste complète est durable avant le tout premier remplacement.
    etape(j, 'pose')
    for nom, *droits in liste:
        valeur = objets.get(nom)
        if valeur is None and nom not in retirer:
            valeur = (contenu / nom).read_bytes()
        poser_fichier(emplacement(nom), valeur, *droits)
    etape(j, 'echange')


OBSERVATION = 10


def relancer(services):
    # Le moteur du VBS a son propre profil, hors de COMPOSE_PROFILES.
    profil = ['--profile', 'vbs-moteur'] if 'vbsd' in services else []
    commande(COMPOSE + profil + ['up', '-d', '--no-deps', '--wait', '--wait-timeout', '180', *services])
    if 'caster' in services:
        # Sans contrôle de santé, Docker le dit prêt dès son lancement, même s'il s'arrête aussitôt.
        lecture = ['docker', 'inspect', '-f', '{{.State.Status}} {{.RestartCount}} {{.State.StartedAt}}',
                   *commande(COMPOSE + ['ps', '-aq', 'caster']).decode().split()]
        avant = commande(lecture)
        time.sleep(OBSERVATION)
        if not avant.startswith(b'running ') or commande(lecture) != avant:
            raise sp.CalledProcessError(1, 'caster')


def terminer():
    """Reprise idempotente, y compris si le retour arrière est lui-même interrompu."""
    j = json.loads(JOURNAL.read_text())
    # La nouvelle configuration peut justement être la cause du refus de
    # démarrer. Les commandes de secours utilisent les paramètres précédents.
    secours = COMPOSE if j['phase'] == 'arret' else COMPOSE + ['--env-file', PRIVE / j['avant'] / '.env']
    admin = secours + ADMIN[len(COMPOSE):]
    oid = int(commande(admin + ["SELECT oid FROM pg_database WHERE datname='hub'"]))
    exiger(oid in (j['ancien'], j['nouveau']))
    nouveau = oid == j['nouveau']
    deja_valide = j['phase'] == 'valide'
    if nouveau and j['phase'] not in ('retour', 'valide'):
        etape(j, 'relance')
        noter(step='restart', percent=94)
        try:
            relancer(CRITIQUES)
            commande(DB + ['pg_isready', '-U', 'hub', '-d', 'hub'])
        except sp.CalledProcessError:
            etape(j, 'retour')
        else:
            etape(j, 'valide')
    if nouveau and j['phase'] == 'retour':
        commande(secours + ['stop', *CRITIQUES])
        commande(admin + ["SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE "
                          "datname IN ('hub','hub_remplacee') AND pid <> pg_backend_pid()",
                          '-c', 'BEGIN; ALTER DATABASE hub RENAME TO hub_restauration; '
                          'ALTER DATABASE hub_remplacee RENAME TO hub; COMMIT;'])
        nouveau = False
    if not nouveau:
        if j['phase'] != 'arret':
            annuler(PRIVE / j['avant'])
    # Ici, un service critique en panne n'empêche plus la reprise de finir.
    a_relancer = deja_valide or not nouveau
    if a_relancer:
        try:
            relancer(CRITIQUES)
            a_relancer = False
        except sp.CalledProcessError:
            pass  # Chacun est repris seul ci-dessous. Le service en cause est signalé, les autres repartent.
    commande(ADMIN + ['DROP DATABASE IF EXISTS ' + ('hub_remplacee' if nouveau else 'hub_restauration') +
                      ' WITH (FORCE)'])
    avertissements = []
    for service in j['services']:
        if service in CRITIQUES and not a_relancer:
            continue
        try:
            relancer([service])
        except sp.CalledProcessError:
            avertissements.append(service)
    if nouveau:
        noter(state='done', step='ready', percent=100, services=avertissements)
    else:
        noter(state='failed', error='rolled_back', services=avertissements)
    JOURNAL.unlink()
    synchroniser(PRIVE)
    nettoyer()


def purger_reglages(d, profond):
    try:
        with dossier(d) as fd:
            for nom in os.listdir(fd):
                if stat.S_ISDIR(os.stat(nom, dir_fd=fd, follow_symlinks=False).st_mode):
                    if profond and nom not in ('caster', 'firmware'):
                        purger_reglages(d / nom, True)
                elif nom.startswith('.sauvegarde-tmp-'):
                    os.unlink(nom, dir_fd=fd)
    except OSError:
        pass  # Dossier absent, remplacé par un lien ou modifié pendant la lecture. Repris au passage suivant.


def purger():
    # Sous le même verrou que la publication et seulement après une reprise.
    for dossier_tmp in (PRIVE, HOST, DEPOT, HUB):
        for p in dossier_tmp.glob('.sauvegarde-tmp-*'):
            p.unlink(missing_ok=True)
    # Une coupure pendant la pose laisse aussi des clés en clair à côté des réglages.
    for sous in ('tls', 'wireguard', 'caster-conf', 'decipede', 'antex', 'updates'):
        purger_reglages(HUB / 'data' / sous, sous not in ('antex', 'updates'))
    purger_reglages(WG, False)
    avant = [p for p in PRIVE.glob('avant-*') if p.is_dir() and not p.is_symlink() and
             (COPIE.fullmatch(p.name) or re.fullmatch('avant-[a-f0-9]{32}', p.name))]
    for p in sorted(avant, key=lambda x: x.stat().st_mtime_ns, reverse=True)[3:]:
        shutil.rmtree(p)


def nettoyer():
    if TRAVAIL.exists():
        shutil.rmtree(TRAVAIL)
    for p in HOST.glob('sauvegarde-*.tar.gz'):
        if re.fullmatch(r'sauvegarde-[a-f0-9]{32}\.tar\.gz', p.name):
            p.unlink(missing_ok=True)


def travail(q, migration, precedente):
    action, source = q['action'], q['source']
    archive = TRAVAIL / 'copie.tar.gz'
    if action == 'restore':
        exiger(precedente and precedente['action'] == 'preview' and precedente['state'] == 'done' and
               source == precedente['id'] and precedente['actor'] == q['actor'] and
               precedente['expires'] > time.time(), 'expired')
        dispo, besoin = place_restauration(archive.stat().st_size, precedente['metadata'])
        if dispo < besoin:
            noter(free=dispo, needed=besoin)
            raise Refus('space')
        noter(step='check', percent=10)
        exiger(verifier(archive, migration) == precedente['metadata'])
        contenu = TRAVAIL / 'contenu'
        contenu.mkdir()
        # Aucune extraction avant contrôle complet du même fichier privé.
        commande(['tar', '--no-same-owner', '--no-same-permissions', '-xzf', archive, '-C', contenu])
        parametres(contenu)
        noter(step='database', percent=25)
        pret = reconstruire(precedente['metadata']['migration'], migration, precedente['metadata'].get('measurements'))
        noter(step='swap', percent=65)
        commande(['bash', 'deploy/restore.sh', str(pret), '--vigie'], input=b'oui\n', pass_fds=(9,))
        exiger(JOURNAL.exists())
        return
    nettoyer()
    TRAVAIL.mkdir(mode=0o700)
    if source == 'upload':
        exiger(action == 'preview')
        place(q['size'])
        with regulier(DEPOT / 'upload.part') as f:
            exiger(os.fstat(f.fileno()).st_size == q['size'], 'incomplete')
            ecrire(archive, f)
    else:
        exiger((action == 'backup' and not source) or (action in ('preview', 'download') and source))
        taille = next((x['size'] for x in etat['nightly'] if x['id'] == source), 0)
        derniere = next((x['size'] for x in etat['nightly'] if x['kind'] == 'nightly'), 0)
        place(3 * max(0, taille - derniere))
        fabriquer(archive, source, q.get('measurements', False))
    noter(step='check', percent=82)
    meta = verifier(archive, migration)
    taille = archive.stat().st_size
    # Même contrôle avant publication d'une archive et avant toute restauration.
    with tempfile.TemporaryDirectory(dir=TRAVAIL) as tmp:
        commande(['tar', '--no-same-owner', '--no-same-permissions', '--exclude=base.sql.gz',
                  '-xzf', archive, '-C', tmp])
        parametres(Path(tmp))
    if action == 'preview':
        etat['task']['upgrade'] = meta['migration'] < migration
        dispo, besoin = place_restauration(taille, meta)
        etat['task'].update(free=dispo, needed=besoin)
    else:
        nom = 'sauvegarde-' + q['id'] + '.tar.gz'
        with regulier(archive) as f:
            ecrire(HOST / nom, f, uid)
        shutil.rmtree(TRAVAIL)
    etat['free'] = libre()
    noter(state='done', step='ready', percent=100, metadata=meta, size=taille,
          expires=int(time.time()) + 900)


def lire_demande(demande):
    try:
        with regulier(demande, 1024) as f:
            q = json.load(f)
        exiger(isinstance(q, dict) and isinstance(q.get('id'), str) and re.fullmatch('[a-f0-9]{32}', q['id'])
               and ('measurements' not in q or (q.get('action') == 'backup' and type(q['measurements']) is bool))
               and q.get('action') in ('backup', 'download', 'preview', 'restore')
               and isinstance(q.get('source'), str) and isinstance(q.get('actor'), int) and q['actor'] > 0
               and isinstance(q.get('size'), int) and 0 <= q['size'] <= MAX and isinstance(q.get('at'), int))
        return q
    except Exception:
        # Gardée, elle arrêterait chaque passage et empêcherait la page d'en déposer une autre.
        demande.unlink(missing_ok=True)
        print('sauvegarde : demande illisible, retirée', file=sys.stderr)
        return None


def traiter():
    if JOURNAL.exists():
        terminer()
    purger()
    precedente = etat.get('task')
    if precedente and precedente['state'] == 'running':
        # Avant le journal, aucune interruption des services n'a encore eu lieu.
        if precedente['action'] == 'restore':
            commande(ADMIN + ['DROP DATABASE IF EXISTS hub_restauration WITH (FORCE)'])
        nettoyer()
        noter(state='failed', error='interrupted')
    elif precedente and 0 < precedente.get('expires', 0) <= time.time():
        nettoyer()
        noter(state='failed', error='expired', expires=0)
    demande = DEPOT / 'request.json'
    q = lire_demande(demande) if demande.exists() else None
    if q is None:
        # Un envoi lent reste valable tant que des données arrivent.
        envoi = [p for p in (DEPOT / 'upload.part', DEPOT / 'upload.json') if p.exists()]
        if all(p.lstat().st_mtime < time.time() - 3600 for p in envoi):
            for p in envoi:
                p.unlink()
        inventaire()
        noter()
        return
    if precedente and precedente['id'] == q['id']:
        demande.unlink(missing_ok=True)
        return
    etat['task'] = dict(id=q['id'], actor=q['actor'], action=q['action'], state='running',
                        step='wait', percent=1, error='', expires=0)
    noter()
    demande.unlink(missing_ok=True)
    try:
        exiger(time.time() - 900 <= q['at'] <= time.time() + 30 and
               q['at'] >= int((HOST / 'agent-installed').lstat().st_mtime), 'expired')
        migration = inventaire(avec_mesures=q.get('measurements', False))
        travail(q, migration, precedente)
    except Exception as e:
        if JOURNAL.exists():
            terminer()
            return
        if q['action'] == 'restore' and etat['task']['step'] in ('database', 'swap'):
            commande(ADMIN + ['DROP DATABASE IF EXISTS hub_restauration WITH (FORCE)'])
        nettoyer()
        noter(state='failed', error=str(e) if isinstance(e, Refus) else 'failed')
        print('sauvegarde : opération refusée', etat['task']['error'], file=sys.stderr)
    else:
        if JOURNAL.exists():
            terminer()
    finally:
        if q['source'] == 'upload':
            (DEPOT / 'upload.part').unlink(missing_ok=True)


def main():
    global DEPOT
    os.umask(0o077)
    exiger(os.path.samestat(os.fstat(9), os.stat('backups/.maj.verrou')))
    for p in (HUB / 'data/backup', PRIVE):
        repertoire(p)
    exiger(PRIVE.stat().st_uid == os.getuid() and not PRIVE.stat().st_mode & 0o077)
    if (PRIVE / 'etat.json').exists():
        etat.update(json.loads((PRIVE / 'etat.json').read_bytes()))
    if len(sys.argv) > 1:
        exiger(etat['task']['action'] == 'restore' and etat['task']['state'] == 'running')
        {'commencer': commencer, 'poser': poser}[sys.argv[1]]()
        return
    repertoire(DEPOT)
    fd = os.open(DEPOT, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        os.fchown(fd, uid, -1)
        DEPOT = Path('/proc/self/fd') / str(fd)
        traiter()
    finally:
        os.close(fd)


if __name__ == '__main__':
    try:
        main()
    except Exception:
        # Aucun message d'exception contenant des données locales dans journald.
        sys.exit('sauvegarde : traitement impossible')
