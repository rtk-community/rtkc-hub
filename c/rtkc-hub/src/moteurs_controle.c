/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Préparation de l'activation d'un moteur : aucun démarrage, aucune écriture. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include "moteurs_controle.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sched.h>
#include <stdlib.h>
#include <unistd.h>
#include "mh_common.h"

#define GET(o, k) json_object_get((o), (k))
enum { MAX_ENGINES = 64, MAX_RESOURCES = 64, MIB = 1024 * 1024 };

static uint64_t minimum(uint64_t a, uint64_t b)
{
	return a < b ? a : b;
}

NODISCARD static bool decimal(const char **cursor, uint64_t *value)
{
	const char *p = *cursor;
	uint64_t n = 0;
	for (; *p >= '0' && *p <= '9'; ++p) {
		if (p - *cursor >= 20 || ckd_mul(&n, n, 10) || ckd_add(&n, n, *p - '0'))
			return false;
	}
	if (p == *cursor || !n)
		return false;
	*cursor = p;
	*value = n;
	return true;
}

static uint64_t cpu_limit(uint64_t current, const char *cpu)
{
	bool unlimited = strncmp(cpu, "max ", 4) == 0;
	uint64_t quota = 0, period;
	if (unlimited)
		cpu += 4;
	else if (!decimal(&cpu, &quota) || *cpu++ != ' ')
		return 0;
	if (!decimal(&cpu, &period) || *cpu || period < 1000 || period > 1000000)
		return 0;
	if (unlimited)
		return current;
	uint64_t milli;
	if (ckd_mul(&milli, quota, 1000))
		return 0;
	return minimum(current, milli / period);
}

mh_engine_limits mh_engine_cap(mh_engine_limits current, const char *memory_max, const char *cpu_max)
{
	if (memory_max && strcmp(memory_max, "max")) {
		uint64_t bytes;
		if (decimal(&memory_max, &bytes) && !*memory_max)
			current.memory_mib = minimum(current.memory_mib, bytes / MIB);
		else
			current.memory_mib = 0;
	}
	if (cpu_max)
		current.cpu_milli = cpu_limit(current.cpu_milli, cpu_max);
	return current;
}

/* Ces pseudo-fichiers n'ont pas de taille déclarée. Refuser toute lecture
 * tronquée. Distinguer une limite absente d'une limite illisible. */
NODISCARD static int read_text(int dir, const char *name, char *out, size_t size)
{
	int fd = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0)
		return errno;
	size_t pos = 0;
	int result = EINVAL;
	while (pos < size) {
		ssize_t n = read(fd, out + pos, size - pos);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			break;
		if (!n) {
			if (pos && !memchr(out, '\0', pos)) {
				if (out[pos - 1] == '\n')
					pos--;
				out[pos] = '\0';
				result = 0;
			}
			break;
		}
		if (ckd_add(&pos, pos, (size_t)n))
			break;
	}
	close(fd);
	return result;
}

/* Le plafond s'applique à chaque étage visible de la hiérarchie. Dans un
 * conteneur, la racine du montage peut elle-même imposer des limites. */
static mh_engine_limits cgroup_limits(mh_engine_limits current)
{
	const mh_engine_limits unknown = {0};
	char membership[PATH_MAX + 32];
	int rc = read_text(AT_FDCWD, "/proc/self/cgroup", membership, sizeof membership);
	if (rc)
		return rc == ENOENT ? current : unknown;
	char *save = nullptr, *line = strtok_r(membership, "\n", &save);
	while (line && strncmp(line, "0::/", 4))
		line = strtok_r(nullptr, "\n", &save);
	if (!line)
		return unknown; /* Une hiérarchie v1 ne renseigne pas les limites v2. */
	const int flags = O_DIRECTORY | O_RDONLY | O_NOFOLLOW | O_CLOEXEC;
	int dir = open("/sys/fs/cgroup", flags);
	char *path = line + 4;
	for (unsigned int depth = 0; dir >= 0; ++depth) {
		char mem[64] = "", cpu[64] = "";
		int m = read_text(dir, "memory.max", mem, sizeof mem);
		int c = read_text(dir, "cpu.max", cpu, sizeof cpu);
		current = mh_engine_cap(current, m == ENOENT ? nullptr : m ? "" : mem,
				       c == ENOENT ? nullptr : c ? "" : cpu);
		char *part = strtok_r(path, "/", &save);
		path = nullptr;
		if (!part) {
			close(dir);
			return current;
		}
		if (!strcmp(part, ".") || !strcmp(part, "..") || depth >= 64) {
			close(dir);
			return unknown;
		}
		int child = openat(dir, part, flags);
		close(dir);
		dir = child;
	}
	return unknown;
}

static uint64_t lower_only(uint64_t current, const char *key)
{
	const char *s = getenv(key);
	uint64_t value;
	return s && decimal(&s, &value) && !*s ? minimum(current, value) : current;
}

