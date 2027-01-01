"""Publish a host report atomically without opening its destination for writing."""
import datetime
import json
import os
import re
import secrets
import stat
import subprocess
import sys
import time


def pare_feu(attendu):
    """État du pare-feu du Hub. La lecture ne modifie aucune règle."""
    if attendu == "0":
        return "unmanaged"
    if attendu != "1":
        return "unknown"  # Installation plus ancienne, choix de l'exploitant inconnu.
    try:
        tables = subprocess.run(["nft", "list", "tables"], capture_output=True, timeout=4, check=True)
        if b"table inet rtkc" not in tables.stdout.splitlines():
            return "absent"
        retour = subprocess.run(["systemctl", "is-active", "rtkc-pare-feu-retour.timer"],
                                capture_output=True, timeout=4)
        if retour.stdout.strip() == b"active":
            return "temporary"
        if retour.stdout.strip() != b"inactive":
            return "unknown"
        unite = subprocess.run(["systemctl", "is-enabled", "rtkc-pare-feu.service"],
                               capture_output=True, timeout=4)
    except (OSError, subprocess.SubprocessError):
        return "unknown"
    if unite.returncode == 0 and unite.stdout.strip() == b"enabled":
        return "enabled"
    if unite.stdout.strip() == b"disabled":
        return "temporary"
    return "unknown"


def publish(directory, name, payload):
    if name not in {"updates.json", "action-result.json", "action.log", "hub-check-done", "maj-suivi.json",
                    "veille.json"}:
        raise ValueError("invalid report name")
    if not payload.strip():
        raise ValueError("empty host report")
    fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    temporary = ".host-report-" + secrets.token_hex(16)
    try:
        out = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL,
                      0o600, dir_fd=fd)
        try:
            with os.fdopen(out, "wb") as stream:
                stream.write(payload)
                stream.flush()
                os.fchmod(stream.fileno(), 0o644)
                os.fsync(stream.fileno())
            os.replace(temporary, name, src_dir_fd=fd, dst_dir_fd=fd)
            os.fsync(fd)
        finally:
            try:
                os.unlink(temporary, dir_fd=fd)
            except FileNotFoundError:
                pass
    finally:
        os.close(fd)


ACTIONS = {"upgrade", "prune", "hub-update", "reboot"}
# Demandes du hub C seulement (request.json daté, jamais l'ancien fichier « request ») : recherche
# des versions publiées, et installation d'une version publiée précise.
HUB_VERSION = re.compile(r"hub-update@v(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}(-rc\.[1-9][0-9]{0,4})?", re.ASCII)
# Ancien fichier « request » (action seule, sans date ni annulation) : accepté seulement s'il est
# récent (un passage du minuteur et la transmission de l'agent).
LEGACY_MAX_AGE_S = 6 * 60
# Une demande datée ne vaut jamais plus de 30 min, même si le hub dit plus.
MAX_VALIDITY_S = 30 * 60
MAX_CLOCK_SKEW_S = 5 * 60
INSTALLED = "agent-installed"
DONE = "request-done"


def _log(message):
    print("rtkc-hub-host : " + message, file=sys.stderr)


def _dated_action(action):
    return isinstance(action, str) and (action in ACTIONS or action == "hub-check"
                                        or HUB_VERSION.fullmatch(action) is not None)


def _utc(text):
    if not isinstance(text, str) or len(text) > 40 or not text.endswith("Z"):
        raise ValueError("date")
    value = datetime.datetime.fromisoformat(text[:-1])
    return value.replace(tzinfo=datetime.timezone.utc).timestamp()


def _read_small(fd, name, limit):
    """Contents of a regular file of the state directory, never through a link."""
    handle = os.open(name, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW, dir_fd=fd)
    with os.fdopen(handle, "rb") as stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            return None, info
        raw = stream.read(limit + 1)
    return (raw if len(raw) <= limit else None), info


def _installed_at(fd):
    try:
        raw, _ = _read_small(fd, INSTALLED, 64)
        return _utc(raw.decode("ascii").strip()) if raw else None
    except (OSError, ValueError, UnicodeDecodeError):
        return None


def _last_done(fd):
    try:
        raw, _ = _read_small(fd, DONE, 64)
        return raw.decode("ascii").strip() if raw else ""
    except (OSError, UnicodeDecodeError):
        return ""


def _claim(fd, name):
    claimed = ".host-request-" + secrets.token_hex(16)
    try:
        os.rename(name, claimed, src_dir_fd=fd, dst_dir_fd=fd)
    except FileNotFoundError:
        return None
    return claimed


def _dated_request(fd, now, installed):
    """request.json written by the hub C agent: action, id, requested_at, not_after, requested_by.
    Refused when expired, older than this agent's first run (a request pending before the
    installation needs a new confirmation), from the future, or already executed (same id)."""
    claimed = _claim(fd, "request.json")
    if claimed is None:
        return ""
    try:
        raw, _ = _read_small(fd, claimed, 4096)
        if raw is None:
            _log("demande refusée : fichier request.json invalide")
            return ""
        try:
            req = json.loads(raw.decode("utf-8"))
            action, ident, by = req["action"], req["id"], req.get("requested_by")
            asked, not_after = _utc(req["requested_at"]), _utc(req["not_after"])
        except (ValueError, KeyError, TypeError, UnicodeDecodeError):
            _log("demande refusée : request.json illisible")
            return ""
        if not _dated_action(action) or not isinstance(ident, str) or not 0 < len(ident) <= 40 \
                or any(c not in "0123456789-:.TZ" for c in ident):
            _log("demande refusée : action ou identifiant inconnu")
            return ""
        who = by if isinstance(by, str) else "?"
        who = "".join(c for c in who if c.isprintable())[:64]
        tag = "%s (demandée le %s par %s)" % (action, req["requested_at"], who)
        if ident == _last_done(fd):
            _log("demande refusée, déjà exécutée : " + tag)
            return ""
        if now > not_after or now > asked + MAX_VALIDITY_S:
            _log("demande refusée, expirée : " + tag + " ; à redemander dans Vigie")
            return ""
        if asked > now + MAX_CLOCK_SKEW_S:
            _log("demande refusée, datée dans le futur : " + tag)
            return ""
        if installed is not None and asked <= installed:
            _log("demande refusée, antérieure à l'installation de cet agent : " + tag + " ; à redemander dans Vigie")
            return ""
        # Noté exécuté avant d'agir : jamais deux fois, même après un arrêt brutal.
        publish_done(fd, ident)
        _log("demande acceptée : " + tag)
        return action
    finally:
        os.unlink(claimed, dir_fd=fd)


