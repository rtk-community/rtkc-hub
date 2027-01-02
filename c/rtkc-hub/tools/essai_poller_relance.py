#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Tâches de fond gardées en marche (src/poller_relance.c, src/poller_vie.h) : hub C et mh-poller
(assainisseurs), base PostgreSQL jetable, faux courriel et faux webhook, sur 127.0.0.1 seulement.

  1. mh-poller tué : relancé aussitôt, un seul à la fois ; alerte critique « hub:poller » en base, par
     courriel et par webhook ; /health et la page Serveur le disent ; l'alerte se referme seule ;
  2. mh-poller figé (SIGSTOP), puis une de ses boucles retenue par un verrou : tué et relancé ;
  3. base de données muette : mh-poller n'y est pour rien, il n'est pas tué ;
  4. back-office tué (kill -9) : son mh-poller finit avec lui, le hub relancé n'en a qu'un ; un
     deuxième mh-poller lancé à la main est refusé ;
  5. sonde du conteneur, telle qu'écrite dans docker-compose.yml : bonne avec un signe de vie récent,
     mauvaise avec un vieux, ou sans ; un vieux signe qui ne peut plus s'écrire ne prouve rien : bonne ;
  6. mh-poller qui s'arrête à chaque lancement : relances de plus en plus espacées, le hub reste en
     marche, et l'alerte part quand même par courriel et par webhook ; la sonde Docker du back-office, en
     défaut pour la même raison, n'en ouvre pas une deuxième ;
  7. signe de vie qui ne s'écrit plus (disque passé en lecture seule) : mh-poller, bien portant, n'est
     pas tué ; alerte « hub:archives », refermée quand le fichier s'écrit de nouveau ; après un arrêt, le
     hub redevient « en marche » et « hub:poller » se referme quand même ;
  8. système de fichiers sans verrous : mh-poller tourne et donne signe de vie ;
  9. arrêts propres, aucun rapport d'assainisseur.

Les durées (120 s sans signe de vie, 600 s de marche…) sont raccourcies dans les binaires d'essai.
  tools/base_jetable.sh python3 -I tools/essai_poller_relance.py [--c …] [--poller …]
"""
import argparse
import email
import email.policy
import http.server
import json
import os
import re
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI.parent / 'banc'))
sys.path.insert(1, str(ICI))
import banc  # noqa: E402
import essai_premier_mdp as socle  # noqa: E402
import essai_rover_ws_limites as rl  # noqa: E402
from essai_arret_base_muette import descendants, vivant  # noqa: E402
from essai_bases_vigie import FauxCaster  # noqa: E402
from essai_journaux_d4 import login, requete  # noqa: E402

verifier, attendre = rl.verifier, rl.attendre
MDP = secrets.token_urlsafe(18)
JETON_AGENT = 'jeton-agent-essai-' + secrets.token_hex(8)
MUET, BOUCLE, STABLE = 15, 20, 12
ESSAI = {'MH_POLLER_ESSAI_MUET_S': str(MUET), 'MH_POLLER_ESSAI_BOUCLE_S': str(BOUCLE),
         'MH_POLLER_ESSAI_STABLE_S': str(STABLE)}
CLE = 'hub:poller'


class Crochet(http.server.ThreadingHTTPServer):
    """Faux webhook : garde les messages reçus."""

    def __init__(self):
        recus = self.recus = []

        class H(http.server.BaseHTTPRequestHandler):
            def do_POST(self):  # noqa: N802
                recus.append(json.loads(self.rfile.read(int(self.headers.get('Content-Length') or 0))))
                self.send_response(200)
                self.send_header('Content-Length', '0')
                self.end_headers()

            def log_message(self, *a):
                pass

        super().__init__(('127.0.0.1', 0), H)
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def dit(self, resolu=False):
        return any('tâches de fond' in m['message'] and m['resolved'] == resolu for m in self.recus)


def est_poller(pid):
    try:
        return vivant(pid) and b'mh-poller' in Path(f'/proc/{pid}/cmdline').read_bytes()
    except OSError:
        return False


def pollers(h):
    """mh-poller vivants lancés par le hub."""
    return [pid for pid in descendants(h.p.pid) if est_poller(pid)]


def sante(h):
    st, js = requete(h.port, 'GET', '/health')
    return js if st == 200 and isinstance(js, dict) else {}


def nouveau(h, ancien, delai):
    """Attend un seul mh-poller, autre que l'ancien ; son numéro, ou 0. Note tout doublon vu."""
    fin, pid = time.monotonic() + delai, 0
    while time.monotonic() < fin and not pid:
        p = pollers(h)
        if len(p) > 1:
            verifier('jamais deux mh-poller à la fois', False, str(p))
        if len(p) == 1 and p[0] != ancien:
            pid = p[0]
        time.sleep(0.05)
    return pid