static mh_engine_limits machine(void)
{
	mh_engine_limits limits = {0};
	long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
	uint64_t bytes;
	if (pages > 0 && size > 0 && !ckd_mul(&bytes, pages, size))
		limits.memory_mib = bytes / MIB;
	/* L'affinité tient compte de cpuset.cpus.effective, y compris si
	 * sysconf énumère tous les processeurs de l'hôte. */
	long online = sysconf(_SC_NPROCESSORS_ONLN);
	cpu_set_t cpus;
	if (online > 0 && sched_getaffinity(0, sizeof cpus, &cpus) == 0) {
		int count = CPU_COUNT(&cpus);
		if (count > 0)
			limits.cpu_milli = minimum((uint64_t)online, (uint64_t)count) * 1000;
	}
	limits = cgroup_limits(limits);
	limits.memory_mib = lower_only(limits.memory_mib, "MH_ENGINE_MEMORY_MIB");
	limits.cpu_milli = lower_only(limits.cpu_milli, "MH_ENGINE_CPU_MILLI");
	return limits;
}

typedef struct {
	json_t *engine;
	const char *id;
	bool selected; /* inclus dans le réglage visé */
	bool active;   /* ou encore en cours d'exécution */
} entry;

typedef struct {
	uint64_t total, limit;
	bool incomplete;
} resource;

NODISCARD static bool add_cost(resource *r, json_t *value)
{
	if (!value || json_is_null(value)) {
		r->incomplete = true;
		return true;
	}
	if (!json_is_integer(value))
		return false;
	json_int_t cost = json_integer_value(value);
	return cost >= 0 && cost <= INT32_MAX && !ckd_add(&r->total, r->total, cost);
}

NODISCARD static bool name_valid(json_t *value, bool path)
{
	const char *s = json_string_value(value);
	size_t n = json_string_length(value);
	if (!s || !n || n > (path ? PATH_MAX - 1 : 128) || strlen(s) != n)
		return false;
	if (path) {
		/* Les fichiers sont déclarés sous un nom canonique commun. */
		if (*s == '/')
			s++;
		for (;;) {
			size_t len = strcspn(s, "/");
			if (!len || len > NAME_MAX || (len == 1 && s[0] == '.') ||
			    (len == 2 && s[0] == '.' && s[1] == '.'))
				return false;
			if (!s[len])
				return true;
			s += len + 1;
		}
	}
	return strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-+") == n;
}

enum list_kind { MOUNT, PORT, FILE_NAME, DEPENDENCY };
static const char *const fields[] = {"mountpoints", "ports", "writes", "requires"};
static const char *const kinds[] = {"mountpoint", "port", "file", "dependency"};

NODISCARD static bool valid_lists(const json_t *engine)
{
	for (size_t field = 0; field <= DEPENDENCY; field++) {
		json_t *array = GET(engine, fields[field]);
		if (!json_is_array(array) || json_array_size(array) > MAX_RESOURCES)
			return false;
		size_t i;
		json_t *v;
		json_array_foreach(array, i, v) {
			if (field == PORT) {
				if (!json_is_integer(v) || json_integer_value(v) < 1 || json_integer_value(v) > 65535)
					return false;
			} else if (!name_valid(v, field == FILE_NAME))
				return false;
			for (size_t j = 0; j < i; ++j)
				if (json_equal(v, json_array_get(array, j)))
					return false;
		}
	}
	return true;
}

NODISCARD static bool entries(json_t *list, const char *target, entry *all)
{
	bool found = !target;
	size_t i;
	json_t *e;
	json_array_foreach(list, i, e) {
		if (!name_valid(GET(e, "id"), false) || !json_is_boolean(GET(e, "connected")))
			return false;
		const char *id = json_string_value(GET(e, "id"));
		for (size_t j = 0; j < i; ++j)
			if (!strcmp(all[j].id, id))
				return false;
		all[i] = (entry){.engine = e, .id = id};
		if (!json_is_true(GET(e, "connected")))
			continue;
		json_t *enabled = GET(e, "enabled");
		if ((!json_is_boolean(enabled) && !json_is_null(enabled)) || !valid_lists(e))
			return false;
		bool requested = target && !strcmp(id, target);
		found = found || requested;
		all[i].selected = requested || json_is_true(enabled) ||
				  (json_is_null(enabled) && json_is_true(GET(e, "default_enabled")));
		const char *state = json_string_value(GET(e, "state"));
		all[i].active = all[i].selected || (state && (!strcmp(state, "serving") || !strcmp(state, "recovering")));
	}
	return found;
}

NODISCARD static bool conflict(json_t *out, const char *kind, const char *engine, const char *other, json_t *value)
{
	return json_array_append_new(out, json_pack("{s:s,s:s,s:s,s:O}", "kind", kind, "engine", engine,
						   "other", other, "resource", value)) == 0;
}

