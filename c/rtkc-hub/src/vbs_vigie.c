/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Vigie du VBS : fonctions pures et cache des décisions de vbsd (voir vbs_vigie.h).
 * Écrit en salle blanche à partir de la fiche d'interface de vbsd, sans lecture de son code.
 */
#include <jansson.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_geo.h"
#include "vbs_vigie.h"

#include "mh_common.h"

bool mh_vbsv_reglage_lire(const char *txt, size_t n, bool *actif)
{
	if (!txt || n == 0 || n > MH_VBSV_REGLAGE_MAX || memchr(txt, '\0', n))
		return false;
	json_error_t e;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = false;
	if (json_is_object(v)) {
		json_t *a = json_object_get(v, "enabled");
		if (json_is_boolean(a)) {
			*actif = json_is_true(a);
			ok = true;
		}
	}
	json_decref(v);
	return ok;
}

/* Sens des règles d'après la fiche d'interface (§ 2 A) : un code stable, à la différence du motif. */
const char *mh_vbsv_regle_texte(const char *rule)
{
	static const struct {
		const char *r, *t;
	} R[] = {
		{"R0", "pas assez de bases fiables autour, ou grappe impossible à former"},
		{"R1", "zone déjà couverte par une base proche : la base la plus proche suffit"},
		{"R2", "grappe homogène, ou base de la grappe inutilisable (bandes GPS, micrologiciel)"},
		{"R3", "grappe de récepteurs F9P seulement : jamais servie"},
		{"R4", "grappe mixte (plusieurs familles de récepteurs) : jamais servie"},
		{"R5", "base la plus proche hors de toute enveloppe de service"},
	};
	if (!rule)
		return nullptr;
	for (size_t i = 0; i < sizeof R / sizeof R[0]; i++)
		if (!strcmp(rule, R[i].r))
			return R[i].t;
	return nullptr;
}

void mh_vbsv_cell_free(mh_vbsv_cell *c)
{
	if (!c)
		return;
	free(c->tile);
	free(c->rule);
	free(c->reason);
	memset(c, 0, sizeof *c);
}

/* Copie d'au plus `max` octets d'un texte UTF-8, coupée au début d'un caractère. */
static char *dup_cut(const char *s, size_t max)
{
	size_t n = s ? strlen(s) : 0;
	if (n > max) {
		n = max;
		while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)
			n--;
	}
	char *o = malloc(n + 1);
	if (!o)
		return nullptr;
	if (n)
		memcpy(o, s, n);
	o[n] = 0;
	return o;
}

int mh_vbsv_cell_from_decision(const mh_vbs_decision *d, mh_vbsv_cell *out)
{
	memset(out, 0, sizeof *out);
	if (!d || !d->tile || !d->tile[0])
		return -1;
	out->tile = dup_cut(d->tile, 64);
	out->rule = dup_cut(d->rule ? d->rule : "", 16);
	out->reason = dup_cut(d->reason ? d->reason : "", MH_VBSV_TEXTE_MAX);
	if (!out->tile || !out->rule || !out->reason) {
		mh_vbsv_cell_free(out);
		return -1;
	}
	out->served = d->served;
	out->has_staid = d->has_staid;
	out->staid = d->staid;
	out->has_centre = d->has_clat && d->has_clon && isfinite(d->centre_lat) && isfinite(d->centre_lon) &&
			  fabs(d->centre_lat) <= 90.0 && fabs(d->centre_lon) <= 180.0;
	out->clat = out->has_centre ? d->centre_lat : 0.0;
	out->clon = out->has_centre ? d->centre_lon : 0.0;
	out->has_nearest = d->has_nearest && isfinite(d->nearest_km);
	out->nearest_km = out->has_nearest ? d->nearest_km : 0.0;
	return 0;
}

int mh_vbsv_cell_copy(const mh_vbsv_cell *src, mh_vbsv_cell *out)
{
	*out = *src;
	out->tile = dup_cut(src->tile, 64);
	out->rule = dup_cut(src->rule, 16);
	out->reason = dup_cut(src->reason, MH_VBSV_TEXTE_MAX);
	if (!out->tile || !out->rule || !out->reason) {
		mh_vbsv_cell_free(out);
		return -1;
	}
	return 0;
}

double mh_vbsv_arrondi_km(double km)
{
	return isfinite(km) ? round(km * 10.0) / 10.0 : km;
}

