#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Veille du hub par la machine elle-même (rtkc-hub-veille.timer, chaque minute, root).

Le hub envoie ses alertes depuis sa base de données : base ou hub arrêtés, il ne peut plus prévenir
personne. Ce programme tourne hors des conteneurs. Il demande GET /health au back-office sur la boucle
locale et, après trois échecs de suite (deux à trois minutes), envoie UN message par le canal d'alerte
déjà réglé dans .env (webhook, Telegram ou ALERT_WATCH_EMAIL avec le courriel configuré), puis un seul
« résolu » au retour. Aucun canal réglé : rien n'est sondé, et Vigie › Alertes le dit.

  - Pendant les quinze premières minutes, même sans canal, un conteneur que Docker n'a pas
    pu démarrer faute d'adresse locale est relancé quand toutes ses adresses sont revenues.
  - Un caster arrêté n'est pas signalé ici : le hub s'en charge (alerte caster:down).
  - Mise à jour ou restauration en cours (verrou de deploy/update.sh) : l'arrêt est attendu, 30 min au plus.
  - Un canal qui n'accepte pas le message est essayé de nouveau après 1, 2, 5, 15 puis 60 minutes.
  - Disque plein : le compte des échecs continue en mémoire vive.
  - La machine entière arrêtée ne peut rien envoyer : il faut un veilleur extérieur
    (docs/exploitation/veille.md).

  veille-hub.py            un tour
  veille-hub.py --essai    envoie un message d'essai par chaque canal réglé

Le journal ne contient ni jeton ni adresse de canal.
"""
import fcntl
import http.client
import json
import os
import re
import runpy
import smtplib
import ssl
import stat
import subprocess
import sys
import time
import urllib.error
import urllib.request
from email.message import EmailMessage
from urllib.parse import parse_qs, unquote, urlsplit
from pathlib import Path

ECHECS = 3          # sondes ratées de suite avant de prévenir
RETOURS = 2         # sondes réussies de suite avant de dire « résolu »
MAJ_MAX = 30        # tours pendant lesquels une mise à jour en cours explique l'arrêt
ATTENTES = (1, 2, 5, 15, 60)  # tours (minutes) avant chaque nouvel essai d'un canal ; la dernière se répète
ESSAIS_FIN = 90     # tours pendant lesquels un « résolu » est essayé de nouveau
DELAI_SONDE_S = 25  # /health attend lui-même la base et le caster, 10 s au plus chacun
DELAI_ENVOI_S = 10
PUBLIER_S = 300     # état relu par Vigie : écrit s'il change, sinon toutes les 5 min
CAUSES = {'arrete': 'le back-office ne répond plus (connexion refusée)',
          'bloque': 'le back-office accepte la connexion mais ne répond plus (lui ou sa base de données est bloqué)',
          'hub': 'le back-office ne répond plus',
          'base': 'la base de données ne répond plus'}
API_TELEGRAM = 'https://api.telegram.org'  # aucun réglage ne la change : le jeton n'est envoyé qu'ici

# .env : une valeur entre guillemets peut tenir sur plusieurs lignes.
LIGNE_ENV = re.compile(r'''^[^\S\n]*(?:export[^\S\n]+)?([A-Za-z_][\w.-]*)[^\S\n]*[=:][^\S\n]*'''
                       r'''(?:"((?:[^"\\]|\\.)*)"|'((?:[^'\\]|\\.)*)'|([^\n]*))''', re.M | re.S)
VARIABLE = r'\$(?:(?P<dollar>\$)|\{(?P<nom>\w+)(?::?-(?P<defaut>[^}]*))?\}|(?P<nu>\w+))'
ECHAPPE = {'n': '\n', 'r': '\r', 't': '\t', '"': '"', '\\': '\\', '$': '$'}


def dire(texte):
    print('rtkc-hub-veille : ' + texte, file=sys.stderr)


def lire_env(chemin):
    """Valeurs de .env, lues comme Docker Compose : « CLE = valeur », export, guillemets, commentaires,
    $AUTRE et ${AUTRE:-défaut}. Un écart voulu : « CLE= # note » est une valeur vide."""
    vals = {}
    try:
        texte = Path(chemin).read_text(encoding='utf-8-sig', errors='replace')
    except OSError:
        return vals

    def remplacer(m):
        g = m.groupdict()
        if g.get('echappe'):
            return ECHAPPE.get(g['echappe'], m.group())
        return '$' if g['dollar'] else vals.get(g['nom'] or g['nu']) or g['defaut'] or ''

    for cle, double, simple, nu in LIGNE_ENV.findall(texte):
        if double:
            vals[cle] = re.sub(r'\\(?P<echappe>.)|' + VARIABLE, remplacer, double, flags=re.S)
        elif simple:
            vals[cle] = simple.replace("\\'", "'")
        else:
            vals[cle] = re.sub(VARIABLE, remplacer, re.sub(r'(^| )#.*$', '', nu).strip())
    return vals


