/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Lecture des observations locales. Aucun accès réseau, aucun réglage.
 * Les objets publiés ne traversent la frontière qu'après contrôle exhaustif
 * des clés, des valeurs et des relations entre compteurs. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "vbs_plus_read.h"
#include "mh_common.h"

typedef struct {
	double now;
	int tile;
	int64_t from, to;
} query;

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define GET(o, k) json_object_get((o), (k))
#define NUM(o, k) json_integer_value(GET((o), (k)))
#define EQ(o, k, v) same(GET((o), (k)), (v))

static const size_t limits[MH_VP_SOURCES] = {
	[MH_VP_DIRECT] = 4096,
	[MH_VP_WORKERS] = 4096,
	[MH_VP_CELLS] = MH_VP_JSON_MAX,
	[MH_VP_EVENTS] = MH_VP_LOG_MAX,
	[MH_VP_WITNESS] = 128 * 1024,
	[MH_VP_VIGIE] = MH_VP_JSON_MAX,
};

NODISCARD static bool valid_query(query q)
{
	return isfinite(q.now) && q.now > 0 && q.tile >= -1 && q.tile < MH_VP_TILES &&
	       q.from >= 0 && q.to >= 0 && (!q.to || q.from <= q.to);
}

NODISCARD static bool same(const json_t *value, const char *s)
{
	return json_is_string(value) && strcmp(json_string_value(value), s) == 0;
}

NODISCARD static bool number(const json_t *value, double low, double high)
{
	if (!json_is_number(value))
		return false;
	double x = json_number_value(value);
	return isfinite(x) && x >= low && x <= high;
}

NODISCARD static bool integer(const json_t *value, json_int_t low, json_int_t high)
{
	return json_is_integer(value) && json_integer_value(value) >= low && json_integer_value(value) <= high;
}

NODISCARD static bool identifier(const json_t *value)
{
	if (!json_is_string(value) || !json_string_length(value) || json_string_length(value) > 64)
		return false;
	const char *s = json_string_value(value);
	return strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") ==
	       json_string_length(value);
}

NODISCARD static bool exact(const json_t *obj, const char *const *keys, size_t count)
{
	if (!json_is_object(obj) || json_object_size(obj) != count)
		return false;
	for (size_t i = 0; i < count; i++)
		if (!GET(obj, keys[i]))
			return false;
	return true;
}

NODISCARD static bool counter(const json_t *v)
{
	return integer(v, 0, 1000000000);
}

NODISCARD static bool timestamp(const json_t *root, query q)
{
	return integer(GET(root, "epoch"), 1, INT64_MAX) && (double)NUM(root, "epoch") <= q.now;
}

NODISCARD static bool selected(const json_t *tile, query q)
{
	return q.tile == -1 || (json_is_integer(tile) && json_integer_value(tile) == q.tile);
}

NODISCARD static bool in_period(const json_t *item, query q)
{
	json_int_t t = NUM(item, "epoch");
	return t >= q.from && (!q.to || t <= q.to);
}

NODISCARD static bool unique_tile(const json_t *tile, bool *seen, size_t max)
{
	if (!integer(tile, 0, MH_VP_TILES - 1))
		return false;
	size_t i = (size_t)json_integer_value(tile);
	if (i >= max || seen[i])
		return false;
	seen[i] = true;
	return true;
}

/* Jansson vérifie la syntaxe, le codage UTF-8 et les clés dupliquées.
 * Les schémas ici sont plats ou peu imbriqués. Couper avant le parseur
 * les arbres pathologiques et les octets nuls, même en fin de tampon. */
NODISCARD static json_t *decode(const char *data, size_t n)
{
	bool quoted = false, escaped = false;
	unsigned int depth = 0;
	if (!data || !n || memchr(data, 0, n))
		return nullptr;
	for (size_t i = 0; i < n; i++) {
		char c = data[i];
		if (escaped)
			escaped = false;
		else if (quoted && c == '\\')
			escaped = true;
		else if (c == '"')
			quoted = !quoted;
		else if (!quoted && (c == '{' || c == '[')) {
			if (++depth > 12)
				return nullptr;
		} else if (!quoted && (c == '}' || c == ']')) {
			if (!depth)
				return nullptr;
			depth--;
		}
	}
	if (quoted || depth)
		return nullptr;
	return json_loadb(data, n, JSON_REJECT_DUPLICATES, nullptr);
}

NODISCARD static json_t *state_only(const char *state)
{
	return json_pack("{s:s}", "state", state);
}

