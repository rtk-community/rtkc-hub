/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de src/gnss_sim_net.c (commandes réseau de gnss-sim). Le Rust n'a pas d'essai pour ces
 * commandes : les valeurs attendues sont celles des formules de crates/hub/src/bin/gnss_sim.rs
 * (Profile::at, Profile::quality, glonass_epoch) et les MSM4 émises par le vrai `gnss-sim source`
 * (première seconde, relevée sur 127.0.0.1). La doublure de vbsd est essayée sur une paire de
 * prises, avec un faux caster dans un fil. make compare-gnss-sim-net compare tout le reste au Rust,
 * octet pour octet.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>

#include "gnss_sim_net.h"
#include "ppp_cli.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static void profils(void)
{
	static const char *const NOMS[] = {"statique", "pieton", "agricole", "vehicule", "drone", "fige", "saut"};
	for (int i = 0; i < 7; i++)
		CHECK(mh_sim_profil_parse(NOMS[i]) == i);
	CHECK(mh_sim_profil_parse("Statique") < 0);
	CHECK(mh_sim_profil_parse("") < 0);
	CHECK(mh_sim_profil_parse("geometre") < 0); /* scénario de métier, pas un profil simple */
	double e, n, a;
	mh_sim_profil_at(MH_PROFIL_STATIQUE, 99.0, &e, &n, &a);
	CHECK(e == 0.0 && n == 0.0 && a == 100.0);
	mh_sim_profil_at(MH_PROFIL_FIGE, 5.0, &e, &n, &a);
	CHECK(e == 0.0 && n == 0.0 && a == 100.0);
	mh_sim_profil_at(MH_PROFIL_PIETON, 3.0, &e, &n, &a);
	CHECK(e == 1.2 * 3.0 && n == 0.0 && a == 100.0);
	mh_sim_profil_at(MH_PROFIL_AGRICOLE, 5.0, &e, &n, &a);
	CHECK(e == 12.5 && n == 0.0);
	mh_sim_profil_at(MH_PROFIL_AGRICOLE, 33.0, &e, &n, &a); /* deuxième passe : retour */
	CHECK(e == 57.5 && n == 3.0);
	mh_sim_profil_at(MH_PROFIL_AGRICOLE, 61.0, &e, &n, &a);
	CHECK(e == 12.5 && n == 6.0);
	mh_sim_profil_at(MH_PROFIL_VEHICULE, 2.0, &e, &n, &a);
	CHECK(e == 30.0 && n == 0.0);
	mh_sim_profil_at(MH_PROFIL_DRONE, 10.0, &e, &n, &a);
	CHECK(e == 10.0 && a == 120.0);
	mh_sim_profil_at(MH_PROFIL_DRONE, 40.0, &e, &n, &a); /* plafond de 60 m */
	CHECK(e == 40.0 && a == 160.0);
	mh_sim_profil_at(MH_PROFIL_SAUT, 19.999, &e, &n, &a);
	CHECK(e == 0.0);
	mh_sim_profil_at(MH_PROFIL_SAUT, 20.0, &e, &n, &a);
	CHECK(e == 50000.0 && n == 0.0 && a == 100.0);
	CHECK(mh_sim_profil_quality(MH_PROFIL_STATIQUE, 0.0) == 1);
	CHECK(mh_sim_profil_quality(MH_PROFIL_STATIQUE, 9.99) == 1);
	CHECK(mh_sim_profil_quality(MH_PROFIL_PIETON, 10.0) == 5);
	CHECK(mh_sim_profil_quality(MH_PROFIL_DRONE, 19.99) == 5);
	CHECK(mh_sim_profil_quality(MH_PROFIL_SAUT, 20.0) == 4);
	CHECK(mh_sim_profil_quality(MH_PROFIL_FIGE, 100.0) == 1);
}

