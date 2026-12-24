/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ce qui part chez le fournisseur d'IA (src/ai_contexte.c, propre au hub C) : un contexte construit
 * comme celui de POST /api/v1/ai/ask (résumé, fiche de la base visée, suite RTCM), rempli de données
 * personnelles, est inspecté après protection : aucune adresse IP, aucun courriel, aucun
 * propriétaire, aucune coordonnée précise ; positions arrondies à 0,1° ; le reste inchangé. Plus les
 * cas limites du repérage dans le texte (heures, versions, chemins « a::b », bornes).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_contexte.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* Texte protégé (alloué). */
static char *tp(const char *s, mh_ai_retraits *r)
{
	return mh_ai_texte_proteger(s, strlen(s), nullptr, r);
}

static void texte_egal(const char *entree, const char *attendu)
{
	char *p = tp(entree, nullptr);
	checks++;
	if (!p || strcmp(p, attendu) != 0) {
		failures++;
		fprintf(stderr, "échec : « %s » → « %s », attendu « %s »\n", entree, p ? p : "(null)", attendu);
	}
	free(p);
}

static void textes(void)
{
	/* adresses IPv4 */
	texte_egal("connexion refusée depuis 192.168.1.20", "connexion refusée depuis [adresse IP]");
	texte_egal("(10.0.0.1:2101)", "([adresse IP]:2101)");
	texte_egal("8.8.8.8", "[adresse IP]");
	texte_egal("a 1.2.3.4. b", "a [adresse IP]. b");
	texte_egal("hôte 203.0.113.7, puis", "hôte [adresse IP], puis");
	/* pas des adresses : version à 3 nombres, nombre > 255, 5 groupes, collé à une lettre */
	texte_egal("version 0.1.0", "version 0.1.0");
	texte_egal("1.2.3.256", "1.2.3.256");
	texte_egal("1.2.3.4.5", "1.2.3.4.5");
	texte_egal("v1.2.3.4", "v1.2.3.4");
	texte_egal("45.123456, 4.2", "45.123456, 4.2");
	/* IPv6 et adresses matérielles */
	texte_egal("source 2001:db8::1 refusée", "source [adresse IP] refusée");
	texte_egal("[fe80::a1b2:3c4d]", "[[adresse IP]]");
	texte_egal("::1", "[adresse IP]");
	texte_egal("carte aa:bb:cc:dd:ee:ff", "carte [adresse IP]");
	/* formes abrégées de mh_ip_tronquee */
	texte_egal("Station essai (203.0.113.x) : à accepter", "Station essai ([adresse IP]) : à accepter");
	texte_egal("depuis 2001:db8:0::x", "depuis [adresse IP]");
	texte_egal("depuis 0:0:0::x.", "depuis [adresse IP].");
	texte_egal("1.2.x, 1.2.3.xy, a::xy, hub::x", "1.2.x, 1.2.3.xy, a::xy, hub::x");
	/* pas des adresses : heures, chemins Rust, dates */
	texte_egal("à 12:34:56 UTC", "à 12:34:56 UTC");
	texte_egal("rtkc_hub::error", "rtkc_hub::error");
	texte_egal("agent::ai_ask", "agent::ai_ask");
	texte_egal("2026-12-22T10:20:30Z", "2026-12-22T10:20:30Z");
	texte_egal("HTTP 429 Too Many Requests", "HTTP 429 Too Many Requests");
	/* courriels */
	texte_egal("écrire à jean.dupont+gnss@exemple.fr.", "écrire à [courriel].");
	texte_egal("<a@b.co>", "<[courriel]>");
	texte_egal("pas un courriel : a@b, @x.fr, x@.fr", "pas un courriel : a@b, @x.fr, x@.fr");
	/* accents et texte vide intacts */
	/* adresse collée à un remplacement : prise elle aussi, et une seconde protection ne change rien
	 * (cas trouvé par fuzz/fuzz_ai_contexte.c) */
	texte_egal("\"\a:1n@.1n@o.aa:aa::", "\"\a:1n@[courriel][adresse IP]");
	texte_egal("[courriel]:aa::", "[courriel][adresse IP]");
	texte_egal("1.2.3.4:ab::1", "[adresse IP][adresse IP]");
	texte_egal("u@aa::u@5.l", "u@[adresse IP][courriel]");
	texte_egal("éàü — « »", "éàü — « »");
	texte_egal("", "");
	/* comptes */
	mh_ai_retraits r = {0};
	char *p = tp("1.1.1.1 et 2.2.2.2, a@b.fr, ::1", &r);
	CHECK(p && r.adresses_ip == 3 && r.courriels == 1);
	free(p);
	/* longueur rendue */
	size_t n = 0;
	p = mh_ai_texte_proteger("x 1.1.1.1", 9, &n, nullptr);
	CHECK(p && n == strlen("x [adresse IP]"));
	free(p);
}

