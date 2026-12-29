/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fond de carte OpenFreeMap : liste blanche des chemins, réécriture des adresses, cache sur disque.
 * Voir fond_carte.h.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <jansson.h>
#include <openssl/evp.h>

#include "disque_reserve.h"
#include "fond_carte.h"
#include "log.h"
#include "meteo_http.h"

/* ------------------------------------------------------------------ liste blanche */

static bool chiffres(const char *s, size_t n)
{
	if (n == 0)
		return false;
	for (size_t i = 0; i < n; i++)
		if (s[i] < '0' || s[i] > '9')
			return false;
	return true;
}

/* Entier décimal sans zéro de tête (sauf « 0 »), au plus `max`. */
static bool entier(const char *s, size_t n, uint32_t max, uint32_t *out)
{
	if (!chiffres(s, n) || n > 6 || (n > 1 && s[0] == '0'))
		return false;
	uint32_t v = 0;
	for (size_t i = 0; i < n; i++)
		v = v * 10 + (uint32_t)(s[i] - '0');
	if (v > max)
		return false;
	*out = v;
	return true;
}

/* Découpe `p` (n octets) en segments séparés par « / » : au plus `max` segments non vides. */
static size_t segments(const char *p, size_t n, const char *seg[], size_t len[], size_t max)
{
	size_t k = 0, d = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && p[i] != '/')
			continue;
		if (i == d || k == max)
			return 0;
		seg[k] = p + d;
		len[k] = i - d;
		k++;
		d = i + 1;
	}
	return k;
}

static bool egal(const char *s, size_t n, const char *lit)
{
	return strlen(lit) == n && !memcmp(s, lit, n);
}

/* <z>/<x>/<y><ext> avec z ≤ zmax, x et y < 2^z. */
static bool zxy(const char *const seg[3], const size_t len[3], uint32_t zmax, const char *ext)
{
	size_t e = strlen(ext);
	uint32_t z, x, y;
	if (len[2] <= e || memcmp(seg[2] + len[2] - e, ext, e) != 0)
		return false;
	if (!entier(seg[0], len[0], zmax, &z))
		return false;
	uint32_t lim = (uint32_t)1 << z;
	return entier(seg[1], len[1], lim - 1, &x) && entier(seg[2], len[2] - e, lim - 1, &y);
}

/* Version du planisphère : AAAAMMJJ_HHMMSS_pt (celle que le TileJSON annonce). */
static bool version_planete(const char *s, size_t n)
{
	return n == 18 && chiffres(s, 8) && s[8] == '_' && chiffres(s + 9, 6) && s[15] == '_' && s[16] == 'p' &&
	       s[17] == 't';
}

/* Dossier des pictogrammes (« ofm_f384 ») : [a-z0-9_], 1 à 32 signes. */
static bool nom_simple(const char *s, size_t n)
{
	if (n == 0 || n > 32)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '_'))
			return false;
	return true;
}

static const char *const STYLES[] = {"liberty", "positron", "dark"};
static const char *const POLICES[] = {"Noto Sans Regular", "Noto Sans Bold", "Noto Sans Italic"};

