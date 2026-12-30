#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Simuler une perte du réseau sur les seules prises locales de l’essai."""

import ctypes
import ipaddress
import socket
import struct


def suspendre(connexion):
    """Le noyau copie le filtre à l’appel. La reprise utilise SO_DETACH_FILTER."""
    if not all(ipaddress.ip_address(a[0]).is_loopback for a in (connexion.getsockname(), connexion.getpeername())):
        raise ValueError("connexion d’essai hors de la boucle locale")
    jeter = ctypes.create_string_buffer(struct.pack("HBBI", 0x06, 0, 0, 0))  # BPF : ret 0
    connexion.setsockopt(socket.SOL_SOCKET, 26, struct.pack("HP", 1, ctypes.addressof(jeter)))  # SO_ATTACH_FILTER


def permis():
    """Vrai si ce compte peut poser le filtre sur ses propres prises."""
    with socket.create_server(("127.0.0.1", 0)) as ecoute, \
            socket.create_connection(ecoute.getsockname()) as essai:
        try:
            suspendre(essai)
        except PermissionError:
            return False
    return True
