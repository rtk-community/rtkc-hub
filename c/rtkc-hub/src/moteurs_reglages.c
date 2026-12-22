/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Le fichier courant contient à la fois la demande et sa trace de modération.
 * Le répertoire est privé au Hub en écriture. L'adaptateur le monte en lecture seule. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include "moteurs.h"
#include "moteurs_controle.h"
#include "mh_common.h"

#define SCHEMA "rtkc.vbsplus.desired/1"
#define LIMIT (128 * 1024)
#define MAX_REV 2147483647

static const struct {
	const char *key, *type;
	int def, min, max;
} fields[] = {
	{"enabled", "boolean", 0, 0, 1},
	{"mode", "enum", 0, 0, 3},
	{"radius_m", "integer", 300, 1, 1000},
	{"margin_m", "integer", 300, 1, 1000},
	{"gga_timeout_s", "integer", 60, 1, 600},
	{"witness_hold_s", "integer", 60, 0, 3600},
	{"excluded_bases", "identifiers", 0, 0, 128},
	{"witnesses", "identifiers", 0, 0, 128},
};
static const char *const modes[] = {"simple", "cluster", "reserve", "hybrid"};
#define NF (sizeof fields / sizeof *fields)

static json_t *initial(size_t i)
{
	if (!strcmp(fields[i].type, "boolean"))
		return json_boolean(fields[i].def);
	if (!strcmp(fields[i].type, "enum"))
		return json_string(modes[fields[i].def]);
	if (!strcmp(fields[i].type, "identifiers"))
		return json_array();
	return json_integer(fields[i].def);
}

json_t *mh_engine_schema(void)
{
	json_t *a = json_array();
	for (size_t i = 0; i < NF; ++i) {
		json_t *f = json_pack("{s:s,s:s,s:o,s:i,s:i,s:[ss],s:s}",
			"key", fields[i].key, "type", fields[i].type, "default", initial(i),
			"min", fields[i].min, "max", fields[i].max, "roles", "admin", "operator", "apply", "restart");
		if (!strcmp(fields[i].type, "enum")) {
			json_t *choices = json_array();
			for (size_t j = 0; j < sizeof modes / sizeof *modes; ++j)
				json_array_append_new(choices, json_string(modes[j]));
			json_object_set_new(f, "choices", choices);
		}
		json_array_append_new(a, f);
	}
	return a;
}

json_t *mh_engine_defaults(void)
{
	json_t *v = json_pack("{s:i}", "revision", 0);
	for (size_t i = 0; i < NF; ++i)
		json_object_set_new(v, fields[i].key, initial(i));
	return v;
}

static bool ids(const json_t *a, int limit)
{
	if (!json_is_array(a) || json_array_size(a) > (size_t)limit)
		return false;
	size_t i;
	json_t *item;
	json_array_foreach(a, i, item) {
		const char *s = json_string_value(item);
		size_t len = json_string_length(item);
		if (!s || len < 1 || len > 64 ||
		    strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != len)
			return false;
		for (size_t j = 0; j < i; ++j)
			if (json_equal(item, json_array_get(a, j)))
				return false;
	}
	return true;
}

bool mh_engine_valid(const json_t *v)
{
	json_t *revision = json_object_get(v, "revision");
	if (json_object_size(v) != NF + 1 || !json_is_integer(revision) ||
	    json_integer_value(revision) < 0 || json_integer_value(revision) > MAX_REV)
		return false;
	for (size_t i = 0; i < NF; ++i) {
		const json_t *f = json_object_get(v, fields[i].key);
		if (!strcmp(fields[i].type, "boolean")) {
			if (!json_is_boolean(f))
				return false;
		} else if (!strcmp(fields[i].type, "enum")) {
			const char *s = json_string_value(f);
			bool found = false;
			if (!s || strlen(s) != json_string_length(f))
				return false;
			for (size_t j = 0; j < sizeof modes / sizeof *modes; ++j)
				if (!strcmp(s, modes[j]))
					found = true;
			if (!found)
				return false;
		} else if (!strcmp(fields[i].type, "identifiers")) {
			if (!ids(f, fields[i].max))
				return false;
		} else if (!json_is_integer(f) || json_integer_value(f) < fields[i].min ||
			   json_integer_value(f) > fields[i].max) {
			return false;
		}
	}
	return json_integer_value(json_object_get(v, "margin_m")) >= json_integer_value(json_object_get(v, "radius_m"));
}

