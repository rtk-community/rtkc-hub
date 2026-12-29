#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Sauvegardes seulement sur ce serveur : alerte « host:backup:offsite » de bout en bout.

Le vrai script de l'hôte (deploy/host/rtkc-hub-backup.sh) tourne sur un dossier d'installation
factice ; son état (data/host/backup.json) est remis au hub C dans l'inventaire d'un relevé de
l'agent (POST /api/v1/host/report), comme le fait mh-host. Le « dépôt distant » est un faux rclone
qui copie dans un dossier local : rien ne sort de la machine. Hub C seul, base jetable, 127.0.0.1.

Vérifie :
  - un relevé dont l'inventaire ne dit rien de la sauvegarde ne lève rien ;
  - sauvegarde chiffrée non configurée : alerte avertissement, source « serveur », message en
    français qui dit quoi faire, visible dans GET /api/v1/alerts (page Alertes de Vigie) ;
  - configurée, archive sur ce serveur seulement : l'alerte reste ouverte, le script prévient ;
  - dépôt distant réglé, envoi réussi : offsite_at_utc écrit, alerte fermée ;
  - envoi en échec la nuit suivante : la date de la dernière copie hors machine est gardée, pas
    d'alerte tant qu'elle est dans le seuil ;
  - dernière copie hors machine plus vieille que le seuil réglé (BACKUP_OFFSITE_MAX_HOURS) : alerte
    de nouveau, avec la date ; seuil faux refusé par le script (défaut 72 h dans l'état) ;
  - BACKUP_DIR déclaré sur une autre machine (BACKUP_DIR_OFFSITE=1) mais resté sur le disque du
    serveur (partage non monté) : échec dit dans l'état, la page Serveur et l'alerte, archive gardée
    sur place ; partage monté (faux findmnt : un essai ne peut pas monter de partage) : vaut copie
    hors machine ;
  - ni message, ni état, ni journal ne contiennent de secret.

  tools/base_jetable.sh python3 -I tools/essai_sauvegarde_hors_machine.py [--c build/mh-backoffice-san]
"""
import argparse
import datetime
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

ICI = Path(__file__).resolve().parent
DEPOT = ICI.parent.parent.parent
sys.path.insert(0, str(ICI.parent / 'banc'))
import banc  # noqa: E402

CLE = 'host:backup:offsite'
echecs = []
passes = 0
JETON = 'jeton-agent-essai-' + secrets.token_hex(8)


def verifier(nom, ok, detail=''):
    global passes
    print(f"  {'ok   ' if ok else 'ÉCHEC'} {nom}" + (f' : {detail}' if detail and not ok else ''))
    if ok:
        passes += 1
    else:
        echecs.append(nom)


def appel(port, methode, chemin, jeton=None, corps=None, tetes=None):
    t = {'Content-Type': 'application/json'} if corps is not None else {}
    if jeton:
        t['Authorization'] = f'Bearer {jeton}'
    t.update(tetes or {})
    req = urllib.request.Request(f'http://127.0.0.1:{port}{chemin}', method=methode, headers=t,
                                 data=None if corps is None else json.dumps(corps).encode())
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            brut, statut = r.read(), r.status
    except urllib.error.HTTPError as e:
        brut, statut = e.read(), e.code
    try:
        return statut, json.loads(brut)
    except ValueError:
        return statut, None


def releve(port, inventaire, conteneurs=None):
    corps = {'cpu_pct': 5.0, 'data': {'containers': conteneurs} if conteneurs else {}, 'demande_v': 1}
    if inventaire is not None:
        corps['inventory'] = inventaire
    s, _ = appel(port, 'POST', '/api/v1/host/report', corps=corps, tetes={'X-Host-Token': JETON})
    return s


def alerte(port, admin, cle=CLE):
    """L'alerte ouverte de cette clé (ou None), et la dernière résolue (ou None)."""
    _, ouvertes = appel(port, 'GET', '/api/v1/alerts?open=true&codes=true', admin)
    _, fermees = appel(port, 'GET', '/api/v1/alerts?open=false', admin)
    o = [a for a in ouvertes or [] if a.get('key') == cle]
    f = [a for a in fermees or [] if a.get('key') == cle and a.get('resolved_at')]
    return (o[0] if o else None), (f[0] if f else None), len(f)


class Installation:
    """Dossier d'hôte factice et passages du vrai rtkc-hub-backup.sh (copie de la base factice,
    faux rclone local)."""

    def __init__(self, racine):
        self.dir = racine / 'installation'
        (self.dir / 'data' / 'backup').mkdir(parents=True)
        (self.dir / 'backups').mkdir()
        # Témoin tiré au hasard, écrit dans le .env factice : l'essai vérifie qu'il ne
        # ressort jamais en clair (journaux, état). Ce n'est le mot de passe d'aucune base.
        self.temoin_env = 'temoin-' + secrets.token_hex(12)
        (self.dir / '.env').write_text(f'DB_PASSWORD={self.temoin_env}\n')
        (self.dir / '.env').chmod(0o600)
        self.depot = racine / 'depot-distant'
        self.depot.mkdir()
        self.rclone = racine / 'bin' / 'rclone'
        self.rclone.parent.mkdir()
        self.rclone_ok(True)
        cle = racine / 'proprietaire' / 'cle.txt'
        cle.parent.mkdir()
        subprocess.run(['age-keygen', '-o', str(cle)], check=True, capture_output=True, timeout=60)
        self.publique = re.search(r'age1[0-9a-z]+', cle.read_text()).group(0)

    def rclone_ok(self, ok):
        # Faux rclone : « essai:depot » est le dossier local self.depot ; en panne, tout échoue.
        corps = f'''#!/bin/bash
[ "{1 if ok else 0}" = 1 ] || {{ echo "dépôt injoignable" >&2; exit 1; }}
chemin() {{ echo "{self.depot}/${{1#essai:depot}}"; }}
case "$1" in
  copyto) cp "$2" "$(chemin "$3")" ;;
  lsf) ls -1 "$(chemin "${{@: -1}}")" ;;
  deletefile) rm -f "$(chemin "$2")" ;;
  *) exit 2 ;;
esac
'''
        self.rclone.write_text(corps)
        self.rclone.chmod(0o755)

    def regler(self, recipients=True, **conf):
        r = self.dir / 'data' / 'backup' / 'recipients.txt'
        if recipients:
            r.write_text(self.publique + '\n')
        elif r.exists():
            r.unlink()
        (self.dir / 'data' / 'backup' / 'backup.conf').write_text(''.join(f'{k}={v}\n' for k, v in conf.items()))

    def monter(self, dossier):
        # Faux findmnt : « dossier » est un partage NFS, tout le reste est lu par le vrai.
        f = self.rclone.parent / 'findmnt'
        f.write_text(f'''#!/bin/bash
case "${{@: -1}}" in
  "{dossier}"|"{dossier}"/*) case "$*" in *SOURCE*) echo nas:/copies ;; *FSTYPE*) echo nfs4 ;; *) echo "{dossier}" ;; esac ;;
  *) exec {shutil.which('findmnt')} "$@" ;;
esac
''')
        f.chmod(0o755)

    def sauvegarder(self):
        p = subprocess.run(['bash', str(DEPOT / 'deploy' / 'host' / 'rtkc-hub-backup.sh')], cwd=self.dir,
                           capture_output=True, timeout=120,
                           env=dict(os.environ, HUB_DIR=str(self.dir), HUB_RCLONE=str(self.rclone),
                                    PATH=f"{self.rclone.parent}:{os.environ['PATH']}",
                                    HUB_PG_DUMP='echo SELECT 1;'))
        return p.returncode, (p.stdout + p.stderr).decode(errors='replace')

    def etat(self):
        return json.loads((self.dir / 'data' / 'host' / 'backup.json').read_text())

    def archives(self):
        """Archives gardées sur le serveur (nom, inode) : le nom est à la seconde près, une passe faite
        dans la même seconde que la précédente remplace donc son fichier au lieu d'en ajouter un."""
        return {(f.name, f.stat().st_ino) for f in (self.dir / 'backups' / 'chiffrees').glob('*.age')}

    def vieillir(self, heures):
        """Recule la dernière copie hors machine gardée dans l'état (le temps passe)."""
        e = self.etat()
        e['offsite_at_utc'] = (datetime.datetime.now(datetime.timezone.utc)
                               - datetime.timedelta(hours=heures)).strftime('%Y-%m-%dT%H:%M:%SZ')
        (self.dir / 'data' / 'host' / 'backup.json').write_text(json.dumps(e))
        return e['offsite_at_utc']


def essais(args, st, racine):
    port = banc.port_libre()
    env = banc.env_hub(st, 'essai', port, racine)
    env['HOST_AGENT_TOKEN'] = JETON
    hub = banc.Hub('c-hors-machine', Path(args.c).resolve(), env, port, racine)
    inst = Installation(racine)
    secrets_vus = [st['admin_password'], JETON, inst.temoin_env]
    messages = []
    try:
        hub.attendre(120)
        _, v = appel(port, 'POST', '/api/v1/auth/login', corps={'username': 'admin', 'password': st['admin_password']})
        admin = v['token']

        print('Copie de nuit de la base : la sonde de son conteneur')
        cle = 'host:container:backup'
        nuit = {'service': 'backup', 'state': 'running', 'health': 'healthy', 'status': 'Up 3 days (healthy)'}
        releve(port, None, [nuit])
        verifier('copie saine : aucune alerte', alerte(port, admin, cle)[0] is None)
        releve(port, None, [dict(nuit, health='unhealthy', status='Up 3 days (unhealthy)')])
        o, _, _ = alerte(port, admin, cle)
        verifier('copie en échec ou absente : alerte critique, cause à lire',
                 o is not None and o.get('level') == 'critical' and '26 h' in o.get('message', '')
                 and 'docker compose logs backup' in o['message'] and 'hub-backup maintenant' in o['message'],
                 json.dumps(o, ensure_ascii=False))
        verifier('traduite dans Vigie', (o or {}).get('msg_code') == 'hub.copie_nuit', json.dumps(o))
        releve(port, None, [nuit])
        o, f, _ = alerte(port, admin, cle)
        verifier('copie de nouveau faite : alerte refermée', o is None and f is not None)
        releve(port, None, [dict(nuit, state='exited', status='Exited (1) 2 hours ago')])
        o, _, _ = alerte(port, admin, cle)
        verifier('conteneur arrêté : dit comme les autres', 'Exited (1)' in (o or {}).get('message', ''), json.dumps(o))
        releve(port, None, [nuit])

        print('Sonde du back-office en défaut, tâches de fond en marche')
        hub_mal = {'service': 'backoffice', 'state': 'running', 'health': 'unhealthy', 'status': 'Up 3 hours (unhealthy)'}
        releve(port, None, [hub_mal])
        o, _, _ = alerte(port, admin, 'host:container:backoffice')
        verifier('alerte ouverte', o is not None and o.get('level') == 'critical', json.dumps(o))
        releve(port, None, [dict(hub_mal, health='healthy')])

        print("Inventaire sans état de sauvegarde (ancien agent) : rien")
        verifier('relevé sans inventaire : 200', releve(port, None) == 200)
        verifier('relevé, inventaire sans « backup » : 200', releve(port, {'hostname': 'essai'}) == 200)
        o, f, _ = alerte(port, admin)
        verifier('aucune alerte hors machine', o is None and f is None, json.dumps(o))

        print('Sauvegarde chiffrée non configurée')
        inst.regler(recipients=False)
        rc, sortie = inst.sauvegarder()
        verifier('script : « non configurée », code 0', rc == 0 and 'non configurée' in sortie, sortie[-300:])
        e = inst.etat()
        verifier('état : configured false, offsite_configured false, seuil 72 h',
                 e.get('configured') is False and e.get('offsite_configured') is False
                 and e.get('offsite_at_utc') is None and e.get('offsite_max_hours') == 72, json.dumps(e))
        releve(port, {'backup': e})
        o, _, _ = alerte(port, admin)
        verifier('alerte ouverte : avertissement, source « serveur »', o is not None and o.get('level') == 'warning'
                 and o.get('source') == 'serveur' and o.get('mountpoint') is None, json.dumps(o, ensure_ascii=False))
        m = (o or {}).get('message', '')
        messages.append(m)
        verifier('message en français : risque et quoi faire', 'n\'existent que sur ce serveur' in m
                 and 'Que faire' in m and 'recipients.txt' in m and 'BACKUP_REMOTE' in m, m)
        releve(port, {'backup': e})
        _, v = appel(port, 'GET', '/api/v1/alerts?open=true', admin)
        verifier('une seule alerte ouverte malgré deux relevés', len([a for a in v if a['key'] == CLE]) == 1)

        print('Configurée, archive sur ce serveur seulement')
        inst.regler(BACKUP_KEEP=3)
        rc, sortie = inst.sauvegarder()
        e = inst.etat()
        verifier('script : réussi, prévient qu\'aucune copie ne sort du serveur',
                 rc == 0 and 'aucune copie hors de ce serveur' in sortie and e.get('ok') is True
                 and e.get('offsite_configured') is False and e.get('offsite_at_utc') is None, sortie[-300:])
        releve(port, {'backup': e})
        o, f, _ = alerte(port, admin)
        verifier('alerte toujours ouverte', o is not None and f is None)

        print('Dépôt distant réglé (faux rclone local), envoi réussi')
        inst.regler(BACKUP_REMOTE='essai:depot', BACKUP_KEEP=3)
        rc, sortie = inst.sauvegarder()
        e = inst.etat()
        verifier('script : envoyé, offsite_at_utc écrit', rc == 0 and e.get('remote') is True
                 and e.get('offsite_configured') is True and e.get('offsite_at_utc') == e.get('at_utc')
                 and len(list(inst.depot.iterdir())) >= 1, sortie[-300:] + json.dumps(e))
        envoi = e.get('offsite_at_utc')
        releve(port, {'backup': e})
        o, f, n = alerte(port, admin)
        verifier('alerte fermée (résolue)', o is None and f is not None and n == 1, json.dumps(o))
        _, h = appel(port, 'GET', '/api/v1/host', admin)
        verifier('état visible dans GET /api/v1/host (Vigie › Serveur)',
                 ((h or {}).get('state') or {}).get('inventory', {}).get('backup', {}).get('offsite_at_utc') == envoi)

        print("Nuit suivante : dépôt injoignable")
        inst.rclone_ok(False)
        rc, sortie = inst.sauvegarder()
        e = inst.etat()
        verifier('script : échec, date de la dernière copie hors machine gardée',
                 rc != 0 and e.get('ok') is False and e.get('offsite_at_utc') == envoi, json.dumps(e))
        releve(port, {'backup': e})
        o, _, _ = alerte(port, admin)
        verifier('pas d\'alerte hors machine tant que la copie est dans le seuil', o is None, json.dumps(o))

        print('Seuil réglé à 24 h, dernière copie hors machine vieille de 30 h')
        inst.regler(BACKUP_REMOTE='essai:depot', BACKUP_KEEP=3, BACKUP_OFFSITE_MAX_HOURS=24)
        vieille = inst.vieillir(30)
        rc, sortie = inst.sauvegarder()
        e = inst.etat()
        verifier('état : seuil 24 h, date gardée', e.get('offsite_max_hours') == 24 and e.get('offsite_at_utc') == vieille,
                 json.dumps(e))
        releve(port, {'backup': e})
        o, _, _ = alerte(port, admin)
        m = (o or {}).get('message', '')
        messages.append(m)
        jour = datetime.datetime.strptime(vieille, '%Y-%m-%dT%H:%M:%SZ').strftime('%d/%m/%Y %H:%M UTC')
        verifier('alerte rouverte : date de la dernière copie, seuil, quoi faire',
                 o is not None and jour in m and 'plus de 24 h' in m and 'journalctl -u rtkc-hub-backup' in m, m)

        print('Dépôt revenu : alerte fermée de nouveau')
        inst.rclone_ok(True)
        rc, sortie = inst.sauvegarder()
        releve(port, {'backup': inst.etat()})
        o, _, n = alerte(port, admin)
        verifier('fermée, deux alertes résolues dans l\'historique', rc == 0 and o is None and n == 2, sortie[-200:])

        print('Seuil faux')
        inst.regler(BACKUP_REMOTE='essai:depot', BACKUP_OFFSITE_MAX_HOURS='trois')
        rc, sortie = inst.sauvegarder()
        e = inst.etat()
        verifier('script : refusé avec la raison, seuil 72 h dans l\'état',
                 rc != 0 and 'BACKUP_OFFSITE_MAX_HOURS' in sortie and e.get('offsite_max_hours') == 72, sortie[-300:])
        inst.regler(BACKUP_REMOTE='essai:depot', BACKUP_OFFSITE_MAX_HOURS=0)
        rc, sortie = inst.sauvegarder()
        verifier('script : 0 heure refusé', rc != 0 and '1 à 8760' in sortie, sortie[-300:])

        print('Copie sur le disque d\'une autre machine (BACKUP_DIR_OFFSITE=1), sans dépôt')
        partage = racine / 'partage-autre-machine'
        partage.mkdir()
        inst.regler(BACKUP_DIR=str(partage), BACKUP_DIR_OFFSITE=1)
        vieille = inst.vieillir(500)
        locales = inst.archives()
        rc, sortie = inst.sauvegarder()
        e = inst.etat()
        verifier('partage non monté : échec, date de la dernière copie hors machine inchangée',
                 rc != 0 and e.get('ok') is False and e.get('offsite_at_utc') == vieille
                 and 'non monté' in (e.get('error') or ''), sortie[-300:] + json.dumps(e))
        verifier('partage non monté : rien sous le point de montage, archive gardée sur le serveur',
                 not list(partage.iterdir())
                 and len(inst.archives() - locales) == 1, f'{locales} -> {inst.archives()}')
        releve(port, {'backup': e})
        o, _, _ = alerte(port, admin)
        verifier('partage non monté : alerte ouverte', o is not None and 'machine monté' in o.get('message', ''),
                 json.dumps(o, ensure_ascii=False))
        _, h = appel(port, 'GET', '/api/v1/host', admin)
        verifier('partage non monté : raison visible dans la page Serveur',
                 any(x.get('level') == 'crit' and 'BACKUP_DIR_OFFSITE=1' in x.get('detail', '')
                     for x in (h or {}).get('suggestions', [])),
                 json.dumps((h or {}).get('suggestions'), ensure_ascii=False))
        inst.monter(partage)
        rc, sortie = inst.sauvegarder()
        e = inst.etat()
        verifier('script : réussi, copie hors machine datée de cette passe',
                 rc == 0 and e.get('remote') is False and e.get('offsite_configured') is True
                 and e.get('offsite_at_utc') == e.get('at_utc') and 'aucune copie hors' not in sortie,
                 sortie[-300:] + json.dumps(e))
        releve(port, {'backup': e})
        o, _, _ = alerte(port, admin)
        verifier('pas d\'alerte', o is None, json.dumps(o))

        print('Le script n\'a jamais tourné (état absent : null dans l\'inventaire)')
        releve(port, {'backup': None})
        o, _, _ = alerte(port, admin)
        m = (o or {}).get('message', '')
        messages.append(m)
        verifier('alerte : « jamais tourné », installer le minuteur', o is not None and 'jamais tourné' in m
                 and 'rtkc-hub-backup.timer' in m, m)
        verifier('un relevé sans inventaire ne la ferme pas', releve(port, None) == 200 and alerte(port, admin)[0] is not None)
    finally:
        rc = hub.arreter()
    verifier('arrêt propre', rc == 0, f'code {rc}')
    journal = (racine / 'c-hors-machine.log').read_text(errors='replace')
    verifier('journal : alerte levée puis résolue', f'[alerte warning] serveur - : ' in journal
             and f'[alerte résolue] {CLE}' in journal)
    verifier('journal sans rapport d\'assainisseur', 'ERROR: AddressSanitizer' not in journal
             and 'runtime error' not in journal and 'LeakSanitizer' not in journal)
    vus = [x for x in secrets_vus if x in journal or any(x in m for m in messages)
           or x in json.dumps(inst.etat())]
    verifier('ni journal, ni message, ni état ne contiennent de secret', not vus, f'{len(vus)} secret(s)')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', default=str(ICI.parent / 'build' / 'mh-backoffice-san'))
    args = ap.parse_args()
    url = os.environ.get('MH_PUB_DB_URL', '')
    m = re.match(r'postgres://postgres@127\.0\.0\.1:(\d+)/postgres', url)
    if not m:
        sys.exit('essai_sauvegarde_hors_machine : à lancer par tools/base_jetable.sh (MH_PUB_DB_URL absent)')
    for outil in ('age', 'age-keygen', 'gzip', 'tar', 'python3', 'findmnt', 'lsblk'):
        if not shutil.which(outil):
            sys.exit(f'essai_sauvegarde_hors_machine : outil absent : {outil}')
    pg_port = int(m.group(1))
    racine = Path(tempfile.mkdtemp(prefix='essai-hors-machine.'))
    st = {'pg_port': pg_port, 'port_ferme': banc.port_libre(), 'hub_db_password': 'sans-objet',
          'jwt_secret': secrets.token_urlsafe(48), 'admin_password': secrets.token_urlsafe(18),
          'mapi_password': secrets.token_urlsafe(18)}
    subprocess.run(['psql', '-X', '-q', '-h', '127.0.0.1', '-p', str(pg_port), '-U', 'postgres', '-d', 'postgres',
                    '-v', 'ON_ERROR_STOP=1', '-c', 'CREATE ROLE hub LOGIN', '-c', 'CREATE DATABASE essai OWNER hub'],
                   check=True, timeout=60)
    code = 1
    try:
        essais(args, st, racine)
        code = 1 if echecs else 0
    finally:
        shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_sauvegarde_hors_machine : {passes} vérifications passées, {len(echecs)} échec(s)'
          + (' : ' + ', '.join(echecs) if echecs else ''))
    sys.exit(code)


if __name__ == '__main__':
    main()
