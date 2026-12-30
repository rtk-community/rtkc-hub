/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Calcul PPK complet (src/ppk.c, mh_ppk_compute) : archive de la base et journal du rover simulés, écrits en
 * RTCM 3 comme par de vrais récepteurs, positions rendues comparées à la vérité. Sans réseau ni base de données.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_sim.h"
#include "gnss_engine/ge_stream.h"
#include "ppk.h"

#define PI 3.14159265358979323846
#define SEMAINE 604800.0

static int echecs, controles;

static void verifier(bool ok, const char *quoi)
{
	controles++;
	if (!ok)
		echecs++;
	printf("%s %s\n", ok ? "ok   " : "ÉCHEC", quoi);
}

typedef struct {
	double debut; /* secondes Unix, première mesure */
	double duree, pas;
	uint64_t graine;
	bool quatre;     /* GPS et Galileo, ou avec GLONASS et BeiDou */
	size_t gps, gal; /* satellites gardés au plus (0 : tous) */
	double nord_km;  /* du rover à la base */
	ge_motion trajet;
	/* Éphémérides du journal : GPS seulement, d'heure de référence après cet instant (0 : toutes). */
	double eph_gps_apres;
	bool sans_eph;
	double q;
	/* Satellites en panne chez le rover : les premiers du journal, erreur de distance (code et phase) entre
	 * deux instants comptés du début. */
	size_t pannes;
	double panne_m, panne_de, panne_a;
	bool panne_code_seul;
	double bruit_code_m; /* bruit du code des deux récepteurs (0 : celui du simulateur) */
	double reflet_m;     /* chez le rover, un satellite sur dix à chaque époque : code allongé d'autant au plus */
} cas;

static char racine[] = "/tmp/test-ppk-XXXXXX";

static void trame(mh_buf *o, const uint8_t *p, size_t n)
{
	uint8_t f[GC_MAX_FRAME];
	size_t k = 0;
	if (gc_encode_frame(p, n, f, sizeof f, &k) != GC_OK)
		abort();
	mh_buf_put(o, f, k);
}

static void monde(ge_sim_world *w, const cas *c, bool rover)
{
	ge_sim_config s;
	ge_sim_config_default(&s);
	s.start = ge_epoch_from_unix_utc(c->debut - 7200.0, nullptr);
	s.duration_s = 7200.0 + c->duree;
	s.marker = (ge_geodetic){(45.0 + (rover ? c->nord_km / 111.2 : 0.0)) * PI / 180.0, 3.0 * PI / 180.0, 200.0};
	s.seed = c->graine;
	s.receiver_seed = rover ? 9 : 1;
	s.clk_rcv_s = rover ? 9e-4 : 1e-4;
	if (rover)
		s.motion = c->trajet;
	if (c->bruit_code_m > 0.0)
		s.noise_code = c->bruit_code_m;
	if (c->quatre) {
		s.systems[s.n_systems++] = GC_GLONASS;
		s.systems[s.n_systems++] = GC_BEIDOU;
		s.signals[s.n_signals++] = (ge_sim_signals){GC_GLONASS, {{1, 'C'}, {2, 'C'}}, 2};
		s.signals[s.n_signals++] = (ge_sim_signals){GC_BEIDOU, {{2, 'I'}, {7, 'I'}}, 2};
	}
	if (ge_sim_world_new(w, &s) != GC_OK)
		abort();
}

static void ephemerides(ge_sim_world *w, const cas *c, bool rover, ge_epoch t, mh_buf *o)
{
	size_t n = 0;
	gc_sat sats[256];
	n = ge_nav_store_sats(&w->nav, sats, 256, &n);
	for (size_t i = 0; i < n; i++) {
		const ge_ephemeris *e;
		for (size_t k = 0; (e = ge_nav_store_all(&w->nav, sats[i], k)); k++) {
			uint8_t b[GE_RTCM_MAX_PAYLOAD];
			size_t l = 0;
			double toe = ge_epoch_to_unix_utc(ge_eph_toe(e), nullptr);
			if (rover && (c->sans_eph || (c->eph_gps_apres > 0.0 && (sats[i].sys != GC_GPS || toe < c->eph_gps_apres))))
				continue;
			int rc = GC_NONE;
			if (!e->glonass && fabs(ge_epoch_diff(t, e->k.toe)) <= 4.0 * 3600.0)
				rc = ge_eph_to_rtcm(&e->k, b, sizeof b, &l);
			else if (e->glonass && fabs(ge_epoch_diff(t, e->g.toe)) <= 2700.0)
				rc = ge_eph_to_rtcm_glonass(&e->g, b, sizeof b, &l);
			if (rc == GC_OK)
				trame(o, b, l);
		}
	}
}

