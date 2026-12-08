// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de l'API d'administration JSON (src/admin/api.c, docs/contrats/admin-api.md § 1 à § 3) :
// paramètres sans décodage, identifiant de `drop`, champs d'une GGA, position d'une 1005/1006
// (valeurs du banc 06), réels « %.17g », JSON de chaque page octet pour octet (forme de l'actuel)
// puis relu par jansson, échappement, réponses (src/ntrip/reponse.c), jeton Bearer
// (src/acces/auth.c). Mots de passe d'essai factices.

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "acces/auth.h"
#include "admin/api.h"
#include "commun/erreur.h"
#include "harnais.h"
#include "ntrip/reponse.h"
#include "rtcm/decoupe.h"

[[nodiscard]] static bool param(const char *texte, const char *nom, const char *attendu)
{
	const char *v = nullptr;
	size_t lv = 0;
	bool ok = api_parametre(texte, strlen(texte), nom, &v, &lv);
	if (attendu == nullptr) {
		return !ok;
	}
	return ok && lv == strlen(attendu) && memcmp(v, attendu, lv) == 0;
}

static void essai_parametres(void)
{
	VERIFIE(param("user=admin&password=x", "user", "admin"));
	VERIFIE(param("user=admin&password=x", "password", "x"));
	VERIFIE(param("user=admin&password=x", "pass", nullptr));      // préfixe : pas le même nom
	VERIFIE(param("xuser=a&user=b", "user", "b"));                   // suffixe non plus
	VERIFIE(param("user=a&user=b", "user", "a"));                    // le premier compte
	VERIFIE(param("password=a%2Db+c", "password", "a%2Db+c"));       // aucun décodage (actuel)
	VERIFIE(param("user&user=b", "user", "b"));                      // sans « = » : ignoré
	VERIFIE(param("id=", "id", ""));                                 // valeur vide
	VERIFIE(param("&&id=3&", "id", "3"));
	VERIFIE(param("", "id", nullptr));
	VERIFIE(param("id=1=2", "id", "1=2"));
	// Longueur donnée : rien n'est lu au-delà.
	const char *v;
	size_t lv;
	VERIFIE(!api_parametre("id=3", 2, "id", &v, &lv));
	VERIFIE(api_parametre("id=3&x", 4, "id", &v, &lv) && lv == 1 && v[0] == '3');
}

static void essai_identifiant(void)
{
	uint64_t id = 7;
	VERIFIE(api_identifiant("0", 1, &id) && id == 0);
	VERIFIE(api_identifiant("42", 2, &id) && id == 42);
	VERIFIE(api_identifiant("18446744073709551615", 20, &id) && id == UINT64_MAX);
	static const char *const refuses[] = {"", "abc", "3x", "-1", "+1", " 1", "18446744073709551616",
					      "99999999999999999999", "000000000000000000001"};
	for (size_t k = 0; k < sizeof refuses / sizeof refuses[0]; k++) {
		id = 7;
		VERIFIE(!api_identifiant(refuses[k], strlen(refuses[k]), &id));
		VERIFIE_ENTIERS(id, 7); // inchangé
	}
}

static void essai_gga(void)
{
	static const char l[] = "$GPGGA,120000.00,4851.000,N,00221.000,E,4,12,0.8,35.5,M,47.0,M,1.5,0000*5B";
	struct api_gga g;
	api_gga_champs(l, sizeof l - 1, &g);
	VERIFIE_CHAINES(g.utc, "120000.00");
	VERIFIE_ENTIERS(g.qualite, 4);
	VERIFIE_ENTIERS(g.satellites, 12);
	VERIFIE(g.hdop == 0.8f && g.altitude == 35.5f);
	VERIFIE(g.age_lu && g.age == 1.5f);
	// Champs vides ou illisibles : 0 ; âge absent.
	static const char vide[] = "$GPGGA,,4851.000,N,00221.000,E,x,,abc,,M,47.0,M,,0000*00";
	api_gga_champs(vide, sizeof vide - 1, &g);
	VERIFIE_CHAINES(g.utc, "");
	VERIFIE(g.qualite == 0 && g.satellites == 0 && g.hdop == 0.0f && g.altitude == 0.0f && !g.age_lu);
	// Heure trop longue : coupée ; ligne courte : le reste à 0.
	static const char longue[] = "$GPGGA,0123456789012345678901,1";
	api_gga_champs(longue, sizeof longue - 1, &g);
	VERIFIE_ENTIERS(strlen(g.utc), API_UTC_MAX - 1);
	VERIFIE(g.qualite == 0 && !g.age_lu);
	api_gga_champs("", 0, &g);
	VERIFIE_CHAINES(g.utc, "");
	// Réel non fini : 0.
	static const char infini[] = "$GPGGA,1,2,N,3,E,1,5,inf,nan,M,0,M,1e999,*00";
	api_gga_champs(infini, sizeof infini - 1, &g);
	VERIFIE(g.hdop == 0.0f && g.altitude == 0.0f && !g.age_lu);
}

