/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Relevé de la veille du hub (src/veille.c) : formes admises, valeurs contrôlées, fichier. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "veille.h"

static int failures, checks;

static void attendre(json_t *v, const char *voulu, const char *quoi)
{
	checks++;
	char *t = json_dumps(v, JSON_COMPACT);
	if (!t || strcmp(t, voulu) != 0) {
		failures++;
		fprintf(stderr, "ÉCHEC %s\n  obtenu  %s\n  attendu %s\n", quoi, t ? t : "(rien)", voulu);
	}
	free(t);
	json_decref(v);
}

#define VIDE(E) "{\"etat\":\"" E "\",\"canaux\":[],\"envoi_ok\":null,\"envoi_at\":null}"
#define T 1800000000

static void texte(const char *t, const char *voulu)
{
	json_t *r = json_loads(t, 0, nullptr);
	attendre(mh_veille_vue(r, T), voulu, t);
	json_decref(r);
}

int main(void)
{
	texte("{\"v\":1,\"at\":1799999990,\"canaux\":[\"email\",\"email\"]}",
	      "{\"etat\":\"active\",\"canaux\":[\"email\"],\"envoi_ok\":null,\"envoi_at\":null}");
	texte("{\"v\":1,\"at\":1799999990,\"canaux\":[\"webhook\"],\"envoi_ok\":null,\"envoi_at\":null}",
	      "{\"etat\":\"active\",\"canaux\":[\"webhook\"],\"envoi_ok\":null,\"envoi_at\":null}");
	texte("{\"v\":1,\"at\":1799999990,\"canaux\":[\"telegram\",\"webhook\",\"telegram\",\"<b>\",3],\"envoi_ok\":false,\"envoi_at\":1799990000}",
	      "{\"etat\":\"active\",\"canaux\":[\"webhook\",\"telegram\"],\"envoi_ok\":false,\"envoi_at\":1799990000}");
	texte("{\"v\":1,\"at\":1799999990,\"canaux\":[]}", VIDE("eteinte"));
	texte("{\"v\":1,\"at\":1799999990,\"canaux\":[],\"envoi_ok\":\"oui\",\"envoi_at\":5}", VIDE("eteinte"));
	texte("{\"v\":1,\"at\":1799999099,\"canaux\":[\"webhook\"]}", VIDE("muette"));
	texte("{\"v\":1,\"at\":1800000901,\"canaux\":[\"webhook\"]}", VIDE("muette"));
	texte("{\"v\":2,\"at\":1799999990,\"canaux\":[]}", VIDE("illisible"));
	texte("{\"v\":1,\"canaux\":[]}", VIDE("illisible"));
	texte("[]", VIDE("illisible"));
	attendre(mh_veille_vue(nullptr, T), VIDE("illisible"), "rien");

	const char *base = getenv("TMPDIR");
	char d[256], f[300], long_[2000];
	snprintf(d, sizeof d, "%s/test-veille-XXXXXX", base && *base ? base : "/tmp");
	if (!mkdtemp(d)) {
		perror("mkdtemp");
		return 1;
	}
	snprintf(f, sizeof f, "%s/veille.json", d);
	attendre(mh_veille_lire(d, T), VIDE("absente"), "fichier absent");
	memset(long_, ' ', sizeof long_ - 1);
	long_[sizeof long_ - 1] = '\0';
	const char *bon = "{\"v\":1,\"at\":1800000000,\"canaux\":[\"telegram\"]}";
	memcpy(long_, bon, strlen(bon));
	const char *textes[2] = {bon, long_};
	for (int i = 0; i < 2; i++) {
		FILE *o = fopen(f, "w");
		if (!o || fputs(textes[i], o) < 0 || fclose(o) != 0)
			return 1;
		attendre(mh_veille_lire(d, T),
			 i ? VIDE("illisible") : "{\"etat\":\"active\",\"canaux\":[\"telegram\"],\"envoi_ok\":null,\"envoi_at\":null}",
			 i ? "fichier trop long" : "fichier");
	}
	unlink(f);
	if (symlink("/etc/hostname", f) != 0)
		return 1;
	attendre(mh_veille_lire(d, T), VIDE("illisible"), "lien");
	unlink(f);
	if (mkfifo(f, 0600) != 0)
		return 1;
	attendre(mh_veille_lire(d, T), VIDE("illisible"), "tube");
	unlink(f);
	rmdir(d);
	printf("test_veille : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