double mh_vbsv_distance_km(double lat1, double lon1, double lat2, double lon2)
{
	if (!isfinite(lat1) || !isfinite(lon1) || !isfinite(lat2) || !isfinite(lon2) || fabs(lat1) > 90.0 ||
	    fabs(lat2) > 90.0 || fabs(lon1) > 180.0 || fabs(lon2) > 180.0)
		return NAN;
	gc_ecef a = gc_llh_to_ecef((gc_llh){lat1, lon1, 0.0}), b = gc_llh_to_ecef((gc_llh){lat2, lon2, 0.0});
	double e = 0.0, n = 0.0;
	gc_enu_delta(a, b, &e, &n, nullptr);
	return sqrt(e * e + n * n) / 1000.0;
}

/* ------------------------------------------------------------------ causes de repli */

static bool lire_reel(const char *s, size_t n, double *out)
{
	char b[64];
	if (n == 0 || n >= sizeof b)
		return false;
	memcpy(b, s, n);
	b[n] = 0;
	char *e;
	double v = strtod(b, &e);
	if (e == b || *e || !isfinite(v))
		return false;
	*out = v;
	return true;
}

bool mh_vbsv_fenetre_lire(const char *txt, size_t n, mh_vbsv_fenetre *f)
{
	memset(f, 0, sizeof *f);
	if (!txt || n == 0 || n > MH_VBSV_FENETRE_MAX || memchr(txt, '\0', n))
		return false;
	/* sous_vbs : la dernière clé de premier niveau était « vbs: ». Un élément de liste (« - ») n'ouvre
	 * le bloc que sous elle : celui d'une autre liste (avant toute clé ou sous une autre clé) est
	 * ignoré, sinon son « port: » serait pris pour celui de vbsd. */
	bool in_block = false, done = false, sous_vbs = false;
	size_t i = 0;
	while (i < n && !done) {
		const char *e = memchr(txt + i, '\n', n - i);
		size_t ll = e ? (size_t)(e - (txt + i)) : n - i;
		const char *l = txt + i;
		i += ll + (e ? 1 : 0);
		/* commentaire, espaces de fin, retour chariot */
		const char *h = memchr(l, '#', ll);
		if (h)
			ll = (size_t)(h - l);
		while (ll && (l[ll - 1] == ' ' || l[ll - 1] == '\t' || l[ll - 1] == '\r'))
			ll--;
		size_t a = 0;
		while (a < ll && (l[a] == ' ' || l[a] == '\t'))
			a++;
		if (a == ll)
			continue;
		bool item = a + 1 < ll && l[a] == '-' && (l[a + 1] == ' ' || l[a + 1] == '\t');
		if (item) {
			if (!sous_vbs) {
				in_block = false;
				continue;
			}
			if (in_block && (f->has_min || f->has_max || f->host[0])) {
				done = true; /* second bloc : seul le premier compte */
				break;
			}
			in_block = true;
			a += 2;
			while (a < ll && (l[a] == ' ' || l[a] == '\t'))
				a++;
		} else if (a == 0) {
			/* clé de premier niveau : « vbs: » ouvre le bloc (liste ou objet), toute autre le ferme */
			if (f->has_min || f->has_max || f->host[0]) {
				done = true;
				break;
			}
			sous_vbs = in_block = ll >= 4 && !memcmp(l, "vbs:", 4);
			continue;
		}
		if (!in_block)
			continue;
		const char *k = l + a;
		size_t kl = ll - a;
		const char *c = memchr(k, ':', kl);
		if (!c)
			continue;
		size_t kn = (size_t)(c - k), vs = kn + 1;
		while (vs < kl && (k[vs] == ' ' || k[vs] == '\t'))
			vs++;
		const char *v = k + vs;
		size_t vn = kl - vs;
		if (vn >= 2 && ((v[0] == '"' && v[vn - 1] == '"') || (v[0] == '\'' && v[vn - 1] == '\''))) {
			v++;
			vn -= 2;
		}
		double d;
		if (kn == 4 && !memcmp(k, "host", 4)) {
			bool ok = vn > 0 && vn < sizeof f->host;
			for (size_t j = 0; ok && j < vn; j++)
				ok = (v[j] >= 'a' && v[j] <= 'z') || (v[j] >= 'A' && v[j] <= 'Z') || (v[j] >= '0' && v[j] <= '9') ||
				     v[j] == '.' || v[j] == '-' || v[j] == '_' || v[j] == ':';
			if (ok) {
				memcpy(f->host, v, vn);
				f->host[vn] = 0;
			}
		} else if (kn == 4 && !memcmp(k, "port", 4)) {
			f->has_port = lire_reel(v, vn, &d) && d >= 1 && d <= 65535 && d == floor(d);
			f->port = f->has_port ? (int64_t)d : 0;
		} else if (kn == 10 && !memcmp(k, "vbs_min_km", 10)) {
			f->has_min = lire_reel(v, vn, &f->min_km);
		} else if (kn == 10 && !memcmp(k, "vbs_max_km", 10)) {
			f->has_max = lire_reel(v, vn, &f->max_km);
		} else if (kn == 12 && !memcmp(k, "hysteresis_m", 12)) {
			f->has_hyst = lire_reel(v, vn, &f->hysteresis_m) && f->hysteresis_m >= 0;
		}
	}
	bool ok = f->has_min && f->has_max && f->min_km >= 0 && f->min_km <= f->max_km;
	if (!ok)
		memset(f, 0, sizeof *f);
	return ok;
}

