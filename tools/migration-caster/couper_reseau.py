#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Coupe du réseau des connexions d'un processus d'essai : le système jette tout ce qui leur arrive.

sudo python3 -I couper_reseau.py PROCESSUS DESCRIPTEUR..."""

import ctypes
import os
import socket
import struct
import sys

libc = ctypes.CDLL(None, use_errno=True)
jeter = ctypes.create_string_buffer(struct.pack("HBBI", 0x06, 0, 0, 0))  # BPF : « ret 0 »
processus = os.pidfd_open(int(sys.argv[1]))
for n in sys.argv[2:]:
    fd = libc.syscall(438, processus, int(n), 0)  # pidfd_getfd
    if fd < 0:
        raise OSError(ctypes.get_errno(), "pidfd_getfd")
    with socket.socket(fileno=fd) as c:
        c.setsockopt(socket.SOL_SOCKET, 26, struct.pack("HL", 1, ctypes.addressof(jeter)))  # SO_ATTACH_FILTER