/* Contexte comme celui de POST /api/v1/ai/ask : résumé (brief), fiche de la base, suite RTCM. */
static const char CONTEXTE[] =
	"{\"generated_at_utc\":\"2026-12-22T10:00:00Z\","
	"\"bases\":[{\"mountpoint\":\"LOC1\",\"state\":\"active\",\"origin\":\"local\",\"health_score\":91}],"
	"\"alerts_open\":[{\"id\":1,\"key\":\"x\",\"level\":\"warning\",\"source\":\"caster\",\"mountpoint\":\"LOC1\","
	"\"message\":\"source refusée depuis 198.51.100.23 (mot de passe faux), prévenir jean@exemple.org\"}],"
	"\"caster_sessions\":{\"sources\":1,\"clients\":2},"
	"\"error_reports_24h\":[{\"origin\":\"station\",\"software\":\"s\",\"code\":\"c\",\"message\":\"échec vers 2001:db8::42\",\"count_24h\":3}],"
	"\"internal_agents\":{\"events\":[],\"stations\":[{\"mountpoint\":\"LOC1\",\"x\":4201234.567}],\"reporting\":1},"
	"\"proposal_kinds\":[\"note\"],"
	"\"base\":{\"mountpoint\":\"LOC1\",\"identifier\":\"Locale un\",\"owner_id\":42,\"country\":\"FRA\","
	"\"lat\":45.123456,\"lon\":4.987654,\"ref_x\":4400000.123,\"ref_y\":380000.456,\"ref_z\":4500000.789,"
	"\"remote_host\":\"203.0.113.9\",\"remote_port\":2101,\"vpn_address\":\"10.8.0.5\",\"decipede_id\":\"cpu-0123abcd\","
	"\"str_line\":\"STR;LOC1;Locale;RTCM 3.3;;2;GPS;NET;FRA;45.12;4.99;0;0;sNTRIP;none;B;N;9600;\","
	"\"decipede\":{\"lan\":\"192.168.0.12\",\"contact\":\"marie@exemple.fr\"},"
	"\"network\":{\"verdict\":\"stable\",\"de\":0.001,\"x\":4400000.1,\"y\":380000.4,\"z\":4500000.7},"
	"\"rtk\":{\"status\":\"fixed\",\"x\":1.0,\"y\":2.0,\"z\":3.0,\"de\":0.002},"
	"\"watch\":{\"summary\":\"silence ; dernière adresse 203.0.113.9\"},"
	"\"peers\":{\"198.51.100.1\":\"vu\"},"
	"\"rtk_links\":[{\"reference\":\"REF1\",\"baseline_km\":12.5}]},"
	"\"base_stream_suite\":{\"cadence_s\":1.0,\"rafale\":[1005,1077]}}";

static bool contient(const char *s, const char *x)
{
	return strstr(s, x) != nullptr;
}