def adresse(env):
    """(hôte, port) où Docker publie le back-office pour la machine elle-même (docker-compose.yml)."""
    port = env.get('HUB_HTTP_PORT') or '80'
    hote, _, port = (env.get('HUB_HTTP_BIND') or f'127.0.0.1:{port}').rpartition(':')
    if hote in ('', '0.0.0.0'):
        hote = '127.0.0.1'
    return hote.strip('[]'), int(port) if port.isascii() and port.isdigit() and int(port) < 65536 else 80


def canaux(env):
    noms = []
    if env.get('ALERT_WEBHOOK_URL'):
        noms.append('webhook')
    if env.get('TELEGRAM_BOT_TOKEN') and env.get('TELEGRAM_CHAT_ID'):
        noms.append('telegram')
    if env.get('SMTP_URL') and env.get('SMTP_FROM') and env.get('ALERT_WATCH_EMAIL'):
        noms.append('email')
    return noms


def sonder(hote, port, delai=DELAI_SONDE_S):
    """None si le back-office et sa base répondent, sinon la cause (CAUSES)."""
    c = http.client.HTTPConnection(hote, port, timeout=delai)
    ouverte = False
    try:
        c.connect()
        ouverte = True
        c.request('GET', '/health')
        r = c.getresponse()
        corps = json.loads(r.read(65536)) if r.status == 200 else None
    except ConnectionRefusedError:
        return 'arrete'
    except TimeoutError:
        return 'bloque' if ouverte else 'hub'
    except (OSError, http.client.HTTPException, ValueError):
        return 'hub'
    finally:
        c.close()
    if not isinstance(corps, dict) or not isinstance(corps.get('db'), bool):
        return 'hub'
    return None if corps['db'] else 'base'


def maj_en_cours(racine):
    """Le verrou de deploy/update.sh est tenu. Lu dans /proc/locks, jamais pris : le prendre, même un
    instant, ferait refuser une mise à jour qui commence."""
    try:
        inode = os.stat(Path(racine) / 'backups' / '.maj.verrou').st_ino
        verrous = Path('/proc/locks').read_text()
    except OSError:
        return False
    return re.search(rf'^\d+: FLOCK .* [0-9a-f]+:[0-9a-f]+:{inode} ', verrous, re.M) is not None


def reprendre_reseau(racine, age):
    """Au démarrage, seul le conteneur refusé par Docker faute d'adresse est à reprendre."""
    if age > 15 * 60 or not (Path(racine) / 'docker-compose.yml').is_file() or maj_en_cours(racine):
        return

    def lire(*commande):
        return subprocess.run(list(commande), cwd=racine, capture_output=True, check=True,
                              text=True, timeout=5).stdout.strip()

    try:
        ident = lire('docker', 'compose', 'ps', '-aq', 'backoffice')
        if not re.fullmatch('[a-f0-9]{64}', ident):
            return
        # Ne pas charger les variables d'environnement du conteneur.
        lignes = lire('docker', 'inspect', '--format', '{{json .State}}\n{{json .HostConfig.PortBindings}}', ident)
        etat, ports = map(json.loads, lignes.splitlines())
        erreur = etat.get('Error', '')
        if (etat.get('Status') != 'exited' or 'cannot assign requested address' not in erreur
                or 'bind' not in erreur):
            return
        attendues = {p['HostIp'] for groupe in ports.values() for p in groupe}
        if not attendues or attendues.intersection({'', '0.0.0.0', '::'}):
            return
        locales = {a['local'] for lien in json.loads(lire('ip', '-j', 'address', 'show'))
                   for a in lien.get('addr_info', []) if 'local' in a}
        # Une adresse de boucle locale peut être desservie par la route du bloc
        # entier sans figurer parmi les alias de l'interface.
        for ip in attendues - locales:
            if ip.startswith('127.'):
                routes = json.loads(lire('ip', '-j', 'route', 'get', ip))
                if any(r.get('type') == 'local' and r.get('dst') == ip for r in routes):
                    locales.add(ip)
        if attendues - locales:
            dire("Adresse du back-office absente. Si elle a changé, vérifiez HUB_LAN_ADDR, "
                 "HUB_TLS_PUBLISH_LAN et HUB_TLS_PUBLISH_TUNNEL dans .env puis lancez "
                 "sudo docker compose up -d --no-deps backoffice dans le dossier du hub.")
            return
        # Ne jamais recréer le service, ni changer les interfaces publiées ou démarrer une dépendance.
        if not maj_en_cours(racine):
            lire('docker', 'start', ident)
            dire("Adresses revenues. Démarrage du back-office demandé à Docker.")
    except (OSError, ValueError, TypeError, KeyError, AttributeError, subprocess.SubprocessError):
        # Une erreur de Docker ne doit pas empêcher la veille de signaler la panne.
        dire("Reprise réseau non vérifiée. Consultez sudo docker compose ps --all backoffice.")


