/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de `gnss-sim flotte` (src/sim_flotte*.c), repris des essais du Rust
 * (crates/hub/src/sim_flotte : client.rs, rapport.rs, garde.rs, mod.rs), plus la lecture TOML
 * (src/toml_de.c) et quelques messages d'erreur relevés sur l'oracle.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buf.h"
#include "sim_flotte.h"
#include "sim_flotte_int.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* ---- RTCM d'essai -------------------------------------------------------------------------- */

typedef struct {
	uint8_t b[64];
	size_t nbits;
} ecrivain;

static void ecrire(ecrivain *w, uint64_t v, unsigned n)
{
	for (unsigned i = 0; i < n; i++) {
		unsigned bit = (unsigned)(v >> (n - 1 - i)) & 1u;
		if (bit)
			w->b[w->nbits / 8] |= (uint8_t)(0x80u >> (w->nbits % 8));
		w->nbits++;
	}
}

static uint32_t crc24q(const uint8_t *p, size_t n)
{
	uint32_t crc = 0;
	for (size_t i = 0; i < n; i++) {
		crc ^= (uint32_t)p[i] << 16;
		for (int k = 0; k < 8; k++) {
			crc <<= 1;
			if (crc & 0x1000000u)
				crc ^= 0x1864CFBu;
		}
	}
	return crc & 0xFFFFFFu;
}

static size_t trame(const ecrivain *w, uint8_t *out)
{
	size_t n = (w->nbits + 7) / 8;
	out[0] = 0xD3;
	out[1] = (uint8_t)(n >> 8 & 3);
	out[2] = (uint8_t)(n & 0xFF);
	memcpy(out + 3, w->b, n);
	uint32_t c = crc24q(out, n + 3);
	out[n + 3] = (uint8_t)(c >> 16);
	out[n + 4] = (uint8_t)(c >> 8);
	out[n + 5] = (uint8_t)c;
	return n + 6;
}

static size_t msm(uint16_t t, uint16_t station, uint32_t epoque, uint8_t *out)
{
	ecrivain w = {0};
	ecrire(&w, t, 12);
	ecrire(&w, station, 12);
	ecrire(&w, epoque, 30);
	ecrire(&w, 0, 30);
	return trame(&w, out);
}

static size_t t1005(uint16_t station, double x, double y, double z, uint8_t *out)
{
	ecrivain w = {0};
	ecrire(&w, 1005, 12);
	ecrire(&w, station, 12);
	ecrire(&w, 0, 6);
	ecrire(&w, 0, 4);
	ecrire(&w, (uint64_t)llround(x * 1e4), 38);
	ecrire(&w, 0, 2);
	ecrire(&w, (uint64_t)llround(y * 1e4), 38);
	ecrire(&w, 0, 2);
	ecrire(&w, (uint64_t)llround(z * 1e4), 38);
	return trame(&w, out);
}

typedef struct {
	fl_trame v[16];
	bool crc_faux[16];
	size_t n;
} vus;

static void vu(void *arg, const fl_trame *t)
{
	vus *v = arg;
	if (v->n >= 16)
		return;
	v->crc_faux[v->n] = t == nullptr;
	if (t)
		v->v[v->n] = *t;
	v->n++;
}

static void decode_1005_et_msm_octet_par_octet(void)
{
	uint8_t flux[256] = {0x00, 0xD3, 0xFF, '\r', '\n'};
	size_t n = 5;
	n += t1005(321, 4500000.125, 300000.5, -4400000.25, flux + n);
	n += msm(1074, 321, 123456, flux + n);
	n += msm(1124, 321, 1000, flux + n);
	fl_decodeur d;
	fl_decodeur_init(&d, false);
	vus v = {0};
	for (size_t i = 0; i < n; i++)
		fl_decodeur_pousser(&d, flux + i, 1, vu, &v);
	CHECK(v.n == 3);
	CHECK(!v.crc_faux[0] && v.v[0].type_msg == 1005 && v.v[0].station == 321);
	CHECK(v.v[0].has_arp && fabs(v.v[0].arp[0] - 4500000.125) < 1e-3 && fabs(v.v[0].arp[2] + 4400000.25) < 1e-3);
	CHECK(v.v[1].has_epoque && v.v[1].epoque_gps_ms == 123456);
	/* BeiDou : époque décalée de 14 s */
	CHECK(v.v[2].has_epoque && v.v[2].epoque_gps_ms == 15000);
}