static void contexte(void)
{
	json_error_t e;
	json_t *ctx = json_loads(CONTEXTE, 0, &e);
	CHECK(ctx != nullptr);
	if (!ctx)
		return;
	mh_ai_retraits r;
	CHECK(mh_ai_contexte_proteger(ctx, &r) == 0);
	char *s = json_dumps(ctx, JSON_SORT_KEYS | JSON_COMPACT);
	CHECK(s != nullptr);
	if (!s) {
		json_decref(ctx);
		return;
	}
	/* rien de personnel dans le texte qui partirait */
	static const char *const interdits[] = {"198.51.100", "203.0.113", "2001:db8", "10.8.0.5", "192.168.0.12",
						 "jean@", "marie@", "exemple.org", "exemple.fr", "4400000",
						 "380000", "4500000", "4201234", "45.123456", "4.987654",
						 "cpu-0123abcd", "STR;LOC1", ":42,"};
	for (size_t i = 0; i < sizeof interdits / sizeof interdits[0]; i++) {
		checks++;
		if (contient(s, interdits[i])) {
			failures++;
			fprintf(stderr, "échec : « %s » est encore dans le contexte\n", interdits[i]);
		}
	}
	json_t *b = json_object_get(ctx, "base");
	/* champs vidés, la clé reste */
	static const char *const vides[] = {"owner_id", "ref_x", "ref_y", "ref_z", "remote_host", "remote_port",
					    "vpn_address", "decipede_id", "str_line"};
	for (size_t i = 0; i < sizeof vides / sizeof vides[0]; i++)
		CHECK(json_is_null(json_object_get(b, vides[i])));
	CHECK(json_is_null(json_object_get(json_object_get(b, "network"), "x")));
	CHECK(json_is_null(json_object_get(json_object_get(b, "rtk"), "z")));
	CHECK(json_is_null(json_object_get(json_array_get(json_object_get(json_object_get(ctx, "internal_agents"), "stations"), 0), "x")));
	/* positions arrondies à 0,1° */
	CHECK(json_real_value(json_object_get(b, "lat")) == 45.1);
	CHECK(json_real_value(json_object_get(b, "lon")) == 5.0);
	/* textes libres : remplacés */
	CHECK(contient(s, "source refusée depuis [adresse IP] (mot de passe faux), prévenir [courriel]"));
	CHECK(contient(s, "échec vers [adresse IP]"));
	CHECK(contient(s, "\"contact\":\"[courriel]\""));
	CHECK(contient(s, "\"peers\":{\"[adresse IP]\":\"vu\"}"));
	/* le reste est inchangé : nom de la base, états, nombres utiles au diagnostic */
	CHECK(!strcmp(json_string_value(json_object_get(b, "identifier")), "Locale un"));
	CHECK(!strcmp(json_string_value(json_object_get(b, "country")), "FRA"));
	CHECK(json_real_value(json_object_get(json_object_get(b, "network"), "de")) == 0.001);
	CHECK(json_real_value(json_object_get(json_object_get(b, "rtk"), "de")) == 0.002);
	CHECK(json_integer_value(json_object_get(json_object_get(ctx, "caster_sessions"), "clients")) == 2);
	CHECK(contient(s, "\"base_stream_suite\":{\"cadence_s\":1.0,\"rafale\":[1005,1077]}"));
	CHECK(contient(s, "\"generated_at_utc\":\"2026-12-22T10:00:00Z\""));
	CHECK(contient(s, "\"rtk_links\":[{\"baseline_km\":12.5,\"reference\":\"REF1\"}]"));
	/* comptes de ce qui a été retiré */
	CHECK(r.champs_vides == 9 + 3 + 3 + 1 + 0);
	CHECK(r.positions_arrondies == 2);
	CHECK(r.adresses_ip == 4 + 1); /* alerte, rapport, decipede.lan, watch, clé de « peers » */
	CHECK(r.courriels == 2);
	free(s);

	/* une deuxième protection ne change plus rien */
	mh_ai_retraits r2;
	char *s1 = json_dumps(ctx, JSON_SORT_KEYS | JSON_COMPACT);
	CHECK(mh_ai_contexte_proteger(ctx, &r2) == 0);
	char *s2 = json_dumps(ctx, JSON_SORT_KEYS | JSON_COMPACT);
	CHECK(s1 && s2 && !strcmp(s1, s2));
	CHECK(r2.champs_vides == 0 && r2.positions_arrondies == 0 && r2.adresses_ip == 0 && r2.courriels == 0);
	free(s1);
	free(s2);
	json_decref(ctx);
}

/* Le contexte du banc (base LOC1 sans donnée personnelle, lat 45.1 et lon 4.2 déjà au dixième) sort
 * à l'identique : même envoi que le hub Rust quand il n'y a rien à retirer. */
