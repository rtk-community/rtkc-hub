#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""rtkc-hub-backup.sh : contenu de l'archive et copie hors machine.

Vrai script dans un dossier temporaire. Doublures dans le PATH : « age » (recopie sans chiffrer, pour
relire l'archive), et, pour les montages qu'un essai ne peut pas créer (partage réseau, clé USB, LVM),
« findmnt » et « lsblk » qui répondent d'après une table. Sans table, ce sont les vrais outils.
Un faux « docker » simule l'échange des bases et la relance des services de deploy/restore.sh.
Le chiffrement et l'alerte du hub sont essayés par c/rtkc-hub/tools/essai_sauvegarde_hors_machine.py.
"""
import json
import os
import pathlib
import shutil
import subprocess
import tarfile
import tempfile
import time
import unittest

SCRIPT = pathlib.Path(__file__).resolve().with_name("rtkc-hub-backup.sh")
DEPOT = SCRIPT.parents[2]
# Faux « docker compose » pour deploy/restore.sh : pg_dump rend la base en service (fichier @BASE@),
# l'échange des bases la remplace. Une copie ordinaire tombe juste avant l'échange.
FAUX_DOCKER = """#!/bin/bash
echo "$*" >> appels
case "$*" in
  *pg_dump*) cat "@BASE@"; echo '-- PostgreSQL database dump complete' ;;
  *"RENAME TO hub;"*)
    [ ! -e refus-echange ] || exit 1
    { cat "@BASE@"; echo '-- PostgreSQL database dump complete'; } | gzip > backups/hub-20261224-0230.sql.gz
    sleep 0.05
    echo 'base restaurée' > "@BASE@" ;;
  *"ps -aq vbsd") [ ! -e vbsd-installe ] || echo id-vbsd ;;
  *"ps -a --format"*) echo backoffice; [ ! -e vbsd-installe ] || echo vbsd ;;
  *"ps -aq backoffice"*) echo id-backoffice; [ ! -e vbsd-installe ] || echo id-vbsd ;;
  *"--profile vbs-moteur config --services"*) printf 'backoffice\\nvbsd\\n' ;;
  *"config --services"*) echo backoffice; [ ! -e ppp-sans-conteneur ] || echo ppp ;;
  *" start "*ppp*) echo 'service "ppp" has no container to start' >&2; exit 1 ;;
  *" start "*) [ ! -e refus-relance ] || exit 42 ;;
  inspect*)
    if [ -e attente ]; then
      echo 'backoffice running starting'
      rm attente
    else
      echo 'backoffice running healthy'
    fi
    if [[ "$*" == *id-vbsd* ]]; then
      if [ -e vbsd-arrete ]; then echo 'vbsd exited'; else echo 'vbsd running'; fi
    fi ;;
  *-c*|*stop*) ;;
  *) cat > /dev/null ;;
