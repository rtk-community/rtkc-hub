/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Veille du hub par la machine (veille.h) : lecture et contrôle, sans base ni route. */
#include "veille.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static json_t *vue(const char *etat, json_t *canaux, json_t *ok, json_t *at)
{
	return json_pack("{s:s, s:o, s:o, s:o}", "etat", etat, "canaux", canaux, "envoi_ok", ok, "envoi_at", at);
}

static json_t *vide(const char *etat)
{
	return vue(etat, json_array(), json_null(), json_null());
}

json_t *mh_veille_vue(const json_t *r, int64_t now)
{
	static const char *const CANAUX[] = {"webhook", "telegram", "email"};
	const json_t *v = json_object_get(r, "v"), *at = json_object_get(r, "at"), *c = json_object_get(r, "canaux");
	const json_t *ok = json_object_get(r, "envoi_ok"), *quand = json_object_get(r, "envoi_at");
	if (!json_is_integer(v) || json_integer_value(v) != 1 || !json_is_integer(at) || !json_is_array(c))
		return vide("illisible");
	json_int_t t = json_integer_value(at);
	/* Horloge reculée depuis : le relevé ne prouve plus rien. */
	if (t < now - MH_VEILLE_SILENCE_S || t > now + MH_VEILLE_SILENCE_S)
		return vide("muette");
	json_t *canaux = json_array();
	for (size_t k = 0; k < sizeof CANAUX / sizeof CANAUX[0]; k++)
		for (size_t i = 0; i < json_array_size(c); i++) {
			const char *n = json_string_value(json_array_get(c, i));
			if (n && !strcmp(n, CANAUX[k])) {
				json_array_append_new(canaux, json_string(CANAUX[k]));
				break;
			}
		}
	json_int_t e = json_is_boolean(ok) && json_is_integer(quand) ? json_integer_value(quand) : 0;
	bool envoi = e > 0 && e <= now + MH_VEILLE_SILENCE_S;
	return vue(json_array_size(canaux) ? "active" : "eteinte", canaux, envoi ? json_boolean(json_is_true(ok)) : json_null(),
		   envoi ? json_integer(e) : json_null());
}

json_t *mh_veille_lire(const char *dossier, int64_t now)
{
	char chemin[4096], tampon[MH_VEILLE_MAX + 1];
	int l = snprintf(chemin, sizeof chemin, "%s/%s", dossier, MH_VEILLE_FICHIER);
	if (l < 0 || (size_t)l >= sizeof chemin)
		return vide("illisible");
	int fd = open(chemin, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return vide(errno == ENOENT ? "absente" : "illisible");
	struct stat st;
	size_t n = 0;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
		ssize_t r;
		while (n < sizeof tampon && (r = read(fd, tampon + n, sizeof tampon - n)) > 0)
			n += (size_t)r;
	}
	close(fd);
	json_t *r = n > 0 && n <= MH_VEILLE_MAX ? json_loadb(tampon, n, JSON_REJECT_DUPLICATES, nullptr) : nullptr;
	json_t *x = mh_veille_vue(r, now);
	json_decref(r);
	return x;
}
