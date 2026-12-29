/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Levé absolu et `post` (src/survey.c, src/ppp_post.c) : les essais des modules Rust
 * (crates/hub/src/survey.rs et crates/hub/src/bin/gnss_ppp.rs, mod tests) qui portent sur ces
 * parties, repris un à un. La parité complète (jeux simulés, cas tirés, téléchargements contre un
 * faux serveur local) est faite par tools/compare_survey.py contre l'oracle Rust
 * (`make compare-survey`).
 */
#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <jansson.h>

#include "engine.h"
#include "log.h"
#include "ppp.h"
#include "ppp_post.h"
#include "survey.h"

#include "gnss_engine/ge_frames.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* 2026-11-02 00:00:00 UTC */
#define T_2026_11_02 1793577600LL

static void jours_et_modeles(void)
{
	mh_hdate a = {T_2026_11_02 + 15 * 3600, 0}, b = {a.secs + 24 * 3600, 0};
	size_t n;
	mh_survey_day *d = mh_survey_days(a, b, &n);
	CHECK(d && n == 2);
	if (!d || n != 2) {
		free(d);
		return;
	}
	CHECK(d[0].year == 2026 && d[0].doy == 306);
	CHECK(d[1].year == 2026 && d[1].doy == 307);
	/* 2 novembre 2026 : semaine GPS 2443 (dimanche 1er novembre). */
	CHECK(d[0].week == 2443);
	mh_buf u;
	mh_buf_init(&u, 0);
	mh_survey_fill(&d[0], "x/{wwww}/IGS0OPSRAP_{yyyy}{ddd}0000_01D_15M_ORB.SP3", &u);
	CHECK(!mh_buf_failed(&u) && !strcmp(u.data, "x/2443/IGS0OPSRAP_20263060000_01D_15M_ORB.SP3"));
	mh_buf_free(&u);
	free(d);
}

static void antenne_nulle(void)
{
	CHECK(mh_survey_is_null_antenna("ADVNULLANTENNA  NONE", 20));
	CHECK(mh_survey_is_null_antenna("", 0));
	CHECK(!mh_survey_is_null_antenna("ASANT3BCAL01    NONE", 20));
}

static double num(const json_t *v)
{
	return json_is_number(v) ? json_number_value(v) : NAN;
}

/* « warnings_text » : autant d'avertissements que « warnings », un code et deux langues, virgule en français, et aucune
 * précision promise. */
static void deux_langues(const json_t *r)
{
	const json_t *w = json_object_get(r, "warnings"), *t = json_object_get(r, "warnings_text");
	CHECK(json_is_array(t) && json_array_size(t) == json_array_size(w));
	for (size_t i = 0; i < json_array_size(t); i++) {
		const json_t *x = json_array_get(t, i);
		const char *code = json_string_value(json_object_get(x, "code")), *fr = json_string_value(json_object_get(x, "fr")),
			   *en = json_string_value(json_object_get(x, "en"));
		CHECK(code && *code && fr && *fr && en && *en && strcmp(fr, en) != 0);
		CHECK(!strstr(json_string_value(json_array_get(w, i)), "pour le centimètre"));
		for (const char *c = fr; c && *c; c++)
			CHECK(!(*c == '.' && c > fr && c[-1] >= '0' && c[-1] <= '9'));
	}
}

static void resultat_assemble(void)
{
	/* Point fictif (45° N, 4° E), solution statique flottante, hauteur d'ARP 1,5 m, antenne avec
	 * un PCO L1 de 6 cm vers le haut. */
	json_t *sum = json_pack("{s:i, s:i, s:{s:f, s:f, s:f, s:f, s:f, s:f}, s:{s:s, s:{s:[f, f, f]}}}",
				"solutions", 2880, "fixed", 0, "last", "x", 4506727.331382301, "y", 315141.0745822487,
				"z", 4487489.830222157, "sigma_e", 0.004, "sigma_n", 0.005, "sigma_u", 0.012,
				"antenna", "name", "TEST", "pco_neu", "G1", 0.0, 0.0, 0.06);
	mh_survey_input j = {.tag = "1",
			     .starts_at = {T_2026_11_02, 0},
			     .ends_at = {T_2026_11_02 + 24 * 3600, 0},
			     .antenna = "TEST",
			     .has_arp_height = true,
			     .arp_height_m = 1.5};
	mh_survey_products prod = {.family = "essai", .kind = "final"};
	json_t *r = mh_survey_assemble(sum, &j, &prod);
	CHECK(r != nullptr);
	if (r) {
		const json_t *it = json_object_get(r, "itrf2020"), *et = json_object_get(r, "etrf2000");
		double hm = num(json_array_get(json_object_get(it, "marker_llh"), 2));
		double ha = num(json_array_get(json_object_get(it, "arp_llh"), 2));
		double hl = num(json_array_get(json_object_get(it, "l1_pc_llh"), 2));
		/* Hauteurs : repère (solution), ARP = +1,5 m, centre de phase L1 = +1,56 m. */
		CHECK(fabs(hm + 1.5 - ha) < 1e-6);
		CHECK(fabs(hl - ha - 0.06) < 1e-6);
		/* ETRF2000 : environ un mètre de l'ITRF2020 en 2026. */
		double d = 0;
		for (size_t i = 0; i < 3; i++) {
			double x = num(json_array_get(json_object_get(et, "arp"), i)) -
				   num(json_array_get(json_object_get(it, "arp"), i));
			d += x * x;
		}
		d = sqrt(d);
		CHECK(d > 0.9 && d < 1.1);
		const char *sol = json_string_value(json_object_get(r, "solution"));
		CHECK(sol && !strcmp(sol, "flottante (estimation statique finale)"));
		bool osb = false;
		const json_t *w = json_object_get(r, "warnings");
		for (size_t i = 0; i < json_array_size(w); i++)
			if (json_string_value(json_array_get(w, i)) && strstr(json_string_value(json_array_get(w, i)), "OSB"))
				osb = true;
		CHECK(osb);
	}
	CHECK(num(json_object_get(r, "hours")) == 24);
	deux_langues(r);
	json_decref(r);
	json_object_set_new(sum, "solutions", json_integer(480));
	json_object_set_new(sum, "fixed", json_integer(360));
	json_object_set_new(sum, "fixed_mean_ecef", json_pack("[fff]", 4506727.0, 315141.0, 4487489.0));
	json_object_set_new(json_object_get(sum, "last"), "fixed", json_false());
	r = mh_survey_assemble(sum, &j, &prod);
	CHECK(num(json_object_get(r, "hours")) == 4);
	bool courte = false;
	size_t i;
	json_t *v;
	json_array_foreach(json_object_get(r, "warnings"), i, v)
		if (strstr(json_string_value(v), "session de 4"))
			courte = true;
	CHECK(courte);
	deux_langues(r);
	json_array_foreach(json_object_get(r, "warnings_text"), i, v)
		if (!strcmp(json_string_value(json_object_get(v, "code")), "short_session"))
			CHECK(!strcmp(json_string_value(json_object_get(v, "fr")), "session de 4,0 h : 24 h recommandées") &&
			      !strcmp(json_string_value(json_object_get(v, "en")), "session of 4.0 h: 24 h recommended"));
	CHECK(json_is_null(json_array_get(json_object_get(r, "sigma_enu"), 0)));
	json_decref(r);
	json_object_set_new(json_object_get(sum, "last"), "fixed", json_true());
	r = mh_survey_assemble(sum, &j, &prod);
	CHECK(num(json_array_get(json_object_get(r, "sigma_enu"), 0)) == 0.004);
	json_decref(r);
	/* Durée utile : 480 solutions à 60 s font 8 h ; pas inconnu, aucune durée inventée. */
	json_object_set_new(sum, "step_s", json_real(60.0));
	r = mh_survey_assemble(sum, &j, &prod);
	CHECK(num(json_object_get(r, "hours")) == 8);
	json_decref(r);
	json_object_set_new(sum, "step_s", json_null());
	r = mh_survey_assemble(sum, &j, &prod);
	CHECK(json_is_null(json_object_get(r, "hours")));
	bool dite = false;
	json_array_foreach(json_object_get(r, "warnings"), i, v)
	{
		CHECK(!strstr(json_string_value(v), "session de"));
		dite |= strstr(json_string_value(v), "durée utile inconnue") != nullptr;
	}
	CHECK(dite);
	deux_langues(r);
	json_decref(r);
	/* Une ou deux solutions : trop peu, pas une cadence irrégulière. */
	for (int k = 1; k <= 3; k++) {
		json_object_set_new(sum, "solutions", json_integer(k));
		r = mh_survey_assemble(sum, &j, &prod);
		CHECK(json_is_null(json_object_get(r, "hours")));
		bool peu = false, irreg = false;
		json_array_foreach(json_object_get(r, "warnings"), i, v)
		{
			peu |= strstr(json_string_value(v), "trop peu de solutions") != nullptr;
			irreg |= strstr(json_string_value(v), "mesures irrégulières") != nullptr;
		}
		CHECK(peu == (k < 3) && irreg == (k == 3));
		json_decref(r);
	}
	json_decref(sum);
}