static void crc_faux_signale_puis_resynchronise(void)
{
	uint8_t f[64];
	size_t n = msm(1074, 1, 5, f);
	f[n - 1] ^= 0xFF;
	n += msm(1074, 2, 6, f + n);
	fl_decodeur d;
	fl_decodeur_init(&d, false);
	vus v = {0};
	fl_decodeur_pousser(&d, f, n, vu, &v);
	CHECK(v.n >= 2 && v.crc_faux[0]);
	CHECK(v.n >= 2 && !v.crc_faux[1] && v.v[1].station == 2);
}

static void corps_chunked_coupe_n_importe_ou(void)
{
	uint8_t a[32], b[32], corps[160];
	size_t na = msm(1074, 7, 1, a), nb = msm(1094, 7, 2, b), n = 0;
	n += (size_t)snprintf((char *)corps, sizeof corps, "%zx\r\n", na + 3);
	memcpy(corps + n, a, na);
	n += na;
	memcpy(corps + n, b, 3);
	n += 3;
	memcpy(corps + n, "\r\n", 2);
	n += 2;
	n += (size_t)snprintf((char *)corps + n, sizeof corps - n, "%zX;ext=1\r\n", nb - 3);
	memcpy(corps + n, b + 3, nb - 3);
	n += nb - 3;
	memcpy(corps + n, "\r\n0\r\n\r\n", 7);
	n += 7;
	int bons = 0;
	for (size_t coupe = 1; coupe < n; coupe++) {
		fl_decodeur d;
		fl_decodeur_init(&d, true);
		vus v = {0};
		fl_decodeur_pousser(&d, corps, coupe, vu, &v);
		fl_decodeur_pousser(&d, corps + coupe, n - coupe, vu, &v);
		bons += v.n == 2 && fl_decodeur_termine(&d);
	}
	CHECK(bons == (int)n - 1);
}

static void entetes_et_ages(void)
{
	bool ch = true;
#define E(s) fl_analyser_entete(s, strlen(s), &ch)
	CHECK(E("ICY 200 OK") == nullptr && !ch);
	CHECK(E("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked") == nullptr && ch);
	CHECK(strcmp(E("HTTP/1.1 401 Unauthorized"), "auth_401") == 0);
	CHECK(strcmp(E("HTTP/1.1 404 Not Found"), "montage_404") == 0);
	CHECK(strcmp(E("SOURCETABLE 200 OK"), "montage_404") == 0);
	CHECK(strcmp(E("bonjour"), "entete_invalide") == 0);
	/* au-delà du Rust : statut lu par get(2..5), « + » accepté par parse::<u16> */
	CHECK(strcmp(E("HTTP/1.1 +20 OK"), "statut_http_autre") == 0);
	CHECK(strcmp(E("HTTP/1.1 503 x"), "indisponible_503") == 0);
	CHECK(strcmp(E("HTTP/1.1 200 OK\r\nContent-Type: gnss/sourcetable"), "montage_404") == 0);
#undef E
	const int64_t semaine = 7LL * 86400000;
	CHECK(fl_age_ms(1000, 1500) == 500);
	CHECK(fl_age_ms((uint32_t)(semaine - 200), 300) == 500);
	CHECK(fl_age_ms(2000, 1500) == -500);
}

static void requete(void)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	const char *gga = "$GPGGA,1*00 \r\n";
	fl_requete("h", 1, "NEAR", 4, "u", 1, "p", 1, "agent", 5, gga, strlen(gga), false, &b);
	const char *att = "GET /NEAR HTTP/1.1\r\nHost: h\r\nUser-Agent: agent\r\nAuthorization: Basic dTpw\r\n"
			  "Ntrip-Version: Ntrip/2.0\r\nConnection: close\r\nNtrip-GGA: $GPGGA,1*00\r\n\r\n"
			  "$GPGGA,1*00\r\n";
	CHECK(b.len == strlen(att) && memcmp(b.data, att, b.len) == 0);
	CHECK(fl_sain("abc", 3) && !fl_sain("a\nb", 3));
	mh_buf_free(&b);
}

