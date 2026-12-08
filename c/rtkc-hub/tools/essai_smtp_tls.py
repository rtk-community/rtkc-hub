#!/usr/bin/env python3
"""Essai du chemin TLS réussi de l'envoi SMTP du hub C (src/mail.c), contre un faux serveur SMTP
local chiffré. Le banc ne peut pas le comparer au Rust : lettre (rustls + webpki-roots) ne fait
confiance qu'aux autorités publiques compilées ; ici le C reçoit une autorité d'essai par
SSL_CERT_FILE (autorités par défaut d'OpenSSL).

  essai_smtp_tls.py --outil build/mh-outil

Cas : STARTTLS (tls=required, puis opportunistic) et smtps:// avec identifiants, autorité connue
→ courriel reçu par la connexion chiffrée, dialogue attendu ; sans l'autorité, ou nom d'hôte qui
ne correspond pas au certificat → rien d'envoyé. Boucle locale seulement ; clés et certificats
d'essai créés à la volée dans un dossier temporaire, supprimé à la fin.
"""
import argparse
import os
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading


def certificats(d):
    def ossl(*a):
        subprocess.run(['openssl', *a], check=True, capture_output=True, timeout=60)
    ossl('req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '2', '-subj', '/CN=AC essai',
         '-keyout', f'{d}/ac.key', '-out', f'{d}/ac.pem')
    ossl('req', '-newkey', 'rsa:2048', '-nodes', '-subj', '/CN=127.0.0.1', '-keyout', f'{d}/srv.key',
         '-out', f'{d}/srv.csr')
    with open(f'{d}/ext', 'w') as f:
        f.write('subjectAltName=IP:127.0.0.1\n')
    ossl('x509', '-req', '-in', f'{d}/srv.csr', '-CA', f'{d}/ac.pem', '-CAkey', f'{d}/ac.key',
         '-CAcreateserial', '-days', '2', '-extfile', f'{d}/ext', '-out', f'{d}/srv.pem')


class Serveur:
    def __init__(self, d, smtps):
        self.ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.ctx.load_cert_chain(f'{d}/srv.pem', f'{d}/srv.key')
        self.smtps = smtps
        self.s = socket.socket()
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(4)
        self.port = self.s.getsockname()[1]
        self.dialogue, self.messages = [], []
        threading.Thread(target=self._boucle, daemon=True).start()

    def _boucle(self):
        while True:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            threading.Thread(target=self._session, args=(c,), daemon=True).start()

    def _session(self, c):
        try:
            tls = False
            if self.smtps:
                c = self.ctx.wrap_socket(c, server_side=True)
                tls = True
            f = c.makefile('rb')
            c.sendall(b'220 essai\r\n')
            while True:
                l = f.readline()
                if not l:
                    return
                cmd = l.decode().rstrip('\r\n')
                self.dialogue.append(('tls ' if tls else '') + cmd.split(' ')[0] + (' ' + cmd.split(' ')[1] if cmd.startswith('AUTH') else ''))
                u = cmd.upper()
                if u.startswith('EHLO'):
                    c.sendall(b'250-essai\r\n250-AUTH PLAIN\r\n' + (b'250 STARTTLS\r\n' if not tls else b'250 SIZE 1000\r\n'))
                elif u == 'STARTTLS':
                    c.sendall(b'220 go\r\n')
                    c = self.ctx.wrap_socket(c, server_side=True)
                    f = c.makefile('rb')
                    tls = True
                elif u.startswith('AUTH'):
                    c.sendall(b'235 ok\r\n')
                elif u == 'DATA':
                    c.sendall(b'354 go\r\n')
                    data = b''
                    while not data.endswith(b'\r\n.\r\n'):
                        x = f.readline()
                        if not x:
                            return
                        data += x
                    self.messages.append((tls, data))
                    c.sendall(b'250 ok\r\n')
                elif u == 'QUIT':
                    c.sendall(b'221 bye\r\n')
                    return
                else:
                    c.sendall(b'250 ok\r\n')
        except (ssl.SSLError, OSError) as e:
            self.dialogue.append(f'TLS refusé ({type(e).__name__})')
        finally:
            c.close()


def envoyer(outil, url, ac=None):
    env = {'PATH': '/usr/bin:/bin', 'SMTP_URL': url, 'SMTP_FROM': 'Hub <hub@exemple.invalid>',
           'ASAN_OPTIONS': 'detect_leaks=1', 'SSL_CERT_DIR': '/nonexistent'}
    env['SSL_CERT_FILE'] = ac or '/nonexistent'
    return subprocess.run([outil, 'courriel', 'lucie@exemple.invalid'], env=env, capture_output=True,
                          timeout=60).returncode


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--outil', required=True)
    a = ap.parse_args()
    d = tempfile.mkdtemp(prefix='mh-essai-smtp-tls-')
    echecs = 0
    try:
        certificats(d)
        st, sx = Serveur(d, False), Serveur(d, True)
        cas = [
            ('STARTTLS requis, autorité connue', f'smtp://u%40x:m%3Ap@127.0.0.1:{st.port}?tls=required', f'{d}/ac.pem', st, True),
            ('STARTTLS opportuniste, autorité connue', f'smtp://127.0.0.1:{st.port}?tls=opportunistic', f'{d}/ac.pem', st, True),
            ('smtps, autorité connue', f'smtps://u:m@127.0.0.1:{sx.port}', f'{d}/ac.pem', sx, True),
            ('STARTTLS requis, autorité inconnue', f'smtp://127.0.0.1:{st.port}?tls=required', None, st, False),
            ('smtps, autorité inconnue', f'smtps://127.0.0.1:{sx.port}', None, sx, False),
            ('smtps, nom d\'hôte différent du certificat', f'smtps://localhost:{sx.port}', f'{d}/ac.pem', sx, False),
        ]
        for nom, url, ac, srv, attendu in cas:
            avant = len(srv.messages)
            rc = envoyer(a.outil, url, ac)
            recu = len(srv.messages) > avant and srv.messages[-1][0]
            ok = (rc == 0) == attendu and bool(recu) == attendu
            echecs += not ok
            print(f'{"ok " if ok else "ÉCHEC"} {nom} : code {rc}, {"reçu chiffré" if recu else "rien reçu"}')
        print('dialogue STARTTLS :', ' | '.join(st.dialogue[:9]))
        attendu = ['EHLO', 'STARTTLS', 'tls EHLO', 'tls AUTH PLAIN', 'tls MAIL', 'tls RCPT', 'tls DATA']
        if st.dialogue[:7] != attendu:
            echecs += 1
            print('ÉCHEC dialogue STARTTLS inattendu')
    finally:
        shutil.rmtree(d)
    print(f'essai_smtp_tls : {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