/* Garde les mêmes satellites tout du long : les premiers vus de chaque constellation. */
typedef struct {
	gc_sat v[128];
	size_t n;
} liste;

static bool dans(const liste *l, gc_sat s)
{
	for (size_t i = 0; i < l->n; i++)
		if (l->v[i].sys == s.sys && l->v[i].prn == s.prn)
			return true;
	return false;
}

static void choisir(const ge_epoch_obs *e, const cas *c, liste *l)
{
	size_t vus[GC_N_CONSTELLATIONS] = {0};
	for (size_t i = 0; i < e->n_sats && l->n < 128; i++) {
		gc_sat s = e->sats[i].sat;
		size_t max = s.sys == GC_GPS ? c->gps : c->gal;
		if (vus[s.sys]++ < max)
			l->v[l->n++] = s;
	}
}

/* Mesures simulées d'un récepteur. */
static void simuler(const cas *c, bool rover, mh_buf *o)
{
	ge_sim_world w;
	liste gardes = {0};
	uint32_t hasard = (uint32_t)c->graine * 2654435761u + 1u;
	monde(&w, c, rover);
	size_t k = 0;
	for (double s = rover ? 0.0 : -30.0; s <= c->duree + (rover ? 0.0 : 30.0); s += c->pas, k++) {
		ge_epoch t = ge_epoch_from_unix_utc(c->debut + s, nullptr);
		size_t n;
		if (k % 60 == 0 && ge_sim_extend_nav(&w, t, &n) != GC_OK)
			abort();
		if (k % 30 == 0)
			ephemerides(&w, c, rover, t, o);
		ge_epoch_obs e;
		if (ge_sim_next_epoch(&w, t, &e, nullptr) != GC_OK)
			abort();
		if (rover && c->gps) {
			if (!gardes.n)
				choisir(&e, c, &gardes);
			size_t g = 0;
			for (size_t i = 0; i < e.n_sats; i++) {
				if (dans(&gardes, e.sats[i].sat))
					e.sats[g++] = e.sats[i];
				else
					ge_sat_obs_free(&e.sats[i]);
			}
			e.n_sats = g;
		}
		for (size_t i = 0; rover && i < e.n_sats && i < c->pannes; i++) {
			ge_sat_obs *x = &e.sats[(i * 3 + 1) % e.n_sats];
			if (s < c->panne_de || s >= c->panne_a)
				continue;
			for (size_t j = 0; j < x->n_signals; j++) {
				ge_obs_signal *g = &x->signals[j];
				double f, d = i % 2 ? -c->panne_m : c->panne_m;
				g->code += d;
				if (!c->panne_code_seul && gc_frequency(x->sat.sys, g->sig.band, x->has_glo_channel, x->glo_channel, &f) == GC_OK)
					g->phase += d * f / GC_C;
			}
		}
		for (size_t i = 0; rover && c->reflet_m > 0.0 && i < e.n_sats; i++) {
			hasard = hasard * 1664525u + 1013904223u;
			double u = (double)(hasard >> 8) / 16777216.0;
			for (size_t j = 0; u < 0.1 && j < e.sats[i].n_signals; j++)
				e.sats[i].signals[j].code += u * 10.0 * c->reflet_m;
		}
		ge_payloads p = {0};
		if (ge_encode_msm7(&e, 7, &p) != GC_OK)
			abort();
		for (size_t i = 0; i < p.n; i++)
			trame(o, p.items[i].data, p.items[i].len);
		ge_payloads_free(&p);
		ge_epoch_obs_free(&e);
	}
	ge_sim_world_free(&w);
	if (mh_buf_failed(o))
		abort();
}

