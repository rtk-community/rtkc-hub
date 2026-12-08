import json
from pathlib import Path
import tempfile
import unittest
from controller import Controller,Refused
from reporting import Reporter
from test_controller import Store,Adapter


class Reports(unittest.TestCase):
    def test_projection_does_not_export_history_credentials_or_commands(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d).chmod(0o700)
            adapter=Adapter();controller=Controller('b','a',Store(),adapter,lambda:0)
            controller.state['events']=[{'password':'PRIVATE'}]
            with Reporter(d,lambda:10) as writer:
                writer.publish(controller,dict(peer_healthy=True,replication_lag_seconds=.25,secret='PRIVATE'))
                raw=(Path(d)/'state.json').read_text()
                self.assertNotIn('PRIVATE',raw)
                self.assertEqual(json.loads(raw)['observed_unix_ms'],10000)
                self.assertEqual(adapter.calls,[])
                controller.poisoned=True
                report=writer.publish(controller,{})
                self.assertEqual(report['hub']['role'],'blocked')
                self.assertTrue(report['hub']['authority_revoked'])
                self.assertIsNone(report['hub']['replication_lag_seconds'])

    def test_invalid_clock_and_identity_cannot_refresh_report(self):
        with tempfile.TemporaryDirectory() as d:
            Path(d).chmod(0o700)
            controller=Controller('b','a',Store(),Adapter(),lambda:0)
            with Reporter(d,lambda:10) as writer:
                writer.publish(controller,{})
                original=(Path(d)/'state.json').read_bytes()
                writer.clock=lambda:float('nan')
                with self.assertRaises(Refused):writer.publish(controller,{})
                writer.clock=lambda:11;controller.node='https://secret@host'
                with self.assertRaises(Refused):writer.publish(controller,{})
                self.assertEqual((Path(d)/'state.json').read_bytes(),original)


if __name__=='__main__':unittest.main()
