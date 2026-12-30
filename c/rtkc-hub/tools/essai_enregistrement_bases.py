#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Enregistrement des mesures des bases, propre au hub C (src/archive_garde.c, src/archive_reglage.c,
src/routes_archive.c ; écriture et ménage dans src/qc_main.c), de bout en bout.

Le hub C et mh-qc (assainisseurs) tournent sur une base jetable, avec un faux caster qui sert deux bases
locales à une seconde par seconde. mh-qc n'est relancé que là où c'est dit. Rien ne sort de la machine.

  1. sans réglage, HUB_ARCHIVE_DAYS garde son effet : 0, rien d'écrit et rien d'effacé ;
  2. droits : lecture par le personnel et le propriétaire de la base, écriture par l'administrateur seul ;
  3. allumé dans Vigie : les deux bases s'écrivent sans relancer mh-qc (délai mesuré) ; le ménage passe ;
  4. une base arrêtée : plus rien d'écrit pour elle, l'autre continue ; rien n'est remis (RINEX de Vigie,
     RINEX et PPK des rovers, fichiers déjà préparés) ; réglage illisible un instant : rien ne change ;
  5. rallumée dans la même heure : la suite s'ajoute au même fichier, le RINEX lit les deux parties ;
  6. durée raccourcie : les jours en trop partent ; tout arrêté : les fichiers restent, le ménage
     continue avec la dernière durée, même après une relance de mh-qc ;
  7. effacement : jamais pendant un calcul, jamais hors du dossier ; un fichier effacé pendant
     l'écriture n'est pas recréé si l'enregistrement est arrêté ;
  8. page Vigie et fiche d'une base (scripts/test-hub-vigie-enregistrement.cjs) ;
  9. base fermée aux seuls rovers (rinex_allowed faux) : enregistrée, remise dans Vigie, refusée aux
     rovers comme avant ;
 10. base arrêtée seule et effacée aussitôt, relecture retardée ou flux coupé : rien n'est recréé ; base
     débranchée puis arrêtée : aucun fichier gardé ouvert ;
 11. effacer emporte les RINEX et PPK préparés pour les rovers, et marque ces travaux expirés ;
     la demande est au journal des actions avant le premier effacement ;
 12. levé absolu (vrai mh-ppp) permis à l'arrêt, compté dans la place ; effacer garde celui en cours ;
     annulé, il cesse d'enregistrer et son fichier est refermé ;
 13. le réglage l'emporte aussi sur HUB_ARCHIVE_DAYS=30 ; HUB_MFA=required : effacer demande un compte
     protégé par la double authentification.

Lancé par « make essai-enregistrement-bases » sous tools/base_jetable.sh.
"""
import argparse
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import uuid
from pathlib import Path

ICI = Path(__file__).resolve().parent
sys.path.insert(0, str(ICI))
import compare_qc_service as flux  # noqa: E402  (faux caster, trames)
import essai_ppk_file as rover  # noqa: E402  (compte, appareil, demandes des rovers)
from essai_journaux_d4 import requete, login  # noqa: E402

socle = rover.socle
verifier, attendre = rover.verifier, rover.attendre
DB = 'essai_enregistrement'
R = '/api/v1/bases-recording'
RB = '/api/v1/bases/%s/recording'
DEPOT = ICI.parent.parent.parent
TOUR = 45  # mh-qc relit toutes les 30 s


def simuler(gnss, racine, nom, graine, secondes):
    """Flux d'une base à partir de maintenant : un morceau par seconde, parfois coupé dans une trame."""
    d = racine / f'flux-{nom}'
    t0 = int(time.time()) + 5
    subprocess.run([str(gnss), 'archive', str(d), 'B', str(t0), str(secondes), '1', str(graine), '1', '45.0', '3.0',
                    '300.0', '0', str(t0 - t0 % 86400 - 86400)], check=True, timeout=600)
    suite, seconde = [], []
    for f in flux.trames(b''.join(x.read_bytes() for x in sorted(d.rglob('*.rtcm3')))):
        if ((f[3] << 4) | (f[4] >> 4)) == 1077 and seconde:  # premier message d'une époque
            suite.append(seconde)
            seconde = []
        seconde.append(f)
    return [{'morceaux': flux.morceaux(suite + [seconde])}]


class Caster(flux.FauxCaster):
    """Faux caster dont une base peut être coupée (elle revient aussitôt) ou débranchée."""

    def __init__(self, script):
        self.prises, self.debranchees = {}, set()
        super().__init__(script, {})

    def _source(self, c, mp):
        if mp in self.debranchees:
            return
        self.prises[mp] = c
        super()._source(c, mp)

    def couper(self, mp):
        self.prises[mp].shutdown(socket.SHUT_RDWR)


class Qc:
    def __init__(self, binaire, env, journal, *arguments):
        self.journal = journal
        self.f = journal.open('ab')
        self.p = subprocess.Popen([str(binaire), *arguments], env=env, stdout=self.f, stderr=subprocess.STDOUT)

    def arreter(self):
        self.p.send_signal(signal.SIGTERM)
        rc = self.p.wait(timeout=60)
        self.f.close()
        return rc

    def ouverts(self, nom):
        """Fichiers encore ouverts dont le chemin contient `nom`."""
        l = []
        for d in Path(f'/proc/{self.p.pid}/fd').iterdir():
            try:
                l.append(os.readlink(d))
            except OSError:  # refermé entre-temps
                pass
        return [x for x in l if nom in x]