/* ---- rapport.rs ---------------------------------------------------------------------------- */

static void duree_des_coupures(void)
{
	const int64_t ms = 1000000;
	fl_stats st = {0};
	fl_service_perdu(&st);
	fl_service_trame(&st, 30000 * ms);
	fl_service_fin(&st, 60000 * ms);
	CHECK(st.coupure_max_ns == 30000 * ms && st.coupures_plus_10s == 1);
	st = (fl_stats){0};
	fl_service_trame(&st, 1000 * ms);
	fl_service_trame(&st, 11000 * ms);
	fl_service_trame(&st, 21000 * ms + 1);
	CHECK(st.coupure_max_ns == 10000 * ms + 1 && st.coupures_plus_10s == 1);
	st = (fl_stats){0};
	fl_service_trame(&st, 30000 * ms);
	fl_service_fin(&st, 40000 * ms);
	CHECK(st.coupure_max_ns == 0 && st.coupures_plus_10s == 0);
	int64_t t = 61000 * ms;
	fl_service_trame(&st, t);
	for (int i = 0; i < 64; i++) {
		fl_stats_reconnexion(&st, 11);
		fl_service_perdu(&st);
		t += (i == 0 ? 9999 : i == 1 ? 10000 : 6000) * ms;
		fl_service_trame(&st, t);
	}
	CHECK(st.coupure_max_ns == 10000 * ms && st.coupures_plus_10s == 0);
	fl_service_perdu(&st);
	t += 9000 * ms;
	fl_service_perdu(&st);
	t += 1001 * ms;
	fl_stats_reconnexion(&st, 12);
	fl_service_trame(&st, t);
	CHECK(st.coupure_max_ns == 10001 * ms && st.coupures_plus_10s == 1);
	CHECK(st.nreconnexion_ms == 64 && st.reconnexions == 65 && st.reconnexion_ms[63] == 11);
	fl_service_perdu(&st);
	t += 10000 * ms + 1;
	fl_service_trame(&st, t);
	CHECK(st.coupures_plus_10s == 2);
	fl_service_perdu(&st);
	fl_service_fin(&st, t + 12000 * ms);
	fl_service_fin(&st, t + 18000 * ms);
	CHECK(st.coupure_max_ns == 12000 * ms && st.coupures_plus_10s == 3);
}

static void detail_coupures(void)
{
	fl_stats st = {0};
	fl_rover_rapport r = {.groupe = "", .scenario = "", .montage = "", .st = &st};
	mh_buf b;
	mh_buf_init(&b, 0);
	fl_rover_json(&r, &b);
	mh_buf_putc(&b, '\0');
	CHECK(strstr((const char *)b.data, "\"coupures_plus_10s\":0,\"coupure_max_ms\":0") != nullptr);
	mh_buf_free(&b);
}

static void centiles_exacts_et_par_classes(void)
{
	double v[100];
	for (int i = 0; i < 100; i++)
		v[i] = 100 - i;
	fl_centiles c = fl_centiles_exacts(v, 100);
	CHECK(c.has_p50 && c.p50 == 50.0 && c.p95 == 95.0 && c.p99 == 99.0 && c.max == 100.0);
	CHECK(!fl_centiles_exacts(v, 0).has_p50);
	uint64_t h[FL_NB_CLASSES] = {0};
	h[fl_classe(80.0)] += 90;
	h[fl_classe(900.0)] += 10;
	c = fl_centiles_classes(h);
	CHECK(c.n == 100 && c.has_p50 && c.p50 == 100.0 && c.p95 == 900.0);
	h[fl_classe(1e9)]++;
	CHECK(!fl_centiles_classes(h).has_max);
}