esac
"""
FAUX_AGE = """#!/bin/bash
while [ $# -gt 0 ]; do [ "$1" = -o ] && sortie="$2"; shift; done
exec cat > "$sortie"
"""
# Support en lecture seule ou plein : l'écriture sous @DOSSIER@ commence puis échoue.
FAUX_AGE_PLEIN = """#!/bin/bash
while [ $# -gt 0 ]; do [ "$1" = -o ] && sortie="$2"; shift; done
case "$sortie" in @DOSSIER@/*) echo debut > "$sortie"; echo "age: no space left on device" >&2; exit 1 ;; esac
exec cat > "$sortie"
"""
# Table : dossier|source|système de fichiers ; le montage le plus profond l'emporte, comme pour le vrai,
# et des montages empilés sur le même dossier donnent une ligne chacun, dans l'ordre.
FAUX_FINDMNT = """#!/usr/bin/env python3
import sys
colonne, chemin = sys.argv[sys.argv.index('-T') - 1], sys.argv[-1]
lignes = [l.rstrip('\\n').split('|') for l in open('@TABLE@')]
dessus = [l for l in lignes if l[0] == '/' or (chemin + '/').startswith(l[0] + '/')]
cible = max((l[0] for l in dessus), key=len)
for l in dessus:
    if l[0] == cible:
        print(dict(zip(('TARGET', 'SOURCE', 'FSTYPE'), l))[colonne])
"""
FAUX_LSBLK = """#!/bin/bash
case "${@: -1}" in
  /dev/mapper/racine) printf 'racine\\nsda3\\nsda\\n' ;;
  /dev/sd[a-z][0-9]) d="${@: -1}"; d="${d#/dev/}"; printf '%s\\n%s\\n' "$d" "${d%?}" ;;
  *) echo "lsblk: not a block device" >&2; exit 32 ;;
esac
"""


class Copie(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.racine = pathlib.Path(tmp.name).resolve()
        self.hub = self.racine / "hub"
        self.bin = self.racine / "bin"
        self.partage = self.racine / "partage"
        self.depot = self.racine / "depot"
        for d in ("data/backup", "backups"):
            (self.hub / d).mkdir(parents=True)
        self.bin.mkdir()
        self.depot.mkdir()
        self.outil("age", FAUX_AGE)
        self.ecrire(".env", "A=1\n")
        self.ecrire("data/backup/recipients.txt", "age1essai\n")

    def outil(self, nom, texte):
        (self.bin / nom).write_text(texte)
        (self.bin / nom).chmod(0o755)

    def ecrire(self, chemin, contenu, age_s=0):
        f = self.hub / chemin
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_bytes(contenu if isinstance(contenu, bytes) else contenu.encode())
        t = time.time() - age_s
        os.utime(f, (t, t))

    def copie_base(self, nom, texte, age_s):
        brut = subprocess.run(["gzip"], input=f"{texte}\n-- PostgreSQL database dump complete\n".encode(),
                              capture_output=True, check=True).stdout
        self.ecrire(f"backups/{nom}", brut, age_s)

    def montages(self, *lignes):
        table = self.racine / "montages"
        table.write_text("".join("|".join(map(str, x)) + "\n" for x in lignes))
        self.outil("findmnt", FAUX_FINDMNT.replace("@TABLE@", str(table)))
        self.outil("lsblk", FAUX_LSBLK)

    def regler(self, **conf):
        self.ecrire("data/backup/backup.conf", "".join(f"{k}={v}\n" for k, v in conf.items()))

    def passe(self):
        r = subprocess.run(["bash", str(SCRIPT)], capture_output=True, text=True, timeout=60,
                           env=dict(os.environ, HUB_DIR=str(self.hub), HUB_PG_DUMP="echo base-en-service",
                                    HUB_RCLONE=str(self.bin / "rclone"),
                                    PATH=f"{self.bin}:{os.environ['PATH']}"))
        self.sortie = r.stdout + r.stderr
        self.etat = json.loads((self.hub / "data/host/backup.json").read_text())
        return r.returncode

    def archives(self, dossier):
        return sorted(dossier.glob("rtkc-hub-*.tar.gz.age")) if dossier.is_dir() else []

    def locales(self):
        return self.archives(self.hub / "backups/chiffrees")

    # --- copie hors machine -------------------------------------------------------------------
    def refusee(self, dossier, motif="BACKUP_DIR_OFFSITE=1"):
        """Échec dit, pas de copie hors machine annoncée, archive gardée quand même sur place."""
        self.assertNotEqual(self.passe(), 0, self.sortie)
        self.assertFalse(self.etat["ok"])
        self.assertIsNone(self.etat["offsite_at_utc"])
        self.assertIn(motif, self.etat["error"])
        self.assertIn("ÉCHEC", self.sortie)
        self.assertEqual(self.archives(dossier), [])
        self.assertEqual(len(self.locales()), 1)
        self.assertEqual(self.etat["file"], self.locales()[0].name)

    def acceptee(self, dossier):
        self.assertEqual(self.passe(), 0, self.sortie)
        self.assertTrue(self.etat["ok"])
        self.assertEqual(self.etat["offsite_at_utc"], self.etat["at_utc"])
        self.assertEqual(len(self.archives(dossier)), 1)
        self.assertEqual(self.locales(), [])

    def test_vrais_outils_dossier_du_serveur(self):
        self.regler(BACKUP_DIR=self.partage, BACKUP_DIR_OFFSITE=1)
        self.refusee(self.partage)
        self.assertFalse(self.partage.exists(), "rien ne doit être créé sous un point de montage vide")

    def test_partage_non_monte(self):
        self.partage.mkdir()
        self.montages(("/", "/dev/sda2", "ext4"))
        self.regler(BACKUP_DIR=self.partage / "hub", BACKUP_DIR_OFFSITE=1)
        self.refusee(self.partage / "hub")

    def test_partages_reseau_montes(self):
        for source, fs in (("nas:/volume1/copies", "nfs4"), ("//nas/copies", "cifs"),
                           ("utilisateur@nas:/copies", "fuse.sshfs"), ("depot:copies", "fuse.rclone")):
            with self.subTest(fs=fs):
                cible = self.partage / fs
                cible.mkdir(parents=True)
                self.montages(("/", "/dev/mapper/racine", "ext4"), (cible, source, fs))
                self.regler(BACKUP_DIR=cible / "hub", BACKUP_DIR_OFFSITE=1)
                self.acceptee(cible / "hub")

    def test_lien_vers_un_partage_monte(self):
        self.partage.mkdir()
        (self.racine / "lien").symlink_to(self.partage)
        self.montages(("/", "/dev/sda2", "ext4"), (self.partage, "nas:/copies", "nfs4"))
        self.regler(BACKUP_DIR=self.racine / "lien", BACKUP_DIR_OFFSITE=1)
        self.acceptee(self.partage)

    def test_autre_disque_monte(self):
        self.partage.mkdir()
        self.montages(("/", "/dev/sda2", "ext4"), (self.partage, "/dev/sdb1", "ext4"))
        self.regler(BACKUP_DIR=self.partage, BACKUP_DIR_OFFSITE=1)
        self.acceptee(self.partage)

    def test_meme_disque_autre_partition(self):
        self.partage.mkdir()
        for racine in ("/dev/sda2", "/dev/mapper/racine"):
            with self.subTest(racine=racine):
                self.montages(("/", racine, "ext4"), (self.partage, "/dev/sda1", "ext4"))
                self.regler(BACKUP_DIR=self.partage, BACKUP_DIR_OFFSITE=1)
                self.refusee(self.partage)
                self.locales()[0].unlink()

    def test_disque_du_hub(self):
        self.partage.mkdir()
        self.montages(("/", "/dev/sda2", "ext4"), (self.hub, "/dev/sdb1", "ext4"), (self.partage, "/dev/sdb1", "ext4"))
        self.regler(BACKUP_DIR=self.partage, BACKUP_DIR_OFFSITE=1)
        self.refusee(self.partage)

    def test_memoire_ou_montage_automatique_en_attente(self):
        self.partage.mkdir()
        for source, fs in (("tmpfs", "tmpfs"), ("systemd-1", "autofs")):
            with self.subTest(fs=fs):
                self.montages(("/", "/dev/sda2", "ext4"), (self.partage, source, fs))
                self.regler(BACKUP_DIR=self.partage, BACKUP_DIR_OFFSITE=1)
                self.refusee(self.partage)
                self.locales()[0].unlink()

    def test_montage_automatique_servi(self):
        self.partage.mkdir()
        for source, fs, verdict in (("nas:/copies", "nfs4", self.acceptee), ("/dev/sdb1", "ext4", self.acceptee),
                                    ("/dev/sda1", "ext4", self.refusee)):
            with self.subTest(source=source):
                self.montages(("/", "/dev/sda2", "ext4"), (self.partage, "systemd-1", "autofs"), (self.partage, source, fs))
                self.regler(BACKUP_DIR=self.partage, BACKUP_DIR_OFFSITE=1)
                (self.hub / "data/host/backup.json").unlink(missing_ok=True)
                verdict(self.partage)
                for f in self.archives(self.partage):
                    f.unlink()

    def test_fuse_sur_un_dossier_du_serveur(self):
        chiffre = self.racine / "chiffre"
        for d in (self.partage, chiffre):
            d.mkdir()
        self.regler(BACKUP_DIR=self.partage, BACKUP_DIR_OFFSITE=1)
        base = (("/", "/dev/sda2", "ext4"), (self.partage, chiffre, "fuse.gocryptfs"))
        with self.subTest("dossier du disque système"):
            self.montages(*base)
            self.refusee(self.partage)
            self.locales()[0].unlink()
        with self.subTest("dossier monté sur lui-même"):
            self.montages(base[0], (self.partage, self.partage, "fuse"))
            self.refusee(self.partage)
            self.locales()[0].unlink()
        with self.subTest("dossier d'un partage réseau"):
            self.montages(*base, (chiffre, "nas:/copies", "nfs4"))
            self.acceptee(self.partage)

    def test_montage_illisible(self):
        self.outil("findmnt", "#!/bin/sh\nexit 1\n")
        self.regler(BACKUP_DIR=self.partage, BACKUP_DIR_OFFSITE=1)
        self.refusee(self.partage)

    def test_partage_absent_le_depot_distant_est_servi(self):
        self.outil("rclone", f'#!/bin/bash\n[ "$1" = copyto ] && cp "$2" "{self.depot}/"\nexit 0\n')
        self.regler(BACKUP_DIR=self.partage, BACKUP_DIR_OFFSITE=1, BACKUP_REMOTE="essai:depot")
        self.assertNotEqual(self.passe(), 0)
        self.assertFalse(self.etat["ok"])
        self.assertTrue(self.etat["remote"])
        self.assertEqual(self.etat["offsite_at_utc"], self.etat["at_utc"])
        self.assertEqual(len(self.archives(self.depot)), 1)

    def test_cle_usb_debranchee(self):
        cible = pathlib.Path("/media/essai-rtkc-cle-absente/hub")
        self.montages(("/", "/dev/sda2", "ext4"))
        self.regler(BACKUP_DIR=cible)
        self.addCleanup(lambda: [d.rmdir() for d in (cible, cible.parent) if d.is_dir() and not any(d.iterdir())])
        self.addCleanup(lambda: [f.unlink() for f in self.archives(cible)])
        self.refusee(cible, "rien n'est monté")
        self.assertFalse(cible.parent.exists())

    def test_hub_installe_sous_mnt(self):
        # Faux realpath : le dossier temporaire de l'essai est vu sous /mnt, où rien n'est monté.
        self.outil("realpath", f"""#!/bin/bash
r="$({shutil.which("realpath")} "$@")" || exit 1
case "$r" in "{self.racine}"/*) r="/mnt/essai-rtkc${{r#"{self.racine}"}}" ;; esac
echo "$r"
""")
        self.montages(("/", "/dev/sda2", "ext4"))
        for conf in ({}, {"BACKUP_DIR": "backups/chiffrees"}, {"BACKUP_DIR": self.hub / "backups/chiffrees"}):
            with self.subTest(conf=conf):
                self.regler(**conf)
                self.assertEqual(self.passe(), 0, self.sortie)
                self.assertTrue(self.etat["ok"])
                self.assertIsNone(self.etat["offsite_at_utc"])
        with self.subTest("dossier voisin, hors du hub"):
            for f in self.locales():
                f.unlink()
            self.regler(BACKUP_DIR=self.partage)
            self.refusee(self.partage, "rien n'est monté")

    def test_support_plein_ou_en_lecture_seule(self):
        self.partage.mkdir()
        self.outil("age", FAUX_AGE_PLEIN.replace("@DOSSIER@", str(self.partage)))
        self.outil("rclone", f'#!/bin/bash\n[ "$1" = copyto ] && cp "$2" "{self.depot}/"\nexit 0\n')
        self.montages(("/", "/dev/sda2", "ext4"), (self.partage, "nas:/copies", "nfs4"))
        with self.subTest("partage déclaré hors machine"):
            self.regler(BACKUP_DIR=self.partage, BACKUP_DIR_OFFSITE=1)
            self.refusee(self.partage, "impossible à écrire")
            self.assertEqual(list(self.partage.iterdir()), [], "archive partielle laissée")
            self.locales()[0].unlink()
        with self.subTest("dépôt distant servi quand même"):
            self.regler(BACKUP_DIR=self.partage, BACKUP_REMOTE="essai:depot")
            self.assertNotEqual(self.passe(), 0)
            self.assertIn("impossible à écrire", self.etat["error"])
            self.assertTrue(self.etat["remote"])
            self.assertEqual(self.etat["offsite_at_utc"], self.etat["at_utc"])
            self.assertEqual(len(self.archives(self.depot)), 1)

    def test_archive_impossible_partout(self):
        self.outil("age", "#!/bin/sh\nexit 1\n")
        self.regler(BACKUP_DIR=self.partage)
        self.assertNotEqual(self.passe(), 0)
        self.assertFalse(self.etat["ok"])
        self.assertFalse(self.etat["local"])
        self.assertEqual(self.locales(), [])

    def test_exemple_de_la_documentation(self):
        doc = (DEPOT / "docs/exploitation.md").read_text()
        exemple = doc.split("`data/backup/backup.conf` :\n   ```\n")[1].split("   ```\n")[0]
        lignes = [l.strip() for l in exemple.splitlines()]
        self.assertTrue(any(l.startswith("BACKUP_DIR=") for l in lignes))
        # Seul le dossier est remplacé : le reste du fichier est celui de la page, tel quel.
        self.ecrire("data/backup/backup.conf", "\n".join(
            l.replace("/media/usb/rtkc-hub", str(self.partage)) for l in lignes) + "\n")
        self.outil("rclone", f'#!/bin/bash\n[ "$1" = copyto ] && cp "$2" "{self.depot}/"\nexit 0\n')
        self.assertEqual(self.passe(), 0, self.sortie)
        self.assertEqual(len(self.archives(self.partage)), 1)
        self.assertTrue(self.etat["remote"])

    def test_dossier_local_ordinaire(self):
        self.regler(BACKUP_DIR=self.partage)
        self.assertEqual(self.passe(), 0, self.sortie)
        self.assertTrue(self.etat["ok"])
        self.assertIsNone(self.etat["offsite_at_utc"])
        self.assertEqual(len(self.archives(self.partage)), 1)

    # --- contenu ------------------------------------------------------------------------------
    def contenu(self):
        self.assertEqual(self.passe(), 0, self.sortie)
        return tarfile.open(self.locales()[-1], "r:gz")

    def base_de(self, archive):
        noms = [n for n in archive.getnames() if n.startswith("backups/")]
        self.assertEqual(len(noms), 1, noms)
        return subprocess.run(["gunzip"], input=archive.extractfile(noms[0]).read(),
                              capture_output=True, check=True).stdout.decode()

    def test_derniere_copie_reprise(self):
        self.copie_base("hub-20261223-0230.sql.gz", "ancienne", 90000)
        self.copie_base("hub-20261224-0230.sql.gz", "de la nuit", 3600)
        self.assertIn("de la nuit", self.base_de(self.contenu()))

    def test_base_ecartee_par_une_restauration(self):
        self.copie_base("hub-20261224-0230.sql.gz", "copie de la base écartée", 3600)
        self.copie_base("hub-avant-restauration-20261224-030000.sql.gz", "base écartée", 60)
        self.assertIn("base-en-service", self.base_de(self.contenu()))

    def appels(self):
        return [" ".join(a.split()) for a in (self.hub / "appels").read_text().splitlines()]

    def preparer_restauration(self):
        base = self.racine / "base"
        base.write_text("base écartée\n")
        self.outil("docker", FAUX_DOCKER.replace("@BASE@", str(base)))
        self.outil("sleep", '#!/bin/sh\n[ "$1" = 5 ] || exec /bin/sleep "$@"\n')
        self.copie_base("hub-20261223-0230.sql.gz", "à restaurer", 90000)
        (self.hub / "deploy").mkdir()
        shutil.copy(DEPOT / "deploy/restore.sh", self.hub / "deploy/restore.sh")
        return base

    def executer_restauration(self):
        return subprocess.run(["bash", "deploy/restore.sh", "backups/hub-20261223-0230.sql.gz"],
                              cwd=self.hub, input="oui\n", capture_output=True, text=True, timeout=60,
                              env=dict(os.environ, PATH=f"{self.bin}:{os.environ['PATH']}"))

    def restaurer(self):
        r = self.executer_restauration()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("restauration terminée", r.stdout)

    def test_relance_refusee_apres_echange(self):
        base = self.preparer_restauration()
        self.ecrire("refus-relance", "")
        r = self.executer_restauration()
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(base.read_text(), "base restaurée\n")
        self.assertNotIn("restauration terminée", r.stdout + r.stderr)
        self.assertNotIn("n'a pas été touchée", r.stderr)
        self.assertIn("Base échangée, relance incomplète", r.stderr)
        copie, = self.hub.glob("backups/hub-avant-restauration-*.sql.gz")
        self.assertIn(copie.name, r.stderr)
        self.assertEqual(self.appels().count("compose start backoffice"), 1)
        self.assertNotIn("DROP DATABASE", " ".join(self.appels()).split("RENAME TO hub;")[-1])

    def test_service_sans_conteneur(self):
        # Installation réduite : Compose déclare ppp, mais son conteneur n'a jamais été créé.
        self.preparer_restauration()
        self.ecrire("ppp-sans-conteneur", "")
        self.restaurer()
        self.assertEqual(self.appels().count("compose start backoffice"), 1)

    def test_relance_attend_la_sonde(self):
        self.preparer_restauration()
        self.ecrire("attente", "")
        self.restaurer()
        appels = self.appels()
        self.assertEqual(sum(a.startswith("inspect ") for a in appels), 2)
        self.assertEqual(appels.count("compose start backoffice"), 1)
        self.assertIn("DROP DATABASE IF EXISTS hub_remplacee", appels[-1])

    def test_relance_service_arrete_malgre_start(self):
        self.preparer_restauration()
        self.ecrire("vbsd-installe", "")
        self.ecrire("vbsd-arrete", "")
        r = self.executer_restauration()
        self.assertNotEqual(r.returncode, 0)
        self.assertNotIn("restauration terminée", r.stdout + r.stderr)
        self.assertIn("vbsd exited", r.stderr)
        self.assertIn("relance incomplète", r.stderr)

    def test_relance_de_secours_si_echange_refuse(self):
        base = self.preparer_restauration()
        self.ecrire("refus-echange", "")
        r = self.executer_restauration()
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("n'a pas été touchée", r.stderr)
        self.assertEqual(base.read_text(), "base écartée\n")
        self.assertEqual(self.appels().count("compose start backoffice"), 1)

    def test_copie_tombee_pendant_la_restauration(self):
        base = self.preparer_restauration()
        self.restaurer()
        self.assertEqual(base.read_text(), "base restaurée\n")
        self.assertTrue((self.hub / "backups/hub-20261224-0230.sql.gz").exists())
        self.assertIn("base-en-service", self.base_de(self.contenu()))
        # Le moteur du VBS, hors de COMPOSE_PROFILES, est arrêté et relancé avec les autres s'il est installé.
        self.assertIn("compose stop backoffice", self.appels())
        self.assertNotIn("vbsd", " ".join(a for a in self.appels() if " stop " in a))
        (self.hub / "vbsd-installe").touch()
        (self.hub / "appels").unlink()
        self.restaurer()
        self.assertIn("compose --profile vbs-moteur stop backoffice vbsd", self.appels())
        self.assertIn("compose --profile vbs-moteur start backoffice vbsd", self.appels())

    def test_copie_faite_apres_la_restauration(self):
        self.copie_base("hub-avant-restauration-20261223-100000.sql.gz", "base écartée", 50000)
        self.copie_base("hub-20261224-0230.sql.gz", "de la nuit", 3600)
        self.assertIn("de la nuit", self.base_de(self.contenu()))

    def test_identifiants_ssr(self):
        self.ecrire(".env.ssr", "SSR_AUTH_ESSAI=x:y\n")
        self.assertIn(".env.ssr", self.contenu().getnames())

    def test_calibration_volumineuse(self):
        self.ecrire("data/antex/robot.atx", bytes(20 << 20))
        self.ecrire("data/antex/igs20.atx", "publique")
        noms = self.contenu().getnames()
        self.assertIn("data/antex/robot.atx", noms)
        self.assertNotIn("data/antex/igs20.atx", noms)

    def test_fichier_ecarte_annonce(self):
        self.ecrire("data/decipede/journal.bin", bytes(5 << 20))
        self.ecrire("data/decipede/firmware/fw.bin", bytes(5 << 20))
        self.assertNotIn("data/decipede/journal.bin", self.contenu().getnames())
        self.assertIn("data/decipede/journal.bin", self.sortie)
        self.assertNotIn("fw.bin", self.sortie)


if __name__ == "__main__":
    unittest.main()