def publish_done(fd, ident):
    temporary = ".host-done-" + secrets.token_hex(16)
    out = os.open(temporary, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600, dir_fd=fd)
    with os.fdopen(out, "w") as stream:
        stream.write(ident + "\n")
        stream.flush()
        os.fsync(stream.fileno())
    os.replace(temporary, DONE, src_dir_fd=fd, dst_dir_fd=fd)
    os.fsync(fd)


def take_request(directory, now=None):
    """Claim one request before reading it, so a later request is left alone. The dated
    request.json (hub C) comes first; the old undated « request » is accepted only when recent."""
    now = time.time() if now is None else now
    fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        installed = _installed_at(fd)
        action = _dated_request(fd, now, installed)
        if action:
            # Un ancien fichier en même temps : jamais exécuté après coup.
            claimed = _claim(fd, "request")
            if claimed:
                os.unlink(claimed, dir_fd=fd)
            return action
        claimed = _claim(fd, "request")
        if claimed is None:
            return ""
        try:
            raw, info = _read_small(fd, claimed, 128)
            if raw is None:
                return ""
            try:
                value = raw.decode("ascii").strip()
            except UnicodeDecodeError:
                return ""
            if value not in ACTIONS:
                return ""
            if now - info.st_mtime > LEGACY_MAX_AGE_S or info.st_mtime > now + MAX_CLOCK_SKEW_S:
                _log("demande %s refusée : ancien fichier sans date, trop vieux ; à redemander" % value)
                return ""
            if installed is not None and info.st_mtime < installed + 1:
                _log("demande %s refusée : antérieure à l'installation de cet agent ; à redemander" % value)
                return ""
            _log("demande acceptée (ancien format, sans auteur) : " + value)
            return value
        finally:
            os.unlink(claimed, dir_fd=fd)
    finally:
        os.close(fd)


def refuse_request(directory):
    """Request left while an update was running: removed, marked done (the agent container may
    write it again after its restart) and named, never executed."""
    fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    refused = ""
    try:
        for name in ("request.json", "request"):
            claimed = _claim(fd, name)
            if claimed is None:
                continue
            try:
                raw, _ = _read_small(fd, claimed, 4096)
                if name == "request.json":
                    req = json.loads((raw or b"").decode("utf-8"))
                    action, ident = req["action"], req["id"]
                    if _dated_action(action) and isinstance(ident, str) and 0 < len(ident) <= 40 \
                            and all(c in "0123456789-:.TZ" for c in ident):
                        if ident != _last_done(fd):
                            refused = action
                            publish_done(fd, ident)
                elif raw and raw.decode("ascii").strip() in ACTIONS:
                    refused = refused or raw.decode("ascii").strip()
            except (OSError, ValueError, KeyError, TypeError, RecursionError):
                pass
            finally:
                os.unlink(claimed, dir_fd=fd)
    finally:
        os.close(fd)
    if refused:
        _log("demande refusée, reçue pendant une mise à jour du hub : " + refused)
    return refused


def mark_installed(directory, now=None):
    """First run of this agent: its date, before which no pending request is executed."""
    now = time.time() if now is None else now
    fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        try:
            out = os.open(INSTALLED, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o644, dir_fd=fd)
        except FileExistsError:
            return False
        stamp = datetime.datetime.fromtimestamp(int(now), datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
        with os.fdopen(out, "w") as stream:
            stream.write(stamp + "\n")
        return True
    finally:
        os.close(fd)


def hub_notes(log_text, limit=20):
    """Notes of the hub version available, from the local `git log --format=%h%x09%s` of the
    commits not yet installed (the fetch is the one this script already did): short revision and
    subject, bounded, control characters removed. Hub C only (owner decision of 16/12)."""
    notes = []
    for line in log_text.splitlines():
        if len(notes) >= limit:
            break
        rev, sep, subject = line.partition("\t")
        rev = rev.strip()
        if not sep or not rev or len(rev) > 40 or any(c not in "0123456789abcdef" for c in rev):
            continue
        subject = "".join(c for c in subject if c.isprintable()).strip()[:200]
        if subject:
            notes.append({"rev": rev[:12], "subject": subject})
    return notes


if __name__ == "__main__":
    if sys.argv[2] == "--take-request":
        print(take_request(sys.argv[1]))
    elif sys.argv[2] == "--refuse-request":
        print(refuse_request(sys.argv[1]))
    elif sys.argv[2] == "--mark-installed":
        mark_installed(sys.argv[1])
    else:
        publish(sys.argv[1], sys.argv[2], sys.stdin.buffer.read())
