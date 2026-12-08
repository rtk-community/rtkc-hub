"""TLS ingress for generation-bound output sessions; no worker launch endpoint.

Dedicated per-worker output keys, distinct from health/NTRIP credentials. The
owner provisions already connected dedicated sinks in a bounded queue. No address
or destination is accepted from a remote worker. No automatic grant or renewal.
"""
import json
import hmac
import queue
import secrets
import socketserver
import time
from controller import Refused
from deployment import unique_object
from health_protocol import authenticated, canonical, valid_key
from health_server import HealthServer


class OutputIngress(HealthServer):
    def __init__(self, address, context, gate, worker_keys, sinks, connections=8):
        if (not isinstance(worker_keys, dict) or not 1 <= len(worker_keys) <= 2
                or not isinstance(sinks, queue.Queue) or not 1 <= sinks.maxsize <= 8):
            raise Refused('bounded worker and sink registry required')
        for worker, key in worker_keys.items():
            if not isinstance(worker, str) or not worker or len(worker)>64:
                raise Refused('worker identity required')
            valid_key(key)
        if len(set(worker_keys.values())) != len(worker_keys):
            raise Refused('distinct worker output keys required')
        self.gate, self.keys, self.sinks = gate, dict(worker_keys), sinks
        super().__init__(address, context, None, connections=connections, deadline_seconds=5)

    def finish_request(self, request, client_address):
        OutputHandler(request, client_address, self)


class OutputHandler(socketserver.BaseRequestHandler):
    def exact(self, stream, length, deadline):
        result = bytearray()
        while len(result) < length:
            remaining = deadline-time.monotonic()
            if remaining <= 0: raise Refused('output request expired')
            stream.settimeout(remaining)
            chunk = stream.recv(length-len(result))
            if not chunk: raise Refused('output stream ended')
            result.extend(chunk)
        return bytes(result)

    def message(self, stream, maximum, deadline):
        length = int.from_bytes(self.exact(stream, 4, deadline), 'big')
        if not 0 < length <= maximum: raise Refused('output message budget exceeded')
        return self.exact(stream, length, deadline)

    def handle(self):
        stream, token, sink = None, None, None
        deadline = time.monotonic()+5
        try:
            self.request.settimeout(5)
            stream = self.server.context.wrap_socket(self.request, server_side=True)
            nonce = secrets.token_hex(32)
            challenge = canonical(dict(schema=1, nonce=nonce))
            stream.settimeout(max(.001, deadline-time.monotonic()))
            stream.sendall(len(challenge).to_bytes(4, 'big')+challenge)
            message = json.loads(self.message(stream, 8192, deadline), object_pairs_hook=unique_object)
            worker = message.get('payload', {}).get('worker') if isinstance(message, dict) else None
            if not isinstance(worker, str) or worker not in self.server.keys:
                raise Refused('worker refused')
            key = self.server.keys[worker]
            payload = authenticated(key, b'output-session-v1', message)
            if (set(payload) != {'schema', 'nonce', 'worker', 'generation'}
                    or type(payload['schema']) is not int or payload['schema'] != 1
                    or payload['nonce'] != nonce or type(payload['generation']) is not int):
                raise Refused('session challenge refused')
            generation = payload['generation']
            self.server.gate.check(worker, generation)
            # Nonblocking queue only: a worker cannot cause a destination dial.
            sink = self.server.sinks.get_nowait()
            token = self.server.gate.open(worker, generation, sink)
            sink = None  # Gate now exclusively owns it.
            stream.sendall(b'OK\n')
            self.server.count('success')
            while True:
                # Handshake deadline is separate from continuously renewed authority.
                # Each frame stays bounded, even on a long-lived connection.
                # SSR messages may be separated by5–30s. Idle time is not authority:
                # the gate independently rejects every expired/revoked frame.
                data = self.message(stream, 4096, time.monotonic()+60)
                current_key = self.server.keys.get(worker)
                if current_key is None or not hmac.compare_digest(key, current_key):
                    raise Refused('output credential revoked or replaced')
                self.server.gate.forward(token, worker, generation, data)
        except (OSError, ValueError, TypeError, AttributeError, Refused, RecursionError, queue.Empty):
            self.server.count('refused')
        finally:
            if token is not None: self.server.gate.release(token)
            if sink is not None: sink.close()
            if stream is not None: stream.close()