NODISCARD static bool valid_direct(json_t *r, query q)
{
	static const char *const names[] = {"bases", "usable", "quarantines", "tiles", "active", "physical",
					    "triangle", "clients", "slow", "stale", "workers", "down",
					    "restarts", "handovers", "blocked", "kriging", "ppp"};
	bool v2 = EQ(r, "schema", "rtkc.vbsplus.direct/2");
	size_t keys = v2 ? COUNT(names) : 10;
	if ((!v2 && !EQ(r, "schema", "rtkc.vbsplus.direct/1")) || json_object_size(r) != keys + 3 ||
	    !number(GET(r, "generated_at"), (double)NUM(r, "epoch"), q.now + .1))
		return false;
	for (size_t i = 0; i < keys; i++)
		if (!counter(GET(r, names[i])))
			return false;
	json_int_t bases = NUM(r, "bases"), tiles = NUM(r, "tiles"), usable = NUM(r, "usable");
	json_int_t active = NUM(r, "active"), workers = NUM(r, "workers"), down = NUM(r, "down");
	if (bases < 3 || bases > 1024 || usable > bases || tiles < 1 || tiles > MH_VP_TILES ||
	    NUM(r, "clients") > 20000 || active + NUM(r, "blocked") > tiles ||
	    NUM(r, "physical") + NUM(r, "triangle") + NUM(r, "kriging") + NUM(r, "ppp") != active ||
	    (NUM(r, "physical") && usable == 0) || ((NUM(r, "triangle") || NUM(r, "ppp")) && usable < 3) ||
	    (NUM(r, "kriging") && usable < 5))
		return false;
	/* La réserve peut doubler le nombre de calculateurs par tuile. */
	return !v2 || (workers >= 1 && workers <= 64 && workers <= 2 * tiles && tiles <= 64 * workers &&
		       down <= workers && active <= 64 * (workers - down) && (down < workers || !usable));
}

NODISCARD static bool valid_workers(json_t *r)
{
	static const char *const names[] = {"late_epochs", "worker_deaths", "worker_timeouts", "restarts", "clock_resets"};
	if (!EQ(r, "schema", "rtkc.vbsplus.workers/1") || json_object_size(r) != COUNT(names) + 2)
		return false;
	for (size_t i = 0; i < COUNT(names); i++)
		if (!counter(GET(r, names[i])))
			return false;
	return true;
}

NODISCARD static bool valid_witness(json_t *r)
{
	bool seen[MH_VP_TILES] = {false};
	const char *keys[] = {"allowed", "quarantined"};
	json_t *hash = GET(r, "config");
	if (!EQ(r,"schema","rtkc.witness/1") || json_object_size(r) != 5 || !json_is_string(hash) ||
	    json_string_length(hash) != 64 || strspn(json_string_value(hash), "0123456789abcdef") != 64)
		return false;
	for (size_t i = 0; i < COUNT(keys); i++) {
		json_t *array = GET(r, keys[i]);
		if (!json_is_array(array) || json_array_size(array) > MH_VP_TILES)
			return false;
		size_t j;
		json_t *tile;
		json_array_foreach(array, j, tile)
			if (!unique_tile(tile, seen, MH_VP_TILES))
				return false;
	}
	return json_object_del(r, "config") == 0;
}

NODISCARD static bool valid_change(json_t *p)
{
	if (!integer(GET(p,"mode"), 0, 7) || !integer(GET(p,"reason"), 0, 255))
		return false;
	json_int_t mode = NUM(p,"mode");
	if (EQ(p, "status", "ok"))
		return (mode == 1 || mode == 2 || mode == 5 || mode == 7) && !NUM(p, "reason");
	return !mode && (EQ(p, "status", "missing") || EQ(p, "status", "expired") || EQ(p, "status", "witness"));
}

NODISCARD static bool valid_cell(json_t *p)
{
	static const char *const names[] = {"tile", "status", "mode", "reason", "samples", "served", "nearest",
					    "edge_m", "edge_without_nearest_m", "second_within_28km", "second_within_50km"};
	if (!exact(p,names,COUNT(names)) || !valid_change(p) || !identifier(GET(p, "nearest")) ||
	    !integer(GET(p, "samples"), 1, 60) || !integer(GET(p, "served"), 0, NUM(p, "samples")) ||
	    !integer(GET(p, "edge_m"), 0, 13100000) ||
	    !integer(GET(p, "edge_without_nearest_m"), NUM(p, "edge_m"), 13100000) ||
	    !json_is_boolean(GET(p,"second_within_28km")) || !json_is_boolean(GET(p,"second_within_50km")))
		return false;
	json_int_t second = NUM(p,"edge_without_nearest_m");
	/* Les distances sont arrondies après le test du seuil dans le producteur. */
	return (EQ(p,"status","ok") ? NUM(p,"served") > 0 : NUM(p,"served") < NUM(p,"samples")) &&
	       (second == 28000 || json_is_true(GET(p,"second_within_28km")) == (second < 28000)) &&
	       (second == 50000 || json_is_true(GET(p,"second_within_50km")) == (second <= 50000));
}