/* ---- Un calcul ---- */

typedef struct {
	int rc;
	char err[1024];
	mh_ppk_result r;
	size_t rendues;
	double pire_m; /* plus grand écart à la vérité */
	size_t loin;   /* positions à plus de 100 m de la vérité */
	size_t fixees;
	double pire_fixee_m; /* plus grand écart à la vérité d'une position « fixed » */
	size_t trompeuses;   /* fausses de plus de 10 m et de plus de cinq fois la précision annoncée */
} bilan;

/* Flux de la base, dans l'heure d'archive du début du journal : le calcul la lit en entier. */
static void archiver(double debut, const char *mp, const char *ext, const mh_buf *b)
{
	char d[200], f[260];
	snprintf(d, sizeof d, "%s/%s", racine, mp);
	(void)mkdir(d, 0700);
	char j[16];
	snprintf(d, sizeof d, "%s/%s/%s", racine, mp, mh_ppk_jour(debut, j));
	/* AAAAMMJJ */
	size_t n = strlen(racine) + strlen(mp) + 2;
	snprintf(d + n, sizeof d - n, "%.4s%.2s%.2s", j, j + 5, j + 8);
	(void)mkdir(d, 0700);
	snprintf(f, sizeof f, "%s/%02d.rtcm3%s", d, (int)(fmod(debut, 86400.0) / 3600.0), ext);
	FILE *o = fopen(f, "wb");
	if (!o || fwrite(b->data, 1, b->len, o) != b->len || fclose(o) != 0)
		abort();
}

static void effacer(const char *mp)
{
	char cmd[128];
	snprintf(cmd, sizeof cmd, "rm -rf '%s/%s'", racine, mp);
	if (system(cmd) != 0)
		abort();
}

/* Écart des positions rendues à la vérité. */
static void comparer(const cas *c, bilan *b)
{
	ge_sim_world w;
	monde(&w, c, true);
	const char *p = memchr(b->r.csv.data, '\n', b->r.csv.len);
	const char *fin = b->r.csv.data + b->r.csv.len;
	while (p && p + 1 < fin) {
		double t, x[3], v[3], g[3];
		char etat[8];
		p++;
		if (sscanf(p, "%*[^,],%lf,%*f,%*f,%*f,%lf,%lf,%lf,%7[^,],%lf,%lf,%lf", &t, &x[0], &x[1], &x[2], etat, &g[0],
			   &g[1], &g[2]) != 8)
			abort();
		ge_sim_truth_position(&w, ge_epoch_from_unix_utc(t, nullptr), v);
		double e = hypot(hypot(x[0] - v[0], x[1] - v[1]), x[2] - v[2]);
		b->rendues++;
		b->pire_m = fmax(b->pire_m, isfinite(e) ? e : INFINITY);
		b->loin += !(e < 100.0);
		b->trompeuses += !(e <= 10.0) && !(e <= 5.0 * hypot(hypot(g[0], g[1]), g[2]));
		if (!strcmp(etat, "fixed")) {
			b->fixees++;
			b->pire_fixee_m = fmax(b->pire_fixee_m, isfinite(e) ? e : INFINITY);
		}
		p = memchr(p, '\n', (size_t)(fin - p));
	}
	ge_sim_world_free(&w);
}

static void lancer(const cas *c, const mh_buf *rover, const char *mp, double now, bool a_near, double near, bilan *b)
{
	*b = (bilan){0};
	mh_ppk_job j = {.archive_dir = racine,
			.mountpoint = mp,
			.rover = (const uint8_t *)rover->data,
			.rover_len = rover->len,
			.q = c->q,
			.base_receiver = "",
			.now_s = now,
			.a_near = a_near,
			.near_s = near};
	ge_geodetic_to_ecef((ge_geodetic){45.0 * PI / 180.0, 3.0 * PI / 180.0, 200.0}, j.base_pos);
	b->rc = mh_ppk_compute(&j, &b->r, b->err, sizeof b->err);
	if (b->rc == 0)
		comparer(c, b);
}

