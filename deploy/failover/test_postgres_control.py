import unittest
from postgres_control import PostgresControl, PostgresService
from unittest.mock import Mock


class ControlTests(unittest.TestCase):
    def setUp(self):
        self.calls = []
        self.state = "in production"
        self.active = True
        self.identity = "12345"
        self.fail = False
        def run(args):
            self.calls.append(args)
            if args[0].endswith("pg_controldata"):
                return 0, f"Database system identifier: {self.identity}\nDatabase cluster state: {self.state}\n"
            if args[-1] == "status":
                return (0 if self.active else 3), ""
            if args[-1] == "stop":
                self.active = False
                self.state = "shut down"
                if self.fail:
                    raise TimeoutError("simulated lost acknowledgement")
                return 0, ""
            raise AssertionError("unexpected command")
        self.control = PostgresControl(run, "/registered/data", "/registered/bin")

    def test_fast_stop_and_clean_evidence(self):
        self.assertEqual(self.control.stop("12345"), {"system_identifier": "12345", "clean_shutdown": True})
        stops = [a for a in self.calls if a[-1] == "stop"]
        self.assertEqual(len(stops), 1)
        self.assertIn("fast", stops[0])

    def test_wrong_identity_never_stops(self):
        with self.assertRaises(ValueError):
            self.control.stop("99999")
        self.assertFalse(any(a[-1] == "stop" for a in self.calls))

    def test_process_absence_is_not_clean_shutdown(self):
        self.active = False
        for state in ("in production", "shut down in recovery", "in crash recovery"):
            self.state = state
            with self.assertRaises(ValueError):
                self.control.stop("12345")

    def test_lost_ack_is_not_retried(self):
        self.fail = True
        with self.assertRaises(TimeoutError):
            self.control.stop("12345")
        self.assertEqual(sum(a[-1] == "stop" for a in self.calls), 1)
        self.assertTrue(self.control.clean("12345")["clean_shutdown"])

    def test_duplicate_or_oversized_evidence_refused(self):
        for output in ("Database system identifier: 1\nDatabase system identifier: 2\n", "x" * 8193):
            control = PostgresControl(lambda a: (0, output), "/data", "/bin")
            with self.assertRaises(ValueError):
                control.identity()


class ServiceTests(unittest.TestCase):
    def test_switch_persists_copy_and_failed_resume_does_not_revert(self):
        config, source, candidate = Mock(), Mock(), Mock()
        selection = {"data_directory": "/original"}
        config.load.side_effect = lambda: dict(selection)
        config.save.side_effect = lambda value: selection.update(value)
        start = Mock(return_value=False)
        active = Mock(return_value="/copy")
        service = PostgresService(config, {"/original": source, "/copy": candidate}.__getitem__,
                                  start, active, "123")
        service.switch("/original", "/copy")
        source.clean.assert_called_once_with("123")
        candidate.clean.assert_called_once_with("123")
        with self.assertRaisesRegex(ValueError, "restart unconfirmed"):
            service.resume("/copy")
        self.assertEqual(selection, {"data_directory": "/copy"})
        active.assert_not_called()
        start.return_value = True
        candidate.identity.return_value = {"system_identifier": "123"}
        candidate.running.return_value = True
        service.resume("/copy")
        active.assert_called_once()


if __name__ == "__main__":
    unittest.main()
