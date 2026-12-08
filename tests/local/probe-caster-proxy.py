import pathlib as P
import signal, socket, subprocess, tempfile, time, sys

if len(sys.argv) != 3 or sys.argv[1] not in ("0010", "0011"):
    raise SystemExit("usage: probe-caster-proxy.py 0010|0011 /path/to/caster")
caster = P.Path(sys.argv[2]).resolve(strict=True)

with tempfile.TemporaryDirectory() as t:
    d=P.Path(t)
    for f in ("host.auth", "source.auth"):
        (d/f).touch()
    (d/"sourcetable").write_text("ENDSOURCETABLE\n")
    (d/"blocklist").write_text("127.0.0.1 -1\n")
    admin = "    no_adm: true\n" if sys.argv[1] == "0011" else ""
    cfg=d/"caster.yaml"
    cfg.write_text(f"""listen:
  - port: 22103
    ip: 127.0.0.1
    proxy_protocol: true
{admin}  - port: 22104
    ip: 127.0.0.1
trusted_http_ip_header: X-Forwarded-For
trusted_http_proxy: ["127.0.0.1/32"]
host_auth_file: {d}/host.auth
blocklist_file: {d}/blocklist
source_auth_file: {d}/source.auth
sourcetable_file: {d}/sourcetable
access_log: {d}/access.log
log: {d}/caster.log
log_level: INFO
""")
    def request(port, prefix=b"", path=b"/"):
        with socket.create_connection(("127.0.0.1",port),timeout=1) as sock:
            sock.sendall(prefix+b"GET "+path+b" HTTP/1.1\r\nHost: localhost\r\n"
                         b"User-Agent: NTRIP fixture\r\nX-Forwarded-For: not-an-ip\r\nConnection: close\r\n\r\n")
            with sock.makefile("rb") as reader:
                return reader.readline()
    process=subprocess.Popen([str(caster),"-c",str(cfg)],cwd=d)
    try:
        for _ in range(50):
            try:
                baseline=request(22104)
                break
            except ConnectionRefusedError:
                time.sleep(.1)
        else:
            raise RuntimeError("caster did not start")
        print("Direct listener:",baseline)
        assert b"400" in baseline, baseline
        for line in (b"PROXY UNKNOWN\r\n",b"PROXY TCP4 192.0.2.2 127.0.0.1 12345 22103\r\n"):
            response=request(22103,line)
            print(line,response)
            assert b"200" in response, response
        if admin:
            response=request(22103,b"PROXY UNKNOWN\r\n",b"/adm/api/v1/net")
            print("Admin denied:",response)
            assert b"404" in response,response
            cfg.write_text(cfg.read_text().replace("    no_adm: true", "    no_adm: false"))
            process.send_signal(signal.SIGHUP)
            for _ in range(50):
                response=request(22103,b"PROXY UNKNOWN\r\n",b"/adm/api/v1/net")
                if b"404" not in response:
                    break
                time.sleep(.1)
            print("Admin route after reload:",response)
            assert b"401" in response or b"403" in response, response
    finally:
        process.terminate()
        process.wait(timeout=5)
