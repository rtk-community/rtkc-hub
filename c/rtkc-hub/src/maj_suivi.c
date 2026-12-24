/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Suivi d'une mise à jour du hub (maj_suivi.h) : lecture et contrôle, sans base ni route. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "maj_suivi.h"
#include "versions_etiquette.h"

#define DUREE_MAX_S 172800.0

static const char *texte(const json_t *o, const char *cle)
{
	const char *s = json_string_value(json_object_get(o, cle));
	return s ? s : "";
}

/* Valeur de `cle` si elle est dans la liste (terminée par nullptr), sinon null. */
static json_t *parmi(const json_t *o, const char *cle, const char *const *liste)
{
	const char *s = texte(o, cle);
	for (; *liste; liste++)
		if (!strcmp(s, *liste))
			return json_string(s);
	return json_null();
}

/* Date UTC écrite par la machine, sinon null. */
static json_t *date(const json_t *o, const char *cle)
{
	const char *s = texte(o, cle), *m = "0000-00-00T00:00:00Z";
	if (strlen(s) != strlen(m))
		return json_null();
	for (size_t i = 0; m[i]; i++)
		if (m[i] == '0' ? s[i] < '0' || s[i] > '9' : s[i] != m[i])
			return json_null();
	return json_string(s);
}

static json_t *secondes(double v)
{
	return v >= 0 && v < DUREE_MAX_S ? json_integer((json_int_t)v) : json_null();
}

/* Nombre, ou -1. */
static double nombre(const json_t *o, const char *cle)
{
	const json_t *v = json_object_get(o, cle);
	return json_is_number(v) ? json_number_value(v) : -1;
}

static bool nom(const char *s, size_t max)
{
	size_t n = strlen(s);
	return n > 0 && n <= max && strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789_-") == n;
}

/* {"backoffice": ["compilation", 5, 12]} : ce qui n'a pas cette forme est laissé de côté. */
static json_t *images(const json_t *suivi)
{
	static const char *const GENRES[] = {"assemblage", "compilation"};
	json_t *r = json_object();
	const char *k;
	json_t *v;
	json_object_foreach(json_object_get(suivi, "images"), k, v) {
		const char *g = json_string_value(json_array_get(v, 0));
		const json_t *a = json_array_get(v, 1), *b = json_array_get(v, 2);
		json_int_t n = json_integer_value(a), sur = json_integer_value(b);
		if (json_array_size(v) == 3 && g && (!strcmp(g, GENRES[0]) || !strcmp(g, GENRES[1])) &&
		    json_is_integer(a) && json_is_integer(b) && n > 0 && n <= sur && sur < 1000 && nom(k, 32))
			json_object_set(r, k, v);
	}
	return r;
}

json_t *mh_maj_vue(const json_t *s, double boot)
{
	static const char *const ETAPES[] = {"copie", "recuperation", "preparation", "construction",
					     "redemarrage", "verification", nullptr};
	static const char *const CASTER[] = {"reste", "remplace", "inconnu", nullptr};
	static const char *const CAUSES[] = {"redemarrage", nullptr};
	static const char *const FINIS[] = {"interrompue", "reussie", "deja_a_jour", "echec", nullptr};
	const json_t *v = json_object_get(s, "v");
	const char *lu = texte(s, "etat"), *etat = nullptr;
	double duree = nombre(s, "duree_s"), silence = -1, immobile = -1;
	if (json_is_integer(v) && json_integer_value(v) == 1) {
		for (int k = 0; FINIS[k]; k++)
			if (!strcmp(lu, FINIS[k]))
				etat = FINIS[k];
		double battement = nombre(s, "battement"), debut = nombre(s, "debut_boot"), avance = nombre(s, "avance");
		if (!strcmp(lu, "en_cours") && battement >= 0 && debut >= 0 && debut <= battement) {
			/* Signe de vie dans le futur : la machine a redémarré depuis. */
			silence = boot - battement;
			etat = silence < -5 ? "interrompue" : silence > MH_MAJ_SILENCE_S ? "sans_nouvelles" : "en_cours";
			silence = silence < 0 ? 0 : silence;
			duree = strcmp(etat, "interrompue") ? boot - debut : -1;
			immobile = avance >= 0 && avance <= boot ? boot - avance : -1;
		}
	}
	if (!etat)
		return json_pack("{s:s}", "etat", "illisible");
	const char *a = texte(s, "action"), *rev = texte(s, "rev");
	size_t nr = strlen(rev);
	bool action = !strcmp(a, "hub-update") || mh_vh_demandee(a);
	bool revision = nr >= 7 && nr <= 40 && strspn(rev, "0123456789abcdef") == nr;
	return json_pack("{s:s, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o, s:o}", "etat", etat,
			 "etape", parmi(s, "etape", ETAPES), "cause", parmi(s, "cause", CAUSES), "debut",
			 date(s, "debut"), "fin", date(s, "fin"), "duree_s", secondes(duree), "duree_precedente_s",
			 secondes(nombre(s, "duree_precedente_s")), "limite_s", secondes(nombre(s, "limite_s")),
			 "action", action ? json_string(a) : json_null(), "rev", revision ? json_string(rev) : json_null(),
			 "caster", parmi(s, "caster", CASTER), "images", images(s), "silence_s", secondes(silence),
			 "sans_avance_s", secondes(immobile));
}

json_t *mh_maj_lire(const char *dossier, double boot)
{
	char chemin[4096], tampon[MH_MAJ_MAX + 1];
	int l = snprintf(chemin, sizeof chemin, "%s/%s", dossier, MH_MAJ_FICHIER);
	if (l < 0 || (size_t)l >= sizeof chemin)
		return mh_maj_vue(nullptr, boot);
	int fd = open(chemin, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return errno == ENOENT ? json_pack("{s:s}", "etat", "aucun") : mh_maj_vue(nullptr, boot);
	struct stat st;
	size_t n = 0;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
		ssize_t r;
		while (n < sizeof tampon && (r = read(fd, tampon + n, sizeof tampon - n)) > 0)
			n += (size_t)r;
	}
	close(fd);
	json_t *s = n > 0 && n <= MH_MAJ_MAX ? json_loadb(tampon, n, JSON_REJECT_DUPLICATES, nullptr) : nullptr;
	json_t *vue = mh_maj_vue(s, boot);
	json_decref(s);
	return vue;
}

json_t *mh_maj_maintenant(void)
{
	const char *d = getenv("HUB_HOST_DIR");
	struct timespec t = {0};
	(void)clock_gettime(CLOCK_BOOTTIME, &t);
	return mh_maj_lire(d && *d ? d : "/var/lib/hub/host", (double)t.tv_sec + (double)t.tv_nsec / 1e9);
}

bool mh_maj_en_cours(void)
{
	json_t *v = mh_maj_maintenant();
	bool oui = !strcmp(texte(v, "etat"), "en_cours");
	json_decref(v);
	return oui;
}
