#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Relevé des programmes extérieurs (programmes.py), avec de fausses réponses de Docker et de Debian."""
import json
import pathlib
import runpy
import shutil
import subprocess
import tempfile
import unittest

ICI = pathlib.Path(__file__).resolve().parent
DEPOT = ICI.parent.parent
m = runpy.run_path(str(ICI / "programmes.py"))
SECRET = "mot-de-passe-factice"
APT = '''APT::Periodic::Update-Package-Lists "1";
APT::Periodic::Unattended-Upgrade "1";
Unattended-Upgrade::Origins-Pattern "";
Unattended-Upgrade::Origins-Pattern:: "origin=Debian,codename=${distro_codename}-security,label=Debian-Security";
'''


class Machine:
    """Réponses de docker, apt-config, dpkg-query et systemctl ; docker=False : Docker ne répond pas."""

    def __init__(self, hub, docker=True):
        self.hub, self.docker, self.liste, self.tops, self.images, self.appels = hub, docker, [], {}, {}, []
        self.apt, self.paquet, self.minuteur = APT, "ii ", "active\n"

    def ajouter(self, service, image, env=(), etat="running", dossier=None, top="", **etiquettes):
        i = f"{len(self.liste) + 1:064x}"
        self.liste.append({"Id": i, "State": {"Status": etat}, "Config": {
            "Image": image, "Env": ["DB_PASSWORD=" + SECRET, *env], "Labels": {
                "com.docker.compose.service": service, "com.docker.compose.project.working_dir": str(dossier or self.hub),
                "org.opencontainers.image.version": "24.04", **etiquettes}}})
        self.tops[i] = "PID COMMAND\n" + top

    def __call__(self, c):
        self.appels.append(c)
        if c[0] == "docker" and not self.docker:
            return None
        if c[:2] == ["docker", "ps"]:
            return "\n".join(x["Id"] for x in self.liste)
        if c[:2] == ["docker", "inspect"]:
            return json.dumps(self.liste)
        if c[:2] == ["docker", "top"]:
            return self.tops[c[2]]
        if c[:3] == ["docker", "image", "inspect"]:
            return json.dumps([{"Config": {"Env": self.images[c[3]]}}]) if c[3] in self.images else None
        return {"apt-config": self.apt, "dpkg-query": self.paquet, "systemctl": self.minuteur}[c[0]]