// Écrit `nb` bits de `v` à partir du bit `debut`.
static void poser(unsigned char *o, size_t debut, unsigned int nb, uint64_t v)
{
	for (unsigned int k = 0; k < nb; k++) {
		size_t b = debut + k;
		unsigned int bit = (unsigned int)(v >> (nb - 1 - k)) & 1;
		o[b / 8] = (unsigned char)(o[b / 8] | (bit << (7 - b % 8)));
	}
}

// Trame 1005 complète : en-tête, 19 octets de message, CRC.
static void trame_1005(unsigned int type, int64_t x, int64_t y, int64_t z, unsigned char t[25])
{
	memset(t, 0, 25);
	t[0] = 0xd3;
	t[2] = 19;
	unsigned char *m = t + 3;
	poser(m, 0, 12, type);
	poser(m, 12, 12, 1);
	poser(m, 34, 38, (uint64_t)x & (((uint64_t)1 << 38) - 1));
	poser(m, 74, 38, (uint64_t)y & (((uint64_t)1 << 38) - 1));
	poser(m, 114, 38, (uint64_t)z & (((uint64_t)1 << 38) - 1));
	uint32_t crc = rtcm_crc24q(t, 22);
	t[22] = (unsigned char)(crc >> 16);
	t[23] = (unsigned char)(crc >> 8);
	t[24] = (unsigned char)crc;
}

static void essai_position(void)
{
	// Valeurs du banc 06 (a2) : la hauteur est celle qu'écrit l'actuel, à l'octet près.
	unsigned char t[25];
	trame_1005(1005, 42015393976, 1724238334, 47796736995, t);
	struct api_position p;
	VERIFIE(api_position_trame(t, sizeof t, &p));
	VERIFIE_ENTIERS(p.x, 42015393976);
	VERIFIE_ENTIERS(p.y, 1724238334);
	VERIFIE_ENTIERS(p.z, 47796736995);
	char b[40];
	api_reel(p.alt, b, sizeof b);
	VERIFIE_CHAINES(b, "100.00001789070666");
	api_reel((double)(float)p.lat, b, sizeof b);
	VERIFIE_CHAINES(b, "48.849998474121094");
	api_reel((double)(float)p.lon, b, sizeof b);
	VERIFIE_CHAINES(b, "2.3499999046325684");
	// Négatifs (38 bits signés), 1006.
	trame_1005(1006, -42015393976, -1724238334, -47796736995, t);
	VERIFIE(api_position_trame(t, sizeof t, &p));
	VERIFIE_ENTIERS(p.x, -42015393976);
	VERIFIE_ENTIERS(p.z, -47796736995);
	VERIFIE(fabs(p.lat + 48.85) < 1e-6 && fabs(p.lon - (2.35 - 180.0)) < 1e-6);
	// Autre type, trop court : refusé.
	trame_1005(1004, 1, 2, 3, t);
	VERIFIE(!api_position_trame(t, sizeof t, &p));
	trame_1005(1005, 1, 2, 3, t);
	VERIFIE(!api_position_trame(t, 24, &p));
	// Pôle : hauteur tirée de z ; origine : pas de division par zéro qui échappe.
	double lat, lon, alt;
	api_ecef_geo(0.0, 0.0, 6356852.314245, &lat, &lon, &alt);
	VERIFIE(fabs(lat - 90.0) < 1e-9 && fabs(alt - 100.0) < 1e-3);
	api_ecef_geo(0.0, 0.0, 0.0, &lat, &lon, &alt);
	VERIFIE(isfinite(lat) && isfinite(lon));
}

static void essai_reels(void)
{
	static const struct {
		double v;
		const char *attendu;
	} CAS[] = {
		{46.0, "46.0"},
		{0.0, "0.0"},
		{-3.0, "-3.0"},
		{0.5, "0.5"},
		{(double)0.8f, "0.80000001192092896"},
		{1e300, "1.0000000000000001e+300"},
		{INFINITY, "null"},
		{NAN, "null"},
	};
	for (size_t k = 0; k < sizeof CAS / sizeof CAS[0]; k++) {
		char b[40];
		api_reel(CAS[k].v, b, sizeof b);
		VERIFIE_CHAINES(b, CAS[k].attendu);
	}
}

