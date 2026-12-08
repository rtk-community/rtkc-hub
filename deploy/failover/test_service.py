import copy
import hashlib
import json
import os
from pathlib import Path
import socket
import tempfile
import threading
import time
import unittest

from controller import Refused
from service import settings, serve
from state import StateStore
from test_deployment import FIXTURE


class Service(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.log = self.root / 'operations'
        self.exe = self.root / 'adapter'
        self.exe.write_text(FIXTURE)
        self.exe.chmod(0o700)
        self.write('adapter.json', dict(mode='ok', log=str(self.log)))
        self.write('dns.json', dict(token='fixture-only'))
        self.policy = json.loads(Path(__file__).with_name('failover.example.json').read_text())
        self.policy['hub']['enabled'] = True
        self.policy['hub']['fencing']['adapter'] = 'external'
        self.policy['hub']['dns'].update(adapter='cloudflare', zone='a'*32, record='b'*32,
            record_type='A', credentials_file=str(self.root/'dns.json'))
        self.write('policy.json', self.policy)
        directories = {}
        for key in ('controller', 'dns', 'management', 'report'):
            path = self.root / key
            path.mkdir(mode=0o700)
            directories[key] = str(path)
        self.value = dict(schema=1, node='hub-site-b', policy_file=str(self.root/'policy.json'),
            adapter=dict(executable=str(self.exe), sha256=hashlib.sha256(self.exe.read_bytes()).hexdigest(),
                configuration=str(self.root/'adapter.json'), timeout_seconds=1), directories=directories)
        self.write('service.json', self.value)
        with StateStore(directories['controller']) as store:
            store.save(dict(schema=1, node='hub-site-b', peer='hub-site-a', role='standby', generation=1, events=[]))
        with StateStore(directories['dns']) as store:
            store.save(dict(schema=1, kind='dns', phase='idle', name='hub.example.org', record_type='A',
                old_address='192.0.2.10', new_address='198.51.100.10'))
        self.dns_calls = []
        owner = self
        class Provider:
            name = 'hub.example.org'
            kind = 'A'
            def __init__(self, *args): pass
            def publish(self, old, new, authoritative):
                if not authoritative(): raise Refused('not authoritative')
                owner.dns_calls.append((old, new))
                return dict(api_verified=True)
        self.provider = Provider

    def write(self, name, data):
        path = self.root / name
        path.write_text(json.dumps(data))
        path.chmod(0o600)

    def tearDown(self):
        self.temp.cleanup()

    def request(self, request):
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as client:
            client.settimeout(5)
            client.connect(str(self.root/'management/control.sock'))
            client.sendall(json.dumps(request).encode()+b'\n')
            raw = b''
            while b'\n' not in raw: raw += client.recv(4096)
            return json.loads(raw)

    def test_configuration_check_has_no_execution_or_dns_effect(self):
        value, policy = settings(self.root/'service.json')
        self.assertEqual(value, self.value)
        self.assertEqual(policy, self.policy)
        self.assertFalse(self.log.exists())
        self.assertEqual(self.dns_calls, [])

    def test_private_configuration_and_unowned_compute_are_refused(self):
        (self.root/'service.json').chmod(0o644)
        with self.assertRaises(ValueError): settings(self.root/'service.json')
        (self.root/'service.json').chmod(0o600)
        self.policy['ginan']['enabled'] = True
        self.write('policy.json', self.policy)
        with self.assertRaises(Refused): settings(self.root/'service.json')
        self.assertFalse(self.log.exists())

    def test_missing_journal_is_not_reinitialized(self):
        (self.root/'controller/state.json').unlink()
        with self.assertRaises(FileNotFoundError):
            serve(self.value, self.policy, threading.Event(), self.provider)
        self.assertFalse((self.root/'controller/state.json').exists())
        self.assertFalse(self.log.exists())

    def test_real_socket_subprocess_journals_and_orderly_withdrawal(self):
        stop = threading.Event()
        errors = []
        def run():
            try: serve(self.value, self.policy, stop, self.provider)
            except BaseException as error: errors.append(type(error).__name__)
        thread = threading.Thread(target=run)
        thread.start()
        try:
            deadline = time.monotonic()+5
            while not (self.root/'management/control.sock').exists():
                if time.monotonic()>deadline: self.fail('socket unavailable')
                time.sleep(.01)
            result = self.request(dict(command='promote', expected_generation=1))
            self.assertTrue(result['ok'], result)
            self.assertEqual(result['status']['role'], 'active')
            self.assertFalse(self.request(dict(command='promote', expected_generation=1))['ok'])
        finally:
            stop.set()
            thread.join(8)
        self.assertFalse(thread.is_alive())
        self.assertEqual(errors, [])
        self.assertEqual(len(self.dns_calls), 1)
        state = json.loads((self.root/'controller/state.json').read_text())
        report = json.loads((self.root/'report/state.json').read_text())
        self.assertEqual(state['role'], 'blocked')
        self.assertTrue(report['hub']['authority_revoked'])
        self.assertFalse((self.root/'management/control.sock').exists())
        operations = self.log.read_text().splitlines()
        self.assertEqual(operations.count('promote_database'), 1)
        self.assertLess(operations.index('verify_fence'), operations.index('promote_database'))
        self.assertIn('stop_services', operations)


if __name__ == '__main__': unittest.main()