static void epoques_glonass(void)
{
	/* (jour << 27) | ms du jour, à l'heure de Moscou (UTC+3), jour 0 = dimanche */
	CHECK(mh_sim_glonass_epoch(0) == 547'670'912u);
	CHECK(mh_sim_glonass_epoch(1'793'440'800'000) == 852'106'368u);
	CHECK(mh_sim_glonass_epoch(1'793'440'800'999) == 852'107'367u);
	CHECK(mh_sim_glonass_epoch(-1) == 547'670'911u);
	CHECK(mh_sim_glonass_epoch(-259'200'005) == 145'017'723u);
	CHECK(mh_sim_glonass_epoch(1'700'000'000'123) == 407'053'307u);
	CHECK(mh_sim_glonass_epoch(594'000'000) == 536'870'912u);
	CHECK(mh_sim_glonass_epoch(INT64_C(4'611'686'018'427'387'904)) == 738'076'544u);
}

static size_t hex(const char *h, uint8_t *out)
{
	size_t n = strlen(h) / 2;
	for (size_t i = 0; i < n; i++) {
		unsigned v = 0;
		sscanf(h + 2 * i, "%2x", &v);
		out[i] = (uint8_t)v;
	}
	return n;
}

/* Trois MSM4 de la première seconde du vrai `gnss-sim source` (horloge à pas, 31/10/2026 10:00 UTC). */
static void msm4(void)
{
	static const char *const ATTENDU[3] = {
	    ("43202a842f0ce000002515288600000000200080007ffffe96969696969696969696970040100401004010040100401000000000003d6"
	    "8000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68"
	    "000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d680"
	    "00000003d68000000003d68000000003d68"),
	    ("44602a842f0ce000005944042000000000200202007fffffa5a5a5a5a5a5a5a5c01004010040100401000000000003d68000000003d6"
	    "8000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68"
	    "000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d680"
	    "00000003d68000000003d68000000003d68000000003d680"),
	    ("43c02acb2881a0000060c0600000000000208000007ffa5a5a5a5a5a5c010040100401000000000003d68000000003d68000000003d6"
	    "8000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d68000000003d680"),
	};
	static const uint8_t S_GPS[] = {2, 5, 7, 11, 13, 15, 18, 20, 24, 29, 30}, G_GPS[] = {2, 16};
	static const uint8_t S_GAL[] = {1, 3, 4, 7, 9, 13, 21, 26}, G_GAL[] = {2, 14, 22};
	static const uint8_t S_GLO[] = {1, 2, 8, 9, 17, 18}, G_GLO[] = {2, 8};
	static const uint16_t TYPES[3] = {1074, 1094, 1084};
	const uint8_t *sats[3] = {S_GPS, S_GAL, S_GLO}, *sigs[3] = {G_GPS, G_GAL, G_GLO};
	size_t ns[3] = {sizeof S_GPS, sizeof S_GAL, sizeof S_GLO}, ng[3] = {sizeof G_GPS, sizeof G_GAL, sizeof G_GLO};
	for (int k = 0; k < 3; k++) {
		uint8_t att[1024], got[1024];
		size_t n = hex(ATTENDU[k], att);
		/* époque : bits 24 à 53 de l'attendu */
		uint64_t v = 0;
		for (int i = 0; i < 8; i++)
			v = v << 8 | att[i];
		uint32_t epoch = (uint32_t)(v >> (64 - 54)) & 0x3FFF'FFFFu;
		CHECK(epoch == (k < 2 ? 554'419'000u : mh_sim_glonass_epoch(1'793'440'801'000)));
		size_t m = mh_sim_msm4(TYPES[k], 42, epoch, sats[k], ns[k], sigs[k], ng[k], got, sizeof got);
		CHECK(m == n);
		CHECK(m == n && !memcmp(got, att, n));
	}
	/* 64 cellules : masque de cellules plein (u64::MAX) */
	uint8_t s8[8] = {1, 2, 3, 4, 5, 6, 7, 8}, g8[8] = {1, 2, 3, 4, 5, 6, 7, 8}, out[1024];
	size_t m = mh_sim_msm4(1074, 1, 0, s8, 8, g8, 8, out, sizeof out);
	size_t bits = 12 + 12 + 30 + 19 + 64 + 32 + 64 + 8 * 18 + 64 * 48;
	CHECK(m == (bits + 7) / 8);
	/* masque de cellules : 64 bits à 1 après l'en-tête de 169 bits */
	bool plein = true;
	for (size_t b = 169; b < 169 + 64; b++)
		plein &= (out[b / 8] >> (7 - b % 8)) & 1;
	CHECK(plein);
}

