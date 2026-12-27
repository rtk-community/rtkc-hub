#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Adaptateur de déploiement de rtkc-hub-host.sh. Le descripteur 9 tient .maj.verrou.
Les deux lecteurs C fonctionnent sans réseau, sans montage et sans accès à Docker.
Seule une copie privée, jamais le dépôt du navigateur, peut servir à la restauration."""
import datetime
import hashlib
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


def regulier(p, plafond=MAX):
    fd = os.open(p, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
    f = os.fdopen(fd, 'rb')
    st = os.fstat(fd)
    if not stat.S_ISREG(st.st_mode) or st.st_nlink != 1 or st.st_size > plafond:
        f.close()
        raise Refus('large' if st.st_size > plafond else 'invalid')
    return f


def repertoire(p):
    p.mkdir(mode=0o700, exist_ok=True)
    exiger(stat.S_ISDIR(p.lstat().st_mode))


def ecrire(p, contenu, proprietaire=None):
    """Publication atomique, sans suivre un lien de destination."""
    fd, tmp = tempfile.mkstemp(dir=p.parent)
    try:
        with os.fdopen(fd, 'wb') as f:
            if isinstance(contenu, bytes):
                f.write(contenu)
            else:
                shutil.copyfileobj(contenu, f, MIO)
            f.flush()
            if proprietaire is not None:
                os.fchown(fd, proprietaire, -1)
            os.fsync(fd)
        os.replace(tmp, p)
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
        p = WG / 'hub-server.key' if nom == CLE else HUB / nom
        if p.exists():
            yield nom, p
    for sous in ['tls', 'wireguard', 'caster-conf', 'decipede', 'antex', 'updates']:
        d = HUB / 'data' / sous
        exiger(not d.is_symlink())
        for racine, dirs, noms in os.walk(d):
            dirs[:] = [] if sous in ('antex', 'updates') else [x for x in dirs if x not in ('firmware', 'caster')]
            for nom in noms:
                if sous == 'antex' and (not nom.endswith('.atx') or nom == 'igs20.atx'):
                    continue
                if sous == 'updates' and not nom.startswith('signing.key'):
                    continue
                p = Path(racine) / nom
                yield str(p.relative_to(HUB)), p


def libre():
    return min(shutil.disk_usage(p).free for p in (PRIVE, HOST, DEPOT, HUB / 'backups'))


def place_restauration(octets, meta):
    # Le volume de PostgreSQL peut se trouver sur un autre disque.
    ligne = commande(DB + ['sh', '-c', 'df -Pk "$PGDATA"']).splitlines()[-1]
    libre_pg = int(ligne.split()[3]) * 1024
    besoin_pg = 2 * meta['sql_bytes'] + 128 * MIO
    besoin = etat['needed'] + 3 * octets + besoin_pg
    if libre_pg < besoin_pg:
        return libre_pg, besoin_pg
    return libre(), besoin


def inventaire():
    nuits = []
    for p in (HUB / 'backups').glob('hub-????????-????.sql.gz'):
        m = re.fullmatch(r'hub-([0-9]{8}-[0-9]{4})\.sql\.gz', p.name)
        st = p.lstat()
        if m and stat.S_ISREG(st.st_mode) and st.st_nlink == 1:
            nuits.append(dict(id=m[1], size=st.st_size, date=utc(st.st_mtime)))
    etat['nightly'] = sorted(nuits, key=lambda x: x['date'], reverse=True)
    db, migration = commande(SQL + ["SELECT pg_database_size('hub'), max(version) FROM _sqlx_migrations WHERE success"]).split(b'|')
    config = sum(p.lstat().st_size for _, p in fichiers())
    etat.update(free=libre(), needed=3 * (int(db) + config) + 128 * MIO)
    t = etat.get('task')
    if t and t['state'] == 'done' and t['action'] == 'preview':
        t['free'], t['needed'] = place_restauration(t['size'], t['metadata'])
    return int(migration)


def place(supplement=0):
    etat['needed'] += supplement
    if etat['free'] < etat['needed']:
        noter(free=etat['free'], needed=etat['needed'])
        raise Refus('space')


def fabriquer(archive, source):
    noter(step='database', percent=10)
    base = TRAVAIL / 'base.sql.gz'
    date = utc(time.time())
    if source:
        nuit = next((x for x in etat['nightly'] if x['id'] == source), None)
        exiger(nuit and re.fullmatch('[0-9]{8}-[0-9]{4}', source), 'expired')
        date = nuit['date']
        with regulier(HUB / 'backups' / ('hub-' + source + '.sql.gz')) as f:
            ecrire(base, f)
    else:
        with base.open('xb') as f:
            tuyau([DUMP + ['-Z', '6']], f)
    chiffres = tuyau([['gzip', '-dc', base], IMAGE + ['/usr/local/bin/mh-sauvegarde-sql', '--inventaire']])
    bases, comptes, migration = map(int, chiffres.split())
    noter(step='files', percent=50)
    sommes = {}
    with tarfile.open(archive, 'x:gz', format=tarfile.USTAR_FORMAT, compresslevel=1) as tar:
        for nom, p in [('base.sql.gz', base), *fichiers()]:
            with regulier(p, MAX if nom == 'base.sql.gz' else 4 * MIO) as f:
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
        doc = dict(format=1, version=VERSION, migration=migration, date=date, bases=bases,
                   comptes=comptes, sha256=sommes)
        manifeste = TRAVAIL / 'manifeste.json'
        manifeste.write_text(json.dumps(doc))
        tar.add(manifeste, 'manifeste.json', recursive=False)
    base.unlink()
    manifeste.unlink()


def verifier(archive, migration):
    exiger(archive.stat().st_size <= MAX, 'large')
    return json.loads(tuyau([['gzip', '-dc', archive],
                             IMAGE + ['/usr/local/bin/mh-sauvegarde', VERSION, str(migration)]]))


def reconstruire():
    # Jamais de psql alimenté par l'archive. Les deux parties du schéma proviennent de la
    # machine locale. Le filtre ne rend que les COPY reconnus et les compteurs des séquences.
    source = TRAVAIL / 'contenu/base.sql.gz'
    catalogue = TRAVAIL / 'catalogue'
    catalogue.write_bytes(commande(SQL + [CATALOGUE]) + b'\n')
    donnees = TRAVAIL / 'donnees.gz'
    with donnees.open('xb') as f:
        tuyau([['bash', '-eo', 'pipefail', '-c', 'cat "$1"; gzip -dc "$2"', 'copie', catalogue, source],
               IMAGE + ['/usr/local/bin/mh-sauvegarde-sql', '--donnees'], ['gzip', '-1']], f)
    cible = TRAVAIL / 'pret.sql.gz'
    with cible.open('xb') as f:
        tuyau([DUMP + ['--section=pre-data'], ['gzip', '-1']], f)
        with donnees.open('rb') as d:
            shutil.copyfileobj(d, f, MIO)
        tuyau([DUMP + ['--section=post-data'], ['gzip', '-1']], f)
    donnees.unlink()
    return cible

# L'installation cible garde ses accès à PostgreSQL et ses choix d'exécution.
LOCAUX = {'DB_PASSWORD', 'DOCKER_GID', 'COMPOSE_PROFILES', 'ADMIN_PASSWORD', 'HUB_AUTH', 'HUB_MFA',
          'HUB_ALLOWED_HOSTS', 'HUB_ALLOWED_ORIGINS', 'HUB_TRUSTED_PROXIES', 'HUB_TLS_ADMIN',
          'HUB_ADMIN_NETWORKS', 'HUB_HTTP_BIND', 'HUB_LAN_ADDR', 'HUB_TLS_PUBLISH_LAN',
          'HUB_TLS_PUBLISH_TUNNEL', 'HUB_HTTP_PORT', 'HUB_TLS_PORT', 'CASTER_BIND', 'VBS_EXTRA_ARGS'}


def environnement(entree, local):
    valeurs = {}
    for ligne in entree.decode().splitlines():
        if not ligne.strip() or ligne.lstrip().startswith('#'):
            continue
        cle, sep, valeur = ligne.partition('=')
        exiger(sep and re.fullmatch('[A-Z][A-Z_0-9]{0,100}', cle))
        # Une seule ligne littérale. Ne jamais charger le fichier dans l'interpréteur.
        if not local:
            exiger(not re.search(r'[\x00-\x1f\x60\x7f]', valeur) and '$(' not in valeur and
                   '$' + '{' not in valeur and not valeur.endswith('\\'))
            exiger(not valeur.startswith(("'", '"')) or
                   (len(valeur) >= 2 and valeur[0] == valeur[-1] and valeur.count(valeur[0]) == 2))
        valeurs[cle] = valeur
    return valeurs


def parametres(contenu):
    with regulier(HUB / '.env', 4 * MIO) as f:
        ici = environnement(f.read(), True)
    source = environnement((contenu / '.env').read_bytes(), False)
    exiger(all(source.get(k) for k in ('JWT_SECRET', 'MAPI_PASSWORD', 'DB_PASSWORD')), 'incomplete')
    for nom in ('data/tls/ca.pem', 'data/tls/ca-bundle.json', 'data/updates/signing.key'):
        if (HUB / nom).exists():
            exiger((contenu / nom).is_file() and (contenu / nom).stat().st_size, 'incomplete')
    if source.get('WG_ENABLE') == '1':
        exiger((contenu / CLE).is_file() and (contenu / 'data/wireguard/peers.conf').is_file(), 'incomplete')
        # La liaison d'écoute est publiée par Docker sur l'interface créée à l'installation.
        reseau = source.get('WG_SUBNET') or '10.88.0'
        exiger(ici.get('WG_ENABLE') == '1' and (ici.get('WG_SUBNET') or '10.88.0') == reseau, 'tunnel')
    autorises = set(re.findall(r'\$\{([A-Z][A-Z_0-9]+)', (HUB / 'docker-compose.yml').read_text()))
    autorises.update(re.findall(r'^([A-Z][A-Z_0-9]+)=', (HUB / '.env.example').read_text(), re.M))
    for k, v in source.items():
        if k in autorises and k not in LOCAUX and not k.endswith(('_IMAGE', '_FILE')):
            ici[k] = v
    exiger(ici.get('DB_PASSWORD'), 'incomplete')
    resultat = {'.env': ''.join(f'{k}={v}\n' for k, v in ici.items()).encode()}
    if (contenu / '.env.ssr').exists():
        ssr = environnement((contenu / '.env.ssr').read_bytes(), False)
        exiger(all(k.startswith('SSR_') for k in ssr))
    if (contenu / CLE).exists():
        cle = (contenu / CLE).read_bytes().strip()
        exiger(re.fullmatch(rb'[A-Za-z0-9+/]{43}=', cle))
        exiger((WG / 'wghub.base').is_file(), 'tunnel')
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


def poser_fichier(p, contenu, proprietaire):
    # Marcher par descripteurs pour ne pas suivre les liens d'un volume partagé.
    parent = WG if p.parent == WG else HUB
    chemin = p.relative_to(parent)
    flags = os.O_DIRECTORY | os.O_NOFOLLOW | os.O_RDONLY
    fd = os.open(parent, flags)
    try:
        for part in chemin.parts[:-1]:
            try:
                os.mkdir(part, mode=0o700, dir_fd=fd)
                os.chown(part, proprietaire, -1, dir_fd=fd, follow_symlinks=False)
            except FileExistsError:
                pass
            suivant = os.open(part, flags, dir_fd=fd)
            os.close(fd)
            fd = suivant
        cible = Path('/proc/self/fd') / str(fd) / chemin.name
        if contenu is None:
            cible.unlink(missing_ok=True)
        else:
            ecrire(cible, contenu, proprietaire)
    finally:
        os.close(fd)


def annuler():
    ancien = PRIVE / (TRAVAIL / 'avant').read_text()
    for nom, proprietaire in reversed(json.loads((ancien / 'liste.json').read_text())):
        copie = ancien / nom
        poser_fichier(emplacement(nom), copie.read_bytes() if copie.exists() else None, proprietaire)


def poser():
    contenu = TRAVAIL / 'contenu'
    objets = parametres(contenu)
    retour = PRIVE / ('avant-' + etat['task']['id'])
    retour.mkdir(mode=0o700)
    (TRAVAIL / 'avant').write_text(retour.name)
    noms = set(json.loads((contenu / 'manifeste.json').read_text())['sha256']) - {'base.sql.gz'}
    # Un dépôt ne peut pas choisir les services exécutés ni rediriger les prochaines copies.
    reserves = {'docker-compose.override.yml', 'data/backup/backup.conf', 'data/backup/recipients.txt'}
    for nom in noms & reserves:
        dest = retour / 'import' / nom
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(contenu / nom, dest)
    actifs = (noms - reserves) | objets.keys()
    anciens = dict(fichiers())
    retirer = {x for x in anciens if x.startswith(('data/tls/', 'data/updates/signing.key'))} - actifs
    ordre = sorted(actifs | retirer, key=lambda x: (x.endswith('peers.conf'), x))
    liste = []
    for nom in ordre:
        p = emplacement(nom)
        exiger(not p.is_symlink() and p.parent.resolve() == p.parent)
        if p.exists():
            dest = retour / nom
            dest.parent.mkdir(parents=True, exist_ok=True)
            with regulier(p, 4 * MIO) as f:
                ecrire(dest, f)
                proprietaire = os.fstat(f.fileno()).st_uid
        else:
            proprietaire = uid if nom.startswith('data/') else os.getuid()
        liste.append([nom, proprietaire])
    (retour / 'liste.json').write_text(json.dumps(liste))
    try:
        for nom, proprietaire in liste:
            valeur = objets.get(nom)
            if valeur is None and nom not in retirer:
                valeur = (contenu / nom).read_bytes()
            poser_fichier(emplacement(nom), valeur, proprietaire)
    except Exception:
        annuler()
        raise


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
        pret = reconstruire()
        noter(step='swap', percent=65)
        try:
            commande(['bash', 'deploy/restore.sh', str(pret), '--vigie'], input=b'oui\n', pass_fds=(9,))
            noter(step='restart', percent=94)
            commande(DB + ['pg_isready', '-U', 'hub', '-d', 'hub'])
        except sp.CalledProcessError as e:
            if e.returncode == 76 or etat['task']['step'] == 'restart':
                raise Refus('restart') from e
            raise
        nettoyer()
        noter(state='done', step='ready', percent=100)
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
        place(2 * taille)
        fabriquer(archive, source)
    noter(step='check', percent=82)
    meta = verifier(archive, migration)
    taille = archive.stat().st_size
    if action == 'preview':
        exiger(meta['migration'] == migration, 'schema')
        # Vérifier aussi la compatibilité des réglages avant d'afficher le bouton Restaurer.
        with tempfile.TemporaryDirectory(dir=TRAVAIL) as tmp:
            commande(['tar', '--no-same-owner', '--no-same-permissions', '--exclude=base.sql.gz',
                      '-xzf', archive, '-C', tmp])
            parametres(Path(tmp))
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


def traiter():
    precedente = etat.get('task')
    if precedente and precedente['state'] == 'running':
        # Le verrou a été rendu sans résultat. Ne jamais répéter une restauration.
        nettoyer()
        noter(state='failed', error='interrupted')
    elif precedente and 0 < precedente.get('expires', 0) <= time.time():
        nettoyer()
        noter(state='failed', error='expired', expires=0)
    demande = DEPOT / 'request.json'
    if not demande.exists():
        for nom in ['upload.part', 'upload.json']:
            p = DEPOT / nom
            if p.exists() and p.lstat().st_mtime < time.time() - 3600:
                p.unlink()
        inventaire()
        noter()
        return
    with regulier(demande, 1024) as f:
        q = json.load(f)
    exiger(isinstance(q, dict) and isinstance(q.get('id'), str) and re.fullmatch('[a-f0-9]{32}', q['id'])
           and q.get('action') in ('backup', 'download', 'preview', 'restore')
           and isinstance(q.get('source'), str) and isinstance(q.get('actor'), int) and q['actor'] > 0
           and isinstance(q.get('size'), int) and 0 <= q['size'] <= MAX and isinstance(q.get('at'), int))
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
        migration = inventaire()
        travail(q, migration, precedente)
    except Exception as e:
        nettoyer()
        noter(state='failed', error=str(e) if isinstance(e, Refus) else 'failed')
        print('sauvegarde : opération refusée', etat['task']['error'], file=sys.stderr)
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
        {'poser': poser, 'annuler': annuler}[sys.argv[1]]()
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
