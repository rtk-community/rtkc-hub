import os
import pathlib
import runpy
import tempfile
import unittest

helpers = runpy.run_path(str(pathlib.Path(__file__).with_name("write-host-report.py")))
publish = helpers["publish"]
take_request = helpers["take_request"]
hub_notes = helpers["hub_notes"]
mark_installed = helpers["mark_installed"]

T0 = 1798200000.0  # 2026-12-25T12:00:00Z


def iso(t, frac=False):
    import datetime
    d = datetime.datetime.fromtimestamp(t, datetime.timezone.utc)
    return d.strftime("%Y-%m-%dT%H:%M:%S.%fZ" if frac else "%Y-%m-%dT%H:%M:%SZ")


def dated(root, action="upgrade", asked=T0, minutes=10, by="admin"):
    import json
    (root / "request.json").write_text(json.dumps({
        "action": action, "id": iso(asked, True), "requested_at": iso(asked),
        "not_after": iso(asked + minutes * 60), "requested_by": by}))


class HostReportTest(unittest.TestCase):
    def test_request_is_claimed_once_and_external_file_is_never_read(self):
        with tempfile.TemporaryDirectory() as path:
            root = pathlib.Path(path)
            request = root / "request"
            request.write_text("prune\n")
            self.assertEqual(take_request(root), "prune")
            self.assertEqual(take_request(root), "")
            outside = root / "outside"
            outside.write_text("reboot")
            request.symlink_to(outside)
            with self.assertRaises(OSError):
                take_request(root)
            self.assertEqual(outside.read_text(), "reboot")
            self.assertFalse(request.is_symlink())
            request.write_text("upgrade" + " " * 130)
            self.assertEqual(take_request(root), "")

    def test_request_left_during_an_update_is_refused_for_good(self):
        with tempfile.TemporaryDirectory() as path:
            root = pathlib.Path(path)
            self.assertEqual(helpers["refuse_request"](root), "")
            dated(root, action="reboot")
            self.assertEqual(helpers["refuse_request"](root), "reboot")
            self.assertFalse((root / "request.json").exists())
            dated(root, action="reboot")  # réécrite telle quelle par le conteneur
            self.assertEqual(take_request(root, now=T0 + 60), "")
            for bad in ("[" * 4000, "[]", '{"action": "rm -rf", "id": "1"}', '{"action": "reboot", "id": 1}'):
                (root / "request.json").write_text(bad)
                self.assertEqual(helpers["refuse_request"](root), "")
                self.assertFalse((root / "request.json").exists())
            (root / "request").write_text("prune\n")
            self.assertEqual(helpers["refuse_request"](root), "prune")
            self.assertFalse((root / "request").exists())

    def test_incident_request_pending_before_installation_is_refused(self):
        # 20/12/2026 : demande créée à 12:01:43Z, agent installé à 12:08, exécutée à 12:08:45.
        with tempfile.TemporaryDirectory() as path:
            root = pathlib.Path(path)
            dated(root, asked=T0)
            self.assertTrue(mark_installed(root, now=T0 + 7 * 60))
            self.assertFalse(mark_installed(root, now=T0 + 20 * 60))
            self.assertEqual(take_request(root, now=T0 + 7 * 60 + 45), "")
            self.assertFalse((root / "request.json").exists())
            legacy = root / "request"
            legacy.write_text("upgrade\n")
            os.utime(legacy, (T0 + 60, T0 + 60))
            self.assertEqual(take_request(root, now=T0 + 7 * 60 + 45), "")
            self.assertFalse(legacy.exists())
            # Redemandée après l'installation : exécutée, une seule fois.
            dated(root, asked=T0 + 9 * 60)
            self.assertEqual(take_request(root, now=T0 + 10 * 60), "upgrade")
            dated(root, asked=T0 + 9 * 60)
            self.assertEqual(take_request(root, now=T0 + 11 * 60), "")

    def test_dated_request_expires_and_is_never_run_twice(self):
        with tempfile.TemporaryDirectory() as path:
            root = pathlib.Path(path)
            mark_installed(root, now=T0 - 3600)
            dated(root, action="reboot", asked=T0)
            self.assertEqual(take_request(root, now=T0 + 10 * 60 + 1), "")
            dated(root, action="reboot", asked=T0, minutes=600)
            self.assertEqual(take_request(root, now=T0 + 31 * 60), "")
            dated(root, action="reboot", asked=T0 + 3600)
            self.assertEqual(take_request(root, now=T0), "")
            dated(root, action="format-disk", asked=T0)
            self.assertEqual(take_request(root, now=T0 + 60), "")
            (root / "request.json").write_text("{not json")
            self.assertEqual(take_request(root, now=T0 + 60), "")
            dated(root, action="prune", asked=T0)
            (root / "request").write_text("reboot\n")
            self.assertEqual(take_request(root, now=T0 + 60), "prune")
            self.assertFalse((root / "request").exists())
            self.assertEqual(take_request(root, now=T0 + 61), "")

    def test_published_version_and_check_requests_need_an_exact_form(self):
        good = ["hub-check", "hub-update@v1.0.1", "hub-update@v1.2.3-rc.10", "hub-update@v0.0.0"]
        bad = ["hub-update@", "hub-update@1.0.1", "hub-update@v1.0", "hub-update@v1.0.1 ", "hub-update@v1.0.1\n",
               "hub-update@v01.0.1", "hub-update@v1.0.1-rc.0", "hub-update@v1.0.1-beta", "hub-update@--help",
               "hub-update@v1.0.1;reboot", "hub-update@v1.0.1@v1", "hub-update@v\u0661.0.1", "hub-check@v1.0.1",
               "hub-update@v100000.0.0", ["hub-check"], None, 3]
        with tempfile.TemporaryDirectory() as path:
            root = pathlib.Path(path)
            mark_installed(root, now=T0 - 3600)
            for i, action in enumerate(good + bad):
                dated(root, action=action, asked=T0 + i)
                self.assertEqual(take_request(root, now=T0 + 60), action if action in good else "", repr(action))
            # Ancien fichier sans date ni auteur : jamais pour ces demandes.
            for action in good:
                (root / "request").write_text(action + "\n")
                os.utime(root / "request", (T0, T0))
                self.assertEqual(take_request(root, now=T0 + 60), "", action)
            (root / "request").write_text("hub-update\n")
            os.utime(root / "request", (T0, T0))
            self.assertEqual(take_request(root, now=T0 + 60), "hub-update")

    def test_old_undated_request_must_be_recent(self):
        with tempfile.TemporaryDirectory() as path:
            root = pathlib.Path(path)
            legacy = root / "request"
            legacy.write_text("prune\n")
            os.utime(legacy, (T0, T0))
            self.assertEqual(take_request(root, now=T0 + 7 * 60), "")
            legacy.write_text("prune\n")
            os.utime(legacy, (T0, T0))
            self.assertEqual(take_request(root, now=T0 + 60), "prune")

    def test_destination_link_is_replaced_and_directory_link_is_refused(self):
        with tempfile.TemporaryDirectory() as path:
            root = pathlib.Path(path)
            reports = root / "reports"
            reports.mkdir()
            outside = root / "outside"
            outside.write_bytes(b"original")
            report = reports / "updates.json"
            report.symlink_to(outside)
            publish(reports, report.name, b"new")
            self.assertFalse(report.is_symlink())
            self.assertEqual(report.read_bytes(), b"new")
            with self.assertRaises(ValueError):
                publish(reports, report.name, b" \n")
            self.assertEqual(report.read_bytes(), b"new")
            self.assertEqual(outside.read_bytes(), b"original")
            link = root / "link"
            link.symlink_to(reports, target_is_directory=True)
            with self.assertRaises(OSError):
                publish(link, report.name, b"blocked")

    def test_hub_notes_are_bounded_and_reject_malformed_lines(self):
        log = "abc1234\tCorrige la bascule\n" "zzz\tpas une révision\n" "def5678\t\x1b[31mrouge\x07\n" \
              "sans-tabulation\n" "0123456\t" + "x" * 300 + "\n"
        self.assertEqual(hub_notes(log), [
            {"rev": "abc1234", "subject": "Corrige la bascule"},
            {"rev": "def5678", "subject": "[31mrouge"},
            {"rev": "0123456", "subject": "x" * 200},
        ])
        many = "".join("%07x\tn%d\n" % (i, i) for i in range(30))
        self.assertEqual(len(hub_notes(many)), 20)
        self.assertEqual(hub_notes(""), [])


if __name__ == "__main__":
    unittest.main()