bool mh_fond_chemin(const char *p, size_t n, char canon[MH_FOND_CHEMIN_MAX], mh_fond_genre *g)
{
	if (!p || n == 0 || n >= MH_FOND_CHEMIN_MAX)
		return false;
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)p[i] < ' ' || (unsigned char)p[i] >= 0x7f || p[i] == '?' || p[i] == '#' ||
		    p[i] == '%' || p[i] == '\\')
			return false;
	const char *seg[6];
	size_t len[6];
	size_t k = segments(p, n, seg, len, 6);
	bool ok = false;
	mh_fond_genre genre = MH_FOND_STYLE;
	if (k == 2 && egal(seg[0], len[0], "styles")) {
		for (size_t i = 0; i < sizeof STYLES / sizeof STYLES[0]; i++)
			ok = ok || egal(seg[1], len[1], STYLES[i]);
		genre = MH_FOND_STYLE;
	} else if (k == 1 && egal(seg[0], len[0], "planet")) {
		ok = true;
		genre = MH_FOND_TILEJSON;
	} else if (k == 5 && egal(seg[0], len[0], "planet")) {
		ok = version_planete(seg[1], len[1]) && zxy(seg + 2, len + 2, 14, ".pbf");
		genre = MH_FOND_TUILE;
	} else if (k == 5 && egal(seg[0], len[0], "natural_earth") && egal(seg[1], len[1], "ne2sr")) {
		ok = zxy(seg + 2, len + 2, 6, ".png");
		genre = MH_FOND_RELIEF;
	} else if (k == 3 && egal(seg[0], len[0], "fonts")) {
		bool police = false;
		for (size_t i = 0; i < sizeof POLICES / sizeof POLICES[0]; i++)
			police = police || egal(seg[1], len[1], POLICES[i]);
		/* <début>-<fin>.pbf : tranche de 256 points de code, alignée */
		const char *t = seg[2], *tiret = memchr(t, '-', len[2]);
		uint32_t a, b;
		ok = police && tiret && len[2] > 4 && !memcmp(t + len[2] - 4, ".pbf", 4) &&
		     entier(t, (size_t)(tiret - t), 65280, &a) &&
		     entier(tiret + 1, (size_t)(t + len[2] - 4 - (tiret + 1)), 65535, &b) && a % 256 == 0 && b == a + 255;
		genre = MH_FOND_GLYPHES;
	} else if (k == 3 && egal(seg[0], len[0], "sprites") && nom_simple(seg[1], len[1])) {
		if (egal(seg[2], len[2], "ofm.json") || egal(seg[2], len[2], "ofm@2x.json")) {
			ok = true;
			genre = MH_FOND_SPRITE_JSON;
		} else if (egal(seg[2], len[2], "ofm.png") || egal(seg[2], len[2], "ofm@2x.png")) {
			ok = true;
			genre = MH_FOND_SPRITE_PNG;
		}
	}
	if (!ok)
		return false;
	memcpy(canon, p, n);
	canon[n] = '\0';
	*g = genre;
	return true;
}

const char *mh_fond_mime(mh_fond_genre g)
{
	switch (g) {
	case MH_FOND_STYLE:
	case MH_FOND_TILEJSON:
	case MH_FOND_SPRITE_JSON:
		return "application/json";
	case MH_FOND_TUILE:
		return "application/vnd.mapbox-vector-tile";
	case MH_FOND_GLYPHES:
		return "application/x-protobuf";
	case MH_FOND_RELIEF:
	case MH_FOND_SPRITE_PNG:
		return "image/png";
	}
	return "application/octet-stream";
}

int mh_fond_url(const char *amont, const char *canon, char *out, size_t n)
{
	size_t a = strlen(amont), j = 0;
	if (a >= n)
		return -1;
	memcpy(out, amont, a);
	j = a;
	for (const char *s = canon; *s; s++) {
		if (*s == ' ') {
			if (j + 3 >= n)
				return -1;
			memcpy(out + j, "%20", 3);
			j += 3;
		} else {
			if (j + 1 >= n)
				return -1;
			out[j++] = *s;
		}
	}
	out[j] = '\0';
	return 0;
}

int mh_fond_reecrire(const char *in, size_t n, mh_buf *out)
{
	const size_t la = strlen(MH_FOND_AMONT);
	size_t i = 0;
	while (i < n) {
		const char *t = nullptr;
		for (size_t j = i; j + la <= n; j++)
			if (in[j] == 'h' && !memcmp(in + j, MH_FOND_AMONT, la)) {
				t = in + j;
				break;
			}
		if (!t) {
			mh_buf_put(out, in + i, n - i);
			break;
		}
		mh_buf_put(out, in + i, (size_t)(t - (in + i)));
		mh_buf_puts(out, MH_FOND_LOCAL);
		i = (size_t)(t - in) + la;
	}
	return mh_buf_failed(out) ? -1 : 0;
}

bool mh_fond_reglage_lire(const char *txt, size_t n, bool *actif)
{
	json_error_t e;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, &e);
	json_t *en = json_is_object(v) ? json_object_get(v, "enabled") : nullptr;
	bool ok = json_is_boolean(en);
	if (ok)
		*actif = json_is_true(en);
	json_decref(v);
	return ok;
}

/* ------------------------------------------------------------------ configuration de service */

static mh_fond_cfg service;
static pthread_once_t service_une_fois = PTHREAD_ONCE_INIT;

static int recuperer_service(const char *url, int delai_s, size_t max_body, int *status, mh_buf *resp)
{
	return mh_meteo_get(url, delai_s, max_body, status, resp);
}

