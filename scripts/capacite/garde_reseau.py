# SPDX-License-Identifier: AGPL-3.0-or-later
"""Budget et garde du banc. Aucune commande Docker, aucun accès réseau."""
from pathlib import Path
import math
import os
import shutil
import subprocess
import threading
import time

GIO = 1024**3
RESERVE = 20*GIO
MEMOIRE = 4*GIO
JOUR = 18_000_000


def budget(n, m):
    """Ordre de grandeur avant remplissage, hors temps de création et de copie."""
    if n < 1 or m < 1:
        raise ValueError('effectifs positifs requis')
    historique = n*JOUR
    # Une seule situation sur disque à la fois. Marge pour journaux, WAL et index.
    marge = max(10*GIO, math.ceil(historique/2)) + m*300*64
    return dict(bases=n, rovers=m, historique=historique, sauvegarde=historique,
                marge=marge, libre_requis=historique*2 + marge + RESERVE,
                situations=12, mesure_s=12*(120+300), rampe_s=12*math.ceil(m/200))


def disque(chemin):
    """Sur WSL le disque virtuel peut être plus grand que le volume physique."""
    disponible = shutil.disk_usage(chemin).free
    if 'microsoft' in os.uname().release.lower():
        # Nom du volume de travail imposé avant toute exécution sous WSL.
        volume = os.environ.get('BANC_VOLUME_WSL', '')
        if len(volume) != 1 or volume not in 'ABCDEFGHIJKLMNOPQRSTUVWXYZ':
            raise ValueError('volume physique de WSL à indiquer')
        outil = '/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe'
        physique = int(subprocess.check_output(
            [outil, '-NoProfile', '-NonInteractive', '-Command',
             f'[System.IO.DriveInfo]::new("{volume}").AvailableFreeSpace'], timeout=.8))
        disponible = min(physique, disponible)
    return disponible


def prevision(libre):
    lignes = ['# Budget avant étalonnage', '',
              'Une situation à la fois. Estimation de 18 Mo décimaux par base et par jour.',
              'Les tailles du tableau sont en Gio. Le minimum inclut une copie complète,',
              'une provision pour les écritures temporaires, les relevés et 20 Gio de réserve.',
              'La croissance réelle peut imposer un arrêt plus tôt.', '',
              '| Bases | Rovers | Historique | Copie | Minimum libre | Temps minimal avec montée | Espace |',
              '|---:|---:|---:|---:|---:|---:|---|']
    for n in (500, 1000, 1500, 3000, 5000, 10000):
        b = budget(n, 10000)
        statut = 'indisponible' if libre is None else (
            'insuffisant' if libre < b['libre_requis'] else 'suffisant selon estimation')
        lignes.append(f"| {n} | 10 000 | {b['historique']/GIO:.2f} | {b['sauvegarde']/GIO:.2f} "
                      f"| {b['libre_requis']/GIO:.2f} | {(b['mesure_s']+b['rampe_s'])//60} min | {statut} |")
    lignes.extend(['', 'Hors fabrication des jeux, démarrages, vidage et vérifications.',
                   'À 10 000 rovers, chaque palier demande au moins 84 min et 10 min de montée.',
                   'Deux étalonnages demandent 3 h 08, les deux séries de cinq paliers 15 h 40',
                   'et le rejeu nominal sur la candidate 1 h 34. Total minimal de 20 h 22.',
                   'Chaque incrément de 5 000 rovers ajoute 5 min de montée au palier précédent.',
                   'La recherche de limite après les cinq réussites reste ouverte.'])
    return '\n'.join(lignes)+'\n'


def liste_cpu(texte):
    ids = set()
    for champ in texte.split(','):
        bornes = [int(x) for x in champ.split('-')]
        if len(bornes) not in (1, 2) or not 0 <= bornes[0] <= bornes[-1] < 65536:
            raise ValueError('liste de processeurs')
        ids.update(range(bornes[0], bornes[-1]+1))
    return ids


def lecture(f):
    return f.read_text(encoding='ascii').strip()