NODISCARD static bool cells(json_t *r, query q)
{
	json_t *features = GET(r, "features");
	size_t count = json_array_size(features);
	if (json_object_size(r) != 4 || !EQ(r,"type","FeatureCollection") || !counter(GET(r,"failovers")) ||
	    !count || count > MH_VP_TILES)
		return false;
	bool seen[MH_VP_TILES] = {false};
	json_t *items = json_array();
	if (!items || json_object_set_new(r, "items", items))
		return false;
	size_t i;
	json_t *feature;
	json_array_foreach(features, i, feature) {
		json_t *geo = GET(feature, "geometry"), *props = GET(feature, "properties");
		json_t *xy = GET(geo, "coordinates");
		json_t *lon = json_array_get(xy, 0), *lat = json_array_get(xy, 1);
		if (!EQ(feature, "type", "Feature") || json_object_size(feature) != 3 ||
		    !EQ(geo, "type", "Point") || json_object_size(geo) != 2 || json_array_size(xy) != 2 ||
		    !number(lon, -180, 180) || !number(lat, -90, 90) || !valid_cell(props) ||
		    !unique_tile(GET(props,"tile"), seen, count))
			return false;
		if (selected(GET(props, "tile"), q) &&
		    (json_object_set(props,"lon",lon) || json_object_set(props,"lat",lat) || json_array_append(items,props)))
			return false;
	}
	return json_object_del(r, "features") == 0 && json_object_del(r, "type") == 0;
}

/* Journal de transitions. L'absence de changement peut être longue et n'est
 * pas une preuve de péremption de la dernière entrée. Lecture du plus récent
 * au plus ancien, sans supposer que l'horloge avance toujours. */
NODISCARD static bool event_record(json_t *record, query q, json_t *items, bool *truncated)
{
	static const char *const keys[] = {"tile", "status", "mode", "reason"};
	json_t *changes = GET(record, "changes");
	if (json_object_size(record) != 3 || !timestamp(record, q) || !integer(GET(record,"gap"), 0, 60) ||
	    json_array_size(changes) == 0 || json_array_size(changes) > MH_VP_TILES)
		return false;
	bool seen[MH_VP_TILES] = {false};
	size_t i;
	json_t *change;
	json_array_foreach(changes, i, change) {
		if (!exact(change, keys, COUNT(keys)) || !valid_change(change) ||
		    !unique_tile(GET(change,"tile"), seen, MH_VP_TILES))
			return false;
		if (!selected(GET(change,"tile"),q) || !in_period(record,q))
			continue;
		if (json_array_size(items) == MH_VP_EVENTS_MAX) {
			*truncated = true;
			continue;
		}
		if (json_object_set(change,"epoch",GET(record,"epoch")) || json_object_set(change,"gap",GET(record,"gap")) ||
		    json_array_append(items,change))
			return false;
	}
	return true;
}

NODISCARD static json_t *events(const char *data, size_t n, query q, bool truncated)
{
	if (!n || data[n - 1] != '\n')
		return state_only("unavailable");
	json_t *items = json_array();
	if (!items)
		return nullptr;
	size_t records = 0;
	while (n) {
		if (++records > 2048) {
			truncated = true;
			break;
		}
		size_t end = --n;
		while (n && data[n - 1] != '\n')
			n--;
		json_t *record = end - n <= 128 * 1024 ? decode(data + n, end - n) : nullptr;
		bool ok = record && event_record(record,q,items,&truncated);
		json_decref(record);
		if (!ok) {
			json_decref(items);
			return state_only("unavailable");
		}
	}
	return json_pack("{s:s, s:b, s:o}", "state", "ok", "truncated", (int)truncated, "items", items);
}

/* Publication facultative de l'adaptateur d'observation Vigie. Pas de valeur
 * par défaut si une capacité de publication manque sur la version installée. */