/* Entier de l'environnement entre lo et hi, sinon la valeur par défaut (avec un avertissement). */
static int64_t env_entier(const char *nom, int64_t lo, int64_t hi, int64_t defaut)
{
	const char *v = getenv(nom);
	if (!v || !*v)
		return defaut;
	char *fin = nullptr;
	errno = 0;
	long long x = strtoll(v, &fin, 10);
	if (errno || !fin || *fin || x < lo || x > hi) {
		mh_warn("fond de carte : %s invalide (%lld à %lld attendu), valeur par défaut %" PRId64, nom, (long long)lo,
			(long long)hi, defaut);
		return defaut;
	}
	return (int64_t)x;
}

/* « http://127.0.0.1:PORT » exactement (port 1 à 65535), pour les essais. */
static bool amont_essai_ok(const char *v)
{
	const char *p = "http://127.0.0.1:";
	size_t lp = strlen(p), n = strlen(v);
	if (n <= lp || n > lp + 5 || memcmp(v, p, lp) != 0 || v[lp] == '0')
		return false;
	long port = 0;
	for (size_t i = lp; i < n; i++) {
		if (v[i] < '0' || v[i] > '9')
			return false;
		port = port * 10 + (v[i] - '0');
	}
	return port >= 1 && port <= 65535;
}

static void lire_service(void)
{
	mh_fond_cfg *c = &service;
	memset(c, 0, sizeof *c);
	const char *d = getenv("MH_FOND_CARTE_DIR");
	if (!d || !*d)
		d = "/var/lib/hub/fond-carte";
	if (d[0] != '/' || strlen(d) >= sizeof c->dir - 80) {
		mh_warn("fond de carte : MH_FOND_CARTE_DIR doit être un chemin absolu court : pas de cache");
	} else {
		snprintf(c->dir, sizeof c->dir, "%s", d);
		size_t l = strlen(c->dir);
		while (l > 1 && c->dir[l - 1] == '/')
			c->dir[--l] = '\0';
	}
	c->plafond = (uint64_t)env_entier("MH_FOND_CARTE_MO", 1, 65536, 512) * 1024u * 1024u;
	c->duree_s = env_entier("MH_FOND_CARTE_JOURS", 1, 365, 30) * 86400;
	snprintf(c->amont, sizeof c->amont, "%s", MH_FOND_AMONT);
	const char *e = getenv("MH_FOND_CARTE_AMONT_ESSAI");
	if (e && *e) {
		if (amont_essai_ok(e)) {
			snprintf(c->amont, sizeof c->amont, "%s/", e);
			mh_warn("fond de carte : amont d'essai %s (MH_FOND_CARTE_AMONT_ESSAI)", c->amont);
		} else {
			mh_warn("fond de carte : MH_FOND_CARTE_AMONT_ESSAI refusé (http://127.0.0.1:PORT seulement), ignoré");
		}
	}
	c->recuperer = recuperer_service;
}

const mh_fond_cfg *mh_fond_cfg_service(void)
{
	pthread_once(&service_une_fois, lire_service);
	return &service;
}

/* ------------------------------------------------------------------ cache sur disque */

static pthread_mutex_t verrou = PTHREAD_MUTEX_INITIALIZER;
static bool compte_fait;
static char compte_dir[512];
static uint64_t compte;
static atomic_uint tmp_n;

/* Nom du fichier : empreinte SHA-256 du chemin canonique, en hexadécimal, « .bin ». */
static bool nom_cache(const mh_fond_cfg *cfg, const char *canon, char *out, size_t n)
{
	unsigned char h[32];
	unsigned int hl = 0;
	if (EVP_Digest(canon, strlen(canon), h, &hl, EVP_sha256(), nullptr) != 1 || hl != 32)
		return false;
	char hex[65];
	for (size_t i = 0; i < 32; i++)
		snprintf(hex + 2 * i, 3, "%02x", h[i]);
	int w = snprintf(out, n, "%s/%s.bin", cfg->dir, hex);
	return w > 0 && (size_t)w < n;
}

