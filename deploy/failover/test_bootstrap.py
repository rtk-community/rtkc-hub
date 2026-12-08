import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from bootstrap import initialize_hub
from state import StateStore


class Bootstrap(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.root=Path(self.temp.name)/'new'
    def tearDown(self):self.temp.cleanup()
    def initialize(self,**kwargs):
        values=dict(root=self.root,node='b',peer='a',local_address='198.51.100.2',
                    peer_address='192.0.2.1',dns_name='hub.example.org',generation=1)
        values.update(kwargs);return initialize_hub(**values)
    def test_new_installation_private_and_blocked(self):
        result=self.initialize()
        self.assertFalse(result['deployment_qualified'])
        for name in ('controller','dns','management','report'):
            self.assertEqual((self.root/name).stat().st_mode&0o777,0o700)
        with StateStore(self.root/'controller') as store:
            state=store.load();self.assertEqual(state['role'],'blocked')
            self.assertEqual(state['generation'],1)
        with StateStore(self.root/'dns') as store:
            state=store.load();self.assertEqual(state['phase'],'idle')
            self.assertEqual(state['new_address'],'198.51.100.2')
        self.assertEqual((self.root/'controller/state.json').stat().st_mode&0o777,0o600)
    def test_existing_empty_root_and_history_never_reset(self):
        self.root.mkdir()
        with self.assertRaises(FileExistsError):self.initialize()
        self.assertEqual(list(self.root.iterdir()),[])
        other=self.root/'fresh';self.initialize(root=other)
        previous=(other/'controller/state.json').read_bytes()
        with self.assertRaises(FileExistsError):self.initialize(root=other,generation=20)
        self.assertEqual((other/'controller/state.json').read_bytes(),previous)
    def test_invalid_identity_or_address_creates_nothing(self):
        for bad in (dict(node='a'),dict(generation=True),dict(generation=0),
                    dict(local_address='192.0.2.1'),dict(dns_name='192.0.2.1'),
                    dict(peer_address='::1'),dict(node='../bad')):
            with self.assertRaises((ValueError,RuntimeError)):self.initialize(**bad)
            self.assertFalse(self.root.exists())
    def test_linked_parent_and_partial_failure_cannot_reset(self):
        link=Path(self.temp.name)/'link';link.symlink_to(self.temp.name,target_is_directory=True)
        with self.assertRaises(OSError):self.initialize(root=link/'new')
        self.assertFalse(self.root.exists())
        original=StateStore.save
        def fail_dns(store,value):
            if value.get('kind')=='dns':raise OSError('fixture write failure')
            return original(store,value)
        with patch.object(StateStore,'save',fail_dns):
            with self.assertRaises(OSError):self.initialize()
        self.assertEqual(json.loads((self.root/'controller/state.json').read_text())['role'],'blocked')
        with self.assertRaises(FileExistsError):self.initialize()


if __name__=='__main__':unittest.main()