def limites(groupe, racine=Path('/sys/fs/cgroup')):
    """Un maximum illimité à un niveau ne dispense pas de lire ses parents."""
    groupe,racine = groupe.resolve(),racine.resolve()
    if not groupe.is_relative_to(racine):
        raise ValueError('groupe hors hiérarchie')
    masque = liste_cpu(lecture(groupe/'cpuset.cpus.effective'))
    coeurs, memoire, reste = len(masque), math.inf, math.inf
    while True:
        if groupe != racine or (groupe/'cpu.max').exists():
            q, periode = lecture(groupe/'cpu.max').split()
            if q != 'max':
                coeurs = min(coeurs, int(q)/int(periode))
        if groupe != racine or (groupe/'memory.max').exists():
            limite = lecture(groupe/'memory.max')
            if limite != 'max':
                memoire = min(memoire, int(limite))
                reste = min(reste, int(limite)-int(lecture(groupe/'memory.current')))
        if groupe == racine:
            return masque, coeurs, memoire, reste
        groupe = groupe.parent


def controle(valeurs, minimum_disque=RESERVE):
    for k, seuil in [('coeurs_libres', 2), ('memoire_libre', MEMOIRE),
                     ('disque_libre', max(RESERVE, minimum_disque))]:
        v = valeurs.get(k)
        if type(v) not in (int,float) or not math.isfinite(v) or v < seuil:
            return k
    for cle in ('isole', 'limites', 'collecte', 'creneau', 'seul'):
        if valeurs.get(cle) is not True:
            return cle
    return None


def compteurs(groupe):
    cpu = dict(x.split() for x in lecture(groupe/'cpu.stat').splitlines())
    io = [dict(x.split('=', 1) for x in l.split()[1:]) for l in lecture(groupe/'io.stat').splitlines()]
    mem = dict(x.split() for x in lecture(groupe/'memory.events').splitlines())
    return dict(cpu=int(cpu['usage_usec']), memoire=int(lecture(groupe/'memory.current')),
                ecritures=sum(int(x['wbytes']) for x in io), oom=int(mem['oom_kill']))


def ressources(i, a, b, pile, generateurs, secondes):
    if not .75 <= secondes <= 1.25 or not a or set(a) != set(b):
        raise ValueError('cadence ou services incomplets')
    services = {}
    for nom in b:
        x, y = a[nom], b[nom]
        if y['oom'] or min(y['cpu']-x['cpu'], y['ecritures']-x['ecritures'], y['memoire']) < 0:
            raise ValueError('arrêt mémoire ou compteur réinitialisé')
        services[nom] = dict(coeurs=(y['cpu']-x['cpu'])/1e6/secondes, octets=y['memoire'],
                             ecritures=y['ecritures']-x['ecritures'])
    def total(noms, champ):
        return sum(services[k][champ] for k in noms)
    p, g = pile['noms'], generateurs['noms']
    if not p or not g or set(p)&set(g) or set(p)|set(g) != set(services):
        raise ValueError('affectation des services')
    return dict(seconde=i, cpu=100*total(p,'coeurs')/pile['coeurs'],
                memoire=100*total(p,'octets')/pile['octets'],
                generateur=100*total(g,'coeurs')/generateurs['coeurs'],
                memoire_generateur=100*total(g,'octets')/generateurs['octets'],
                ecritures=total(p,'ecritures'), ecritures_generateur=total(g,'ecritures'),
                services=services)


class Garde:
    """Surveillance indépendante des appels bloquants, y compris pendant le semis."""
    def __init__(self, lire, arreter):
        self.lire, self.arreter = lire, arreter
        self.fin = threading.Event()
        self.erreur = None
        self.fil = threading.Thread(target=self.boucle, daemon=True)

    def passage(self, minimum=RESERVE):
        try:
            raison = controle(self.lire(), minimum)
        except Exception as exc:
            raison = 'collecte indisponible ('+type(exc).__name__+')'
        if raison is not None:
            self.erreur = raison
            self.fin.set()
            self.arreter()
        return raison

    def boucle(self):
        prochain = time.monotonic()+1
        while not self.fin.wait(max(0,prochain-time.monotonic())):
            if time.monotonic()-prochain > .25:
                self.erreur = 'retard de la garde'
                self.fin.set()
                self.arreter()
                return
            if self.passage():
                return
            prochain += 1

    def verifier(self):
        if self.erreur:
            raise RuntimeError('arrêt de précaution : '+self.erreur)

    def fermer(self):
        self.fin.set()
        if self.fil.is_alive():
            self.fil.join()
        self.verifier()
