// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Défaillance d'essai : armement d'une minuterie qui échoue, comme quand la mémoire manque au tas
// des minuteries de libevent. Chargée devant les bibliothèques (LD_PRELOAD) par la seule instance
// « vbs-minuterie » de tests/service.py, toujours avec CASTER_ESSAI_ECHEC_MINUTERIE_S=N : tout
// event_add d'une durée de N secondes tout rond échoue, les autres passent à celui de libevent.
// Sans la variable, rien n'échoue. Jamais dans le caster.
//
// Le vrai event_add est cherché dans les bibliothèques chargées du processus (lues dans
// /proc/self/maps : Linux seulement, comme ces essais), en sautant celle-ci, comme le ferait
// dlsym(RTLD_NEXT, …) : RTLD_NEXT et dl_iterate_phdr n'existent pas sans la macro des extensions
// GNU, interdite ici (AGENTS.md § 2). Aucun nom de bibliothèque écrit en dur.

#define _POSIX_C_SOURCE 200809L

#include <dlfcn.h>
#include <event2/event.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int event_add(struct event *ev, const struct timeval *tv); // nodiscard: non, prototype de libevent

static int (*vrai)(struct event *, const struct timeval *);

// Le premier event_add des bibliothèques chargées qui n'est pas celui-ci ; faux si aucun.
[[nodiscard]] static bool chercher(void)
{
	int (*ici)(struct event *, const struct timeval *) = event_add;
	void *moi;
	memcpy(&moi, &ici, sizeof moi); // pointeur de fonction vers pointeur d'objet
	FILE *m = fopen("/proc/self/maps", "r");
	if (m == nullptr) {
		return false;
	}
	char ligne[4096];
	bool trouve = false;
	while (!trouve && fgets(ligne, sizeof ligne, m) != nullptr) {
		char *chemin = strchr(ligne, '/');
		char *fin = chemin != nullptr ? strchr(chemin, '\n') : nullptr;
		if (fin == nullptr) {
			continue; // pas un fichier, ou ligne trop longue
		}
		*fin = '\0';
		void *b = dlopen(chemin, RTLD_LAZY | RTLD_NOLOAD); // déjà chargée : jamais chargée ici
		if (b == nullptr) {
			continue;
		}
		void *f = dlsym(b, "event_add");
		if (f != nullptr && f != moi) {
			memcpy(&vrai, &f, sizeof vrai); // pointeur d'objet vers pointeur de fonction
			trouve = true;
		}
		(void)dlclose(b);
	}
	(void)fclose(m);
	return trouve;
}

int event_add(struct event *ev, const struct timeval *tv) // nodiscard: non, prototype de libevent
{
	static long echec = -1; // -1 : pas encore lu ; 0 : jamais
	if (vrai == nullptr && !chercher()) {
		(void)fprintf(stderr, "minuterie.so : event_add de libevent introuvable\n");
		abort();
	}
	if (echec < 0) {
		const char *e = getenv("CASTER_ESSAI_ECHEC_MINUTERIE_S");
		echec = e != nullptr ? strtol(e, nullptr, 10) : 0;
	}
	if (echec > 0 && tv != nullptr && tv->tv_usec == 0 && tv->tv_sec == echec) {
		return -1;
	}
	return vrai(ev, tv);
}