class Essai:
    def __init__(self, args, url, racine):
        self.args, self.url, self.racine = args, url, racine
        self.arch = racine / 'hub' / 'archive'
        self.env = {'ADMIN_PASSWORD': rover.ADMIN, 'HUB_TRUSTED_PROXIES': '127.0.0.1/32'}
        self.journaux = []

    def q(self, sql):
        return socle.psql(self.url, DB, sql)

    def api(self, methode, chemin, corps=None, jeton=None):
        return requete(self.h.port, methode, chemin, corps, jeton=jeton or self.admin)

    def taille(self, mp):
        return sum(f.stat().st_size for f in self.arch.glob(f'{mp}/2*/*') if f.is_file())

    def grandit(self, mp, secondes=4):
        a = self.taille(mp)
        time.sleep(secondes)
        return self.taille(mp) > a

    def ancien(self, mp, jours, contenu=b'vieux'):
        d = self.arch / mp / time.strftime('%Y%m%d', time.gmtime(time.time() - jours * 86400))
        d.mkdir(parents=True, exist_ok=True)
        (d / '03.rtcm3.gz').write_bytes(contenu)
        return d

    def rinex(self, mp, jeton=None, t=None):
        t = t or int(time.time())
        utc = lambda x: time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(x))  # noqa: E731
        return self.api('GET', f'/api/v1/bases/{mp}/rinex?from_utc={utc(t - 1800)}&to_utc={utc(t)}&interval_s=1', jeton=jeton)

    def lancer_qc(self):
        env = {**self.h.env_hubctl, 'CASTER_PORT': str(self.fc.port), 'MH_LOG': 'info',
               'HUB_ARCHIVE_DIR': str(self.arch), **self.env}
        self.qc = Qc(self.args.qc.resolve(), env, self.racine / 'qc.log')

    # ------------------------------------------------------------------ étapes

    def sans_reglage(self):
        print('== 1. sans réglage : HUB_ARCHIVE_DAYS=0')
        self.vieux = vieux = self.ancien('EA01', 400)
        self.lancer_qc()
        attendre(lambda: self.fc.connexions.get('EA01') and self.fc.connexions.get('EA02'), 60)
        time.sleep(5)
        verifier(self.taille('EA02') == 0 and vieux.is_dir(), 'rien d\'écrit, rien d\'effacé')
        st, js = self.api('GET', R)
        verifier(st == 200 and js['enabled'] is False and js['origin'] == 'environnement' and js['kept_days'] == 0
                 and js['proposed_days'] == 7 and [b['mountpoint'] for b in js['usage']['bases']] == ['EA01'],
                 'réglage lu : arrêté, origine « environnement », fichiers déjà là comptés', json.dumps(js))

    def droits(self):
        print('== 2. droits')
        self.jetons = {}
        for nom, role in (('lecteur.ea', 'viewer'), ('equipe.ea', 'operator'), ('proprio.ea', 'owner'), ('autre.ea', 'owner')):
            self.api('POST', '/api/v1/users', {'username': nom, 'password': rover.MDP, 'role': role})
            self.jetons[nom] = (login(self.h.port, nom, rover.MDP, '198.51.100.61')[1] or {}).get('token', '')
        self.q("UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'proprio.ea') WHERE mountpoint = 'EA01'")
        b = RB % 'EA01'
        for nom, global_, base in (('lecteur.ea', 200, 200), ('equipe.ea', 200, 200), ('proprio.ea', 403, 200), ('autre.ea', 403, 403)):
            j = self.jetons[nom]
            lu = self.api('GET', R, jeton=j)[0], self.api('GET', b, jeton=j)[0]
            verifier(lu == (global_, base), f'{nom} : lecture {global_} et {base}', lu)
            ecrit = [self.api('PUT', R, {'enabled': True, 'days': 5}, j)[0], self.api('PUT', b, {'enabled': False}, j)[0],
                     self.api('POST', R + '/erase', {'all': True}, j)[0], self.api('POST', R + '/erase', {'mountpoint': 'EA01'}, j)[0]]
            verifier(ecrit == [403] * 4, f'{nom} : aucun changement permis (403)', ecrit)
        sans = [requete(self.h.port, m, c, k)[0] for m, c, k in (('GET', R, None), ('PUT', R, {'enabled': True}), ('GET', b, None),
                                                                ('PUT', b, {'enabled': False}), ('POST', R + '/erase', {'all': True}))]
        verifier(sans == [401] * 5, 'sans compte : 401 partout', sans)
        for corps in ({}, {'enabled': 'oui'}, {'enabled': True, 'days': 0}, {'enabled': True, 'days': 3651}, {'enabled': True, 'x': 1}):
            verifier(self.api('PUT', R, corps)[0] == 400, f'corps {json.dumps(corps)} : 400')
        for corps in ({}, {'all': False}, {'all': True, 'mountpoint': 'EA01'}, {'mountpoint': '../EA01'}, {'mountpoint': ''}):
            verifier(self.api('POST', R + '/erase', corps)[0] == 400, f'effacement {json.dumps(corps)} : 400')
        verifier(self.api('GET', RB % 'ABSENTE')[0] == 404 and self.api('PUT', RB % 'LOIN', {'enabled': False})[0] == 404,
                 'base inconnue ou lue ailleurs : 404')
        verifier(self.q("SELECT count(*) FROM settings WHERE key = 'bases:enregistrement'") == '0'
                 and self.q("SELECT count(*) FROM moderation_log WHERE action LIKE '%recording%'") == '0'
                 and self.taille('EA01') > 0, 'les refus n\'ont rien changé')

    def allumer(self):
        print('== 3. allumé dans Vigie, mh-qc non relancé')
        recent = self.ancien('EA01', 3)
        verifier(self.api('PUT', R, {'enabled': True, 'days': 5})[0] == 409 and self.api('GET', R)[1]['enabled'] is False,
                 'allumer en effaçant un jour déjà gardé, sans confirmation : refusé, rien n\'est allumé')
        st, js = self.api('PUT', R, {'enabled': True, 'days': 5, 'erase_older': True})
        t = time.monotonic()
        verifier(st == 200 and js['enabled'] and js['days'] == 5 and js['origin'] == 'reglage', 'réglage enregistré', json.dumps(js))
        verifier(attendre(lambda: self.taille('EA02') and self.grandit('EA01', 2), TOUR), 'les deux bases s\'écrivent')
        print(f'délai de prise en compte (allumage) : {time.monotonic() - t:.0f} s')
        verifier(attendre(lambda: not self.vieux.exists(), 10) and recent.is_dir(),
                 'ménage : le jour de plus de 5 jours part, celui de 3 jours reste')
        verifier('rinex' in requete(self.h.port, 'GET', '/api/v1/meta')[1]['rover']['features'], 'les rovers voient la fonction « rinex »')
        self.operateur = rover.compte(self.h, self.admin, 'pilote.ea')
        self.appareil, _ = rover.appareil(self.h, self.operateur, 'appareil factice')

    def demande(self, mp):
        """(statut, code, travail) d'une demande de RINEX d'un rover sur les dernières minutes."""
        t = int(time.time())
        utc = lambda x: time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(x))  # noqa: E731
        corps = {'mountpoint': mp, 'from_utc': utc(t - 900), 'to_utc': utc(t)}
        st, js = requete(self.h.port, 'POST', '/api/v1/rover/rinex', corps, jeton=self.appareil,
                         entetes={'Idempotency-Key': str(uuid.uuid4())})
        js = js or {}
        return st, js.get('code') or (js.get('error') or {}), js.get('job_id', ''), json.dumps(js, ensure_ascii=False)

    def base_arretee(self):
        print('== 4. une base arrêtée')
        attendre(lambda: self.rinex('EA01')[0] == 200, 20)
        st, _, travail, texte = self.demande('EA01')
        verifier(st == 202 and travail, 'RINEX demandé par un rover', f'{st} {texte}')
        fini = travail and attendre(lambda: self.q(f"SELECT state FROM rinex_jobs WHERE id = '{travail}'") in ('done', 'partial'), 60)
        fichier = f'/api/v1/rover/rinex/{travail}/files/obs.rnx'
        verifier(st == 202 and fini and requete(self.h.port, 'GET', fichier, jeton=self.appareil)[0] == 200, 'avant : RINEX préparé et remis')
        positions = self.ppk_fini('EssaiPpk00000004')
        st, js = self.api('PUT', RB % 'EA01', {'enabled': False})
        t = time.monotonic()
        verifier(st == 200 and js['enabled'] is False and js['hub_enabled'] and js['usage']['bytes'] > 0 and js['days'],
                 'base arrêtée, place par jour rendue', json.dumps(js))
        st, js = self.rinex('EA01')
        verifier(st == 409 and 'enregistrement arrêté pour cette base' in json.dumps(js, ensure_ascii=False), 'RINEX de Vigie refusé, raison dite', f'{st} {js}')
        st, code, _, texte = self.demande('EA01')
        verifier(st == 403 and 'rinex_not_allowed' in texte and 'enregistrement arrêté' in texte, 'RINEX d\'un rover : 403 rinex_not_allowed', texte)
        for c in (fichier, f'/api/v1/rover/rinex/{travail}/files'):
            st, js = requete(self.h.port, 'GET', c, jeton=self.appareil)
            verifier(st == 403 and 'rinex_not_allowed' in json.dumps(js), 'fichier déjà préparé : plus remis', f'{st} {js}')
        verifier(requete(self.h.port, 'GET', positions, jeton=self.appareil)[0] == 200, 'calcul PPK déjà fini : positions du rover encore lisibles')
        st, js = requete(self.h.port, 'POST', '/api/v1/rover/ppk?mountpoint=EA01', {'journal': 'x' * 100}, jeton=self.appareil,
                         entetes={'Idempotency-Key': str(uuid.uuid4())})
        verifier(st == 403 and 'rinex_not_allowed' in json.dumps(js), 'PPK d\'un rover : 403 rinex_not_allowed', f'{st} {js}')
        verifier(attendre(lambda: not self.grandit('EA01'), TOUR), 'plus rien d\'écrit pour elle')
        print(f'délai de prise en compte (base arrêtée, dont 4 s d\'observation) : {time.monotonic() - t:.0f} s')
        verifier(self.grandit('EA02') and self.rinex('EA02')[0] == 200, 'l\'autre base continue, son RINEX est remis')
        fige = self.taille('EA01')
        self.q('ALTER TABLE settings RENAME TO settings_x; ALTER TABLE bases RENAME TO bases_x')
        time.sleep(35)
        ok = self.grandit('EA02') and self.taille('EA01') == fige
        self.q('ALTER TABLE settings_x RENAME TO settings; ALTER TABLE bases_x RENAME TO bases')
        verifier(ok, 'base de données illisible 35 s : l\'enregistrement ni arrêté ni rallumé')
        verifier('réglage non lu' in self.qc.journal.read_text(errors='replace'), 'et le journal de mh-qc le dit')

    def reprise(self):
        print('== 5. rallumée')
        avant = self.taille('EA01')
        heures = set(self.arch.glob('EA01/2*/*.rtcm3'))
        st, js = self.api('PUT', RB % 'EA01', {'enabled': True})
        verifier(st == 200 and js['enabled'] is True, 'interrupteur rallumé')
        verifier(attendre(lambda: self.taille('EA01') > avant, TOUR), 'la suite s\'écrit')
        time.sleep(5)
        verifier(set(self.arch.glob('EA01/2*/*.rtcm3')) == heures or time.gmtime().tm_min < 4, 'dans le même fichier de l\'heure')
        st, js = self.rinex('EA01')
        verifier(st == 200 and js['epochs'] >= 20 and any(
            (time.mktime(time.strptime(g['to_utc'][:19], '%Y-%m-%dT%H:%M:%S')) - time.mktime(time.strptime(g['from_utc'][:19], '%Y-%m-%dT%H:%M:%S'))) > 30
            for g in js['gaps'][1:-1] or js['gaps']), 'RINEX lu des deux côtés de l\'arrêt, le trou est dit', json.dumps(js)[:600])
        j = self.q("SELECT string_agg(action, ',' ORDER BY id) FROM moderation_log WHERE target = 'EA01' AND action LIKE '%recording%'")
        verifier(j == 'base_recording_off,base_recording_on', 'journal des actions de la base', j)
        h = json.dumps(self.api('GET', '/api/v1/bases/EA01/events')[1], ensure_ascii=False)
        verifier('enregistrement des mesures arrêté' in h and 'enregistrement des mesures rallumé' in h, 'historique de la base')

    def raccourcir_et_arreter(self):
        print('== 6. durée raccourcie, puis tout arrêté')
        j3 = next(self.arch.glob('EA01/*/03.rtcm3.gz')).parent
        t = time.monotonic()
        self.api('PUT', R, {'enabled': True, 'days': 2, 'erase_older': True})
        verifier(attendre(lambda: not j3.exists(), TOUR), 'durée passée de 5 à 2 jours : le jour de 3 jours part')
        print(f'délai de prise en compte (durée raccourcie) : {time.monotonic() - t:.0f} s')
        st, js = self.api('PUT', R, {'enabled': False})
        t = time.monotonic()
        verifier(st == 200 and js['enabled'] is False and js['days'] == 0 and js['kept_days'] == 2, 'arrêté : la durée de garde reste 2 jours', json.dumps(js))
        st, _, _, texte = self.demande('EA02')
        verifier(st == 503 and 'rinex_unavailable' in texte and 'arrêté sur ce hub' in texte, 'rover : 503 rinex_unavailable, « arrêté sur ce hub »', texte)
        verifier('rinex' not in requete(self.h.port, 'GET', '/api/v1/meta')[1]['rover']['features'], 'les rovers ne voient plus la fonction « rinex »')
        verifier(attendre(lambda: not self.grandit('EA02') and not self.grandit('EA01'), TOUR), 'plus rien d\'écrit')
        print(f'délai de prise en compte (tout arrêté, dont 8 s d\'observation) : {time.monotonic() - t:.0f} s')
        verifier(self.taille('EA01') > 0 and self.rinex('EA01')[0] == 200, 'les fichiers gardés restent, Vigie les remet encore')
        utc = lambda x: time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(x))  # noqa: E731
        t0 = int(time.time()) - 40 * 86400
        st, js = self.api('GET', f'/api/v1/bases/EA01/rinex?from_utc={utc(t0)}&to_utc={utc(t0 + 60)}')
        verifier(st == 400 and 'enregistrement des mesures arrêté sur ce hub' in json.dumps(js, ensure_ascii=False), 'période sans mesure : l\'arrêt est dit', js)
        vieux = self.ancien('EA01', 9), self.ancien('ANCIENNE', 9)
        verifier(self.qc.arreter() == 0, 'arrêt propre de mh-qc')
        self.lancer_qc()
        verifier(attendre(lambda: not any(v.exists() for v in vieux), TOUR), 'arrêté et mh-qc relancé : le ménage passe toujours')
        time.sleep(3)
        verifier(self.taille('EA01') > 0 and not self.grandit('EA01'), 'et rien n\'est rallumé')

    def effacer(self):
        print('== 7. effacement')
        dehors = self.racine / 'dehors'
        for d in ('20250101', 'autre'):
            (dehors / d).mkdir(parents=True)
            (dehors / d / '03.rtcm3').write_bytes(b'a garder')
        (self.arch / 'LIEN').symlink_to(dehors)
        (self.arch / 'EA02' / '20250102').symlink_to(dehors / '20250101')
        (self.arch / 'EA02' / 'note.txt').write_text('a garder')
        jour = self.ancien('EA02', 1)
        (jour / '04.rtcm3').symlink_to(dehors / 'autre' / '03.rtcm3')
        travail = self.arch / '_jobs' / '20250103'
        travail.mkdir(parents=True)
        (travail / 'obs.rnx').write_text('a garder')
        # Une heure déjà close : celle en cours sert au calcul suivant, même entre 0 h et 1 h.
        t0 = int(time.time()) // 86400 * 86400
        if time.time() - t0 < 3600:
            t0 -= 3600
        heure = self.arch / 'EA01' / time.strftime('%Y%m%d/%H.rtcm3', time.gmtime(t0))
        heure.parent.mkdir(exist_ok=True)
        heure.rename(heure.with_suffix('.x')) if heure.exists() else None
        os.mkfifo(heure)
        utc = lambda x: time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(x))  # noqa: E731
        lecture = subprocess.Popen([sys.executable, '-I', '-c', 'import sys,urllib.request as u;'
                                    'r=u.Request(sys.argv[1],headers={"Authorization":"Bearer "+sys.argv[2]});'
                                    'u.build_opener(u.ProxyHandler({})).open(r,timeout=60)',
                                    f'http://127.0.0.1:{self.h.port}/api/v1/bases/EA01/rinex?from_utc={utc(t0)}&to_utc={utc(t0 + 60)}', self.admin],
                                   stderr=subprocess.DEVNULL)
        fd = attendre(lambda: rover.Archive._ouvrir(heure), 20)
        verifier(bool(fd), 'un calcul lit l\'archive')
        avant = self.taille('EA02')
        st, js = self.api('POST', R + '/erase', {'all': True})
        verifier(st == 409 and self.taille('EA02') == avant, 'pendant un calcul : refusé (409), rien d\'effacé', f'{st} {js}')
        if fd:
            os.close(fd)
        lecture.wait(timeout=60)
        heure.unlink()
        instant = int(time.time())
        verifier(self.rinex('EA01', t=instant)[0] == 200, 'RINEX de Vigie préparé')
        st, js = self.api('POST', R + '/erase', {'mountpoint': 'EA01'})
        verifier(st == 200 and js['erased_bytes'] > 0 and self.taille('EA01') == 0 and self.taille('EA02') == avant,
                 'une base effacée, l\'autre intacte', f'{st} {js}')
        verifier(self.rinex('EA01', t=instant)[0] == 400, 'la même demande : RINEX gardé en mémoire oublié aussi')
        # Effacée juste après l'arrêt, pendant que mh-qc écrit encore : rien n'est recréé.
        self.api('PUT', R, {'enabled': True, 'days': 2})
        attendre(lambda: self.taille('EA01') and self.taille('EA02'), TOUR)
        self.api('PUT', R, {'enabled': False})
        st, js = self.api('POST', R + '/erase', {'all': True})
        time.sleep(35)
        reste = [str(p.relative_to(self.arch)) for p in self.arch.glob('*/2*/*')]
        verifier(st == 200 and not self.taille('EA01') and sorted(reste) == ['EA02/20250102/03.rtcm3', 'LIEN/20250101/03.rtcm3', '_jobs/20250103/obs.rnx'],
                 'tout effacé, rien de recréé 35 s plus tard', f'{st} {js} {reste}')
        verifier((dehors / '20250101' / '03.rtcm3').read_bytes() == b'a garder' and (dehors / 'autre' / '03.rtcm3').read_bytes() == b'a garder'
                 and (self.arch / 'EA02' / 'note.txt').exists(), 'rien touché hors des jours de l\'archive (liens, travaux, autres fichiers)')
        j = self.q("SELECT string_agg(target || ':' || (details ? 'erased_bytes'), ',' ORDER BY id) FROM moderation_log WHERE action = 'bases_recording_erased'")
        verifier(j == 'EA01:true,bases:enregistrement:true', 'effacements au journal des actions', j)
        # Allumé, effacé, toujours allumé : l'écriture reprend.
        self.api('PUT', R, {'enabled': True, 'days': 2})
        attendre(lambda: self.taille('EA01'), TOUR)
        self.api('POST', R + '/erase', {'all': True})
        verifier(attendre(lambda: self.taille('EA01') and self.taille('EA02'), TOUR), 'effacé en marche : l\'enregistrement reprend')

    def pages(self):
        print('== 8. pages Vigie, français et anglais')
        r = subprocess.run(['node', str(DEPOT / 'scripts' / 'test-hub-vigie-enregistrement.cjs'), '--hub', f'http://127.0.0.1:{self.h.port}',
                            '--mdp', rover.ADMIN, '--base', 'EA01', '--equipe', 'equipe.ea', '--mdpequipe', rover.MDP], cwd=DEPOT, timeout=600)
        verifier(r.returncode == 0, f'pages Vigie dans Chromium (code {r.returncode})')

    def rovers_fermes(self):
        print('== 9. base fermée aux rovers seulement')
        self.api('PUT', R, {'enabled': True, 'days': 2})
        self.q("UPDATE bases SET rinex_allowed = false WHERE mountpoint = 'EA02'")
        time.sleep(32)
        verifier(self.grandit('EA02'), 'fermée aux rovers : toujours enregistrée')
        verifier(self.rinex('EA02')[0] == 200, 'fermée aux rovers : son RINEX reste dans Vigie')
        st, _, _, texte = self.demande('EA02')
        verifier(st == 403 and 'rinex_not_allowed' in texte and 'ne sert pas ses données en RINEX' in texte, 'refus des rovers inchangé', texte)
        verifier(self.api('GET', R)[1]['stopped_bases'] == [], 'elle ne compte pas parmi les bases arrêtées')
        self.q("UPDATE bases SET rinex_allowed = true WHERE mountpoint = 'EA02'")

    def course(self):
        print('== 10. base arrêtée et effacée aussitôt, relecture des bases retardée')
        attendre(lambda: self.grandit('EA01'), TOUR)
        self.api('PUT', RB % 'EA01', {'enabled': False})
        verrou = subprocess.Popen(['psql', socle.url_pour(self.url, DB), '-q', '-c',
                                   'BEGIN; LOCK TABLE bases IN ACCESS EXCLUSIVE MODE; SELECT pg_sleep(50); COMMIT'],
                                  stdout=subprocess.DEVNULL)
        attendre(lambda: self.q("SELECT count(*) FROM pg_locks WHERE mode = 'AccessExclusiveLock' AND granted"
                                " AND relation = 'bases'::regclass") == '1', 10)
        (self.arch / 'EA01').exists() and shutil.rmtree(self.arch / 'EA01')  # ce que fait « effacer », sans attendre le verrou
        fin = time.monotonic() + 60
        vu = 0
        while time.monotonic() < fin:
            vu = max(vu, self.taille('EA01'))
            time.sleep(0.5)
        verrou.wait(timeout=60)
        verifier(vu == 0, 'rien n\'est recréé pour la base arrêtée', f'{vu} octets')
        # Le flux se coupe juste après l'effacement, avant que mh-qc ait relu l'interrupteur.
        self.api('PUT', RB % 'EA01', {'enabled': True})
        verifier(attendre(lambda: self.taille('EA01'), TOUR), 'rallumée : la base s\'écrit')  # le tour vient de passer
        time.sleep(2)
        self.api('PUT', RB % 'EA01', {'enabled': False})
        st, _ = self.api('POST', R + '/erase', {'mountpoint': 'EA01'})
        time.sleep(1.5)
        vu, k = self.taille('EA01'), self.fc.connexions['EA01']
        self.fc.couper('EA01')
        fin = time.monotonic() + 40
        while time.monotonic() < fin:
            vu = max(vu, self.taille('EA01'))
            time.sleep(0.5)
        verifier(st == 200 and vu == 0 and self.fc.connexions['EA01'] > k, 'flux coupé puis revenu : rien n\'est recréé', f'{st} {vu} octets')
        # Toujours enregistrée, une coupure ne coûte rien : la suite va dans le même fichier sans attendre.
        self.api('PUT', RB % 'EA01', {'enabled': True})
        attendre(lambda: self.grandit('EA01'), TOUR)
        k = self.fc.connexions['EA01']
        self.fc.couper('EA01')
        attendre(lambda: self.fc.connexions['EA01'] > k, 20)
        verifier(attendre(lambda: self.grandit('EA01', 1), 5), 'flux coupé puis revenu, base enregistrée : la suite s\'écrit aussitôt')
        # Débranchée, puis arrêtée et effacée.
        self.fc.debranchees.add('EA01')
        self.fc.couper('EA01')
        self.api('PUT', RB % 'EA01', {'enabled': False})
        verifier(attendre(lambda: not self.qc.ouverts('/archive/EA01/'), 10), 'base débranchée : aucun fichier gardé ouvert', self.qc.ouverts('/EA01/'))
        self.api('POST', R + '/erase', {'mountpoint': 'EA01'})
        verifier(not self.qc.ouverts('/archive/EA01/') and not self.taille('EA01'), 'puis effacée : la place est rendue')
        self.fc.debranchees.clear()
        self.api('PUT', RB % 'EA01', {'enabled': True})

    def ppk_fini(self, n):
        """Calcul PPK fini d'un rover ; chemin de ses positions."""
        self.q("INSERT INTO ppk_jobs (id, device_id, idem_key, body_sha256, mountpoint, rover_bytes, q, state, summary, finished_at)"
               f" SELECT '{n}', id, gen_random_uuid(), 'x', 'EA01', 1, 1, 'done', '{{}}', now() FROM rover_devices LIMIT 1")
        d = self.arch / '_jobs' / n
        d.mkdir(parents=True)
        (d / 'positions.csv').write_text('a,b')
        return f'/api/v1/rover/ppk/{n}/positions.csv'

    def travaux_des_rovers(self):
        print('== 11. RINEX et PPK préparés pour les rovers')
        attendre(lambda: self.taille('EA01') and self.rinex('EA01')[0] == 200, TOUR + 20)
        _, _, travail, _ = self.demande('EA01')
        attendre(lambda: self.q(f"SELECT state FROM rinex_jobs WHERE id = '{travail}'") in ('done', 'partial'), 60)
        ppk = 'EssaiPpk00000001'
        csv = self.ppk_fini(ppk)
        d = self.arch / '_jobs'
        lire = lambda c: requete(self.h.port, 'GET', c, jeton=self.appareil)  # noqa: E731
        obs = f'/api/v1/rover/rinex/{travail}/files/obs.rnx'
        verifier(lire(obs)[0] == 200 and lire(csv)[0] == 200, 'avant : remis tous les deux')
        st, js = self.api('POST', R + '/erase', {'mountpoint': 'EA02'})
        verifier(st == 200 and (d / travail).is_dir(), 'effacer une autre base n\'y touche pas', js)
        st, js = self.api('POST', R + '/erase', {'mountpoint': 'EA01'})
        verifier(st == 200 and js.get('jobs_expired', 0) >= 2 and not (d / travail).exists() and not (d / ppk).exists(),
                 'effacer la base : leurs fichiers partent', f'{st} {js}')
        for c in (obs, csv, f'/api/v1/rover/rinex/{travail}/files'):
            st, js = lire(c)
            verifier(st == 410 and js['code'] == 'file_expired', f'{c.rsplit("/", 1)[1]} : 410 file_expired', f'{st} {js}')
        for quoi, j in (('rinex', travail), ('ppk', ppk)):
            verifier('expiré' in str(lire(f'/api/v1/rover/{quoi}/{j}')[1].get('error')), f'travail {quoi} marqué expiré')
        # La demande est notée et les travaux des rovers sont clos avant le premier effacement.
        attendre(lambda: self.taille('EA01'), TOUR)
        actions = lambda: self.q("SELECT coalesce(string_agg(action, ',' ORDER BY id), '') FROM moderation_log WHERE target = 'EA01'"  # noqa: E731
                                 f" AND action LIKE 'bases_recording_eras%' AND id > {dernier}")
        dernier = self.q('SELECT max(id) FROM moderation_log')
        for table, notees in (('moderation_log', ''), ('ppk_jobs', 'bases_recording_erasing')):
            avant = self.taille('EA01')
            self.q(f'ALTER TABLE {table} RENAME TO {table}_x')
            st, _ = self.api('POST', R + '/erase', {'mountpoint': 'EA01'})
            self.q(f'ALTER TABLE {table}_x RENAME TO {table}')
            verifier(st == 500 and self.taille('EA01') >= avant > 0 and actions() == notees, f'{table} indisponible : rien d\'effacé', f'{st} {actions()}')
        dernier = self.q('SELECT max(id) FROM moderation_log')
        st, _ = self.api('POST', R + '/erase', {'mountpoint': 'EA01'})
        verifier(st == 200 and actions() == 'bases_recording_erasing,bases_recording_erased', 'journal : la demande, puis le bilan', f'{st} {actions()}')

    def leves(self):
        print('== 12. levés absolus')
        levs = self.racine / 'hub' / 'survey'
        self.api('PUT', R, {'enabled': False})
        env = {**self.h.env_hubctl, 'CASTER_PORT': str(self.fc.port), 'MH_LOG': 'info', **self.env}
        ppp = Qc(self.args.ppp.resolve(), env, self.racine / 'ppp.log', 'live')
        try:
            st, js = self.api('POST', '/api/v1/bases/EA01/surveys', {'hours': 1})
            verifier(st == 200, 'levé lancé, enregistrement arrêté', f'{st} {js}')
            n = js['id']
            f = levs / f'leve-{n}-EA01.rtcm'
            verifier(attendre(lambda: f.exists() and f.stat().st_size > 5000, 90), 'il garde ses propres mesures')
            # Levés finis : fichiers laissés par mh-ppp, états tels qu'il les écrit.
            for i, etat, suite in ((901, 'done', "now() + interval '9 days'"), (902, 'failed', 'NULL'), (903, 'cancelled', 'NULL'), (904, 'waiting_products', 'now()')):
                self.q(f"INSERT INTO abs_surveys (id, mountpoint, status, ends_at, next_try_at, file) VALUES ({i}, 'EA01', '{etat}', now(), {suite if i != 904 else 'NULL'}, 'x')")
                (levs / f'leve-{i}-EA01.rtcm').write_bytes(b'm' * 1000)
            (levs / 'leve-905-EA02.rtcm').write_bytes(b'm' * 700)
            (levs / 'products').mkdir(exist_ok=True)
            (levs / 'leve-901-GE.json').write_text('{}')
            (levs / 'leve-906-EA02.rtcm').symlink_to(levs / 'leve-901-GE.json')
            js = self.api('GET', R)[1]
            b = {x['mountpoint']: x for x in (js['usage'] or {}).get('bases', [])}
            verifier(b.get('EA02', {}).get('survey_bytes') == 700 and b.get('EA01', {}).get('survey_bytes', 0) >= 9000
                     and js['usage']['bytes'] >= js['usage'].get('survey_bytes', 0) >= 9700
                     and [x['mountpoint'] for x in js.get('surveys_running', [])] == ['EA01', 'EA01'], 'comptés dans la place prise, levés en cours nommés', json.dumps(js)[:700])
            js = self.api('GET', RB % 'EA01')[1]
            verifier((js.get('usage') or {}).get('survey_bytes', 0) >= 9000 and len(js.get('surveys_running', [])) == 2, 'dits aussi dans la fiche', json.dumps(js)[:400])
            st, js = self.api('POST', R + '/erase', {'all': True})
            reste = sorted(p.name for p in levs.iterdir())
            verifier(st == 200 and sorted(x['id'] for x in js.get('surveys_kept', [])) == [n, 904]
                     and reste == sorted(['leve-901-GE.json', 'leve-904-EA01.rtcm', 'leve-906-EA02.rtcm', f.name, 'products']),
                     'effacer : levés finis partis, levés en cours gardés et nommés, rien d\'autre touché', f'{st} {js} {reste}')
            verifier(self.q('SELECT status || \'|\' || (next_try_at IS NULL) FROM abs_surveys WHERE id = 901') == 'done|true', 'levé fini : résultat gardé, plus de calcul attendu')
            a = f.stat().st_size
            time.sleep(3)
            verifier(f.stat().st_size > a and self.taille('EA01') == 0, 'le levé en cours continue seul')
            st = self.api('POST', f'/api/v1/surveys/{n}/cancel')[0], self.api('POST', R + '/erase', {'all': True})[0]
            verifier(st == (200, 200) and not f.exists(), 'levé annulé puis effacé', st)
            verifier(attendre(lambda: not ppp.ouverts('/survey/leve-'), TOUR), 'il cesse d\'enregistrer, fichier refermé', ppp.ouverts('/survey/'))
            time.sleep(5)
            verifier(not f.exists() and not ppp.ouverts('/survey/leve-'), 'et rien ne le relance')
        finally:
            verifier(ppp.arreter() == 0, 'arrêt propre de mh-ppp')
        socle.sans_rapport_assainisseur((self.racine / 'ppp.log').read_text(errors='replace'), 'mh-ppp')

    def sur_env(self):
        print('== 13. le réglage l\'emporte sur HUB_ARCHIVE_DAYS=30')
        verifier(self.qc.arreter() == 0 and self.h.arreter() == 0, 'arrêt propre')
        self.journaux.append(self.h.texte())
        self.q("DELETE FROM settings WHERE key = 'bases:enregistrement'")
        self.env.update(HUB_ARCHIVE_DAYS='30', HUB_MFA='required')
        self.h = socle.Hub(self.args.c.resolve(), self.url, DB, self.racine / 'hub', self.env)
        self.h.attendre()
        self.lancer_qc()
        verifier(attendre(lambda: self.grandit('EA02', 2), TOUR), 'sans réglage, HUB_ARCHIVE_DAYS=30 : écrit')
        for corps in ({'mountpoint': 'EA02'}, {'all': True}):
            a = self.taille('EA02')
            st, js = self.api('POST', R + '/erase', corps)
            verifier(st == 403 and js.get('code') == 'mfa_enrolment_required' and self.taille('EA02') >= a > 0,
                     'effacer sans double authentification quand le hub l\'exige : refusé, rien d\'effacé', f'{st} {js}')
        st, js = self.api('GET', R)
        verifier(js['days'] == 30 and js['origin'] == 'environnement' and js['environment_days'] == 30, 'origine « environnement »', json.dumps(js))
        d10 = self.ancien('EA02', 10)
        jour = f'{d10.name[:4]}-{d10.name[4:6]}-{d10.name[6:]}'
        for corps in ({'enabled': True, 'days': 5}, {'enabled': True, 'days': 5, 'erase_older': False}):
            st, js = self.api('PUT', R, corps)
            reste = self.api('GET', R)[1]
            verifier(st == 409 and js.get('code') == 'confirmation_required' and jour in js.get('error', '') and reste['days'] == 30
                     and reste['origin'] == 'environnement', 'durée qui efface des jours gardés, sans confirmation : refusée, le premier jour est dit',
                     f'{st} {js} {reste["days"]}')
        for corps in ({'enabled': True, 'days': 20}, {'enabled': True, 'days': 15}, {'enabled': True, 'days': 40}, {'enabled': False}):
            st, js = self.api('PUT', R, corps)
            verifier(st == 200, 'durée qui n\'efface aucun jour gardé, ou arrêt : aucune confirmation', f'{corps} {st} {js}')
        verifier(self.api('PUT', R, {'enabled': True, 'days': 5})[0] == 409, 'arrêté puis rallumé avec une durée plus courte : confirmation demandée')
        time.sleep(3)
        verifier(d10.exists(), 'sans confirmation, le jour gardé est toujours là')
        st, js = self.api('PUT', R, {'enabled': True, 'days': 5, 'erase_older': True})
        verifier(st == 200 and js['days'] == 5, 'confirmée, même sans double authentification : acceptée', f'{st} {js}')
        verifier(attendre(lambda: not d10.exists(), TOUR), 'et le jour part')
        self.q("DELETE FROM settings WHERE key = 'bases:enregistrement'")
        self.q("INSERT INTO settings (key, value) VALUES ('bases:enregistrement', '\"abime\"')")
        verifier(self.api('GET', R)[1]['setting_unreadable'] is True, 'réglage abîmé : dit')
        st, js = self.api('PUT', R, {'enabled': False})
        verifier(js['kept_days'] == 0 and js['enabled'] is False, 'réglage abîmé : aucune durée inventée', json.dumps(js))
        self.q("DELETE FROM settings WHERE key = 'bases:enregistrement'")
        js = self.api('PUT', R, {'enabled': False})[1]
        verifier(js['kept_days'] == 30, 'arrêté : le ménage garde les 30 jours de la machine', json.dumps(js))
        verifier(attendre(lambda: not self.grandit('EA02'), TOUR), 'arrêté malgré HUB_ARCHIVE_DAYS=30, sans relance')

    def jouer(self):
        socle.psql(self.url, 'postgres', f'CREATE DATABASE {DB}')
        self.h = socle.Hub(self.args.c.resolve(), self.url, DB, self.racine / 'hub', self.env)
        self.qc = None
        assert self.h.attendre()
        self.admin = login(self.h.port, 'admin', rover.ADMIN, '198.51.100.60')[1]['token']
        for mp in ('EA01', 'EA02'):
            self.q(rover.BASE.replace('CT01', mp).replace('Ct01', mp))
        self.q("INSERT INTO bases (mountpoint, origin, state) VALUES ('LOIN', 'remote', 'active')")
        self.fc = Caster({mp: simuler(self.args.gnss.resolve(), self.racine, mp, g, 2400)
                                   for mp, g in (('EA01', 3), ('EA02', 4))})
        try:
            for etape in (self.sans_reglage, self.droits, self.allumer, self.base_arretee, self.reprise,
                          self.raccourcir_et_arreter, self.effacer, self.pages, self.rovers_fermes, self.course,
                          self.travaux_des_rovers, self.leves, self.sur_env):
                if not self.args.seulement or etape.__name__ in ('sans_reglage', 'droits', 'allumer', *self.args.seulement):
                    etape()
        finally:
            if self.qc and self.qc.p.poll() is None:
                verifier(self.qc.arreter() == 0, 'arrêt propre de mh-qc')
            verifier(self.h.arreter() == 0, 'arrêt propre du hub')
            self.fc.fermer()
        self.journaux.append(self.h.texte())
        socle.sans_rapport_assainisseur('\n'.join(self.journaux), 'hub')
        socle.sans_rapport_assainisseur((self.racine / 'qc.log').read_text(errors='replace'), 'mh-qc')
        rover.ECHECS.extend(socle.ECHECS)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--c', required=True, type=Path, help='mh-backoffice (assainisseurs)')
    ap.add_argument('--qc', required=True, type=Path, help='mh-qc (assainisseurs)')
    ap.add_argument('--gnss', required=True, type=Path, help='mh-gnss')
    ap.add_argument('--ppp', required=True, type=Path, help='mh-ppp (assainisseurs)')
    ap.add_argument('--seulement', nargs='*', help='ces étapes et la mise en route')
    args = ap.parse_args()
    racine = Path(tempfile.mkdtemp(prefix='essai-enregistrement-'))
    try:
        Essai(args, os.environ['MH_PUB_DB_URL'], racine).jouer()
    finally:
        if rover.ECHECS:
            print('dossier de travail gardé :', racine)
        else:
            shutil.rmtree(racine, ignore_errors=True)
    print(f'essai_enregistrement_bases : {len(rover.ECHECS)} échec(s)')
    return 1 if rover.ECHECS else 0


if __name__ == '__main__':
    sys.exit(main())
