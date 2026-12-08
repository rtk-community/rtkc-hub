"""Explicit worker-side TLS output session. No retry, dial-back or source reads.

Caller owns the Ginan output source and feeds bounded chunks. An exception means
delivery may be partial; never replay that chunk automatically on a new session.
"""
import ipaddress
import json
import socket
import ssl
import time
from controller import Refused
from deployment import unique_object
from health_protocol import canonical, digest, envelope, valid_key


class OutputClient:
    def __init__(self, address, port, ca_file, worker, generation, key):
        self.address = str(ipaddress.ip_address(address))
        if type(port) is not int or not 1 <= port <= 65535:
            raise Refused('output port refused')
        if (not isinstance(worker, str) or not worker or len(worker)>64
                or type(generation) is not int or generation<1):
            raise Refused('output identity refused')
        valid_key(key)
        self.port, self.worker, self.generation, self.key = port, worker, generation, key
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        self.context.minimum_version = ssl.TLSVersion.TLSv1_2
        self.context.load_verify_locations(cafile=ca_file)
        self.stream = None
        self.used = False
        self.deadline = None

    def _read(self, size):
        raw = bytearray()
        while len(raw)<size:
            remaining = self.deadline-time.monotonic()
            if remaining<=0: raise Refused('output session expired')
            self.stream.settimeout(min(1, remaining))
            data = self.stream.recv(size-len(raw))
            if not data: raise Refused('output session closed')
            raw.extend(data)
        return bytes(raw)

    def connect(self):
        if self.used: raise Refused('output connection is single use; no automatic retry')
        self.used = True
        self.deadline = time.monotonic()+5
        raw = None
        try:
            raw = socket.create_connection((self.address, self.port), timeout=1)
            self.stream = self.context.wrap_socket(raw, server_hostname=self.address)
            raw = None
            size = int.from_bytes(self._read(4), 'big')
            if not 0<size<=1024: raise Refused('output challenge too large')
            challenge = json.loads(self._read(size), object_pairs_hook=unique_object)
            if (not isinstance(challenge, dict) or set(challenge)!={'schema','nonce'}
                    or type(challenge['schema']) is not int or challenge['schema']!=1
                    or not digest(challenge['nonce'])):
                raise Refused('output challenge refused')
            response = canonical(envelope(self.key, b'output-session-v1', dict(schema=1,
                worker=self.worker, generation=self.generation, nonce=challenge['nonce'])))
            self.stream.settimeout(min(1, max(.001, self.deadline-time.monotonic())))
            self.stream.sendall(len(response).to_bytes(4,'big')+response)
            if self._read(3)!=b'OK\n': raise Refused('output admission refused')
            self.deadline = None  # The Hub's renewed gate lease controls each frame.
            return self
        except Exception:
            if raw is not None: raw.close()
            self.close()
            raise Refused('output connection or authentication refused') from None

    def send(self, payload):
        if not isinstance(payload, bytes) or not 0<len(payload)<=4096:
            raise Refused('bounded output bytes required')
        if self.stream is None: raise Refused('output session not connected')
        try:
            remaining = 1 if self.deadline is None else self.deadline-time.monotonic()
            if remaining<=0: raise Refused('output session expired')
            self.stream.settimeout(min(1,remaining))
            self.stream.sendall(len(payload).to_bytes(4,'big')+payload)
        except Exception:
            self.close()
            raise Refused('output delivery uncertain; do not retry payload') from None

    def close(self):
        if self.stream is not None:
            self.stream.close()
            self.stream = None
    def __enter__(self): return self.connect()
    def __exit__(self, *args): self.close()