// Le corps rendu est celui attendu, octet pour octet, et du JSON valide pour jansson.
static void verifier_corps(bool ok, char *corps, size_t n, const char *attendu)
{
	VERIFIE(ok);
	if (!ok) {
		return;
	}
	VERIFIE_ENTIERS(n, strlen(corps));
	VERIFIE_CHAINES(corps, attendu);
	json_error_t e;
	json_t *j = json_loadb(corps, n, 0, &e);
	VERIFIE(j != nullptr);
	json_decref(j);
	free(corps);
}

static void essai_net(void)
{
	char *corps;
	size_t n;
	bool ok;
	ok = api_ecrire_net(nullptr, 0, &corps, &n);
	verifier_corps(ok, corps, n, "{ }");

	struct api_connexion c[2] = {
		{.id = 2,
		 .type = "source",
		 .local_ip = "127.0.0.1",
		 .local_port = 2101,
		 .ip = "127.0.0.1",
		 .port = 40000,
		 .recus = 1234,
		 .envoyes = 0,
		 .montage = "BASE1",
		 .user_agent = "NTRIP essai",
		 .tcp_lu = true,
		 .tcp = {.rtt = 1, .rttvar = 2, .snd_mss = 3, .rcv_mss = 4, .last_data_recv = 5, .rcv_wnd = 6},
		 .debut_ms = 1795809764123},
		{.id = 3,
		 .type = "client",
		 .local_ip = "::1",
		 .local_port = 2101,
		 .ip = "::1",
		 .port = 40001,
		 .recus = 10,
		 .envoyes = 438,
		 .joker = false,
		 .montage = "NEAR",
		 .client = true,
		 .virtuel = true,
		 .montage_servi = "BASE1",
		 .distance_lue = true,
		 .distance_km = 2.5f,
		 .position = true,
		 .lat = 48.5f,
		 .lon = 2.25f,
		 .gga = "$GPGGA,120000.00,4851.000,N,00221.000,E,4,12,0.5,35.5,M,47.0,M,,0000*5B",
		 .gga_nb = 3,
		 .gga_faux = 1,
		 .gga_ms = 1795809765000,
		 .vbs = true,
		 .vbs_actif = true,
		 .vbs_attache_s = 12,
		 .vbs_reessai_s = 0,
		 .debut_ms = -1},
	};
	ok = api_ecrire_net(c, 2, &corps, &n);
	verifier_corps(ok, corps, n,
		       "{ \"2\": { \"local\": { \"ip\": \"127.0.0.1\", \"port\": 2101 }, \"ip\": \"127.0.0.1\", "
		       "\"port\": 40000, \"id\": 2, \"received_bytes\": 1234, \"sent_bytes\": 0, \"type\": \"source\", "
		       "\"wildcard\": false, \"mountpoint\": \"BASE1\", \"user_agent\": \"NTRIP essai\", \"tcp_info\": { "
		       "\"rtt\": 1, \"rttvar\": 2, \"snd_mss\": 3, \"rcv_mss\": 4, \"last_data_recv\": 5, \"rcv_wnd\": 6 }, "
		       "\"start\": \"2026-11-27T20:02:44.123Z\" }, "
		       "\"3\": { \"local\": { \"ip\": \"::1\", \"port\": 2101 }, \"ip\": \"::1\", \"port\": 40001, "
		       "\"id\": 3, \"received_bytes\": 10, \"sent_bytes\": 438, \"type\": \"client\", \"wildcard\": false, "
		       "\"mountpoint\": \"NEAR\", \"source_virtual\": true, \"virtual_mountpoint\": \"BASE1\", "
		       "\"distance_km\": 2.5, \"position\": { \"lat\": 48.5, \"lon\": 2.25 }, \"gga\": { \"count\": 3, "
		       "\"bad_count\": 1, \"date\": \"2026-11-27T20:02:45.000Z\", \"utc\": \"120000.00\", \"quality\": 4, "
		       "\"nsats\": 12, \"hdop\": 0.5, \"alt\": 35.5 }, \"vbs\": { \"active\": true, \"attached_s\": 12, "
		       "\"retry_after_s\": 0 }, \"tcp_info\": { }, \"start\": null } }");
}

