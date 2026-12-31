#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Les deux copies de l'exercice, avec une horloge simulée et sans serveur Docker."""
import datetime as dt
from pathlib import Path
import subprocess
import tempfile
import unittest

ICI = Path(__file__).resolve().parent
EXERCICE = (ICI / "exercice-restauration.sh").read_text()

# Jouer les deux passages du banc avec son chronomètre. Seules les commandes Docker
# attendues sont disponibles. Chaque démarrage de conteneur prend deux secondes.
# Le bilan JSON qui suit la copie a son propre essai (test-rapport-restauration.py).
OUTILS = EXERCICE[EXERCICE.index("maintenant() {"):EXERCICE.index("attendre_sante() {")]
COPIE = EXERCICE[EXERCICE.index('ok "empreinte de référence'):EXERCICE.index("VERSION_EXO=")]
PLEIN = EXERCICE[EXERCICE.index("# C9 :"):EXERCICE.index("# C6 :")]
ADMISES = next(l for l in EXERCICE.splitlines() if l.startswith("inattendues="))

DOCKER = r"""#!/bin/bash
set -eu
demarrer() { echo "$(( $(cat horloge) + 2 ))" > horloge; }
case "$*" in
  "compose run --rm -T --no-deps backup maintenant")
    demarrer
    sh copie maintenant
    [ "$PANNE" != apres-copie ] ;;
  "volume create "*"essai-petit") mkdir petit ;;
  # Docker Compose récent : « --images backup » rend aussi l'image de la base, dont la sauvegarde dépend.
  "compose config --images backup") printf 'image-base\nimage-sauvegarde\n' ;;
  "compose config --format json") echo '{"services":{"db":{"image":"image-base"},"backup":{"image":"image-sauvegarde"}}}' ;;
  "run -d --name essai-plein "*"essai-petit:/backups "*":ro image-sauvegarde sleep infinity")
    demarrer
    touch monte ;;
  "exec essai-plein "*)
    test -f monte
    shift 2
    case "$1" in
      /bin/sh)
        test "$2" = /usr/local/bin/hub-backup
        test "$3" = maintenant
        rc=0
        PLEIN=1 sh copie-plein "$3" || rc=$?
        case "$PANNE" in
          retour) exit 0 ;;
          partiel) touch petit/.partiel ;;
          ancienne) echo modifiee > petit/hub-20200101-0230.sql.gz ;;
        esac
        exit "$rc" ;;
      cp|test|ls|sha256sum)
        args=("${@/#\/src/backups}")
        "${args[@]/#\/backups/petit}" ;;
      *) exit 99 ;;
    esac ;;
  "rm -f -v essai-plein") rm monte ;;
  "volume rm essai-petit") test ! -f monte; touch demonte ;;
  *) echo "Commande Docker inattendue : $*" >&2; exit 99 ;;
esac
"""


class Exercice(unittest.TestCase):
    def lancer(self, heure, panne=""):
        instant = dt.datetime.fromisoformat(f"2027-01-31T{heure}+00:00")
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        d = Path(temp.name)
        (d / "backups").mkdir()
        (d / ".env").write_text("DB_PASSWORD=essai\n")
        (d / "empreinte-reference.tsv").touch()
        # Le vrai backup.sh, avec les deux montages redirigés vers le dossier de l'essai.
        source = (ICI.parent / "deploy/backup.sh").read_text()
        (d / "copie").write_text(source.replace("/backups", str(d / "backups")))
        (d / "copie-plein").write_text(source.replace("/backups", str(d / "petit")))
        for nom, texte in {
            "docker": DOCKER,
            "date": '#!/bin/sh\nexec /bin/date -u -d "@$(cat horloge)" "$@"\n',
            "pg_dump": """#!/bin/sh
for f do :; done
cat horloge >> appels
if [ -n "$PLEIN" ]; then echo debut > "$f"; exit 1; fi
echo 'PostgreSQL database dump complete' | gzip > "$f"
""",
        }.items():
            (d / nom).write_text(texte)
            (d / nom).chmod(0o700)
        script = ('set -euo pipefail\nM=. A=. B=. R=. P=essai TAILLE_BASE=1\n' + OUTILS
                  + 'echo "$DEPART" > horloge\n' + COPIE + 'echo "$DEPART" > horloge\n' + PLEIN)
        env = dict(PATH=f"{d}:/usr/bin:/bin", DEPART=str(int(instant.timestamp())), PANNE=panne,
                   RTKC_RESERVE_SH=str(d / "sans-reserve"))
        r = subprocess.run(["bash", "-c", script], cwd=d, env=env, capture_output=True, text=True, timeout=10)
        if panne == "apres-copie":
            self.assertEqual(r.returncode, 2, r)
            self.assertIn("la sauvegarde a échoué", r.stderr)
            return
        self.assertEqual(r.returncode, 0, r)
        attendu = str(int(instant.timestamp()) + 2)
        self.assertEqual((d / "appels").read_text().split(), [attendu, attendu])
        self.assertEqual((d / "durees.tsv").read_text().split("\t")[-1].strip(), "2.0")
        self.assertEqual((d / "criteres.tsv").read_text().split("\t")[:2], ["C9", "non" if panne else "oui"])
        self.assertTrue((d / "demonte").exists())

    def test_changement_de_minute_et_de_jour(self):
        for heure in ("12:34:59", "23:59:59"):
            with self.subTest(heure=heure):
                self.lancer(heure)

    def test_tables_reecrites_par_le_hub_relance(self):
        def reste(*tables):
            d = "\n".join(f"{t} (3 → 3)" for t in tables)
            r = subprocess.run(["bash", "-c", ADMISES + '\necho "$inattendues"'], env=dict(PATH="/usr/bin:/bin", d=d, admises=""),
                               capture_output=True, text=True, timeout=10, check=True)
            return [l.split()[0] for l in r.stdout.splitlines() if l]
        # Remplies avec chaque relevé de trafic et chaque réception (migrations 0186 et 0197).
        self.assertEqual(reste("traffic", "traffic_minutes", "traffic_heures", "vigie_reception_jour", "vigie_reception_incident"), [])
        self.assertEqual(reste("traffic", "users", "traffic_autre", "rover_derniere_position"),
                         ["users", "traffic_autre", "rover_derniere_position"])

    def test_retours_et_integrite(self):
        for panne in ("apres-copie", "retour", "partiel", "ancienne"):
            with self.subTest(panne=panne):
                self.lancer("23:59:59", panne)


if __name__ == "__main__":
    unittest.main()
