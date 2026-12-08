from contextlib import nullcontext
import unittest

from controller import Refused
from public_caster_activation import activate, reconcile
from public_caster_site import PublicCasterSite


class Store:
    value = {"schema": 1, "phase": "idle"}

    def load(self):
        return self.value

    def save(self, value):
        self.value = value


class Site:
    exclusive = staticmethod(nullcontext)
    authoritative = staticmethod(lambda: True)
    revision = staticmethod(lambda: 4)
    verify_prepared = staticmethod(lambda _: True)
    verify_certificate = staticmethod(lambda _: True)
    verify_dns_and_reachability = staticmethod(lambda _: True)
    verify_serving = staticmethod(lambda _: True)
    withdraw_if_matching = staticmethod(lambda _: True)

    def __init__(self):
        self.switches = []

    def preflight(self, artifact):
        pass

    def route_record(self):
        return {"name": "caster.fixture.invalid"}

    def restore(self, state, require_current):
        raise Refused("no recovery proof")

    def prepare_route(self, artifact, require_current, checkpoint):
        require_current()

    def switch(self, artifact):
        self.switches.append(artifact)


class ActivationTests(unittest.TestCase):
    def test_confirmation_and_route_are_required_before_switch(self):
        store, site = Store(), Site()
        with self.assertRaises(Refused):
            activate(store, site, 4, "a" * 64)
        site.verify_dns_and_reachability = lambda _: False
        with self.assertRaises(Refused):
            activate(store, site, 4, "a" * 64, confirmed=True)
        self.assertEqual(site.switches, [])
        self.assertEqual(store.load()["phase"], "uncertain")

    def test_unverified_switch_is_not_retried(self):
        store, site = Store(), Site()
        site.verify_serving = lambda _: False
        for _ in range(2):
            with self.assertRaises(Refused):
                activate(store, site, 4, "a" * 64, confirmed=True)
        self.assertEqual(site.switches, ["a" * 64])
        self.assertEqual(store.load()["phase"], "uncertain")

    def test_verified_switch_is_recorded(self):
        store, site = Store(), Site()
        activate(store, site, 4, "a" * 64, confirmed=True)
        self.assertEqual(site.switches, ["a" * 64])
        self.assertEqual(store.load()["phase"], "applied")

    def test_dns_acme_then_switch_with_durable_intent(self):
        store, deployment = Store(), Site()
        events = []

        class DNS:
            name = "caster.fixture.invalid"

            def publish(self, old, new, authority):
                self.assertion()
                self.assert_authority = authority()
                events.append(("dns", old, new))

            def read(self):
                return "192.0.2.1", 60

            def assertion(self):
                if store.load()["phase"] != "preparing_route":
                    raise AssertionError("DNS changed before durable intent")

        class ACME:
            def ensure_certificate(self, artifact, hostname):
                events.append(("acme", hostname))
                return True

        deployment.switch = lambda _: events.append(("switch",))
        site = PublicCasterSite(deployment, DNS(), ACME(),
                                "192.0.2.1", "192.0.2.2", "a" * 64)
        activate(store, site, 4, "a" * 64, confirmed=True)
        self.assertEqual(events, [
            ("dns", "192.0.2.1", "192.0.2.2"),
            ("acme", "caster.fixture.invalid"), ("switch",),
        ])
        self.assertEqual(store.load()["phase"], "applied")


    def test_route_errors_and_reconciliation(self):
        for failure in ("dns", "acme", "authority", "artifact"):
            with self.subTest(failure=failure):
                store, deployment = Store(), Site()
                address = ["192.0.2.1"]
                authority = [True]
                withdrawn = []

                class DNS:
                    name = "caster.fixture.invalid"

                    def publish(self, old, new, allowed):
                        self.assert_allowed = allowed()
                        if failure == "dns" and new == "192.0.2.2":
                            raise Refused("simulated DNS failure")
                        if address[0] != old:
                            raise Refused("unexpected record")
                        address[0] = new

                    def read(self):
                        return address[0], 60

                class ACME:
                    def ensure_certificate(self, artifact, hostname):
                        return failure != "acme"

                def switch(_):
                    authority[0] = False

                def withdraw(artifact):
                    if artifact not in withdrawn:
                        withdrawn.append(artifact)
                    return True

                deployment.authoritative = lambda: authority[0]
                deployment.switch = switch
                deployment.withdraw_if_matching = withdraw
                site = PublicCasterSite(deployment, DNS(), ACME(),
                                        "192.0.2.1", "192.0.2.2", "a" * 64)
                with self.assertRaises(Refused):
                    activate(store, site, 4, ("b" if failure == "artifact" else "a") * 64,
                             confirmed=True)
                if failure == "authority":
                    self.assertEqual(withdrawn, ["a" * 64])
                    self.assertEqual(store.load()["interrupted_phase"], "switching")
                    self.assertEqual(store.load()["dns"]["old"], "192.0.2.1")
                    self.assertEqual(address[0], "192.0.2.2")
                    authority[0] = True
                    reconcile(store, site, confirmed=True)
                    self.assertEqual(withdrawn, ["a" * 64])
                self.assertEqual(address[0], "192.0.2.1")
                self.assertEqual(store.load()["phase"], "idle")

    def test_rollback_refuses_third_party_address_without_writing(self):
        from unittest.mock import Mock

        dns = Mock()
        dns.read.return_value = ("192.0.2.3", 60)
        site = PublicCasterSite(Site(), dns, Mock(), "192.0.2.1", "192.0.2.2", "a" * 64)
        state = {"phase": "uncertain", "interrupted_phase": "preparing_route",
                 "step": "publishing_dns"}
        with self.assertRaisesRegex(Refused, "DNS changed outside"):
            site.restore(state, lambda: None)
        dns.publish.assert_not_called()

    def test_reconciled_failures_are_kept_across_attempts(self):
        from unittest.mock import Mock

        store = Store()
        dns, acme = Mock(), Mock()
        dns.name = "caster.fixture.invalid"
        dns.read.return_value = ("192.0.2.1", 60)
        acme.ensure_certificate.return_value = False
        site = PublicCasterSite(Site(), dns, acme, "192.0.2.1", "192.0.2.2", "a" * 64)
        for _ in range(2):
            with self.assertRaisesRegex(Refused, "ACME certificate unavailable"):
                activate(store, site, 4, "a" * 64, confirmed=True)
            self.assertEqual(store.load()["phase"], "idle")
        self.assertEqual(len(store.load()["failures"]), 2)