static bool nom_de_cache(const char *s)
{
	size_t n = strlen(s);
	if (n != 68 || strcmp(s + 64, ".bin") != 0)
		return false;
	for (size_t i = 0; i < 64; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f')))
			return false;
	return true;
}

typedef struct {
	char nom[69];
	uint64_t octets;
	int64_t quand;
} entree;

/* Fichiers du cache (nullptr si le dossier ne se lit pas). Verrou tenu. */
static entree *lister(const char *dir, size_t *n, uint64_t *total)
{
	*n = 0;
	*total = 0;
	DIR *d = opendir(dir);
	if (!d)
		return nullptr;
	entree *t = nullptr;
	size_t cap = 0;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!nom_de_cache(e->d_name))
			continue;
		struct stat st;
		if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
			continue;
		if (*n == cap) {
			size_t nc = cap ? cap * 2 : 256;
			entree *x = realloc(t, nc * sizeof *x);
			if (!x)
				break;
			t = x;
			cap = nc;
		}
		memcpy(t[*n].nom, e->d_name, 69); /* 68 signes et le zéro (nom_de_cache) */
		t[*n].octets = (uint64_t)st.st_size;
		t[*n].quand = (int64_t)st.st_mtime;
		*total += (uint64_t)st.st_size;
		(*n)++;
	}
	closedir(d);
	if (!t)
		t = calloc(1, sizeof *t);
	return t;
}

static int plus_vieux(const void *a, const void *b)
{
	const entree *x = a, *y = b;
	return x->quand < y->quand ? -1 : x->quand > y->quand ? 1 : strcmp(x->nom, y->nom);
}

/* Compte du dossier, fait une fois (ou après un changement de dossier). Verrou tenu. */
static void compter(const mh_fond_cfg *cfg)
{
	if (compte_fait && !strcmp(compte_dir, cfg->dir))
		return;
	size_t n;
	uint64_t total;
	entree *t = lister(cfg->dir, &n, &total);
	free(t);
	compte = total;
	snprintf(compte_dir, sizeof compte_dir, "%s", cfg->dir);
	compte_fait = true;
}

/* Au-delà du plafond : les plus vieux fichiers sont effacés jusqu'à 90 % du plafond. Verrou tenu. */
static void elaguer(const mh_fond_cfg *cfg)
{
	if (compte <= cfg->plafond)
		return;
	size_t n;
	uint64_t total;
	entree *t = lister(cfg->dir, &n, &total);
	if (!t)
		return;
	qsort(t, n, sizeof *t, plus_vieux);
	uint64_t cible = cfg->plafond / 10 * 9;
	size_t efface = 0;
	for (size_t i = 0; i < n && total > cible; i++) {
		char p[600];
		int w = snprintf(p, sizeof p, "%s/%s", cfg->dir, t[i].nom);
		if (w <= 0 || (size_t)w >= sizeof p)
			continue;
		if (unlink(p) == 0) {
			total -= t[i].octets;
			efface++;
		}
	}
	free(t);
	compte = total;
	mh_log(MH_LOG_INFO, "fond de carte : cache au plafond, %zu fichier(s) effacé(s), %" PRIu64 " octets gardés",
	       efface, total);
}

uint64_t mh_fond_cache_octets(const mh_fond_cfg *cfg)
{
	pthread_mutex_lock(&verrou);
	compter(cfg);
	uint64_t v = compte;
	pthread_mutex_unlock(&verrou);
	return v;
}

void mh_fond_cache_oublier(void)
{
	pthread_mutex_lock(&verrou);
	compte_fait = false;
	compte = 0;
	compte_dir[0] = '\0';
	pthread_mutex_unlock(&verrou);
}

/* Lit le fichier du cache : 1 frais, 0 périmé, -1 absent ou illisible. */
static int lire_cache(const mh_fond_cfg *cfg, const char *chemin, mh_buf *corps)
{
	int fd = open(chemin, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return -1;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (uint64_t)st.st_size > MH_FOND_CORPS_MAX) {
		close(fd);
		return -1;
	}
	mh_buf_reset(corps);
	char tmp[65536];
	ssize_t r;
	while ((r = read(fd, tmp, sizeof tmp)) > 0)
		mh_buf_put(corps, tmp, (size_t)r);
	close(fd);
	if (r < 0 || mh_buf_failed(corps) || corps->len != (size_t)st.st_size) {
		mh_buf_reset(corps);
		return -1;
	}
	/* Pas time() : en retard de quelques millisecondes sur la date d'un fichier, il lui donnerait un âge négatif
	 * au changement de seconde, et la tuile serait redemandée. */
	struct timespec t = {0};
	(void)clock_gettime(CLOCK_REALTIME, &t);
	int64_t age = (int64_t)t.tv_sec - (int64_t)st.st_mtime;
	return age >= 0 && age < cfg->duree_s ? 1 : 0;
}