NODISCARD static bool dependencies(json_t *out, const entry *e, const entry *all, size_t count)
{
	size_t i;
	json_t *v;
	json_array_foreach(GET(e->engine, "requires"), i, v) {
		const char *required = json_string_value(v);
		size_t j = 0;
		/* Un arrêt demandé consomme encore des ressources mais ne peut
		 * plus satisfaire une dépendance pour la prochaine activation. */
		while (j < count && (&all[j] == e || !all[j].selected || strcmp(all[j].id, required)))
			j++;
		if (j == count && !conflict(out, "dependency", e->id, required, v))
			return false;
	}
	return true;
}

NODISCARD static bool collisions(json_t *out, const entry *a, const entry *b)
{
	for (size_t field = 0; field < DEPENDENCY; field++) {
		json_t *left = GET(a->engine, fields[field]), *right = GET(b->engine, fields[field]);
		size_t i, j;
		json_t *v, *w;
		json_array_foreach(left, i, v) {
			json_array_foreach(right, j, w) {
				if (json_equal(v, w) && !conflict(out, kinds[field], a->id, b->id, v))
					return false;
			}
		}
	}
	return true;
}

/* Deux produits entiers pour que 70 % et 90 % exactement ne dépassent
 * jamais le seuil. Bornes : 64 * INT32_MAX par cumul, 2^44 par capacité. */
static bool above(resource r, unsigned int tenths)
{
	return r.limit && 10 * r.total > tenths * r.limit;
}

NODISCARD static bool set_resource(json_t *budget, resource r, const char *cost, const char *limit, const char *percent)
{
	return !json_object_set_new(budget, cost, r.incomplete ? json_null() : json_integer((json_int_t)r.total)) &&
	       !json_object_set_new(budget, limit, r.limit ? json_integer((json_int_t)r.limit) : json_null()) &&
	       !json_object_set_new(budget, percent, r.limit && !r.incomplete
					? json_real(100.0 * (double)r.total / (double)r.limit) : json_null());
}

json_t *mh_engine_assess(const json_t *contract, const char *enable_id, bool override_budget, mh_engine_limits limits)
{
	json_t *list = GET(contract, "engines");
	size_t count = json_array_size(list);
	entry all[MAX_ENGINES];
	if (!json_is_array(list) || count > MAX_ENGINES || !entries(list, enable_id, all))
		return nullptr;
	resource mem = {.limit = limits.memory_mib <= UINT64_MAX / MIB ? limits.memory_mib : 0};
	resource cpu = {.limit = limits.cpu_milli <= INT32_MAX ? limits.cpu_milli : 0};
	json_t *conflicts = json_array(), *budget = json_object();
	if (!conflicts || !budget)
		goto fail;
	bool estimated = false;
	for (size_t i = 0; i < count; ++i) {
		if (!all[i].active)
			continue;
		json_t *r = GET(all[i].engine, "resources");
		if ((r && !json_is_null(r) && !json_is_object(r)) ||
		    !add_cost(&mem, GET(r, "memory_mib")) || !add_cost(&cpu, GET(r, "cpu_milli")))
			goto fail;
		/* Il faut une déclaration explicite pour parler de mesure. */
		estimated = estimated || !json_is_false(GET(r, "estimated"));
		if (all[i].selected && !dependencies(conflicts, &all[i], all, count))
			goto fail;
		for (size_t j = 0; j < i; j++) {
			if (all[j].active && !collisions(conflicts, &all[i], &all[j]))
				goto fail;
		}
	}
	bool clear = json_array_size(conflicts) == 0;
	bool incomplete = mem.incomplete || cpu.incomplete || !mem.limit || !cpu.limit;
	bool refused = above(mem, 9) || above(cpu, 9);
	bool overridden = refused && clear && override_budget && enable_id;
	bool warning = above(mem, 7) || above(cpu, 7);
	const char *status = refused ? "refused" : incomplete ? "unknown" : warning ? "warning" : "ok";
	if (!set_resource(budget, mem, "memory_mib", "memory_limit_mib", "memory_percent") ||
	    !set_resource(budget, cpu, "cpu_milli", "cpu_limit_milli", "cpu_percent") ||
	    /* Le catalogue chiffre le besoin. La capacité observée est celle du
	     * processus de contrôle, pas nécessairement celle de chaque moteur. */
	    json_object_set_new(budget, "capacity_source", json_string("backoffice")) ||
	    json_object_set_new(budget, "cost_source", json_string("catalog")) ||
	    json_object_set_new(budget, "engine_capacity", json_null()) ||
	    json_object_set_new(budget, "estimated", json_boolean(estimated)) ||
	    json_object_set_new(budget, "status", json_string(status)) ||
	    json_object_set_new(budget, "overridden", json_boolean(overridden)))
		goto fail;
	return json_pack("{s:b,s:o,s:o}", "allowed", clear && (!refused || overridden),
			 "conflicts", conflicts, "budget", budget);
fail:
	json_decref(conflicts);
	json_decref(budget);
	return nullptr;
}

json_t *mh_engine_control(const json_t *contract, const char *enable_id, bool override_budget)
{
	return mh_engine_assess(contract, enable_id, override_budget, machine());
}