class SansRedirection(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a):
        return None


def poster(url, corps):
    req = urllib.request.Request(url, json.dumps(corps).encode(), {'Content-Type': 'application/json'})
    ouvreur = urllib.request.build_opener(urllib.request.ProxyHandler({}), SansRedirection)
    with ouvreur.open(req, timeout=DELAI_ENVOI_S) as r:
        return 200 <= r.status < 300


def courriel(env, texte):
    """La veille doit pouvoir écrire quand la base du hub est arrêtée."""
    url = urlsplit(env['SMTP_URL'])
    if url.scheme not in ('smtp', 'smtps') or not url.hostname or url.path not in ('', '/') or url.fragment:
        return False
    options = parse_qs(url.query, keep_blank_values=True, strict_parsing=True)
    tls = options.get('tls', ['required'])
    if options.keys() - {'tls'} or tls not in (['none'], ['required'], ['opportunistic']):
        return False
    lettre = EmailMessage()
    lettre['From'] = env['SMTP_FROM']
    lettre['To'] = env['ALERT_WATCH_EMAIL']
    for champ in ('From', 'To'):
        adresse = lettre[champ]
        if adresse.defects or len(adresse.addresses) != 1 or not adresse.addresses[0].domain:
            return False
    lettre['Subject'] = 'Hub de RTK Community · Veille du serveur'
    lettre.set_content(texte)
    local = url.hostname in ('127.0.0.1', '::1')
    if url.scheme == 'smtps':
        serveur = smtplib.SMTP_SSL(url.hostname, url.port or 465, timeout=DELAI_ENVOI_S,
                                   context=ssl.create_default_context())
    else:
        if tls == ['none'] and not local:
            return False
        # Mêmes ports par défaut que le hub quand l'adresse n'en donne pas.
        port = url.port or (25 if options.get('tls') in (None, ['none']) else 587)
        serveur = smtplib.SMTP(url.hostname, port, timeout=DELAI_ENVOI_S)
    try:
        # En dehors de la boucle locale, exiger un transport chiffré même si le relais
        # n'annonce pas STARTTLS. Ne pas réessayer en clair.
        if url.scheme == 'smtp' and (not local or options.get('tls') == ['required']):
            serveur.starttls(context=ssl.create_default_context())
        if url.username is not None:
            serveur.login(unquote(url.username), unquote(url.password or ''))
        return not serveur.send_message(lettre)
    finally:
        # Un échec du QUIT après acceptation ne doit pas faire renvoyer le même message.
        serveur.close()


def envoyer(env, canal, message, resolu):
    """Même forme que les alertes du hub (c/rtkc-hub/src/notify.c) ; `resolu` None : message d'essai.
    Vrai si le canal l'a accepté."""
    icone = {None: '🔵', True: '✅', False: '🔴'}[resolu]
    texte = f"{icone} Hub de RTK Community — veille : {'résolu — ' if resolu else ''}{message}"
    try:
        if canal == 'webhook':
            ok = poster(env['ALERT_WEBHOOK_URL'],
                        {'text': texte, 'level': 'info' if resolu is None else 'critical', 'source': 'veille',
                         'mountpoint': None, 'resolved': resolu is not False, 'message': message})
        elif canal == 'email':
            ok = courriel(env, texte)
        else:
            ok = poster(f"{API_TELEGRAM}/bot{env['TELEGRAM_BOT_TOKEN']}/sendMessage",
                        {'chat_id': env['TELEGRAM_CHAT_ID'], 'text': texte})
    except urllib.error.HTTPError as e:
        dire(f'envoi par {canal} refusé (HTTP {e.code})')
        return False
    except Exception as e:  # une adresse illisible lève de tout ; l'autre canal doit être essayé quand même
        # Le texte de l'erreur peut contenir l'adresse, donc le jeton.
        dire(f'envoi par {canal} impossible ({type(e).__name__})')
        return False
    if not ok:
        dire(f'envoi par {canal} refusé')
    return ok