static void stats_rover_bornees_et_bascules(void)
{
	fl_stats s = {0};
	double z[3] = {0, 0, 0}, u[3] = {1, 0, 0}, c[3] = {100, 0, 0};
	fl_stats_station(&s, 1, z);
	fl_stats_station(&s, 1, u);
	fl_stats_station(&s, 2, c);
	CHECK(s.changements_base == 1 && s.changements_arp == 1);
	for (uint16_t i = 0; i < 100; i++) {
		fl_stats_station(&s, i, nullptr);
		fl_stats_trame(&s, i);
	}
	CHECK(s.nstations == 16);
	CHECK(s.ntrames == 32);
	fl_stats_erreur(&s, "x");
	fl_stats_erreur(&s, "x");
	CHECK(s.nerreurs == 1 && strcmp(s.erreurs_g[0], "x") == 0 && s.erreurs_n[0] == 2);
}

/* ---- garde.rs ------------------------------------------------------------------------------ */

static char *stat_txt(uint64_t occupe, uint64_t inactif)
{
	char *s = malloc(128);
	if (s)
		snprintf(s, 128, "cpu  %llu 0 0 %llu 0 0 0 0 0 0\ncpu0 1 2 3 4\nintr 5\n", (unsigned long long)occupe,
			 (unsigned long long)inactif);
	return s;
}

static char *meminfo_txt(uint64_t total, uint64_t dispo)
{
	char *s = malloc(160);
	if (s)
		snprintf(s, 160, "MemTotal:       %llu kB\nMemFree:          100 kB\nMemAvailable:   %llu kB\n",
			 (unsigned long long)total, (unsigned long long)dispo);
	return s;
}

static fl_lecture lecture(double t, uint64_t occ, uint64_t ina)
{
	fl_lecture l = {.t_s = t, .stat = stat_txt(occ, ina), .meminfo = meminfo_txt(1000, 500)};
	return l;
}

static fl_garde garde_defaut(void)
{
	fl_fichier f;
	fl_fichier_init(&f);
	fl_garde g = f.garde;
	fl_fichier_free(&f);
	return g;
}

static bool observer(fl_garde_etat *g, fl_lecture l, mh_buf *r)
{
	mh_buf_reset(r);
	bool a = fl_garde_observer(g, &l, r);
	fl_lecture_free(&l);
	return a;
}

static void lectures_de_proc(void)
{
	char *s = stat_txt(30, 70);
	fl_cpu_stat c;
	CHECK(fl_lire_proc_stat(s, &c) && c.total == 100 && c.inactif == 70);
	free(s);
	s = meminfo_txt(16, 4);
	uint64_t t, d;
	CHECK(fl_lire_meminfo(s, &t, &d) && t == 16 && d == 4);
	free(s);
	uint64_t tics;
	CHECK(fl_lire_pid_stat("1234 (mon (caster)) S 1 2 3 4 5 6 7 8 9 10 250 50 0 0 20 0 1 0", &tics) && tics == 300);
	uint64_t k;
	CHECK(fl_lire_champ_kio("Name:\tx\nVmRSS:\t  2048 kB\n", "VmRSS:", &k) && k == 2048);
	CHECK(!fl_lire_proc_stat("rien", &c));
}

static void processeur_haut_pendant_la_fenetre_arrete(void)
{
	fl_garde cfg = garde_defaut();
	cfg.fenetre_cpu_s = 30.0;
	cfg.max_cpu_pct = 85.0;
	fl_garde_etat g;
	fl_garde_new(&g, &cfg, 100.0);
	mh_buf r;
	mh_buf_init(&r, 0);
	uint64_t occ = 0, ina = 0;
	CHECK(!observer(&g, lecture(0.0, occ, ina), &r));
	bool ok = true;
	for (int t = 1; t <= 20; t++) {
		occ += 90;
		ina += 10;
		ok &= !observer(&g, lecture(t, occ, ina), &r);
	}
	occ += 50;
	ina += 50;
	ok &= !observer(&g, lecture(21.0, occ, ina), &r);
	CHECK(ok);
	int arret = 0;
	for (int t = 22; t <= 60; t++) {
		occ += 95;
		ina += 5;
		if (observer(&g, lecture(t, occ, ina), &r)) {
			arret = t;
			break;
		}
	}
	CHECK(arret == 52);
	const char *p = "arrêt de sécurité : processeur";
	CHECK(r.len >= strlen(p) && memcmp(r.data, p, strlen(p)) == 0);
	double m;
	CHECK(fl_garde_cpu_moyen(&g, &m) && m > 90.0);
	mh_buf_free(&r);
	fl_garde_free(&g);
}