def signaler(pid, sig):
    """Signal à un processus lancé par cet essai ; jamais 0 ni un négatif, qui viseraient tout un groupe."""
    if pid <= 1:
        raise ValueError(f'numéro de processus refusé : {pid}')
    os.kill(pid, sig)


def tuer(pid):
    if pid and est_poller(pid):
        signaler(pid, signal.SIGKILL)


def compose_sonde():
    """Commande de la sonde du service backoffice (docker-compose.yml), $$ lu comme Docker Compose."""
    t = (ICI.parents[2] / 'docker-compose.yml').read_text()
    bloc = re.search(r'^  backoffice:\n(.*?)^  \w', t, re.M | re.S).group(1)
    m = re.search(r'^    healthcheck:\n      test: (\[.*\])$', bloc, re.M)
    v = json.loads(m.group(1))
    assert v[:3] == ['CMD', 'bash', '-c'] and len(v) == 4, v
    return v[3].replace('$$', '$')


def sonde(h, vie, **k):
    cmd = compose_sonde().replace('/dev/tcp/127.0.0.1/8080', f'/dev/tcp/127.0.0.1/{h.port}')
    return subprocess.run(['bash', '-c', cmd.replace('/var/lib/hub/archive/_jobs/.prive/mh-poller.vie', str(vie))],
                          stderr=subprocess.DEVNULL, cwd='/', **k).returncode


def objet(m):
    return str(email.message_from_bytes(m['data'], policy=email.policy.default)['subject'])


def envois(q, crochet, smtp, debut, quoi):
    verifier(f'{quoi} : alerte critique ouverte',
             attendre(lambda: q(f"SELECT count(*) FROM alerts WHERE key = '{CLE}' AND level = 'critical'"
                                f" AND source = 'hub' AND opened_at >= '{debut}'") == '1', 40))
    verifier(f'{quoi} : alerte reçue par webhook', attendre(crochet.dit, 40))
    verifier(f'{quoi} : courriel reçu par l\'administrateur', attendre(
        lambda: any(m['a'] == ['<admin@exemple.invalid>'] and 'tâches de fond arrêtées' in objet(m) for m in smtp.messages), 40),
        f'{len(smtp.messages)} message(s)')


