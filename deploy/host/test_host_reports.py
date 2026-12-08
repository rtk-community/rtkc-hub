import pathlib
import runpy
import tempfile
import unittest

helpers = runpy.run_path(str(pathlib.Path(__file__).with_name("write-host-report.py")))
publish = helpers["publish"]
take_request = helpers["take_request"]
hub_notes = helpers["hub_notes"]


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
