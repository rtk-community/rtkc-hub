/*
 * Carte de couverture VBS : ECharts et fonds de carte (hub C seulement ; voir statics_carte.h).
 */
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <jansson.h>
#include <openssl/evp.h>

#include "b64.h"
#include "buf.h"
#include "log.h"
#include "statics_carte.h"

#define CARTE_FILE_MAX ((size_t)16 * 1024 * 1024)
#define CARTE_INDEX_MAX ((size_t)1024 * 1024)
#define CARTE_GEO_MAX 4000

typedef struct {
	mh_carte_file *f;
	size_t n;
} groupe;

static groupe groupes[MH_CARTE_NGROUPES];
static atomic_ulong generation;

static const struct {
	const char *name;
	const char *mime;
} ECHARTS[] = {
	{"echarts.min.js", "text/javascript; charset=utf-8"},
	{"LICENSE", "text/plain; charset=utf-8"},
	{"NOTICE", "text/plain; charset=utf-8"},
	{"LICENSE-d3", "text/plain; charset=utf-8"},
	{"LICENSE-zrender", "text/plain; charset=utf-8"},
};

static const struct {
	const char *name;
	const char *mime;
} MAPLIBRE[] = {
	{"maplibre-gl.mjs", "text/javascript; charset=utf-8"},
	{"maplibre-gl-worker.mjs", "text/javascript; charset=utf-8"},
	{"maplibre-gl.css", "text/css; charset=utf-8"},
	{"LICENSE.txt", "text/plain; charset=utf-8"},
};

static bool exists(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0;
}

static int lire(const char *path, size_t max, char **data, size_t *len, char *err, size_t el)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		snprintf(err, el, "%s : %s", path, strerror(errno));
		return -1;
	}
	mh_buf b;
	mh_buf_init(&b, max);
	char tmp[65536];
	size_t n;
	while ((n = fread(tmp, 1, sizeof tmp, f)) > 0)
		mh_buf_put(&b, tmp, n);
	bool bad = ferror(f) != 0;
	fclose(f);
	if (bad || mh_buf_failed(&b)) {
		mh_buf_free(&b);
		snprintf(err, el, "%s : lecture impossible (ou plus de %zu octets)", path, max);
		return -1;
	}
	if (b.data) {
		*data = mh_buf_steal(&b, len);
	} else {
		*data = calloc(1, 1);
		*len = 0;
	}
	mh_buf_free(&b);
	if (!*data) {
		snprintf(err, el, "%s : mémoire", path);
		return -1;
	}
	return 0;
}

static int ajouter(groupe *g, const char *dir, const char *sous, const char *name, const char *mime, size_t max,
		   char *err, size_t el)
{
	char path[4096];
	int w = snprintf(path, sizeof path, "%s/%s%s", dir, sous, name);
	if (w < 0 || (size_t)w >= sizeof path) {
		snprintf(err, el, "chemin de fichier statique trop long");
		return -1;
	}
	mh_carte_file *t = realloc(g->f, (g->n + 1) * sizeof *t);
	if (!t) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	g->f = t;
	mh_carte_file *f = &g->f[g->n];
	memset(f, 0, sizeof *f);
	f->name = strdup(name);
	f->mime = mime;
	if (!f->name) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	g->n++; /* compté tout de suite : libéré par mh_carte_free même si la lecture échoue */
	return lire(path, max, &f->data, &f->len, err, el);
}

bool mh_carte_geo_name_ok(const char *s)
{
	size_t n = strlen(s);
	if (n < 6 || n > 96 || s[0] == '/' || strcmp(s + n - 5, ".json") != 0 || !strcmp(s, "index.json"))
		return false;
	if (strstr(s, "..") || strstr(s, "//") || s[n - 6] == '/')
		return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' ||
		      ch == '-' || ch == '.' || ch == '/'))
			return false;
	}
	return true;
}

/* Empreinte SHA-256 en base64 standard (celle de geo/index.json). */
static bool empreinte_ok(const char *data, size_t len, const char *attendue)
{
	unsigned char h[32];
	unsigned int hl = 0;
	if (EVP_Digest(data, len, h, &hl, EVP_sha256(), nullptr) != 1 || hl != 32)
		return false;
	char b[64];
	size_t bl = mh_b64_encode(MH_B64_STD, h, 32, b); /* sans bourrage (43 signes) : on l'ajoute */
	while (bl % 4)
		b[bl++] = '=';
	return bl == strlen(attendue) && !memcmp(b, attendue, bl);
}