static bool contient(const mh_buf *b, const char *s)
{
	size_t n = strlen(s);
	for (size_t i = 0; i + n <= b->len; i++)
		if (memcmp(b->data + i, s, n) == 0)
			return true;
	return false;
}

static void memoire_basse_arrete_tout_de_suite(void)
{
	fl_garde cfg = garde_defaut();
	fl_garde_etat g;
	fl_garde_new(&g, &cfg, 100.0);
	mh_buf r;
	mh_buf_init(&r, 0);
	fl_lecture l = lecture(0.0, 0, 0);
	free(l.meminfo);
	l.meminfo = meminfo_txt(1000, 200);
	CHECK(!observer(&g, l, &r));
	l = lecture(0.0, 0, 0);
	free(l.meminfo);
	l.meminfo = meminfo_txt(1000, 140);
	CHECK(observer(&g, l, &r));
	CHECK(contient(&r, "mémoire disponible à 14.0 %"));
	mh_buf_free(&r);
	fl_garde_free(&g);
}

static char *dupliquer(const char *s)
{
	size_t n = strlen(s) + 1;
	char *d = malloc(n);
	if (d)
		memcpy(d, s, n);
	return d;
}

static fl_lecture lecture_cible(double t, uint64_t tics, const char *status)
{
	char s[128];
	snprintf(s, sizeof s, "9 (caster) R 1 1 1 0 0 0 0 0 0 0 %llu 0 0 0", (unsigned long long)tics);
	fl_lecture l = {.t_s = t, .cible_stat = dupliquer(s), .cible_status = dupliquer(status)};
	return l;
}

static void processus_surveille_memoire_et_processeur(void)
{
	fl_garde cfg = garde_defaut();
	cfg.has_rss_max = true;
	cfg.cible_rss_max_mo = 100.0;
	cfg.has_cpu_max = true;
	cfg.cible_cpu_max_pct = 150.0;
	cfg.fenetre_cpu_s = 5.0;
	fl_garde_etat g;
	fl_garde_new(&g, &cfg, 100.0);
	mh_buf r;
	mh_buf_init(&r, 0);
	CHECK(!observer(&g, lecture_cible(0.0, 0, "VmRSS: 51200 kB\n"), &r));
	CHECK(g.has_rss && g.cible_rss_mo == 50.0);
	int arret = 0;
	for (int t = 1; t <= 10; t++)
		if (observer(&g, lecture_cible(t, 200 * (uint64_t)t, "VmRSS: 51200 kB\n"), &r)) {
			arret = t;
			break;
		}
	CHECK(arret == 6);
	CHECK(contient(&r, "200 % d'un cœur"));
	CHECK(observer(&g, lecture_cible(6.0, 1200, "VmRSS: 204800 kB\n"), &r));
	CHECK(contient(&r, "200 Mo"));
	mh_buf_free(&r);
	fl_garde_free(&g);
}

static void garde_sans_lecture_ne_fait_rien(void)
{
	fl_garde cfg = garde_defaut();
	fl_garde_etat g;
	fl_garde_new(&g, &cfg, 0.0);
	mh_buf r;
	mh_buf_init(&r, 0);
	fl_lecture l = {0};
	CHECK(!observer(&g, l, &r));
	mh_buf_free(&r);
	fl_garde_free(&g);
}

/* ---- mod.rs -------------------------------------------------------------------------------- */

