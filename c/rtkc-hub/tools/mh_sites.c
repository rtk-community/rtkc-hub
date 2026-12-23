/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Réception d'événements d'une origine de confiance. Jamais de réémission.
 * Un répertoire privé par paire site/origine. L'état local prime sur l'amont. */
#include <errno.h>
#include <fcntl.h>
#include <jansson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "mh_amonts_table.h"

/* AVANCE_MAX_S : la date de collecte vient de l'horloge de l'origine, en secondes entières.
 * Une avance d'au plus deux secondes sur l'horloge locale (une pour l'arrondi, une pour l'écart
 * entre deux horloges réglées) est admise. Au-delà, l'événement est refusé. */
enum { MAX_JSON = 2 * FICHIER_MAX, MAX_TTL = 86400, AVANCE_MAX_S = 2 };

static bool identifiant(const char *s)
{
	static const char noms[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
	return s && *s && strlen(s) <= 64 && !s[strspn(s, noms)];
}

static bool egal(json_t *doc, const char *cle, const char *val)
{
	const char *s = json_string_value(json_object_get(doc, cle));
	return s && !strcmp(s, val);
}

/* Réutiliser exactement le classement de la commande de prévisualisation. */
typedef struct {
	const char *nom;
	bool valide;
} verification;

static void verifier(void *arg, size_t numero, mh_amonts_etat etat, const char *nom)
{
	verification *v = arg;
	v->valide = numero == 1 && etat == STR_BASE && !strcmp(nom, v->nom);
}

static bool catalogue(json_t *points, bool delta)
{
	if (!json_is_object(points) || json_object_size(points) > DECISIONS_MAX)
		return false;
	size_t total = sizeof "ENDSOURCETABLE\n" - 1;
	const char *nom;
	json_t *v;
	json_object_foreach(points, nom, v) {
		if (!mh_amonts_nom_fixe(nom))
			return false;
		if (delta && json_is_null(v))
			continue;
		const char *s = json_string_value(v);
		size_t len = json_string_length(v);
		if (!s || len > LIGNE_MAX || strpbrk(s, "\r\n") || len + 1 > FICHIER_MAX - total)
			return false;
		total += len + 1;
		char ligne[LIGNE_MAX + sizeof "\nENDSOURCETABLE\n"];
		memcpy(ligne, s, len);
		memcpy(ligne + len, "\nENDSOURCETABLE\n", sizeof "\nENDSOURCETABLE\n");
		verification ver = {.nom = nom};
		size_t no;
		if (mh_amonts_table(ligne, len + sizeof "\nENDSOURCETABLE\n" - 1, TABLE_STRICTE, 1, verifier, &ver, &no) ||
		    !ver.valide)
			return false;
	}
	return true;
}

static json_t *lire(FILE *f)
{
	char *buf = malloc(MAX_JSON + 1);
	if (!buf)
		return nullptr;
	size_t n = fread(buf, 1, MAX_JSON + 1, f);
	json_t *doc = !ferror(f) && n <= MAX_JSON ? json_loadb(buf, n, JSON_REJECT_DUPLICATES, nullptr) : nullptr;
	free(buf);
	return doc;
}

static json_t *charger(int dir, const char *local, const char *origine)
{
	int fd = openat(dir, "etat.json", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0)
		return errno == ENOENT ? json_pack("{s:s,s:s,s:i,s:i,s:i,s:b,s:{}}", "local", local, "origine", origine,
						    "sequence", 0, "collecte", 0, "manque", 0, "retire", 0, "points") : nullptr;
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size > MAX_JSON) {
		close(fd);
		return nullptr;
	}
	FILE *f = fdopen(fd, "r");
	if (!f) {
		close(fd);
		return nullptr;
	}
	json_t *doc = lire(f);
	int rc = fclose(f);
	json_int_t seq = 0, date = 0, manque = 0;
	int retire;
	if (rc || json_object_size(doc) != 7 || !egal(doc, "local", local) || !egal(doc, "origine", origine) ||
	    json_unpack(doc, "{s:I,s:I,s:I,s:b}", "sequence", &seq, "collecte", &date, "manque", &manque,
			"retire", &retire) || seq < 0 || date < 0 || (manque && manque <= seq) ||
	    (!seq != !date) || (!seq && json_object_size(json_object_get(doc, "points"))) ||
	    !catalogue(json_object_get(doc, "points"), false)) {
		json_decref(doc);
		return nullptr;
	}
	return doc;
}

static bool enregistrer(int dir, json_t *doc)
{
	size_t n = json_dumpb(doc, nullptr, 0, JSON_COMPACT | JSON_SORT_KEYS);
	if (!n || n > MAX_JSON)
		return false;
	char tmp[64];
	int fd = -1;
	for (unsigned i = 0; i < 32; i++) {
		int len = snprintf(tmp, sizeof tmp, ".sites-%ld-%u.tmp", (long)getpid(), i);
		if (len < 0 || (size_t)len >= sizeof tmp)
			return false;
		fd = openat(dir, tmp, O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_CREAT | O_EXCL, 0600);
		if (fd >= 0 || errno != EEXIST)
			break;
	}
	if (fd < 0)
		return false;
	FILE *f = fdopen(fd, "w");
	bool ok = f && !json_dumpf(doc, f, JSON_COMPACT | JSON_SORT_KEYS) && !fflush(f) && !fsync(fd);
	if (f)
		ok = !fclose(f) && ok;
	else
		close(fd);
	if (!ok || renameat(dir, tmp, dir, "etat.json")) {
		(void)unlinkat(dir, tmp, 0);
		return false;
	}
	return !fsync(dir);
}

