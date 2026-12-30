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
/* Une semaine plus tard à la même heure, un satellite est à des centaines ou des milliers de kilomètres : les
 * distances mesurées ne désignent plus un même point. À la bonne date, elles s'accordent à moins de 200 m. */
#define ECART_M 1000.0
#define MESURES_MAX 96
#define INCONNUES (3 + GC_N_CONSTELLATIONS)
#define JUGEES_MAX 40          /* époques jugées */
#define EPOQUES_BITS 11        /* époques examinées au plus : 2048 */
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

void mh_ppk_dire_date(const mh_ppk_date *d, char *err, size_t el)
{
	char j[16], autre[16];
	size_t n = strlen(err);
	while (n > 0 && (err[n - 1] == ' ' || err[n - 1] == ':')) /* pas de détail à la suite du texte */
		n--;
	(void)mh_ppk_jour(d->debut_unix, j);
	if (d->deux_semaines && d->source == MH_PPK_SUPPOSEE && d->n_essayees == 2)
		snprintf(err + n, el - n,
			 " (journal enregistré autour d'un changement de semaine, qui admet deux dates : essayé au %s et au %s)",
			 mh_ppk_jour(d->essayees[0], autre), mh_ppk_jour(d->essayees[1], j));
	else if (d->source == MH_PPK_SUPPOSEE)
		snprintf(err + n, el - n,
			 " (date supposée du journal, qui ne la porte pas : %s ; si ce n'est pas la bonne, déposer à "
			 "nouveau avec near=AAAA-MM-JJ)",
			 j);
	else
		snprintf(err + n, el - n, " (journal du %s, date %s)", j,
			 d->source == MH_PPK_DEMANDE ? "donnée avec la demande" : "lue dans le journal");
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
	out->confirmee = combien == 1;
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

typedef struct {
	int sys;
	double sat[3], d; /* satellite à l'émission, distance mesurée, horloge du satellite retirée */
	bool garde;
} mesure;

/* Mesures de code d'une époque dont le satellite a une éphéméride à cette date. */
static size_t mesures(const ge_epoch_obs *e, const ge_nav_store *nav, mesure m[MESURES_MAX])
{
	size_t n = 0;
	for (size_t i = 0; i < e->n_sats && n < MESURES_MAX; i++) {
		const ge_sat_obs *o = &e->sats[i];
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
		mesure x = {.sys = (int)o->sat.sys, .d = g->code + GC_C * st.clk, .garde = true};
		memcpy(x.sat, st.pos, sizeof x.sat);
		if (isfinite(x.d) && isfinite(x.sat[0]) && isfinite(x.sat[1]) && isfinite(x.sat[2]) && ge_norm(x.sat) > 1e7)
			m[n++] = x;
	}
	return n;
}

/* Résout a·x = b (pivot partiel) ; faux si la géométrie ne le permet pas. */
static bool resoudre(double a[INCONNUES][INCONNUES + 1], int n, double x[INCONNUES])
{
	for (int c = 0; c < n; c++) {
		int p = c;
		for (int l = c + 1; l < n; l++)
			if (fabs(a[l][c]) > fabs(a[p][c]))
				p = l;
		if (!(fabs(a[p][c]) > 1e-9))
			return false;
		for (int k = c; p != c && k <= n; k++) {
			double t = a[c][k];
			a[c][k] = a[p][k];
			a[p][k] = t;
		}
		for (int l = c + 1; l < n; l++) {
			double f = a[l][c] / a[c][c];
			for (int k = c; k <= n; k++)
				a[l][k] -= f * a[c][k];
		}
	}
	for (int l = n - 1; l >= 0; l--) {
		x[l] = a[l][n];
		for (int k = l + 1; k < n; k++)
			x[l] -= a[l][k] * x[k];
		x[l] /= a[l][l];
	}
	return true;
}

typedef enum { INCONNU, JUSTE, FAUX } avis;

/* Position et horloges (une par constellation) par moindres carrés sur le code. *reste : le plus grand
 * écart d'une mesure ; faux si le calcul n'aboutit pas à un point de la Terre ou au-dessus. */
static bool ajuster(const mesure *m, size_t n, const int col[GC_N_CONSTELLATIONS], int ni, const double depart[3],
		    double *reste)
{
	double p[3] = {depart[0], depart[1], depart[2]}, h[INCONNUES] = {0};
	bool fini = false;
	for (int tour = 0; tour < 20 && !fini; tour++) {
		double a[INCONNUES][INCONNUES + 1] = {0}, x[INCONNUES] = {0};
		for (size_t i = 0; i < n; i++) {
			if (!m[i].garde)
				continue;
			double e[3], l[INCONNUES] = {0};
			double r = m[i].d - ge_geometric_range(p, m[i].sat, e, nullptr) - h[col[m[i].sys]];
			for (int k = 0; k < 3; k++)
				l[k] = -e[k];
			l[col[m[i].sys]] = 1.0;
			for (int u = 0; u < ni; u++) {
				for (int v = 0; v < ni; v++)
					a[u][v] += l[u] * l[v];
				a[u][ni] += l[u] * r;
			}
		}
		if (!resoudre(a, ni, x))
			return false;
		for (int k = 0; k < 3; k++)
			p[k] += x[k];
		for (int k = 3; k < ni; k++)
			h[k] += x[k];
		if (!isfinite(ge_norm(p)))
			return false;
		fini = fabs(x[0]) + fabs(x[1]) + fabs(x[2]) < 1.0;
	}
	if (!fini || ge_norm(p) < 6.3e6)
		return false;
	double haut = ge_geodetic_from_ecef(p).h;
	*reste = 0.0;
	for (size_t i = 0; i < n; i++) {
		double r = m[i].garde ? fabs(m[i].d - ge_geometric_range(p, m[i].sat, nullptr, nullptr) - h[col[m[i].sys]]) : 0.0;
		if (r > *reste)
			*reste = r;
	}
	return haut > -5e3 && haut < 1e5;
}

/* Colonne de l'horloge de chaque constellation gardée ; rend le nombre d'inconnues. */
static int colonnes(const mesure *m, size_t n, int col[GC_N_CONSTELLATIONS])
{
	int ni = 3;
	for (int s = 0; s < GC_N_CONSTELLATIONS; s++) {
		bool la = false;
		for (size_t i = 0; i < n; i++)
			la = la || (m[i].garde && m[i].sys == s);
		col[s] = la ? ni++ : 0;
	}
	return ni;
}

/* Une époque : les distances mesurées désignent-elles un même point ? Il faut une mesure de plus que
 * d'inconnues. Un quart des satellites au plus, trois au plus, peut être écarté (satellite en panne). */
static avis juger(const ge_epoch_obs *e, const ge_nav_store *nav, const double depart[3])
{
	mesure m[MESURES_MAX] = {0};
	size_t n = mesures(e, nav, m);
	int col[GC_N_CONSTELLATIONS], ni = colonnes(m, n, col);
	double reste;
	if (n <= (size_t)ni)
		return INCONNU;
	if (ajuster(m, n, col, ni, depart, &reste) && reste < ECART_M)
		return JUSTE;
	for (size_t ote = 1; ote <= 3 && ote * 4 <= n; ote++) {
		/* Celui sans lequel les autres s'accordent le mieux. */
		size_t meilleur = n;
		double min = INFINITY;
		for (size_t i = 0; i < n; i++) {
			if (!m[i].garde)
				continue;
			m[i].garde = false;
			ni = colonnes(m, n, col);
			/* Écarter jusqu'à n'avoir plus rien à vérifier rendrait juste n'importe quoi. */
			if (n - ote >= (size_t)ni + 2 && ajuster(m, n, col, ni, depart, &reste) && reste < min)
				min = reste, meilleur = i;
			m[i].garde = true;
		}
		if (meilleur == n)
			return FAUX;
		if (min < ECART_M)
			return JUSTE;
		m[meilleur].garde = false;
	}
	return FAUX;
}

bool mh_ppk_date_plausible(const ge_epoch_obs *e, size_t n, const ge_nav_store *nav, const double depart[3], bool *vue)
{
	size_t justes = 0, faux = 0, pas = (n >> EPOQUES_BITS) + 1;
	/* Ordre des bits renversé : le début, le milieu, les quarts… Un défaut passager ne pèse que sa durée, et un
	 * journal pauvre est jugé là où il peut l'être. */
	for (size_t i = 0; i < (size_t)1 << EPOQUES_BITS && justes + faux < JUGEES_MAX; i++) {
		size_t k = 0;
		for (int b = 0; b < EPOQUES_BITS; b++)
			k |= (i >> b & 1) << (EPOQUES_BITS - 1 - b);
		k *= pas;
		if (k >= n)
			continue;
		avis a = juger(&e[k], nav, depart);
		justes += a == JUSTE;
		faux += a == FAUX;
	}
	*vue = justes + faux > 0;
	return justes >= faux;
}