static char *lire_fichier(const char *chemin, size_t *n)
{
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return nullptr;
	char *b = malloc(1 << 16);
	*n = b ? fread(b, 1, (1 << 16) - 1, f) : 0;
	fclose(f);
	if (b)
		b[*n] = 0;
	return b;
}

static bool str_eq(fl_str s, const char *t)
{
	return s.n == strlen(t) && memcmp(s.p, t, s.n) == 0;
}

static void remplacer_hote(fl_fichier *f, const char *h)
{
	free(f->caster.hote.p);
	f->caster.hote.p = dupliquer(h);
	f->caster.hote.n = strlen(h);
}

static double haversine_km(double lat1, double lon1, double lat2, double lon2)
{
	const double r = 3.14159265358979323846 / 180.0;
	double p1 = lat1 * r, p2 = lat2 * r, dp = p2 - p1, dl = (lon2 - lon1) * r;
	double a = pow(sin(dp / 2), 2) + cos(p1) * cos(p2) * pow(sin(dl / 2), 2);
	return 2.0 * 6371.0088 * asin(sqrt(a));
}

static void exemple(const char *racine)
{
	char chemin[512];
	snprintf(chemin, sizeof chemin, "%s/deploy/demo/flotte-exemple.toml", racine);
	size_t n = 0;
	char *t = lire_fichier(chemin, &n);
	CHECK(t != nullptr);
	if (!t)
		return;
	mh_buf err;
	mh_buf_init(&err, 0);
	fl_fichier f;
	fl_fichier_init(&f);
	/* fichier_exemple_valide */
	CHECK(fl_depuis_toml(t, n, &f, &err) == 0);
	CHECK(fl_valider(&f, false, &err) == 0);
	static const char *const NOMS[] = {"geometre", "tracteur", "moissonneuse", "voiture", "drone", "avion"};
	for (size_t i = 0; i < 6; i++) {
		bool vu = false;
		for (size_t k = 0; k < f.ngroupes; k++)
			vu |= str_eq(f.groupes[k].scenario, NOMS[i]);
		CHECK(vu);
	}
	CHECK(fl_hote_local(f.caster.hote.p, f.caster.hote.n));
	/* refus_crtk_et_accord_pour_un_caster_distant */
	remplacer_hote(&f, "caster.crtk.net");
	CHECK(fl_valider(&f, true, &err) != 0);
	remplacer_hote(&f, "CRTK.NET.");
	CHECK(fl_valider(&f, true, &err) != 0);
	remplacer_hote(&f, "caster.exemple.org");
	CHECK(fl_nombre_rovers(&f) > FL_MAX_ROVERS_SANS_ACCORD);
	CHECK(fl_valider(&f, false, &err) != 0);
	CHECK(fl_valider(&f, true, &err) == 0);
	static const char *const LOCAUX[] = {"127.0.0.1", "localhost", "caster", "192.168.1.7", "10.0.0.2", "::1"};
	for (size_t i = 0; i < 6; i++)
		CHECK(fl_hote_local(LOCAUX[i], strlen(LOCAUX[i])));
	CHECK(!fl_hote_local("8.8.8.8", 7));
	fl_fichier_free(&f);

	/* options_de_garde_en_ligne_de_commande */
	fl_fichier_init(&f);
	CHECK(fl_depuis_toml(t, n, &f, &err) == 0);
	char *opts[] = {"--max-cpu", "70", "--max-mem", "20", "--cible-nom", "caster", "--sans-garde",
			"--accord-proprietaire"};
	bool accord = false;
	CHECK(fl_appliquer_options(&f, 8, opts, &accord, &err) == 0 && accord);
	CHECK(f.garde.max_cpu_pct == 70.0 && f.garde.min_mem_disponible_pct == 20.0);
	CHECK(f.garde.has_cible_nom && str_eq(f.garde.cible_nom, "caster"));
	CHECK(!f.garde.actif);
	char *inconnue[] = {"--inconnue"}, *seule[] = {"--max-cpu"};
	CHECK(fl_appliquer_options(&f, 1, inconnue, &accord, &err) != 0);
	CHECK(fl_appliquer_options(&f, 1, seule, &accord, &err) != 0);

	/* plans_reproductibles_et_dans_la_zone */
	size_t na = 0, nb = 0;
	fl_plan *a = fl_planifier(&f, &na), *b = fl_planifier(&f, &nb);
	CHECK(a && b && na == fl_nombre_rovers(&f) && nb == na);
	if (a && b) {
		bool memes = true, zone = true, tri = true;
		for (size_t i = 0; i < na; i++) {
			memes &= a[i].id == b[i].id && a[i].graine == b[i].graine && a[i].lat0 == b[i].lat0 &&
				 a[i].lon0 == b[i].lon0;
			const fl_groupe *g = &f.groupes[a[i].groupe];
			zone &= haversine_km(a[i].lat0, a[i].lon0, g->centre[0], g->centre[1]) <= g->rayon_km + 0.01;
			if (i)
				tri &= a[i - 1].depart_s <= a[i].depart_s;
		}
		CHECK(memes);
		CHECK(zone);
		CHECK(tri);
	}
	free(a);
	free(b);
	fl_fichier_free(&f);
	mh_buf_free(&err);
	free(t);
}