static void essai_echappement(void)
{
	// Guillemet, barre, contrôles, UTF-8 valide gardé, octet invalide en \u00XX, « / » non échappé.
	struct api_connexion c = {.id = 1, .type = "client", .montage = "a\"b\\c\n\t\x01" "\xc3\xa9/\xff", .debut_ms = -1};
	char *corps;
	size_t n;
	bool ok = api_ecrire_net(&c, 1, &corps, &n);
	VERIFIE(ok);
	if (!ok) {
		return;
	}
	VERIFIE(strstr(corps, "\"mountpoint\": \"a\\\"b\\\\c\\n\\t\\u0001\xc3\xa9/\\u00ff\"") != nullptr);
	json_error_t e;
	json_t *j = json_loadb(corps, n, 0, &e);
	VERIFIE(j != nullptr);
	const char *m = json_string_value(json_object_get(json_object_get(j, "1"), "mountpoint"));
	VERIFIE(m != nullptr && strcmp(m, "a\"b\\c\n\t\x01\xc3\xa9/\xc3\xbf") == 0);
	json_decref(j);
	free(corps);
	// UTF-8 tronqué, surlong, suite de substitution : jamais recopiés tels quels.
	static const char *const mauvais[] = {"\xc3", "\xc0\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xe2\x82"};
	for (size_t k = 0; k < sizeof mauvais / sizeof mauvais[0]; k++) {
		c.montage = mauvais[k];
		ok = api_ecrire_net(&c, 1, &corps, &n);
		VERIFIE(ok);
		if (ok) {
			j = json_loadb(corps, n, 0, &e);
			VERIFIE(j != nullptr);
			json_decref(j);
			free(corps);
		}
	}
}

static void essai_rtcm(void)
{
	char *corps;
	size_t n;
	bool ok;
	ok = api_ecrire_rtcm(nullptr, 0, &corps, &n);
	verifier_corps(ok, corps, n, "{ }");
	const struct api_compte_type types[] = {{1077, 10}, {1005, 2}, {1087, 10}};
	struct api_base b[2] = {
		{.nom = "BASE1",
		 .paquets = 22,
		 .octets = 4000,
		 .dernier_paquet_s = 1795809764,
		 .types = types,
		 .nb_types = 3,
		 .position = true,
		 .pos = {.x = 42015393976, .y = 1724238334, .z = 47796736995, .lat = 48.85, .lon = 2.35, .alt = 100.5},
		 .position_ms = 1795809764000},
		{.nom = "BASE2", .dernier_paquet_s = -1},
	};
	ok = api_ecrire_rtcm(b, 2, &corps, &n);
	verifier_corps(ok, corps, n,
		       "{ \"BASE1\": { \"types\": \"1005,1077,1087\", \"packets\": 22, \"bytes\": 4000, "
		       "\"last_packet\": 1795809764, \"counts\": { \"1077\": 10, \"1005\": 2, \"1087\": 10 }, \"pos\": { "
		       "\"x\": 42015393976, \"y\": 1724238334, \"z\": 47796736995, \"lat\": 48.849998474121094, "
		       "\"lon\": 2.3499999046325684, \"alt\": 100.5, \"date\": \"2026-11-27T20:02:44.000Z\" } }, "
		       "\"BASE2\": { \"types\": \"\", \"packets\": 0, \"bytes\": 0, \"counts\": { } } }");
}

static void essai_tables(void)
{
	char *corps;
	size_t n;
	bool ok;
	ok = api_ecrire_tables(nullptr, 0, &corps, &n);
	verifier_corps(ok, corps, n,
		       "[ { \"host\": \"LOCAL\", \"port\": 0, \"tls\": false, \"pullable\": false, \"priority\": 90, "
		       "\"mountpoints\": { } } ]");
	const struct api_str s[] = {
		{.nom = "BASE1", .ligne = "STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;", .lat = 48.85,
		 .lon = 2.35},
		{.nom = "NEAR", .ligne = "STR;NEAR;x;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;", .lat = 46.0, .lon = 2.0,
		 .virtuel = true},
	};
	ok = api_ecrire_tables(s, 2, &corps, &n);
	verifier_corps(ok, corps, n,
		       "[ { \"host\": \"LOCAL\", \"port\": 0, \"tls\": false, \"pullable\": false, \"priority\": 90, "
		       "\"mountpoints\": { \"BASE1\": { \"str\": \"STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;"
		       "none;B;N;0;\", \"lat\": 48.849998474121094, \"lon\": 2.3499999046325684, \"virtual\": false }, "
		       "\"NEAR\": { \"str\": \"STR;NEAR;x;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;E;none;B;N;0;\", \"lat\": 46.0, "
		       "\"lon\": 2.0, \"virtual\": true } } } ]");
}

