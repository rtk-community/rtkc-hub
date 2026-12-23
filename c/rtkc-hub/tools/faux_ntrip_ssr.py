#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2024-2026 RTK Community
"""Faux caster NTRIP des essais SSR du hub C (127.0.0.1 seulement, jamais livré).

Sert des points de montage SSR dont le contenu est fabriqué par build/ssr-fabrique (codec du dépôt) :
pour chaque point, une liste de spécifications « fraîches » renvoyées toutes les `cadence` secondes
(âges recalculés à l'instant de l'envoi) et une liste « une fois » envoyée à la connexion seulement.
Un point inconnu (ou retiré) reçoit une sourcetable vide, comme un caster. Les publications (POST,
sortie combinée de mh-ssr) sont acceptées et jetées. Chaque requête est comptée, avec son
en-tête Authorization (pour vérifier le compte utilisé), jamais journalisée ailleurs.
"""
import select
import socket
import subprocess
import threading
import time


class FauxNtripSsr:
    def __init__(self, fabrique, cadence=5.0):
        self.fabrique = str(fabrique)
        self.cadence = cadence
        self.lock = threading.Lock()
        self.points = {}        # point -> {'frais': [spec], 'une_fois': [spec]}
        self.gets = []          # (instant, point, autorisation)
        self.durees = []        # (point, début, fin) des lectures servies, fin : fermeture vue
        self.arret = False
        self.conns = []
        self.s = socket.socket()
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind(('127.0.0.1', 0))
        self.s.listen(32)
        self.port = self.s.getsockname()[1]
        threading.Thread(target=self._accepter, daemon=True).start()

    def servir(self, point, frais=(), une_fois=()):
        with self.lock:
            self.points[point] = {'frais': list(frais), 'une_fois': list(une_fois)}

    def retirer(self, point):
        """Le point n'est plus servi ; les clients connectés sont coupés."""
        with self.lock:
            self.points.pop(point, None)

    def nb_get(self, point, apres=0.0):
        with self.lock:
            return sum(1 for t, p, _ in self.gets if p == point and t >= apres)

    def autorisations(self, point):
        with self.lock:
            return sorted({a for _, p, a in self.gets if p == point})

    def trames(self, specs):
        if not specs:
            return b''
        r = subprocess.run([self.fabrique, f'{time.time():.3f}', *specs], capture_output=True, timeout=30)
        if r.returncode != 0:
            raise RuntimeError('ssr-fabrique : ' + r.stderr.decode(errors='replace'))
        return r.stdout

    def _accepter(self):
        while not self.arret:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            self.conns.append(c)
            threading.Thread(target=self._servir, args=(c,), daemon=True).start()

    def _servir(self, c):
        try:
            d = b''
            while b'\r\n\r\n' not in d:
                x = c.recv(1)
                if not x:
                    return
                d += x
            lignes = d.decode('latin-1').split('\r\n')
            ligne = lignes[0].split(' ')
            point = ligne[1].lstrip('/') if len(ligne) > 1 else ''
            auth = ''
            for l in lignes[1:]:
                if l.lower().startswith('authorization:'):
                    auth = l.split(':', 1)[1].strip()
            if ligne[0] == 'POST':
                c.sendall(b'HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\n\r\n')
                while not self.arret and c.recv(65536):
                    pass
                return
            with self.lock:
                self.gets.append((time.time(), point, auth))
                p = self.points.get(point)
            if p is None:
                c.sendall(b'SOURCETABLE 200 OK\r\nContent-Type: text/plain\r\n\r\nENDSOURCETABLE\r\n')
                c.close()
                return
            # Mesurer la durée avec la même horloge monotone que le lecteur.
            # L'heure civile reste nécessaire pour dater les corrections.
            debut = time.monotonic()
            c.sendall(b'ICY 200 OK\r\n\r\n')
            c.sendall(self.trames(p['une_fois']))
            while not self.arret:
                with self.lock:
                    p = self.points.get(point)
                if p is None:
                    break
                c.sendall(self.trames(p['frais']))
                # Attente de la cadence, interrompue si le client ferme (fin de sa lecture).
                prets, _, _ = select.select([c], [], [], self.cadence)
                if prets and not c.recv(4096):
                    break
            with self.lock:
                self.durees.append((point, debut, time.monotonic()))
            c.close()
        except OSError:
            pass

    def fermer(self):
        self.arret = True
        self.s.close()
        for c in list(self.conns):
            try:
                c.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
