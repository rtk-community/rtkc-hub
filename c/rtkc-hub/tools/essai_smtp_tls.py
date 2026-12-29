#!/usr/bin/env python3
"""Essai du chemin TLS réussi de l'envoi SMTP du hub C (src/mail.c), contre un faux serveur SMTP
local chiffré. Le banc ne peut pas le comparer au Rust : lettre (rustls + webpki-roots) ne fait
confiance qu'aux autorités publiques compilées ; ici le C reçoit une autorité d'essai par
SSL_CERT_FILE (autorités par défaut d'OpenSSL).

  essai_smtp_tls.py --outil build/mh-outil

Cas : STARTTLS (tls=required, puis opportunistic) et smtps:// avec identifiants, autorité connue
→ courriel reçu par la connexion chiffrée, dialogue attendu ; sans l'autorité, ou nom d'hôte qui
ne correspond pas au certificat → rien d'envoyé, et la raison au journal. Mot de passe vers un serveur non local : jamais en
clair, même sans « tls » dans l'adresse, sauf « tls=none ». Serveur injoignable, inconnu, muet, ou qui
refuse : la raison est aussi au journal, une seule fois, sans adresse ni mot de passe. Boucle locale seulement ; clés et certificats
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
        f.write('subjectAltName=IP:127.0.0.1,DNS:127.1\n')
    ossl('x509', '-req', '-in', f'{d}/srv.csr', '-CA', f'{d}/ac.pem', '-CAkey', f'{d}/ac.key',
         '-CAcreateserial', '-days', '2', '-extfile', f'{d}/ext', '-out', f'{d}/srv.pem')


class Serveur:
    def __init__(self, d, smtps, starttls=True, refus=None):
        self.starttls = starttls
        self.refus = refus or {}  # réponse négative à une commande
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
                cmd = l.decode(errors='replace').rstrip('\r\n')
                self.dialogue.append(('tls ' if tls else '') + cmd.split(' ')[0] + (' ' + cmd.split(' ')[1] if cmd.startswith('AUTH') else ''))
                u = cmd.upper()
                if u.split(' ')[0] in self.refus:
                    c.sendall(self.refus[u.split(' ')[0]])
                    continue
                if u.startswith('EHLO'):
                    c.sendall(b'250-essai\r\n250-AUTH PLAIN\r\n' + (b'250 STARTTLS\r\n' if self.starttls and not tls else b'250 SIZE 1000\r\n'))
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
    r = subprocess.run([outil, 'courriel', 'lucie@exemple.invalid'], env=env, capture_output=True, timeout=60)
    return r.returncode, (r.stdout + r.stderr).decode(errors='replace')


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
            ('STARTTLS requis, autorité connue', f'smtp://u%40x:m%3Ap@127.0.0.1:{st.port}?tls=required', f'{d}/ac.pem', st, ''),
            ('STARTTLS opportuniste, autorité connue', f'smtp://127.0.0.1:{st.port}?tls=opportunistic', f'{d}/ac.pem', st, ''),
            ('smtps, autorité connue', f'smtps://u:m@127.0.0.1:{sx.port}', f'{d}/ac.pem', sx, ''),
            ('STARTTLS requis, autorité inconnue', f'smtp://127.0.0.1:{st.port}?tls=required', None, st, 'autorité inconnue'),
            ('sans tls, autorité inconnue', f'smtp://u:secret-essai@127.1:{st.port}', None, st, 'autorité inconnue'),
            ('smtps, autorité inconnue', f'smtps://127.0.0.1:{sx.port}', None, sx, 'autorité inconnue'),
            ('smtps, nom d\'hôte différent du certificat', f'smtps://localhost:{sx.port}', f'{d}/ac.pem', sx, "n'y figure pas"),
            ('smtps vers un serveur sans TLS', f'smtps://127.0.0.1:{st.port}', f'{d}/ac.pem', st, 'le chiffrement avec le serveur'),
        ]
        # `raison` : ce que le journal doit dire quand rien ne part ; vide, le courriel est reçu.
        for nom, url, ac, srv, raison in cas:
            avant = len(srv.messages)
            rc, dit = envoyer(a.outil, url, ac)
            recu = len(srv.messages) > avant and srv.messages[-1][0]
            ok = (rc == 0) == (not raison) and bool(recu) == (not raison) and 'secret-essai' not in dit \
                and (raison in dit and dit.count('§ 5') == 1 if raison else 'non envoyé' not in dit)
            echecs += not ok
            print(f'{"ok " if ok else "ÉCHEC"} {nom} : code {rc}, {"reçu chiffré" if recu else "rien reçu"}'
                  + (f', dit : {dit.strip()[-230:]}' if raison else ''))
        print('dialogue STARTTLS :', ' | '.join(st.dialogue[:9]))
        attendu = ['EHLO', 'STARTTLS', 'tls EHLO', 'tls AUTH PLAIN', 'tls MAIL', 'tls RCPT', 'tls DATA']
        if st.dialogue[:7] != attendu:
            echecs += 1
            print('ÉCHEC dialogue STARTTLS inattendu')
        print('Échecs hors chiffrement : la raison au journal')
        ferme = socket.socket()  # port réservé, sans écoute : connexion refusée
        ferme.bind(('127.0.0.1', 0))
        muet = Serveur(d, True)  # attend le chiffrement dès la connexion, comme un port 465
        for nom, url, refus, raison in (
                ('connexion refusée', f'smtp://127.0.0.1:{ferme.getsockname()[1]}', None, 'connexion impossible'),
                ('nom inconnu', 'smtp://serveur.invalid:587?tls=required', None, 'nom de serveur introuvable'),
                ('smtp:// vers un port qui attend le chiffrement', f'smtp://127.0.0.1:{muet.port}', None, 'smtps://'),
                ('mot de passe refusé', 'smtp://u:secret-essai@127.0.0.1:{}?tls=required',
                 {'AUTH': b'535 5.7.8 lucie@exemple.invalid\r\n'}, 'identifiants refusés par le serveur (réponse 535)'),
                ('expéditeur refusé', 'smtp://127.0.0.1:{}', {'MAIL': b'553 non\r\n'}, '553 à « expéditeur'),
                ('destinataire refusé', 'smtp://127.0.0.1:{}', {'RCPT': b'550 lucie@exemple.invalid\r\n'},
                 '550 à « destinataire'),
                ('pas d\'identification', 'smtp://u:secret-essai@127.0.0.1:{}?tls=none',
                 {'EHLO': b'250 essai\r\n'}, "ne propose pas d'identification")):
            srv = Serveur(d, False, True, refus)
            rc, dit = envoyer(a.outil, url.format(srv.port), f'{d}/ac.pem')
            ok = (rc == 1 and not srv.messages and raison in dit and dit.count('courriel non envoyé') == 1
                  and dit.count('§ 5') == 1 and 'secret-essai' not in dit and 'exemple.invalid' not in dit)
            echecs += not ok
            print(f'{"ok " if ok else "ÉCHEC"} {nom} : code {rc}, dit : {dit.strip()[-230:]}')
        ferme.close()
        # « 127.1 » se résout en 127.0.0.1 sans DNS, mais n'est pas une adresse locale pour le hub : il
        # tient la place d'un serveur de fournisseur. (paramètres, STARTTLS proposé, reçu, chiffré)
        print('Mot de passe vers un serveur non local')
        for suite, propose, attendu, chiffre in (('', True, True, True), ('', False, False, False),
                                                 ('?tls=opportunistic', False, False, False),
                                                 ('?tls=required', False, False, False),
                                                 ('?tls=none', False, True, False)):
            srv = Serveur(d, False, propose)
            rc, _ = envoyer(a.outil, f'smtp://u:m@127.1:{srv.port}{suite}', f'{d}/ac.pem')
            en_clair = 'AUTH PLAIN' in srv.dialogue
            ok = ((rc == 0) == attendu and [t for t, _ in srv.messages] == ([chiffre] if attendu else [])
                  and en_clair == (attendu and not chiffre))
            echecs += not ok
            print(f'{"ok " if ok else "ÉCHEC"} « {suite} », STARTTLS {"proposé" if propose else "absent"} : code {rc}, '
                  f'mot de passe {"EN CLAIR" if en_clair else "jamais en clair"}, {len(srv.messages)} reçu')
    finally:
        shutil.rmtree(d)
    print(f'essai_smtp_tls : {echecs} échec(s)')
    return 1 if echecs else 0


if __name__ == '__main__':
    sys.exit(main())
