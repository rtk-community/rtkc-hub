import hashlib,json,os,pathlib,tempfile,unittest
from unittest.mock import patch
from storage_copy import prepare_copy,scan,open_directory
from state import StateStore

class StorageCopyTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory();self.root=pathlib.Path(self.tmp.name)
        self.source=self.root/'source';self.dest=self.root/'ssd';self.journal=self.root/'journal'
        for p in (self.source,self.dest,self.journal):p.mkdir(mode=0o700)
        (self.source/'archive').mkdir(mode=0o700)
        (self.source/'archive'/'sample').write_bytes(b'local synthetic archive\0'*1000)
        (self.source/'archive'/'sample').chmod(0o600)
        self.store=StateStore(str(self.journal));self.store.save({'schema':1,'phase':'idle'})
    def tearDown(self):self.store.close();self.tmp.cleanup()
    def digest(self):
        fd=open_directory(str(self.source))
        try:m=scan(fd)
        finally:os.close(fd)
        return hashlib.sha256(json.dumps(m,sort_keys=True,separators=(',',':')).encode()).hexdigest()
    def run_copy(self,digest=None):return prepare_copy(self.store,str(self.source),str(self.dest),expected_manifest=digest or self.digest())
    def test_verified_copy_retains_original_no_switch(self):
        r=self.run_copy();self.assertEqual(r['phase'],'verified_copy');self.assertFalse(r['activation_allowed'])
        self.assertEqual((self.dest/r['candidate']/'archive/sample').read_bytes(),(self.source/'archive/sample').read_bytes())
        self.assertTrue(self.source.is_dir());self.assertFalse(self.source.is_symlink())
        with self.assertRaises(ValueError):self.run_copy()
    def test_entry_budget_stops_enumeration_before_hashing(self):
        class Entry: name='unused'
        class Entries:
            count=0
            closed=False
            def __enter__(self):return self
            def __exit__(self,*args):self.closed=True
            def __iter__(self):return self
            def __next__(self):
                self.count+=1
                if self.count>4:raise AssertionError('unbounded enumeration')
                return Entry()
        entries=Entries()
        with patch('storage_copy.MAX_ENTRIES',3), patch('storage_copy.os.scandir',return_value=entries):
            with self.assertRaisesRegex(ValueError,'entry budget'):self.digest()
        self.assertEqual(entries.count,4);self.assertTrue(entries.closed)
        self.assertEqual(self.store.load()['phase'],'idle')
    def test_entry_budget_is_shared_across_nested_directories(self):
        (self.source/'sibling').write_bytes(b'x')
        with patch('storage_copy.MAX_ENTRIES',2):
            with self.assertRaisesRegex(ValueError,'entry budget'):self.digest()
        with patch('storage_copy.MAX_ENTRIES',3):self.digest()
    def test_stale_preview(self):
        digest=self.digest();(self.source/'archive/sample').write_bytes(b'changed')
        with self.assertRaises(ValueError):self.run_copy(digest)
        self.assertEqual(list(self.dest.iterdir()),[])
    def test_symlink_and_hardlink_refused(self):
        link=self.source/'link';link.symlink_to(self.source/'archive/sample')
        with self.assertRaises(ValueError):self.digest()
        link.unlink();os.link(self.source/'archive/sample',link)
        with self.assertRaises(ValueError):self.digest()
    def test_fifo_refused_without_blocking(self):
        os.mkfifo(self.source/'fifo',0o600)
        with self.assertRaises(ValueError):self.digest()
    def test_overlapping_destination(self):
        d=self.source/'target';d.mkdir(mode=0o700)
        with self.assertRaises(ValueError):prepare_copy(self.store,str(self.source)+'/',str(d),expected_manifest=self.digest())
    def test_interrupted_copy_blocks_retry(self):
        digest=self.digest();original=os.write
        def fail(fd,data):raise OSError('synthetic full disk')
        with patch('storage_copy.os.write',side_effect=fail):
            with self.assertRaises(OSError):self.run_copy(digest)
        self.assertEqual(self.store.load()['phase'],'copying');self.assertTrue((self.source/'archive/sample').exists())
        with self.assertRaises(ValueError):self.run_copy(digest)
    def test_low_space_refused_before_intent(self):
        class Low:f_bavail=1;f_frsize=4096
        with patch('storage_copy.os.fstatvfs',return_value=Low()):
            with self.assertRaises(ValueError):self.run_copy()
        self.assertEqual(self.store.load()['phase'],'idle');self.assertEqual(list(self.dest.iterdir()),[])
    def test_permissions_and_changed_source_refused(self):
        (self.source/'archive/sample').chmod(0o666)
        with self.assertRaises(ValueError):self.digest()
    def test_corrupt_copy_never_verified(self):
        digest=self.digest();write=os.write
        def corrupt(fd,data):return write(fd,b'X'*len(data))
        with patch('storage_copy.os.write',side_effect=corrupt):
            with self.assertRaises(ValueError):self.run_copy(digest)
        self.assertEqual(self.store.load()['phase'],'copying')
    def test_source_mutation_during_copy_never_verified(self):
        digest=self.digest();write=os.write;changed=False
        def mutate(fd,data):
            nonlocal changed
            n=write(fd,data)
            if not changed:
                changed=True;(self.source/'unexpected').write_bytes(b'new writer')
            return n
        with patch('storage_copy.os.write',side_effect=mutate):
            with self.assertRaises(ValueError):self.run_copy(digest)
        self.assertEqual(self.store.load()['phase'],'copying')

if __name__=='__main__':unittest.main()