NODISCARD static bool anchors(json_t *array, query q)
{
	static const char *const keys[] = {"tile", "base", "bases"};
	bool seen[MH_VP_TILES] = {false};
	if (!json_is_array(array) || json_array_size(array) > MH_VP_TILES)
		return false;
	for (size_t i = json_array_size(array); i-- > 0;) {
		json_t *item = json_array_get(array, i), *bases = GET(item,"bases");
		if (!exact(item,keys,bases ? 3 : 2) || !unique_tile(GET(item,"tile"),seen,MH_VP_TILES) ||
		    (!json_is_null(GET(item,"base")) && !identifier(GET(item,"base"))))
			return false;
		if (bases) {
			if (!json_is_array(bases) || json_array_size(bases) > 64)
				return false;
			size_t j;
			json_t *base;
			json_array_foreach(bases,j,base) {
				if (!identifier(base))
					return false;
				for (size_t k = 0; k < j; k++)
					if (json_equal(json_array_get(bases,k),base))
						return false;
			}
		}
		if (!selected(GET(item,"tile"),q) && json_array_remove(array,i))
			return false;
	}
	return true;
}

NODISCARD static bool witness_tiles(json_t *tiles, query q)
{
	static const char *const keys[] = {"tile", "distance_m"};
	bool seen[MH_VP_TILES] = {false};
	if (!json_is_array(tiles) || !json_array_size(tiles) || json_array_size(tiles) > MH_VP_TILES)
		return false;
	for (size_t i = json_array_size(tiles); i-- > 0;) {
		json_t *item = json_array_get(tiles,i);
		if (!exact(item,keys,COUNT(keys)) || !unique_tile(GET(item,"tile"),seen,MH_VP_TILES) ||
		    !number(GET(item,"distance_m"),0,20100000))
			return false;
		if (!selected(GET(item,"tile"),q) && json_array_remove(tiles,i))
			return false;
	}
	return true;
}

NODISCARD static bool witnesses(json_t *array, query q)
{
	static const char *const keys[] = {"id", "status", "tiles"};
	if (!json_is_array(array) || json_array_size(array) > MH_VP_TILES)
		return false;
	for (size_t i = json_array_size(array); i-- > 0;) {
		json_t *w = json_array_get(array,i);
		if (!exact(w,keys,COUNT(keys)) || !identifier(GET(w,"id")) ||
		    (!EQ(w,"status","ok") && !EQ(w,"status","veto") && !EQ(w,"status","unknown")) ||
		    !witness_tiles(GET(w,"tiles"),q))
			return false;
		for (size_t k = 0; k < i; k++)
			if (json_equal(GET(json_array_get(array,k),"id"),GET(w,"id")))
				return false;
		if (!json_array_size(GET(w,"tiles")) && json_array_remove(array,i))
			return false;
	}
	return true;
}

NODISCARD static bool incidents(json_t *array, query q)
{
	static const char *const keys[] = {"epoch","kind","tile","base","reason"};
	if (!json_is_array(array) || json_array_size(array) > MH_VP_EVENTS_MAX)
		return false;
	for (size_t i = json_array_size(array); i-- > 0;) {
		json_t *item = json_array_get(array,i);
		if (!exact(item,keys,COUNT(keys)) || !timestamp(item,q) ||
		    (!EQ(item,"kind","clock") && !EQ(item,"kind","anchor") &&
		     !EQ(item,"kind","restart") && !EQ(item,"kind","quarantine")) ||
		    (!json_is_null(GET(item,"tile")) && !integer(GET(item,"tile"),0,MH_VP_TILES - 1)) ||
		    (!json_is_null(GET(item,"base")) && !identifier(GET(item,"base"))) ||
		    (!json_is_null(GET(item,"reason")) && !integer(GET(item,"reason"),0,255)))
			return false;
		if ((!selected(GET(item,"tile"),q) || !in_period(item,q)) && json_array_remove(array,i))
			return false;
	}
	return true;
}

