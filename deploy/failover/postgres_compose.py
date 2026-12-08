"""Explicit Compose lifecycle adapter for the registered PostgreSQL service."""
import json
import os
import re
import stat
from pathlib import Path


class ComposePostgres:
    def __init__(self, run, project, base, override, original_container):
        if not re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,62}", project):
            raise ValueError("explicit Compose project required")
        if not re.fullmatch(r"[0-9a-f]{64}", original_container):
            raise ValueError("exact original container identity required")
        if any(not Path(p).is_absolute() for p in (base, override)):
            raise ValueError("absolute Compose files required")
        self.run = run
        self.project = project
        self.original = original_container
        self.selection_guard = Path(base).parent / ".postgres-copy-selected"
        self.docker = ["docker", "-H", "unix:///var/run/docker.sock"]
        self.compose = self.docker + [
            "compose", "--project-name", project, "-f", base, "-f", override,
        ]

    def prepare_switch(self):
        # Persist before stopping writers. It survives compose down.
        fd = os.open(self.selection_guard, os.O_WRONLY | os.O_CREAT | os.O_NOFOLLOW | os.O_NONBLOCK, 0o600)
        try:
            if not stat.S_ISREG(os.fstat(fd).st_mode):
                raise ValueError("invalid PostgreSQL selection guard")
            os.fsync(fd)
        finally:
            os.close(fd)
        parent = os.open(self.selection_guard.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(parent)
        finally:
            os.close(parent)

    def start(self, candidate):
        if not Path(candidate).is_absolute() or not re.fullmatch(
            r"storage-copy-[0-9a-f]{32}", Path(candidate).name
        ):
            raise ValueError("verified copy path required")
        ids = self.run(self.compose + ["ps", "--all", "--quiet", "db"]).split()
        if ids != [self.original]:
            raise ValueError("registered database container changed")
        records = json.loads(self.run(self.docker + ["inspect", self.original]))
        if len(records) != 1:
            raise ValueError("database container identity unavailable")
        record = records[0]
        labels = record["Config"]["Labels"]
        if (record["Id"] != self.original
                or labels.get("com.docker.compose.project") != self.project
                or labels.get("com.docker.compose.service") != "db"
                or record["State"]["Status"] != "exited"):
            raise ValueError("registered database is not stopped")
        self.prepare_switch()
        self.run(self.compose + [
            "up", "-d", "--no-deps", "--no-build", "--pull", "never",
            "--force-recreate", "--wait", "--wait-timeout", "60", "db",
        ])
        return True


    def service(self, configuration, control_for, active_directory, identifier):
        """Bind the installation's private configuration and probes to Compose."""
        from postgres_control import PostgresService

        return PostgresService(
            configuration, control_for, self.start, active_directory, identifier,
            prepare=self.prepare_switch,
        )