/* Époques aux secondes données ; rend le pas trouvé, 0 si aucun. */
static double pas_de(const double *t, size_t n)
{
	json_t *e = json_array();
	for (size_t i = 0; i < n; i++)
		json_array_append_new(e, json_pack("{s:f}", "t_gps", t[i]));
	double pas = 0.0;
	bool ok = mh_survey_step(e, &pas);
	json_decref(e);
	return ok ? pas : 0.0;
}

static void pas_des_solutions(void)
{
	double t[200];
	const double pas[] = {30.0, 45.0, 60.0, 90.0};
	for (size_t k = 0; k < 4; k++) {
		for (size_t i = 0; i < 200; i++)
			t[i] = 1.4e9 + (double)i * pas[k];
		CHECK(pas_de(t, 200) == pas[k]);
		CHECK(pas_de(t, 3) == pas[k]);
		CHECK(pas_de(t, 2) == 0.0);
		/* Lacune dès la première différence, puis une époque sur cinq perdue. */
		t[0] -= 7200.0;
		CHECK(pas_de(t, 200) == pas[k]);
		size_t n = 0;
		for (size_t i = 0; i < 200; i++)
			if (i % 5 != 4)
				t[n++] = 1.4e9 + (double)i * pas[k];
		CHECK(pas_de(t, n) == pas[k]);
	}
	/* Deux cadences : pas moyen, sans la lacune qui les sépare. 1 h à 30 s, 1 h de trou, 2 h à 60 s : 3 h. */
	double u[400];
	size_t n = 0;
	for (size_t i = 0; i <= 120; i++)
		u[n++] = 1.4e9 + 30.0 * (double)i;
	for (size_t i = 0; i <= 120; i++)
		u[n++] = 1.4e9 + 7200.0 + 60.0 * (double)i;
	CHECK(fabs((double)n * pas_de(u, n) - 3 * 3600.0) <= 120.0);
	/* 2 h à 60 s, puis 2 h à 30 s : 4 h. */
	n = 0;
	for (size_t i = 0; i < 120; i++)
		u[n++] = 1.4e9 + 60.0 * (double)i;
	for (size_t i = 0; i <= 240; i++)
		u[n++] = 1.4e9 + 7200.0 + 30.0 * (double)i;
	CHECK(fabs((double)n * pas_de(u, n) - 4 * 3600.0) <= 120.0);
	/* Une seule solution entre deux longues lacunes, et une lacune dans un levé de quatre solutions. */
	n = 0;
	for (size_t i = 0; i < 100; i++)
		u[n++] = 1.4e9 + 30.0 * (double)i + (i > 50 ? 3600.0 : 0.0) + (i > 51 ? 3600.0 : 0.0);
	CHECK(pas_de(u, n) == 30.0);
	double trois[] = {0.0, 30.0, 3630.0};
	CHECK(pas_de(trois, 3) == 30.0);
	double s = 1.4e9;
	for (size_t i = 0; i < 200; i++)
		t[i] = s += 30.0 + (double)(i * 37 % 100); /* sans cadence */
	CHECK(pas_de(t, 200) == 0.0);
	t[100] = t[99]; /* temps qui n'avance pas */
	CHECK(pas_de(t, 200) == 0.0);
	json_t *e = json_pack("[{s:f},{s:n},{s:f},{s:f}]", "t_gps", 1.0, "t_gps", "t_gps", 3.0, "t_gps", 4.0);
	double x;
	CHECK(!mh_survey_step(e, &x) && !mh_survey_step(nullptr, &x));
	json_decref(e);
}

/* ------------------------------------------------------------------ F-13 : gzip sans borne */

typedef struct {
	int fd;
	unsigned char *gz;
	size_t n;
} serveur;

static void *servir(void *arg)
{
	serveur *s = arg;
	int c = accept(s->fd, nullptr, nullptr);
	if (c < 0)
		return nullptr;
	char buf[2048];
	(void)!read(c, buf, sizeof buf);
	char head[128];
	int hl = snprintf(head, sizeof head, "HTTP/1.1 200 OK\r\ncontent-length: %zu\r\nconnection: close\r\n\r\n",
			  s->n);
	(void)!write(c, head, (size_t)hl);
	size_t off = 0;
	while (off < s->n) {
		ssize_t w = write(c, s->gz + off, s->n - off);
		if (w <= 0)
			break;
		off += (size_t)w;
	}
	close(c);
	return nullptr;
}

/* Audit « vu de l'extérieur » (F-13) : un produit téléchargé est lu et décompressé sans aucune
 * borne. Ici, un serveur local rend 16 Ko de gzip qui deviennent 16 Mio sur le disque. L'essai
 * décrit l'état actuel, comme celui du Rust. */