def marche(args, grappe, racine):
    print('1. mh-poller tué')
    grappe.sql('CREATE DATABASE essai_marche', 'postgres')
    q = lambda s: grappe.sql(s, 'essai_marche')  # noqa: E731
    crochet, smtp = Crochet(), banc.FauxSmtp()
    base_url = os.environ['MH_PUB_DB_URL']
    reglages = {'ADMIN_PASSWORD': MDP, 'MH_POLLER': str(Path(args.poller).resolve()),
                'ALERT_WEBHOOK_URL': f'http://127.0.0.1:{crochet.server_address[1]}/crochet',
                'SMTP_URL': f'smtp://127.0.0.1:{smtp.port}', 'SMTP_FROM': 'Hub <hub@exemple.invalid>', **ESSAI}
    # Une panne du caster déclenche son propre courriel. Fournir un caster en service
    # pour isoler ici la seule panne du collecteur, sans filtrer les messages reçus.
    caster = FauxCaster()
    caster.docs.update(net={}, mem={'heap': 1}, livesources={}, reload={'result': 1})
    reglages['CASTER_ADM_PORT'] = str(caster.port)
    hubs, pid, autre = [], 0, None
    d = racine / 'marche'
    vie = d / 'archive' / '_jobs' / '.prive' / 'mh-poller.vie'
    try:
        h = socle.Hub(Path(args.c).resolve(), base_url, 'essai_marche', d, reglages)
        hubs.append(h)
        verifier('le hub démarre', h.attendre())
        q("UPDATE users SET email = 'admin@exemple.invalid' WHERE username = 'admin'")
        pid = nouveau(h, 0, 20)
        verifier('un mh-poller lancé', pid != 0)
        if not pid:
            return
        verifier('signe de vie écrit', attendre(lambda: vie.is_file() and time.time() - vie.stat().st_mtime < 7, 15))
        verifier('/health : tâches de fond en marche', attendre(lambda: sante(h).get('poller') is True, 15), str(sante(h)))
        verifier('sonde du conteneur : bonne', sonde(h, vie) == 0)
        avant = q('SELECT now()')
        ancien = pid
        t = time.monotonic()
        signaler(ancien, signal.SIGKILL)
        pid = nouveau(h, ancien, 15)
        verifier('mh-poller relancé', pid != 0, f'{time.monotonic() - t:.1f} s')
        if not pid:
            return
        envois(q, crochet, smtp, avant, 'mh-poller tué')
        m = q(f"SELECT message FROM alerts WHERE key = '{CLE}'")
        verifier('le message dit la cause', 'signal 9' in m, m)
        verifier('/health : de nouveau en marche', attendre(lambda: sante(h) == {**sante(h), 'poller': True, 'status': 'ok'}, 15))
        st, js = login(h.port, 'admin', MDP, None)
        jeton = js['token'] if st == 200 else ''
        st, js = requete(h.port, 'GET', '/api/v1/alerts?codes=true', jeton=jeton)
        codes = [(x.get('msg_code'), x.get('params')) for x in js or [] if x.get('key') == CLE]
        verifier('alerte traduite dans Vigie, cause comprise',
                 codes == [('hub.taches_arretees', [{'msg_code': 'hub.taches_memoire', 'params': ['9']}, '10'])], str(codes))
        st, js = requete(h.port, 'GET', '/api/v1/host?detail=c', jeton=jeton)
        f = (js or {}).get('background_tasks') or {}
        verifier('page Serveur : état, signe de vie daté, arrêts comptés',
                 f.get('ok') is True and f.get('stops') == 1 and re.fullmatch(r'\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ', f.get('last_sign_at') or '') is not None, str(f))
        st, js = requete(h.port, 'GET', '/api/v1/host', jeton=jeton)
        verifier('GET /host sans detail inchangé', st == 200 and 'background_tasks' not in js)
        verifier('l\'alerte se referme seule', attendre(
            lambda: q(f"SELECT count(*) FROM alerts WHERE key = '{CLE}' AND resolved_at IS NULL") == '0', STABLE + 40))
        verifier('fin de l\'alerte reçue par webhook', attendre(lambda: crochet.dit(True), 40))
        verifier('le collecteur a interrogé le caster simulé sans signaler de panne',
                 'net' in caster.vus and q("SELECT count(*) FROM alerts WHERE key = 'caster:down'") == '0',
                 str(caster.vus))
        verifier('fin de l\'alerte : pas de courriel, comme le disent les manuels', len(smtp.messages) == 1,
                 f'{len(smtp.messages)} message(s)')

        print('2. mh-poller figé, puis une boucle retenue')
        ancien = pid
        signaler(ancien, signal.SIGSTOP)
        verifier('/health : tâches de fond bloquées', attendre(
            lambda: (lambda s: s.get('poller') is False and s.get('status') == 'degraded')(sante(h)), MUET + 30, 0.05))
        pid = nouveau(h, ancien, 20)
        verifier('mh-poller figé : tué et relancé', pid != 0 and not vivant(ancien))
        if not pid:
            return
        ancien = pid
        attendre(lambda: sante(h).get('poller') is True, 15)
        verrou = subprocess.Popen([*socle_psql(grappe.port), '-d', 'essai_marche', '-c',
                                   'BEGIN; LOCK TABLE station_invitations; SELECT pg_sleep(300)'],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        autre = verrou
        pid = nouveau(h, ancien, BOUCLE + MUET + 40)
        verifier('boucle retenue : mh-poller tué et relancé', pid != 0 and not vivant(ancien))
        if not pid:
            return
        verifier('la boucle est nommée au journal', 'boucle « appairages » bloquée' in h.texte())
        q("SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE query LIKE '%LOCK TABLE station_invitations%'"
          " AND pid <> pg_backend_pid()")
        verrou.wait(timeout=20)
        autre = None
        if not vivant(pid):
            nouveau(h, pid, 20)

        print('3. base de données muette')
        attendre(lambda: sante(h).get('poller') is True, 15)
        fige = pollers(h)
        verifier('un mh-poller en marche', len(fige) == 1)
        if not fige:
            return
        grappe.suspendre()
        try:
            dit = attendre(lambda: 'laissé en marche' in h.texte(), BOUCLE + MUET + 60)
            verifier('dit au journal, sans tuer', dit, '' if dit else h.texte()[-1500:])
        finally:
            grappe.reprendre()
        verifier('le même mh-poller continue', pollers(h) == fige, f'{fige} puis {pollers(h)}')
        verifier('/health : en marche au retour de la base', attendre(lambda: sante(h).get('poller') is True, 40))

        print('4. back-office tué')
        pid = (pollers(h) or [0])[0]
        if not pid:
            return
        h.p.kill()
        h.p.wait(timeout=10)
        verifier('son mh-poller finit avec lui', attendre(lambda: not vivant(pid), 5))
        tuer(pid)
        h2 = socle.Hub(Path(args.c).resolve(), base_url, 'essai_marche', d, reglages)
        hubs.append(h2)
        verifier('le hub relancé démarre', h2.attendre())
        pid = nouveau(h2, 0, 20)
        verifier('un seul mh-poller', pid != 0 and pollers(h2) == [pid])
        attendre(lambda: sante(h2).get('poller') is True, 20)
        r = subprocess.run([reglages['MH_POLLER']], env=h2.env_hubctl, cwd=d, capture_output=True, timeout=60)
        verifier('un deuxième mh-poller est refusé', r.returncode == 1 and 'un autre mh-poller tourne déjà' in r.stderr.decode(errors='replace') + r.stdout.decode(errors='replace'), f'code {r.returncode}')
        verifier('le premier continue', pollers(h2) == [pid])

        print('5. sonde du conteneur')
        vieux = racine / 'vieux.vie'
        vieux.write_text('')
        verifier('signe de vie récent : bonne', sonde(h2, vieux) == 0)
        os.utime(vieux, (time.time() - 600, time.time() - 600))
        verifier('signe de vie de 10 min : mauvaise', sonde(h2, vieux) != 0)
        verifier('sans signe de vie : mauvaise', sonde(h2, racine / 'absent.vie') != 0)
        # Lecture seule pour le compte de la sonde (root passe outre les droits : autre compte).
        compte = {'user': 65534, 'group': 65534, 'extra_groups': []} if os.geteuid() == 0 else {}
        racine.chmod(0o711)
        vieux.chmod(0o444)
        verifier('vieux signe de vie qui ne s\'écrit plus : bonne', sonde(h2, vieux, **compte) == 0)
        verifier('aucun dossier pour l\'écrire : bonne', sonde(h2, racine / 'nulle-part' / 'x.vie') == 0)
        rc = h2.arreter()
        verifier('arrêt propre, mh-poller compris', rc == 0 and not vivant(pid) and 'mh-poller : arrêt terminé' in h2.texte(), f'code {rc}')
    finally:
        grappe.reprendre()
        if autre:
            autre.kill()
        for x in hubs:
            restes = pollers(x)
            for p in restes:
                signaler(p, signal.SIGCONT)  # figé par cet essai : il doit pouvoir finir
            x.arreter()
            for p in restes:
                tuer(p)
        for i, x in enumerate(hubs):
            socle_journal(x, f'marche {i + 1}')
        caster.arreter()
        caster.srv.server_close()
        crochet.shutdown()


def boucle(args, grappe, racine):
    print('6. mh-poller qui s\'arrête à chaque lancement')
    grappe.sql('CREATE DATABASE essai_boucle', 'postgres')
    q = lambda s: grappe.sql(s, 'essai_boucle')  # noqa: E731
    crochet, smtp = Crochet(), banc.FauxSmtp()
    d = racine / 'boucle'
    d.mkdir()
    heures = d / 'lancements'
    faux = d / 'mh-poller-casse'
    faux.write_text(f'#!/bin/sh\ndate +%s.%N >> {heures}\nexit 3\n')
    faux.chmod(0o755)
    h = socle.Hub(Path(args.c).resolve(), os.environ['MH_PUB_DB_URL'], 'essai_boucle', d,
                  {'ADMIN_PASSWORD': MDP, 'MH_POLLER': str(faux), 'SMTP_FROM': 'Hub <hub@exemple.invalid>',
                   'SMTP_URL': f'smtp://127.0.0.1:{smtp.port}', 'HOST_AGENT_TOKEN': JETON_AGENT,
                   'ALERT_WEBHOOK_URL': f'http://127.0.0.1:{crochet.server_address[1]}/crochet', **ESSAI})
    try:
        verifier('le hub démarre', h.attendre())
        # Adresse enregistrée après les premiers arrêts : l'alerte repart, relevée après sa fermeture.
        q("UPDATE users SET email = 'admin@exemple.invalid' WHERE username = 'admin'")
        q(f"UPDATE alerts SET resolved_at = now() WHERE key = '{CLE}'")
        avant = q('SELECT now()')
        attendre(lambda: heures.exists() and len(heures.read_text().split()) >= 6, 60)
        v = [float(x) for x in heures.read_text().split()] if heures.exists() else []
        ecarts = [b - a for a, b in zip(v, v[1:])]
        verifier('relances de plus en plus espacées (1, 2, 4, 8, 16 s)', len(ecarts) >= 5
                 and all(e >= 2 ** i - 0.1 for i, e in enumerate(ecarts)), ' '.join(f'{e:.1f}' for e in ecarts))
        envois(q, crochet, smtp, avant, 'mh-poller en panne')
        # La sonde Docker du back-office passe en défaut pour la même panne : déjà dite, avec sa cause.
        st, _ = requete(h.port, 'POST', '/api/v1/host/report', entetes={'X-Host-Token': JETON_AGENT}, corps={
            'data': {'containers': [{'service': s, 'state': 'running', 'health': 'unhealthy', 'status': 'Up 3 hours (unhealthy)'}
                                    for s in ('backoffice', 'caster')]}})
        v = q("SELECT string_agg(key, ' ' ORDER BY key) FROM alerts WHERE key LIKE 'host:container:%'")
        verifier('sonde du back-office en défaut : pas de deuxième alerte ; celle du caster, si',
                 st == 200 and v == 'host:container:caster', f'{st} {v}')
        s = sante(h)
        verifier('/health : répond, dit la panne', s.get('poller') is False and s.get('status') == 'degraded', str(s))
        verifier('le hub ne s\'est pas arrêté', h.p.poll() is None)
        # Arrêt pendant l'attente d'une relance, pas pendant la seconde où le faux programme finit.
        attendre(lambda: 3 < time.time() - float(heures.read_text().split()[-1]) < 20, 60)
        t = time.monotonic()
        rc = h.arreter()
        verifier('arrêt propre et rapide', rc == 0 and time.monotonic() - t < 15, f'code {rc}')
        verifier('plus aucun lancement ensuite', (n := len(heures.read_text().split()) if heures.exists() else 0) > 0
                 and (time.sleep(3) or len(heures.read_text().split())) == n)
    finally:
        h.arreter()
        socle_journal(h, 'boucle')
        crochet.shutdown()


def refuse(args, grappe, racine):
    print('7. signe de vie qui ne s\'écrit plus')
    grappe.sql('CREATE DATABASE essai_refuse', 'postgres')
    q = lambda s: grappe.sql(s, 'essai_refuse')  # noqa: E731
    ouverte = lambda cle: q(f"SELECT count(*) FROM alerts WHERE key = '{cle}' AND resolved_at IS NULL") == '1'  # noqa: E731
    d = racine / 'refuse'
    vie = d / 'archive' / '_jobs' / '.prive' / 'mh-poller.vie'
    cote = vie.with_suffix('.cote')
    poller = str(Path(args.poller).resolve())
    h = socle.Hub(Path(args.c).resolve(), os.environ['MH_PUB_DB_URL'], 'essai_refuse', d,
                  {'ADMIN_PASSWORD': MDP, 'MH_POLLER': poller, **ESSAI})
    pid = 0
    try:
        verifier('le hub démarre', h.attendre())
        pid = nouveau(h, 0, 20)
        verifier('en marche', attendre(lambda: vie.is_file() and sante(h).get('poller') is True, 20))
        # Un dossier à la place du fichier : comme sur un disque passé en lecture seule, sa date ne bouge
        # plus et il ne s'ouvre plus en écriture. Sans droit particulier, donc aussi dans la CI.
        vie.rename(cote)
        vie.mkdir()
        dit = attendre(lambda: 'signe de vie de mh-poller impossible à écrire' in h.texte(), MUET + 30)
        verifier('dit au journal, mh-poller laissé en marche', dit and pollers(h) == [pid], f'{pid} puis {pollers(h)}')
        verifier('alerte « hub:archives » ouverte', attendre(lambda: ouverte('hub:archives'), 40))
        verifier('/health : tâches de fond en marche', sante(h).get('poller') is True, str(sante(h)))
        time.sleep(MUET + 5)
        verifier('toujours le même mh-poller, « hub:poller » jamais ouverte', pollers(h) == [pid]
                 and q(f"SELECT count(*) FROM alerts WHERE key = '{CLE}'") == '0', f'{pid} puis {pollers(h)}')
        st, js = login(h.port, 'admin', MDP, None)
        st, js = requete(h.port, 'GET', '/api/v1/alerts?codes=true', jeton=js['token'] if st == 200 else '')
        codes = [(x.get('msg_code'), x.get('params')) for x in js or [] if x.get('key') == 'hub:archives']
        verifier('alerte traduite dans Vigie', codes == [('hub.archives_fermees', [])], str(codes))

        ancien = pid
        tuer(ancien)
        pid = nouveau(h, ancien, 15)
        verifier('mh-poller tué : relancé, sans signe de vie possible', pid != 0)
        verifier('alerte « hub:poller » ouverte', attendre(lambda: ouverte(CLE), 40))
        verifier('/health : en marche, faute de pouvoir en juger', attendre(lambda: sante(h).get('poller') is True, MUET + 20))
        verifier('« hub:poller » se referme', attendre(lambda: not ouverte(CLE), STABLE + 40))
        verifier('le relancé n\'est pas tué non plus', pollers(h) == [pid], f'{pid} puis {pollers(h)}')

        vie.rmdir()
        cote.rename(vie)
        verifier('fichier rendu : signe de vie de nouveau écrit', attendre(lambda: time.time() - vie.stat().st_mtime < 7, 20))
        verifier('« hub:archives » se referme', attendre(lambda: not ouverte('hub:archives'), 60))
        verifier('mh-poller n\'a pas été relancé pour cela', pollers(h) == [pid], f'{pid} puis {pollers(h)}')
        vie.unlink()
        verifier('fichier effacé : recréé', attendre(vie.is_file, 20) and pollers(h) == [pid])
        rc = h.arreter()
        verifier('arrêt propre', rc == 0, f'code {rc}')

        print('8. système de fichiers sans verrous')
        env = {**h.env_hubctl, 'LD_PRELOAD': str(Path(args.verrou).resolve()), 'MH_RUN_DIR': str(d / 'sans-verrous'),
               'ASAN_OPTIONS': h.env_hubctl['ASAN_OPTIONS'] + ':verify_asan_link_order=0'}
        vie = d / 'sans-verrous' / 'mh-poller.vie'
        journal = d / 'sans-verrous.log'
        with journal.open('wb') as f:
            p = subprocess.Popen([poller], env=env, cwd=d, stdout=f, stderr=subprocess.STDOUT)
        try:
            verifier('dit au journal, sans parler d\'un autre mh-poller', attendre(
                lambda: 'refusé par le système de fichiers' in journal.read_text(), 20)
                and 'un autre mh-poller' not in journal.read_text(), journal.read_text()[-600:])
            time.sleep(12)
            verifier('mh-poller tourne et donne signe de vie', p.poll() is None and vie.is_file()
                     and time.time() - vie.stat().st_mtime < 7, f'code {p.poll()}')
        finally:
            if p.poll() is None:
                p.terminate()
            verifier('arrêt propre sans verrou', p.wait(timeout=40) == 0, f'code {p.returncode}')
        verifier('aucun rapport d\'assainisseur', not re.search('AddressSanitizer|runtime error|LeakSanitizer', journal.read_text()))
    finally:
        h.arreter()
        tuer(pid)
        socle_journal(h, 'refuse')


def socle_psql(port):
    return ['psql', '-h', '127.0.0.1', '-p', str(port), '-U', 'postgres', '-qAt']


def socle_journal(h, nom):
    t = h.texte()
    m = re.search(r'ERROR: AddressSanitizer|runtime error|LeakSanitizer', t)
    verifier(f'journal sans rapport d\'assainisseur ({nom})', not m, t[m.start():m.start() + 2000] if m else '')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    ap.add_argument('--poller', default=str(ICI.parent / 'build' / 'mh-poller-san'))
    ap.add_argument('--verrou', default=str(ICI.parent / 'build' / 'verrou-refuse.so'))
    args = ap.parse_args()
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', os.environ.get('MH_PUB_DB_URL', ''))
    if not m:
        sys.exit('essai_poller_relance : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    grappe = rl.Grappe(int(m.group(1)))
    racine = Path(tempfile.mkdtemp(prefix='essai-poller-relance.'))
    try:
        marche(args, grappe, racine)
        boucle(args, grappe, racine)
        refuse(args, grappe, racine)
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_poller_relance : {len(rl.echecs)} échec(s)')
    sys.exit(1 if rl.echecs else 0)


if __name__ == '__main__':
    main()