static void limite_de_descripteurs(void)
{
	fl_rapport r = {0};
	mh_buf err;
	mh_buf_init(&err, 0);
	CHECK(fl_verifier_descripteurs(16, &r, &err) == 0);
	CHECK(r.d_souple >= 16 && r.d_dur >= r.d_souple);
	CHECK(fl_verifier_descripteurs(UINT64_MAX, &r, &err) != 0);
	CHECK(contient(&err, "descripteurs"));
	mh_buf_free(&err);
}

/* ---- messages relevés sur l'oracle --------------------------------------------------------- */

static void message(const char *toml, bool json, const char *attendu)
{
	fl_fichier f;
	fl_fichier_init(&f);
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = json ? fl_depuis_json(toml, strlen(toml), &f, &err) : fl_depuis_toml(toml, strlen(toml), &f, &err);
	bool ok = rc != 0 && err.len == strlen(attendu) && memcmp(err.data, attendu, err.len) == 0;
	if (!ok)
		fprintf(stderr, "obtenu : %.*s\n", (int)err.len, err.data ? err.data : "");
	CHECK(ok);
	mh_buf_free(&err);
	fl_fichier_free(&f);
}

static void messages(void)
{
	message("[caster]\nhote = \"127.0.0.1\"\nport = x\n", false,
		"fichier de flotte TOML illisible\n\nCaused by:\n    TOML parse error at line 3, column 8\n      |\n    3 | "
		"port = x\n      |        ^\n    string values must be quoted, expected literal string\n    ");
	message("[caster]\nhote = \"h\"\nport = 70000\n", false,
		"fichier de flotte TOML illisible\n\nCaused by:\n    TOML parse error at line 3, column 8\n      |\n    3 | "
		"port = 70000\n      |        ^^^^^\n    invalid value: integer `70000`, expected u16\n    ");
	message("{\"caster\": {\"hote\": \"a\", \"port\": 1}, \"flotte\": {\"paliers\": [18446744073709551616]}}", true,
		"fichier de flotte JSON illisible\n\nCaused by:\n    invalid type: floating point `1.8446744073709552e+19`, "
		"expected usize at line 1 column 80");
}

int main(int argc, char **argv)
{
	const char *racine = argc > 1 ? argv[1] : "../..";
	decode_1005_et_msm_octet_par_octet();
	crc_faux_signale_puis_resynchronise();
	corps_chunked_coupe_n_importe_ou();
	entetes_et_ages();
	requete();
	duree_des_coupures();
	detail_coupures();
	centiles_exacts_et_par_classes();
	stats_rover_bornees_et_bascules();
	lectures_de_proc();
	processeur_haut_pendant_la_fenetre_arrete();
	memoire_basse_arrete_tout_de_suite();
	processus_surveille_memoire_et_processeur();
	garde_sans_lecture_ne_fait_rien();
	exemple(racine);
	limite_de_descripteurs();
	messages();
	printf("test_sim_flotte : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