static const struct {
	const char *code, *texte;
} REPLI[MH_VBSV_REPLI_N] = {
	[MH_VBSV_REPLI_SANS_POSITION] = {"no_position",
					 "pas de position : sans GGA, le caster ne peut pas demander une base virtuelle"},
	[MH_VBSV_REPLI_FENETRE_PROCHE] = {"window_below_min",
					  "base la plus proche sous vbs_min_km : le caster sert cette base sans demander à vbsd"},
	[MH_VBSV_REPLI_FENETRE_LOIN] = {"window_above_max",
					"base la plus proche au-delà de vbs_max_km : le caster sert cette base sans demander à vbsd"},
	[MH_VBSV_REPLI_INJOIGNABLE] = {"vbsd_unreachable", "vbsd ne répond pas au hub : arrêté ou injoignable"},
	[MH_VBSV_REPLI_REGLE] = {"vbsd_rule", "vbsd refuse cette cellule (règle et motif de vbsd --decide)"},
	[MH_VBSV_REPLI_SERVABLE] = {"servable_not_served",
				    "vbsd --decide sert cette cellule, mais le rover n'est pas servi : base morte que le cache dit "
				    "vivante, refus lors d'un changement de cellule, plus de place (64 cellules), adresse "
				    "refusée ou début de session ; le hub ne peut pas les distinguer sans le journal de vbsd"},
	[MH_VBSV_REPLI_INCONNUE] = {"unknown", "cause inconnue : décision de vbsd indisponible"},
};

mh_vbsv_repli mh_vbsv_repli_cause(bool has_pos, bool has_near, double near_km, const mh_vbsv_fenetre *f,
				  int joignable, int decision)
{
	if (!has_pos)
		return MH_VBSV_REPLI_SANS_POSITION;
	if (f && has_near && isfinite(near_km)) {
		if (near_km < f->min_km)
			return MH_VBSV_REPLI_FENETRE_PROCHE;
		if (near_km > f->max_km)
			return MH_VBSV_REPLI_FENETRE_LOIN;
	}
	if (joignable == 0)
		return MH_VBSV_REPLI_INJOIGNABLE;
	if (decision == 0)
		return MH_VBSV_REPLI_REGLE;
	if (decision == 1)
		return MH_VBSV_REPLI_SERVABLE;
	return MH_VBSV_REPLI_INCONNUE;
}

const char *mh_vbsv_repli_code(mh_vbsv_repli r)
{
	return (unsigned)r < MH_VBSV_REPLI_N ? REPLI[r].code : "unknown";
}

const char *mh_vbsv_repli_texte(mh_vbsv_repli r)
{
	return (unsigned)r < MH_VBSV_REPLI_N ? REPLI[r].texte : REPLI[MH_VBSV_REPLI_INCONNUE].texte;
}

bool mh_vbsv_reponse_ntrip(const char *s, size_t n)
{
	static const char *const P[] = {"SOURCETABLE 200", "HTTP/1.0 200", "HTTP/1.1 200", "ICY 200"};
	for (size_t i = 0; i < sizeof P / sizeof P[0]; i++) {
		size_t l = strlen(P[i]);
		if (n >= l && !memcmp(s, P[i], l))
			return true;
	}
	return false;
}

/* ------------------------------------------------------------------ cache */

typedef struct {
	bool used;
	int64_t klat, klon; /* micro-degrés, comme l'argument passé à vbsd (%.6f) */
	mh_vbsv_gen gen;
	int64_t at_ms, used_ms;
	mh_vbsv_cell cell;
} entry;

