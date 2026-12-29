#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Flux du caster préparé jusqu’au fichier horaire écrit par le vrai mh-qc.

Depuis c/rtkc-hub, après construction de mh-qc-san et mh-hubctl-san, lancer
tools/base_jetable.sh python3 -I ../../tools/migration-caster/essai_archive.py DOSSIER_PREPARE
avec le binaire build/test/caster dans ce dernier dossier.
"""
import os
from pathlib import Path
import secrets
import subprocess
import sys
import time
from urllib.parse import urlparse

ici = Path(__file__).resolve().parent
hub = ici.parents[1] / "c/rtkc-hub"
sys.path.insert(0, str(hub / "tools"))
sys.path.insert(0, str(ici))
from essai_continuite import client, exact, msm_l2, racine, recepteur, s, source
from rust_fige import migrer_c


def enregistrer(travail, proc):
    archive = Path(travail) / "archives"
    env = dict(PATH="/usr/bin:/bin", LANG="C.UTF-8", JWT_SECRET=secrets.token_hex(24),
               MAPI_PASSWORD=secrets.token_hex(12), DATABASE_URL=url, CASTER_HOST="127.0.0.1",
               CASTER_PORT=str(s.PORT + 3), NTRIP_SERVICE_PASSWORD=s.SECRETS_ACCES[0],
               HUB_ARCHIVE_DIR=str(archive), HUB_ARCHIVE_DAYS="1", HUB_ARCHIVE_GZIP="0",
               SURVEY_DOWNLOAD="0", ASAN_OPTIONS="detect_leaks=1:abort_on_error=1",
               UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
    with source(1) as base, client("BASE1") as rover:
        qc = subprocess.Popen([hub / "build/mh-qc-san"], env=env)
        try:
            annonce = recepteur("UNICORE UM980")
            fin = time.monotonic() + 40
            k = 0
            fichiers = []
            origine = msm_l2(0)
            while time.monotonic() < fin and qc.poll() is None:
                k += 1000
                origine = msm_l2(k)
                base.sendall(annonce + origine)
                exact(rover, annonce + msm_l2(k, None), "rover sans le signal 10")
                time.sleep(0.25)
                fichiers = sorted((archive / "BASE1").glob("*/*.rtcm3"))
                enregistre = b"".join(p.read_bytes() for p in fichiers)
                if origine in enregistre or msm_l2(k, None) in enregistre:
                    break
            s.verifie(proc.poll() is None and qc.poll() is None, "caster et mh-qc actifs")
            s.verifie(bool(fichiers), "fichier horaire créé par mh-qc")
            donnees = b"".join(p.read_bytes() for p in fichiers)
            s.verifie(origine in donnees, "archive : signal 10, mesures et CRC identiques à la source")
            s.verifie(msm_l2(k, None) not in donnees, "archive : la trame du rover est absente")
        finally:
            qc.terminate()
            try:
                code = qc.wait(timeout=20)
            except subprocess.TimeoutExpired:
                qc.kill()
                qc.wait()
                raise
            s.verifie(code == 0, "arrêt normal de mh-qc")


url = os.environ["MH_PUB_DB_URL"]
if urlparse(url).hostname != "127.0.0.1" or not os.environ.get("MH_PUB_DB_DOSSIER"):
    raise SystemExit("base_jetable.sh requis")
migrer_c(url, hub / "build/mh-hubctl-san")
subprocess.run(["psql", "-X", url, "-v", "ON_ERROR_STOP=1", "-c",
                "INSERT INTO bases (mountpoint,origin,identifier,state,qc_enabled) "
                "VALUES ('BASE1','local','sim01','active',true)"], check=True)
livree = (ici.parents[1] / "deploy/caster/caster.yaml").read_text()
ligne, = [l for l in livree.splitlines() if l.startswith("original_stream_accounts:")]
cfg = s.config_filtre("rover_auth_file: rover.auth\ngps_l2py_correction: true\n" + ligne + "\n")
fichiers = [("caster.yaml", cfg), ("sourcetable.dat", s.SOURCETABLE_FILTRE), ("source.auth", s.AUTH),
            ("rover.auth", f"public:*\nuser:hub-services:{s.H_ALICE}:-1:*\n")]
s.executer(str(racine / "build/test/caster"), [], "archive", fichiers, s.PORT + 3, enregistrer, [])
print(f"archive UM980 : {s.nb} contrôles, {len(s.echecs)} échec(s)")
sys.exit(bool(s.echecs))
