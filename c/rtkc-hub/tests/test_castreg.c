/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du caster vus du hub (src/castreg.c, propre au hub C) : fichiers lus par stat dans un
 * dossier jetable (présents, absents, dossier au lieu d'un fichier, dossier absent), heure de la
 * sourcetable, ports, choix recommandé et différence, source des valeurs. La route est essayée
 * de bout en bout par tools/essai_castreg.py.
 */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "castreg.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static void ecrire(const char *dir, const char *nom, const char *texte, time_t t, long ns)
{
	char p[512];
	snprintf(p, sizeof p, "%s/%s", dir, nom);
	FILE *f = fopen(p, "w");
	CHECK(f != nullptr);
	if (!f)
		return;
	fputs(texte, f);
	fclose(f);
	struct timespec ts[2] = {{.tv_sec = t, .tv_nsec = ns}, {.tv_sec = t, .tv_nsec = ns}};
	CHECK(utimensat(AT_FDCWD, p, ts, 0) == 0);
}

static const char *s(const json_t *o, const char *k)
{
	return json_string_value(json_object_get(o, k));
}

static const json_t *port(const json_t *v, size_t i)
{
	return json_array_get(json_object_get(v, "ports"), i);
}

int main(void)
{
	char dir[] = "/tmp/test-castreg-XXXXXX";
	CHECK(mkdtemp(dir) != nullptr);

	/* Dates. */
	char d[32];
	CHECK(mh_castreg_date(0, 0, d) && !strcmp(d, "1970-01-01T00:00:00.000Z"));
	CHECK(mh_castreg_date(1796385600, 7, d) && !strcmp(d, "2026-12-04T12:00:00.007Z"));
	CHECK(!mh_castreg_date(0, 1000, d) && !mh_castreg_date(0, -1, d));

	/* Dossier vide : rien de présent, pas d'heure de sourcetable. */
	mh_castreg_entree e = {.caster_host = "caster", .caster_port = 2101, .adm_port = 2101, .hashed_auth = true};
	mh_castreg_fichiers(dir, &e);
	for (size_t i = 0; i < MH_CASTREG_NFICHIERS; i++)
		CHECK(!e.fichiers[i].present && e.fichiers[i].nom);
	json_t *v = mh_castreg_vue(&e);
	CHECK(v && json_is_null(json_object_get(v, "sourcetable_at")));
	CHECK(json_is_false(json_object_get(v, "editable")));
	CHECK(json_array_size(json_object_get(v, "files")) == 3);
	CHECK(!strcmp(s(json_array_get(json_object_get(v, "files"), 0), "name"), "sourcetable.dat"));
	CHECK(json_is_null(json_object_get(json_array_get(json_object_get(v, "files"), 0), "bytes")));
	/* Défaut du hub : sha512, rien à changer. */
	const json_t *r0 = json_array_get(json_object_get(v, "settings"), 0);
	CHECK(!strcmp(s(r0, "key"), "auth_hash") && !strcmp(s(r0, "variable"), "CASTER_AUTH_HASH"));
	CHECK(!strcmp(s(r0, "current"), "sha512") && !strcmp(s(r0, "recommended"), "sha512"));
	CHECK(!strcmp(s(r0, "source"), "default") && json_is_false(json_object_get(r0, "editable")));
	CHECK(json_array_size(json_object_get(v, "diff")) == 0);
	CHECK(!strcmp(s(json_object_get(v, "current"), "auth_hash"), "sha512"));
	CHECK(json_is_null(json_object_get(json_object_get(v, "current"), "public_host")));
	CHECK(!strcmp(s(json_object_get(v, "recommended"), "auth_hash"), "sha512"));
	/* Ports : même port pour NTRIP et l'administration ; public = CASTER_PORT sans adresse. */
	CHECK(json_array_size(json_object_get(v, "ports")) == 3);
	CHECK(!strcmp(s(port(v, 0), "role"), "ntrip") && json_integer_value(json_object_get(port(v, 0), "port")) == 2101);
	CHECK(json_is_false(json_object_get(port(v, 0), "tls")) && !strcmp(s(port(v, 0), "host"), "caster"));
	CHECK(!strcmp(s(port(v, 1), "role"), "admin") && !strcmp(s(port(v, 1), "setting"), "CASTER_ADM_PORT"));
	CHECK(!strcmp(s(port(v, 2), "role"), "public") && json_is_null(json_object_get(port(v, 2), "host")));
	CHECK(json_integer_value(json_object_get(port(v, 2), "port")) == 2101);
	CHECK(json_is_null(json_object_get(port(v, 2), "tls")) && !strcmp(s(port(v, 2), "setting"), "CASTER_PORT"));
	json_decref(v);

	/* Fichiers écrits : heure de la sourcetable = sa date de modification ; un dossier nommé
	 * comme un fichier ne compte pas. */
	ecrire(dir, "sourcetable.dat", "STR;A;\nENDSOURCETABLE\r\n", 1796385600, 123456789);
	ecrire(dir, "source.auth", "x\n", 1796385000, 0);
	char sous[512];
	snprintf(sous, sizeof sous, "%s/blocklist", dir);
	CHECK(mkdir(sous, 0700) == 0);
	e = (mh_castreg_entree){.caster_host = "caster.local",
				.caster_port = 2101,
				.adm_port = 2102,
				.hashed_auth = false,
				.auth_env = "off",
				.public_host = "rtk.example.org",
				.has_public_port = true,
				.public_port = 443};
	mh_castreg_fichiers(dir, &e);
	CHECK(e.fichiers[0].present && e.fichiers[0].octets == 23 && e.fichiers[0].modifie_ms == 123);
	CHECK(e.fichiers[1].present && !e.fichiers[2].present);
	v = mh_castreg_vue(&e);
	CHECK(v && !strcmp(s(v, "sourcetable_at"), "2026-12-04T12:00:00.123Z"));
	const json_t *f1 = json_array_get(json_object_get(v, "files"), 1);
	CHECK(!strcmp(s(f1, "updated_at"), "2026-12-04T11:50:00.000Z") && json_integer_value(json_object_get(f1, "bytes")) == 2);
	CHECK(json_is_false(json_object_get(json_array_get(json_object_get(v, "files"), 2), "present")));
	/* Mots de passe en clair, fixé par la variable : la différence dit quoi changer. */
	r0 = json_array_get(json_object_get(v, "settings"), 0);
	CHECK(!strcmp(s(r0, "current"), "off") && !strcmp(s(r0, "source"), "env"));
	const json_t *d0 = json_array_get(json_object_get(v, "diff"), 0);
	CHECK(json_array_size(json_object_get(v, "diff")) == 1 && !strcmp(s(d0, "variable"), "CASTER_AUTH_HASH"));
	CHECK(!strcmp(s(d0, "current"), "off") && !strcmp(s(d0, "recommended"), "sha512"));
	CHECK(json_integer_value(json_object_get(port(v, 1), "port")) == 2102);
	CHECK(!strcmp(s(port(v, 1), "setting"), "CASTER_ADM_PORT"));
	CHECK(!strcmp(s(port(v, 2), "host"), "rtk.example.org") && json_integer_value(json_object_get(port(v, 2), "port")) == 443);
	CHECK(!strcmp(s(port(v, 2), "setting"), "HUB_PUBLIC_CASTER_PORT"));
	CHECK(!strcmp(s(json_object_get(v, "current"), "public_host"), "rtk.example.org"));
	json_decref(v);

	/* Dossier absent ou non donné : rien de présent, pas d'erreur. */
	mh_castreg_fichiers("/nonexistent/castreg", &e);
	CHECK(!e.fichiers[0].present && !e.fichiers[1].present);
	mh_castreg_fichiers(nullptr, &e);
	CHECK(!e.fichiers[0].present);

	char p[512];
	snprintf(p, sizeof p, "%s/sourcetable.dat", dir);
	unlink(p);
	snprintf(p, sizeof p, "%s/source.auth", dir);
	unlink(p);
	rmdir(sous);
	rmdir(dir);
	printf("test_castreg : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
