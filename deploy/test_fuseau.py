# SPDX-License-Identifier: AGPL-3.0-or-later
"""Horloge simulée, vraie conversion de date et sauvegarde sans serveur."""
import datetime as dt
import gzip
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from zoneinfo import ZoneInfo

ICI = Path(__file__).resolve().parent


class Fuseau(unittest.TestCase):
    def test_services(self):
        compose = (ICI.parent / "docker-compose.yml").read_text()
        self.assertEqual(compose.count("TZ: ${HUB_TIMEZONE:-Europe/Paris}"), 5)
        self.assertEqual(compose.count("TZ: UTC"), 2)
        install = (ICI / "install.sh").read_text()
        self.assertNotIn("set-timezone", install)

    def test_minuteries(self):
        install = (ICI / 'install.sh').read_text()
        # Ne jouer que la lecture du fuseau et la création des fichiers dans un dossier vide.
        reglage = install[install.index("envget() {"):install.index("envset() {")]
        unites = install[install.index('rtkc_poser_unite rtkc-hub-maintenance.timer <<EOF'):
                         install.index('rtkc_unites_sauvegarde "$HUB_DIR"', install.index('for u in host backup veille; do'))]
        with tempfile.TemporaryDirectory() as dossier:
            rep = Path(dossier)
            (rep / 'deploy').symlink_to(ICI, target_is_directory=True)
            commande = ('set -euo pipefail\nHUB_DIR=/opt/rtkc-hub\ndie() { exit 2; }\n'
                        'rtkc_poser_unite() { cat > "$1"; }\n' + reglage + unites)
            for valeur in ('', 'Europe/Paris', 'America/Toronto', 'UTC', 'inconnu'):
                (rep / '.env').write_text('HUB_TIMEZONE=' + valeur + '\n' if valeur else '')
                resultat = subprocess.run(['bash', '-c', commande], cwd=rep, capture_output=True, timeout=5)
                if valeur == 'inconnu':
                    self.assertEqual(resultat.returncode, 2)
                    continue
                self.assertEqual(resultat.returncode, 0, resultat.stderr)
                for nom, quand in [('backup', '*-*-* 03:15'), ('maintenance', 'Sun 04:30')]:
                    lignes = (rep / f'rtkc-hub-{nom}.timer').read_text().splitlines()
                    self.assertIn(f"OnCalendar={quand} {valeur or 'Europe/Paris'}", lignes)
                self.assertIn('OnUnitActiveSec=5min', (rep / 'rtkc-hub-host.timer').read_text())

    def test_minuteries_apres_mise_a_jour(self):
        """La mise à jour repose les minuteries : le fuseau choisi doit y rester."""
        maj = (ICI / 'update.sh').read_text()
        debut = maj.index('  . deploy/host/unites.sh\n') + len('  . deploy/host/unites.sh\n')
        unites = maj[debut:maj.index('  rtkc_unites_sauvegarde "$PWD"')]
        for valeur, fin in [('', ' Europe/Paris'), ('America/Toronto', ' America/Toronto'), ('inconnu', '')]:
            with self.subTest(valeur=valeur), tempfile.TemporaryDirectory() as dossier:
                rep = Path(dossier)
                (rep / 'deploy').symlink_to(ICI, target_is_directory=True)
                (rep / '.env').write_text('HUB_TIMEZONE=' + valeur + '\n' if valeur else '')
                r = subprocess.run(['bash', '-c', 'set -euo pipefail\nrtkc_poser_unite() { cat > "$1"; }\n' + unites],
                                   cwd=rep, capture_output=True, timeout=5)
                self.assertEqual(r.returncode, 0, r.stderr)
                self.assertEqual(b'HUB_TIMEZONE' in r.stderr, valeur == 'inconnu')
                self.assertIn('OnCalendar=*-*-* 03:15' + fin, (rep / 'rtkc-hub-backup.timer').read_text().splitlines())

    def test_calendrier(self):
        for zone, jour, heure in [
            ("Europe/Paris", "2027-03-28", "02:30"),
            ("Europe/Paris", "2027-10-30", "02:30"),
            ("America/Toronto", "2027-03-14", "02:30"),
            ("America/Toronto", "2027-11-06", "01:30"),
            ("Asia/Kathmandu", "2027-10-30", "02:30"),
            ("UTC", "2027-03-28", "02:30"),
        ]:
            with self.subTest(zone=zone, debut=jour, heure=heure):
                self.boucle(zone, dt.date.fromisoformat(jour), heure)

    def test_reprise_apres_premier_passage(self):
        self.boucle('Europe/Paris', dt.date(2027, 10, 31), '02:30', deja=True)

    def boucle(self, zone, debut, heure, deja=False):
        tz = ZoneInfo(zone)

        def minuit(jour):
            return str(int(dt.datetime.combine(jour, dt.time(), tz).timestamp()))

        with tempfile.TemporaryDirectory() as dossier:
            d = Path(dossier)
            if deja:
                premier = dt.datetime.combine(debut, dt.time(2, 30, fold=0), tz)
                (d / 'appels').write_text(str(int(premier.timestamp())) + '\n')
                (d / 'hub-20271031-0230.sql.gz').write_bytes(gzip.compress(b'PostgreSQL database dump complete\n'))
                reprise = dt.datetime.combine(debut, dt.time(2, 5, fold=1), tz)
                (d / 'heure').write_text(str(int(reprise.timestamp())))
            else:
                (d / 'heure').write_text(minuit(debut))
            # Conserver les règles de la zone. Seul l'instant courant est fabriqué.
            for nom, texte in {
                "date": """now=$(cat heure)
case "$1" in
  -d)
    jour=$(/bin/date -d "@$now" +%F)
    case "$2" in
      today*) exec /bin/date -d "$jour ${2#today }" "$3";;
      tomorrow*) jour=$(/bin/date -d "$jour +1 day" +%F)
                 exec /bin/date -d "$jour ${2#tomorrow }" "$3";;
      *) exec /bin/date "$@";;
    esac;;
  *) exec /bin/date -d "@$now" "$1";;
esac""",
                "sleep": """next=$(($(cat heure)+$1))
[ "$1" -gt 0 ] || exit 3
echo "$next" > heure
[ "$next" -lt "$FIN" ]""",
                "pg_dump": """for f do :; done
cat heure >> appels
echo "PostgreSQL database dump complete" | gzip > "$f" """,
            }.items():
                script = d / nom
                script.write_text("#!/bin/sh\n" + texte + "\n")
                script.chmod(0o700)
            source = (ICI / "backup.sh").read_text().replace("/backups", dossier)
            source = source.replace("/tmp/rtkc-backup-failed", str(d / "alerte"))
            env = dict(PATH=f"{d}:/usr/bin:/bin", TZ=zone, FIN=minuit(debut + dt.timedelta(days=4)),
                       BACKUP_AT=heure)
            r = subprocess.run(["sh", "-c", source], cwd=d, env=env, capture_output=True, timeout=15)
            self.assertEqual(r.returncode, 1, r.stderr)
            instants = [dt.datetime.fromtimestamp(int(s), tz) for s in (d / "appels").read_text().split()]
            self.assertEqual([x.date() for x in instants], [debut + dt.timedelta(days=i) for i in range(4)])
            self.assertEqual(len(list(d.glob('hub-*.sql.gz'))), 4)
            self.assertEqual(instants[-1].strftime("%H:%M"), heure)


if __name__ == "__main__":
    unittest.main()
