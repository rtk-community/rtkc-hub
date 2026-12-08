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

if __name__ == '__main__':
    unittest.main()