static void sans_donnee_personnelle(void)
{
	static const char S[] =
		"{\"alerts_open\":[],\"base\":{\"identifier\":\"Locale un\",\"lat\":45.1,\"lon\":4.2,\"owner_id\":null,"
		"\"ref_x\":null,\"remote_host\":null,\"str_line\":null,\"vpn_address\":null},\"error_reports_24h\":[{\"message\":"
		"\"erreur interne : appel à un agent : API fournisseur d’IA : HTTP 429 Too Many Requests trop de requêtes, réessayez\"}],"
		"\"ssr\":{\"status\":\"disabled\"}}";
	json_t *ctx = json_loads(S, 0, nullptr);
	CHECK(ctx != nullptr);
	if (!ctx)
		return;
	char *avant = json_dumps(ctx, JSON_COMPACT | JSON_PRESERVE_ORDER);
	mh_ai_retraits r;
	CHECK(mh_ai_contexte_proteger(ctx, &r) == 0);
	char *apres = json_dumps(ctx, JSON_COMPACT | JSON_PRESERVE_ORDER);
	CHECK(avant && apres && !strcmp(avant, apres));
	CHECK(r.champs_vides == 0 && r.positions_arrondies == 0 && r.adresses_ip == 0 && r.courriels == 0);
	free(avant);
	free(apres);
	json_decref(ctx);
}

/* Réponse d'un compte IA (jeton ai1) : alertes de sécurité et carte des rovers retirées. */
static void compte_ia(void)
{
	json_t *v = json_loads("{\"alerts\":[{\"source\":\"securite\",\"message\":\"compte essai\"},"
			       "{\"source\":\"securite\"},{\"source\":\"pairing\",\"message\":\"Station essai\"},"
			       "{\"key\":\"network:adopt:ESSAI:1\",\"source\":\"réseau\",\"message\":\"compte essai\"},{\"source\":\"ppp\",\"message\":\"vu de 192.0.2.7\","
			       "\"acked_by\":\"essai\"},{\"source\":\"securite\"}],"
			       "\"heatmap\":[{\"lat\":41.2,\"lon\":3.1,\"sessions\":3}],\"sessions\":3,"
			       "\"sources\":[{\"name\":\"a\",\"username\":\"essai\",\"decided_by\":\"essai\",\"mean_x\":1.5,\"mean_y\":2.5,"
			       "\"mean_z\":3.5}]}",
			       0, nullptr);
	CHECK(v && mh_agent_proteger(v) == 0);
	char *s = json_dumps(v, JSON_COMPACT | JSON_PRESERVE_ORDER);
	CHECK(s && !strcmp(s, "{\"alerts\":[{\"source\":\"ppp\",\"message\":\"vu de [adresse IP]\",\"acked_by\":null}],"
			      "\"heatmap\":[],\"sessions\":3,\"sources\":[{\"name\":\"a\",\"username\":null,"
			      "\"decided_by\":null,\"mean_x\":null,\"mean_y\":null,\"mean_z\":null}]}"));
	free(s);
	json_decref(v);
	/* carte non demandée (null) : la réponse part ; une forme imprévue est vidée */
	static const char *const cartes[][2] = {{"{\"heatmap\":null,\"sessions\":3}", "{\"heatmap\":null,\"sessions\":3}"},
						{"{\"heatmap\":{\"a\":1}}", "{\"heatmap\":[]}"}};
	for (size_t i = 0; i < sizeof cartes / sizeof cartes[0]; i++) {
		v = json_loads(cartes[i][0], 0, nullptr);
		CHECK(v && mh_agent_proteger(v) == 0);
		s = json_dumps(v, JSON_COMPACT | JSON_PRESERVE_ORDER);
		CHECK(s && !strcmp(s, cartes[i][1]));
		free(s);
		json_decref(v);
	}
	CHECK(mh_ai_alerte_ecartee("pairing-auto:pr1.a") && !mh_ai_alerte_ecartee("essai:silence") &&
	      !mh_ai_alerte_ecartee(nullptr));
}

int main(void)
{
	compte_ia();
	textes();
	contexte();
	sans_donnee_personnelle();
	/* liste des champs retirés : les champs de la fiche de base qui désignent une personne, une
	 * adresse ou une position précise y sont tous */
	static const char *const attendus[] = {"owner_id", "remote_host", "remote_port", "vpn_address", "ref_x", "ref_y", "ref_z", "str_line"};
	for (size_t i = 0; i < sizeof attendus / sizeof attendus[0]; i++) {
		bool vu = false;
		for (size_t k = 0; MH_AI_CHAMPS_RETIRES[k]; k++)
			vu = vu || !strcmp(MH_AI_CHAMPS_RETIRES[k], attendus[i]);
		CHECK(vu);
	}
	printf("test_ai_contexte : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