/* Archive et journal d'un même cas, calcul, ménage. */
static void calculer(const cas *c, double now, bool a_near, double near, bilan *b)
{
	mh_buf base, rover;
	mh_buf_init(&base, 0);
	mh_buf_init(&rover, 0);
	simuler(c, false, &base);
	simuler(c, true, &rover);
	archiver(c->debut, "B1", "", &base);
	lancer(c, &rover, "B1", now, a_near, near, b);
	effacer("B1");
	mh_buf_free(&base);
	mh_buf_free(&rover);
}

/* ---- Date du journal ---- */

#define MERCREDI 1797420600.0 /* 16/12/2026 11:30 UTC */
#define DIMANCHE 1797724782.0 /* changement de semaine GPS : 20/12/2026 00:00 UTC moins 18 s */

static bool contient(const char *t, const char *m)
{
	return strstr(t, m) != nullptr;
}

/* Quatre satellites GPS : les mesures ne vérifient pas la date. Le journal la porte ; near la répète. */
static void near_repete_le_journal(void)
{
	size_t sans = 0, avec = 0, pareils = 0, retirees = 0;
	for (uint64_t g = 1; g <= 6; g++) {
		cas c = {.debut = MERCREDI, .duree = 300.0, .pas = 5.0, .graine = g, .gps = 4, .nord_km = 5.0, .q = 1500.0};
		bilan a, b;
		calculer(&c, MERCREDI + 9.0 * 86400.0, false, 0.0, &a);
		calculer(&c, MERCREDI + 9.0 * 86400.0, true, MERCREDI, &b);
		sans += a.rc == 0;
		avec += b.rc == 0;
		retirees += b.r.summary.withdrawn;
		pareils += a.rc == b.rc && a.rendues == b.rendues && a.r.summary.withdrawn == b.r.summary.withdrawn;
		if (b.rc != 0)
			printf("  tirage %d : %s\n", (int)g, b.err);
		verifier(b.rc != 0 || b.r.date.source == MH_PPK_DEMANDE, "near exact : source « demande »");
		mh_ppk_result_free(&a.r);
		mh_ppk_result_free(&b.r);
		c.sans_eph = true;
		calculer(&c, MERCREDI + 9.0 * 86400.0, true, MERCREDI, &b);
		verifier(b.rc != 0 && contient(b.err, "vérifier la date"), "near seul, journal sans date : refusé");
		mh_ppk_result_free(&b.r);
	}
	verifier(sans == 6 && avec == 6 && pareils == 6 && retirees > 0, "near exact ne change rien à un journal qui porte sa date");
}

/* Journal commencé dix minutes avant le changement de semaine, éphémérides de la semaine suivante seulement :
 * deux semaines possibles, la première est la bonne. `seconde` : archive de la base de la semaine d'après. */
static void deux_semaines(size_t gps, const char *seconde, bilan *b)
{
	cas c = {.debut = DIMANCHE - 600.0, .duree = 300.0, .pas = 5.0, .graine = 3, .gps = gps, .gal = gps,
		 .nord_km = 5.0, .q = 1500.0, .eph_gps_apres = DIMANCHE - 1.0};
	if (gps == 4)
		c.gal = 0;
	mh_buf base, apres, rover;
	mh_buf_init(&base, 0);
	mh_buf_init(&apres, 0);
	mh_buf_init(&rover, 0);
	simuler(&c, false, &base);
	simuler(&c, true, &rover);
	archiver(c.debut, "B2", "", &base);
	if (!strcmp(seconde, "mesures")) {
		cas d = c;
		d.debut += SEMAINE;
		simuler(&d, false, &apres);
		archiver(d.debut, "B2", "", &apres);
	} else if (strcmp(seconde, "absente") != 0) {
		mh_buf_puts(&apres, "rien de lisible ici");
		archiver(c.debut + SEMAINE, "B2", !strcmp(seconde, "abîmée") ? ".gz" : "", &apres);
	}
	lancer(&c, &rover, "B2", DIMANCHE + 9.0 * 86400.0, false, 0.0, b);
	effacer("B2");
	mh_buf_free(&base);
	mh_buf_free(&apres);
	mh_buf_free(&rover);
}

