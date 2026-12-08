"""Audit « vu de l'extérieur » (novembre 2026) : ce que la pile Docker du hub ouvre par défaut.

F-03, F-07 et F-08 (docs/securite/audit-exterieur-2026-11.md) sont corrigées par la PR « sécurité
par défaut » : leurs essais sont inversés et vérifient le nouveau comportement. F-14 décrit encore
l'état actuel (à corriger après un essai sur une vraie station). Un port publié en plus fait
échouer l'essai : mettre alors à jour l'essai ET la liste des redirections attendues.

    python3 -m unittest tests/securite/test_surface_exterieure.py

Rangé hors de deploy/ : un fichier ajouté sous deploy/ lance bascule-python.yml même sur une PR en
brouillon.
"""
import pathlib
import re
import unittest

COMPOSE = pathlib.Path(__file__).resolve().parent.parent.parent / "docker-compose.yml"


def services():
    """Services de docker-compose.yml : nom -> lignes du bloc (lecture simple, sans PyYAML)."""
    out, name, inside = {}, None, False
    for line in COMPOSE.read_text(encoding="utf-8").splitlines():
        if re.match(r"^services:\s*$", line):
            inside = True
            continue
        if inside and re.match(r"^[a-z]", line):
            inside = False
        if not inside:
            continue
        m = re.match(r"^  ([a-z][a-z0-9-]*):\s*$", line)
        if m:
            name = m.group(1)
            out[name] = []
        elif name:
            out[name].append(line)
    return out


def published(block):
    """Ports publiés d'un service, valeurs par défaut des variables appliquées."""
    ports, inside = [], False
    for line in block:
        if re.match(r"^    ports:\s*$", line):
            inside = True
            continue
        if inside:
            m = re.match(r'^      - "(.+)"\s*$', line)
            if not m:
                inside = False
                continue
            value = m.group(1)
            # ${A:-${B:-80}} puis ${A:-80} : on garde la valeur par défaut la plus intérieure.
            while True:
                reduced = re.sub(r"\$\{[A-Z_]+:-([^${}]*)\}", r"\1", value)
                if reduced == value:
                    break
                value = reduced
            ports.append(value)
    return ports


class SurfaceExterieure(unittest.TestCase):
    def test_f03_ports_lies_a_une_adresse_declaree(self):
        """F-03 corrigée : l'administration (8080) et l'HTTPS des stations (8443) ne sont publiés
        que sur des adresses déclarées : la machine elle-même et HUB_LAN_ADDR (par défaut des
        adresses de boucle locale, donc rien n'est joignable du réseau tant que l'adresse locale
        n'est pas écrite par install.sh), et le tunnel. Jamais toutes les interfaces ni IPv6.
        Le caster reste configurable (CASTER_BIND)."""
        found = {name: published(block) for name, block in services().items() if published(block)}
        self.assertEqual(
            found,
            {
                "caster": ["0.0.0.0:2101:2101"],
                "backoffice": [
                    "127.0.0.1:80:8080",
                    "127.0.0.2:80:8080",
                    "127.0.0.2:8443:8443",
                    "127.0.0.3:8443:8443",
                ],
                "frontal": ["80:80", "443:443"],  # profil « public » seulement
            },
        )
        for p in found["backoffice"]:
            host = p.split(":")[0]
            self.assertTrue(host.startswith("127."), f"{p} : publié hors de la machine par défaut")
        text = COMPOSE.read_text(encoding="utf-8")
        self.assertIn("${CASTER_BIND:-0.0.0.0}", text)
        self.assertIn("${HUB_LAN_ADDR:-127.0.0.2}", text)

    def test_f07_seul_l_agent_hote_tient_le_socket_docker_et_il_est_borne(self):
        """F-07 (en partie) : le socket Docker n'est monté que dans l'agent « host », qui n'a ni
        capacité, ni élévation, ni écriture sur son système de fichiers. Un filtre du socket reste
        à faire avant publication."""
        blocks = services()
        for name, block in blocks.items():
            text = "\n".join(block)
            if name != "host":
                self.assertNotIn("docker.sock", text, f"{name} tient le socket Docker")
        host = "\n".join(blocks["host"])
        self.assertIn("- /var/run/docker.sock:/var/run/docker.sock:ro", host)
        self.assertIn("<<: *durci", host)
        self.assertIn("read_only: true", host)

    def test_f08_conteneurs_durcis_et_plafonnes(self):
        """F-08 corrigée : les services du hub n'ont aucune capacité ni élévation de privilèges ;
        le back-office (qui analyse les journaux des rovers) et le caster ont un plafond de
        mémoire ; tous les services interdisent l'élévation de privilèges."""
        text = COMPOSE.read_text(encoding="utf-8")
        self.assertIn('security_opt: ["no-new-privileges:true"]\n  cap_drop: [ALL]', text)
        blocks = services()
        for name in ("caster", "backoffice", "host", "qc", "transform", "ppp", "ssr"):
            self.assertIn("<<: *durci", "\n".join(blocks[name]), name)
        for name, block in blocks.items():
            b = "\n".join(block)
            self.assertTrue("<<: *durci" in b or "no-new-privileges:true" in b, f"{name} sans no-new-privileges")
        self.assertIn("mem_limit: ${HUB_BACKOFFICE_MEMORY:-1g}", "\n".join(blocks["backoffice"]))
        self.assertIn("mem_limit: ${HUB_CASTER_MEMORY:-512m}", "\n".join(blocks["caster"]))
        for name in ("transform", "host"):
            self.assertIn("read_only: true", "\n".join(blocks[name]), name)
        station = (COMPOSE.parent / "deploy/station/docker-compose.yml").read_text(encoding="utf-8")
        self.assertIn("cap_drop: [ALL]", station)

    def test_f14_service_de_la_station_durcissement_incomplet(self):
        """F-14 : le service systemd de la Station est déjà bien fermé (utilisateur dédié,
        ProtectSystem=strict, NoNewPrivileges…), mais il lui manque les réglages ci-dessous."""
        unit = (COMPOSE.parent / "deploy/station/rtkc-station.service").read_text(encoding="utf-8")
        for present in ("NoNewPrivileges=yes", "ProtectSystem=strict", "User=rtkc", "RestrictAddressFamilies="):
            self.assertIn(present, unit)
        for missing in ("CapabilityBoundingSet=", "SystemCallFilter=", "MemoryMax=", "ProtectProc=", "ProtectClock="):
            self.assertNotIn(missing, unit, f"{missing} est maintenant réglé (F-14 corrigée ?)")


if __name__ == "__main__":
    unittest.main()
