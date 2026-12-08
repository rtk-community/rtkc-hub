"""Clean PostgreSQL stop evidence for an explicitly registered local cluster.

The installation supplies a bounded, identity-checked runner (native or container).
No discovery, startup, SQL connection, password or production activation here.
"""
import os
import re


class PostgresControl:
    def __init__(self, runner, data_directory, binary_directory):
        for path in (data_directory, binary_directory):
            if (not isinstance(path, str) or not path.startswith("/") or path == "/"
                    or os.path.normpath(path) != path or "\0" in path or len(path) > 4096):
                raise ValueError("registered absolute path required")
        self.run, self.data, self.bin = runner, data_directory, binary_directory

    def command(self, program, arguments, allowed=(0,)):
        # Runner must check process/container identity on EVERY call, impose a
        # timeout/output budget, and never log private arguments or environment.
        code, output = self.run([self.bin + "/" + program, *arguments])
        if (type(code) is not int or code not in allowed or not isinstance(output, str)
                or len(output.encode()) > 8192):
            raise ValueError("PostgreSQL operation unconfirmed")
        return code, output

    def identity(self):
        _, output = self.command("pg_controldata", [self.data])
        fields = {}
        for line in output.splitlines():
            if ":" in line:
                key, value = line.split(":", 1)
                if key in ("Database system identifier", "Database cluster state"):
                    if key in fields:
                        raise ValueError("ambiguous PostgreSQL evidence")
                    fields[key] = value.strip()
        identifier = fields.get("Database system identifier", "")
        if not re.fullmatch(r"[0-9]{1,20}", identifier):
            raise ValueError("PostgreSQL system identity unavailable")
        state = fields.get("Database cluster state")
        if state not in ("in production", "shut down", "shutting down", "in crash recovery",
                         "in archive recovery", "shut down in recovery", "starting up"):
            raise ValueError("PostgreSQL state unavailable")
        return {"system_identifier": identifier, "state": state}

    def running(self):
        code, _ = self.command("pg_ctl", ["-D", self.data, "status"], (0, 3))
        return code == 0

    def clean(self, expected_identifier):
        evidence = self.identity()
        if (evidence["system_identifier"] != expected_identifier
                or evidence["state"] != "shut down" or self.running()):
            raise ValueError("clean primary shutdown not proved")
        return {"system_identifier": expected_identifier, "clean_shutdown": True}

    def stop(self, expected_identifier):
        if self.identity()["system_identifier"] != expected_identifier:
            raise ValueError("registered PostgreSQL identity changed")
        if self.running():
            self.command("pg_ctl", ["-D", self.data, "-m", "fast", "-w", "-t", "30", "stop"])
        # A missing process alone is insufficient, including after an immediate stop.
        return self.clean(expected_identifier)


class PostgresService:
    """Durable data-directory selection for an explicitly registered service."""

    def __init__(self, configuration, control_for, start, active_directory, identifier, *, prepare=None):
        self.configuration = configuration
        self.control_for = control_for
        self.start = start
        self.active_directory = active_directory
        self.identifier = identifier
        self.prepare = prepare

    def prepare_switch(self):
        if self.prepare is not None:
            self.prepare()

    def switch(self, source, candidate):
        if self.configuration.load() != {"data_directory": source} or candidate == source:
            raise ValueError("PostgreSQL service selection changed")
        self.control_for(source).clean(self.identifier)
        self.control_for(candidate).clean(self.identifier)
        self.configuration.save({"data_directory": candidate})

    def resume(self, candidate):
        selected = self.configuration.load()
        if selected != {"data_directory": candidate}:
            raise ValueError("PostgreSQL restart selection changed")
        control = self.control_for(candidate)
        control.clean(self.identifier)
        if self.start(selected["data_directory"]) is not True:
            raise ValueError("PostgreSQL restart unconfirmed")
        if (self.active_directory() != candidate
                or control.identity()["system_identifier"] != self.identifier
                or not control.running()):
            raise ValueError("PostgreSQL service did not start on the selected cluster")