static void ecrire_cache(const mh_fond_cfg *cfg, const char *chemin, const mh_buf *corps)
{
	char tmp[600];
	int w = snprintf(tmp, sizeof tmp, "%s/.tmp-%ld-%u", cfg->dir, (long)getpid(), atomic_fetch_add(&tmp_n, 1));
	if (w <= 0 || (size_t)w >= sizeof tmp)
		return;
	/* Sous la réserve du disque, la carte est servie sans être gardée. */
	if (!mh_reserve_permet(tmp, corps->len))
		return;
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	/* Dossier absent : créé (privé, 0700), son parent doit exister. */
	if (fd < 0 && errno == ENOENT && mkdir(cfg->dir, 0700) == 0)
		fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		static atomic_bool dit;
		if (!atomic_exchange(&dit, true))
			mh_warn("fond de carte : cache %s inutilisable (%s), les morceaux de carte ne sont pas gardés",
				cfg->dir, strerror(errno));
		return;
	}
	size_t fait = 0;
	while (fait < corps->len) {
		ssize_t r = write(fd, corps->data + fait, corps->len - fait);
		if (r <= 0)
			break;
		fait += (size_t)r;
	}
	bool ok = fait == corps->len;
	if (close(fd) != 0)
		ok = false;
	pthread_mutex_lock(&verrou);
	compter(cfg);
	struct stat ancien;
	uint64_t avant = lstat(chemin, &ancien) == 0 && S_ISREG(ancien.st_mode) ? (uint64_t)ancien.st_size : 0;
	if (ok && rename(tmp, chemin) == 0) {
		compte = compte - (avant <= compte ? avant : compte) + corps->len;
		elaguer(cfg);
	} else {
		(void)unlink(tmp);
	}
	pthread_mutex_unlock(&verrou);
}

mh_fond_res mh_fond_servir(const mh_fond_cfg *cfg, const char *p, size_t n, mh_buf *corps, const char **mime,
			   bool *du_cache)
{
	char canon[MH_FOND_CHEMIN_MAX];
	mh_fond_genre g;
	if (du_cache)
		*du_cache = false;
	if (!mh_fond_chemin(p, n, canon, &g))
		return MH_FOND_REFUSE;
	*mime = mh_fond_mime(g);
	char fichier[600];
	bool cache = cfg->dir[0] && nom_cache(cfg, canon, fichier, sizeof fichier);
	int etat = cache ? lire_cache(cfg, fichier, corps) : -1;
	if (etat == 1) {
		if (du_cache)
			*du_cache = true;
		return MH_FOND_OK;
	}
	char url[MH_FOND_CHEMIN_MAX + 128];
	if (mh_fond_url(cfg->amont, canon, url, sizeof url) != 0)
		return MH_FOND_REFUSE;
	mh_buf brut;
	mh_buf_init(&brut, MH_FOND_CORPS_MAX);
	int st = 0;
	int rc = cfg->recuperer(url, MH_FOND_DELAI_S, MH_FOND_CORPS_MAX, &st, &brut);
	bool bon = rc == 0 && st == 200 && !mh_buf_failed(&brut) && brut.len > 0 && brut.len <= MH_FOND_CORPS_MAX;
	if (bon) {
		mh_buf_reset(corps);
		bool json = g == MH_FOND_STYLE || g == MH_FOND_TILEJSON;
		if (json ? mh_fond_reecrire(brut.data, brut.len, corps) != 0 : (mh_buf_put(corps, brut.data, brut.len),
										  mh_buf_failed(corps)))
			bon = false;
	}
	mh_buf_free(&brut);
	if (bon) {
		if (cache)
			ecrire_cache(cfg, fichier, corps);
		return MH_FOND_OK;
	}
	/* Amont muet : la copie périmée sert encore (carte hors ligne). */
	if (etat == 0) {
		if (du_cache)
			*du_cache = true;
		return MH_FOND_OK;
	}
	mh_buf_reset(corps);
	if (rc == 0 && st == 404)
		return MH_FOND_ABSENT;
	mh_warn("fond de carte : amont injoignable ou réponse refusée (%s : code %d, statut %d)", canon, rc, st);
	return MH_FOND_INJOIGNABLE;
}
