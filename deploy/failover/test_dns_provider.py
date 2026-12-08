"""Real loopback HTTP transport; provider replies are simulated, no public DNS."""
import hashlib
from http.server import BaseHTTPRequestHandler,ThreadingHTTPServer
import json
from pathlib import Path
import tempfile
import threading
import unittest
from controller import Refused
from dns_provider import Provider,Transport,private_credentials
from dns_routing import DnsRoutingAdapter
from test_controller import Adapter,Store
from controller import Controller


class DNS(unittest.TestCase):
    def setUp(self):
        self.calls=[];self.mode='ok';self.ack_lost=False;self.signature_ok=True
        self.inventory_mode='ok';self.conflict_after_write=False
        self.record={'id':'b'*32,'name':'hub.example.org','type':'A','proxied':False,'content':'192.0.2.10','ttl':60}
        owner=self
        class Handler(BaseHTTPRequestHandler):
            def log_message(self,*args):pass
            def do_GET(self):self.handle_request()
            def do_PATCH(self):self.handle_request()
            def do_PUT(self):self.handle_request()
            def do_POST(self):self.handle_request()
            def handle_request(self):
                raw=self.rfile.read(int(self.headers.get('Content-Length',0)))
                owner.calls.append((self.command,self.path))
                if self.path=='/auth/time':result=1700000000
                else:
                    if '/domain/' in self.path:
                        signature='$1$'+hashlib.sha1(('+'.join(('fixture-secret','fixture-consumer',self.command,
                            owner.base+self.path,raw.decode(),'1700000000'))).encode()).hexdigest()
                        owner.signature_ok &= self.headers.get('X-Ovh-Signature')==signature
                    else:owner.signature_ok &= self.headers.get('Authorization')=='Bearer fixture-token'
                    if self.command in ('PUT','PATCH'):
                        if owner.mode!='ignore_write':owner.record.update(json.loads(raw))
                        if owner.conflict_after_write:owner.inventory_mode='extra'
                        if owner.ack_lost:
                            owner.ack_lost=False;self.connection.close();return
                    result=owner.record if self.command!='POST' else None
                    if '/zones/' in self.path:result={'success':owner.mode!='api_error','result':result}
                    if '?' in self.path:
                        if '/zones/' in self.path:
                            records=[owner.record.copy()]
                            info=dict(page=1,count=1,total_count=1,total_pages=1)
                            if owner.inventory_mode=='extra':
                                records.append(dict(id='c'*32,name='hub.example.org',type='AAAA',content='2001:db8::1'))
                                info.update(count=2,total_count=2)
                            if owner.inventory_mode=='truncated':info.update(total_count=101,total_pages=2)
                            if owner.inventory_mode=='missing':info={}
                            if owner.inventory_mode=='wrong':records[0]['id']='c'*32
                            result=dict(success=True,result=records,result_info=info)
                        else:
                            result=([42] if owner.inventory_mode=='ok' else
                                    [42,43] if owner.inventory_mode=='extra' else
                                    ['42'] if owner.inventory_mode=='wrong' else [])
                if owner.mode=='redirect':
                    self.send_response(302);self.send_header('Location','http://127.0.0.1:1/secret');self.end_headers();return
                if owner.mode=='http_error':
                    self.send_response(401);self.end_headers();self.wfile.write(b'fixture-token');return
                payload=(b'x'*65537 if owner.mode=='oversize' else
                         b'not-json' if owner.mode=='malformed' else json.dumps(result).encode())
                self.send_response(200);self.send_header('Content-Length',str(len(payload)));self.end_headers();self.wfile.write(payload)
        self.server=ThreadingHTTPServer(('127.0.0.1',0),Handler)
        self.base='http://127.0.0.1:'+str(self.server.server_port)
        self.thread=threading.Thread(target=self.server.serve_forever,daemon=True);self.thread.start()
        self.http=Transport.loopback_test(self.base)
        self.p=Provider('cloudflare','a'*32,'b'*32,'hub.example.org','A',60,{'token':'fixture-token'},self.http)

    def tearDown(self):
        self.server.shutdown();self.server.server_close();self.thread.join()

    def ovh(self):
        self.record={'id':42,'zone':'example.org','subDomain':'hub','fieldType':'A','target':'192.0.2.10','ttl':60}
        return Provider('ovh-eu','example.org','42','hub.example.org','A',60,
            {'application_key':'fixture-app','application_secret':'fixture-secret','consumer_key':'fixture-consumer'},self.http)

    def publish(self,p=None):return (p or self.p).publish('192.0.2.10','198.51.100.10',lambda:True)

    def test_cloudflare_update_and_exact_readback(self):
        r=self.publish();self.assertTrue(r['api_verified']);self.assertFalse(r['public_resolution_verified'])
        self.assertEqual([m for m,_ in self.calls],['GET','GET','PATCH','GET','GET']);self.assertTrue(self.signature_ok)

    def test_ovh_signed_update_refresh_readback(self):
        self.publish(self.ovh());self.assertTrue(self.signature_ok)
        self.assertEqual([m for m,p in self.calls if p!='/auth/time'],['GET','GET','PUT','POST','GET','GET'])

    def test_lost_ack_reconciles_without_second_write(self):
        self.ack_lost=True
        with self.assertRaises(Refused):self.publish()
        self.publish();self.assertEqual(sum(m=='PATCH' for m,_ in self.calls),1)

    def test_ovh_lost_ack_still_refreshes(self):
        p=self.ovh();self.ack_lost=True
        with self.assertRaises(Refused):self.publish(p)
        self.publish(p)
        self.assertEqual(sum(m=='PUT' for m,_ in self.calls),1)
        self.assertEqual(sum(m=='POST' for m,_ in self.calls),1)

    def test_no_authority_no_network(self):
        with self.assertRaises(Refused):self.p.publish('192.0.2.10','198.51.100.10',lambda:False)
        self.assertEqual(self.calls,[])

    def test_authority_lost_after_read_prevents_write(self):
        answers=iter((True,False))
        with self.assertRaises(Refused):self.p.publish('192.0.2.10','198.51.100.10',lambda:next(answers))
        self.assertEqual([m for m,_ in self.calls],['GET','GET'])

    def test_conflicting_or_incomplete_inventory_prevents_any_write(self):
        for provider in (self.p,self.ovh()):
            # Reset the provider's own record representation for each fixture.
            if provider is self.p:
                self.record={'id':'b'*32,'name':'hub.example.org','type':'A','proxied':False,'content':'192.0.2.10','ttl':60}
            else:
                self.record={'id':42,'zone':'example.org','subDomain':'hub','fieldType':'A','target':'192.0.2.10','ttl':60}
            for mode in ('extra','truncated','missing','wrong'):
                self.inventory_mode=mode;self.calls=[]
                with self.subTest(provider=provider.provider,mode=mode),self.assertRaises(Refused):self.publish(provider)
                self.assertFalse(any(m in ('PATCH','PUT','POST') for m,_ in self.calls))

    def test_inventory_change_after_write_is_not_success_or_rolled_back(self):
        self.conflict_after_write=True
        with self.assertRaises(Refused):self.publish()
        self.assertEqual(sum(m=='PATCH' for m,_ in self.calls),1)
        self.assertFalse(any(m=='DELETE' for m,_ in self.calls))

    def test_query_is_signed_and_exact_including_apex(self):
        provider=self.ovh();provider.name=provider.zone;self.record['subDomain']=''
        self.publish(provider)
        self.assertTrue(self.signature_ok)
        self.assertIn(('GET','/domain/zone/example.org/record?subDomain='),self.calls)

    def test_foreign_record_and_proxy_refused(self):
        for field,value in [('name','other.example.org'),('id','c'*32),('proxied',True),('type','CNAME'),('content','203.0.113.1')]:
            original=self.record.copy();self.record[field]=value
            with self.subTest(field=field),self.assertRaises(Refused):self.publish()
            self.record=original
        self.assertFalse(any(m=='PATCH' for m,_ in self.calls))

    def test_http_api_and_malformed_responses_do_not_leak(self):
        for mode in ('redirect','http_error','api_error','oversize','malformed'):
            self.mode=mode
            with self.subTest(mode=mode),self.assertRaises(Refused) as error:self.publish()
            self.assertNotIn('fixture-token',str(error.exception))
        self.assertFalse(any(m=='PATCH' for m,_ in self.calls))

    def test_success_ack_without_changed_state_refused(self):
        self.mode='ignore_write'
        with self.assertRaises(Refused):self.publish()

    def test_ipv6_family_and_identifier_validation(self):
        with self.assertRaises(Refused):self.p.publish('192.0.2.10','2001:db8::1',lambda:True)
        for zone,record,ttl in [('a'*32,'../x',60),('a'*32,'b'*32,30)]:
            with self.assertRaises(Refused):Provider('cloudflare',zone,record,'hub.example.org','A',ttl,{'token':'fixture'})
        self.record.update(type='AAAA',content='2001:db8::1')
        self.p.kind='AAAA'
        self.assertTrue(self.p.publish('2001:db8::1','2001:db8::2',lambda:True)['api_verified'])

    def test_private_file_and_symlinks(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/'credentials';p.write_text('{"token":"fixture"}');p.chmod(0o600)
            self.assertEqual(private_credentials(str(p)),{'token':'fixture'})
            link=Path(d)/'alias';link.symlink_to(p)
            with self.assertRaises(OSError):private_credentials(str(link))
            p.chmod(0o644)
            with self.assertRaises(ValueError):private_credentials(str(p))

    def test_test_endpoint_cannot_target_remote_machine(self):
        for u in ('http://192.0.2.1:80','http://localhost:80','https://127.0.0.1:80','http://127.0.0.1:80/path'):
            with self.assertRaises(Refused):Transport.loopback_test(u)

    def routing(self):
        journal=Store()
        journal.state=dict(schema=1,kind='dns',phase='idle',name=self.p.name,record_type='A',
            old_address='192.0.2.10',new_address='198.51.100.10')
        io=Adapter()
        route=DnsRoutingAdapter(io,self.p,journal,'a','192.0.2.10','198.51.100.10')
        return route,journal,io

    def test_hub_fencing_and_health_precede_actual_dns_request(self):
        route,journal,io=self.routing()
        controller=Controller('b','a',Store(),route,lambda:0)
        obs=dict(gateway_ok=True,local_recovery=True,wal_replay_complete=True,
            synchronous_history=True,private_files_match=True)
        controller.promote(obs)
        self.assertEqual(journal.state['phase'],'confirmed')
        self.assertEqual(controller.state['role'],'active')
        self.assertIn('start_services',io.calls)
        before=len(self.calls)
        controller._withdraw('test')
        self.assertEqual(len(self.calls),before)
        self.assertEqual(self.record['content'],'198.51.100.10')
        self.assertIn('stop_services',io.calls)

    def test_dns_failure_stops_promoted_hub_without_deleting_record(self):
        route,journal,io=self.routing();self.mode='api_error'
        controller=Controller('b','a',Store(),route,lambda:0)
        with self.assertRaises(Refused):controller.promote(dict(gateway_ok=True,local_recovery=True,
            wal_replay_complete=True,synchronous_history=True,private_files_match=True))
        self.assertEqual(controller.state['role'],'blocked')
        self.assertIn('stop_services',io.calls)
        self.assertFalse(any(m=='DELETE' for m,_ in self.calls))

    def test_dns_restart_and_disk_failure_never_publish_unjournaled(self):
        route,journal,io=self.routing()
        with self.assertRaises(Refused):route.publish_address()
        route.fence('a','fresh-fixture')
        journal.fail=True
        with self.assertRaises(OSError):route.publish_address()
        self.assertEqual(self.calls,[])


if __name__=='__main__':unittest.main()