NODISCARD static bool vigie(json_t *r, query q)
{
	if (!EQ(r,"schema","rtkc.vbsplus.vigie/1"))
		return false;
	const char *key;
	json_t *value;
	json_object_foreach(r,key,value) {
		bool ok;
		if (!strcmp(key,"schema") || !strcmp(key,"epoch"))
			continue;
		if (!strcmp(key,"service"))
			ok = same(value,"stopped") || same(value,"serving") || same(value,"recovering");
		else if (!strcmp(key,"cluster") || !strcmp(key,"hybrid"))
			ok = json_is_boolean(value);
		else if (!strcmp(key,"reserve"))
			ok = same(value,"off") || same(value,"alternate") || same(value,"mirror");
		else if (!strcmp(key,"late_workers"))
			ok = integer(value,0,64);
		else if (!strcmp(key,"correction_age_s"))
			ok = json_is_null(value) || number(value,0,86400);
		else if (!strcmp(key,"anchors"))
			ok = anchors(value,q);
		else if (!strcmp(key,"witnesses"))
			ok = witnesses(value,q);
		else if (!strcmp(key,"incidents"))
			ok = incidents(value,q);
		else if (!strcmp(key,"radius_m"))
			ok = number(value,1,1000);
		else if (!strcmp(key,"margin_m"))
			ok = number(value,0,1000);
		else if (!strcmp(key,"served_rovers"))
			ok = integer(value,0,20000);
		else if (!strcmp(key,"revision"))
			ok = identifier(value);
		else
			return false;
		if (!ok)
			return false;
	}
	return true;
}

NODISCARD static bool valid_source(enum mh_vbs_plus_source source, json_t *obj, query q)
{
	if (!json_is_object(obj) || !timestamp(obj,q))
		return false;
	switch (source) {
	case MH_VP_DIRECT: return valid_direct(obj,q);
	case MH_VP_WORKERS: return valid_workers(obj);
	case MH_VP_CELLS: return cells(obj,q);
	case MH_VP_WITNESS: return valid_witness(obj);
	case MH_VP_VIGIE: return vigie(obj,q);
	default: return false;
	}
}

json_t *mh_vbs_plus_parse(enum mh_vbs_plus_source source, const char *data, size_t size, double now,
			  int tile, int64_t from, int64_t to)
{
	query q = {now, tile, from, to};
	if ((unsigned)source >= MH_VP_SOURCES || !valid_query(q))
		return nullptr;
	if (!data || !size || size > limits[source])
		return state_only("unavailable");
	if (source == MH_VP_EVENTS)
		return events(data,size,q,false);
	json_t *obj = decode(data,size);
	if (!valid_source(source,obj,q)) {
		json_decref(obj);
		return state_only("unavailable");
	}
	double age = now - (double)NUM(obj,"epoch");
	if (age > (source == MH_VP_CELLS ? 15.0 : 3.0)) {
		json_t *stale = json_pack("{s:s, s:O}","state","stale","epoch",GET(obj,"epoch"));
		json_decref(obj);
		return stale;
	}
	if (json_object_set_new(obj,"state",json_string("ok"))) {
		json_decref(obj);
		return nullptr;
	}
	return obj;
}

/* Chaque composante du répertoire est ouverte sans suivre les liens. Les
 * ouvertures suivantes sont relatives au même descripteur de répertoire. */
NODISCARD static int open_dir(const char *path, char name[NAME_MAX + 1])
{
	char copy[PATH_MAX];
	size_t n = strnlen(path,sizeof copy);
	if (!n || n >= sizeof copy || path[n - 1] == '/') {
		errno = EINVAL;
		return -1;
	}
	memcpy(copy,path,n);
	copy[n] = 0;
	const int flags = O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW | O_DIRECTORY;
	int dir = open(copy[0] == '/' ? "/" : ".", flags);
	if (dir < 0)
		return -1;
	char *save = nullptr, *part = strtok_r(copy,"/",&save);
	while (part) {
		char *next = strtok_r(nullptr,"/",&save);
		if (!strcmp(part,"..") || (!next && !strcmp(part,".")) || strlen(part) > NAME_MAX)
			break;
		if (!next) {
			n = strlen(part);
			memcpy(name,part,n);
			name[n] = 0;
			return dir;
		}
		if (strcmp(part,".")) {
			int child = openat(dir,part,flags);
			int error = errno;
			close(dir);
			if (child < 0) {
				errno = error;
				return -1;
			}
			dir = child;
		}
		part = next;
	}
	close(dir);
	errno = EINVAL;
	return -1;
}

NODISCARD static bool safe_file(const struct stat *info, enum mh_vbs_plus_source source)
{
	/* Deux producteurs historiques écrivent avec l'umask de leur processus.
	 * Les autres documents sont strictement réservés au compte et au groupe. */
	mode_t mode = info->st_mode & 07777;
	bool legacy = source == MH_VP_DIRECT || source == MH_VP_WITNESS;
	return S_ISREG(info->st_mode) && info->st_nlink == 1 && info->st_size > 0 &&
	       (mode == 0640 || mode == 0600 || mode == 0440 || mode == 0400 ||
		(legacy && (mode == 0644 || mode == 0444)));
}

