from pathlib import Path
import tempfile
import unittest

from controller import Refused
from ginan_install import controller, provision
from output_gate import OutputGate


class Deployment:
    def __init__(self):
        self.authority = True
        self.withdrawals = 0

    def hub_is_authoritative(self):
        return self.authority

    def deny_outputs(self):
        self.withdrawals += 1


class InstallTests(unittest.TestCase):
    def test_journal_restart_does_not_grant_publication_or_reset_generation(self):
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary) / "controller"
            provision(directory)
            with self.assertRaises(FileExistsError):
                provision(directory)
            deployment = Deployment()
            options = dict(workers=("primary", "standby"), deployment=deployment,
                           gate=OutputGate(), collector=None, gateway_check=None,
                           evidence=lambda _: None)
            with controller(directory, **options) as service:
                self.assertEqual(service.controller.state["phase"], "idle")
                service.controller._record("converging", "fixture", worker="primary", generation=7)
            with controller(directory, **options) as service:
                self.assertEqual(service.controller.state["phase"], "blocked")
                self.assertEqual(service.controller.state["generation"], 7)
            self.assertEqual(deployment.withdrawals, 1)
            deployment.authority = False
            with self.assertRaises(Refused):
                with controller(directory, **options):
                    self.fail("standby started the controller")
            self.assertEqual(deployment.withdrawals, 1)
