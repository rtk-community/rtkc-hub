"""Pare-feu du hub et de la Station (deploy/pare-feu/rtkc-pare-feu).

    python3 -I tests/securite/test_pare_feu.py
    sudo env NFT_EXIGE=1 python3 -I tests/securite/test_pare_feu.py     (CI : syntaxe toujours vérifiée)

Génération des règles pour plusieurs configurations, syntaxe vérifiée par « nft -c » quand nft
est présent (et utilisable), minuteur de retour, sorties jamais filtrées, seuil de détection des
balayages, réseau local jamais bloqué, ports pièges, reprise du pare-feu d'une installation de
l'ancien hub (noms en PREFIXE_ANCIEN). Aucune règle n'est chargée, aucun service n'est touché.
"""
import contextlib
import importlib.machinery
import importlib.util
import io
import os
import pathlib
import pty
import re
import shutil
import subprocess
import sys
import tempfile
import types
import unittest

RACINE = pathlib.Path(__file__).resolve().parent.parent.parent
OUTIL = RACINE / "deploy" / "pare-feu" / "rtkc-pare-feu"


def charger():
    sys.dont_write_bytecode = True  # rien à côté de l'outil, même lancé avec sudo
    loader = importlib.machinery.SourceFileLoader("rtkc_pare_feu", str(OUTIL))
    spec = importlib.util.spec_from_loader("rtkc_pare_feu", loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


pf = charger()
ANCIEN = f"{pf.PREFIXE_ANCIEN}-pare-feu"


def nft_utilisable():
    if shutil.which("nft") is None:
        return False
    with tempfile.NamedTemporaryFile("w", suffix=".nft") as f:
        f.write("table inet essai {\n chain c {\n  type filter hook input priority 0;\n }\n}\n")
        f.flush()
        return subprocess.run(["nft", "-c", "-f", f.name], capture_output=True).returncode == 0


NFT = nft_utilisable()
if os.environ.get("NFT_EXIGE") and not NFT:
    sys.exit("NFT_EXIGE : « nft -c » absent ou inutilisable ici, la syntaxe des règles ne serait pas vérifiée")

HUB_PI = {"WG_ENABLE": "1", "WG_PORT": "51820", "HUB_HTTP_PORT": "80", "CASTER_PORT_PUBLIC": "2101"}
HUB_VPS = {
    "WG_ENABLE": "1", "HUB_HTTP_PORT": "8080", "COMPOSE_PROFILES": "public,ginan",
    "PARE_FEU_SSH_PARTOUT": "1", "PARE_FEU_CASTER_INTERNET": "1", "PARE_FEU_TLS_INTERNET": "1", "HUB_TLS_ADMIN": "vpn",
}
HUB_SANS_WG = {"WG_ENABLE": "0", "HUB_ADMIN_NETWORKS": "192.168.1.0/24", "PARE_FEU_PIEGES": "0"}

STATION = {
    "api": {"listen": "0.0.0.0:8080"},
    "pipeline": [{
        "id": "base",
        "output": [
            {"kind": "tcp_server", "listen": "0.0.0.0:5016"},
            {"kind": "ntrip_caster", "listen": "0.0.0.0:2101", "mountpoint": "X"},
            {"kind": "tcp_server", "listen": "0.0.0.0:5017", "enabled": False},
            {"kind": "file", "dir": "/var/lib/x"},
        ],
    }],
    "snmp": {"listen": "0.0.0.0:1161"},
}


class Generation(unittest.TestCase):
    def verifier_syntaxe(self, texte):
        if not NFT:
            self.skipTest("nft absent ou inutilisable ici")
        with tempfile.NamedTemporaryFile("w", suffix=".nft") as f:
            f.write(texte)
            f.flush()
            r = subprocess.run(["nft", "-c", "-f", f.name], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr + "\n" + texte)

    def test_station_repli_sur_ipv4(self):
        for ssh, api, ports in (([22], 8080, '22, 8080'), ([2222, 2223], 8888, '2222, 2223, 8888')):
            with self.subTest(ssh=ssh, api=api):
                cfg = dict(STATION, api={"listen": f"[::]:{api}"})
                modele = pf.modele_station(cfg, ssh=ssh)
                texte = pf.regles(modele)
                refus = f"meta nfproto ipv6 ct state new tcp dport {{ {ports} }} reject with tcp reset"
                self.assertEqual([x.strip() for x in texte.splitlines() if 'reject' in x], [refus])
                self.assertLess(texte.index(f"ip6 saddr @lan6 tcp dport {{ {api} }} accept"), texte.index(refus))
                self.assertLess(texte.index("update @balayage6"), texte.index(refus))
                self.assertIn("policy drop", texte)
                self.assertIn("IPv4", pf.explication(modele))
                self.verifier_syntaxe(texte)
        self.assertNotIn("reject with tcp reset", pf.regles(pf.modele_hub(HUB_PI)))

    def test_hub_sur_reseau_local(self):
        m = pf.modele_hub(HUB_PI, ssh=[22], ecoutes={22, 80})
        t = pf.regles(m)
        self.assertIn("policy drop", t)
        self.assertNotIn("hook output", t, "tout ce qui sort reste permis")
        # SSH et administration : réseau local seulement, jamais par le tunnel.
        self.assertIn('iifname != "wghub" ip saddr @lan4 tcp dport { 22 } accept', t)
        self.assertIn('ct status dnat iifname != "wghub" ip saddr @lan4 meta l4proto tcp ct original proto-dst { 80 } accept', t)
        # 8443 et caster : réseau local et tunnel.
        self.assertIn('ct status dnat iifname "wghub" meta l4proto tcp ct original proto-dst { 8443 } accept', t)
        self.assertIn('ct status dnat iifname "wghub" meta l4proto tcp ct original proto-dst { 2101 } accept', t)
        # WireGuard de partout ; caster pas ouvert à internet.
        self.assertIn("udp dport { 51820 } accept", t)
        self.assertNotIn("ct status dnat meta l4proto tcp ct original proto-dst { 2101 } accept", t)
        # Docker : nouvelle connexion vers un conteneur refusée hors de ces règles.
        self.assertIn("type filter hook forward priority filter - 5; policy accept;", t)
        self.assertIn("ct status dnat ct state new drop", t)
        self.assertIn('iifname { "docker0", "br-*" } accept', t)
        # Par le tunnel, la machine elle-même n'ouvre rien (F-15) : ni SSH ni administration.
        self.assertFalse([l for l in t.splitlines() if 'iifname "wghub" tcp dport' in l and ("22" in l or " 80 " in l)])
        self.verifier_syntaxe(t)

    def test_hub_serveur_loue_public(self):
        t = pf.regles(pf.modele_hub(HUB_VPS, ssh=[22, 2222], ecoutes=set()))
        self.assertIn("tcp dport { 22, 2222 } accept\n", t.replace('    ', ''))
        self.assertIn("ct status dnat meta l4proto tcp ct original proto-dst { 80, 443 } accept", t)
        self.assertIn("ct status dnat meta l4proto tcp ct original proto-dst { 2101 } accept", t)
        self.assertIn('ip saddr @lan4 meta l4proto tcp ct original proto-dst { 8080 } accept', t)
        self.verifier_syntaxe(t)

    def test_port_des_stations_sur_un_serveur_loue(self):
        """8443 à internet, comme l'annonce install.sh --vps, mais seulement si le hub y refuse les comptes."""
        ouvert = "ct status dnat meta l4proto tcp ct original proto-dst { 8443 } accept"
        self.assertIn(ouvert, pf.regles(pf.modele_hub(HUB_VPS, ssh=[22])))
        self.assertIn("8443 depuis partout", pf.explication(pf.modele_hub(HUB_VPS, ssh=[22])))
        self.assertNotIn(ouvert, pf.regles(pf.modele_hub(HUB_PI, ssh=[22])), "hub à la maison : réseau local et tunnel")
        for admin in ("open", ""):
            m = pf.modele_hub(dict(HUB_VPS, HUB_TLS_ADMIN=admin), ssh=[22])
            self.assertNotIn(ouvert, pf.regles(m), "l'administration serait ouverte à internet")
            self.assertIn("PARE_FEU_TLS_INTERNET ignoré", pf.explication(m))
            self.assertRegex(pf.explication(m), "HUB_TLS_ADMIN=vpn.*docker compose up -d backoffice.*puis")
        ferme = pf.modele_hub(dict(HUB_VPS, PARE_FEU_TLS_INTERNET="0"), ssh=[22])
        self.assertNotIn(ouvert, pf.regles(ferme), "choix de l'exploitant")
        # L'administration, elle, n'est jamais ouverte.
        self.assertNotIn("ct status dnat meta l4proto tcp ct original proto-dst { 8080 } accept", pf.regles(pf.modele_hub(HUB_VPS, ssh=[22])))

    def test_installateur_et_pare_feu_d_accord(self):
        """Les réglages que pose « install.sh --vps » (sa partie serveur loué, lue dans le script) ouvrent 8443."""
        lignes = (RACINE / "deploy" / "install.sh").read_text(encoding="utf-8").split("\n")
        debut = next(i for i, l in enumerate(lignes) if l == 'if [ "$VPS" = 1 ]; then' and "PARE_FEU_SSH_PARTOUT" in "".join(lignes[i:i + 6]))
        partie = lignes[debut:lignes.index("fi", debut)]
        env = dict(re.findall(r"envset (\w+) (\S+)$", "\n".join(partie), re.M))
        self.assertIn("8443 depuis internet : stations seulement", "\n".join(lignes))
        for _, ports, source, _ in pf.modele_hub(env, ssh=[22]).ouvertures:
            if 8443 in ports and source == "partout":
                return
        self.fail(f"install.sh annonce 8443 depuis internet, le pare-feu le ferme avec {env}")

    def test_hub_sans_tunnel_reseau_declare(self):
        m = pf.modele_hub(HUB_SANS_WG, ssh=[22])
        t = pf.regles(m)
        self.assertNotIn("wghub", t)
        self.assertNotIn("51820", t)
        self.assertIn("elements = { 192.168.1.0/24 }", t)
        self.assertEqual(m.pieges, [])
        self.verifier_syntaxe(t)

    def test_station_ports_tires_de_station_toml(self):
        m = pf.modele_station(STATION, ssh=[22], ecoutes={22, 8080})
        t = pf.regles(m)
        ports = {p for proto, ps, _, _ in m.ouvertures for p in ps if proto == "tcp"}
        self.assertEqual(ports, {22, 8080, 8091, 5016, 2101})
        self.assertIn("udp dport { 1161 } accept", t)
        self.assertIn("ip saddr 10.88.0.1 tcp dport { 8080 } accept", t)
        self.assertNotIn("5017", t, "sortie désactivée : port fermé")
        self.assertNotIn("chain publies", t, "pas de Docker sur la Station")
        self.verifier_syntaxe(t)
        # Une nouvelle sortie TCP dans station.toml ouvre son port à la régénération.
        autre = dict(STATION)
        autre["pipeline"] = [{"id": "base", "output": [{"kind": "tcp_server", "listen": "0.0.0.0:6000"}]}]
        self.assertIn("6000", pf.regles(pf.modele_station(autre)))

    def test_session_ssh_en_cours_jamais_coupee(self):
        t = pf.regles(pf.modele_hub(HUB_PI, ssh=[22], client="203.0.113.50"))
        self.assertIn("ip saddr 203.0.113.50 tcp dport { 22 } accept", t)
        self.verifier_syntaxe(t)


class DetectionEtPieges(unittest.TestCase):
    def test_seuil_de_balayage_et_reseau_local_jamais_bloque(self):
        t = pf.regles(pf.modele_hub(HUB_PI, ssh=[22]))
        regle_dehors = next(l for l in t.splitlines() if "update @balayage4 " in l)
        regle_lan = next(l for l in t.splitlines() if "update @balayagelan4 " in l)
        self.assertIn(f"limit rate over {pf.BALAYAGE_PAR_MINUTE}/minute", regle_dehors)
        self.assertIn("ip saddr != @lan4", regle_dehors)
        self.assertIn("add @bloques4", regle_dehors)
        self.assertIn("ip saddr @lan4", regle_lan)
        self.assertNotIn("@bloques", regle_lan, "le réseau local donne une alerte, jamais un blocage")
        self.assertIn(f"timeout {pf.BLOCAGE}", t)
        self.assertIn("ip saddr @bloques4 drop", t)

    def test_diffusion_jamais_comptee_comme_balayage(self):
        # Découverte UniFi (10001), Plex (32412/32414), LLMNR (5355) : diffusés à tout le réseau,
        # plus de 10 par minute ; vus comme un balayage sur le serveur d’essai le 12/11/2026.
        for m in (pf.modele_hub(HUB_PI, ssh=[22]), pf.modele_station(STATION)):
            lignes = pf.regles(m).splitlines()
            diffusion = next(i for i, l in enumerate(lignes) if "meta pkttype { broadcast, multicast } drop" in l)
            premier_balayage = next(i for i, l in enumerate(lignes) if "update @balayage" in l)
            self.assertLess(diffusion, premier_balayage)
            mdns = next(i for i, l in enumerate(lignes) if "udp dport { 5353 } accept" in l)
            self.assertLess(mdns, diffusion, "mDNS (multicast) reste accepté")
            if NFT:
                Generation.verifier_syntaxe(self, "\n".join(lignes) + "\n")

    def test_appareil_connu_sans_alerte_de_balayage(self):
        # Aspirateur du réseau local qui sonde des ports chaque heure (serveur d’essai, 16–18/11/2026).
        env = dict(HUB_PI, PARE_FEU_APPAREILS_CONNUS="192.168.1.123, fd00::7")
        station = dict(STATION, pare_feu={"appareils_connus": ["192.168.1.123"]})
        for m in (pf.modele_hub(env, ssh=[22]), pf.modele_station(station)):
            lignes = pf.regles(m).splitlines()
            connu = next(i for i, l in enumerate(lignes) if l.strip() == "ip saddr { 192.168.1.123 } drop")
            premier_balayage = next(i for i, l in enumerate(lignes) if "update @balayage" in l)
            self.assertLess(connu, premier_balayage, "jamais compté comme un balayage")
            ouverture = next(i for i, l in enumerate(lignes) if "tcp dport { 22 } accept" in l)
            self.assertLess(ouverture, connu, "les services ouverts lui restent accessibles")
            piege = [i for i, l in enumerate(lignes) if "rtkc-piege" in l]
            self.assertTrue(all(i < connu for i in piege), "un port piège donne toujours l'alerte")
            self.assertIn("192.168.1.123", pf.explication(m))
            if NFT:
                Generation.verifier_syntaxe(self, "\n".join(lignes) + "\n")
        self.assertIn("ip6 saddr { fd00::7 } drop", pf.regles(pf.modele_hub(env, ssh=[22])))
        # Sans réglage : aucune règle ; hors du réseau local : refusé (échapperait au blocage).
        self.assertNotIn("Appareils connus", pf.regles(pf.modele_hub(HUB_PI, ssh=[22])))
        with self.assertRaises(ValueError):
            pf.modele_hub(dict(HUB_PI, PARE_FEU_APPAREILS_CONNUS="203.0.113.9"), ssh=[22])

    def test_ports_pieges_sans_service(self):
        m = pf.modele_hub(HUB_PI, ssh=[22], ecoutes={445})
        self.assertEqual(m.pieges, [23, 3389, 5900], "un port déjà en service n'est jamais un piège")
        t = pf.regles(m)
        self.assertIn('ip saddr @lan4 tcp dport { 23, 3389, 5900 } limit rate 10/minute log prefix "rtkc-piege "', t)
        self.assertNotIn(f"{pf.PREFIXE_ANCIEN}-", t, "anciens préfixes du journal plus générés")
        self.assertEqual(pf.modele_station(STATION).pieges, [], "option, éteinte par défaut sur la Station")

    def test_analyse_du_journal(self):
        lignes = [
            "rtkc-piege IN=eth0 OUT= SRC=192.168.1.66 DST=192.168.1.7 PROTO=TCP SPT=5000 DPT=445 SYN",
            "rtkc-piege IN=eth0 OUT= SRC=192.168.1.66 DST=192.168.1.7 PROTO=TCP SPT=5001 DPT=3389 SYN",
            "rtkc-balayage IN=eth0 OUT= SRC=203.0.113.9 DST=192.168.1.7 PROTO=TCP SPT=1 DPT=8888 SYN",
            "rtkc-balayage-lan IN=eth0 OUT= SRC=192.168.1.70 DST=192.168.1.7 PROTO=TCP SPT=1 DPT=21 SYN",
            "sans rapport",
        ]
        vus = pf.analyser(lignes)
        self.assertEqual(vus[("piege", "192.168.1.66", False)], {445, 3389})
        self.assertEqual(vus[("balayage", "203.0.113.9", True)], {8888})
        self.assertEqual(vus[("balayage", "192.168.1.70", False)], {21})
        # Préfixes des règles d'avant le renommage, seuls ou mêlés aux nouveaux.
        anciennes = [l.replace("rtkc-", f"{pf.PREFIXE_ANCIEN}-", 1) for l in lignes]
        self.assertNotEqual(anciennes, lignes)
        self.assertEqual(pf.analyser(anciennes), vus)
        self.assertEqual(pf.analyser(lignes[:2] + anciennes[2:]), vus)
        # Contre-épreuve : un autre préfixe n'est jamais lu.
        self.assertEqual(pf.analyser([l.replace("rtkc-", "autre-", 1) for l in lignes]), {})


class AntiBlocage(unittest.TestCase):
    def appliquer(self, retour_ok=True):
        """Lance « appliquer » en remplaçant nft, systemctl et systemd-run ; rend les appels."""
        appels = []
        sauve = (pf.nft, pf.systemctl, pf.subprocess.run, pf.detecter, pf.REGLES)
        d = tempfile.TemporaryDirectory()
        try:
            def nft(*a, entree=None):
                appels.append(("nft",) + a)
                return types.SimpleNamespace(returncode=0, stderr="", stdout="")

            def run(cmd, **kw):
                appels.append(tuple(cmd))
                return types.SimpleNamespace(returncode=0 if retour_ok else 1, stderr="", stdout="")

            pf.nft, pf.subprocess.run = nft, run
            pf.systemctl = lambda *a: appels.append(("systemctl",) + a) or types.SimpleNamespace(returncode=1)
            pf.detecter = lambda args: (pf.modele_hub(HUB_PI, ssh=[22]), pathlib.Path("/x/.env"))
            pf.REGLES = pathlib.Path(d.name) / "pare-feu.nft"
            args = types.SimpleNamespace(automatique=False, hub=None, station=None)
            with contextlib.suppress(SystemExit), contextlib.redirect_stdout(io.StringIO()):
                pf.cmd_appliquer(args)
        finally:
            pf.nft, pf.systemctl, pf.subprocess.run, pf.detecter, pf.REGLES = sauve
            d.cleanup()
        return appels

    def test_minuteur_de_retour_deux_minutes(self):
        self.assertEqual(pf.RETOUR_S, 120)
        appels = self.appliquer()
        noms = [" ".join(map(str, a)) for a in appels]
        i_check = next(i for i, a in enumerate(noms) if a.startswith("nft -c -f"))
        i_timer = next(i for i, a in enumerate(noms) if a.startswith("systemd-run"))
        i_load = next(i for i, a in enumerate(noms) if a.startswith("nft -f"))
        self.assertLess(i_check, i_timer, "syntaxe vérifiée d'abord")
        self.assertLess(i_timer, i_load, "minuteur de retour posé avant de charger les règles")
        self.assertIn("--on-active=120", noms[i_timer])
        self.assertIn("/usr/sbin/nft delete table inet rtkc", noms[i_timer])
        # Sans terminal : pas de confirmation, le service n'est pas activé (le retour aura lieu).
        self.assertFalse(any("enable" in a for a in noms))

    def test_sans_minuteur_rien_n_est_charge(self):
        noms = [" ".join(map(str, a)) for a in self.appliquer(retour_ok=False)]
        self.assertFalse(any(a.startswith("nft -f") for a in noms), noms)

    def test_sorties_jamais_filtrees(self):
        for m in (pf.modele_hub(HUB_PI), pf.modele_hub(HUB_VPS), pf.modele_station(STATION)):
            t = pf.regles(m)
            self.assertNotIn("hook output", t)
            self.assertIn("ct state established,related accept", t)

    def test_etat_dit_pourquoi(self):
        texte = pf.explication(pf.modele_hub(HUB_PI, ssh=[22]))
        for attendu in ("SSH", "administration du hub", "WireGuard", "Ports pièges", "Tout ce qui sort reste permis"):
            self.assertIn(attendu, texte)


class SansNftables(unittest.TestCase):
    """nftables absent : une phrase dit quoi installer et quoi relancer, sans trace Python."""

    def lancer(self, *commande, apt=None, pose=False):
        """L'outil dans un PATH où nft manque ; `apt` : code de sortie d'un faux apt-get, ou aucun ;
        `pose` : l'outil doit être posé quand même."""
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            (d / ".env").write_text("WG_ENABLE=1\n")
            (d / "bin").mkdir()
            if apt is not None:
                (d / "bin" / "apt-get").write_text(f"#!/bin/sh\necho \"$*\" > {d}/demande\nexit {apt}\n")
                (d / "bin" / "apt-get").chmod(0o755)
            # Rien n'est posé sur la machine de l'essai, même par un outil qui n'aurait pas ce contrôle.
            code = (f"import runpy, sys; sys.dont_write_bytecode = True; sys.argv = {[str(OUTIL), '--hub', str(d), *commande]!r}\n"
                    "m = runpy.run_path(sys.argv[0])\n"
                    "g = m['main'].__globals__\n"
                    "g['os'].geteuid = lambda: 0\n"
                    "g['poser_outil'] = g['poser_unites'] = lambda *a, **k: print('POSÉ')\n"
                    f"g['REGLES'] = g['pathlib'].Path({str(d / 'pare-feu.nft')!r})\n"
                    "g['systemctl'] = lambda *a: g['subprocess'].CompletedProcess(a, 1, '', '')\n"
                    "m['main']()\n")
            r = subprocess.run([sys.executable, "-I", "-c", code], capture_output=True, text=True, timeout=60,
                               env={"PATH": str(d / "bin"), "LANG": "C.UTF-8"})
            demande = (d / "demande").read_text().split() if (d / "demande").exists() else []
        self.assertEqual(r.returncode, 0 if pose else 1, r.stderr)
        self.assertEqual(len(r.stderr.splitlines()), 1, r.stderr)
        self.assertIn("sudo apt-get install nftables", r.stderr)
        if pose:
            self.assertEqual(r.stdout.count("POSÉ"), 2, "outil et services")
            self.assertIn("pare-feu NON appliqué", r.stdout)
        else:
            self.assertIn(f"{OUTIL} --hub {d} {' '.join(commande)} ».", r.stderr)
            self.assertNotIn("POSÉ", r.stdout)
        return demande

    def test_installer(self):
        self.assertEqual(self.lancer("installer", apt=100)[-1], "nftables")
        self.assertEqual(self.lancer("installer"), [], "sans apt-get non plus")

    def test_installer_sans_appliquer(self):
        """Machine hors ligne : l'outil est posé pour plus tard et dit ce qui manque."""
        self.assertEqual(self.lancer("installer", "--sans-appliquer", apt=100, pose=True)[-1], "nftables")
        self.assertEqual(self.lancer("installer", "--sans-appliquer", pose=True), [], "sans apt-get non plus")

    def test_autres_commandes(self):
        for commande in ("etat", "appliquer", "confirmer", "couper"):
            with self.subTest(commande=commande):
                self.lancer(commande)

    def test_installateur(self):
        """install.sh ne dit « installé » que si l'outil l'est, et ne conseille qu'une commande qui existe."""
        texte = (RACINE / "deploy" / "install.sh").read_text(encoding="utf-8")
        debut = texte.index("  if [ -t 0 ]; then\n    python3 deploy/pare-feu/")
        partie = texte[debut:texte.index("\n  fi\n", debut) + 6]
        relancer = f"sudo python3 {OUTIL} --hub {RACINE} installer"
        maitre, terminal = pty.openpty()
        try:
            for nom, entree, code, attendus in (
                    ("sans terminal", subprocess.DEVNULL, 0, ["installé mais PAS appliqué"]),
                    ("sans terminal", subprocess.DEVNULL, 1, ["outil du pare-feu non installé"]),
                    ("terminal", terminal, 0, []),
                    ("terminal", terminal, 1, [relancer])):
                with self.subTest(nom, code=code):
                    r = subprocess.run(["bash", "-euo", "pipefail", "-c", f"HUB_DIR={RACINE}; warn() {{ echo \"$*\"; }}; python3() {{ return {code}; }}\n{partie}"],
                                       stdin=entree, capture_output=True, text=True, timeout=30)
                    lignes = r.stdout.splitlines()
                    self.assertEqual((r.returncode, len(lignes)), (0, len(attendus)), r.stdout + r.stderr)
                    for ligne, attendu in zip(lignes, attendus):
                        self.assertIn(attendu, ligne)
        finally:
            os.close(maitre)
            os.close(terminal)

    def test_installateur_station(self):
        """Celui de la Station non plus ne conseille pas un outil qui n'est peut-être pas posé."""
        texte = (RACINE / "deploy" / "station" / "install.sh").read_text(encoding="utf-8")
        debut = texte.index('      python3 "$FW_TOOL" --station "$ETC/station.toml" installer < /dev/tty')
        partie = texte[debut:texte.index("\n    else\n", debut)].replace("< /dev/tty", "< /dev/null")
        r = subprocess.run(["bash", "-euo", "pipefail", "-c", f"FW_TOOL={OUTIL}; ETC=/x; warn() {{ echo \"$*\"; }}; python3() {{ return 1; }}\n{partie}"],
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn(f"sudo python3 {OUTIL} --station /x/station.toml installer", r.stdout)


class NomsRtkc(unittest.TestCase):
    """Outil posé sous rtkc-pare-feu : un fichier ordinaire, jamais un lien vers lui-même."""

    def test_pose_neuve_puis_reprise(self):
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            for _ in range(2):  # reprise idempotente, aucun fichier en trop
                outil = pf.poser_outil(d)
                self.assertEqual(outil, d / "rtkc-pare-feu")
                self.assertFalse(outil.is_symlink(), "l'outil remplacé par un lien")
                self.assertEqual(outil.read_bytes(), OUTIL.read_bytes())
                self.assertEqual(outil.stat().st_mode & 0o777, 0o755)
                self.assertEqual([p.name for p in d.iterdir()], ["rtkc-pare-feu"])
            r = subprocess.run(["python3", "-I", str(outil), "--help"], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)

    def test_outil_d_avant_remplace(self):
        # Une version d'avant, ou un lien laissé à sa place, laisse l'outil d'aujourd'hui.
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            ailleurs = d / "ailleurs"
            ailleurs.write_text("ancien outil")
            for poser in (lambda: (d / "rtkc-pare-feu").write_text("ancien outil"),
                          lambda: (d / "rtkc-pare-feu").symlink_to(ailleurs)):
                poser()
                outil = pf.poser_outil(d)
                self.assertFalse(outil.is_symlink())
                self.assertEqual(outil.read_bytes(), OUTIL.read_bytes())
                self.assertEqual(ailleurs.read_text(), "ancien outil")
                outil.unlink()

    def test_services_lancent_le_nouveau_nom(self):
        for nom, texte in pf.UNITES.items():
            for ligne in texte.splitlines():
                if ligne.startswith("ExecStart=/usr/local/"):
                    self.assertTrue(ligne.startswith("ExecStart=/usr/local/sbin/rtkc-pare-feu "), nom)


class CheminsEtUnitesRtkc(unittest.TestCase):
    """Renommage rtkc : nouveaux chemins et services, anciens acceptés (rien n'est déplacé)."""

    def test_chemin_choisi(self):
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            nouveau, ancien = d / "rtkc" / "pare-feu.nft", d / pf.PREFIXE_ANCIEN / "pare-feu.nft"
            self.assertEqual(pf.chemin_choisi(nouveau, ancien), nouveau, "installation neuve : nouveau chemin")
            ancien.parent.mkdir()
            ancien.write_text("ancien")
            self.assertEqual(pf.chemin_choisi(nouveau, ancien), ancien, "seul l'ancien existe : relu")
            nouveau.parent.mkdir()
            nouveau.write_text("nouveau")
            self.assertEqual(pf.chemin_choisi(nouveau, ancien), nouveau, "les deux : le nouveau d'abord")
            self.assertEqual(ancien.read_text(), "ancien", "rien n'est déplacé ni effacé")

    def test_defauts(self):
        self.assertEqual(pf.chemin_choisi("/inexistant/rtkc/a", "/inexistant/ancien/a"), pathlib.Path("/inexistant/rtkc/a"))
        for nom in ("REGLES", "ETAT_SURVEILLANCE", "CONFIG_STATION", "DOSSIER_HUB"):
            self.assertIsInstance(getattr(pf, nom), pathlib.Path, nom)

    def test_unites_nouveau_nom_et_alias(self):
        for nom, texte in pf.UNITES.items():
            self.assertTrue(nom.startswith("rtkc-pare-feu"), nom)
            self.assertNotIn("RTK Community", texte, nom)
            self.assertNotIn(pf.PREFIXE_ANCIEN, texte, nom)
            if "[Install]" in texte:
                self.assertIn(f"Alias={nom}", texte, nom)  # retiré à la pose (test_unites_sans_alias_de_soi)
        r = pf.UNITES["rtkc-pare-feu.service"].format(config="/x", option="", regles="/etc/rtkc/pare-feu.nft")
        self.assertIn("ExecStart=/usr/sbin/nft -f /etc/rtkc/pare-feu.nft", r)

    def ctl(self, actives=()):
        appels = []

        def ctl(*a):
            appels.append(a)
            return types.SimpleNamespace(returncode=0 if a[:1] == ("is-enabled",) and a[1] in actives else 1)
        return ctl, appels

    def test_pose_neuve(self):
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            ctl, appels = self.ctl()
            self.assertFalse(pf.poser_unites("/x/.env", "--hub /x", d, ctl))
            self.assertEqual(sorted(p.name for p in d.iterdir()), sorted(pf.UNITES))
            self.assertFalse(any(a[0] in ("enable", "disable") for a in appels), appels)
            self.assertEqual(pf.unite_pare_feu(d), "rtkc-pare-feu")

    def test_reprise_d_une_installation_gardee(self):
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            for a in pf.ANCIENNES_UNITES.values():
                (d / a).write_text("ancienne")
            self.assertEqual(pf.unite_pare_feu(d), ANCIEN, "avant installer : anciennes unités pilotées")
            ctl, appels = self.ctl(actives=(pf.ANCIEN_SERVICE,))
            self.assertTrue(pf.poser_unites("/x/.env", "--hub /x", d, ctl))
            self.assertEqual(sorted(p.name for p in d.iterdir()), sorted(pf.UNITES), "anciens fichiers retirés")
            self.assertIn(("enable", "rtkc-pare-feu.service"), appels, "toujours gardé au démarrage")
            i_dis = next(i for i, a in enumerate(appels) if a[0] == "disable")
            self.assertEqual(sorted(appels[i_dis][1:]), [f"{ANCIEN}-config.path", f"{ANCIEN}-surveiller.timer", f"{ANCIEN}.service"])
            i_en = next(i for i, a in enumerate(appels) if a[0] == "enable")
            self.assertLess(i_dis, i_en)
            for p in d.iterdir():
                self.assertNotIn("Alias=", p.read_text(encoding="utf-8"), p.name)
            self.assertEqual(pf.unite_pare_feu(d), "rtkc-pare-feu")

    def test_contre_epreuve_reprise_non_gardee(self):
        # Ancienne installation dont le pare-feu n'était pas gardé : rien n'est activé.
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            for a in pf.ANCIENNES_UNITES.values():
                (d / a).write_text("ancienne")
            ctl, appels = self.ctl()
            self.assertFalse(pf.poser_unites("/x/.env", "--hub /x", d, ctl))
            self.assertFalse(any(a[0] == "enable" for a in appels), appels)


    def test_sans_reprise_ancien_pare_feu_garde(self):
        # « installer --sans-reprise » (voie A de la Station) : l'ancien pare-feu reste gardé et ses
        # fichiers restent, tant que le nouveau n'est pas confirmé (sinon, sans confirmation, la machine
        # redémarrerait sans aucun pare-feu).
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            for a in pf.ANCIENNES_UNITES.values():
                (d / a).write_text("ancienne")
            ctl, appels = self.ctl(actives=(pf.ANCIEN_SERVICE,))
            self.assertFalse(pf.poser_unites("/x/.env", "--hub /x", d, ctl, reprise=False))
            for a in pf.ANCIENNES_UNITES.values():
                self.assertEqual((d / a).read_text(), "ancienne", a)
            self.assertFalse(any(a[0] in ("enable", "disable") for a in appels), appels)


class AncienPareFeu(unittest.TestCase):
    """L'outil garde le nom d'avant (PREFIXE_ANCIEN) et reprend le pare-feu d'une machine de l'ancien
    hub. Défauts vus en service : l'outil remplacé par un lien vers lui-même (« Too many levels of
    symbolic links »), des unités qui étaient leur propre alias, et, le 20/12/2026, l'ancien
    pare-feu laissé activé à côté du nouveau."""

    def test_anciens_noms(self):
        self.assertEqual(pf.PREFIXE_ANCIEN, "millipede")
        self.assertEqual(pf.ANCIENNES_UNITES.get("rtkc-pare-feu.service"), "millipede-pare-feu.service")
        self.assertEqual(sorted(pf.ANCIENNES_UNITES), sorted(pf.UNITES), "chaque unité a son ancien nom")
        self.assertEqual(pf.ANCIENNE_UNITE_RETOUR, "millipede-pare-feu-retour")

    def test_unites_sans_alias_de_soi(self):
        with tempfile.TemporaryDirectory() as d:
            d = pathlib.Path(d)
            appels = []

            def ctl(*a):
                appels.append(a)
                return types.SimpleNamespace(returncode=1)
            for _ in range(2):
                self.assertFalse(pf.poser_unites("/x/station.toml", "--station /x/station.toml", d, ctl))
                self.assertEqual(sorted(p.name for p in d.iterdir()), sorted(pf.UNITES))
                for p in d.iterdir():
                    self.assertNotIn("Alias=", p.read_text(encoding="utf-8"), p.name)
            self.assertFalse(any(a[0] in ("enable", "disable") for a in appels), appels)

    def confirmer(self, ancienne_table):
        """Lance « confirmer » avec nft et systemctl remplacés ; rend les appels."""
        appels = []
        anciens = pf.systemctl, pf.nft, pf.DOSSIER_UNITES
        try:
            pf.systemctl = lambda *a: appels.append(("systemctl",) + a) or types.SimpleNamespace(returncode=1)
            pf.nft = lambda *a, **k: appels.append(("nft",) + a) or types.SimpleNamespace(
                returncode=0 if ancienne_table else 1, stderr="")
            with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()):
                pf.DOSSIER_UNITES = pathlib.Path(d)
                pf.cmd_confirmer(None)
        finally:
            pf.systemctl, pf.nft, pf.DOSSIER_UNITES = anciens
        return appels

    def test_ancienne_table_retiree_une_fois_le_nouveau_garde(self):
        appels = self.confirmer(ancienne_table=True)
        self.assertEqual(pf.TABLE, "rtkc")
        retrait = ("nft", "delete", "table", "inet", "millipede")
        self.assertIn(retrait, appels)
        self.assertNotIn(("nft", "delete", "table", "inet", "rtkc"), appels, "la table en service reste")
        self.assertLess(appels.index(("systemctl", "enable", "rtkc-pare-feu.service")), appels.index(retrait),
                        "ancienne table retirée seulement une fois le nouveau pare-feu gardé")

    def test_contre_epreuve_sans_ancienne_table(self):
        self.assertFalse([a for a in self.confirmer(ancienne_table=False) if a[:2] == ("nft", "delete")])
        # Ancienne et nouvelle table du même nom : la table en service n'est même pas cherchée.
        appels = []
        ancien = pf.nft, pf.PREFIXE_ANCIEN
        try:
            pf.nft = lambda *a, **k: appels.append(a)
            pf.PREFIXE_ANCIEN = pf.TABLE
            pf.retirer_ancienne_table()
        finally:
            pf.nft, pf.PREFIXE_ANCIEN = ancien
        self.assertEqual(appels, [])


if __name__ == "__main__":
    unittest.main()