/* ---- doublure de vbsd sur une paire de prises, faux caster dans un fil ------------------------- */

typedef struct {
	int l;
	const char *table;
	char requetes[4][512];
	int n;
} faux_caster;

static void *caster_fil(void *arg)
{
	faux_caster *c = arg;
	for (;;) {
		int s = accept(c->l, nullptr, nullptr);
		if (s < 0)
			return nullptr;
		char h[512] = "";
		size_t n = 0;
		while (n + 1 < sizeof h && !strstr(h, "\r\n\r\n")) {
			ssize_t r = read(s, h + n, 1);
			if (r <= 0)
				break;
			n += (size_t)r;
			h[n] = 0;
		}
		if (c->n < 4)
			snprintf(c->requetes[c->n++], sizeof c->requetes[0], "%s", h);
		char rep[2048];
		if (!strncmp(h, "GET / ", 6))
			snprintf(rep, sizeof rep,
				 "HTTP/1.1 200 OK\r\nContent-Type: gnss/sourcetable\r\nContent-Length: %zu\r\n\r\n%s",
				 strlen(c->table), c->table);
		else
			snprintf(rep, sizeof rep, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
		(void)!write(s, rep, strlen(rep));
		close(s);
	}
}

/* Envoie `req` à la doublure, rend ce qu'elle a répondu (et son erreur éventuelle dans err). */
static int session_n(const char *req, size_t rl, uint16_t port, double min_km, double max_km, char *rep, size_t cap, char *err,
		   size_t el)
{
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0)
		return -2;
	(void)!write(sv[0], req, rl);
	shutdown(sv[0], SHUT_WR);
	err[0] = 0;
	int rc = mh_sim_vbsd_session(sv[1], "127.0.0.1", port, min_km, max_km, 20, err, el);
	close(sv[1]);
	size_t n = 0;
	ssize_t r;
	while (n + 1 < cap && (r = read(sv[0], rep + n, cap - 1 - n)) > 0)
		n += (size_t)r;
	rep[n] = 0;
	close(sv[0]);
	return rc;
}

#define session(req, ...) session_n(req, sizeof(req) - 1, __VA_ARGS__)

