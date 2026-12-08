import base64
import json
import socket
import unittest
from controller import Refused
from job_source import JobSource


class Client:
    def __init__(self, received):self.received=received
    def connect(self):pass
    def send(self, data):self.received.extend(data)
    def close(self):pass


class SourceJob(unittest.TestCase):
    def base(self):
        return {'inputs': {'preserve': 'fixture'}, 'outputs': {
            'metadata': {'user': 'old', 'pass': 'old-secret'},
            'streams': {'labels': ['SSR', 'BYPASS'], 'SSR': {
                'url': 'http://legacy.invalid/SSR', 'messages': {'rtcm_1060': {'udi': 5}}},
                'BYPASS': {'url': 'http://bypass.invalid/OLD'}}}}

    def test_complete_configuration_removes_other_streams_and_rotates_identity(self):
        base=self.base()
        with JobSource('worker',1,lambda *a:None) as first, JobSource('worker',2,lambda *a:None) as second:
            a=json.loads(first.configuration(base,'SSR'))
            b=json.loads(second.configuration(base,'SSR'))
            self.assertEqual(a['outputs']['streams']['labels'],['SSR'])
            self.assertNotIn('BYPASS',a['outputs']['streams'])
            self.assertNotEqual(a['outputs']['metadata']['pass'],b['outputs']['metadata']['pass'])
            self.assertNotEqual(first.mountpoint,second.mountpoint)
            self.assertEqual(a['inputs'],base['inputs'])
            self.assertIn('BYPASS',base['outputs']['streams'])
            self.assertEqual(a['outputs']['streams']['SSR']['messages'],{'rtcm_1060':{'udi':5}})

    def test_actual_source_uses_fixed_worker_generation_and_closes_listener(self):
        received=bytearray();calls=[]
        def factory(worker,generation):calls.append((worker,generation));return Client(received)
        job=JobSource('worker',7,factory)
        try:
            config=json.loads(job.configuration(self.base(),'SSR'))
            credential=config['outputs']['metadata']['pass']
            with socket.create_connection(job.server.server_address,timeout=2) as stream:
                auth=base64.b64encode(('worker:'+credential).encode())
                stream.sendall(f'POST /{job.mountpoint} HTTP/1.1\r\n'.encode()+
                    b'Authorization: Basic '+auth+b'\r\nTransfer-Encoding: chunked\r\n\r\n')
                self.assertTrue(stream.recv(1024).startswith(b'HTTP/1.1 200'))
                stream.sendall(b'3\r\nSSR\r\n0\r\n\r\n')
                self.assertEqual(stream.recv(1),b'')
            self.assertEqual(calls,[('worker',7)])
            self.assertEqual(received,b'SSR')
        finally:job.close()
        self.assertIsNone(job.password)
        self.assertFalse(job.thread.is_alive())
        with self.assertRaises(Refused):job.configuration(self.base(),'SSR')

    def test_missing_or_unbounded_configuration_is_refused(self):
        with JobSource('worker',1,lambda *a:None) as job:
            for value in ({}, {'outputs':[]}, {'outputs':{'streams':{}}},
                          {**self.base(),'oversize':'x'*1040001}):
                with self.assertRaises(Refused):job.configuration(value,'SSR')

    def test_close_discards_partial_chunk(self):
        received=bytearray()
        job=JobSource('worker',1,lambda *a:Client(received))
        try:
            with socket.create_connection(job.server.server_address,timeout=2) as stream:
                auth=base64.b64encode(('worker:'+job.password).encode())
                stream.sendall(f'POST /{job.mountpoint} HTTP/1.1\r\n'.encode()+
                    b'Authorization: Basic '+auth+b'\r\nTransfer-Encoding: chunked\r\n\r\n')
                self.assertTrue(stream.recv(1024).startswith(b'HTTP/1.1 200'))
                stream.sendall(b'6\r\nSSR')
                job.close()
                try:self.assertEqual(stream.recv(1),b'')
                except ConnectionResetError:pass
            self.assertEqual(received,b'')
        finally:job.close()


if __name__=='__main__':unittest.main()
