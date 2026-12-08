#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 RTK Community
"""Les vrais logiciels de rovers employés comme clients, et la façon de lancer chacun.

Chaque client dit ce qu'il sait faire (NTRIP 1, NTRIP 2, TLS, liste des points de montage, GGA)
et donne sa ligne de commande pour un essai. Ce qu'il ne sait pas faire est une ligne « non
pris en charge par le client » du tableau, avec la raison : ce n'est pas un défaut du caster.
"""
import os
import pty
import re
import select
import signal
import subprocess
import sys
import threading
import time

import commun

OUTILS = os.environ.get("ESSAIS_OUTILS", os.path.join(commun.ICI, ".outils"))


class NonPrisEnCharge(Exception):
    pass


class Essai:
    """Ce qu'on demande au client pour un essai."""

    def __init__(self, port, dossier, ntrip=1, tls=False, cert=None, compte=None, point="BASE1", gga=None,
                 table=False, redirection=False):
        self.port, self.dossier, self.ntrip, self.tls, self.cert = port, dossier, ntrip, tls, cert
        self.compte, self.point, self.gga, self.table = compte, point, gga, table
        self.redirection = redirection
        self.sortie = os.path.join(dossier, "sortie.bin")
        self.console = os.path.join(dossier, "console.txt")


class Lance:
    """Un client lancé. `arreter()` l'arrête proprement (SIGINT), par son PID."""

    def __init__(self, proc, a_la_fin=None):
        self.proc = proc
        self.a_la_fin = a_la_fin

    def vivant(self):
        return self.proc.poll() is None

    def arreter(self):
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGINT)
            try:
                self.proc.wait(5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        if self.a_la_fin:
            self.a_la_fin()
            self.a_la_fin = None  # arreter() peut être appelé deux fois (fin normale, puis nettoyage)
        return self.proc.returncode


class Client:
    nom = ""
    version = ""
    ntrip = (1,)
    tls = False
    raison_tls = "ce client n'a pas de TLS"
    stdout_est_la_sortie = False

    def present(self):
        return True

    def commande(self, e):
        raise NotImplementedError

    def environnement(self, e):
        return None

    def verifier(self, e):
        if e.ntrip not in self.ntrip:
            raise NonPrisEnCharge("ce client ne parle pas NTRIP %d" % e.ntrip)
        if e.tls and not self.tls:
            raise NonPrisEnCharge(self.raison_tls)

    def lancer(self, e):
        self.verifier(e)
        argv = self.commande(e)
        env = dict(os.environ)
        env.update(self.environnement(e) or {})
        console = open(e.console, "ab")
        sortie = open(e.sortie, "ab") if self.stdout_est_la_sortie else console
        proc = subprocess.Popen(argv, stdin=subprocess.DEVNULL, stdout=sortie, stderr=console, cwd=e.dossier,
                                env=env, start_new_session=True)
        return Lance(proc)


# Versions des deux RTKLIB construits par outils.sh : ce sont celles des commits épinglés là-bas
# (étiquettes publiques de leurs dépôts). Aucun fichier source de ces logiciels n'est ouvert ici.
VERSION_RTKLIB = "2.4.2 p13"
VERSION_RTKLIB_EX = "EX 2.5.1"


def _version_paquet(paquet):
    r = subprocess.run(["dpkg-query", "-W", "-f", "${Version}", paquet], capture_output=True, text=True)
    return r.stdout.strip() or "?"


def _url_compte(e):
    return "%s:%s@" % e.compte if e.compte else ""


class Str2str(Client):
    """str2str de RTKLIB en rover : `-in ntrip://… -out file://…`. NTRIP 1 seulement, sans TLS."""

    def __init__(self, binaire, version):
        self.binaire, self.version = binaire, version
        self.nom = "str2str"

    def present(self):
        return os.access(self.binaire, os.X_OK)

    def commande(self, e):
        if e.table:
            raise NonPrisEnCharge("str2str n'a pas de commande pour la liste (elle est dans les outils "
                                  "graphiques de RTKLIB)")
        argv = [self.binaire, "-in", "ntrip://%s127.0.0.1:%d/%s" % (_url_compte(e), e.port, e.point),
                "-out", "file://" + e.sortie]
        if e.gga:
            argv += ["-n", "1000", "-p", "%.4f" % e.gga[0], "%.4f" % e.gga[1], "100"]
        return argv


class Rtkrcv(Client):
    """rtkrcv de RTKLIB : la base arrive par `inpstr2` (ntripcli), copiée telle quelle dans `logstr2`.
    Il lui faut un terminal : on lui donne un pseudo-terminal."""

    def __init__(self, binaire, version):
        self.binaire, self.version = binaire, version
        self.nom = "rtkrcv"

    def present(self):
        return os.access(self.binaire, os.X_OK)

    def lancer(self, e):
        self.verifier(e)
        if e.table:
            raise NonPrisEnCharge("rtkrcv n'a pas de commande pour la liste")
        conf = os.path.join(e.dossier, "rtkrcv.conf")
        with open(conf, "w") as f:
            f.write("pos1-posmode       =kinematic\ninpstr1-type       =off\ninpstr2-type       =ntripcli\n")
            f.write("inpstr2-path       =%s127.0.0.1:%d/%s\n" % (_url_compte(e), e.port, e.point))
            f.write("inpstr2-format     =rtcm3\n")
            if e.gga:
                f.write("inpstr2-nmeareq    =latlon\ninpstr2-nmealat    =%.4f\ninpstr2-nmealon    =%.4f\n" % e.gga)
            else:
                f.write("inpstr2-nmeareq    =off\n")
            f.write("inpstr3-type       =off\noutstr1-type       =off\noutstr2-type       =off\n")
            f.write("logstr1-type       =off\nlogstr2-type       =file\nlogstr2-path       =%s\n" % e.sortie)
            f.write("logstr3-type       =off\nmisc-svrcycle      =10\nmisc-timeout       =10000\n")
            f.write("misc-reconnect     =10000\nmisc-nmeacycle     =1000\n")
        maitre, esclave = pty.openpty()
        proc = subprocess.Popen([self.binaire, "-s", "-o", conf, "-d", os.ttyname(esclave)], stdin=esclave,
                                stdout=esclave, stderr=esclave, cwd=e.dossier, start_new_session=True)
        os.close(esclave)
        fin = threading.Event()

        def vider():
            with open(e.console, "ab") as console:
                while not fin.is_set():
                    try:
                        pret, _, _ = select.select([maitre], [], [], 0.2)
                        if pret:
                            x = os.read(maitre, 4096)
                            if not x:
                                break
                            console.write(x)
                            console.flush()
                    except OSError:
                        break

        fil = threading.Thread(target=vider, daemon=True)
        fil.start()

        def a_la_fin():
            fin.set()
            fil.join(2)
            try:
                os.close(maitre)
            except OSError:
                pass

        lance = Lance(proc, a_la_fin)
        arret_simple = lance.arreter

        def arreter():
            # Arrêt propre de rtkrcv : commande « shutdown » au terminal, pour qu'il ferme son fichier.
            if proc.poll() is None:
                try:
                    os.write(maitre, b"shutdown\r\n")
                    time.sleep(0.3)
                    os.write(maitre, b"y\r\n")
                    proc.wait(4)
                except (OSError, subprocess.TimeoutExpired):
                    pass
            return arret_simple()

        lance.arreter = arreter
        return lance


class Bkg(Client):
    """ntripclient de BKG : `-M 3` NTRIP 1, `-M 1` NTRIP 2 (HTTP). Écrit le flux sur sa sortie."""
    nom = "ntripclient (BKG)"
    ntrip = (1, 2)
    stdout_est_la_sortie = True

    def __init__(self):
        self.binaire = os.path.join(OUTILS, "bkg", "ntripclient")
        self.version = "?"
        if self.present():
            r = subprocess.run([self.binaire, "-h"], capture_output=True, text=True)
            m = re.search(r"Version ([0-9.]+)", r.stdout + r.stderr)
            self.version = m.group(1) if m else "?"

    def present(self):
        return os.access(self.binaire, os.X_OK)

    def commande(self, e):
        argv = [self.binaire, "-s", "127.0.0.1", "-r", str(e.port), "-M", "3" if e.ntrip == 1 else "1"]
        if not e.table:
            argv += ["-m", e.point]
        if e.compte:
            argv += ["-u", e.compte[0], "-p", e.compte[1]]
        if e.gga:
            argv += ["-n", commun.gga(*e.gga)]
        return argv


class Pygnssutils(Client):
    """gnssntripclient de pygnssutils. Les 1.3.x passent par pygnss_lanceur.py (commande cassée)."""
    ntrip = (1, 2)
    tls = True

    def __init__(self, version):
        self.version = version
        self.nom = "gnssntripclient (pygnssutils)"
        self.env = os.path.join(OUTILS, "pygnssutils-" + version)
        self.par_lanceur = version.startswith("1.3")
        self.aide = ""
        if self.present():
            r = subprocess.run([os.path.join(self.env, "bin", "gnssntripclient"), "-h"], capture_output=True,
                               text=True)
            self.aide = r.stdout

    def present(self):
        return os.access(os.path.join(self.env, "bin", "gnssntripclient"), os.X_OK)

    def environnement(self, e):
        # Le certificat d'essai est auto-signé : on le donne comme autorité à ce client.
        env = {"PYTHONUNBUFFERED": "1"}
        if e.tls:
            env["SSL_CERT_FILE"] = e.cert
            if "--selfsign" not in self.aide:
                # 1.1.x : aucune option pour un certificat d'essai, voir certifi_essai/.
                env["PYTHONPATH"] = os.path.join(commun.ICI, "certifi_essai")
        return env

    def commande(self, e):
        if self.par_lanceur:
            argv = [os.path.join(self.env, "bin", "python"), os.path.join(commun.ICI, "pygnss_lanceur.py")]
        else:
            argv = [os.path.join(self.env, "bin", "gnssntripclient")]
        argv += ["-S", "127.0.0.1", "-P", str(e.port), "-H", "1" if e.tls else "0",
                 "--ntripversion", "1.0" if e.ntrip == 1 else "2.0", "--verbosity", "3"]
        if e.tls and "--selfsign" in self.aide:
            argv += ["--selfsign", "1", "--tlscrtpath", e.cert]
        if e.compte:
            argv += ["--ntripuser", e.compte[0], "--ntrippassword", e.compte[1]]
        if not e.table:
            argv += ["-M", e.point, "--clioutput", "1", "--output", e.sortie]
        if e.gga:
            argv += ["--ggainterval", "1", "--reflat", "%.4f" % e.gga[0], "--reflon", "%.4f" % e.gga[1],
                     "--refalt", "100"]
        return argv


class Curl(Client):
    """curl : NTRIP 2 par `Ntrip-Version`, NTRIP 1 par l'agent « NTRIP … » et `--http0.9` (réponse ICY)."""
    nom = "curl"
    ntrip = (1, 2)
    tls = True

    def __init__(self):
        r = subprocess.run(["curl", "--version"], capture_output=True, text=True)
        self.version = r.stdout.split()[1] if r.returncode == 0 else "?"

    def commande(self, e):
        url = "%s://127.0.0.1:%d/%s" % ("https" if e.tls else "http", e.port, "" if e.table else e.point)
        argv = ["curl", "-sS", "-N", "-A", "NTRIP curl/" + self.version, "-o", e.sortie, "-D",
                os.path.join(e.dossier, "entetes.txt")]
        if e.ntrip == 2:
            argv += ["-H", "Ntrip-Version: Ntrip/2.0"]
        else:
            argv += ["--http0.9"]
        if e.tls:
            argv += ["--cacert", e.cert]
        if e.compte:
            argv += ["-u", "%s:%s" % e.compte]
        if e.gga:
            if e.ntrip == 1:
                raise NonPrisEnCharge("curl ne peut pas envoyer une GGA dans le flux (NTRIP 1) ; en NTRIP 2 "
                                      "elle part dans l'en-tête Ntrip-GGA")
            argv += ["-H", "Ntrip-GGA: " + commun.gga(*e.gga)]
        if e.redirection:
            argv += ["-L"]
        return argv + [url]


class Brut(Client):
    """Le client NTRIP 1 brut de ces essais (client_brut.py)."""
    nom = "client NTRIP 1 brut"
    version = "essais"
    tls = True

    def commande(self, e):
        argv = [sys.executable, os.path.join(commun.ICI, "client_brut.py"), "--port", str(e.port), "--sortie",
                e.sortie, "--reconnecter", "2"]
        if not e.table:
            argv += ["--point", e.point]
        if e.tls:
            argv += ["--tls"]
        if e.compte:
            argv += ["--compte", "%s:%s" % e.compte]
        if e.gga:
            argv += ["--gga", "%.4f,%.4f" % e.gga]
        return argv


def tous():
    """Tous les clients, version par version. Un outil absent est signalé, jamais sauté en silence."""
    ubuntu = "2.4.3 b34 (paquet Ubuntu %s)" % _version_paquet("rtklib")
    liste = [
        Str2str(os.path.join(OUTILS, "rtklib-2.4.2", "str2str"), VERSION_RTKLIB),
        Str2str("/usr/bin/str2str", ubuntu),
        Str2str(os.path.join(OUTILS, "rtklib-ex", "str2str"), VERSION_RTKLIB_EX),
        Rtkrcv(os.path.join(OUTILS, "rtklib-2.4.2", "rtkrcv"), VERSION_RTKLIB),
        Rtkrcv("/usr/bin/rtkrcv", ubuntu),
        Rtkrcv(os.path.join(OUTILS, "rtklib-ex", "rtkrcv"), VERSION_RTKLIB_EX),
        Bkg(),
        Pygnssutils("1.1.9"), Pygnssutils("1.2.9"), Pygnssutils("1.3.2"),
        Curl(),
        Brut(),
    ]
    absents = [c for c in liste if not c.present()]
    if absents:
        raise SystemExit("outils absents (lancer essais/exterieurs/outils.sh) : " +
                         ", ".join("%s %s" % (c.nom, c.version) for c in absents))
    return liste