static void vbsd(void)
{
	faux_caster c = {.table = "STR;LOIN;L;RTCM 3.3;;2;GPS;N;FRA;46.0000;2.0000;0;0;s;none;B;N;0;\r\n"
				  "STR;NMEA;N;RTCM 3.3;;2;GPS;N;FRA;45.0010;2.0000;1;0;s;none;B;N;0;\r\n"
				  "STR;PRES;P;RTCM 3.3;;2;GPS;N;FRA;45.1000;2.0000;0;0;s;none;B;N;0;\r\n"
				  "STR;ZERO;Z;RTCM 3.3;;2;GPS;N;FRA;0.0000;0.0000;0;0;s;none;B;N;0;\r\n"
				  "ENDSOURCETABLE\r\n"};
	c.l = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t al = sizeof a;
	CHECK(c.l >= 0 && !bind(c.l, (struct sockaddr *)&a, sizeof a) && !listen(c.l, 8) &&
	      !getsockname(c.l, (struct sockaddr *)&a, &al));
	uint16_t port = ntohs(a.sin_port);
	pthread_t t;
	CHECK(!pthread_create(&t, nullptr, caster_fil, &c));
	char rep[4096], err[512];

	/* GET / : la sourcetable de la doublure, sans demander celle du caster */
	CHECK(session("GET / HTTP/1.1\r\n\r\n", port, 13, 60, rep, sizeof rep, err, sizeof err) == 0);
	CHECK(!strncmp(rep, "SOURCETABLE 200 OK\r\n", 20) && strstr(rep, "ENDSOURCETABLE\r\n"));
	CHECK(session("", port, 13, 60, rep, sizeof rep, err, sizeof err) == 0); /* rien reçu : chemin « / » */
	CHECK(!strncmp(rep, "SOURCETABLE", 11));
	/* chemin fautif : 404, NTRIP 1 ou 2 */
	CHECK(session("GET /91/2 HTTP/1.1\r\n\r\n", port, 13, 60, rep, sizeof rep, err, sizeof err) == 0);
	CHECK(!strcmp(rep, "HTTP/1.1 404 Not Found\r\nNtrip-Version: Ntrip/2.0\r\nServer: NTRIP vbsd-sim/0.1\r\n"
			   "Content-Length: 0\r\nX-VBS-Reason: mountpoint must be /LAT/LON/ALT\r\nConnection: close\r\n\r\n"));
	/* octet nul dans le chemin : non lisible, comme la String du Rust */
	CHECK(session("GET /45\0" "1/2 HTTP/1.1\r\n\r\n", port, 13, 60, rep, sizeof rep, err, sizeof err) == 0);
	CHECK(strstr(rep, "X-VBS-Reason: mountpoint must be /LAT/LON/ALT\r\n") != nullptr);
	/* R1 : base à 11,1 km sous 13 km (la base NMEA, plus proche, est ignorée) */
	CHECK(session("GET /45/2 HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n\r\n", port, 13, 60, rep, sizeof rep, err,
		      sizeof err) == 0);
	CHECK(strstr(rep, "X-VBS-Rule: R1\r\nX-VBS-Reason: covered, nearest base 11.1 km under 13 km\r\n") != nullptr);
	/* R5 : au-delà de la fenêtre */
	CHECK(session("GET /40/2/50 HTTP/1.0\r\n\r\n", port, 1, 60, rep, sizeof rep, err, sizeof err) == 0);
	CHECK(strstr(rep, "X-VBS-Rule: R5\r\nX-VBS-Reason: out of range, nearest base 567.1 km over 60 km\r\n"));
	/* servie : la base PRES est refusée par le caster (404) : erreur de la connexion */
	CHECK(session("GET /45/2 HTTP/1.1\r\n\r\n", port, 1, 60, rep, sizeof rep, err, sizeof err) == -1);
	CHECK(rep[0] == 0 && err[0] != 0);
	/* octets non UTF-8 dans la requête */
	CHECK(session("GET /\xff HTTP/1.1\r\n\r\n", port, 1, 60, rep, sizeof rep, err, sizeof err) == -1);
	CHECK(!strcmp(err, "invalid utf-8 sequence of 1 bytes from index 5"));
	/* messages de l'Utf8Error du Rust (relevés avec rustc : String::from_utf8(..).utf8_error()) */
	static const struct {
		const char *octets;
		size_t n;
		const char *message;
	} U8[] = {
#define U(o, m) {o, sizeof(o) - 1, m}
	    U("GET /\xc3", "incomplete utf-8 byte sequence from index 5"),
	    U("GET /\xc3\n", "invalid utf-8 sequence of 1 bytes from index 5"),
	    U("\xe0\x80\x80\n", "invalid utf-8 sequence of 1 bytes from index 0"),
	    U("\xe0\xa0\n", "invalid utf-8 sequence of 2 bytes from index 0"),
	    U("\xe0\xa0", "incomplete utf-8 byte sequence from index 0"),
	    U("\xed\xa0\x80\n", "invalid utf-8 sequence of 1 bytes from index 0"),
	    U("\xf0\x90\x80\n", "invalid utf-8 sequence of 3 bytes from index 0"),
	    U("\xf0\x90\x80", "incomplete utf-8 byte sequence from index 0"),
	    U("\xf0\x90\x80\x80\xf5\n", "invalid utf-8 sequence of 1 bytes from index 4"),
	    U("\xf4\x90\n", "invalid utf-8 sequence of 1 bytes from index 0"),
	    U("ok\xc0\xaf\n", "invalid utf-8 sequence of 1 bytes from index 2"),
	    U("\xe1\x80\xc0\n", "invalid utf-8 sequence of 2 bytes from index 0"),
	    U("\xc2\xa9\xf1\x80\x80\x41\n", "invalid utf-8 sequence of 3 bytes from index 2"),
#undef U
	};
	for (size_t i = 0; i < sizeof U8 / sizeof U8[0]; i++) {
		CHECK(session_n(U8[i].octets, U8[i].n, port, 1, 60, rep, sizeof rep, err, sizeof err) == -1);
		CHECK(!strcmp(err, U8[i].message));
	}
	/* deuxième ligne (en-tête) fautive : index compté depuis le début de cette ligne */
	CHECK(session("GET / HTTP/1.1\r\nNtrip-Version: \xff\r\n\r\n", port, 1, 60, rep, sizeof rep, err,
		      sizeof err) == -1);
	CHECK(!strcmp(err, "invalid utf-8 sequence of 1 bytes from index 15"));
	/* sourcetable injoignable */
	CHECK(session("GET /45/2 HTTP/1.1\r\n\r\n", 1, 1, 60, rep, sizeof rep, err, sizeof err) == -1);
	CHECK(strstr(err, "Connection refused") != nullptr);
	shutdown(c.l, SHUT_RDWR);
	close(c.l);
	pthread_join(t, nullptr);
	CHECK(c.n >= 3 && strstr(c.requetes[0], "GET / HTTP/1.1\r\n") && strstr(c.requetes[0], "User-Agent: NTRIP RtkcHub/"));
}

