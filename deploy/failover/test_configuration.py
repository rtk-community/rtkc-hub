import copy
import json
from pathlib import Path
import unittest
from configuration import validate


class Configuration(unittest.TestCase):
    def setUp(self):
        self.c=json.loads(Path(__file__).with_name('failover.example.json').read_text())

    def test_hub_and_compute_sites_are_independent(self):
        self.assertEqual(validate(self.c),self.c)
        self.c['ginan']['enabled']=True
        self.assertFalse(validate(self.c)['hub']['enabled'])

    def test_hub_activation_requires_both_adapters(self):
        self.c['hub']['enabled']=True
        with self.assertRaises(ValueError):validate(self.c)
        self.c['hub']['fencing']['adapter']='external'
        with self.assertRaises(ValueError):validate(self.c)
        self.c['hub']['dns']['adapter']='external'
        self.assertTrue(validate(self.c)['hub']['enabled'])

    def test_no_inline_secrets_or_unsafe_policy(self):
        for field,value in [('token','secret'),('synchronous_replication',False),('failure_seconds',1)]:
            c=copy.deepcopy(self.c);c['hub'][field]=value
            with self.subTest(field=field),self.assertRaises(ValueError):validate(c)
        self.c['ginan']['restart_policy']='resume-unverified'
        with self.assertRaises(ValueError):validate(self.c)

    def test_numeric_hostname_and_duplicate_sites_refused(self):
        self.c['hub']['dns']['name']='192.0.2.10'
        with self.assertRaises(ValueError):validate(self.c)
        self.setUp();self.c['ginan']['workers'][1]=dict(self.c['ginan']['workers'][0])
        with self.assertRaises(ValueError):validate(self.c)

    def test_administrator_selects_cloudflare_or_ovh_without_inline_secret(self):
        for provider in ('cloudflare','ovh-eu','ovh-ca','ovh-us'):
            with self.subTest(provider=provider):
                c=copy.deepcopy(self.c)
                c['hub']['dns'].update(adapter=provider,record_type='A',
                    zone='a'*32 if provider=='cloudflare' else 'example.org',
                    record='b'*32 if provider=='cloudflare' else '42')
                self.assertEqual(validate(c),c)
                c['hub']['dns']['record_type']='AAAA'
                with self.assertRaises(ValueError):validate(c)


if __name__=='__main__':unittest.main()
