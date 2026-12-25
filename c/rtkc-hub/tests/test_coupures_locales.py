# SPDX-License-Identifier: AGPL-3.0-or-later
"""Un client et une socket de boucle locale. Aucun scénario de charge."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import json
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from compare_sim_flotte import bits, trame  # noqa: E402


def essai(binaire, cas):
    duree = 14 if cas != "fermeture" else 7
    with tempfile.TemporaryDirectory() as dossier, socket.socket() as srv:
        srv.bind(("127.0.0.1", 0))
        srv.listen(1)
        srv.settimeout(8)
        cfg = {"caster": {"hote": "127.0.0.1", "port": srv.getsockname()[1],
                          "utilisateur": "test", "mot_de_passe": "test"},
               "flotte": {"graine": 23, "duree_max_s": duree, "reconnexion_s": 11,
                          "silence_s": 30, "rapport": "R", "detail": "D.jsonl"},
               "garde": {"actif": False},
               "groupe": [{"scenario": "statique", "nombre": 1, "centre": [0, 0],
                           "montage": "TEST", "rayon_km": 0, "etalement_s": 0}]}
        d = Path(dossier)
        (d / "essai.json").write_text(json.dumps(cfg), encoding="utf8")
        msg = bits([(1005, 12), (1, 12), (0, 128)])
        with subprocess.Popen([binaire, "flotte", "essai.json"], cwd=d, stdout=subprocess.DEVNULL,
                              stderr=subprocess.PIPE) as p:
            try:
                with srv.accept()[0] as c:
                    srv.close()
                    c.settimeout(5)
                    assert c.recv(4096).startswith(b"GET ")
                    c.sendall(b"ICY 200 OK\r\n\r\n")
                    debut = time.monotonic()
                    while p.poll() is None and time.monotonic() - debut < duree + 1:
                        t = time.monotonic() - debut
                        if cas == "fermeture" and t > 0.5:
                            break
                        if (cas == "initial" and t < 11 or cas == "gel" and 0.5 < t < 11.5
                                or cas == "terminal" and t > 0.5):
                            time.sleep(0.1)
                            continue
                        try:
                            c.sendall(trame(msg, faux=cas == "crc" and t > 0.5))
                            c.recv(4096, socket.MSG_DONTWAIT)
                        except BlockingIOError:
                            pass
                        except (ConnectionResetError, BrokenPipeError):
                            break
                        time.sleep(0.2)
                p.wait(timeout=25)
                assert p.returncode == 0, (cas, p.stderr.read()[:180])
            finally:
                if p.poll() is None:
                    p.kill()
                    p.wait()
        ligne = json.loads((d / "D.jsonl").read_text(encoding="utf8"))
        assert ligne["premier_rtcm_ms"] is not None
        nb, ms = ligne["coupures_plus_10s"], ligne["coupure_max_ms"]
        assert nb == int(cas in ("gel", "terminal", "crc")), (cas, nb, ms)
        if nb:
            assert 10000 < ms <= duree * 1000
        elif cas == "fermeture":
            assert 0 < ms <= duree * 1000
        else:
            assert ms == 0
        if cas == "crc":
            assert ligne["crc_faux"] > 0
        print(cas, nb, ms, flush=True)


if __name__ == "__main__":
    cas = ("gel", "terminal", "crc", "initial", "normal", "fermeture")
    binaire = Path(sys.argv[1]).resolve()
    # Chaque cas a son propre socket, son répertoire et son processus.
    with ThreadPoolExecutor(max_workers=len(cas)) as pool:
        essais = [pool.submit(essai, binaire, nom) for nom in cas]
        for resultat in essais:
            resultat.result()
