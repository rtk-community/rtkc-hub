/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essai des tâches de fond (tools/essai_poller_relance.py) : système de fichiers sans verrous, comme un
 * partage réseau dont le service de verrous manque. Chargée par LD_PRELOAD, elle fait échouer toute
 * pose de verrou (F_SETLK) en ENOLCK ; les autres appels de fcntl passent à celui du système.
 */
#define _GNU_SOURCE 1
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>

int fcntl(int fd, int cmd, ...)
{
	static int (*vrai)(int, int, ...);
	if (!vrai) {
		/* Pointeur d'objet vers pointeur de fonction sans conversion (C ISO). */
		void *p = dlsym(RTLD_NEXT, "fcntl");
		memcpy(&vrai, &p, sizeof p);
	}
	va_list ap;
	va_start(ap, cmd);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	if (cmd == F_SETLK) {
		errno = ENOLCK;
		return -1;
	}
	return vrai(fd, cmd, arg);
}