static entry cache[MH_VBSV_CACHE_MAX];
static uint64_t epoque; /* sous le verrou */
static pthread_mutex_t verrou = PTHREAD_MUTEX_INITIALIZER;

static bool key(double lat, double lon, int64_t *a, int64_t *b)
{
	if (!isfinite(lat) || !isfinite(lon) || fabs(lat) > 90.0 || fabs(lon) > 180.0)
		return false;
	*a = (int64_t)llround(lat * 1e6);
	*b = (int64_t)llround(lon * 1e6);
	return true;
}

bool mh_vbsv_cache_get(double lat, double lon, const mh_vbsv_gen *g, int64_t now_ms, mh_vbsv_cell *out)
{
	int64_t a, b;
	if (!key(lat, lon, &a, &b))
		return false;
	bool hit = false;
	pthread_mutex_lock(&verrou);
	for (size_t i = 0; i < MH_VBSV_CACHE_MAX; i++) {
		entry *e = &cache[i];
		if (!e->used || e->klat != a || e->klon != b)
			continue;
		if (memcmp(&e->gen, g, sizeof *g) != 0 || now_ms - e->at_ms > (int64_t)MH_VBSV_TTL_S * 1000 ||
		    now_ms < e->at_ms) {
			/* fichiers de vbsd changés ou décision trop vieille : effacée */
			mh_vbsv_cell_free(&e->cell);
			memset(e, 0, sizeof *e);
			break;
		}
		if (mh_vbsv_cell_copy(&e->cell, out) == 0) {
			e->used_ms = now_ms;
			hit = true;
		}
		break;
	}
	pthread_mutex_unlock(&verrou);
	return hit;
}

uint64_t mh_vbsv_cache_epoque(void)
{
	pthread_mutex_lock(&verrou);
	uint64_t e = epoque;
	pthread_mutex_unlock(&verrou);
	return e;
}

int mh_vbsv_cache_put(uint64_t ep, double lat, double lon, const mh_vbsv_gen *g, int64_t now_ms, const mh_vbsv_cell *c)
{
	int64_t a, b;
	if (!key(lat, lon, &a, &b))
		return 0;
	mh_vbsv_cell cp;
	if (mh_vbsv_cell_copy(c, &cp) != 0)
		return -1;
	pthread_mutex_lock(&verrou);
	if (ep != epoque) {
		/* vidé (extinction) depuis le début de la requête : rien n'est remis */
		pthread_mutex_unlock(&verrou);
		mh_vbsv_cell_free(&cp);
		return 1;
	}
	size_t pick = MH_VBSV_CACHE_MAX;
	for (size_t i = 0; i < MH_VBSV_CACHE_MAX && pick == MH_VBSV_CACHE_MAX; i++)
		if (cache[i].used && cache[i].klat == a && cache[i].klon == b)
			pick = i;
	for (size_t i = 0; i < MH_VBSV_CACHE_MAX && pick == MH_VBSV_CACHE_MAX; i++)
		if (!cache[i].used)
			pick = i;
	if (pick == MH_VBSV_CACHE_MAX) {
		/* plein : la moins récemment servie part */
		pick = 0;
		for (size_t i = 1; i < MH_VBSV_CACHE_MAX; i++)
			if (cache[i].used_ms < cache[pick].used_ms)
				pick = i;
	}
	entry *e = &cache[pick];
	mh_vbsv_cell_free(&e->cell);
	*e = (entry){.used = true, .klat = a, .klon = b, .gen = *g, .at_ms = now_ms, .used_ms = now_ms, .cell = cp};
	pthread_mutex_unlock(&verrou);
	return 0;
}

size_t mh_vbsv_cache_clear(void)
{
	size_t n = 0;
	pthread_mutex_lock(&verrou);
	epoque++;
	for (size_t i = 0; i < MH_VBSV_CACHE_MAX; i++)
		if (cache[i].used) {
			mh_vbsv_cell_free(&cache[i].cell);
			memset(&cache[i], 0, sizeof cache[i]);
			n++;
		}
	pthread_mutex_unlock(&verrou);
	return n;
}

size_t mh_vbsv_cache_count(void)
{
	size_t n = 0;
	pthread_mutex_lock(&verrou);
	for (size_t i = 0; i < MH_VBSV_CACHE_MAX; i++)
		n += cache[i].used;
	pthread_mutex_unlock(&verrou);
	return n;
}