static void changement_de_semaine(void)
{
	static const char *const S[] = {"mesures", "vide", "abîmée", "absente"};
	bilan b;
	for (size_t i = 0; i < 4; i++) {
		char q[200];
		deux_semaines(8, S[i], &b);
		snprintf(q, sizeof q, "deux semaines possibles, archive de la seconde : %s ; la première est rendue", S[i]);
		if (b.rc != 0)
			printf("  %s\n", b.err);
		verifier(b.rc == 0 && b.rendues > 50 && b.pire_m < 5.0 && b.r.date.source == MH_PPK_JOURNAL, q);
		mh_ppk_result_free(&b.r);
		deux_semaines(4, S[i], &b);
		char avant[1024];
		snprintf(avant, sizeof avant, "%s", b.err);
		if (b.rc != 0 && b.r.date_utile)
			mh_ppk_dire_date(&b.r.date, b.err, sizeof b.err);
		printf("  %s\n", b.err);
		snprintf(q, sizeof q, "archive de la seconde : %s, trop peu de satellites : les deux dates essayées sont dites", S[i]);
		verifier(b.rc != 0 && b.r.date.n_essayees == 2 && b.r.date.essayees[0] - b.r.date.essayees[1] == SEMAINE &&
			     contient(b.err, "vérifier la date") && contient(b.err, "essayé au 2026-12-26 et au 2026-12-19") &&
			     !contient(b.err, "2027"),
			 q);
		mh_ppk_result_free(&b.r);
	}
}

/* Défaut de satellite et date : passager, il ne fait pas refuser le journal ; durable, le message le dit. */
static void date_et_satellite_en_panne(void)
{
	size_t rendus = 0;
	bilan b;
	for (uint64_t g = 1; g <= 4; g++) {
		cas c = {.debut = MERCREDI, .duree = 1500.0, .pas = 5.0, .graine = g, .gps = 4, .gal = 3, .nord_km = 5.0,
			 .q = 1500.0, .pannes = 1, .panne_m = 3e5, .panne_de = 0.0, .panne_a = 300.0};
		calculer(&c, MERCREDI + 86400.0, false, 0.0, &b);
		if (b.rc != 0)
			printf("  %s\n", b.err);
		rendus += b.rc == 0;
		mh_ppk_result_free(&b.r);
	}
	verifier(rendus == 4, "satellite en panne cinq minutes sur vingt-cinq : la date reste acceptée");
	cas c = {.debut = MERCREDI, .duree = 300.0, .pas = 5.0, .graine = 2, .gps = 6, .nord_km = 5.0, .q = 1500.0,
		 .pannes = 1, .panne_m = 3e5, .panne_de = 0.0, .panne_a = 1e9};
	calculer(&c, MERCREDI + 86400.0, false, 0.0, &b);
	verifier(b.rc != 0 && contient(b.err, "mesures ne correspondent pas") && contient(b.err, "satellite défaillant"),
		 "satellite en panne tout le long, date du journal : le message le dit");
	mh_ppk_result_free(&b.r);
}

/* ---- Satellite en panne : jamais de position fausse de plusieurs kilomètres ---- */

static bool compte_juste(const bilan *b)
{
	const mh_ppk_summary *s = &b->r.summary;
	json_t *j = mh_ppk_summary_json(s);
	bool ok = j && s->solved == b->rendues && s->fixed == b->fixees && s->fixed + s->downgraded <= s->solved &&
		  !strcmp(mh_ppk_state(s), 10 * b->rendues >= 9 * s->rover_epochs ? "done" : "partial") &&
		  (json_object_get(j, "downgraded") != nullptr) == (s->downgraded > 0) && s->solved + s->withdrawn + s->errors == s->paired &&
		  (json_object_get(j, "withdrawn") != nullptr) == (s->withdrawn > 0) &&
		  json_integer_value(json_object_get(j, "withdrawn")) == (json_int_t)s->withdrawn;
	json_decref(j);
	return b->rc != 0 || ok;
}