static int charger_geo(const char *dir, char *err, size_t el)
{
	groupe *g = &groupes[MH_CARTE_GEO];
	if (ajouter(g, dir, "geo/", "index.json", "application/json; charset=utf-8", CARTE_INDEX_MAX, err, el) != 0)
		return -1;
	json_error_t je;
	json_t *idx = json_loadb(g->f[0].data, g->f[0].len, JSON_REJECT_DUPLICATES, &je);
	json_t *files = idx ? json_object_get(idx, "files") : nullptr;
	if (!json_is_object(files) || json_object_size(files) == 0 || json_object_size(files) > CARTE_GEO_MAX) {
		snprintf(err, el, "%s/geo/index.json : liste « files » absente ou illisible", dir);
		json_decref(idx);
		return -1;
	}
	const char *k;
	json_t *v;
	json_object_foreach(files, k, v) {
		json_t *b = json_object_get(v, "bytes"), *s = json_object_get(v, "sha256");
		if (!mh_carte_geo_name_ok(k) || !json_is_integer(b) || json_integer_value(b) < 0 || !json_is_string(s)) {
			snprintf(err, el, "geo/index.json : entrée refusée (%.100s)", k);
			json_decref(idx);
			return -1;
		}
		if (ajouter(g, dir, "geo/", k, "application/json; charset=utf-8", CARTE_FILE_MAX, err, el) != 0) {
			json_decref(idx);
			return -1;
		}
		const mh_carte_file *f = &g->f[g->n - 1];
		if (f->len != (size_t)json_integer_value(b) || !empreinte_ok(f->data, f->len, json_string_value(s))) {
			snprintf(err, el, "geo/%.100s : taille ou empreinte différente de geo/index.json", k);
			json_decref(idx);
			return -1;
		}
	}
	json_decref(idx);
	return 0;
}

int mh_carte_load(const char *dir, char *err, size_t el)
{
	atomic_fetch_add(&generation, 1);
	char path[4096];
	int w = snprintf(path, sizeof path, "%s/vendor/echarts/echarts.min.js", dir);
	if (w < 0 || (size_t)w >= sizeof path) {
		snprintf(err, el, "chemin de fichier statique trop long");
		return -1;
	}
	if (exists(path)) {
		for (size_t i = 0; i < sizeof ECHARTS / sizeof ECHARTS[0]; i++)
			if (ajouter(&groupes[MH_CARTE_ECHARTS], dir, "vendor/echarts/", ECHARTS[i].name, ECHARTS[i].mime,
				    CARTE_FILE_MAX, err, el) != 0) {
				mh_carte_free();
				return -1;
			}
	} else {
		mh_warn("carte VBS : %s absent, ECharts non servi (la page garde l'ancienne carte)", path);
	}
	w = snprintf(path, sizeof path, "%s/vendor/maplibre/maplibre-gl.mjs", dir);
	if (w < 0 || (size_t)w >= sizeof path) {
		snprintf(err, el, "chemin de fichier statique trop long");
		mh_carte_free();
		return -1;
	}
	if (exists(path)) {
		for (size_t i = 0; i < sizeof MAPLIBRE / sizeof MAPLIBRE[0]; i++)
			if (ajouter(&groupes[MH_CARTE_MAPLIBRE], dir, "vendor/maplibre/", MAPLIBRE[i].name, MAPLIBRE[i].mime,
				    CARTE_FILE_MAX, err, el) != 0) {
				mh_carte_free();
				return -1;
			}
	} else {
		mh_warn("fond de carte : %s absent, MapLibre non servi (les cartes de Vigie gardent leur fond)", path);
	}
	w = snprintf(path, sizeof path, "%s/geo/index.json", dir);
	if (w < 0 || (size_t)w >= sizeof path) {
		snprintf(err, el, "chemin de fichier statique trop long");
		mh_carte_free();
		return -1;
	}
	if (exists(path)) {
		if (charger_geo(dir, err, el) != 0) {
			mh_carte_free();
			return -1;
		}
	} else {
		mh_warn("carte VBS : %s absent, fonds de carte non servis", path);
	}
	return 0;
}

void mh_carte_free(void)
{
	atomic_fetch_add(&generation, 1);
	for (size_t k = 0; k < MH_CARTE_NGROUPES; k++) {
		for (size_t i = 0; i < groupes[k].n; i++) {
			free(groupes[k].f[i].name);
			free(groupes[k].f[i].data);
		}
		free(groupes[k].f);
		groupes[k].f = nullptr;
		groupes[k].n = 0;
	}
}

const mh_carte_file *mh_carte_find(mh_carte_groupe g, const char *name, size_t n)
{
	if ((unsigned)g >= MH_CARTE_NGROUPES || !name)
		return nullptr;
	for (size_t i = 0; i < groupes[g].n; i++) {
		const mh_carte_file *f = &groupes[g].f[i];
		if (f->data && strlen(f->name) == n && !memcmp(f->name, name, n))
			return f;
	}
	return nullptr;
}

unsigned long mh_carte_generation(void)
{
	return atomic_load(&generation);
}

size_t mh_carte_count(mh_carte_groupe g)
{
	return (unsigned)g >= MH_CARTE_NGROUPES ? 0 : groupes[g].n;
}
