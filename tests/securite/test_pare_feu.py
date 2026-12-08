"""Pare-feu du hub et de la Station (deploy/pare-feu/rtkc-pare-feu).

    python3 -m unittest tests/securite/test_pare_feu.py

Génération des règles pour plusieurs configurations, syntaxe vérifiée par « nft -c » quand nft
est présent (et utilisable), minuteur de retour, sorties jamais filtrées, seuil de détection des
balayages, réseau local jamais bloqué, ports pièges.
"""
import importlib.machinery
import importlib.util
import pathlib
import shutil
import subprocess
import tempfile
import unittest

RACINE = pathlib.Path(__file__).resolve().parent.parent.parent
OUTIL = RACINE / "deploy" / "pare-feu" / "rtkc-pare-feu"


def charger():
    loader = importlib.machinery.SourceFileLoader("rtkc_pare_feu", str(OUTIL))
    spec = importlib.util.spec_from_loader("rtkc_pare_feu", loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


pf = charger()


def nft_utilisable():
    if shutil.which("nft") is None:
        return False
    with tempfile.NamedTemporaryFile("w", suffix=".nft") as f:
        f.write("table inet essai {\n chain c {\n  type filter hook input priority 0;\n }\n}\n")
        f.flush()
        return subprocess.run(["nft", "-c", "-f", f.name], capture_output=True).returncode == 0


NFT = nft_utilisable()

HUB_PI = {"WG_ENABLE": "1", "WG_PORT": "51820", "HUB_HTTP_PORT": "80", "CASTER_PORT_PUBLIC": "2101"}
HUB_VPS = {
    "WG_ENABLE": "1", "HUB_HTTP_PORT": "8080", "COMPOSE_PROFILES": "public,ginan",
    "PARE_FEU_SSH_PARTOUT": "1", "PARE_FEU_CASTER_INTERNET": "1",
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


class AntiBlocage(unittest.TestCase):
    def appliquer(self, retour_ok=True):
        """Lance « appliquer » en remplaçant nft, systemctl et systemd-run ; rend les appels."""
        import types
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
            try:
                pf.cmd_appliquer(args)
            except SystemExit:
                pass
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


if __name__ == "__main__":
    unittest.main()