static void constat_f13_produit_gzip_decompresse_sans_borne(void)
{
	size_t n = (size_t)16 << 20;
	unsigned char *zero = malloc(n);
	uLong cap = compressBound((uLong)n) + 64;
	unsigned char *gz = malloc(cap);
	CHECK(zero && gz);
	if (!zero || !gz) {
		free(zero);
		free(gz);
		return;
	}
	memset(zero, '0', n);
	z_stream z = {0};
	CHECK(deflateInit2(&z, 9, Z_DEFLATED, 15 + 16, 9, Z_DEFAULT_STRATEGY) == Z_OK);
	z.next_in = zero;
	z.avail_in = (uInt)n;
	z.next_out = gz;
	z.avail_out = (uInt)cap;
	CHECK(deflate(&z, Z_FINISH) == Z_STREAM_END);
	size_t gn = z.total_out;
	deflateEnd(&z);
	free(zero);
	CHECK(gn < 32 * 1024);
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in sa = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t sl = sizeof sa;
	CHECK(fd >= 0 && bind(fd, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(fd, 4) == 0 &&
	      getsockname(fd, (struct sockaddr *)&sa, &sl) == 0);
	serveur s = {fd, gz, gn};
	pthread_t th;
	CHECK(pthread_create(&th, nullptr, servir, &s) == 0);
	char dir[] = "/tmp/test-survey-XXXXXX";
	CHECK(mkdtemp(dir) != nullptr);
	char dest[256], url[128], err[512];
	snprintf(dest, sizeof dest, "%s/PRODUIT.SP3", dir);
	snprintf(url, sizeof url, "http://127.0.0.1:%u/PRODUIT.SP3", (unsigned)ntohs(sa.sin_port));
	CHECK(mh_survey_fetch(url, dest, err, sizeof err) == 1);
	struct stat st;
	CHECK(stat(dest, &st) == 0 && (size_t)st.st_size == n);
	pthread_join(th, nullptr);
	close(fd);
	free(gz);
	unlink(dest);
	rmdir(dir);
}

/* ------------------------------------------------------------------ gnss_ppp.rs */

static int post(const char *const *v, size_t n, char *err, size_t el)
{
	char *argv[16];
	for (size_t i = 0; i < n; i++)
		argv[i] = (char *)(uintptr_t)v[i];
	argv[n] = nullptr;
	return mh_ppp_post((int)n, argv, err, el);
}

/* Options de marée : un pôle invraisemblable est refusé (avant toute lecture de fichier). */
static void options_de_maree(void)
{
	const char *mauvais[] = {"0.1", "0.1,0.2,0.3", "a,b", "12,0.3", "NaN,0.3"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++) {
		char err[512] = "";
		const char *v[] = {"--obs", "/nonexistent/a.obs", "--pole", mauvais[i]};
		CHECK(post(v, 4, err, sizeof err) == -1);
		CHECK(strstr(err, "a.obs") == nullptr);
	}
}

/* Radôme non calibré : la calibration sans radôme est prise et le repli est dit. */
static void repli_sans_radome_signale(void)
{
	const char *txt = "     1.4            M                                       ANTEX VERSION / SYST\n"
			  "                                                            END OF HEADER\n"
			  "                                                            START OF ANTENNA\n"
			  "LEIAR25.R4      NONE                                        TYPE / SERIAL NO\n"
			  "                                                            END OF ANTENNA\n";
	ge_antex atx;
	CHECK(ge_parse_antex(txt, strlen(txt), &atx) == 0);
	const char *nom = "LEIAR25.R4      NONE";
	ge_antenna_match how;
	const char *t1 = "LEIAR25.R4      LEIT", *t2 = "LEIAR25.R4 NONE", *t3 = "TRM57971.00 NONE";
	const ge_antenna_model *m = mh_ppp_receiver_calibration(&atx, t1, strlen(t1), "", 0, "antenne", &how);
	CHECK(m && how == GE_ANTENNA_MATCH_NO_RADOME);
	m = mh_ppp_receiver_calibration(&atx, t2, strlen(t2), "", 0, "antenne", &how);
	CHECK(m && how == GE_ANTENNA_MATCH_EXACT);
	CHECK(!mh_ppp_receiver_calibration(&atx, t3, strlen(t3), "", 0, "antenne", &how));
	mh_buf note;
	mh_buf_init(&note, 0);
	mh_ppp_no_radome_note("antenne du rover", t1, strlen(t1), nom, strlen(nom), &note);
	CHECK(!mh_buf_failed(&note) &&
	      !strncmp(note.data, "antenne du rover « LEIAR25.R4 LEIT » : radôme absent de l'ANTEX",
		       strlen("antenne du rover « LEIAR25.R4 LEIT » : radôme absent de l'ANTEX")) &&
	      strstr(note.data, "« LEIAR25.R4 NONE »"));
	mh_buf_free(&note);
	ge_antex_free(&atx);
}

/* PUT /station/metadata : type d'antenne vérifié dans le seul ANTEX donné (api::station::antex_names) :
 * noms fins d'espaces ôtées, triés, sans doublon ; clé « {:<16}{:>4} » ; types proches ; fichier
 * illisible ou absent : vérification sautée. */
static void antex_station(void)
{
	char chemin[] = "/tmp/test-antex-station-XXXXXX";
	int fd = mkstemp(chemin);
	CHECK(fd >= 0);
	FILE *f = fdopen(fd, "w");
	CHECK(f != nullptr);
	fputs("     1.4            M                                       ANTEX VERSION / SYST\n"
	      "                                                            END OF HEADER\n", f);
	const char *noms[] = {"TWIVC6050       NONE", "TRM59800.00     NONE", "TWIVC6150       SCIS", "TWIVC6050       NONE"};
	for (size_t i = 0; i < 4; i++)
		fprintf(f,
			"                                                            START OF ANTENNA\n"
			"%-20s                                        TYPE / SERIAL NO\n"
			"                                                            END OF ANTENNA\n",
			noms[i]);
	fclose(f);
	char **v;
	size_t n;
	CHECK(mh_antex_station_load(chemin, &v, &n) == 1);
	CHECK(n == 3 && !strcmp(v[0], "TRM59800.00     NONE") && !strcmp(v[1], "TWIVC6050       NONE") &&
	      !strcmp(v[2], "TWIVC6150       SCIS"));
	mh_buf m;
	mh_buf_init(&m, 4096);
	CHECK(mh_antex_station_connu(v, n, " TWIVC6050 ", 11, "NONE", 4, &m) && m.len == 0);
	CHECK(mh_antex_station_connu(v, n, "TWIVC6150", 9, " SCIS", 5, &m) && m.len == 0);
	CHECK(!mh_antex_station_connu(v, n, "TWIVC605X", 9, "NONE", 4, &m));
	CHECK(!mh_buf_failed(&m) && !strcmp(m.data, "« TWIVC605X       NONE » absent de l'ANTEX IGS ; types proches : "
						     "TWIVC6050       NONE, TWIVC6150       SCIS"));
	mh_buf_reset(&m);
	CHECK(!mh_antex_station_connu(v, n, "LEIAR25", 7, "", 0, &m));
	CHECK(!mh_buf_failed(&m) && !strcmp(m.data, "« LEIAR25 » absent de l'ANTEX IGS ; types proches : aucun"));
	mh_buf_free(&m);
	mh_antex_names_free(v, n);
	unlink(chemin);
	CHECK(mh_antex_station_load(chemin, &v, &n) == 0 && v == nullptr && n == 0);
	CHECK(mh_antex_station_load(nullptr, &v, &n) == 0);
}

/* Résumé d'un calcul : `fix` solutions fixées sur 10, dernière solution au point de base plus `dz` (m) sur Z,
 * moyenne fixée plus `mz`, `sat` satellites à chaque époque. */
#define BX 4506727.331382301
#define BY 315141.0745822487
#define BZ 4487489.830222157
static void faux_calcul(const char *d, const char *systemes, int fix, double dz, double mz, int sat)
{
	json_t *e = json_array();
	for (int i = 0; i < 10; i++)
		json_array_append_new(e, json_pack("{s:f,s:i}", "t_gps", 1.4e9 + 30.0 * i, "n_sat", sat));
	json_t *doc = json_pack("{s:o,s:{s:i,s:i,s:{s:f,s:f,s:f,s:f,s:f,s:f,s:b},s:[f,f,f],s:n}}", "epochs", e, "summary",
				"solutions", 10, "fixed", fix, "last", "x", BX, "y", BY, "z", BZ + dz, "sigma_e", 0.001,
				"sigma_n", 0.001, "sigma_u", 0.003, "fixed", 1, "fixed_mean_ecef", BX, BY, BZ + mz, "antenna");
	json_t *s = json_object_get(doc, "summary");
	json_object_set_new(s, "satellites_with_antenna", json_integer(12));
	json_object_set_new(s, "steps", json_integer(10));
	json_object_set_new(s, "longest_gap_s", json_real(7230.0));
	/* Seul GPS + Galileo dit combien Galileo a servi. */
	json_object_set_new(s, "galileo_steps", json_integer(strchr(systemes, 'E') ? 4 : 0));
	json_object_set_new(s, "satellites_without_antenna", json_pack("[ss]", "G01", "E05"));
	char p[256];
	snprintf(p, sizeof p, "%s/%s.json", d, systemes);
	CHECK(doc && json_dump_file(doc, p, JSON_REAL_PRECISION(17)) == 0);
	json_decref(doc);
}

/* Satellites signalés par un calcul de faux_calcul : listes `sans` et `variation`, nombre de satellites dans la table. */
static void faux_satellites(const char *d, const char *systemes, int avec, json_t *sans, json_t *variation)
{
	char p[256];
	snprintf(p, sizeof p, "%s/%s.json", d, systemes);
	json_t *doc = json_load_file(p, 0, nullptr), *s = json_object_get(doc, "summary");
	CHECK(s && json_object_set_new(s, "satellites_with_antenna", json_integer(avec)) == 0 &&
	      json_object_set_new(s, "satellites_without_antenna", sans) == 0 &&
	      json_object_set_new(s, "satellites_without_variation", variation) == 0 &&
	      json_dump_file(doc, p, JSON_REAL_PRECISION(17)) == 0);
	json_decref(doc);
}

/* L'avertissement de `r` qui contient `quoi` : 1 s'il est là une fois et finit par `noms`, 0 s'il n'y est pas, sinon -1. */
static int averti(const json_t *r, const char *quoi, const char *noms)
{
	const json_t *w = json_object_get(r, "warnings");
	int n = 0;
	for (size_t i = 0; i < json_array_size(w); i++) {
		const char *t = json_string_value(json_array_get(w, i)), *q = t ? strstr(t, quoi) : nullptr;
		if (q)
			n = n == 0 && !strncmp(q + strlen(quoi), noms, strlen(noms)) && !strcmp(q + strlen(quoi) + strlen(noms), " ; mettre la table à jour") ? 1 : -1;
	}
	return n;
}

static double norme(const json_t *r, const char *cle)
{
	const json_t *v = json_object_get(r, cle);
	double s = 0.0;
	for (size_t i = 0; i < 3; i++)
		s += num(json_array_get(v, i)) * num(json_array_get(v, i));
	return sqrt(s); /* champ absent : NaN */
}

/* La position retenue est comparée aux dernières solutions et à celle de l'autre calcul (faux programme `post`). */
static void position_retenue_controlee(void)
{
	char d[] = "/tmp/test-survey-XXXXXX", exe[64], p[128];
	CHECK(mkdtemp(d) != nullptr);
	snprintf(exe, sizeof exe, "%s/post", d);
	FILE *f = fopen(exe, "w");
	CHECK(f != nullptr);
	if (!f)
		return;
	fprintf(f, "#!/bin/sh\ns=$1\nwhile [ $# -gt 1 ]; do case $1 in --systems) s=$2;; --json) o=$2;; --end) m=-1;; --start) m=-2;; "
		   "esac; shift; done\ncase $o in *-3.json) m=-3;; esac\ncp \"%s/$s$m.json\" \"$o\"\n", d);
	fclose(f);
	CHECK(chmod(exe, 0700) == 0);
	setenv("SURVEY_DIR", d, 1);
	mh_survey_input j = {.tag = "essai", .starts_at = {T_2026_11_02, 0}, .ends_at = {T_2026_11_02 + 300, 0}};
	mh_survey_products prod = {.family = "essai", .kind = "final"};
	/* fixées, moyenne et satellites de GPS + Galileo, puis de GPS seul ; écarts et part de Galileo attendus. */
	static const struct {
		int fix_ge;
		double m_ge;
		int sat_ge, fix_g;
		double m_g;
		int sat_g;
		double adoptee, derniere, retenues;
	} CAS[] = {
	    {9, 0.99, 16, 9, 0.99, 8, 0.99, 0.99, 0.002}, /* moyenne loin des deux dernières solutions */
	    {9, 0.0, 16, 9, 0.3, 8, 0.0, 0.0, 0.3},       /* moyennes des deux calculs éloignées */
	    {4, 0.99, 11, 4, 0.99, 8, 0.0, 0.0, 0.002},   /* flottant : dernière solution */
	    {5, 0.5, 12, 4, 0.5, 8, 0.5, 0.5, 0.498},     /* fixé contre flottant */
	};
	for (size_t i = 0; i < sizeof CAS / sizeof *CAS; i++) {
		faux_calcul(d, "G,E", CAS[i].fix_ge, 0.0, CAS[i].m_ge, CAS[i].sat_ge);
		faux_calcul(d, "G", CAS[i].fix_g, 0.002, CAS[i].m_g + (CAS[i].m_ge == CAS[i].m_g ? 0.002 : 0.0), CAS[i].sat_g);
		json_t *r = nullptr, *prim = nullptr;
		char err[256] = "";
		CHECK(mh_survey_compute(mh_survey_post_programme, exe, &j, &prod, &r, &prim, err, sizeof err) == 0);
		const json_t *arp = json_object_get(json_object_get(r, "itrf2020"), "arp");
		CHECK(num(json_array_get(arp, 0)) == BX && num(json_array_get(arp, 2)) == BZ + CAS[i].adoptee);
		CHECK(fabs(norme(r, "check_retained_minus_last_enu") - CAS[i].derniere) < 1e-6);
		CHECK(fabs(norme(r, "check_retained_enu") - CAS[i].retenues) < 1e-6);
		CHECK(json_object_get(r, "mesures_n") == nullptr);
		/* Écart des dernières solutions : inchangé, comme dans le Rust. */
		CHECK(fabs(norme(r, "check_ge_minus_g_enu") - 0.002) < 1e-6);
		json_decref(r);
		json_decref(prim);
	}
	/* Règle N : les deux moitiés du calcul retenu et les mesures s'ajoutent, sans changer le reste. */
	snprintf(p, sizeof p, "%s/mesures.json", d);
	f = fopen(p, "w");
	CHECK(f != nullptr && fputs("{\"measures\": {\"duree_h\": 24.0, \"epoques\": 40, \"part_4gal\": 0.5, \"changement\": false}}", f) >= 0 && fclose(f) == 0);
	faux_calcul(d, "G,E", 9, 0.0, 0.0, 16);
	faux_calcul(d, "G", 9, 0.0, 0.3, 8);
	faux_calcul(d, "G,E-1", 9, 0.0, 0.0, 16);
	faux_calcul(d, "G,E-2", 4, 0.1, 0.0, 16);
	mh_survey_input jn = j;
	jn.controles = true;
	jn.antenna = "ESSAIUNE        NONE";
	jn.antenne_confirmee = MH_LEVE_OUI;
	jn.voisine = jn.autonome = MH_LEVE_SANS_OBJET;
	for (int k = 0; k < 2; k++) {
		json_t *r = nullptr, *prim = nullptr, *sans = nullptr, *prim2 = nullptr;
		char err[256] = "";
		CHECK(mh_survey_compute(mh_survey_post_programme, exe, &jn, &prod, &r, &prim, err, sizeof err) == 0);
		const json_t *n = json_object_get(r, "mesures_n");
		double plan = num(json_object_get(n, "moities_plan_m")), haut = num(json_object_get(n, "moities_haut_m"));
		/* Deuxième tour : la seconde moitié ne donne rien. L'écart est inconnu, le levé reste calculé. */
		CHECK(k ? json_is_null(json_object_get(n, "moities_plan_m")) && json_is_null(json_object_get(n, "moities_haut_m"))
			: fabs(sqrt(plan * plan + haut * haut) - 0.1) < 1e-6);
		CHECK(num(json_object_get(n, "duree_h")) == 24 && num(json_object_get(n, "part_4gal")) == 0.5 &&
		      json_is_false(json_object_get(n, "changement")) && json_is_true(json_object_get(n, "antenne_confirmee")));
		/* Le calcul retenu dit ce qu'il a fait : 10 pas sur 40, et deux heures sans solution. */
		CHECK(num(json_object_get(n, "part_4gal_calcul")) == 0.4);
		CHECK(num(json_object_get(n, "part_calculee")) == 0.25 && num(json_object_get(n, "trou_calcul_h")) == 2 &&
		      fabs(num(json_object_get(n, "duree_calcul_h")) - 1.0 / 12) < 1e-12);
		CHECK(!strcmp(json_string_value(json_object_get(n, "jour")), "2026-306") &&
		      !strcmp(json_string_value(json_object_get(n, "voisine")), "sans_objet") &&
		      !strcmp(json_string_value(json_object_get(n, "antenne")), jn.antenna));
		CHECK(json_array_size(json_object_get(r, "satellites_without_antenna")) == 2 &&
		      json_is_true(json_object_get(n, "satellites_dans_table")) && num(json_object_get(n, "satellites_ecartes")) == 2);
		bool dit = false;
		for (size_t i = 0; i < json_array_size(json_object_get(r, "warnings")); i++)
			dit = dit || strstr(json_string_value(json_array_get(json_object_get(r, "warnings"), i)), "écartés du calcul : G01, E05");
		CHECK(dit);
		j.antenna = jn.antenna;
		CHECK(mh_survey_compute(mh_survey_post_programme, exe, &j, &prod, &sans, &prim2, err, sizeof err) == 0);
		mh_survey_sans_propres(r);
		mh_survey_sans_propres(sans);
		CHECK(json_equal(r, sans));
		json_decref(r);
		json_decref(sans);
		json_decref(prim);
		json_decref(prim2);
		snprintf(p, sizeof p, "%s/G,E-2.json", d);
		unlink(p);
	}
	/* Les quatre dernières heures d'une session plus longue : calculées à part, contre la position retenue ; sans solution,
	 * l'écart est inconnu. Ici la fin est 3 cm plus haut. */
	faux_calcul(d, "G,E-2", 9, 0.0, 0.0, 16);
	faux_calcul(d, "G,E-3", 9, 0.0, 0.03, 16);
	snprintf(p, sizeof p, "%s/G,E.json", d);
	json_t *longue = json_load_file(p, 0, nullptr);
	json_object_set_new(json_array_get(json_object_get(longue, "epochs"), 0), "t_gps", json_real(1.4e9 - 5 * 3600));
	CHECK(json_dump_file(longue, p, JSON_REAL_PRECISION(17)) == 0);
	json_decref(longue);
	for (int k = 0; k < 2; k++) {
		json_t *r = nullptr, *prim = nullptr;
		char err[256] = "";
		CHECK(mh_survey_compute(mh_survey_post_programme, exe, &jn, &prod, &r, &prim, err, sizeof err) == 0);
		const json_t *n = json_object_get(r, "mesures_n");
		double plan = num(json_object_get(n, "fin_plan_m")), haut = num(json_object_get(n, "fin_haut_m"));
		CHECK(k ? json_is_null(json_object_get(n, "fin_plan_m")) : fabs(hypot(plan, haut) - 0.03) < 1e-6);
		json_decref(r);
		json_decref(prim);
		snprintf(p, sizeof p, "%s/G,E-3.json", d);
		unlink(p);
	}
	faux_calcul(d, "G,E", 9, 0.0, 0.0, 16);
	/* Satellites signalés par n'importe quel calcul du levé (retenu, contrôle, moitiés) : dits une fois. */
	faux_calcul(d, "G,E-2", 9, 0.0, 0.0, 16);
	faux_satellites(d, "G,E", 12, json_pack("[ss]", "G09", "E05"), json_pack("[s]", "G11"));
	faux_satellites(d, "G", 8, json_pack("[ss]", "G02", "G09"), json_pack("[ss]", "G11", "G07"));
	faux_satellites(d, "G,E-1", 12, json_pack("[ss]", "G09", "E31"), json_array());
	faux_satellites(d, "G,E-2", 12, json_pack("[s]", "G30"), json_pack("[s]", "E01"));
	for (int k = 0; k < 2; k++) {
		json_t *r = nullptr, *prim = nullptr;
		char err[256] = "";
		CHECK(mh_survey_compute(mh_survey_post_programme, exe, k ? &jn : &j, &prod, &r, &prim, err, sizeof err) == 0);
		deux_langues(r);
		CHECK(averti(r, "écartés du calcul : ", k ? "G09, E05, G02, E31, G30" : "G09, E05, G02") == 1);
		CHECK(averti(r, "calculés avec le décalage seul : ", k ? "G11, G07, E01" : "G11, G07") == 1);
		/* La règle N ne juge que le calcul retenu. */
		CHECK(!k || num(json_object_get(json_object_get(r, "mesures_n"), "satellites_ecartes")) == 2);
		json_decref(r);
		json_decref(prim);
	}
	/* Aucun satellite dans la table : aucun n'est écarté, le levé est à refuser. */
	static const char *const TOUS[] = {"G,E", "G", "G,E-1", "G,E-2"};
	for (size_t i = 0; i < 4; i++)
		faux_satellites(d, TOUS[i], 0, json_pack("[ss]", "E05", "G09"), json_array());
	{
		json_t *r = nullptr, *prim = nullptr;
		char err[256] = "";
		CHECK(mh_survey_compute(mh_survey_post_programme, exe, &jn, &prod, &r, &prim, err, sizeof err) == 0);
		const json_t *n = json_object_get(r, "mesures_n");
		CHECK(averti(r, "écartés du calcul : ", "") == 0 && !json_object_get(r, "satellites_without_antenna"));
		CHECK(json_is_false(json_object_get(n, "satellites_dans_table")) && num(json_object_get(n, "satellites_ecartes")) == 0);
		json_decref(r);
		json_decref(prim);
	}
	/* Sans mesures, le levé n'est pas rendu à moitié : le calcul échoue et le dit. */
	snprintf(p, sizeof p, "%s/mesures.json", d);
	unlink(p);
	json_t *r = nullptr, *prim = nullptr;
	char err[256] = "";
	CHECK(mh_survey_compute(mh_survey_post_programme, exe, &jn, &prod, &r, &prim, err, sizeof err) != 0 && r == nullptr && prim == nullptr &&
	      strstr(err, "calcul des mesures en échec"));
	unsetenv("SURVEY_DIR");
	static const char *const RESTES[] = {"G", "G,E", "G,E-1", "G,E-2"};
	for (size_t i = 0; i < sizeof RESTES / sizeof *RESTES; i++) {
		snprintf(p, sizeof p, "%s/%s.json", d, RESTES[i]);
		unlink(p);
	}
	unlink(exe);
	CHECK(rmdir(d) == 0);
}

/* ---- Ce que le levé demande à `post` et à `mesures`, et ce qu'il fait de leurs réponses ---- */

/* Faux programme dans le processus : note chaque commande, et répond un calcul régulier de `heures` heures au pas `pas`,
 * retenu à BX, BY, BZ plus `dz[k]` (0 : GPS + Galileo, 1 : GPS, 2 et 3 : moitiés, 4 : dernières heures). */
typedef struct {
	int n;
	char cmd[8][900];
	double pas, heures, dz[5], derniere[2]; /* `derniere` : dernière solution moins moyenne, GPS + Galileo puis GPS */
	bool sans_l5, irregulier;
} faux;

static const char *option(int argc, char *const argv[], const char *nom)
{
	for (int i = 1; i + 1 < argc; i++)
		if (!strcmp(argv[i], nom))
			return argv[i + 1];
	return nullptr;
}

static int faux_post(void *ctx, int argc, char *const argv[], mh_buf *raison, char *err, size_t el)
{
	faux *f = ctx;
	(void)raison;
	(void)err;
	(void)el;
	size_t k = 0;
	char *c = f->cmd[f->n++ % 8];
	*c = '\0';
	for (int i = 0; i < argc && k < sizeof f->cmd[0]; i++)
		if (strcmp(argv[i], "--json") != 0)
			k += (size_t)snprintf(c + k, sizeof f->cmd[0] - k, "%s ", argv[i]);
		else
			i++;
	json_t *doc;
	if (!strcmp(argv[0], "mesures"))
		doc = json_pack("{s:{s:f,s:i,s:f,s:f,s:b}}", "measures", "duree_h", f->heures, "epoques", (int)(f->heures * 3600 / f->pas), "part_5gps",
				1.0, "part_4gal", 1.0, "changement", 0);
	else {
		const char *deb = option(argc, argv, "--start"), *fin = option(argc, argv, "--end");
		bool gps = !strcmp(option(argc, argv, "--systems"), "G");
		const char *sortie = option(argc, argv, "--json");
		double z = f->dz[strstr(sortie, "-3.json") ? 4 : deb ? 3 : fin ? 2 : gps], x[3], der[3];
		/* Déplacement vers le haut, au point de base. */
		ge_geodetic g = ge_geodetic_from_ecef((double[3]){BX, BY, BZ});
		ge_geodetic_from_enu(&g, (double[3]){0.0, 0.0, z}, x);
		ge_geodetic_from_enu(&g, (double[3]){0.0, 0.0, z + f->derniere[gps]}, der);
		json_t *e = json_array();
		int n = (int)(f->heures * 3600 / f->pas);
		for (int i = 0; i < n; i++)
			json_array_append_new(e, json_pack("{s:f}", "t_gps", 1.4e9 + f->pas * i + (f->irregulier ? i * 37 % 100 : 0)));
		doc = json_pack("{s:o,s:{s:i,s:i,s:i,s:f,s:i,s:i,s:{s:f,s:f,s:f,s:f,s:f,s:f,s:b},s:[f,f,f],s:{s:s,s:{s:[f,f,f],s:[f,f,f]}}}}", "epochs", e,
				"summary", "solutions", n, "fixed", n, "steps", n, "longest_gap_s", f->pas, "galileo_steps", gps ? 0 : n,
				"satellites_with_antenna", 12, "last", "x", BX + der[0], "y", BY + der[1], "z", BZ + der[2], "sigma_e", 0.003,
				"sigma_n", 0.004, "sigma_u", 0.006, "fixed", 1, "fixed_mean_ecef", BX + x[0], BY + x[1], BZ + x[2], "antenna", "name",
				"ESSAIUNE", "pco_neu", "G1", 0.0, 0.0, 0.0, "G2", 0.0, 0.0, 0.0);
		if (!f->sans_l5)
			json_object_set_new(json_object_get(json_object_get(json_object_get(doc, "summary"), "antenna"), "pco_neu"), "G5",
					    json_pack("[fff]", 0.0, 0.0, 0.0));
	}
	CHECK(doc && json_dump_file(doc, option(argc, argv, "--json"), JSON_REAL_PRECISION(17)) == 0);
	json_decref(doc);
	return 0;
}

/* Levé fait par le faux programme ; rend « mesures_n » (à libérer), et vérifie la suite des commandes. */
static json_t *leve_faux(faux *f, mh_survey_input *j)
{
	mh_survey_products prod = {.family = "essai", .kind = "final"};
	json_t *r = nullptr, *prim = nullptr;
	char err[256] = "";
	f->n = 0;
	CHECK(mh_paths_push(&prod.sp3, "/x/a.sp3") == 0 && mh_paths_push(&prod.clk, "/x/a.clk") == 0 && mh_paths_push(&prod.bia, "/x/a.bia") == 0);
	CHECK(mh_survey_compute(faux_post, f, j, &prod, &r, &prim, err, sizeof err) == 0);
	json_t *n = json_incref(json_object_get(r, "mesures_n"));
	json_decref(r);
	json_decref(prim);
	mh_survey_products_free(&prod);
	return n;
}

/* La commande `i` contient-elle « nom valeur » ? `valeur` nullptr : l'option n'y est pas. */
static bool demande(const faux *f, int i, const char *nom, const char *valeur)
{
	char x[96];
	snprintf(x, sizeof x, " %s %s ", nom, valeur ? valeur : "");
	if (!valeur)
		x[strlen(x) - 1] = '\0';
	return (strstr(f->cmd[i], x) != nullptr) == (valeur != nullptr);
}

static void demandes_du_leve(void)
{
	char d[] = "/tmp/test-survey-XXXXXX";
	CHECK(mkdtemp(d) != nullptr);
	setenv("SURVEY_DIR", d, 1);
	const char *source[] = {"--obs", "/x/un.rnx", "--obs", "/x/deux.rnx"};
	mh_survey_input j = {.tag = "f", .source = source, .n_source = 4, .starts_at = {T_2026_11_02, 0}, .ends_at = {T_2026_11_02 + 86370, 0},
			     .antenna = "ESSAIUNE        NONE", .controles = true, .antenne_confirmee = MH_LEVE_OUI,
			     .voisine = MH_LEVE_SANS_OBJET, .autonome = MH_LEVE_SANS_OBJET};
	/* Journée entière : GPS + Galileo, GPS, mesures, deux moitiés coupées à 12 h, puis les 4 dernières heures. */
	for (int gps = 0; gps < 2; gps++) {
		faux f = {.pas = 30, .heures = 24, .sans_l5 = gps, .dz = {0.001, 0.003, 0.002, 0.009, 0.015}, .derniere = {0.004, 0.007}};
		json_t *n = leve_faux(&f, &j);
		const char *retenu = gps ? "G" : "G,E";
		CHECK(f.n == 6 && demande(&f, 0, "--systems", "G,E") && demande(&f, 1, "--systems", "G"));
		CHECK(demande(&f, 0, "--start", nullptr) && demande(&f, 0, "--end", nullptr) && demande(&f, 1, "--start", nullptr));
		CHECK(!strncmp(f.cmd[2], "mesures ", 8) && demande(&f, 2, "--pas", nullptr) && demande(&f, 2, "--sp3", "/x/a.sp3") &&
		      demande(&f, 2, "--clk", "/x/a.clk") && demande(&f, 2, "--bia", "/x/a.bia") && demande(&f, 2, "--obs", "/x/un.rnx") &&
		      demande(&f, 2, "--obs", "/x/deux.rnx") && demande(&f, 2, "--antenna", "ESSAIUNE        NONE"));
		CHECK(demande(&f, 3, "--systems", retenu) && demande(&f, 3, "--start", nullptr) && demande(&f, 3, "--end", "1400043200"));
		CHECK(demande(&f, 4, "--systems", retenu) && demande(&f, 4, "--start", "1400043200") && demande(&f, 4, "--end", nullptr));
		CHECK(demande(&f, 5, "--systems", retenu) && demande(&f, 5, "--start", "1400071970") && demande(&f, 5, "--end", nullptr));
		for (int i = 0; i < 6; i++)
			CHECK(demande(&f, i, "--decimate", i == 2 ? nullptr : "30"));
		/* Écarts, chacun entre les bons calculs. */
		CHECK(fabs(num(json_object_get(n, "ecart_haut_m")) - 0.002) < 1e-6 && fabs(num(json_object_get(n, "moities_haut_m")) - 0.007) < 1e-6);
		CHECK(fabs(num(json_object_get(n, "moyenne_haut_m")) - (gps ? 0.007 : 0.004)) < 1e-6);
		CHECK(fabs(num(json_object_get(n, "fin_haut_m")) - (gps ? 0.012 : 0.014)) < 1e-6);
		CHECK(fabs(num(json_object_get(n, "sigma_plan_m")) - 0.005) < 1e-9 && fabs(num(json_object_get(n, "sigma_haut_m")) - 0.006) < 1e-9);
		CHECK(!strcmp(json_string_value(json_object_get(n, "jour")), "2026-306") && num(json_object_get(n, "pas_calcul_s")) == 30);
		CHECK(num(json_object_get(n, "part_4gal_calcul")) == 1 && num(json_object_get(n, "duree_calcul_h")) == 24);
		json_decref(n);
	}
	/* Pas compté : celui d'une base plus lente que 30 s ; une cadence irrégulière garde 30 s. */
	{
		faux f = {.pas = 60, .heures = 24};
		json_t *n = leve_faux(&f, &j);
		CHECK(demande(&f, 2, "--pas", "60") && num(json_object_get(n, "duree_calcul_h")) == 24 && num(json_object_get(n, "pas_calcul_s")) == 60);
		json_decref(n);
		f = (faux){.pas = 60, .heures = 24, .irregulier = true};
		n = leve_faux(&f, &j);
		CHECK(demande(&f, 2, "--pas", nullptr) && json_is_null(json_object_get(n, "pas_calcul_s")));
		json_decref(n);
	}
	/* Deux jours : les produits doivent être ceux des deux. Base voisine, position autonome : dites par l'appelant. */
	mh_survey_input k = j;
	k.starts_at.secs += 43200;
	k.ends_at.secs += 43200;
	k.voisine = MH_LEVE_OUI;
	k.autonome = MH_LEVE_OUI;
	ge_geodetic g = ge_geodetic_from_ecef((double[3]){BX, BY, BZ});
	static const struct {
		double enu[3], attendu;
	} AUTONOMES[] = {{{0, 11, 0}, 11}, {{3, 4, 100}, 5}};
	for (size_t i = 0; i < 2; i++) {
		double x[3];
		ge_geodetic_from_enu(&g, AUTONOMES[i].enu, x);
		k.autonome_ecef[0] = BX + x[0];
		k.autonome_ecef[1] = BY + x[1];
		k.autonome_ecef[2] = BZ + x[2];
		faux f = {.pas = 30, .heures = 24};
		json_t *n = leve_faux(&f, &k);
		CHECK(!strcmp(json_string_value(json_object_get(n, "jour")), "2026-306,2026-307") && json_is_true(json_object_get(n, "voisine")));
		CHECK(fabs(num(json_object_get(n, "autonome_plan_m")) - AUTONOMES[i].attendu) < 1e-3);
		json_decref(n);
	}
	unsetenv("SURVEY_DIR");
	CHECK(rmdir(d) == 0);
}

/* Levé fait de deux fichiers RINEX : les deux sont mesurés, et une antenne différente dans le second se voit. */
static void deux_rinex(void)
{
	char d[] = "/tmp/test-survey-XXXXXX", f[2][64], err[256] = "";
	CHECK(mkdtemp(d) != nullptr);
	for (int q = 0; q < 2; q++) {
		for (int i = 0; i < 2; i++) {
			snprintf(f[i], sizeof f[i], "%s/%d.rnx", d, i);
			FILE *o = fopen(f[i], "w");
			CHECK(o != nullptr);
			if (!o)
				return;
			fprintf(o, "%-60sRINEX VERSION / TYPE\n%-20s%-40sANT # / TYPE\n%-60sSYS / # / OBS TYPES\n%-60sEND OF HEADER\n",
				"     3.04           OBSERVATION DATA    M", "1", q && i ? "ESSAIDEUX       NONE" : "ESSAIUNE        NONE",
				"G    4 C1C L1C C2W L2W", "");
			for (int e = 0; e < 10; e++) {
				fprintf(o, "> 2026 11 02 %02d %02d %010.7f  0  5\n", i, e / 2, e % 2 * 30.0);
				for (int s = 1; s <= 5; s++)
					fprintf(o, "G%02d%14.3f  %14.3f  %14.3f  %14.3f\n", s, 2.2e7, 1.1e8, 2.2e7, 9.0e7);
			}
			fclose(o);
		}
		const char *obs[] = {f[0], f[1]};
		mh_paths vide = {0};
		mh_leve_entrees e = {.obs = obs, .n_obs = 2, .sp3 = &vide, .clk = &vide, .bia = &vide, .atx = &vide, .antenne = "ESSAIUNE        NONE", .max = 2880};
		mh_leve_mesures m = mh_leve_mesures_vides();
		CHECK(mh_leve_mesurer(&e, &m, err, sizeof err) == 0);
		CHECK(m.epoques == 20.0 && m.part_5gps == 1.0 && fabs(m.trou_h - 110.0 / 120) < 1e-12);
		CHECK(m.changement == (q ? MH_LEVE_OUI : MH_LEVE_NON) && m.reglage_differe == MH_LEVE_NON);
	}
	unlink(f[0]);
	unlink(f[1]);
	CHECK(rmdir(d) == 0);
}

/* Produits du 2 novembre 2026, une ligne tous les quarts d'heure jusqu'à la minute `fin`. */
static void produit_du_jour(const char *chemin, bool horloges, int fin)
{
	FILE *f = fopen(chemin, "w");
	CHECK(f != nullptr);
	for (int m = 0; f && m <= fin; m += 15)
		fprintf(f, horloges ? "AS G01  2026 11 02 %02d %02d  0.0 1 0.1E-03\n" : "*  2026 11  2 %2d %2d  0.0\n", m / 60, m % 60);
	if (f)
		fclose(f);
}

/* Produits plus courts que le levé : laissés de côté et dits ; ceux qui ont été téléchargés sont effacés, pour être repris. */
static void produits_de_toute_la_periode(void)
{
	char d[] = "/tmp/test-survey-XXXXXX", p[200], man[200], sp3[200], clk[200], dsp3[200], dclk[200], manque[128], err[512] = "";
	CHECK(mkdtemp(d) != nullptr);
	snprintf(p, sizeof p, "%s/products", d);
	snprintf(man, sizeof man, "%s/products/manuel", d);
	CHECK(mkdir(p, 0700) == 0 && mkdir(man, 0700) == 0);
	snprintf(sp3, sizeof sp3, "%s/products/X2026306.SP3", d);
	snprintf(clk, sizeof clk, "%s/products/X2026306.CLK", d);
	snprintf(dsp3, sizeof dsp3, "%s/products/manuel/M_20263060000_ORB.SP3", d);
	snprintf(dclk, sizeof dclk, "%s/products/manuel/M_20263060000_CLK.CLK", d);
	setenv("SURVEY_DIR", d, 1);
	/* Port 1 : rien n'y répond, seuls les fichiers déjà là servent. */
	static const char *const O[] = {"http://127.0.0.1:1/X{yyyy}{ddd}.SP3"}, *const C[] = {"http://127.0.0.1:1/X{yyyy}{ddd}.CLK"};
	mh_survey_family f = {"essai", "final", O, 1, C, 1, nullptr, 0};
	mh_hdate a = {T_2026_11_02 + 3600, 0}, b = {T_2026_11_02 + 23 * 3600, 0}, court = {T_2026_11_02 + 5 * 3600, 0};
	mh_survey_products out;
#define CHERCHE(fin) mh_survey_find_products_periode(&f, 1, a, fin, false, &out, manque, sizeof manque, err, sizeof err)
	CHECK(CHERCHE(b) == 0 && !*manque);
	produit_du_jour(sp3, false, 1425);
	produit_du_jour(clk, true, 360);
	/* Un levé qui finit avant la coupure a tout ce qu'il lui faut. */
	CHECK(CHERCHE(court) == 1 && out.sp3.n == 1 && out.clk.n == 1);
	mh_survey_products_free(&out);
	CHECK(CHERCHE(b) == 0 && strstr(manque, "horloges du jour 2026-306 arrêtées à 06:00"));
	CHECK(access(clk, F_OK) != 0 && access(sp3, F_OK) == 0);
	produit_du_jour(clk, true, 1425);
	CHECK(CHERCHE(b) == 1);
	mh_survey_products_free(&out);
	/* Dépôt manuel trop court : gardé, dit, et la recherche continue. */
	produit_du_jour(dsp3, false, 120);
	produit_du_jour(dclk, true, 1425);
	CHECK(CHERCHE(b) == 1 && !strcmp(out.family, "essai"));
	mh_survey_products_free(&out);
	setenv("SURVEY_DOWNLOAD", "0", 1);
	CHECK(CHERCHE(b) == 0 && strstr(manque, "orbites du jour 2026-306 arrêtées à 02:00") && access(dsp3, F_OK) == 0);
	produit_du_jour(dsp3, false, 1425);
	CHECK(CHERCHE(b) == 1 && !strcmp(out.family, "dépôt manuel"));
	mh_survey_products_free(&out);
	unsetenv("SURVEY_DOWNLOAD");
	unsetenv("SURVEY_DIR");
	const char *const restes[] = {sp3, clk, dsp3, dclk};
	for (size_t i = 0; i < 4; i++)
		CHECK(unlink(restes[i]) == 0);
	CHECK(rmdir(man) == 0 && rmdir(p) == 0 && rmdir(d) == 0);
}

int main(void)
{
	mh_log_off();
	jours_et_modeles();
	antenne_nulle();
	resultat_assemble();
	pas_des_solutions();
	position_retenue_controlee();
	produits_de_toute_la_periode();
	demandes_du_leve();
	deux_rinex();
	constat_f13_produit_gzip_decompresse_sans_borne();
	options_de_maree();
	repli_sans_radome_signale();
	antex_station();
	printf("test_survey : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