static void essai_sources(void)
{
	char *corps;
	size_t n;
	bool ok;
	ok = api_ecrire_sources("hote", 0, 1795809764000, nullptr, 0, &corps, &n);
	verifier_corps(ok, corps, n,
		       "{ \"LOCAL\": { \"hostname\": \"hote\", \"serial\": 0, \"start_date\": \"2026-11-27T20:02:44.000Z\", "
		       "\"endpoints\": [ ], \"livesources\": { } } }");
	const struct api_base b[] = {{.nom = "BASE1", .paquets = 7, .abonnes = 2}, {.nom = "BASE2"}};
	ok = api_ecrire_sources("h\"x", 4, -1, b, 2, &corps, &n);
	verifier_corps(ok, corps, n,
		       "{ \"LOCAL\": { \"hostname\": \"h\\\"x\", \"serial\": 4, \"start_date\": null, \"endpoints\": [ ], "
		       "\"livesources\": { \"BASE1\": { \"mountpoint\": \"BASE1\", \"state\": \"RUNNING\", \"type\": "
		       "\"DIRECT\", \"nsubscribers\": 2, \"npackets\": 7 }, \"BASE2\": { \"mountpoint\": \"BASE2\", "
		       "\"state\": \"RUNNING\", \"type\": \"DIRECT\", \"nsubscribers\": 0, \"npackets\": 0 } } } }");
}

// Plus de API_TYPES_MAX types : les suivants ignorés, la sortie reste bornée et valide (compte
// INT64_MAX : jansson ne relit pas au-delà).
static void essai_types_bornes(void)
{
	struct api_compte_type t[API_TYPES_MAX + 5];
	for (size_t k = 0; k < sizeof t / sizeof t[0]; k++) {
		t[k] = (struct api_compte_type){.type = (uint16_t)(4095 - k), .nb = INT64_MAX};
	}
	struct api_base b = {.nom = "B", .types = t, .nb_types = sizeof t / sizeof t[0], .dernier_paquet_s = -1};
	char *corps;
	size_t n;
	bool ok = api_ecrire_rtcm(&b, 1, &corps, &n);
	VERIFIE(ok);
	if (ok) {
		json_error_t e;
		json_t *j = json_loadb(corps, n, 0, &e);
		VERIFIE(j != nullptr);
		VERIFIE_ENTIERS(json_object_size(json_object_get(json_object_get(j, "B"), "counts")), API_TYPES_MAX);
		json_decref(j);
		free(corps);
	}
}

static void essai_reponses(void)
{
	static const char date[] = "Fri, 27 Nov 2026 20:02:44 GMT";
	char t[512];
	size_t n = reponse_api_erreur(401, true, date, t, sizeof t);
	VERIFIE_CHAINES(t, "HTTP/1.1 401 Unauthorized\r\nServer: NTRIP rtk-community-caster/0.1.0\r\nDate: Fri, 27 Nov "
			   "2026 20:02:44 GMT\r\nNtrip-Version: Ntrip/2.0\r\nConnection: close\r\nWWW-Authenticate: Basic "
			   "realm=\"/adm\"\r\n\r\n");
	VERIFIE_ENTIERS(n, strlen(t));
	n = reponse_api_erreur(405, false, date, t, sizeof t);
	VERIFIE_CHAINES(t, "HTTP/1.1 405 Method Not Allowed\r\nServer: NTRIP rtk-community-caster/0.1.0\r\nDate: Fri, 27 "
			   "Nov 2026 20:02:44 GMT\r\nNtrip-Version: Ntrip/2.0\r\nConnection: close\r\n\r\n");
	VERIFIE_ENTIERS(n, strlen(t));
	n = reponse_api_erreur(400, false, date, t, sizeof t);
	VERIFIE(n > 0 && strncmp(t, "HTTP/1.1 400 Bad Request\r\n", 26) == 0);
	VERIFIE_ENTIERS(reponse_api_erreur(999, false, date, t, sizeof t), 0);
	VERIFIE_ENTIERS(reponse_api_erreur(401, true, date, t, 20), 0); // tampon trop petit
	n = reponse_api_tete(date, 42, t, sizeof t);
	VERIFIE_CHAINES(t, "HTTP/1.1 200 OK\r\nServer: NTRIP rtk-community-caster/0.1.0\r\nDate: Fri, 27 Nov 2026 "
			   "20:02:44 GMT\r\nNtrip-Version: Ntrip/2.0\r\nContent-Length: 42\r\nContent-Type: "
			   "application/json\r\nConnection: close\r\n\r\n");
	VERIFIE_ENTIERS(n, strlen(t));
	VERIFIE_ENTIERS(reponse_api_tete(date, 42, t, 10), 0);
}