static void satellite_en_panne(void)
{
	static const struct {
		size_t gps, gal, pannes;
	} C[] = {{5, 3, 1}, {4, 3, 1}, {8, 0, 1}, {5, 0, 1}, {4, 0, 1}, {8, 6, 2}};
	static const double M[] = {5000.0, 299792.458};
	for (size_t i = 0; i < sizeof C / sizeof *C; i++)
		for (size_t m = 0; m < 2; m++)
			for (int long_ = 0; long_ < 2; long_++) {
				double pire = 0.0;
				size_t retirees = 0, apres = 0;
				bool justes = true;
				for (uint64_t g = 1; g <= 4; g++) {
					cas c = {.debut = MERCREDI + 5000.0 * (double)g, .duree = 600.0, .pas = 10.0, .graine = g,
						 .gps = C[i].gps, .gal = C[i].gal, .nord_km = 5.0, .q = 1500.0,
						 .pannes = C[i].pannes, .panne_m = M[m], .panne_a = long_ ? 1e9 : 200.0};
					bilan b;
					calculer(&c, MERCREDI + 86400.0, false, 0.0, &b);
					pire = fmax(pire, b.pire_m);
					retirees += b.r.summary.withdrawn;
					apres += b.rendues;
					justes = justes && compte_juste(&b);
					mh_ppk_result_free(&b.r);
				}
				char q[240];
				snprintf(q, sizeof q,
					 "%zu GPS + %zu Galileo, %zu en panne de %.0f km %s : %zu rendues, %zu retirées, au pire à %.0f m",
					 C[i].gps, C[i].gal, C[i].pannes, M[m] / 1000.0, long_ ? "tout le long" : "200 s", apres,
					 retirees, pire);
				verifier(justes && pire < 1000.0, q);
				if (!long_ && C[i].gps + C[i].gal >= 8)
					verifier(apres > 80, "  et le calcul repart quand la panne cesse");
			}
}

/* Petit défaut (code et phase) en cours de journal, peu de satellites : une position fausse de dizaines de mètres
 * peut se fixer au centimètre annoncé. Elle ne doit être dite ni « fixed », ni précise. */
static void petit_defaut(void)
{
	static const struct {
		size_t gps, gal;
	} C[] = {{6, 0}, {7, 0}, {5, 3}};
	static const double M[] = {20.0, 60.0, 100.0};
	static const uint64_t T[] = {9, 12, 14, 17, 21, 22}; /* tirages où le calcul se fixe parfois sur une position fausse */
	for (size_t i = 0; i < sizeof C / sizeof *C; i++)
		for (size_t m = 0; m < 3; m++) {
			size_t fixees = 0, trompeuses = 0;
			double pire = 0.0;
			bool justes = true;
			for (size_t t = 0; t < sizeof T / sizeof *T; t++) {
				const uint64_t g = T[t];
				cas c = {.debut = MERCREDI + 4931.0 * (double)g, .duree = 420.0, .pas = 10.0, .graine = g,
					 .gps = C[i].gps, .gal = C[i].gal, .nord_km = 5.0, .q = 1500.0, .pannes = 1,
					 .panne_m = M[m], .panne_de = 300.0, .panne_a = 1e9};
				bilan b;
				calculer(&c, MERCREDI + 3.0 * 86400.0, false, 0.0, &b);
				pire = fmax(pire, b.pire_fixee_m);
				fixees += b.fixees;
				trompeuses += b.trompeuses;
				justes = justes && compte_juste(&b);
				mh_ppk_result_free(&b.r);
			}
			char q[240];
			snprintf(q, sizeof q,
				 "%zu GPS + %zu Galileo, défaut de %.0f m : %zu « fixed », au pire à %.1f m ; %zu à la précision trompeuse",
				 C[i].gps, C[i].gal, M[m], fixees, pire, trompeuses);
			verifier(justes && fixees > 0 && pire < 10.0 && trompeuses == 0, q);
		}
}

