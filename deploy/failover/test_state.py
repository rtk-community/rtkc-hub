import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from state import StateStore


class DurableState(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='failover-state-')
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name)

    def test_persist_and_exclusive_controller(self):
        with StateStore(self.path) as s:
            s.save({'generation':1})
            self.assertEqual(s.load(), {'generation':1})
            with self.assertRaises(BlockingIOError):StateStore(self.path)
        with StateStore(self.path) as s:self.assertEqual(s.load()['generation'],1)

    def test_failed_replace_preserves_previous_state(self):
        with StateStore(self.path) as s:
            s.save({'generation':1})
            with patch('state.os.replace', side_effect=OSError('injected')):
                with self.assertRaises(OSError):s.save({'generation':2})
            self.assertEqual(s.load()['generation'],1)
        self.assertEqual(sorted(p.name for p in self.path.iterdir()),['controller.lock','state.json'])

    def test_state_symlink_refused(self):
        victim=self.path/'victim';victim.write_text('untouched');victim.chmod(0o600)
        (self.path/'state.json').symlink_to(victim)
        with StateStore(self.path) as s:
            with self.assertRaises((ValueError,OSError)):s.save({'generation':2})
            with self.assertRaises(OSError):s.load()
        self.assertEqual(victim.read_text(),'untouched')

    def test_replaced_lock_refused(self):
        with StateStore(self.path) as s:
            (self.path/'controller.lock').rename(self.path/'old.lock')
            (self.path/'controller.lock').write_text('');(self.path/'controller.lock').chmod(0o600)
            with self.assertRaises(ValueError):s.save({'generation':1})

    def test_public_directory_and_unbounded_state_refused(self):
        self.path.chmod(0o755)
        with self.assertRaises(ValueError):StateStore(self.path)
        self.path.chmod(0o700)
        with StateStore(self.path) as s:
            with self.assertRaises(ValueError):s.save({'data':'a'*131073})
            with self.assertRaises(ValueError):s.save({'lag':float('nan')})

    def test_removed_state_is_not_silently_recreated(self):
        with StateStore(self.path) as s:
            s.save({'generation':1})
            (self.path/'state.json').unlink()
            with self.assertRaises(ValueError):s.save({'generation':2})


if __name__=='__main__':unittest.main()