[[nodiscard]] static bool lire_table(const char *texte, struct table_auth *t)
{
	struct erreur err;
	return auth_lire_texte(texte, strlen(texte), t, &err);
}

static void essai_jeton(void)
{
#define E5R "$5$rounds=10000$saltstringsaltst$3xv.VbSHBb41AL9AvLeujZkZRBAwqFMz2.opqey6IcA" // « Hello world! »
	struct table_auth t;
	VERIFIE(lire_table("admin:chef:" E5R "\nBASE1:b:pw-clair\n", &t));
	VERIFIE(auth_compte_jeton_correct(&t, "admin", "Hello world!", 12));
	VERIFIE(!auth_compte_jeton_correct(&t, "admin", "Hello world", 11));
	VERIFIE(!auth_compte_jeton_correct(&t, "admin", "Hello world!x", 13));
	VERIFIE(!auth_compte_jeton_correct(&t, "absent", "Hello world!", 12));
	VERIFIE(!auth_compte_jeton_correct(&t, nullptr, "Hello world!", 12));
	VERIFIE(auth_compte_jeton_correct(&t, "BASE1", "pw-clair", 8));
	VERIFIE(!auth_compte_jeton_correct(&t, "BASE1", "pw-clai", 7));
	VERIFIE(!auth_compte_jeton_correct(&t, "BASE1", "", 0));
	// Nom d'utilisateur toujours exigé par auth_compte_correct, comparé en entier.
	VERIFIE(auth_compte_correct(&t, "admin", "chef", "Hello world!", 12));
	VERIFIE(!auth_compte_correct(&t, "admin", "che", "Hello world!", 12));
	VERIFIE(!auth_compte_correct(&t, "admin", "chefs", "Hello world!", 12));
	auth_liberer(&t);
#undef E5R
}

// Valeurs très longues : lues entières, sans copie ; identifiant trop long refusé.
static void essai_longues(void)
{
	enum { L = 100000 };
	char *t = malloc(L + 32);
	VERIFIE(t != nullptr);
	if (t == nullptr) {
		return;
	}
	memcpy(t, "id=", 3);
	memset(t + 3, '7', L);
	memcpy(t + 3 + L, "&user=x", 8);
	const char *v;
	size_t lv;
	VERIFIE(api_parametre(t, strlen(t), "id", &v, &lv) && lv == L && v == t + 3);
	VERIFIE(api_parametre(t, strlen(t), "user", &v, &lv) && lv == 1 && v[0] == 'x');
	uint64_t id;
	VERIFIE(!api_identifiant(t + 3, L, &id));
	free(t);
}

// Page au-delà de API_CORPS_MAX : refusée, errno EFBIG (pas ENOMEM : journal « admin page too
// large », sans alerte mémoire).
static void essai_page_trop_grande(void)
{
	size_t l = (size_t)API_CORPS_MAX + 16;
	char *m = malloc(l + 1);
	VERIFIE(m != nullptr);
	if (m == nullptr) {
		return;
	}
	memset(m, 'a', l);
	m[l] = '\0';
	struct api_connexion c = {.id = 1, .type = "client", .montage = m, .debut_ms = -1};
	char *corps = (char *)1;
	size_t n = 1;
	errno = 0;
	VERIFIE(!api_ecrire_net(&c, 1, &corps, &n));
	VERIFIE_ENTIERS(errno, EFBIG);
	VERIFIE(corps == nullptr && n == 0);
	free(m);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_longues);
	ESSAI(essai_page_trop_grande);
	ESSAI(essai_parametres);
	ESSAI(essai_identifiant);
	ESSAI(essai_gga);
	ESSAI(essai_position);
	ESSAI(essai_reels);
	ESSAI(essai_net);
	ESSAI(essai_echappement);
	ESSAI(essai_rtcm);
	ESSAI(essai_tables);
	ESSAI(essai_sources);
	ESSAI(essai_types_bornes);
	ESSAI(essai_reponses);
	ESSAI(essai_jeton);
	return harnais_bilan();
}
