#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Lance une mesure de charge avec le générateur charge-ntrip (tests/charge_ntrip.c) ;
méthode et mesures : docs/banc-charge.md.

Caster lancé ici, sur 127.0.0.1 (CI : make charge-ci ; mesure : make charge-locale) :

    python3 -I tests/charge_ntrip.py --outil build/charge-ntrip --caster build/caster \\
        --port 24230 --vbs-port 24231 --sortie build/charge --sources 20 --rovers 200 ...

Caster déjà lancé ailleurs (le caster actuel, par exemple ; make charge-actuel CIBLE=IP:PORT) :
aucune adresse par défaut, et une adresse qui n'est pas de bouclage demande --hors-boucle.

    python3 -I tests/charge_ntrip.py --outil build/charge-ntrip --cible 127.0.0.1:2101 ...

Machine modeste simulée (make charge-pi-simule ; docs/banc-charge.md § 7) : --limite-cpu et
--limite-memoire-mio placent le caster lancé ici dans un groupe de contrôle du noyau (cgroup) qui
plafonne son temps de processeur et sa mémoire. C'est une simulation : le processeur reste celui
de cette machine. Si le groupe ne peut pas être créé, la mesure est refusée (code 2) : jamais de
mesure « limitée » qui ne le serait pas.

Écrit dans --sortie : config/ (fichiers lus par le caster), charge.csv (une ligne par seconde),
resume.txt (résumé de l'outil), caster-sortie.txt. Code de sortie : celui de l'outil (0 réussi,
1 critère non tenu, 2 usage), ou 1 si le caster lancé ici est mort pendant la mesure.
Bibliothèque standard seulement.
"""
import argparse
import os
import resource
import signal
import socket
import subprocess
import sys
import time


def port_libre(port):
    # SO_REUSEADDR comme le caster et l'outil : une connexion en TIME_WAIT n'occupe pas le port.
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        s.bind(("127.0.0.1", port))
        return True
    except OSError:
        return False
    finally:
        s.close()


def attendre_port(port, delai, proc):
    fin = time.monotonic() + delai
    while time.monotonic() < fin:
        if proc.poll() is not None:
            return False
        try:
            socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
            return True
        except OSError:
            time.sleep(0.05)
    return False


class Limites:
    """Groupe de contrôle (cgroup v1 ou v2) qui plafonne le processeur et la mémoire du caster."""

    RACINE = "/sys/fs/cgroup"
    PERIODE_US = 100000

    def __init__(self, cpu, memoire_mio):
        self.cpu = cpu
        self.memoire = memoire_mio * 1024 * 1024
        # Temps de processeur par période de 100 ms ; le noyau n'admet pas moins de 1 ms (1 %).
        self.quota = max(1000, int(cpu * self.PERIODE_US)) if cpu > 0 else 0
        self.nom = "caster-charge-%d" % os.getpid()
        self.dossiers = []  # dossiers créés ; le numéro du processus s'écrit dans leur cgroup.procs
        self.v2 = os.path.exists(os.path.join(self.RACINE, "cgroup.controllers"))
        self.memsw = False  # vrai seulement si le plafond mémoire + échange (cgroup v1) est posé

    @staticmethod
    def _ecrire(chemin, texte):
        with open(chemin, "w") as f:
            f.write(texte)

    @staticmethod
    def _lire(chemin):
        try:
            with open(chemin) as f:
                return f.read().strip()
        except OSError:
            return ""

    def creer(self):
        """Crée le groupe et pose les plafonds ; lève OSError si le noyau ou les droits le refusent."""
        quota = self.quota
        if self.v2:
            d = os.path.join(self.RACINE, self.nom)
            os.mkdir(d)
            self.dossiers.append(d)
            if quota:
                self._ecrire(os.path.join(d, "cpu.max"), "%d %d" % (quota, self.PERIODE_US))
            if self.memoire:
                self._ecrire(os.path.join(d, "memory.max"), str(self.memoire))
                # Pas d'échange sur disque : une mémoire dépassée doit se voir, pas ralentir.
                if os.path.exists(os.path.join(d, "memory.swap.max")):
                    self._ecrire(os.path.join(d, "memory.swap.max"), "0")
            return
        if quota:
            d = os.path.join(self.RACINE, "cpu", self.nom)
            os.mkdir(d)
            self.dossiers.append(d)
            self._ecrire(os.path.join(d, "cpu.cfs_period_us"), str(self.PERIODE_US))
            self._ecrire(os.path.join(d, "cpu.cfs_quota_us"), str(quota))
        if self.memoire:
            d = os.path.join(self.RACINE, "memory", self.nom)
            os.mkdir(d)
            self.dossiers.append(d)
            self._ecrire(os.path.join(d, "memory.limit_in_bytes"), str(self.memoire))
            try:
                self._ecrire(os.path.join(d, "memory.memsw.limit_in_bytes"), str(self.memoire))
                self.memsw = True
            except OSError:
                pass  # échange non compté par ce noyau : le plafond de mémoire reste posé

    def entrer(self):
        """Appelée dans le processus fils, avant le lancement du caster : il naît dans le groupe."""
        for d in self.dossiers:
            self._ecrire(os.path.join(d, "cgroup.procs"), str(os.getpid()))

    def contient(self, pid):
        """Vrai si le processus est bien dans chaque groupe créé (relu dans le noyau)."""
        for d in self.dossiers:
            if str(pid) not in self._lire(os.path.join(d, "cgroup.procs")).split():
                return False
        return bool(self.dossiers)

    def bilan(self):
        """Lignes du résumé : plafonds posés et ce que le noyau a compté."""
        lignes = ["limites : SIMULATION d'une machine modeste par groupe de contrôle (cgroup %s) ; "
                  "le processeur reste celui de cette machine" % ("v2" if self.v2 else "v1")]
        if self.cpu > 0:
            lignes.append("limites : processeur du caster plafonné à %.0f %% d'un cœur"
                          % (100.0 * self.quota / self.PERIODE_US))
        if self.memoire:
            lignes.append("limites : mémoire du caster plafonnée à %d Mio" % (self.memoire // (1024 * 1024)))
        if self.memsw:
            lignes.append("limites : mémoire + échange du caster plafonnée à %d Mio (cgroup v1)"
                          % (self.memoire // (1024 * 1024)))
        for d in self.dossiers:
            champs = {}
            for ligne in self._lire(os.path.join(d, "cpu.stat")).splitlines():
                mots = ligne.split()
                if len(mots) == 2:
                    champs[mots[0]] = mots[1]
            if "nr_periods" in champs:
                frein = champs.get("throttled_usec")
                unite = "µs"
                if frein is None:
                    frein = champs.get("throttled_time", "?")
                    unite = "ns"
                lignes.append("limites : périodes de 100 ms %s, dont freinées %s (temps freiné %s %s)"
                              % (champs["nr_periods"], champs.get("nr_throttled", "?"), frein, unite))
            for fichier in ("memory.max_usage_in_bytes", "memory.peak"):
                v = self._lire(os.path.join(d, fichier))
                if v.isdigit():
                    lignes.append("limites : mémoire comptée par le noyau au plus haut %.1f Mio (pages du "
                                  "programme déjà en cache non comptées)"
                                  % (int(v) / 1048576))
            v = self._lire(os.path.join(d, "memory.failcnt"))
            if v.isdigit():
                lignes.append("limites : plafond de mémoire atteint %s fois" % v)
            # cgroup v1 avec plafond mémoire + échange (memsw) : compteur à part.
            v = self._lire(os.path.join(d, "memory.memsw.failcnt")) if self.memsw else ""
            if v.isdigit():
                lignes.append("limites : plafond mémoire + échange atteint %s fois" % v)
            tues = 0
            for ligne in self._lire(os.path.join(d, "memory.events")).splitlines():
                if ligne.startswith(("max ", "oom_kill ")):
                    lignes.append("limites : memory.events %s" % ligne)
                if ligne.startswith("oom_kill ") and ligne.split()[1].isdigit():
                    tues += int(ligne.split()[1])
            # cgroup v1 : la ligne « oom_kill N » de memory.oom_control.
            for ligne in self._lire(os.path.join(d, "memory.oom_control")).splitlines():
                if ligne.startswith("oom_kill ") and ligne.split()[1].isdigit():
                    lignes.append("limites : memory.oom_control %s" % ligne)
                    tues += int(ligne.split()[1])
            if tues > 0:
                lignes.append("limites : processus du groupe tués par le noyau (manque de mémoire), %d fois "
                              "(oom_kill = %d)" % (tues, tues))
        return lignes

    def retirer(self):
        for d in reversed(self.dossiers):
            try:
                os.rmdir(d)
            except OSError as e:
                print("charge : groupe de limites %s non retiré (%s)" % (d, e), file=sys.stderr)
        self.dossiers = []


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--outil", required=True)
    groupe = ap.add_mutually_exclusive_group(required=True)
    groupe.add_argument("--caster", help="binaire du caster, lancé ici sur 127.0.0.1")
    groupe.add_argument("--cible", help="IP:PORT d'un caster déjà lancé (aucune valeur par défaut)")
    ap.add_argument("--hors-boucle", action="store_true")
    ap.add_argument("--pid", type=int, default=0, help="avec --cible : processus du caster sur cette machine")
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--vbs-port", type=int, default=0)
    ap.add_argument("--sortie", required=True)
    ap.add_argument("--sources", type=int, default=20)
    ap.add_argument("--rovers", type=int, default=200)
    ap.add_argument("--montee", type=float, default=5)
    ap.add_argument("--duree", type=float, default=15)
    ap.add_argument("--part-v1", type=float, default=0.3)
    ap.add_argument("--part-near", type=float, default=0.3)
    ap.add_argument("--part-vbs", type=float, default=0.0)
    ap.add_argument("--periode-gga", type=float, default=5)
    ap.add_argument("--max-p99-ms", type=float, default=0)
    ap.add_argument("--max-connexion-p99-ms", type=float, default=0)
    ap.add_argument("--limite-cpu", type=float, default=0,
                    help="avec --caster : part d'un cœur laissée au caster (0.3 = 30 %% ; 0 : sans limite)")
    ap.add_argument("--limite-memoire-mio", type=int, default=0,
                    help="avec --caster : mémoire laissée au caster, en Mio (0 : sans limite)")
    a = ap.parse_args()

    outil = os.path.abspath(a.outil)
    sortie = os.path.abspath(a.sortie)
    config = os.path.join(sortie, "config")
    os.makedirs(config, exist_ok=True)
    # Descripteurs : sources, rovers et connexions VBS des deux côtés (outil et caster).
    souple, dur = resource.getrlimit(resource.RLIMIT_NOFILE)
    voulu = 2 * (a.sources + a.rovers) + 256
    if dur != resource.RLIM_INFINITY:
        voulu = min(voulu, dur)
    if souple != resource.RLIM_INFINITY and souple < voulu:
        resource.setrlimit(resource.RLIMIT_NOFILE, (voulu, dur))

    if a.cible:
        hote, _, port = a.cible.rpartition(":")
        hote = hote.strip("[]")
        if not hote or not port.isdigit():
            print("charge : --cible attend IP:PORT", file=sys.stderr)
            return 2
        a.port = int(port)
    else:
        hote = "127.0.0.1"
        if a.port == 0:
            print("charge : --port est obligatoire avec --caster", file=sys.stderr)
            return 2
        for p in (a.port, a.vbs_port):
            if p and not port_libre(p):
                print("charge : le port %d est occupé sur 127.0.0.1" % p, file=sys.stderr)
                return 2

    commande_config = [outil, "--ecrire-config", config, "--sources", str(a.sources), "--port", str(a.port)]
    if a.vbs_port:
        commande_config += ["--vbs-port", str(a.vbs_port)]
    if subprocess.run(commande_config).returncode != 0:
        return 2

    commande = [outil, "--hote", hote, "--port", str(a.port), "--sources", str(a.sources),
                "--rovers", str(a.rovers), "--montee", str(a.montee), "--duree", str(a.duree),
                "--part-v1", str(a.part_v1), "--part-near", str(a.part_near), "--part-vbs", str(a.part_vbs),
                "--periode-gga", str(a.periode_gga), "--csv", os.path.join(sortie, "charge.csv"),
                "--max-p99-ms", str(a.max_p99_ms), "--max-connexion-p99-ms", str(a.max_connexion_p99_ms)]
    if a.vbs_port:
        commande += ["--vbs-port", str(a.vbs_port)]
    if a.hors_boucle:
        commande.append("--hors-boucle")

    proc = None
    sortie_caster = None
    limites = None
    # Arrêt demandé (SIGTERM) : sortie par le chemin normal, pour arrêter le caster lancé ici et
    # retirer le groupe de limites (bloc finally plus bas).
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    if a.limite_cpu < 0 or a.limite_cpu > 64 or a.limite_memoire_mio < 0:
        print("charge : --limite-cpu de 0 à 64, --limite-memoire-mio positif", file=sys.stderr)
        return 2
    if a.limite_cpu > 0 or a.limite_memoire_mio > 0:
        if not a.caster:
            print("charge : les limites ne s'appliquent qu'à un caster lancé ici (--caster)", file=sys.stderr)
            return 2
        limites = Limites(a.limite_cpu, a.limite_memoire_mio)
        try:
            limites.creer()
        except OSError as e:
            limites.retirer()
            print("charge : limites refusées par le système (%s) : mesure non faite" % e, file=sys.stderr)
            return 2
    try:
        if a.caster:
            sortie_caster = open(os.path.join(sortie, "caster-sortie.txt"), "wb")
            try:
                proc = subprocess.Popen([os.path.abspath(a.caster), "-c", os.path.join(config, "caster.yaml")],
                                        cwd=config, stdout=sortie_caster, stderr=subprocess.STDOUT,
                                        preexec_fn=limites.entrer if limites is not None else None)
            except subprocess.SubprocessError as e:
                # Le fils n'a pas pu entrer dans son groupe (écriture de cgroup.procs refusée).
                print("charge : caster non lancé dans son groupe de limites (%s) : mesure non faite" % e,
                      file=sys.stderr)
                return 2
            if limites is not None and not limites.contient(proc.pid):
                print("charge : le caster n'est pas dans son groupe de limites : mesure non faite", file=sys.stderr)
                return 2
            if not attendre_port(a.port, 10, proc):
                print("charge : le caster n'écoute pas sur 127.0.0.1:%d (voir %s)" % (a.port, sortie_caster.name),
                      file=sys.stderr)
                if limites is not None:
                    # Caster tué par le plafond de mémoire, par exemple : ce que le noyau a compté.
                    sys.stderr.write("".join(ligne + "\n" for ligne in limites.bilan()))
                return 1
            commande += ["--pid", str(proc.pid)]
        elif a.pid:
            commande += ["--pid", str(a.pid)]
        else:
            print("charge : config écrite dans %s ; le caster cible doit l'avoir lue" % config)
        r = subprocess.run(commande, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        texte = r.stdout.decode("utf-8", "replace")
        if limites is not None:
            texte += "".join(ligne + "\n" for ligne in limites.bilan())
        sys.stdout.write(texte)
        with open(os.path.join(sortie, "resume.txt"), "w") as f:
            f.write(texte)
        code = r.returncode
        if proc is not None and proc.poll() is not None:
            print("charge : ÉCHEC, le caster s'est arrêté pendant la mesure (code %d)" % proc.returncode)
            code = 1
        return code
    finally:
        if proc is not None and proc.poll() is None:
            proc.send_signal(signal.SIGTERM)
            try:
                proc.wait(20)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        if sortie_caster is not None:
            sortie_caster.close()
        if limites is not None:
            limites.retirer()


if __name__ == "__main__":
    sys.exit(main())
