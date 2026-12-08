"""One local source listener and credential per immutable managed worker job.

The resulting JSON document is also YAML-compatible and must be the worker's
complete configuration, not an additional overlay on unknown stream definitions.
The caller retains responsibility for validating engine options/products.
"""
import copy
import json
import secrets
import threading
from configuration import identity
from controller import Refused
from ntrip_source import NtripSource


class JobSource:
    def __init__(self, worker, generation, client_factory):
        identity(worker)
        if type(generation) is not int or generation < 1:
            raise Refused('positive job generation required')
        self.worker, self.generation = worker, generation
        self.lock = threading.RLock()
        self.closed = False
        self.password = secrets.token_hex(32)
        self.mountpoint = 'JOB_' + secrets.token_hex(16)
        self.server = NtripSource(('127.0.0.1', 0), self.mountpoint, 'worker',
                                  self.password, lambda: client_factory(worker, generation))
        self.thread = threading.Thread(target=self.server.serve_forever,
                                       kwargs={'poll_interval': .05}, daemon=True)
        try:self.thread.start()
        except BaseException:self.server.server_close();raise

    def configuration(self, base, stream_label):
        """Replace all upload destinations; never expose the gate's caster secret."""
        with self.lock:
            if self.closed:raise Refused('job source closed')
            identity(stream_label)
            if not isinstance(base, dict):raise Refused('complete configuration object required')
            # Bound input before copying and reject NaN, objects and cycles.
            try:raw = json.dumps(base, allow_nan=False)
            except (TypeError, ValueError, RecursionError):raise Refused('configuration invalid') from None
            if len(raw.encode()) > 1040000:raise Refused('configuration budget exceeded')
            result = copy.deepcopy(base)
            outputs = result.get('outputs')
            if not isinstance(outputs, dict):raise Refused('output configuration required')
            streams = outputs.get('streams')
            if not isinstance(streams, dict) or not isinstance(streams.get(stream_label), dict):
                raise Refused('explicit stream template required')
            stream = streams[stream_label]
            stream['url'] = (f'http://<USER>:<PASS>@127.0.0.1:'
                             f'{self.server.server_address[1]}/{self.mountpoint}')
            outputs['streams'] = {'labels': [stream_label], stream_label: stream}
            metadata = outputs.setdefault('metadata', {})
            if not isinstance(metadata, dict):raise Refused('output metadata refused')
            metadata.update(user='worker', **{'pass': self.password})
            encoded = (json.dumps(result, allow_nan=False, separators=(',', ':'))+'\n').encode()
            if len(encoded)>1048576:raise Refused('configuration budget exceeded')
            return encoded

    def close(self):
        with self.lock:
            if self.closed:return
            self.closed=True
            self.server.shutdown()
            self.server.server_close()
            self.thread.join(timeout=2)
            self.password=None
            self.server.authorization=b''
            if self.thread.is_alive():raise Refused('job source listener did not stop')

    def __enter__(self):return self
    def __exit__(self,*args):self.close()