static bool chiffre(json_t *doc, const char *cle, json_int_t x)
{
	return json_object_set_new(doc, cle, json_integer(x)) == 0;
}

/* 0 appliqué, 1 refus, 2 doublon ou événement ancien, 3 photo nécessaire. */
static int appliquer(json_t *etat, json_t *evt, json_int_t maintenant, long ttl)
{
	json_int_t seq, date;
	const char *type;
	json_t *nouveau;
	if (!evt || !egal(evt, "origine", json_string_value(json_object_get(etat, "origine"))) ||
	    json_object_size(evt) != 5 || json_unpack(evt, "{s:s,s:I,s:I,s:o}", "type", &type, "sequence", &seq,
						"collecte", &date, "points", &nouveau) ||
	    seq <= 0 || date <= 0 || date - maintenant > AVANCE_MAX_S || maintenant - date > ttl)
		return 1;
	bool photo = !strcmp(type, "photo");
	if ((!photo && strcmp(type, "delta")) || !catalogue(nouveau, !photo))
		return 1;
	json_int_t avant = json_integer_value(json_object_get(etat, "sequence"));
	json_int_t ancien = json_integer_value(json_object_get(etat, "collecte"));
	json_int_t manque = json_integer_value(json_object_get(etat, "manque"));
	if (seq <= avant || date < ancien || seq < manque)
		return 2;
	if (!photo && (manque || !avant || seq - avant != 1 || maintenant - ancien > ttl))
		return chiffre(etat, "manque", seq) ? 3 : 1;
	if (photo) {
		if (json_object_set(etat, "points", nouveau))
			return 1;
	} else {
		json_t *points = json_object_get(etat, "points"), *v;
		const char *k;
		json_object_foreach(nouveau, k, v) {
			if (json_is_null(v)) {
				if (json_object_get(points, k) && json_object_del(points, k))
					return 1;
			} else if (json_object_set(points, k, v))
				return 1;
		}
		if (!catalogue(points, false))
			return 1;
	}
	return chiffre(etat, "collecte", date) && chiffre(etat, "sequence", seq) && chiffre(etat, "manque", 0) ? 0 : 1;
}

static int commande(int dir, json_t *doc, const char *action, long ttl, json_t *evt)
{
	if (!strcmp(action, "retirer") || !strcmp(action, "autoriser")) {
		if (json_object_set_new(doc, "retire", json_boolean(!strcmp(action, "retirer"))))
			return 1;
		return enregistrer(dir, doc) ? 0 : 1;
	}
	if (!strcmp(action, "recevoir")) {
		int rc = appliquer(doc, evt, (json_int_t)time(nullptr), ttl);
		if ((rc == 0 || rc == 3) && !enregistrer(dir, doc))
			return 1;
		return rc;
	}
	json_int_t date = json_integer_value(json_object_get(doc, "collecte"));
	json_int_t maintenant = (json_int_t)time(nullptr);
	if (!strcmp(action, "statut")) {
		json_t *etat = json_copy(doc);
		if (!etat)
			return 1;
		bool ok = !json_object_del(etat, "points") && chiffre(etat, "effectif",
				(json_int_t)json_object_size(json_object_get(doc, "points"))) &&
			chiffre(etat, "age", !date || date - maintenant > AVANCE_MAX_S ? -1 :
						maintenant > date ? maintenant - date : 0) &&
			!json_dumpf(etat, stdout, JSON_COMPACT) && putchar('\n') != EOF && !fflush(stdout);
		json_decref(etat);
		return ok ? 0 : 1;
	}
	if (strcmp(action, "table"))
		return 1;
	if (json_is_true(json_object_get(doc, "retire")))
		return 4;
	if (!date || date - maintenant > AVANCE_MAX_S || maintenant - date > ttl ||
	    json_integer_value(json_object_get(doc, "manque")))
		return 3;
	const char *cle;
	json_t *ligne;
	json_object_foreach(json_object_get(doc, "points"), cle, ligne) {
		if (puts(json_string_value(ligne)) == EOF)
			return 1;
	}
	return puts("ENDSOURCETABLE") == EOF || fflush(stdout) ? 1 : 0;
}

int main(int argc, char **argv)
{
	if (argc != 6 || !identifiant(argv[2]) || !identifiant(argv[3]) ||
	    !*argv[4] || argv[4][strspn(argv[4], "0123456789")]) {
		if (fputs("mh-sites DOSSIER SITE ORIGINE DUREE_S recevoir|table|statut|retirer|autoriser\n", stderr) < 0)
			return 1;
		return 1;
	}
	long ttl = strtol(argv[4], nullptr, 10);
	if (ttl < 1 || ttl > MAX_TTL || !strcmp(argv[2], argv[3]))
		return 1;
	int dir = open(argv[1], O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
	if (dir < 0)
		return 1;
	int rc = 1;
	struct stat st;
	json_t *doc = nullptr, *evt = nullptr;
	if (fstat(dir, &st) || (st.st_mode & 077) || st.st_uid != geteuid())
		goto fin;
	/* L'entrée peut arriver lentement. Ne jamais bloquer un retrait en l'attendant. */
	if (!strcmp(argv[5], "recevoir") && !(evt = lire(stdin)))
		goto fin;
	bool lecture = !strcmp(argv[5], "table") || !strcmp(argv[5], "statut");
	if (flock(dir, lecture ? LOCK_SH : LOCK_EX))
		goto fin;
	doc = charger(dir, argv[2], argv[3]);
	if (lecture && flock(dir, LOCK_UN))
		goto fin;
	if (doc)
		rc = commande(dir, doc, argv[5], ttl, evt);
fin:
	json_decref(evt);
	json_decref(doc);
	close(dir);
	return rc;
}