/* Caster factice (faux_caster.rs) : une connexion par paire de prises ; sourcetable relevée sur
 * le vrai `gnss-sim caster-factice`, refus, bases fixes, NEAR et VBS (essai
 * near_et_vbs_suivent_la_position du Rust). */
static size_t factice(const char *req, size_t rl, uint8_t *out, size_t cap, int *refus)
{
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0)
		return 0;
	if (write(sv[0], req, rl) != (ssize_t)rl)
		return 0;
	shutdown(sv[0], SHUT_WR);
	*refus = mh_sim_factice_session(sv[1], 10);
	close(sv[1]);
	size_t n = 0;
	ssize_t k;
	while (n < cap && (k = read(sv[0], out + n, cap - n)) > 0)
		n += (size_t)k;
	close(sv[0]);
	return n;
}

/* station de la première trame 1005 après l'en-tête */
static int factice_station(const uint8_t *b, size_t n)
{
	for (size_t i = 0; i + 6 <= n; i++)
		if (b[i] == 0xD3 && ((b[i + 3] << 4) | (b[i + 4] >> 4)) == 1005)
			return ((b[i + 4] & 0xF) << 8) | b[i + 5];
	return -1;
}

static void caster_factice(void)
{
	static uint8_t o[1 << 16];
	int refus;
	static const char ST[] = "SOURCETABLE 200 OK\r\n\r\nSTR;BASE11;BASE11;RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;43.70;4.45;0;0;faux;none;B;N;500;\r\nSTR;BASE12;BASE12;RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;43.70;4.80;0;0;faux;none;B;N;500;\r\nSTR;BASE13;BASE13;RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;43.70;5.15;0;0;faux;none;B;N;500;\r\nSTR;BASE21;BASE21;RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;43.95;4.45;0;0;faux;none;B;N;500;\r\nSTR;BASE22;BASE22;RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;43.95;4.80;0;0;faux;none;B;N;500;\r\nSTR;BASE23;BASE23;RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;43.95;5.15;0;0;faux;none;B;N;500;\r\nSTR;BASE31;BASE31;RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;44.20;4.45;0;0;faux;none;B;N;500;\r\nSTR;BASE32;BASE32;RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;44.20;4.80;0;0;faux;none;B;N;500;\r\nSTR;BASE33;BASE33;RTCM 3.3;1005(1),1074(1);2;GPS;FAUX;FRA;44.20;5.15;0;0;faux;none;B;N;500;\r\nENDSOURCETABLE\r\n";
	size_t n = factice("GET / HTTP/1.0\r\n\r\n", 18, o, sizeof o, &refus);
	CHECK(n == sizeof ST - 1 && !memcmp(o, ST, n) && refus == 0);
	n = factice("GET\r\n\r\n", 7, o, sizeof o, &refus); /* chemin absent : « / » */
	CHECK(n == sizeof ST - 1 && !memcmp(o, ST, n));
	static const char R401[] = "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n";
	static const char Q1[] = "GET /BASE11 HTTP/1.1\r\nAuthorization: Basic eDp5\r\n\r\n";
	n = factice(Q1, sizeof Q1 - 1, o, sizeof o, &refus);
	CHECK(n == sizeof R401 - 1 && !memcmp(o, R401, n) && refus == 1);
	static const char R404[] = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n";
	static const char Q2[] = "GET /BASE44 HTTP/1.1\r\nAuthorization: Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ==\r\n\r\n";
	n = factice(Q2, sizeof Q2 - 1, o, sizeof o, &refus);
	CHECK(n == sizeof R404 - 1 && !memcmp(o, R404, n) && refus == 1);
	static const char Q3[] = "GET /BASE23 HTTP/1.1\r\nauthorization :  Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ==  \r\n\r\n";
	n = factice(Q3, sizeof Q3 - 1, o, sizeof o, &refus);
	CHECK(n > 14 && !memcmp(o, "ICY 200 OK\r\n\r\n", 14) && factice_station(o, n) == 123);
	/* NEAR : (43.71, 4.46) → BASE11 (111) ; (44.19, 5.10) → BASE33 (133) ; sans GGA, rien */
	static const char Q4[] = "GET /NEAR HTTP/1.1\r\nNtrip-Version: Ntrip/2.0\r\n"
				 "Authorization: Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ==\r\n"
				 "Ntrip-GGA: $GPGGA,101500.00,4342.60000,N,00427.60000,E,1,12,1.0,100.0,M,0.0,M,,*5A\r\n\r\n";
	n = factice(Q4, sizeof Q4 - 1, o, sizeof o, &refus);
	CHECK(n > 20 && !memcmp(o, "HTTP/1.1 200 OK", 15) && factice_station(o, n) == 111);
	static const char Q5[] = "GET /NEAR HTTP/1.1\r\nAuthorization: Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ==\r\n\r\n"
				 "$GPGGA,101500.00,4411.40000,N,00506.00000,E,1,12,1.0,100.0,M,0.0,M,,*5D\r\n";
	n = factice(Q5, sizeof Q5 - 1, o, sizeof o, &refus);
	CHECK(factice_station(o, n) == 133);
	static const char Q6[] = "GET /NEAR HTTP/1.1\r\nAuthorization: Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ==\r\n\r\n";
	n = factice(Q6, sizeof Q6 - 1, o, sizeof o, &refus);
	CHECK(n == 14 && factice_station(o, n) < 0);
	static const char Q7[] = "GET /VBS HTTP/1.1\r\nAuthorization: Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ==\r\n\r\n"
				 "$GPGGA,101500.00,4354.00000,N,00448.00000,E,1,12,1.0,100.0,M,0.0,M,,*54\r\n";
	static const char Q8[] = "GET /VBS HTTP/1.1\r\nAuthorization: Basic Y2VudGlwZWRlOmNlbnRpcGVkZQ==\r\n\r\n"
				 "$GPGGA,101500.00,4354.00000,N,00454.00000,E,1,12,1.0,100.0,M,0.0,M,,*59\r\n";
	n = factice(Q7, sizeof Q7 - 1, o, sizeof o, &refus);
	int v1 = factice_station(o, n);
	n = factice(Q8, sizeof Q8 - 1, o, sizeof o, &refus);
	int v2 = factice_station(o, n);
	CHECK(v1 >= 1000 && v2 >= 1000 && v1 != v2);
	/* en-tête de plus de 8 192 octets sans fin : fermé sans réponse */
	static char longue[9000];
	memset(longue, 'a', sizeof longue);
	n = factice(longue, sizeof longue, o, sizeof o, &refus);
	CHECK(n == 0);
}

int main(void)
{
	profils();
	epoques_glonass();
	msm4();
	vbsd();
	caster_factice();
	printf("test_gnss_sim_net : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
