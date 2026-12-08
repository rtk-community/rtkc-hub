import os, pathlib, subprocess, tempfile, socket, time
PG=pathlib.Path(os.environ['PAIRING_PG_BIN'])
repo=pathlib.Path(__file__).resolve().parents[2]
env=dict(os.environ,LD_LIBRARY_PATH=os.environ.get('PAIRING_PG_LIB', ''),CARGO_TARGET_DIR='/tmp/agent-station-target')
with tempfile.TemporaryDirectory(prefix='pairing-tx-test-') as tmp:
    w=pathlib.Path(tmp)
    subprocess.run([str(PG/'initdb'),'-D',str(w/'data'),'--auth=trust','--no-locale','-E','UTF8'],env=env,check=True,stdout=subprocess.DEVNULL)
    with socket.socket() as sock:
        sock.bind(('127.0.0.1',0)); port=sock.getsockname()[1]
    with (w/'postgres.log').open('wb') as log:
        pg=subprocess.Popen([str(PG/'postgres'),'-D',str(w/'data'),'-h','127.0.0.1','-p',str(port),'-k',tmp],env=env,stdout=log,stderr=subprocess.STDOUT)
        try:
            for _ in range(100):
                if subprocess.run([str(PG/'pg_isready'),'-h','127.0.0.1','-p',str(port)],env=env,stdout=subprocess.DEVNULL).returncode==0: break
                time.sleep(.1)
            else: raise RuntimeError('isolated PostgreSQL unavailable')
            user=subprocess.check_output(['id','-un'],text=True).strip()
            env['PAIRING_TEST_DATABASE_URL']=f'postgres://{user}@127.0.0.1:{port}/postgres'
            subprocess.run(['cargo','test','--offline','--locked','-p','rtkc-hub','--lib','token_transaction_tests','--','--ignored'],cwd=repo,env=env,check=True,timeout=180)
        finally:
            pg.terminate(); pg.wait(timeout=20)