/* Pas de chemin venant de la requête. Pas d'accès bloquant à un tube ou à un périphérique. */
static int directory(const char *path, const char **name)
{
	const char *p = strrchr(path, '/');
	if (!p || *path != '/' || p == path || !p[1] || !strcmp(p+1, ".") || !strcmp(p+1, "..") || strlen(p+1) > 160)
		return -1;
	char *dir = strndup(path, (size_t)(p - path));
	if (!dir)
		return -1;
	int fd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	free(dir);
	*name = p + 1;
	return fd;
}

#define RECOMMEND "rtkc.engines.recommendations/1"

static json_t *initial_choices(void)
{
	return json_pack("{s:i,s:{s:s,s:n,s:n,s:n}}", "recommendation_revision", 0, "recommendations",
			 "rtk_near", "near", "rtk_network", "ppp_ssr", "base_control");
}

static bool known_choices(json_t *v)
{
	const char *const groups[] = {"rtk_near", "rtk_network", "ppp_ssr", "base_control"};
	json_t *rev = json_object_get(v, "recommendation_revision"), *choices = json_object_get(v, "recommendations");
	if (json_object_size(v) != 2 || !json_is_integer(rev) || json_integer_value(rev) < 0 ||
	    json_integer_value(rev) > MAX_REV || json_object_size(choices) != sizeof groups / sizeof *groups)
		return false;
	for (size_t i = 0; i < sizeof groups / sizeof *groups; ++i) {
		const json_t *choice = json_object_get(choices, groups[i]);
		if (!json_is_null(choice) &&
		    (!json_is_string(choice) || !mh_engine_match(groups[i], json_string_value(choice))))
			return false;
	}
	return true;
}

static json_t *current(int dir, const char *name, bool choices)
{
	int fd = openat(dir, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return errno == ENOENT ? (choices ? initial_choices() : mh_engine_defaults()) : nullptr;
	struct stat st;
	json_t *doc = nullptr;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 && !(st.st_mode & 0037) &&
	    st.st_size > 0 && st.st_size <= LIMIT) {
		size_t n = (size_t)st.st_size;
		char *buf = malloc(n + 1);
		if (buf && read(fd, buf, n + 1) == st.st_size)
			doc = json_loadb(buf, n, JSON_REJECT_DUPLICATES, nullptr);
		free(buf);
	}
	close(fd);
	const char *schema = json_string_value(json_object_get(doc, "schema"));
	json_t *v = json_object_get(doc, "after");
	json_t *val = nullptr;
	json_t *before = json_object_get(doc, "before");
	const char *rev = choices ? "recommendation_revision" : "revision";
	if (schema && !strcmp(schema, choices ? RECOMMEND : SCHEMA) &&
	    (choices ? known_choices(v) && known_choices(before) : mh_engine_valid(v) && mh_engine_valid(before)) &&
	    json_integer_value(json_object_get(v, rev)) == json_integer_value(json_object_get(before, rev)) + 1 &&
	    json_integer_value(json_object_get(doc, "actor_id")) > 0 &&
	    json_integer_value(json_object_get(doc, "epoch")) > 0 &&
	    (choices || !json_is_true(json_object_get(v, "enabled")) ||
	     json_is_true(json_object_get(before, "enabled")) || json_is_true(json_object_get(doc, "confirmed"))))
		val = json_incref(v);
	json_decref(doc);
	return val;
}

json_t *mh_engine_load(const char *path)
{
	if (!path || !*path)
		return mh_engine_defaults();
	const char *name;
	int fd = directory(path, &name);
	if (fd < 0)
		return nullptr;
	json_t *value = current(fd, name, false);
	close(fd);
	return value;
}

/* Sous le verrou du répertoire, ne jamais réutiliser un temporaire d'un
 * processus interrompu, même si le conteneur reprend le même numéro. */
static int temporary(int dir, const char *name, char tmp[256])
{
	for (unsigned i = 0; i < 1024; ++i) {
		snprintf(tmp, 256, ".%s.%ld.%u.tmp", name, (long)getpid(), i);
		int fd = openat(dir, tmp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, 0600);
		if (fd >= 0 || errno != EEXIST)
			return fd;
	}
	return -1;
}