def heure(t):
    return time.strftime('%d/%m à %H:%M', time.localtime(t))


def tour(etat, cause, maj, noms, envoi, maintenant, noter=lambda: None):
    """Un tour : met `etat` à jour et envoie ce qui est dû. `envoi(canal, message, résolu)`. `noter()` garde
    `etat` avant le premier envoi et après chacun : un tour coupé n'oublie ni la panne ni ce qui est parti."""
    if cause and maj and not etat.get('panne') and etat.get('maj', 0) < MAJ_MAX:
        etat['maj'] = etat.get('maj', 0) + 1
        return
    if cause:
        etat['bons'] = 0
        etat['echecs'] = etat.get('echecs', 0) + 1
        if etat['echecs'] == 1:
            etat['debut'] = maintenant
        if etat['echecs'] >= ECHECS and not etat.get('panne'):
            etat.update(panne=cause, servis=[], attente={}, fin=None)
            dire(f"{CAUSES[cause]} depuis le {heure(etat['debut'])}")
    else:
        etat['maj'] = 0
        etat['bons'] = etat.get('bons', 0) + 1
        if not etat.get('panne'):
            etat['echecs'] = 0
        elif etat['bons'] >= RETOURS:
            dire('le hub répond de nouveau')
            # « résolu » part aussi sur un canal qui n'a pas pu recevoir l'annonce : il dit tout.
            etat['fin'] = {'message': f"{CAUSES[etat['panne']]} du {heure(etat['debut'])} au {heure(maintenant)}",
                           'reste': list(noms), 'essais': 0}
            etat.update(panne=None, echecs=0, servis=[], attente={})
    dus = []
    if etat.get('panne'):
        message = (f"{CAUSES[etat['panne']]} depuis le {heure(etat['debut'])}"
                   ". Tant que cela dure, les alertes du hub peuvent ne pas partir")
        dus = [(c, message, False) for c in noms if c not in etat['servis']]
    elif etat.get('fin'):
        dus = [(c, etat['fin']['message'], True) for c in etat['fin']['reste'] if c in noms]
    if etat.get('fin'):
        etat['fin']['essais'] += 1
    # Par canal : [essais faits, tours à passer avant le suivant]. Compté avant l'envoi.
    attente, prets = etat.setdefault('attente', {}), []
    for du in dus:
        essais, reste = attente.get(du[0], (0, 0))
        if reste > 0:
            attente[du[0]] = [essais, reste - 1]
        else:
            attente[du[0]] = [essais + 1, ATTENTES[min(essais, len(ATTENTES) - 1)] - 1]
            prets.append(du)
    if prets:
        noter()
    tous = True
    for canal, message, resolu in prets:
        ok = envoi(canal, message, resolu)
        tous = tous and ok
        etat['envoi'] = {'ok': tous, 'at': int(maintenant)}
        if ok:
            del attente[canal]
            if resolu:
                etat['fin']['reste'].remove(canal)
            else:
                etat['servis'].append(canal)
        noter()
    if etat.get('fin') and (not dus or not etat['fin']['reste'] or etat['fin']['essais'] >= ESSAIS_FIN):
        etat['fin'] = None


def lire_etat(chemin):
    """État du tour précédent ; vide s'il manque ou n'a pas la forme attendue."""
    try:
        e = json.loads(Path(chemin).read_text())
        fin = e.get('fin')
        if all(isinstance(e.get(k, 0), int) for k in ('echecs', 'bons', 'maj', 'publie')) \
                and e.get('panne') in (None, *CAUSES) and isinstance(e.get('servis', []), list) \
                and (not e.get('panne') or 'servis' in e) \
                and all(isinstance(n, int) and isinstance(r, int) for n, r in e.get('attente', {}).values()) \
                and isinstance(e.get('debut', 0), (int, float)) and isinstance(e.get('vue', {}), dict) \
                and (fin is None or isinstance(fin['message'], str) and isinstance(fin['reste'], list)
                     and isinstance(fin['essais'], int)):
            return e
    except (OSError, ValueError, AttributeError, KeyError, TypeError):
        pass
    return {}


def ecrire(chemin, etat):
    tmp = f'{chemin}.tmp'
    with open(tmp, 'w', encoding='utf-8', opener=lambda p, f: os.open(p, f | os.O_NOFOLLOW, 0o600)) as f:
        json.dump(etat, f, ensure_ascii=False)
    os.replace(tmp, chemin)


