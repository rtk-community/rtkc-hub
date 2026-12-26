import gzip, os, pathlib, stat, subprocess, tempfile, unittest

class BackupPermissions(unittest.TestCase):
    def test_dump_and_archive_are_private_and_symlink_is_not_followed(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            commands = root / 'bin'
            commands.mkdir()
            target = root / 'outside'
            target.write_text('untouched')
            archive = root / 'hub-TEST.sql.gz'
            archive.symlink_to(target)
            for name, script in {
                'date': 'case "$*" in +%s) echo 1;; *+%s) echo 2;; *) echo TEST;; esac',
                'sleep': 'test ! -e "$BACKUP_FIXTURE/finished" && touch "$BACKUP_FIXTURE/finished"',
                'pg_dump': 'for last do :; done; test "$(stat -c %a "$last")" = 600 || exit 2; case " $* " in *" -Z "*) ;; *) exit 3;; esac; printf "%s\\n" "PostgreSQL database dump complete" | gzip > "$last"',
            }.items():
                command = commands / name
                command.write_text('#!/bin/sh\n' + script + '\n')
                command.chmod(0o700)
            script = pathlib.Path(__file__).with_name('backup.sh').read_text().replace('/backups', str(root))
            env = dict(os.environ, PATH=f'{commands}:{os.environ["PATH"]}', BACKUP_FIXTURE=str(root))
            result = subprocess.run(['sh', '-c', script], env=env, capture_output=True, timeout=5)
            self.assertEqual(result.returncode, 1)
            self.assertFalse(archive.is_symlink())
            self.assertEqual(stat.S_IMODE(archive.stat().st_mode), 0o600)
            self.assertIn(b'PostgreSQL database dump complete', gzip.decompress(archive.read_bytes()))
            self.assertEqual(target.read_text(), 'untouched')

    def test_purge_apres_succes_seulement(self):
        for panne in (True, False):
            with self.subTest(panne=panne), tempfile.TemporaryDirectory() as dossier:
                root = pathlib.Path(dossier)
                anciennes = [root / f"hub-{i}.sql.gz" for i in range(3)]
                for fichier in anciennes:
                    fichier.touch()
                    os.utime(fichier, (1, 1))
                copie = 'exit 1' if panne else 'for f do :; done; echo "PostgreSQL database dump complete" | gzip > "$f"'
                self.boucle(root, 1, copie)
                self.assertEqual([f.exists() for f in anciennes], [panne] * 3)
                self.assertEqual((root / "alerte").exists(), panne)
                self.assertEqual(len(list(root.glob("hub-*.sql.gz"))), 3 if panne else 1)

    def test_heure_absente(self):
        with tempfile.TemporaryDirectory() as dossier:
            root = pathlib.Path(dossier)
            self.boucle(root, 5, 'for f do :; done; echo "PostgreSQL database dump complete" | gzip > "$f"')
            archives = sorted(f.name for f in root.glob("hub-*.sql.gz"))
            self.assertEqual(archives, [
                f"hub-202703{j}-0{3 if j in (28, 29) else 2}30.sql.gz" for j in range(26, 31)])

    def boucle(self, root, jours, copie):
        def date(j):
            return subprocess.check_output(["date", "-d", f"2027-03-{j} 00:00", "+%s"],
                                           env=dict(os.environ, TZ="Europe/Paris"), text=True).strip()
        (root / "heure").write_text(date(26))
        for nom, texte in {
            "date": """now=$(cat heure)
case "$1" in
  -d) jour=$(/bin/date -d "@$now" +%F)
      # Le changement d'heure rend 02:30 impossible le dimanche.
      [ "$jour" != "2027-03-28" ] || exit 1
      if [ "$jour" = "2027-03-27" ] && [ "$2" = "tomorrow 02:30" ]; then
        exec /bin/date -d "2027-03-28 03:30" +%s
      fi
      case "$2" in
        tomorrow*) jour=$(/bin/date -d "$jour +1 day" +%F);;
      esac
      /bin/date -d "$jour ${2##* }" +%s;;
  *) /bin/date -d "@$now" "$1";;
esac""",
            "sleep": """next=$(($(cat heure)+$1))
echo "$next" > heure
[ "$next" -lt "$FIN" ]""",
            "pg_dump": copie,
        }.items():
            f = root / nom
            f.write_text("#!/bin/sh\n" + texte + "\n")
            f.chmod(0o700)
        script = pathlib.Path(__file__).with_name("backup.sh").read_text()
        script = script.replace("/backups", str(root)).replace("/tmp/rtkc-backup-failed", str(root / "alerte"))
        env = dict(os.environ, PATH=f"{root}:/usr/bin:/bin", TZ="Europe/Paris", FIN=date(26 + jours),
                   BACKUP_KEEP_DAYS="14", BACKUP_AT="02:30")
        r = subprocess.run(["sh", "-c", script], env=env, cwd=root, capture_output=True, timeout=12)
        self.assertEqual(r.returncode, 1, r.stderr)

if __name__ == '__main__':
    unittest.main()
