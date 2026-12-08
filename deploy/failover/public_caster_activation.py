"""Activate one prepared public caster through an explicit site adapter."""
import re

from controller import Refused


def recovered(state):
    failure = {key: value for key, value in state.items() if key != "failures"}
    return {"schema": 1, "phase": "idle", "last_failure": failure,
            "failures": [*state.get("failures", []), failure][-8:]}


def activate(store, site, revision, artifact, *, confirmed=False):
    if confirmed is not True:
        raise Refused("public caster activation requires explicit confirmation")
    if type(revision) is not int or revision < 1:
        raise Refused("invalid catalogue revision")
    if not isinstance(artifact, str) or not re.fullmatch(r"[a-f0-9]{64}", artifact):
        raise Refused("prepared artifact fingerprint required")

    def require_current():
        if site.authoritative() is not True or site.revision() != revision:
            raise Refused("catalogue revision or serving authority changed")

    site.preflight(artifact)
    with site.exclusive():
        prior = store.load()
        if (prior.get("schema") != 1 or prior.get("phase") != "idle"
                or set(prior) - {"schema", "phase", "last_failure", "failures"}):
            raise Refused("explicit reconciliation required")
        require_current()
        if site.verify_prepared(artifact) is not True:
            raise Refused("prepared caster configuration not verified")
        intent = {"schema": 1, "phase": "preparing_route", "revision": revision, "artifact": artifact}
        intent["dns"] = site.route_record()
        history = prior.get("failures")
        if history is None and "last_failure" in prior:
            history = [prior["last_failure"]]
        if history is not None and (not isinstance(history, list)
                                    or any(not isinstance(entry, dict) for entry in history)):
            raise Refused("invalid recovery history")
        if history:
            intent["failures"] = history[-8:]
        store.save(intent)
        try:
            def checkpoint(step):
                intent["step"] = step
                store.save(dict(intent))

            site.prepare_route(artifact, require_current, checkpoint)
            if site.verify_certificate(artifact) is not True:
                raise Refused("certificate admission failed")
            if site.verify_dns_and_reachability(artifact) is not True:
                raise Refused("public route evidence missing")
            require_current()
            intent = {**intent, "phase": "switching"}
            store.save(dict(intent))
            site.switch(artifact)
            require_current()
            if site.verify_serving(artifact) is not True:
                raise Refused("serving configuration unconfirmed")
            store.save({**intent, "phase": "applied"})
        except BaseException:
            state = {**intent, "phase": "uncertain", "interrupted_phase": intent["phase"]}
            store.save(state)
            try:
                site.restore(state, require_current)
            except Exception:
                pass  # Retain the durable journal for explicit reconciliation.
            else:
                store.save(recovered(state))
            raise


def reconcile(store, site, *, confirmed=False):
    if confirmed is not True:
        raise Refused("explicit reconciliation confirmation required")
    with site.exclusive():
        state = store.load()
        if state.get("phase") not in {"preparing_route", "switching", "uncertain"}:
            raise Refused("no interrupted activation")
        site.preflight(state["artifact"])
        if state.get("dns") != site.route_record():
            raise Refused("registered DNS route does not match interrupted activation")

        def require_current():
            if site.authoritative() is not True or site.revision() != state["revision"]:
                raise Refused("catalogue revision or serving authority changed")

        site.restore(state, require_current)
        store.save(recovered(state))
