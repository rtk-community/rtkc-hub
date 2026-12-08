"""Keep the installed Station watchdog directives aligned with the unit."""
import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]


class WatchdogInstallerTest(unittest.TestCase):
    def test_generated_main_service_matches_watchdog_directives(self):
        deploy = ROOT / "deploy" / "station"
        template = (deploy / "rtkc-station.service").read_text(encoding="utf-8")
        installer = (deploy / "install.sh").read_text(encoding="utf-8")
        service = installer.split("[Service]", 1)[1].split("[Install]", 1)[0]
        for directive in ("WatchdogSec", "NotifyAccess"):
            expected = re.findall(rf"^{directive}=.+$", template, re.M)
            self.assertEqual(len(expected), 1)
            self.assertEqual(re.findall(rf"^{directive}=.+$", service, re.M), expected)


if __name__ == "__main__":
    unittest.main()