static bool identical(int dir, const char *dest, const char *data, size_t size)
{
	int fd = openat(dir, dest, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return false;
	struct stat prev;
	char *old = malloc(size);
	bool ok = old && !fstat(fd, &prev) && S_ISREG(prev.st_mode) && !(prev.st_mode & 0077) &&
		  prev.st_size == (off_t)size && read(fd, old, size) == (ssize_t)size && !memcmp(data, old, size);
	close(fd);
	free(old);
	return ok;
}

/* La première publication est la révision 1. On archive la publication précédente
 * avant de basculer le nom courant. Après interruption, une copie identique est admise. */
static bool archive(int dir, const char *name, json_int_t revision)
{
	if (!revision)
		return true;
	char dest[224];
	snprintf(dest, sizeof dest, "%s.audit.%" JSON_INTEGER_FORMAT, name, revision);
	int src = openat(dir, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
	if (src < 0)
		return false;
	struct stat st;
	bool ok = !fstat(src, &st) && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= LIMIT;
	char *data = ok ? malloc((size_t)st.st_size) : nullptr;
	ok = data && read(src, data, (size_t)st.st_size) == st.st_size;
	close(src);
	if (ok) {
		char tmp[256];
		int fd = temporary(dir, dest, tmp);
		ok = fd >= 0;
		if (ok) {
			ok = write(fd, data, (size_t)st.st_size) == st.st_size && !fsync(fd);
			if (close(fd))
				ok = false;
			/* Le nom définitif apparaît en une opération, sans écrasement.
			 * Une coupure avant linkat ne laisse qu'un temporaire privé. */
			if (ok && linkat(dir, tmp, dir, dest, 0))
				ok = errno == EEXIST && identical(dir, dest, data, (size_t)st.st_size);
			if (unlinkat(dir, tmp, 0))
				ok = false;
		}
	}
	free(data);
	return ok && !fsync(dir);
}

static bool publish(int dir, const char *name, const json_t *record)
{
	char tmp[256];
	int fd = temporary(dir, name, tmp);
	if (fd < 0)
		return false;
	bool ok = !json_dumpfd(record, fd, JSON_COMPACT | JSON_SORT_KEYS) && !fchmod(fd, 0640) && !fsync(fd);
	if (close(fd) || !ok || renameat(dir, tmp, dir, name)) {
		unlinkat(dir, tmp, 0);
		return false;
	}
	return fsync(dir) == 0;
}

int mh_engine_save(const char *path, json_t *body, int64_t actor, int64_t now, json_t **answer)
{
	*answer = nullptr;
	if (!path || !*path || actor < 1 || now < 1)
		return 503;
	const char *name;
	int dir = directory(path, &name);
	if (dir < 0)
		return 503;
	int rc = 503;
	json_t *before = nullptr, *after = nullptr, *record = nullptr, *control = nullptr;
	if (flock(dir, LOCK_EX | LOCK_NB)) {
		rc = 409;
		goto done;
	}
	before = current(dir, name, false);
	if (!before)
		goto done;
	json_t *confirm = json_object_get(body, "confirm_unvalidated");
	json_t *override = json_object_get(body, "override_budget");
	after = json_copy(body);
	if (override)
		json_object_del(after, "override_budget");
	if (confirm)
		json_object_del(after, "confirm_unvalidated");
	if ((confirm && !json_is_boolean(confirm)) || (override && !json_is_boolean(override)) || !mh_engine_valid(after)) {
		rc = 400;
		goto done;
	}
	json_int_t rev = json_integer_value(json_object_get(before, "revision"));
	if (rev >= MAX_REV || json_integer_value(json_object_get(after, "revision")) != rev) {
		rc = 409;
		goto done;
	}
	if (json_is_true(json_object_get(after, "enabled")) && !json_is_true(json_object_get(before, "enabled"))
	    && !json_is_true(confirm)) {
		rc = 422;
		goto done;
	}
	bool enabling = json_is_true(json_object_get(after, "enabled")) && !json_is_true(json_object_get(before, "enabled"));
	if (enabling) {
		mh_engine_inputs inputs = {.desired = before};
		json_t *contract = mh_engines(&inputs);
		if (!contract)
			goto done;
		control = mh_engine_control(contract, "vbs-plus", json_is_true(override));
		json_decref(contract);
		if (!control)
			goto done;
		if (!json_is_true(json_object_get(control, "allowed"))) {
			const char *why = json_array_size(json_object_get(control, "conflicts")) ?
				"resource_conflict" : "budget_refused";
			*answer = json_pack("{s:s,s:s,s:O}", "code", why, "error", why, "control", control);
			rc = 409;
			goto done;
		}
	}
	if (!json_equal(before, after)) {
		if (json_object_set_new(after, "revision", json_integer(rev + 1)))
			goto done;
		record = json_pack("{s:s,s:I,s:I,s:O,s:O,s:b}", "schema", SCHEMA, "actor_id", (json_int_t)actor,
			"epoch", (json_int_t)now, "before", before, "after", after, "confirmed", json_is_true(confirm));
		bool overridden = json_is_true(json_object_get(json_object_get(control, "budget"), "overridden"));
		if (!record || json_object_set_new(record, "budget_override", json_boolean(overridden)) ||
		    json_object_set(record, "control", control ? control : json_null()) ||
		    !archive(dir, name, rev) || !publish(dir, name, record))
			goto done;
	}
	*answer = json_incref(after);
	rc = 200;
done:
	json_decref(control);
	json_decref(record);
	json_decref(before);
	json_decref(after);
	close(dir);
	return rc;
}

json_t *mh_engine_preferences(const char *path)
{
	if (!path || !*path)
		return initial_choices();
	const char *base;
	int dir = directory(path, &base);
	if (dir < 0)
		return nullptr;
	char name[192];
	snprintf(name, sizeof name, "%s.recommendations", base);
	json_t *v = current(dir, name, true);
	close(dir);
	return v;
}

/* Même verrou de répertoire pour l'activation et la recommandation.
 * Conseiller ne crée pas de service et ne modifie pas le choix d'un client. */
int mh_engine_recommend(const char *path, json_t *body, int64_t actor, int64_t now, json_t **answer)
{
	*answer = nullptr;
	if (!path || !*path || actor < 1 || now < 1)
		return 503;
	const char *base;
	int dir = directory(path, &base);
	if (dir < 0)
		return 503;
	char name[192];
	snprintf(name, sizeof name, "%s.recommendations", base);
	int rc = 503;
	json_t *before = nullptr, *after = nullptr, *record = nullptr, *settings = nullptr;
	if (flock(dir, LOCK_EX | LOCK_NB)) {
		rc = 409;
		goto done;
	}
	before = current(dir, name, true);
	settings = current(dir, base, false);
	if (!before || !settings)
		goto done;
	const char *usage = json_string_value(json_object_get(body, "usage"));
	json_t *id = json_object_get(body, "id"), *revision = json_object_get(body, "revision");
	if (json_object_size(body) != 3 || !usage || !id || !json_is_integer(revision) ||
	    !json_object_get(json_object_get(before, "recommendations"), usage)) {
		rc = 400;
		goto done;
	}
	json_int_t rev = json_integer_value(json_object_get(before, "recommendation_revision"));
	if (rev >= MAX_REV || json_integer_value(revision) != rev) {
		rc = 409;
		goto done;
	}
	if (!json_is_null(id)) {
		mh_engine_inputs inputs = {.desired=settings};
		json_t *contract = mh_engines(&inputs);
		json_t *e = mh_engine_get(contract, json_string_value(id));
		bool ok = e && mh_engine_match(usage, json_string_value(id)) &&
			(json_is_true(json_object_get(e,"enabled")) || json_is_true(json_object_get(e,"default_enabled")));
		json_decref(contract);
		if (!ok) {
			rc = 400;
			goto done;
		}
	}
	after = json_deep_copy(before);
	if (!after || json_object_set(json_object_get(after,"recommendations"),usage,id))
		goto done;
	if (!json_equal(before,after)) {
		if (json_object_set_new(after,"recommendation_revision",json_integer(rev + 1)))
			goto done;
		record = json_pack("{s:s,s:I,s:I,s:O,s:O}", "schema", RECOMMEND, "actor_id", (json_int_t)actor,
			"epoch", (json_int_t)now, "before", before, "after", after);
		if (!record || !archive(dir, name, rev) || !publish(dir, name, record))
			goto done;
	}
	*answer = json_incref(after);
	rc = 200;
done:
	json_decref(record);
	json_decref(before);
	json_decref(after);
	json_decref(settings);
	close(dir);
	return rc;
}