def ecrire_etat(chemin, secours, etat):
    """Garde l'état sur le disque, ou en mémoire vive (`secours`) si le disque ne le prend pas (plein, en
    lecture seule) : le compte des échecs avance et un message n'est pas envoyé deux fois. La copie de
    secours, plus récente, est lue en premier ; elle disparaît dès que le disque reprend."""
    try:
        chemin.parent.mkdir(mode=0o700, exist_ok=True)
        ecrire(chemin, etat)
        secours.unlink(missing_ok=True)
        return
    except OSError as e:
        if not secours.exists():
            dire(f'état non écrit sur le disque ({type(e).__name__}) : gardé en mémoire vive')
    try:
        ecrire(secours, etat)
    except OSError as e:
        dire(f'état non gardé ({type(e).__name__})')  # le message dû part quand même


def verrouiller(dossier):
    """Un seul programme à la fois touche à l'état : le tour du minuteur ou « --essai ». Attend l'autre, au
    plus un tour. Rend le verrou, tenu tant qu'il est gardé ; sans verrou possible, on veille quand même."""
    try:
        dossier.mkdir(mode=0o700, exist_ok=True)
        f = open(dossier / 'verrou', 'w')
        fcntl.flock(f, fcntl.LOCK_EX)
        return f
    except OSError as e:
        dire(f'verrou impossible ({type(e).__name__})')
        return None


def publier(racine, etat, noms, maintenant):
    """data/host/veille.json, lu par le back-office : la veille tourne-t-elle, par quels canaux."""
    dossier = Path(racine) / 'data' / 'host'
    envoi = etat.get('envoi') or {}
    vue = {'v': 1, 'canaux': noms, 'envoi_ok': envoi.get('ok'), 'envoi_at': envoi.get('at')}
    if vue == etat.get('vue') and 0 <= maintenant - etat.get('publie', 0) < PUBLIER_S:
        return
    try:
        if not stat.S_ISDIR(os.lstat(dossier).st_mode):
            return
        outil = runpy.run_path(str(Path(racine) / 'deploy' / 'host' / 'write-host-report.py'))
        outil['publish'](str(dossier), 'veille.json', json.dumps({**vue, 'at': int(maintenant)}).encode())
    except OSError as e:
        dire(f'état pour Vigie non écrit ({type(e).__name__})')
        return
    etat.update(vue=vue, publie=int(maintenant))


def essai(env, noms, chemin, secours):
    """Envoie un message d'essai et garde le résultat : le tour suivant le publie pour Vigie, et un canal
    qui marche de nouveau reçoit tout de suite ce qui lui est dû."""
    if not noms:
        print('Aucun canal réglé dans .env. Configurez un webhook, Telegram ou ALERT_WATCH_EMAIL avec SMTP_URL et SMTP_FROM.')
        return 1
    resultats = {c: envoyer(env, c, "message d'essai de la veille, rien n'est en panne", None) for c in noms}
    for c, ok in resultats.items():
        print(f"{c} : {'message envoyé' if ok else 'ÉCHEC'}", flush=True)
    verrou = verrouiller(secours.parent)  # noqa: F841 (tenu jusqu'à la fin)
    etat = lire_etat(secours) or lire_etat(chemin)
    etat['envoi'] = {'ok': all(resultats.values()), 'at': int(time.time())}
    for c in noms:
        if resultats[c]:
            etat.get('attente', {}).pop(c, None)
    ecrire_etat(chemin, secours, etat)
    return 0 if all(resultats.values()) else 1


def main(args):
    racine = os.environ.get('HUB_DIR') or str(Path(__file__).resolve().parents[2])
    env = lire_env(Path(racine) / '.env')
    noms = canaux(env)
    chemin = Path(os.environ.get('STATE_DIRECTORY') or '/var/lib/rtkc-hub-veille') / 'etat.json'
    secours = Path(os.environ.get('RUNTIME_DIRECTORY') or '/run/rtkc-hub-veille') / 'etat.json'
    if args == ['--essai']:
        return essai(env, noms, chemin, secours)
    if args:
        print(__doc__)
        return 2
    verrou = verrouiller(secours.parent)  # noqa: F841 (tenu jusqu'à la fin)
    etat = lire_etat(secours) or lire_etat(chemin)
    reprendre_reseau(racine, time.monotonic())
    if noms:
        cause = sonder(*adresse(env))
        tour(etat, cause, bool(cause) and maj_en_cours(racine), noms, lambda c, m, r: envoyer(env, c, m, r),
             time.time(), lambda: ecrire_etat(chemin, secours, etat))
    else:
        etat = {k: etat[k] for k in ('vue', 'publie') if k in etat}
    publier(racine, etat, noms, time.time())
    ecrire_etat(chemin, secours, etat)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
