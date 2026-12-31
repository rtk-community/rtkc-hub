#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Essais sans Docker, sans requête réseau ni palier. Données éphémères fabriquées."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ICI = Path(__file__).resolve().parent


class Banc(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.d = Path(tmp.name)

    def ecrire(self, nom, contenu):
        f = self.d / nom
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text(str(contenu), encoding="utf-8")
        return f

    def groupe(self, version, quota, memoire, driver):
        v2 = version == 2
        parent = self.d / "cg" / ("essai.slice" if driver == "systemd" else "essai")
        feuille = parent / ("docker-test.scope" if driver == "systemd" else "test")
        racine = parent.parent
        controles = "cpu,cpuacct,cpuset,memory,pids"
        self.ecrire("self/mountinfo", f"9 1 0:1 / {racine} rw - " +
                    ("cgroup2 cgroup rw" if v2 else "cgroup cgroup rw," + controles))
        self.ecrire("1/cgroup", ("0::" if v2 else "3:" + controles + ":") + "/" + str(feuille.relative_to(racine)))
        for d, q, m in [(parent, quota, memoire), (feuille, 400000, 8 << 30)]:
            if v2:
                self.ecrire(d / "cpu.max", f"{q} 100000")
                self.ecrire(d / "memory.max", m)
                self.ecrire(d / "cpuset.cpus.effective", "0-2,4")
            else:
                self.ecrire(d / "cpu.cfs_quota_us", q)
                self.ecrire(d / "cpu.cfs_period_us", 100000)
                self.ecrire(d / "memory.limit_in_bytes", m)
                self.ecrire(d / "cpuset.cpus", "0-2,4")
        return feuille

    def test_v1_v2(self):
        import ressources as r
        for v in (1, 2):
            for driver in ("systemd", "cgroupfs"):
                with self.subTest(version=v, pilote=driver):
                    f = self.groupe(v, 150000, 4 << 30, driver)
                    self.ecrire(f / "cpu.stat", "usage_usec 5000000\nnr_throttled 2\nthrottled_usec 30\nthrottled_time 30000")
                    self.ecrire(f / "cpuacct.usage", 5000000000)
                    self.ecrire(f / ("memory.current" if v == 2 else "memory.usage_in_bytes"), 1234)
                    self.ecrire(f / "memory.stat", "rss 135\nanon 146")
                    groupes = r.chemins(self.d, 1)
                    self.assertEqual(r.cpu_ns(groupes["cpuacct"]), 5000000000)
                    self.assertEqual(r.bridage(v, f)["duree_ns"], 30000)
                    self.assertEqual(r.memoire(groupes["memory"])["propre_octets"], 146 if v == 2 else 135)
                    cap = r.capacite(groupes, {1, 2, 3})
                    self.assertEqual(cap["coeurs"], 1.5)
                    self.assertEqual(cap["processeurs"], [1, 2])
                    self.assertEqual(cap["plafond_octets"], 4 << 30)
                    self.groupe(v, "max" if v == 2 else -1, "max" if v == 2 else 16 << 30, driver)
                    cap = r.capacite(groupes, {0, 4})
                    self.assertEqual(cap["coeurs"], 2)
                    self.assertEqual(cap["plafond_octets"], 8 << 30)

    def test_hybride_et_parent_masque(self):
        import ressources as r
        f = self.groupe(2, 50000, "max", "systemd")
        m = self.d / "v1"
        p = self.d / "self/mountinfo"
        self.ecrire(p, p.read_text() + f"\n10 1 0:2 / {m} rw - cgroup cgroup rw,memory")
        self.ecrire("1/cgroup", "0::/essai.slice/docker-test.scope\n1:memory:/x")
        self.ecrire(m / "x/memory.limit_in_bytes", 185)
        g = r.chemins(self.d, 1)
        self.assertEqual(r.capacite(g, {0})["plafond_octets"], 185)
        (f.parent / "cpu.max").unlink()
        with self.assertRaises(OSError):
            r.capacite(g, {0})
        self.ecrire(p, p.read_text().replace("0:2 / ", "0:2 /cache "))
        with self.assertRaises(ValueError):
            r.chemins(self.d, 1)

    def test_collecteur(self):
        import ressources as r
        from unittest.mock import patch
        f = self.groupe(2, 150000, 4096, "systemd")
        self.ecrire("stat", "cpu 1 1 0 2 0 0 0\ncpu0 1 1 0 2 0 0 0")
        self.ecrire("1/stat", "1 (test) S " + "0 " * 10 + "200 50 " + "0 " * 6 + "42 0 2")
        self.ecrire(f / "cpu.stat", "usage_usec 0")
        self.ecrire(f / "memory.current", "12")
        self.ecrire(f / "memory.stat", "anon 8")
        self.ecrire(f.parent / "cpu.stat", "nr_throttled 1\nthrottled_usec 8")
        with patch.object(r, "conteneurs", return_value=[["1", "0", "false", "running"]]), \
                patch.object(os, "sched_getaffinity", return_value={0}):
            ids = {k: k for k in r.HUB}
            p = r.echantillon(ids, [], "essai.slice", self.d)
            self.assertEqual(p["indisponibles"], [])
            self.assertEqual(p["allocation"], [2, 4])
            self.assertEqual(p["conteneurs"], [2, 4])
            self.assertEqual(p["cpus_conteneurs"], [0])
            self.assertTrue(all(x["mono_ns"] > 0 for x in p["services"].values()))
            self.assertEqual(p["bridage"]["duree_ns"], 8000)
            self.assertEqual(p["services"]["db"]["cpu_ns"], 0)
            (f / "cpu.stat").unlink()
            p = r.echantillon(ids, [], "essai.slice", self.d)
            self.assertIsNone(p["services"]["db"]["cpu_ns"])
            self.assertTrue(p["indisponibles"])

    def test_generateur(self):
        import ressources as r
        for v in (1, 2):
            f = self.groupe(v, 120000, 2048, "systemd")
            g = r.chemins(self.d, 1)
            _, racine, _ = g["cpu"]
            g["cpu"] = (v, racine, racine)
            self.assertEqual(r.capacite(g, {0, 1}, generateur=True)["coeurs"], 2)
            with self.assertRaises(ValueError):
                r.capacite(g, {0})
        g = r.chemins(self.d, 1)
        (f / "cpu.max").unlink()
        (f / "memory.max").unlink()
        self.ecrire(f.parent / "cgroup.subtree_control", "cpuset")
        cap = r.capacite(g, {0, 1}, generateur=True)
        self.assertEqual((cap["coeurs"], cap["plafond_octets"]), (1.2, 2048))
        self.ecrire(f.parent / "cgroup.subtree_control", "cpu")
        with self.assertRaises(OSError):
            r.capacite(g, {0}, generateur=True)

    def test_memoires(self):
        import ressources as r
        self.ecrire("meminfo", "MemTotal: 20 kB\nMemAvailable: 4 kB\nSwapFree: 1 kB")
        self.assertEqual(r.memoire_hote(self.d)["MemAvailable"], 4096)
        for v in (1, 2):
            f = self.groupe(v, 100000, 4096, "systemd")
            self.ecrire(f.parent / "pids.current", 42)
            self.ecrire(f.parent / ("memory.current" if v == 2 else "memory.usage_in_bytes"), 1024)
            self.ecrire(f.parent / "memory.high", "max")
            self.ecrire(f.parent / ("memory.events" if v == 2 else "memory.failcnt"), "oom 3" if v == 2 else "2")
            x = r.complement(r.chemins(self.d, 1), True)
            self.assertEqual(x["taches"], 42)
            self.assertEqual(x["memoire_octets"], 1024)
            self.assertEqual(x["evenements"], {"oom": 3} if v == 2 else {"failcnt": 2})
            self.assertEqual(x["memory.high"], "max" if v == 2 else None)

    def test_sources(self):
        f = self.ecrire("docker", '#!/bin/sh\n[ "$*" = "top x-sources -eo pid,comm" ] || exit 1\n'
                       'printf "PID COMMAND\\n10 gnss-sim\\n11 python\\n12 gnss-sim\\n"\nexit "$CODE"\n')
        f.chmod(0o700)
        texte = (ICI / "palier.sh").read_text(encoding="utf8")
        extrait = texte[texte.index("VIVANTES=0"):texte.index("FLUX=$(curl", texte.index("VIVANTES=0"))]
        for code, attendu in (("0", "2"), ("1", "indisponible")):
            env = dict(os.environ, PATH=str(self.d) + ":" + os.environ["PATH"], CODE=code, P="x", N="2")
            self.assertEqual(subprocess.check_output(["bash", "-ec", extrait + 'printf %s "$VIVANTES"'],
                                                     env=env, text=True), attendu)

    def test_cadence(self):
        import ressources as r
        for t in (4, 6):
            r.reguliere([{"mono_ns": i*t*10**9} for i in range(3)], 10)
            with self.assertRaises(ValueError):
                r.reguliere([{"mono_ns": i*t*10**9} for i in range(4)], 15)
        self.donnees()
        self.points[1]["mono_ns"] = 59900000000
        self.points[2]["mono_ns"] = 60000000000
        self.executer(4)
        self.donnees()
        self.points[1]["services"]["qc"]["mono_ns"] = 6000000001
        self.executer(4)
        self.donnees()
        self.points[1]["services"]["qc"]["mono_ns"] = 4000000000
        self.assertEqual(self.executer(0)["services"]["qc"]["coeur_pct_max_intervalle"], 62.5)

    def test_reprises(self):
        for i in (0, 3):
            self.donnees()
            del self.detail[i]["coupure_max_ms"], self.detail[i]["coupures_plus_10s"]
            self.detail[i].update(reconnexions=1, reconnexion_ms_max=45)
            self.assertEqual(self.executer(4)["coupures"]["reconnexion_ms_max"], 45)
            self.detail[i].update(coupures_plus_10s=1, coupure_max_ms=11000)
            self.assertEqual(self.executer(1)["coupures"]["plus_de_10s"], 1)

    def test_preuves(self):
        self.donnees()
        self.flotte["rovers"] -= 1
        self.assertIn("effectif de la flotte", self.executer(4)["indisponibles"])
        self.donnees()
        self.ecrire("bornes-sql.txt", "10 23")
        self.assertIn("horloge SQL incohérente", self.executer(4)["indisponibles"])
        self.ecrire("bornes-sql.txt", "10 20")
        self.ecrire("defauts-banc.txt", "1")
        self.assertIn("générateur arrêté en erreur", self.executer(4)["indisponibles"])

    def test_exception(self):
        self.ecrire("ressources.jsonl", '{"services":{},"indisponibles":1}\n')
        p = subprocess.run([sys.executable, "-B", str(ICI / "bilan.py"), "--dossier", str(self.d),
                            "--n", "0", "--usagers", "0", "--machine", "serveur", "--mesure", "10"],
                           capture_output=True)
        self.assertEqual(p.returncode, 4)
        self.assertIn(b"non concluant", p.stderr)

    def test_ticks(self):
        import ressources as r
        self.ecrire("9/stat", "9 (a b) c) S " + "0 " * 10 + "200 50 " + "0 " * 6 + "42 0 2")
        for hz in (100, 250):
            p = r.processus(self.d, 9, hz)
            self.assertEqual(p["identite"], [9, 42])
            self.assertEqual(p["cpu_ns"], 250 * 10**9 // hz)
            self.assertEqual(p["memoire_octets"], 2 * os.sysconf("SC_PAGE_SIZE"))

    def donnees(self, n=100):
        self.n = n
        self.qc = n
        self.options = dict(qc=n, connexions=7, taille0=30, taille1=60, flux=n, processus_sources=n)
        self.ecrire("tables-0.txt", "a 30")
        self.ecrire("tables-1.txt", "a 60")
        self.ecrire("alertes.txt", "")
        self.ecrire("creation.json", '{"duree_s": 1}')
        noms = ["db", "caster", "backoffice", "qc"]
        self.ecrire("journaux.txt", "".join(f"{nom} 0\n" for nom in noms))
        if n:
            noms += ["sources", "rovers", "stations-0", "usagers"]
        if n >= 1000:
            noms.append("stations-1")
        self.points = []
        for i in range(3):
            s = {k: dict(mono_ns=i*5000000000, identite=[j, 42], capacite={"coeurs": 2}, cpu_ns=2500000000*i,
                         memoire_octets=[30, 60, 50][i], propre_octets=20,
                         etat="running", redemarrages=0, arret_memoire="false") for j, k in enumerate(noms)}
            self.points.append(dict(services=s, mono_ns=i*5000000000, utc_ns=i*5000000000, affinite=[0, 1],
                                    machine=[10*i, 100*i], allocation=[20*i, 100*i],
                                    bridage=dict(periodes=i, duree_ns=i*1000), indisponibles=[]))
        self.flotte = dict(rovers=n, jamais_connectes=0, sans_rtcm=0, interrompus=0, erreurs={},
                           reconnexions=0, connexion_ms={}, premier_rtcm_ms={}, age_correction_ms={"p99": 3000})
        routes = ["liste des bases", "alertes", "détail d'une base", "/health", "status", "generations",
                  "fleet-context", "position-check", "events (attente 30 s)"]
        self.temps = {k: dict(appels=100, p95_ms=1000, p99_ms=3000, erreurs_pct=0.099) for k in routes}
        self.temps[routes[-1]]["p95_ms"] = 30000
        self.detail = [dict(id=i, connexions=1, premier_rtcm_ms=10, coupures=0, coupures_reseau=0,
                            coupures_plus_10s=0, coupure_max_ms=0, reconnexions=0, interrompu=False, erreurs={}) for i in range(n)]

    def executer(self, attendu):
        self.ecrire("ressources.jsonl", "".join(json.dumps(p) + "\n" for p in self.points))
        self.ecrire("temps.json", json.dumps(self.temps))
        self.ecrire("rapport-flotte.json", json.dumps({"global": self.flotte}))
        self.ecrire("detail.jsonl", "".join(json.dumps(p) + "\n" for p in self.detail))
        args = [sys.executable, "-B", str(ICI / "bilan.py"), "--dossier", str(self.d), "--n", str(self.n),
                "--usagers", "5", "--machine", "serveur", "--mesure", "10"]
        for cle, v in self.options.items():
            args.extend(["--" + cle.replace("_", "-"), str(v)])
        r = subprocess.run(args, capture_output=True, text=True, encoding="utf-8")
        self.assertEqual(r.returncode, attendu, r.stdout + r.stderr)
        self.assertFalse(r.stderr)
        b = json.loads((self.d / "bilan.json").read_text(encoding="utf-8"))
        self.assertIn("qualite", b)
        if b["indisponibles"]:
            self.assertIn("indisponible", r.stdout)
        return b

    def test_ressources_et_repos(self):
        self.donnees()
        b = self.executer(0)
        self.assertEqual(b["hub_coeur_pct"], 200)
        for k in ("rovers", "sources", "stations-0", "usagers"):
            self.assertEqual(b["services"][k]["coeur_pct"], 50)
            self.assertEqual(b["services"][k]["memoire_moyenne_octets"], 50)
        self.donnees(0)
        self.assertIsNone(self.executer(0)["qc"]["pct"])
        self.ecrire("alertes.txt", "hub:qc_stalled critical 1")
        self.executer(1)

    def test_absence_et_echec(self):
        for cle in ("cpu_ns", "identite", "memoire_octets"):
            self.donnees()
            del self.points[1]["services"]["sources"][cle]
            self.assertIsNone(self.executer(4)["services"]["sources"])
        self.points[-1]["services"]["db"]["redemarrages"] = 1
        self.assertEqual(self.executer(1)["qualite"], "non concluant")
        self.donnees()
        del self.options["connexions"]
        self.assertIsNone(self.executer(4)["connexions"])
        self.options["qc"] = 94
        self.executer(1)

    def test_rupture_de_serie(self):
        for cle, valeur in (("cpu_ns", 1), ("identite", [1, 55]), ("capacite", {"coeurs": 1})):
            self.donnees()
            self.points[-1]["services"]["stations-0"][cle] = valeur
            self.executer(4)
        self.donnees()
        self.points[1]["mono_ns"] = 0
        self.executer(4)
        self.donnees()
        del self.points[1]["services"]["qc"]
        self.executer(4)

    def test_frontieres(self):
        for x in (-1, 0, 1):
            self.donnees()
            self.options["qc"] = 95 + x
            self.executer(1 if x < 0 else 0)
            for route, champ, seuil in (("status", "p95_ms", 1000), ("/health", "p95_ms", 1000),
                                         ("/health", "p99_ms", 3000)):
                self.donnees()
                self.temps[route][champ] = seuil + x
                self.executer(1 if x > 0 else 0)
            self.donnees()
            self.flotte["age_correction_ms"]["p99"] = 3000 + x
            self.executer(1 if x > 0 else 0)
            self.donnees()
            self.temps["events (attente 30 s)"]["erreurs_pct"] = (100 + x) / 1000
            self.executer(1 if x >= 0 else 0)
            self.donnees()
            self.points[1]["machine"] = [85, 100]
            self.points[-1]["machine"] = [170 + x, 200]
            self.executer(3 if x >= 0 else 0)
            self.donnees()
            self.points[-1]["services"]["usagers"]["cpu_ns"] = (85 + x) * 10**8
            self.executer(3 if x >= 0 else 0)

    def test_tous_coupes(self):
        self.donnees()
        for r in self.detail:
            r.update(coupures_plus_10s=1, coupure_max_ms=20000)
        self.assertTrue(self.executer(1)["rovers"]["critere_script"])
        self.detail[0].pop("coupure_max_ms")
        self.assertEqual(self.executer(1)["qualite"], "non concluant")

    def test_silence_non_mesure(self):
        self.donnees()
        for r in self.detail:
            del r["coupure_max_ms"], r["coupures_plus_10s"]
        self.assertIsNone(self.executer(4)["coupures"]["plus_de_10s"])

    def test_boucle_rovers(self):
        for x in (-1, 0, 1):
            self.donnees()
            self.points[-1]["services"]["rovers"]["cpu_ns"] = (85 + x) * 10**8
            self.executer(3 if x >= 0 else 0)

    def test_processeurs_partages(self):
        for commun in (False, True):
            for x in (-1, 0, 1):
                self.donnees()
                for i, p in enumerate(self.points):
                    p.update(cpus_conteneurs=[0, 1], conteneurs=[(85+x)*i, 100*i])
                    for nom in ("db", "caster", "backoffice", "qc", "sources", "rovers"):
                        p["services"][nom]["capacite"]["processeurs"] = [
                            0 if commun or nom not in ("sources", "rovers") else 1]
                self.executer(3 if commun and x >= 0 else 0)

    def test_oom_kill(self):
        for service in ("db", None):
            self.donnees()
            for p in self.points:
                t = p["services"][service] if service else p
                t["complements" if service else "groupe_commun"] = {"evenements": {"oom_kill": 2}}
            self.executer(0)
            t["complements" if service else "groupe_commun"]["evenements"]["oom_kill"] += 1
            self.executer(1)

    def test_revision(self):
        self.donnees()
        self.options["revision"] = "ab" * 20
        self.assertEqual(self.executer(0)["revision"], "ab" * 20)

    def test_avant_mesure(self):
        # Exercer uniquement la sortie du pilote, dans un répertoire temporaire.
        texte = (ICI / "palier.sh").read_text()
        fin = texte[texte.index("demonter()"):texte.index("titre()")]
        for debut, attendu in ((0, 2), (1, 1)):
            init = f"set -eu; PIDS=(); GARDER=1; P=test; W=.; MESURE_COMMENCEE={debut}\n"
            r = subprocess.run(["bash", "-c", init + fin + "false"], cwd=self.d, capture_output=True)
            self.assertEqual(r.returncode, attendu)
        boucle = texte[texte.index("T0=$(date"):texte.index('touch "$CAPACITE_FIN"')]
        self.assertLess(boucle.index("T1=$(date"), boucle.index("pg_stat_activity"))

    def test_coupures_et_un_pct(self):
        for nb in (1, 2, 3):
            self.donnees(200)
            self.flotte["interrompus"] = nb
            for i in range(nb):
                self.detail[i].update(coupures_plus_10s=2, coupure_max_ms=10001)
            self.detail[-1].update(coupures_plus_10s=0, coupure_max_ms=10000)
            self.detail[-2].update(coupures_plus_10s=0, coupure_max_ms=9999)
            b = self.executer(1 if nb >= 2 else 0)
            self.assertEqual(b["coupures"]["plus_de_10s"], nb)
            self.assertEqual(b["divergence_rovers"], nb == 2)
        self.donnees()
        del self.detail[0]["coupure_max_ms"], self.detail[0]["coupures_plus_10s"]
        self.detail[0]["reconnexions"] = 1
        self.assertIsNone(self.executer(4)["coupures"]["plus_de_10s"])
        self.detail[1]["id"] = 0
        self.assertIsNone(self.executer(4)["coupures"])

    def test_serie_et_tranches(self):
        self.donnees(1000)
        self.assertEqual(self.executer(0)["services"]["stations-1"]["coeur_pct"], 50)
        del self.points[1]
        self.executer(4)
        self.donnees()
        self.detail.pop()
        self.executer(4)
        self.donnees()
        self.points[1]["services"]["db"]["arret_memoire"] = "true"
        self.executer(1)
        self.donnees()
        self.points[1]["services"]["db"]["memoire_octets"] = "illisible"
        self.executer(4)
        self.donnees()
        del self.temps["/health"]
        self.executer(4)
        self.donnees()
        self.options["processus_sources"] -= 1
        self.executer(4)

    def test_pic_et_groupe_prive(self):
        import groupe
        import ressources as r
        for v in (1, 2):
            racine = self.d / str(v)
            racine.mkdir()
            g = {"": ("/", racine)} if v == 2 else {k: ("/", racine) for k in ("cpu", "memory")}
            for apres in (False, True):
                nom = "cap44.slice" if apres else "cap44"
                f = racine / nom
                if apres:
                    f.mkdir()
                groupe.bornes(g, nom, 150000, 1024, apres)
                self.assertEqual(r.lire(f / ("cpu.max" if v == 2 else "cpu.cfs_quota_us")),
                                 "150000 100000" if v == 2 else "150000")
                self.assertEqual(r.lire(f / ("memory.max" if v == 2 else "memory.limit_in_bytes")), "1024")
                self.ecrire(f / "memory.stat", "anon 1\nrss 1")
                self.ecrire(f / ("memory.current" if v == 2 else "memory.usage_in_bytes"), 2)
                self.assertIsNone(r.memoire((v, racine, f))["pic_depuis_creation_octets"])
                self.ecrire(f / ("memory.peak" if v == 2 else "memory.max_usage_in_bytes"), 3)
                self.assertEqual(r.memoire((v, racine, f))["pic_depuis_creation_octets"], 3)
            with self.assertRaises(ValueError):
                groupe.bornes(g, "commun", 1, 2, False)

    def test_arret_divergence(self):
        shutil.copyfile(ICI / "tout.sh", self.d / "tout.sh")
        f = self.ecrire("palier.sh", """#!/bin/sh
echo "$1" >> "$RESULTATS/../appels"
echo '{"stations":100,"coupures":{"moins_de_un_pct":false}}' > "$RESULTATS/bilan.json"
exit 1
""")
        f.chmod(0o700)
        r = subprocess.run(["bash", "tout.sh", "serveur", "100", "200"], cwd=self.d,
                           env=dict(os.environ, RESULTATS=str(self.d)), capture_output=True)
        self.assertEqual(r.returncode, 1)
        self.assertEqual((self.d / "appels").read_text(), "100\n")

    def test_arret_du_pilote(self):
        # Le seul palier possible dans ce dossier temporaire est ce substitut.
        shutil.copyfile(ICI / "tout.sh", self.d / "tout.sh")
        f = self.ecrire("palier.sh", '#!/bin/sh\necho "$1" >> "$RESULTATS/../appels"\necho \'{"stations":1,"coupures":{"moins_de_un_pct":true}}\' > "$RESULTATS/bilan.json"\nexit 4\n')
        f.chmod(0o700)
        env = dict(os.environ, RESULTATS=str(self.d))
        r = subprocess.run(["bash", "tout.sh", "serveur", "1", "2"], cwd=self.d, env=env, capture_output=True)
        self.assertEqual(r.returncode, 4)
        self.assertEqual((self.d / "appels").read_text(), "1\n")
        self.assertIn(b"non concluant", r.stdout)
        for script in ("tout.sh", "palier.sh"):
            r = subprocess.run(["bash", str(ICI / script), "--help"], cwd=self.d, capture_output=True)
            self.assertEqual(r.returncode, 0)
            for code in range(5):
                self.assertIn(str(code).encode(), r.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
