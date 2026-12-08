#!/usr/bin/env python3
"""Essai du caster : drapeaux des écoutes (no_adm, proxy_protocol) relus au rechargement,
X-Forwarded-For ignoré derrière une ligne PROXY (TCP4 et UNKNOWN).

    scripts/caster-recharge-check.py <binaire du caster> <dossier de travail vide>

Jeu d'essai fabriqué ici (mission 48) : comptes, table et liste de blocage factices, écrits dans le
dossier de travail ; aucune donnée d'un autre caster n'est lue.
"""
import base64, signal, socket, subprocess, sys, time
from pathlib import Path
B, D = sys.argv[1], sys.argv[2]
FABRIQUES = {
    # Identifiants des hôtes distants (mode proxy) : aucun ici.
    "host.auth": "# vide : aucun caster distant dans cet essai\n",
    # Compte d'administration (admin_user) et une base factice : nom:utilisateur:mot de passe.
    "source.auth": "admin:admin:essai-admin-factice\nESSAI1:ESSAI1:essai-base-factice\n",
    # Une base locale factice (STR, 19 champs).
    "sourcetable.dat": "STR;ESSAI1;Essai;RTCM 3.3;1005(10),1077(1);2;GPS;ESSAI;FRA;46.00;4.00;0;0;"
                       "Essai;none;B;N;0;\n",
    # Liste de blocage : aucune adresse bloquée.
    "blocklist1": "# vide : aucune adresse bloquée\n",
}
for nom, texte in FABRIQUES.items():
    (Path(D) / nom).write_text(texte, encoding="utf-8")

def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p

P1, P2 = free_port(), free_port()

def conf(proxy, no_adm):
    open(f"{D}/caster.yaml", "w").write(f"""listen:
  - port: {P1}
    ip: 127.0.0.1
    no_adm: true
    proxy_protocol: {'true' if proxy else 'false'}
  - port: {P2}
    ip: 127.0.0.1
    no_adm: {'true' if no_adm else 'false'}
trusted_http_proxy:
  - 127.0.0.1/32
host_auth_file: host.auth
source_auth_file: source.auth
sourcetable_file: sourcetable.dat
blocklist_file: blocklist1
access_log: {D}/access.log
log: {D}/caster.log
log_level: INFO
admin_user: admin
""")

def req(port, data):
    s = socket.create_connection(("127.0.0.1", port), timeout=3)
    s.sendall(data)
    out = b""
    try:
        while True:
            c = s.recv(4096)
            if not c: break
            out += c
            if b"\r\n\r\n" in out: break
    except socket.timeout:
        pass
    s.close()
    return out

# Sonde de l'administration : /adm/net avec le compte d'administration factice. Servie : 200 ;
# écoute no_adm : 404. (« /adm/ » seul est un chemin inconnu : 404 même là où l'administration est
# servie, il ne distingue rien.)
ADM = (b"GET /adm/net HTTP/1.1\r\nHost: x\r\nAuthorization: Basic "
       + base64.b64encode(b"admin:essai-admin-factice") + b"\r\nConnection: close\r\n\r\n")

ok = True
def check(name, cond, info=""):
    global ok
    print(("ok  " if cond else "ÉCHEC ") + name + ("" if cond else f" : {info}"))
    ok &= bool(cond)

conf(True, False)
p = subprocess.Popen([B, "-c", f"{D}/caster.yaml"], cwd=D, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    for _ in range(50):
        try:
            socket.create_connection(("127.0.0.1", P2), timeout=0.2).close()
            break
        except OSError:
            time.sleep(0.1)
    get = b"GET /sondage-xff HTTP/1.1\r\nHost: x\r\nX-Forwarded-For: 6.6.6.6\r\nConnection: close\r\n\r\n"
    req(P1, b"PROXY TCP4 203.0.113.7 127.0.0.1 5000 %d\r\n" % P1 + get)
    req(P1, b"PROXY UNKNOWN\r\n" + get)
    time.sleep(0.5)
    log = open(f"{D}/access.log").read()
    check("adresse de la ligne PROXY retenue", "203.0.113.7" in log, log[-300:])
    check("X-Forwarded-For ignoré derrière PROXY (TCP4 et UNKNOWN)", "6.6.6.6" not in log, log[-300:])
    adm = req(P2, ADM)
    check("administration servie avant rechargement (200)", adm.startswith(b"HTTP/1.1 200"), adm[:60])
    conf(False, True)
    p.send_signal(signal.SIGHUP)
    time.sleep(1.5)
    adm = req(P2, ADM)
    check("no_adm relu au rechargement (404)", adm.startswith(b"HTTP/1.1 404"), adm[:60])
    plain = req(P1, b"GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
    check("proxy_protocol relu au rechargement (requête sans ligne PROXY servie)", plain.startswith(b"HTTP/1.1 200") or plain.startswith(b"SOURCETABLE 200"), plain[:60])
finally:
    p.terminate(); p.wait(timeout=5)
sys.exit(0 if ok else 1)