class ProgrammesTest(unittest.TestCase):
    def test_decision_pare_feu(self):
        # Exécuter uniquement l'écriture du réglage, sur un fichier temporaire.
        lignes = (DEPOT / "deploy/install.sh").read_text().splitlines()
        extrait = "\n".join(l for l in lignes if l.startswith(("envset() ", "envset HUB_FIREWALL_EXPECTED ")))
        env = self.hub / ".env"
        shutil.copy(DEPOT / ".env.example", env)
        for hors_hub in (0, 1, 0):
            subprocess.run(["bash", "-eu", "-c", f"NO_FW={hors_hub}\n{extrait}"], cwd=self.hub, check=True)
            regles = [l for l in env.read_text().splitlines() if l.startswith("HUB_FIREWALL_EXPECTED=")]
            self.assertEqual(regles, [f"HUB_FIREWALL_EXPECTED={1 - hors_hub}"])

    def test_pare_feu_a_la_mise_a_jour(self):
        # Exécuter uniquement le passage de update.sh, racine remplacée par un dossier temporaire.
        texte = (DEPOT / "deploy/update.sh").read_text()
        debut, fin = texte.find("# --- Pare-feu attendu ? ---"), texte.find("# --- fin du pare-feu attendu ---")
        self.assertTrue(0 <= debut < fin, "passage du pare-feu absent de update.sh")
        machine = self.hub / "machine"
        extrait = texte[debut:fin].replace("/usr/local/sbin", f"{machine}/sbin").replace("/etc/systemd/system", f"{machine}/unites")
        shutil.copytree(DEPOT / "deploy/host", self.hub / "deploy/host", dirs_exist_ok=True)
        env = self.hub / ".env"
        for pose, avant, attendu in (("sbin/rtkc-pare-feu", "", ["1"]), ("unites/rtkc-pare-feu.service", "", ["1"]),
                                     (None, "", []), ("sbin/rtkc-pare-feu", "HUB_FIREWALL_EXPECTED=0\n", ["0"])):
            shutil.rmtree(machine, ignore_errors=True)
            (machine / "sbin").mkdir(parents=True)
            (machine / "unites").mkdir()
            if pose:
                (machine / pose).touch()
            env.write_text("AUTRE=1\n" + avant)
            subprocess.run(["bash", "-euo", "pipefail", "-c", extrait], cwd=self.hub, check=True)
            lu = [l.split("=", 1)[1] for l in env.read_text().splitlines() if l.startswith("HUB_FIREWALL_EXPECTED=")]
            self.assertEqual(lu, attendu, f"{pose} {avant!r}")

    def setUp(self):
        self.t = tempfile.TemporaryDirectory()
        self.addCleanup(self.t.cleanup)
        self.hub = pathlib.Path(self.t.name)
        for f in ("docker-compose.yml", "tiers/vbsd/Dockerfile", "deploy/frontal/Dockerfile"):
            (self.hub / f).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(DEPOT / f, self.hub / f)
        # Fixer les deux étiquettes flottantes de la simulation, même après
        # épinglage des images de production.
        compose = self.hub / "docker-compose.yml"
        import re
        contenu = re.sub(r"postgres:19[.0-9]*(?:@sha256:[0-9a-f]{64})?", "postgres:19", compose.read_text())
        compose.write_text(re.sub(r"mongo:7[.0-9]*(?:@sha256:[0-9a-f]{64})?", "mongo:7", contenu))
        self.machine = Machine(self.hub)

    def lire(self):
        r = m["relever"](str(self.hub), self.machine)
        self.assertNotIn(SECRET, json.dumps(r))
        self.assertEqual([i["id"] for i in r["items"]],
                         ["postgresql", "mongodb", "ginan", "open-meteo", "nginx", "certbot", "vbsd", "mrtklib"])
        return r["debian_auto"], {i["id"]: (i["state"], i["version"], i["source"], i["by"]) for i in r["items"]}

    def test_le_depot_donne_une_version_a_chaque_programme(self):
        r = m["relever"](str(DEPOT), Machine(DEPOT, docker=False))
        for i in r["items"]:
            self.assertTrue(i["version"], i)
            service = {"postgresql": "db", "mongodb": "ginan-mongo"}.get(i["id"])
            gestion = "image" if service and "@" not in m["images_retenues"](DEPOT)[service][0] else "hub"
            self.assertEqual((i["state"], i["source"], i["by"]), (None, "planned", gestion), i)

    def test_ce_qui_tourne_passe_avant_ce_qui_est_prevu(self):
        self.machine.ajouter("db", "postgres:19", ["GOSU_VERSION=1.20", "PG_MAJOR=19", "PG_VERSION=19.0-2.pgdg13+1"])
        self.machine.ajouter("ginan-mongo", "mongo:7", ["MONGO_MAJOR=7.0", "MONGO_VERSION=7.0.50"])
        self.machine.ajouter("ginan", "gnssanalysis/ginan:v4.1.3", top="1 entrypoint.sh\n9 pea\n")
        self.machine.ajouter("frontal", "rtkc-hub/frontal:local", ["NGINX_VERSION=1.30.9"])
        self.machine.ajouter("certbot", "certbot/certbot:v5.12.1", ["PYTHON_VERSION=3.14.10"])
        r = self.lire()[1]
        self.assertEqual(r["postgresql"], ("on", "19.0", "running", "image"))
        self.assertEqual(r["mongodb"], ("on", "7.0.50", "running", "image"))
        self.assertEqual(r["ginan"], ("on", "4.1.3", "running", "hub"), "jamais l'étiquette 24.04 d'Ubuntu")
        self.assertEqual(r["nginx"], ("on", "1.30.9", "running", "hub"))
        self.assertEqual(r["certbot"], ("on", "5.12.1", "running", "hub"))
        self.assertEqual(r["open-meteo"][0], "off")
        self.assertEqual(r["open-meteo"][2], "planned")

    def test_pause_et_redemarrage(self):
        self.machine.ajouter("ginan-mongo", "mongo:7", ["MONGO_VERSION=7.0.9"], etat="restarting")
        self.machine.ajouter("ginan", "gnssanalysis/ginan:v4.1.3", etat="paused")
        r = self.lire()[1]
        self.assertEqual(r["mongodb"][:3], ("restarting", "7.0.9", "container"))
        self.assertEqual(r["ginan"][:3], ("paused", "4.1.3", "container"))
        self.assertFalse(any(c[:2] == ["docker", "top"] for c in self.machine.appels))

    def test_image_complete_ou_majeure(self):
        compose = self.hub / "docker-compose.yml"
        for image, attendu in (("19", "image"), ("19.1@sha256:" + "a" * 64, "hub")):
            compose.write_text("services:\n  db:\n    image: postgres:" + image + "\n")
            self.assertEqual(self.lire()[1]["postgresql"][3], attendu)

    def test_vbsd_au_repos_en_marche_et_arrete(self):
        for top, attendu in (("1 vbsd-entrypoint\n", "idle"), ("1 vbsd-entrypoint\n8 vbsd\n", "on")):
            self.machine.liste.clear()
            self.machine.ajouter("vbsd", "rtkc-hub/vbsd:local", top=top)
            r = self.lire()[1]
            self.assertEqual((r["vbsd"][0], r["mrtklib"][0]), (attendu, attendu))
            self.assertRegex(r["vbsd"][1], r"^[0-9a-f]{12}$")
        self.machine.liste[0]["State"]["Status"] = "exited"
        self.assertEqual(self.lire()[1]["vbsd"][0], "off")

    def test_nom_de_version_de_mrtklib_seulement_pour_ce_commit(self):
        commit = m["re"].search(r"MRTKLIB_COMMIT=(\w+)", (self.hub / "tiers/vbsd/Dockerfile").read_text())[1]
        self.assertEqual(self.lire()[1]["mrtklib"][1], commit[:12])
        for chemin in ("tiers/versions/mrtklib.ORIGINE", "tiers/mrtklib/ORIGINE"):
            f = self.hub / chemin
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_text(f"etiquette=v9.9.9\ncommit={'0' * 40}\n")
            self.assertEqual(self.lire()[1]["mrtklib"][1], commit[:12])
            f.write_text(f"etiquette=v9.9.9\ncommit={commit}\n")
            self.assertEqual(self.lire()[1]["mrtklib"][1], "9.9.9")
            f.unlink()

    def test_autre_hub_et_conteneur_de_passage_ignores(self):
        self.machine.ajouter("db", "postgres:15", ["PG_VERSION=15.1-1"], dossier="/ailleurs")
        self.machine.ajouter("db", "postgres:16", ["PG_VERSION=16.1-1"], **{"com.docker.compose.oneoff": "True"})
        self.assertEqual(self.lire()[1]["postgresql"], ("off", "19", "planned", "image"))

    def test_programme_arrete_dont_l_image_est_la(self):
        self.machine.images["postgres:19"] = ["PG_VERSION=19.1-1.pgdg13+1", "DB_PASSWORD=" + SECRET]
        self.assertEqual(self.lire()[1]["postgresql"], ("off", "19.1", "planned", "image"))

    def test_image_choisie_dans_env(self):
        (self.hub / ".env").write_text(f"DB_PASSWORD={SECRET}\nGINAN_IMAGE=prive/ginan:essai # copie\nHUB_POSTGRES_IMAGE='postgres:17'\nHUB_METEO_IMAGE=\n")
        r = self.lire()[1]
        self.assertEqual(r["ginan"], ("off", None, None, "setting"), "image sans numéro : version inconnue")
        self.assertEqual(r["postgresql"], ("off", "17", "planned", "setting"))
        self.assertEqual(r["open-meteo"][3], "hub")

    def test_image_en_marche_differente_sans_numero_est_inconnue(self):
        self.machine.ajouter("open-meteo", "prive/open-meteo:latest")
        self.assertEqual(self.lire()[1]["open-meteo"], ("on", None, None, "hub"))

    def test_debian(self):
        self.assertIs(self.lire()[0], True)
        for cle, valeur, attendu in (("apt", None, None), ("minuteur", None, None), ("minuteur", "inactive\n", False), ("paquet", None, False),
                                     ("paquet", "rc ", False), ("apt", APT.replace('Upgrade "1"', 'Upgrade "0"'), False),
                                     ("apt", APT + 'APT::Periodic::Enable "0";\n', False),
                                     ("apt", APT.replace("-security", "").replace("-Security", ""), False)):
            avant = getattr(self.machine, cle)
            setattr(self.machine, cle, valeur)
            self.assertIs(self.lire()[0], attendu, (cle, valeur))
            setattr(self.machine, cle, avant)

    def test_lecture_seule_et_dossier_vide(self):
        self.lire()
        for c in self.machine.appels:
            self.assertIn(c[1] if c[0] == "docker" else c[0], ("ps", "inspect", "top", "image", "apt-config", "dpkg-query", "systemctl"))
        with tempfile.TemporaryDirectory() as vide:
            r = m["relever"](vide, Machine(vide))
            self.assertTrue(all(i["version"] is None and i["state"] == "off" for i in r["items"]))

    def test_script_seul(self):
        r = subprocess.run(["python3", "-I", str(ICI / "programmes.py"), str(self.hub)], capture_output=True, text=True, timeout=120)
        self.assertEqual((r.returncode, r.stderr), (0, ""))
        self.assertEqual(len(json.loads(r.stdout)["items"]), 8)

    def test_script_de_la_machine(self):
        """Le vrai rtkc-hub-host.sh, commandes du système remplacées : « programs » arrive dans updates.json,
        et un relevé des programmes raté n'empêche pas le reste d'être écrit."""
        shutil.copytree(DEPOT / "deploy", self.hub / "deploy", dirs_exist_ok=True)
        bin_ = self.hub / "bin"
        bin_.mkdir()
        doublures = dict.fromkeys(("apt-get", "systemctl", "journalctl", "smartctl", "vcgencmd"), "exit 0")
        doublures["docker"] = "case \"$1\" in ps) exit 0;; esac; exit 1"
        doublures["nft"] = "exit 1"
        doublures["apt-config"] = "cat <<'FIN'\n" + APT + "FIN"
        for nom, corps in doublures.items():
            (bin_ / nom).write_text("#!/bin/sh\n" + corps + "\n")
            (bin_ / nom).chmod(0o755)
        env = {"PATH": f"{bin_}:/usr/sbin:/usr/bin:/sbin:/bin", "HOME": self.t.name, "HUB_DIR": str(self.hub)}

        def passer():
            r = subprocess.run(["bash", str(self.hub / "deploy/host/rtkc-hub-host.sh")], capture_output=True, text=True, env=env, timeout=120)
            return json.loads((self.hub / "data/host/updates.json").read_text()), r.stderr

        (self.hub / ".env").write_text("HUB_FIREWALL_EXPECTED=1\n")
        maj, _ = passer()
        self.assertEqual(maj["firewall"], "unknown")
        (bin_ / "nft").write_text("#!/bin/sh\n[ \"$*\" = 'list tables' ] || exit 1\necho 'table inet autre'\n")
        self.assertEqual(passer()[0]["firewall"], "absent")
        (bin_ / "nft").write_text("#!/bin/sh\necho 'table inet rtkc'\n")
        retour = '#!/bin/sh\nif [ "$1" = is-active ]; then echo inactive; exit 3; fi\n'
        (bin_ / "systemctl").write_text(retour + "echo disabled\nexit 1\n")
        self.assertEqual(passer()[0]["firewall"], "temporary")
        (bin_ / "systemctl").write_text(retour + "echo enabled\n")
        self.assertEqual(passer()[0]["firewall"], "enabled")
        (bin_ / "systemctl").write_text('#!/bin/sh\nif [ "$1" = is-active ]; then echo active; else echo enabled; fi\n')
        self.assertEqual(passer()[0]["firewall"], "temporary")
        (self.hub / ".env").write_text("")
        self.assertEqual(passer()[0]["firewall"], "unknown")
        (self.hub / ".env").write_text("HUB_FIREWALL_EXPECTED=0\n")
        (bin_ / "nft").write_text("#!/bin/sh\nexit 1\n")
        self.assertEqual(passer()[0]["firewall"], "unmanaged")
        ids = ["postgresql", "mongodb", "ginan", "open-meteo", "nginx", "certbot", "vbsd", "mrtklib"]
        self.assertEqual([(i["id"], i["state"], i["by"]) for i in maj["programs"]["items"]],
                         [(nom, "off", "image" if nom in ("postgresql", "mongodb") else "hub") for nom in ids])
        for corps in ("import sys\nsys.exit(1)\n", "print('[1, 2')\n", "print('[]')\n", "print('{\"a\": \"' + 'x' * 300000 + '\"}')\n"):
            (self.hub / "deploy/host/programmes.py").write_text(corps)
            maj, erreurs = passer()
            self.assertNotIn("programs", maj, corps[:30])
            self.assertIn("reboot_required", maj)
            self.assertIn("programmes utilisés : relevé absent ou illisible", erreurs)


if __name__ == "__main__":
    unittest.main()
