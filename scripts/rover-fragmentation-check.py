"""Independent regression: file output must equal fragmented RTCM input.
Run: python3 scripts/rover-fragmentation-check.py .
Exit 1 means the Rover example duplicates or loses data (regression of the 7/11 fix).
No network or receiver access: a fake socket imposes read boundaries.
"""
import importlib.util
import json
import sys
import tempfile
from pathlib import Path
from unittest.mock import patch


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


root = Path(sys.argv[1]).resolve()
rover = load("rover", root / "docs/rover/pack-api/exemples/rtkc_rover.py")
bench = load("bench", root / "scripts/station-caster-rover-local.py")
frame = bench.frame(1)
results = []
for chunked in (False, True):
    for split in (4, 17):
        pieces = [frame[:split], frame[split:]]
        header = b"HTTP/1.1 200 OK\r\n"
        if chunked:
            header += b"Transfer-Encoding: chunked\r\n"
            pieces = [("%x\r\n" % len(p)).encode() + p + b"\r\n" for p in pieces]
        class Socket:
            def __init__(self):
                self.parts = iter([header + b"\r\n", *pieces, b""])
            def recv(self, size):
                return next(self.parts)
            def sendall(self, data):
                pass
            def settimeout(self, timeout):
                pass
            def close(self):
                pass
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "received.rtcm"
            with patch.object(rover.socket, "create_connection", return_value=Socket()):
                summary = rover.ntrip("127.0.0.1", 1234, "TEST", 0, 0, sortie=str(output))
            received = output.read_bytes()
            results.append({"chunked": chunked, "split": split,
                            "expected_bytes": len(frame), "received_bytes": len(received),
                            "summary": summary, "identical": received == frame})
print(json.dumps(results, indent=2))
sys.exit(0 if all(r["identical"] for r in results) else 1)
