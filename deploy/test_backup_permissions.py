import gzip, json, os, pathlib, re, stat, subprocess, tempfile, time, unittest

ECHEC, DEPART = ".copie-en-echec", "tmp/rtkc-backup-depart"  # témoins : dans /backups, et dans /tmp

def script_pour(root):
    """backup.sh, avec /backups et le /tmp du conteneur (perdu quand il est recréé) sous `root`."""
    (root / "tmp").mkdir(exist_ok=True)
    texte = pathlib.Path(__file__).with_name("backup.sh").read_text()
    return texte.replace("/tmp/", f"{root}/tmp/").replace("/backups", str(root))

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
            script = pathlib.Path(__file__).with_name('backup.sh').read_text().replace('/backups', str(root)).replace('/tmp/rtkc-backup', str(root / 'temoin'))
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
                self.assertEqual((root / ECHEC).exists(), panne)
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
        env = dict(os.environ, PATH=f"{root}:/usr/bin:/bin", TZ="Europe/Paris", FIN=date(26 + jours),
                   BACKUP_KEEP_DAYS="14", BACKUP_AT="02:30")
        r = subprocess.run(["sh", "-c", script_pour(root)], env=env, cwd=root, capture_output=True, timeout=12)
        self.assertEqual(r.returncode, 1, r.stderr)

    def sonde(self, root):
        """La sonde du service backup, telle qu'écrite dans docker-compose.yml ; code et message."""
        ici = pathlib.Path(__file__).resolve().parent
        compose = (ici.parent / "docker-compose.yml").read_text()
        bloc = re.search(r"^  backup:\n(.*?)^\w", compose, re.M | re.S).group(1)
        m = re.search(r"^    healthcheck:\n      test: (\[.*\])$", bloc, re.M)
        self.assertIsNotNone(m, "service backup sans sonde")
        test = json.loads(m.group(1))
        self.assertEqual(test[:3], ["CMD", "/bin/sh", "/usr/local/bin/hub-backup"])
        script = root / "hub-backup"
        script.write_text(script_pour(root))
        r = subprocess.run(["sh", str(script), *test[3:]], capture_output=True, text=True, timeout=5)
        return r.returncode, r.stdout

    def test_sonde_dit_echec_et_absence(self):
        with tempfile.TemporaryDirectory() as dossier:
            root = pathlib.Path(dossier)
            # Installation neuve : 26 h pour la première copie, puis en erreur.
            self.assertNotEqual(self.sonde(root)[0], 0)
            (root / DEPART).touch()
            self.assertEqual(self.sonde(root)[0], 0)
            os.utime(root / DEPART, (time.time() - 27 * 3600,) * 2)
            self.assertIn("26 h", self.sonde(root)[1])
            # Copie de la nuit : bonne 25 h (heure d'hiver), plus à 27 h, même avec les copies d'une mise à jour
            # ou de l'archive chiffrée.
            nuit = root / "hub-20270326-0230.sql.gz"
            nuit.touch()
            os.utime(nuit, (time.time() - 25 * 3600,) * 2)
            self.assertEqual(self.sonde(root), (0, ""))
            os.utime(nuit, (time.time() - 27 * 3600,) * 2)
            (root / "hub-avant-maj-20270327-101500.sql.gz").touch()
            (root / "hub-20270327-0400-chiffree.sql.gz").touch()
            self.assertNotEqual(self.sonde(root)[0], 0)
            # Dernière copie en échec : en erreur même si la précédente est récente.
            os.utime(nuit)
            (root / ECHEC).touch()
            code, dit = self.sonde(root)
            self.assertNotEqual(code, 0)
            self.assertIn("échec", dit)

    def test_sonde_apres_une_nuit(self):
        bon = 'for f do :; done; echo "PostgreSQL database dump complete" | gzip > "$f"'
        for copie, sain in ((bon, True), ("exit 1", False)):
            with self.subTest(sain=sain), tempfile.TemporaryDirectory() as dossier:
                root = pathlib.Path(dossier)
                self.boucle(root, 1, copie)
                self.assertEqual(self.sonde(root)[0] == 0, sain)

    def lancer(self, root, *args, copie):
        """Le script lancé une fois avec un faux pg_dump ; « sleep » échoue, ce qui arrête la boucle."""
        for nom, texte in (("pg_dump", copie), ("sleep", "exit 1")):
            f = root / nom
            f.write_text("#!/bin/sh\n" + texte + "\n")
            f.chmod(0o700)
        script = root / "hub-backup"
        script.write_text(script_pour(root))
        env = dict(os.environ, PATH=f"{root}:/usr/bin:/bin")
        return subprocess.run(["sh", str(script), *args], env=env, capture_output=True, text=True, timeout=12)

    BON = 'for f do :; done; echo "PostgreSQL database dump complete" | gzip > "$f"'

    def test_detail_et_empreinte(self):
        import hashlib
        from unittest.mock import patch
        for valeur in (None, '0', '1', 'invalide'):
            with self.subTest(valeur=valeur), tempfile.TemporaryDirectory() as dossier, patch.dict(os.environ):
                racine = pathlib.Path(dossier)
                os.environ.pop('HUB_BACKUP_DETAIL', None)
                if valeur is not None:
                    os.environ['HUB_BACKUP_DETAIL'] = valeur
                choix = racine / 'choix'
                r = self.lancer(racine, 'maintenant', copie=f'printf "%s\\n" "$@" > "{choix}"\n' + self.BON)
                if valeur == 'invalide':
                    self.assertNotEqual(r.returncode, 0)
                    self.assertFalse(choix.exists())
                    self.assertTrue((racine / ECHEC).exists())
                    continue
                self.assertEqual(r.returncode, 0, r.stderr)
                exclusions = [a for a in choix.read_text().splitlines() if a.startswith('--exclude')]
                self.assertEqual(exclusions, [] if valeur == '1' else [
                    '--exclude-table-data=public.stream_qc', '--exclude-table-data=public.stream_sky',
                    '--exclude-table-data=public.stream_qc_part_*', '--exclude-table-data=public.stream_sky_part_*',
                    '--exclude-table-data=public.watch_hour'])
                fichier, = racine.glob('hub-*.sql.gz')
                profil = racine / ('.profil-' + fichier.name)
                empreinte = hashlib.sha256(fichier.read_bytes()).hexdigest()
                self.assertEqual(profil.read_text(), f"{valeur or '0'} {empreinte}\n")
                self.assertEqual(stat.S_IMODE(profil.stat().st_mode), 0o600)

    def test_taille_ou_arret_de_la_publication(self):
        from unittest.mock import patch
        for limite, message in [('8589934592', '8 Gio'), ('68719476736', '64 Gio'), (None, 'échec')]:
            with self.subTest(limite=limite), tempfile.TemporaryDirectory() as dossier:
                racine = pathlib.Path(dossier)
                ancienne = racine / 'hub-20000101-0000.sql.gz'
                ancienne.write_bytes(b'ancien fichier')
                texte = script_pour(racine)
                if limite:
                    self.assertIn(limite, texte)
                    texte = texte.replace(limite, '2')
                else:
                    commande = racine / 'mv'
                    commande.write_text('#!/bin/sh\nexit 1\n')
                    commande.chmod(0o700)
                with patch.dict(globals(), script_pour=lambda _: texte):
                    r = self.lancer(racine, 'maintenant', copie=self.BON)
                self.assertNotEqual(r.returncode, 0)
                self.assertIn(message, r.stderr)
                self.assertTrue((racine / ECHEC).exists())
                self.assertEqual(list(racine.glob('hub-*.sql.gz')), [ancienne])
                self.assertEqual(ancienne.read_bytes(), b'ancien fichier')
                self.assertFalse(list(racine.glob('.profil*')))

    def test_purge_apres_interruption_prolongee(self):
        with tempfile.TemporaryDirectory() as dossier:
            root = pathlib.Path(dossier)
            bonne = gzip.compress(b'-- PostgreSQL database dump complete\n')
            for jour, contenu in [(1, bonne), (2, bonne), (3, gzip.compress(b'inachevee'))]:
                f = root / f'hub-2027010{jour}-0230.sql.gz'
                f.write_bytes(contenu)
                os.utime(f, (jour, jour))
            r = self.lancer(root, "maintenant", copie=self.BON)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual((root / 'hub-20270102-0230.sql.gz').read_bytes(), bonne)
            self.assertFalse((root / 'hub-20270101-0230.sql.gz').exists())
            self.assertEqual(len(list(root.glob("hub-*.sql.gz"))), 2)

    def test_erreur_de_purge_signalee(self):
        with tempfile.TemporaryDirectory() as dossier:
            root = pathlib.Path(dossier)
            erreur = root / 'find'
            erreur.write_text('#!/bin/sh\nexit 1\n')
            erreur.chmod(0o700)
            r = self.lancer(root, "maintenant", copie=self.BON)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn('purge des sauvegardes impossible', r.stderr)
            self.assertTrue((root / ECHEC).exists())

    def test_suppression_impossible_signalee(self):
        with tempfile.TemporaryDirectory() as dossier:
            root = pathlib.Path(dossier)
            vieille = root / 'hub-20260101-0230.sql.gz'
            vieille.touch()
            os.utime(vieille, (1, 1))
            erreur = root / 'rm'
            erreur.write_text('#!/bin/sh\ncase "$*" in *hub-20260101*) exit 1;; esac\nexec /bin/rm "$@"\n')
            erreur.chmod(0o700)
            r = self.lancer(root, "maintenant", copie=self.BON)
            self.assertNotEqual(r.returncode, 0)
            self.assertIn('purge des sauvegardes impossible', r.stderr)
            self.assertTrue(vieille.exists() and (root / ECHEC).exists())

    def test_machine_rallumee_apres_trois_jours(self):
        """Le journal dit pourquoi la sonde échoue ; une copie faite à la main la remet d'accord."""
        with tempfile.TemporaryDirectory() as dossier:
            root = pathlib.Path(dossier)
            vieille = root / "hub-20270326-0230.sql.gz"
            vieille.touch()
            os.utime(vieille, (time.time() - 72 * 3600,) * 2)
            r = self.lancer(root, copie=self.BON)
            self.assertIn("plus de 26 h", r.stderr)
            self.assertIn(vieille.name, r.stderr)
            self.assertIn("arrêtés à l'heure de la copie", r.stderr)
            self.assertNotIn("ALERTE", r.stderr)  # attendu par scripts/exercice-restauration.sh
            self.assertNotEqual(self.sonde(root)[0], 0)
            r = self.lancer(root, "maintenant", copie=self.BON)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(self.sonde(root), (0, ""))

    def test_copie_a_la_main_apres_un_echec(self):
        with tempfile.TemporaryDirectory() as dossier:
            root = pathlib.Path(dossier)
            r = self.lancer(root, "maintenant", copie="exit 1")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("échec", self.sonde(root)[1])
            r = self.lancer(root, "maintenant", copie=self.BON)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(self.sonde(root), (0, ""))

    def test_echec_garde_quand_le_conteneur_est_recree(self):
        """Copie en échec, puis conteneur recréé (/tmp vide) : l'échec reste dit jusqu'à une copie réussie."""
        with tempfile.TemporaryDirectory() as dossier:
            root = pathlib.Path(dossier)
            veille = root / "hub-20270326-0230.sql.gz"
            veille.touch()
            os.utime(veille, (time.time() - 24.2 * 3600,) * 2)
            self.assertNotEqual(self.lancer(root, "maintenant", copie="exit 1").returncode, 0)
            self.assertIn("échec", self.sonde(root)[1])
            for f in (root / "tmp").iterdir():
                f.unlink()
            self.lancer(root, copie=self.BON)  # le conteneur redémarre et attend la prochaine nuit
            self.assertIn("échec", self.sonde(root)[1])
            self.assertEqual(self.lancer(root, "maintenant", copie=self.BON).returncode, 0)
            self.assertEqual(self.sonde(root), (0, ""))

    def test_heure_de_la_copie_retardee(self):
        """BACKUP_AT repoussé : conteneur recréé, prochaine copie plus de 26 h après la précédente."""
        with tempfile.TemporaryDirectory() as dossier:
            root = pathlib.Path(dossier)
            nuit = root / "hub-20270326-0230.sql.gz"
            nuit.touch()
            os.utime(nuit, (time.time() - 8 * 3600,) * 2)
            self.assertIn(nuit.name, self.lancer(root, copie=self.BON).stdout)
            os.utime(nuit, (time.time() - 27 * 3600,) * 2)  # 19 h plus tard
            os.utime(root / DEPART, (time.time() - 19 * 3600,) * 2)
            self.assertEqual(self.sonde(root), (0, ""))
            os.utime(root / DEPART, (time.time() - 27 * 3600,) * 2)
            self.assertNotEqual(self.sonde(root)[0], 0)

    def test_copie_bloquee_abandonnee(self):
        """pg_dump qui ne finit pas : la limite de temps le coupe (délai de 6 h ramené à 1 s)."""
        with tempfile.TemporaryDirectory() as dossier:
            root = pathlib.Path(dossier)
            (root / "timeout").write_text('#!/bin/sh\n[ "$1" = 6h ] || exit 9\nshift\nexec /usr/bin/timeout 1 "$@"\n')
            (root / "timeout").chmod(0o700)
            debut = time.monotonic()
            self.boucle(root, 1, "exec /bin/sleep 8")
            self.assertLess(time.monotonic() - debut, 6)
            self.assertTrue((root / ECHEC).exists())
            self.assertEqual(list(root.glob("*.sql.gz")), [])

if __name__ == '__main__':
    unittest.main()