NODISCARD static bool read_range(int fd, char *buf, size_t n, off_t start)
{
	size_t done = 0;
	while (done < n) {
		off_t offset;
		if (ckd_add(&offset,start,done))
			return false;
		ssize_t amount = pread(fd,buf + done,n - done,offset);
		if (amount < 0 && errno == EINTR)
			continue;
		if (amount <= 0 || ckd_add(&done,done,(size_t)amount))
			return false;
	}
	return true;
}

NODISCARD static json_t *read_fd(int fd, enum mh_vbs_plus_source source, query q)
{
	struct stat info, check;
	if (fstat(fd,&info) != 0 || !safe_file(&info,source))
		return state_only("unavailable");
	off_t start = 0;
	if ((uintmax_t)info.st_size > limits[source]) {
		if (source != MH_VP_EVENTS || info.st_size > 16 * 1024 * 1024 ||
		    ckd_sub(&start,info.st_size,limits[source]))
			return state_only("unavailable");
	}
	size_t size = (size_t)(info.st_size - start);
	char *buf = malloc(size);
	if (!buf)
		return nullptr;
	json_t *result;
	if (!read_range(fd,buf,size,start) || fstat(fd,&check) != 0 || !safe_file(&check,source) ||
	    check.st_size != info.st_size || check.st_mtim.tv_sec != info.st_mtim.tv_sec ||
	    check.st_mtim.tv_nsec != info.st_mtim.tv_nsec) {
		result = state_only("unavailable");
	} else if (start) {
		/* Une rotation est plafonnée par le producteur à 16 Mio. Quand
		 * on lit la fin, écarter la première ligne potentiellement coupée. */
		const char *nl = memchr(buf,'\n',size);
		if (nl) {
			const char *line = nl + 1;
			result = events(line, size - (size_t)(line - buf), q, true);
		} else
			result = state_only("unavailable");
	} else
		result = mh_vbs_plus_parse(source,buf,size,q.now,q.tile,q.from,q.to);
	free(buf);
	return result;
}

NODISCARD static json_t *read_file(int dir, const char *name, enum mh_vbs_plus_source source, query q)
{
	static const char *const suffix[MH_VP_SOURCES] = {
		"", ".workers.json", ".cells.geojson", ".events.jsonl", "", ".vigie.json"
	};
	char file[NAME_MAX + 1];
	int len = snprintf(file,sizeof file,"%s%s",source == MH_VP_WITNESS ? "witness.json" : name,suffix[source]);
	if (len < 0 || (size_t)len >= sizeof file)
		return state_only("unavailable");
	int fd = openat(dir,file,O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY);
	if (fd < 0)
		return state_only(errno == ENOENT ? "absent" : "unavailable");
	json_t *part = read_fd(fd,source,q);
	close(fd);
	return part;
}

json_t *mh_vbs_plus_read(const char *state_path, double now, int tile, int64_t from, int64_t to)
{
	static const char *const section[MH_VP_SOURCES] = {"direct","workers","cells","events","witness","vigie"};
	query q = {now, tile, from, to};
	if (!valid_query(q))
		return nullptr;
	char name[NAME_MAX + 1];
	bool missing = !state_path || !*state_path;
	int dir = missing ? -1 : open_dir(state_path,name);
	const char *problem = missing || (dir < 0 && errno == ENOENT) ? "absent" : "unavailable";
	json_t *out = json_object();
	if (!out)
		goto fail;
	for (unsigned int i = 0; i < MH_VP_SOURCES; i++) {
		json_t *part = dir < 0 ? state_only(problem) : read_file(dir,name,(enum mh_vbs_plus_source)i,q);
		if (!part || json_object_set_new(out,section[i],part))
			goto fail;
	}
	json_t *direct = GET(out,"direct"), *extra = GET(out,"vigie");
	json_t *state = GET(direct,"state"), *version = GET(direct,"schema");
	if ((same(state,"absent") || same(state,"stale")) && EQ(extra,"state","ok") && GET(extra,"service"))
		state = GET(extra,"state");
	if (json_object_set(out,"state",state) || json_object_set(out,"version", version ? version : json_null()))
		goto fail;
	if (dir >= 0)
		close(dir);
	return out;
fail:
	json_decref(out);
	if (dir >= 0)
		close(dir);
	return nullptr;
}
