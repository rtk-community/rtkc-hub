/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Date d'un journal de rover : voir ppk_date.h. */
#include "ppk_date.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_bits.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_engine/ge_models.h"

#define SEMAINE ((double)GE_WEEK_S)
#define FUTUR_S 3600.0         /* avance admise entre l'horloge du hub et le journal */
#define EPH_ECART_S 21600.0    /* éphéméride à plus de 6 h de l'observation : pas prise en compte */
#define EPH_RETARD_S 900.0     /* délai entre l'émission d'une éphéméride et sa sortie du récepteur */
#define DATES_MAX 8            /* messages datés retenus, pour ne pas couvrir les satellites */
#define MIN_VOIX 2             /* un seul élément ne décide pas */
/* Un satellite se déplace de milliers de kilomètres d'une semaine à la même heure de l'autre ; rover et
 * base voisins, l'écart des distances mesurées reste sous la distance qui les sépare. */
#define ECART_M 250e3
#define N_SYS 4
#define N_PRN 64
#define N_VOIX (N_SYS * N_PRN + DATES_MAX)

typedef struct {
	bool vue;
	int64_t de, a; /* semaines GPS possibles de la première observation */
} voix;

bool mh_date_jour(const char *v, ge_epoch *out, bool *forme)
{
	int y, m, d, n = 0;
	*forme = v && strlen(v) == 10 && isdigit((unsigned char)v[0]) && v[4] == '-' && v[7] == '-' &&
		 isdigit((unsigned char)v[5]) && isdigit((unsigned char)v[8]) &&
		 sscanf(v, "%4d-%2d-%2d%n", &y, &m, &d, &n) == 3 && n == 10;
	if (!*forme)
		return false;
	static const int J[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	bool bis = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
	if (y < 1980 || m < 1 || m > 12 || d < 1 || d > J[m - 1] + (m == 2 && bis))
		return false;
	*out = ge_epoch_from_utc(y, (uint32_t)m, (uint32_t)d, 12, 0, 0.0);
	return true;
}

int mh_ppk_near(const char *v, size_t n, double now_s, double *out, char *err, size_t el)
{
	char t[32];
	bool forme = false, jour = false;
	ge_epoch e;
	if (n > 0 && n < sizeof t && !memchr(v, 0, n)) {
		memcpy(t, v, n);
		t[n] = 0;
		jour = mh_date_jour(t, &e, &forme);
		if (jour) {
			*out = ge_epoch_to_unix_utc(e, nullptr);
		} else if (!forme && strspn(t, "0123456789.") == n && isdigit((unsigned char)t[0])) {
			char *fin;
			*out = strtod(t, &fin);
			forme = *fin == 0;
			jour = forme && *out >= 315964800.0; /* origine du temps GPS */
		}
	}
	if (!forme || !jour) {
		snprintf(err, el, "near : %s", forme ? "date impossible" : "date AAAA-MM-JJ ou secondes Unix attendues");
		return -1;
	}
	/* Un jour désigne midi UTC, et commence 14 h plus tôt à l'est : aujourd'hui y est permis partout. */
	if (*out > now_s + (strchr(t, '-') ? 26.0 * 3600.0 : FUTUR_S)) {
		snprintf(err, el, "near : date dans le futur");
		return -1;
	}
	return 0;
}

const char *mh_ppk_source_nom(mh_ppk_source s)
{
	return s == MH_PPK_DEMANDE ? "demande" : s == MH_PPK_JOURNAL ? "journal" : "supposée";
}

static uint64_t bits(const uint8_t *p, size_t n, size_t pos, size_t len)
{
	gc_bitreader r;
	uint64_t v = 0;
	gc_br_init(&r, p, n);
	return gc_br_skip(&r, pos) && gc_br_u(&r, len, &v) ? v : UINT64_MAX;
}

/* Heure GPS dans la semaine d'un message MSM (GLONASS : jour et heure de Moscou, non pris), ou -1. */
static double msm_heure(unsigned type, const uint8_t *p, size_t n)
{
	unsigned g = type / 10, k = type % 10;
	if (k < 1 || k > 7 || !(g == 107 || g == 109 || g == 110 || g == 111 || g == 112))
		return -1.0;
	uint64_t ms = bits(p, n, 24, 30);
	if (ms >= 604800000u)
		return -1.0;
	double s = (double)ms / 1000.0 + (g == 112 ? 14.0 : 0.0);
	return s >= SEMAINE ? s - SEMAINE : s;
}

/* Semaines GPS possibles, d'après une éphéméride, de l'observation faite à l'heure s. Le champ
 * « semaine » est celle de l'émission ou, chez certains émetteurs, celle de l'heure de référence :
 * près du changement de semaine, les deux diffèrent. Rend la case du satellite, ou -1. */
static int eph_semaines(unsigned type, const uint8_t *p, size_t n, double s, int64_t semaine_du_jour, int64_t *de,
			int64_t *a)
{
	int sys;
	size_t pos = 18, len;
	int64_t origine = 0;
	switch (type) {
	case 1019: sys = 0, len = 10; break;
	case 1044: sys = 1, len = 10, pos = 446; break;
	case 1045:
	case 1046: sys = 2, len = 12, origine = GE_GST_WEEK0_GPS; break;
	case 1042: sys = 3, len = 13, origine = 1356; break; /* 1er janvier 2006 */
	default: return -1;
	}
	ge_ephemeris e;
	uint64_t brut = bits(p, n, pos, len);
	/* Semaine zéro : récepteur qui ne la connaît pas encore. */
	if (brut == UINT64_MAX || brut == 0 || ge_eph_from_rtcm(p, n, ge_epoch_from_gps(semaine_du_jour, s), &e) != GC_OK)
		return -1;
	int64_t sem = (int64_t)brut + origine;
	if (len == 10)
		sem = ge_eph_resolve_week((int64_t)brut, 10, ge_epoch_from_gps(semaine_du_jour, s));
	double toe;
	ge_epoch_to_gps(ge_eph_toe(&e), nullptr, &toe);
	if (toe - s > SEMAINE / 2.0)
		toe -= SEMAINE;
	else if (toe - s < -SEMAINE / 2.0)
		toe += SEMAINE;
	unsigned prn = ge_eph_sat(&e).prn;
	if (fabs(toe - s) > EPH_ECART_S || prn >= N_PRN)
		return -1;
	*de = sem - (int64_t)floor(fmax(s, toe) / SEMAINE);
	*a = sem - (int64_t)floor(fmin(s - EPH_RETARD_S, toe) / SEMAINE);
	return sys * N_PRN + (int)prn;
}

/* Messages 1013 (paramètres) et 1029 (texte) : jour julien modifié et seconde UTC du jour. */
static bool date_semaine(const uint8_t *p, size_t n, double s, int64_t *sem)
{
	uint64_t jour = bits(p, n, 24, 16), sec = bits(p, n, 40, 17);
	if (jour == UINT64_MAX || sec == UINT64_MAX || jour < 44244 || sec > 86400)
		return false;
	double t = ((double)jour - 44244.0) * 86400.0 + (double)sec; /* 18 s près : négligeable ici */
	*sem = (int64_t)round((t - s) / SEMAINE);
	return fabs(t - s - (double)*sem * SEMAINE) <= EPH_ECART_S;
}

/* Première heure MSM du journal ; -1 : aucune. Puis, au second passage, les voix. */
typedef struct {
	double premiere, s; /* heure de la première observation, et de la dernière lue */
	int64_t tours;      /* changements de semaine depuis la première */
	int64_t semaine_du_jour;
	size_t dates;
	voix *v; /* nullptr : premier passage */
} lecture;

static void lire(lecture *l, const uint8_t *p, size_t n)
{
	unsigned type = gc_msg_type(p, n);
	double s = msm_heure(type, p, n);
	if (s >= 0.0) {
		if (l->premiere < 0.0)
			l->premiere = l->s = s;
		if (s - l->s < -SEMAINE / 2.0)
			l->tours++;
		else if (s - l->s > SEMAINE / 2.0)
			l->tours--;
		l->s = s;
		return;
	}
	if (!l->v)
		return;
	int64_t de, a;
	int k;
	if (type == 1013 || type == 1029) {
		if (l->dates >= DATES_MAX || !date_semaine(p, n, l->s, &de))
			return;
		a = de;
		k = N_SYS * N_PRN + (int)l->dates++;
	} else if ((k = eph_semaines(type, p, n, l->s, l->semaine_du_jour, &de, &a)) < 0) {
		return;
	}
	de -= l->tours;
	a -= l->tours;
	voix *v = &l->v[k];
	/* Même satellite relu : ce que les deux lectures admettent ; sinon la dernière. */
	if (v->vue && v->de <= a && de <= v->a) {
		de = de > v->de ? de : v->de;
		a = a < v->a ? a : v->a;
	}
	*v = (voix){true, de, a};
}

static int parcourir(lecture *l, const uint8_t *b, size_t n)
{
	gc_framer f;
	gc_framer_init(&f);
	int rc = 0;
	for (size_t off = 0; off < n && rc == 0; off += 4096) {
		if (gc_framer_push(&f, b + off, n - off < 4096 ? n - off : 4096) != GC_OK)
			rc = -1;
		gc_frame fr;
		while (rc == 0 && gc_framer_next_frame(&f, &fr) == GC_OK) {
			size_t o, k;
			gc_frame_payload(fr.raw, fr.len, &o, &k);
			lire(l, fr.raw + o, k);
		}
		if (!l->v && l->premiere >= 0.0)
			break;
	}
	gc_framer_free(&f);
	return rc;
}

static size_t compter(const voix *v, int64_t w)
{
	size_t n = 0;
	for (size_t i = 0; i < N_VOIX; i++)
		n += v[i].vue && v[i].de <= w && w <= v[i].a;
	return n;
}

/* Semaines les plus citées : 1 (*w), 2 qui se suivent (*w la première), 0 si le journal ne tranche pas. */
static int depouiller(const voix *v, int64_t *w)
{
	size_t total = 0, meilleur = 0;
	int64_t de = 0, a = 0;
	bool autre = false;
	for (size_t i = 0; i < N_VOIX; i++) {
		total += v[i].vue;
		for (int64_t x = v[i].de; v[i].vue && x <= v[i].a; x++) {
			size_t n = compter(v, x);
			if (n > meilleur) {
				meilleur = n;
				de = a = x;
				autre = false;
			} else if (n == meilleur && x == de - 1 && a == de) {
				de = x;
			} else if (n == meilleur && x == a + 1 && a == de) {
				a = x;
			} else if (n == meilleur && (x < de || x > a)) {
				autre = true;
			}
		}
	}
	if (autre || meilleur < MIN_VOIX || meilleur * 2 <= total)
		return 0;
	*w = de;
	return a == de ? 1 : 2;
}

static double en_unix(int64_t semaine, double s)
{
	return ge_epoch_to_unix_utc(ge_epoch_from_gps(semaine, s), nullptr);
}

/* Semaine de l'heure s la plus proche de `vers`, sans dépasser l'instant présent. */
static int64_t semaine_vers(double vers, double s, double now_s)
{
	int64_t w;
	double t;
	ge_epoch_to_gps(ge_epoch_from_unix_utc(vers, nullptr), &w, &t);
	w += (int64_t)round((t - s) / SEMAINE);
	while (en_unix(w, s) > now_s + FUTUR_S)
		w--;
	return w;
}

const char *mh_ppk_jour(double unix_s, char o[16])
{
	ge_civil c = ge_epoch_to_utc(ge_epoch_from_unix_utc(unix_s, nullptr), nullptr);
	snprintf(o, 16, "%04d-%02u-%02u", (int)(c.y % 10000), c.m % 100, c.d % 100);
	return o;
}

int mh_ppk_dater(const uint8_t *b, size_t n, double now_s, bool a_near, double near_s, mh_ppk_date *out, char *err,
		 size_t el)
{
	*out = (mh_ppk_date){.debut_unix = a_near ? near_s : now_s, .source = a_near ? MH_PPK_DEMANDE : MH_PPK_SUPPOSEE};
	lecture l = {.premiere = -1.0};
	int rc = parcourir(&l, b, n);
	if (rc == 0 && l.premiere < 0.0)
		return 0; /* pas de mesures datables : le décodage le dira */
	voix *v = calloc(N_VOIX, sizeof *v);
	if (rc != 0 || !v) {
		free(v);
		snprintf(err, el, "mémoire");
		return -1;
	}
	double s = l.premiere, t;
	l = (lecture){.premiere = s, .s = s, .v = v};
	ge_epoch_to_gps(ge_epoch_from_unix_utc(now_s, nullptr), &l.semaine_du_jour, &t);
	rc = parcourir(&l, b, n);
	int64_t w = 0;
	int combien = rc == 0 ? depouiller(v, &w) : 0;
	free(v);
	if (rc != 0) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	/* Un journal ne vient pas du futur. */
	while (combien > 0 && en_unix(w + combien - 1, s) > now_s + FUTUR_S)
		combien--;
	int64_t retenue = semaine_vers(a_near ? near_s : now_s, s, now_s);
	if (a_near) {
		if (combien > 0 && (retenue < w || retenue >= w + combien)) {
			char d1[16], d2[16];
			snprintf(err, el,
				 "la date demandée (near) place le journal au %s, mais ses propres messages le datent du %s : "
				 "corriger near, ou le retirer",
				 mh_ppk_jour(en_unix(retenue, s), d1), mh_ppk_jour(en_unix(w + combien - 1, s), d2));
			return -1;
		}
	} else if (combien > 0) {
		retenue = w + combien - 1;
		out->deux_semaines = combien == 2;
		out->source = combien == 1 ? MH_PPK_JOURNAL : MH_PPK_SUPPOSEE;
	}
	out->debut_unix = en_unix(retenue, s);
	return 0;
}

static int cmp(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

/* Une époque : distances mesurées moins distances calculées depuis `pos`, à l'horloge près. */
static void coherence(const ge_epoch_obs *e, const ge_nav_store *nav, const double pos[3], size_t *vus, size_t *faux)
{
	for (int sys = 0; sys < GC_N_CONSTELLATIONS; sys++) {
		double r[N_PRN], t[N_PRN];
		size_t n = 0;
		for (size_t i = 0; i < e->n_sats && n < N_PRN; i++) {
			const ge_sat_obs *o = &e->sats[i];
			if ((int)o->sat.sys != sys)
				continue;
			const ge_obs_signal *g = nullptr;
			for (size_t k = 0; k < o->n_signals && !g; k++)
				if (o->signals[k].has_code && o->signals[k].code > 1e6 && o->signals[k].code < 1e8)
					g = &o->signals[k];
			if (!g)
				continue;
			ge_epoch tx = ge_epoch_add_secs(e->t, -(g->code / GC_C));
			const ge_ephemeris *eph = ge_nav_store_select(nav, o->sat, tx);
			if (!eph)
				continue;
			ge_sat_state st = ge_eph_state(eph, tx);
			double d = g->code + GC_C * st.clk - ge_geometric_range(pos, st.pos, nullptr, nullptr);
			if (isfinite(d))
				r[n] = t[n] = d, n++;
		}
		if (n < 4)
			continue;
		qsort(t, n, sizeof *t, cmp);
		*vus += n;
		for (size_t i = 0; i < n; i++)
			*faux += fabs(r[i] - t[n / 2]) > ECART_M;
	}
}

bool mh_ppk_date_plausible(const ge_epoch_obs *e, size_t n, const ge_nav_store *nav, const double pos[3], bool *vue)
{
	size_t vus = 0, faux = 0;
	for (size_t k = 0; n > 0 && k < 3; k++)
		coherence(&e[(n - 1) * k / 2], nav, pos, &vus, &faux);
	*vue = vus >= 5;
	return faux * 4 < vus || !*vue;
}