/* État annoncé : il suit les positions vraiment rendues, pas les époques appariées. */
static void etat_du_calcul(void)
{
	size_t pauvres = 0, faux = 0;
	static const uint64_t T[] = {3, 38}; /* tirages où le calcul ne repart pas après un retrait */
	for (size_t t = 0; t < sizeof T / sizeof *T; t++) {
		const uint64_t g = T[t];
		cas c = {.debut = MERCREDI + 4931.0 * (double)g, .duree = 600.0, .pas = 10.0, .graine = g, .gps = 5, .gal = 3,
			 .nord_km = 5.0, .q = 1500.0, .reflet_m = 60.0};
		bilan b;
		calculer(&c, MERCREDI + 4.0 * 86400.0, false, 0.0, &b);
		const mh_ppk_summary *s = &b.r.summary;
		if (b.rc == 0 && s->withdrawn && 2 * b.rendues < s->rover_epochs) {
			pauvres++;
			faux += strcmp(mh_ppk_state(s), "partial") != 0;
		}
		mh_ppk_result_free(&b.r);
	}
	char q[200];
	snprintf(q, sizeof q, "reflets de 60 m : %zu journaux gardent moins de la moitié de leurs positions, %zu dits « done »", pauvres, faux);
	verifier(pauvres == 2 && faux == 0, q);
	mh_ppk_summary s = {.rover_epochs = 181, .paired = 181, .solved = 40, .withdrawn = 14, .errors = 127};
	verifier(!strcmp(mh_ppk_state(&s), "partial"), "40 positions sur 181 : « partial »");
	s = (mh_ppk_summary){.rover_epochs = 100, .paired = 100, .solved = 90, .withdrawn = 10};
	verifier(!strcmp(mh_ppk_state(&s), "done"), "90 positions sur 100 : « done »");
}

/* Bons journaux : rien n'est retiré, et le bilan reste celui d'avant. */
static void bons_journaux(void)
{
	static const char *const NOMS[] = {"immobile", "cercle de 200 m", "60 m/s", "base à 500 km", "code bruité, reflets de 60 m",
					   "quatre constellations"};
	for (int k = 0; k < 6; k++) {
		size_t retirees = 0, rendues = 0, reduites = 0;
		double pire = 0.0;
		bool justes = true;
		for (uint64_t g = 1; g <= 2; g++) {
			cas c = {.debut = MERCREDI + 5000.0 * (double)g, .duree = 600.0, .pas = 10.0, .graine = 7 * g,
				 .quatre = k == 5, .nord_km = k == 3 ? 500.0 : 5.0, .q = k == 0 ? 0.0 : 1500.0};
			if (k == 1 || k == 4)
				c.trajet = (ge_motion){.kind = GE_MOTION_CIRCLE, .radius_m = 200.0, .period_s = 60.0};
			if (k == 2)
				c.trajet = (ge_motion){.kind = GE_MOTION_LINE, .speed_mps = 60.0, .azimuth = 1.0, .length_m = 60000.0};
			if (k == 4)
				c.bruit_code_m = 1.0, c.reflet_m = 60.0;
			bilan b;
			calculer(&c, MERCREDI + 86400.0, false, 0.0, &b);
			retirees += b.r.summary.withdrawn;
			rendues += b.rendues;
			reduites += b.r.summary.downgraded;
			pire = fmax(pire, b.pire_m);
			justes = justes && b.rc == 0 && compte_juste(&b);
			mh_ppk_result_free(&b.r);
		}
		char q[200];
		snprintf(q, sizeof q, "bon journal, %s : %zu rendues, %zu retirées, %zu à la précision réduite, au pire à %.1f m",
			 NOMS[k], rendues, retirees, reduites, pire);
		/* Codes très bruités et reflets : quelques époques au plus. */
		verifier(justes && retirees == 0 && reduites <= (k == 4 ? rendues / 10 : 0) && rendues > 110 && pire < 20.0, q);
	}
}

int main(void)
{
	if (!mkdtemp(racine))
		return 1;
	near_repete_le_journal();
	changement_de_semaine();
	date_et_satellite_en_panne();
	satellite_en_panne();
	petit_defaut();
	etat_du_calcul();
	bons_journaux();
	(void)rmdir(racine);
	printf("test_ppk : %d contrôles, %d échecs\n", controles, echecs);
	return echecs != 0;
}
