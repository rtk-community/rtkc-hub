"""Compose the registered DNS record and an explicit ACME installation adapter."""
from controller import Refused


class PublicCasterSite:
    def __init__(self, deployment, dns, acme, old_address, address, artifact):
        self.deployment = deployment
        self.dns = dns
        self.acme = acme
        self.old_address = old_address
        self.address = address
        self.artifact = artifact

    def __getattr__(self, name):
        return getattr(self.deployment, name)

    def preflight(self, artifact):
        if artifact != self.artifact:
            raise Refused("DNS and ACME are registered for a different artifact")
        for method in ("exclusive", "authoritative", "revision", "verify_prepared",
                       "verify_dns_and_reachability", "verify_certificate", "switch",
                       "verify_serving", "withdraw_if_matching"):
            if not callable(getattr(self.deployment, method, None)):
                raise Refused(f"missing deployment method {method}")
        if not all(callable(getattr(self.dns, method, None)) for method in ("publish", "read")) or not callable(
                getattr(self.acme, "ensure_certificate", None)):
            raise Refused("missing DNS or ACME adapter")

    def route_record(self):
        return {"name": self.dns.name, "old": self.old_address, "new": self.address}

    def restore(self, state, require_current):
        phase = state.get("interrupted_phase", state["phase"])
        if phase == "switching":
            # Withdrawal must be fenced and idempotent: a proved absent artifact is success.
            withdraw = getattr(self.deployment, "withdraw_if_matching", None)
            if not callable(withdraw) or withdraw(self.artifact) is not True:
                raise Refused("local withdrawal of the matching artifact is unconfirmed")
        if state.get("step"):
            require_current()

            def authority():
                require_current()
                return True

            current, _ = self.dns.read()
            require_current()
            if current == self.old_address:
                return
            if current != self.address:
                raise Refused("DNS changed outside this activation")
            self.dns.publish(self.address, self.old_address, authority)

    def prepare_route(self, artifact, require_current, checkpoint):
        if artifact != self.artifact:
            raise Refused("DNS and ACME are registered for a different artifact")

        def authority():
            require_current()
            return True

        checkpoint("publishing_dns")
        self.dns.publish(self.old_address, self.address, authority)
        require_current()
        if self.deployment.verify_dns_and_reachability(artifact) is not True:
            raise Refused("DNS propagation or ACME challenge route unverified")
        require_current()
        checkpoint("issuing_certificate")
        if self.acme.ensure_certificate(artifact, self.dns.name) is not True:
            raise Refused("ACME certificate unavailable")
        require_current()
