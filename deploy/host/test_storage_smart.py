import importlib.util,json,pathlib,tempfile,unittest
s=importlib.util.spec_from_file_location('storage_smart',pathlib.Path(__file__).with_name('storage-smart.py'));m=importlib.util.module_from_spec(s);s.loader.exec_module(m)
class SmartTests(unittest.TestCase):
    def test_health_errors_not_passed(self):
        good=b'{"smart_status":{"passed":true}}'
        self.assertEqual(m.health(good,0),'passed');self.assertEqual(m.health(good,2),'unknown');self.assertEqual(m.health(good,64),'warning')
        for raw in [b'[]',b'{}',b'{"smart_status":true}',b'invalid']:self.assertEqual(m.health(raw,0),'unknown')
        self.assertEqual(m.health(b'{"smart_status":{"passed":false}}',8),'failed')
    def test_collect_binds_generation_no_sd_probe(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=pathlib.Path(tmp);calls=[]
            for name,kind in [('nvme0n1',''),('mmcblk0','SD')]:
                p=root/name;(p/'device').mkdir(parents=True);(p/'diskseq').write_text('1');(p/'dev').write_text('8:0');(p/'size').write_text('1024');(p/'device/type').write_text(kind)
            def probe(dev,deadline):calls.append(dev);return 'passed'
            r=m.collect(root,probe);self.assertEqual(calls,['/dev/nvme0n1']);self.assertEqual(len(r['disks']),2)
            self.assertNotIn('serial',json.dumps(r));self.assertEqual(r['disks'][0]['smart'],'unknown')
            m.write_report(root,r);self.assertEqual(json.loads((root/'storage-smart.json').read_text()),r)
    def test_generation_changed_during_probe_discarded(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=pathlib.Path(tmp);p=root/'sda';(p/'device').mkdir(parents=True);(p/'diskseq').write_text('1');(p/'dev').write_text('8:0');(p/'size').write_text('1024')
            def probe(dev,deadline):(p/'diskseq').write_text('2');return 'passed'
            self.assertEqual(m.collect(root,probe)['disks'],[])
if __name__=='__main__':unittest.main()
