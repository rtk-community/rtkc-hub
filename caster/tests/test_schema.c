// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du schéma des réglages (src/config/schema.c, docs/contrats/caster-yaml.md § Schéma des
// réglages) : la copie versionnée est celle que le caster écrit, chaque clé lue est décrite, et
// ce que le schéma annonce (défauts, bornes, valeurs permises, motifs, clés exigées) est vérifié
// contre la lecture elle-même (config_lire_texte), document par document. À lancer depuis la
// racine du dépôt.

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <jansson.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config/config.h"
#include "config/schema.h"
#include "harnais.h"

#define COPIE "docs/contrats/caster-yaml.schema.json"

static char *texte_schema;
static size_t taille_schema;
static json_t *schema;

// ---------------------------------------------------------------------------------------------
// Outils

[[nodiscard]] static bool generer(void)
{
	FILE *f = open_memstream(&texte_schema, &taille_schema);
	if (f == nullptr) {
		return false;
	}
	struct erreur err;
	bool ok = schema_ecrire(f, &err);
	if (fclose(f) != 0) {
		ok = false;
	}
	if (!ok) {
		(void)fprintf(stderr, "    %s\n", err.texte);
	}
	return ok;
}

// Propriété du schéma pour « a.b.c » (sections traversées par « items »), ou nullptr.
[[nodiscard]] static json_t *propriete(const char *chemin)
{
	json_t *objet = schema;
	char copie[128];
	(void)snprintf(copie, sizeof copie, "%s", chemin);
	char *reste = copie;
	for (;;) {
		char *point = strchr(reste, '.');
		if (point != nullptr) {
			*point = '\0';
		}
		json_t *p = json_object_get(json_object_get(objet, "properties"), reste);
		if (point == nullptr || p == nullptr) {
			return p;
		}
		objet = json_object_get(p, "items");
		reste = point + 1;
	}
}

// Type JSON d'une propriété ; pour une liste de types (["array", "string"]), le premier.
[[nodiscard]] static const char *type_de(json_t *p)
{
	json_t *t = json_object_get(p, "type");
	return json_string_value(json_is_array(t) ? json_array_get(t, 0) : t);
}

static void retrait(FILE *f, int ind, bool *tiret)
{
	if (*tiret) {
		(void)fprintf(f, "%*s- ", ind - 2, "");
		*tiret = false;
	} else {
		(void)fprintf(f, "%*s", ind, "");
	}
}

static void element(FILE *f, json_t *objet, int ind, bool tiret, const char *chemin, const char *valeur);

// Valeur d'exemple valable d'une propriété exigée.
static void exemple(FILE *f, const char *cle, json_t *p, int ind, bool *tiret)
{
	const char *type = type_de(p);
	json_t *items = json_object_get(p, "items");
	json_t *valeurs = json_object_get(p, "enum");
	retrait(f, ind, tiret);
	if (strcmp(type, "array") == 0 && strcmp(type_de(items), "object") == 0) {
		(void)fprintf(f, "%s:\n", cle);
		element(f, items, ind + 4, true, "", nullptr);
	} else if (strcmp(type, "array") == 0) {
		(void)fprintf(f, "%s: [%s]\n", cle,
			strcmp(type_de(items), "integer") == 0 ? "1005" : "127.0.0.1");
	} else if (strcmp(type, "integer") == 0 || strcmp(type, "number") == 0) {
		(void)fprintf(f, "%s: %lld\n", cle, (long long)json_integer_value(json_object_get(p, "minimum")));
	} else if (strcmp(type, "boolean") == 0) {
		(void)fprintf(f, "%s: false\n", cle);
	} else if (valeurs != nullptr) {
		(void)fprintf(f, "%s: %s\n", cle, json_string_value(json_array_get(valeurs, 0)));
	} else if (json_object_get(p, "x-format") != nullptr) {
		(void)fprintf(f, "%s: 127.0.0.1\n", cle);
	} else if (json_string_value(json_object_get(p, "pattern")) != nullptr &&
		   strcmp(json_string_value(json_object_get(p, "pattern")), "^[0-9a-fA-F]{64}$") == 0) {
		// Empreinte SHA-256 (wasm_*.sha256) : 64 chiffres hexadécimaux.
		(void)fprintf(f, "%s: %s\n", cle, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
	} else {
		(void)fprintf(f, "%s: a\n", cle);
	}
}

// Un élément valable de `objet` : ses clés exigées, et `chemin` (« clé » ou « section.clé… »)
// qui reçoit `valeur` (texte YAML), ou est omis si `valeur` est nul.
static void element(FILE *f, json_t *objet, int ind, bool tiret, const char *chemin, const char *valeur)
{
	char premier[128];
	const char *point = strchr(chemin, '.');
	size_t n = point != nullptr ? (size_t)(point - chemin) : strlen(chemin);
	(void)snprintf(premier, sizeof premier, "%.*s", (int)n, chemin);
	json_t *exigees = json_object_get(objet, "required");
	json_t *proprietes = json_object_get(objet, "properties");
	size_t k;
	json_t *e;
	bool ecrit = false;
	json_array_foreach(exigees, k, e) {
		const char *cle = json_string_value(e);
		if (strcmp(cle, premier) != 0) {
			exemple(f, cle, json_object_get(proprietes, cle), ind, &tiret);
			ecrit = true;
		}
	}
	if (!ecrit && (point == nullptr && valeur == nullptr) && tiret) {
		// Élément d'une liste sans aucune clé (la seule exigée est omise) : une clé facultative,
		// pour que l'élément existe et que l'absence soit bien celle de la clé essayée.
		const char *cle;
		json_t *p;
		json_object_foreach(proprietes, cle, p) {
			if (strcmp(cle, premier) != 0 && json_object_get(json_object_get(p, "items"), "properties") == nullptr) {
				exemple(f, cle, p, ind, &tiret);
				break;
			}
		}
	}
	if (premier[0] == '\0') {
		return;
	}
	if (point != nullptr) {
		retrait(f, ind, &tiret);
		(void)fprintf(f, "%s:\n", premier);
		element(f, json_object_get(json_object_get(proprietes, premier), "items"), ind + 4, true, point + 1,
			valeur);
	} else if (valeur != nullptr) {
		retrait(f, ind, &tiret);
		(void)fprintf(f, "%s: %s\n", premier, valeur);
	}
}

// Document complet ; à libérer par free(). Les clés des événements vont par trois (x-regles).
[[nodiscard]] static char *document(const char *chemin, const char *valeur, size_t *taille)
{
	char *texte = nullptr;
	FILE *f = open_memstream(&texte, taille);
	if (f == nullptr) {
		return nullptr;
	}
	element(f, schema, 0, false, chemin, valeur);
	static const char *const TRIO[][2] = {
		{ "events_socket", "events_socket: /tmp/essai-evt" },
		{ "events_key_file", "events_key_file: /tmp/essai-cles" },
		{ "events_name", "events_name: essai" },
	};
	bool trio = strcmp(chemin, "events_socket") == 0 || strcmp(chemin, "events_key_file") == 0 ||
		    strcmp(chemin, "events_name") == 0;
	for (size_t k = 0; trio && k < 3; k++) {
		if (strcmp(chemin, TRIO[k][0]) != 0) {
			(void)fprintf(f, "%s\n", TRIO[k][1]);
		}
	}
	// events_gelf et clickhouse_* demandent les clés des événements ; les autres clickhouse_*,
	// clickhouse_url ; clickhouse_password_file, clickhouse_user (x-regles).
	bool gelf = strcmp(chemin, "events_gelf") == 0;
	bool ch = strncmp(chemin, "clickhouse_", 11) == 0;
	if (gelf || ch) {
		(void)fprintf(f, "events_key_file: /tmp/essai-cles\nevents_name: essai\n");
	}
	if (ch && strcmp(chemin, "clickhouse_url") != 0) {
		(void)fprintf(f, "clickhouse_url: http://127.0.0.1:8123\n");
	}
	if (strcmp(chemin, "clickhouse_password_file") == 0) {
		(void)fprintf(f, "clickhouse_user: essai\n");
	}
	// API Protobuf : protobuf_api à true et protobuf_api_state_file vont ensemble (x-regles).
	if (strcmp(chemin, "protobuf_api_state_file") == 0) {
		(void)fprintf(f, "protobuf_api: true\n");
	}
	if (strcmp(chemin, "protobuf_api") == 0 && valeur != nullptr && strcmp(valeur, "true") == 0) {
		(void)fprintf(f, "protobuf_api_state_file: etat-pb\n");
	}
	if (fclose(f) != 0) {
		free(texte);
		return nullptr;
	}
	return texte;
}

// Lit le document ; vrai s'il est accepté. `err` dit pourquoi sinon.
[[nodiscard]] static bool lire(const char *chemin, const char *valeur, struct erreur *err)
{
	size_t taille;
	char *texte = document(chemin, valeur, &taille);
	VERIFIE(texte != nullptr);
	if (texte == nullptr) {
		return false;
	}
	struct caster_config cfg;
	bool ok = config_lire_texte(texte, taille, &cfg, err);
	if (ok) {
		config_liberer(&cfg);
	}
	free(texte);
	return ok;
}

static void nom_complet(const struct config_cle *c, char *sortie, size_t taille)
{
	if (c->section[0] == '\0') {
		(void)snprintf(sortie, taille, "%s", c->cle);
	} else {
		(void)snprintf(sortie, taille, "%s.%s", c->section, c->cle);
	}
}

static void annoncer(const char *chemin, const char *valeur, bool obtenu, const struct erreur *err)
{
	(void)fprintf(stderr, "    %s = %s : %s (%s)\n", chemin, valeur != nullptr ? valeur : "(absente)",
		obtenu ? "accepté" : "refusé", obtenu ? "" : err->texte);
}

// ---------------------------------------------------------------------------------------------
// Essais

// La copie versionnée est exactement ce que le caster écrit (sinon : make schema).
static void essai_copie_a_jour(void)
{
	size_t taille;
	char *copie = harnais_lire_fichier(COPIE, &taille);
	VERIFIE(copie != nullptr);
	bool pareil = copie != nullptr && taille == taille_schema && memcmp(copie, texte_schema, taille) == 0;
	if (!pareil) {
		(void)fprintf(stderr, "    " COPIE " diffère de « caster --schema » : lancer make schema, relire, "
				"et mettre à jour le contrat\n");
	}
	VERIFIE(pareil);
	free(copie);
}

// Chaque clé lue est décrite, avec aide, groupe connu et moment d'application ; rien de plus.
static void essai_cles_decrites(void)
{
	json_t *groupes = json_object_get(schema, "x-groupes");
	struct config_cle c;
	size_t nb = 0;
	for (size_t i = 0; config_decrire_cle(i, &c); i++) {
		char nom[128];
		nom_complet(&c, nom, sizeof nom);
		VERIFIE(c.genre != CONFIG_GENRE_INCONNU);
		VERIFIE(strncmp(c.cle, "essai_", 6) != 0);
		json_t *p = propriete(nom);
		if (p == nullptr) {
			(void)fprintf(stderr, "    %s absente du schéma\n", nom);
			VERIFIE(p != nullptr);
			continue;
		}
		nb++;
		const char *aide = json_string_value(json_object_get(p, "description"));
		VERIFIE(aide != nullptr && strlen(aide) > 10);
		const char *app = json_string_value(json_object_get(p, "x-application"));
		VERIFIE(app != nullptr && (strcmp(app, "rechargement") == 0 || strcmp(app, "redemarrage") == 0 ||
					   strcmp(app, "sans_effet") == 0));
		const char *g = json_string_value(json_object_get(p, "x-groupe"));
		bool connu = false;
		size_t k;
		json_t *e;
		json_array_foreach(groupes, k, e) {
			connu = connu || (g != nullptr && strcmp(json_string_value(json_object_get(e, "id")), g) == 0);
		}
		VERIFIE(connu);
		const char *secret = json_string_value(json_object_get(p, "x-secret"));
		VERIFIE(secret == nullptr || strcmp(secret, "valeur") == 0 || strcmp(secret, "chemin") == 0);
	}
	// Autant de propriétés dans le schéma que de clés décrites (racine et sections).
	size_t dans_schema = 0;
	json_t *pile[16] = { schema };
	size_t haut = 1;
	while (haut > 0) {
		json_t *o = pile[--haut];
		const char *cle;
		json_t *p;
		json_object_foreach(json_object_get(o, "properties"), cle, p) {
			dans_schema++;
			json_t *items = json_object_get(p, "items");
			if (json_object_get(items, "properties") != nullptr && haut < 16) {
				pile[haut++] = items;
			}
		}
	}
	VERIFIE_ENTIERS(dans_schema, nb);
	VERIFIE(nb > 70);
}

// Les secrets et chemins de secrets connus sont marqués (le back-office ne les montre jamais).
static void essai_secrets(void)
{
	static const char *const VALEURS[] = { "graylog.authorization" };
	static const char *const CHEMINS[] = { "source_auth_file", "host_auth_file", "rover_auth_file",
					       "events_key_file", "listen.tls_private_key", "clickhouse_password_file",
					       "relay.credentials_file" };
	for (size_t k = 0; k < sizeof VALEURS / sizeof VALEURS[0]; k++) {
		json_t *p = propriete(VALEURS[k]);
		VERIFIE_CHAINES(json_string_value(json_object_get(p, "x-secret")), "valeur");
		VERIFIE(json_is_true(json_object_get(p, "writeOnly")));
	}
	for (size_t k = 0; k < sizeof CHEMINS / sizeof CHEMINS[0]; k++) {
		VERIFIE_CHAINES(json_string_value(json_object_get(propriete(CHEMINS[k]), "x-secret")), "chemin");
	}
}

// Par le nom : une clé qui parle de mot de passe, jeton, clé ou identifiants est marquée secret
// (valeur ou chemin). Une clé future (clickhouse_password…) non marquée fait échouer l'essai.
static void essai_secrets_par_nom(void)
{
	// « auth » couvre aussi « authorization ». Seule exception : un booléen (aucune valeur secrète).
	static const char *const MOTS[] = { "password", "passwd", "token", "auth", "key", "secret" };
	struct config_cle c;
	size_t vus = 0;
	for (size_t i = 0; config_decrire_cle(i, &c); i++) {
		char nom[128];
		nom_complet(&c, nom, sizeof nom);
		bool sensible = false;
		for (size_t k = 0; k < sizeof MOTS / sizeof MOTS[0]; k++) {
			sensible = sensible || strstr(c.cle, MOTS[k]) != nullptr;
		}
		// Un booléen ne porte pas de secret (admin_header_auth : où lire les identifiants).
		sensible = sensible && c.genre != CONFIG_GENRE_BOOLEEN;
		if (!sensible) {
			continue;
		}
		vus++;
		const char *secret = json_string_value(json_object_get(propriete(nom), "x-secret"));
		if (secret == nullptr) {
			(void)fprintf(stderr, "    %s : nom de secret, mais pas de x-secret (REGLAGES, schema.c)\n", nom);
		}
		VERIFIE(secret != nullptr);
	}
	VERIFIE(vus >= 6); // trois *_auth_file, events_key_file, tls_private_key, authorization
}

// Types RTCM : liste YAML ou texte à virgules, les deux lus ; le motif de la forme texte
// s'accorde avec la lecture.
static void essai_types_rtcm_texte(void)
{
	json_t *p = propriete("rtcm_filter.pass");
	json_t *t = json_object_get(p, "type");
	VERIFIE(json_is_array(t) && json_array_size(t) == 2);
	VERIFIE_CHAINES(json_string_value(json_array_get(t, 1)), "string");
	regex_t re;
	VERIFIE(regcomp(&re, json_string_value(json_object_get(p, "pattern")), REG_EXTENDED | REG_NOSUB) == 0);
	static const struct {
		const char *yaml;
		const char *texte;
		bool lu;
	} CAS[] = {
		{ "\"1005,1006\"", "1005,1006", true },
		{ "\"1005, 1006 ,1077\"", "1005, 1006 ,1077", true },
		{ "\"1005\"", "1005", true },
		{ "\"1005,,1006\"", "1005,,1006", false },
		{ "\"1005;1006\"", "1005;1006", false },
		{ "\"10055\"", "10055", false },
		{ "\"a\"", "a", false },
	};
	struct erreur err;
	for (size_t k = 0; k < sizeof CAS / sizeof CAS[0]; k++) {
		VERIFIE(lire("rtcm_filter.pass", CAS[k].yaml, &err) == CAS[k].lu);
		VERIFIE((regexec(&re, CAS[k].texte, 0, nullptr, 0) == 0) == CAS[k].lu);
	}
	regfree(&re);
}

// Textes non fixés : x-non-fixe, sans défaut.
static void essai_textes_non_fixes(void)
{
	static const char *const CLES[] = { "log", "access_log", "graylog.uri", "graylog.drainfile",
					    "graylog.authorization" };
	for (size_t k = 0; k < sizeof CLES / sizeof CLES[0]; k++) {
		json_t *p = propriete(CLES[k]);
		VERIFIE(json_is_true(json_object_get(p, "x-non-fixe")));
		VERIFIE(json_object_get(p, "default") == nullptr);
	}
	VERIFIE(json_object_get(propriete("rover_auth_file"), "x-non-fixe") == nullptr);
}

// x-non-fixe et le contrat disent la même chose : une clé dont la colonne « Défaut » des tables
// de docs/contrats/caster-yaml.md dit « non fixé » est marquée x-non-fixe, et elle seule. Les
// tables sont lues jusqu'à « Clés connues de l'actuel » (clés pas encore lues ici).
static void essai_non_fixe_contrat(void)
{
	size_t taille;
	char *texte = harnais_lire_fichier("docs/contrats/caster-yaml.md", &taille);
	VERIFIE(texte != nullptr);
	if (texte == nullptr || taille >= (size_t)4 * 1024 * 1024) { // taille du tampon du harnais
		free(texte);
		return;
	}
	texte[taille] = '\0'; // harnais_lire_fichier ne termine pas le texte ; strtok le lit jusqu'au nul
	char section[64] = "";
	bool dans_tables = false;
	size_t lignes = 0;
	size_t non_fixes = 0;
	for (char *ligne = strtok(texte, "\n"); ligne != nullptr; ligne = strtok(nullptr, "\n")) {
		if (strncmp(ligne, "## ", 3) == 0) {
			dans_tables = strcmp(ligne, "## Racine") == 0 || strncmp(ligne, "## `", 4) == 0;
			section[0] = '\0';
			if (strncmp(ligne, "## `", 4) == 0) {
				(void)snprintf(section, sizeof section, "%.*s", (int)strcspn(ligne + 4, "`"), ligne + 4);
			}
			continue;
		}
		if (strcmp(ligne, "`convert` :") == 0) {
			(void)snprintf(section, sizeof section, "rtcm_filter.convert");
			continue;
		}
		if (!dans_tables || strncmp(ligne, "| `", 3) != 0) {
			continue;
		}
		// Cellules : clé(s), type, défaut.
		char *cellules[3] = {};
		char *p = ligne + 1;
		for (size_t k = 0; k < 3 && p != nullptr; k++) {
			cellules[k] = p;
			p = strstr(p, " |");
			if (p != nullptr) {
				*p = '\0';
				p += 2;
			}
		}
		if (cellules[2] == nullptr) {
			continue;
		}
		bool dit_non_fixe = strstr(cellules[2], "non fixé") != nullptr;
		// Une ou plusieurs clés entre accents graves dans la première cellule.
		for (const char *q = strchr(cellules[0], '`'); q != nullptr; q = strchr(q, '`')) {
			const char *fin = strchr(q + 1, '`');
			if (fin == nullptr) {
				break;
			}
			char nom[128];
			if (section[0] == '\0') {
				(void)snprintf(nom, sizeof nom, "%.*s", (int)(fin - q - 1), q + 1);
			} else {
				(void)snprintf(nom, sizeof nom, "%s.%.*s", section, (int)(fin - q - 1), q + 1);
			}
			q = fin + 1;
			json_t *prop = propriete(nom);
			if (prop == nullptr) {
				continue; // texte entre accents graves qui n'est pas une clé
			}
			lignes++;
			non_fixes += dit_non_fixe;
			bool marque = json_is_true(json_object_get(prop, "x-non-fixe"));
			if (marque != dit_non_fixe) {
				(void)fprintf(stderr, "    %s : contrat %s « non fixé », schéma %s x-non-fixe\n", nom,
					      dit_non_fixe ? "dit" : "ne dit pas", marque ? "a" : "n'a pas");
			}
			VERIFIE(marque == dit_non_fixe);
		}
	}
	free(texte);
	VERIFIE(lignes > 70);   // les tables couvrent les clés lues
	VERIFIE(non_fixes >= 9); // entiers CONFIG_NON_FIXE et textes de TEXTES_NON_FIXES
}

// Défauts du schéma comparés à ce que la lecture pose quand la clé est absente.
static void essai_defauts_lus(void)
{
	size_t taille;
	char *texte = document("", nullptr, &taille);
	struct caster_config cfg = {};
	struct erreur err;
	bool lu = texte != nullptr && config_lire_texte(texte, taille, &cfg, &err);
	free(texte);
	VERIFIE(lu);
	if (!lu || cfg.nb_listen != 1) {
		VERIFIE(cfg.nb_listen == 1);
		config_liberer(&cfg);
		return;
	}
#define DEFAUT_ENTIER(cle, valeur)                                                                 \
	VERIFIE_ENTIERS(json_integer_value(json_object_get(propriete(cle), "default")), (valeur))
	DEFAUT_ENTIER("listen.port", cfg.listen[0].port);
	DEFAUT_ENTIER("listen.queue_size", cfg.listen[0].queue_size);
	DEFAUT_ENTIER("log_retention_days", cfg.log_retention_days);
	DEFAUT_ENTIER("log_max_mb", cfg.log_max_mb);
	DEFAUT_ENTIER("backlog_socket", cfg.backlog_socket);
	DEFAUT_ENTIER("backlog_evbuffer", cfg.backlog_evbuffer);
	DEFAUT_ENTIER("ntripsrv_default_read_timeout", cfg.ntripsrv_default_read_timeout);
	DEFAUT_ENTIER("ntripcli_default_read_timeout", cfg.ntripcli_default_read_timeout);
	DEFAUT_ENTIER("ntripcli_default_write_timeout", cfg.ntripcli_default_write_timeout);
	DEFAUT_ENTIER("source_read_timeout", cfg.source_read_timeout);
	DEFAUT_ENTIER("idle_max_delay", cfg.idle_max_delay);
	DEFAUT_ENTIER("http_content_length_max", cfg.http_content_length_max);
	DEFAUT_ENTIER("http_header_max_size", cfg.http_header_max_size);
	DEFAUT_ENTIER("ban_failures", cfg.ban_failures);
	DEFAUT_ENTIER("ban_window", cfg.ban_window);
	DEFAUT_ENTIER("ban_duration", cfg.ban_duration);
	DEFAUT_ENTIER("ban_max_duration", cfg.ban_max_duration);
	DEFAUT_ENTIER("max_clients", cfg.max_clients);
	DEFAUT_ENTIER("mountpoint_name_min", cfg.mountpoint_name_min);
	DEFAUT_ENTIER("mountpoint_name_max", cfg.mountpoint_name_max);
	DEFAUT_ENTIER("events_totals_period", cfg.events_totals_period);
#undef DEFAUT_ENTIER
	VERIFIE(json_real_value(json_object_get(propriete("hysteresis_m"), "default")) == cfg.hysteresis_m);
	VERIFIE_CHAINES(json_string_value(json_object_get(propriete("admin_user"), "default")), cfg.admin_user);
	VERIFIE_CHAINES(json_string_value(json_object_get(propriete("log_level"), "default")),
			config_nom_niveau(cfg.log_level));
	VERIFIE(json_is_false(json_object_get(propriete("metrics"), "default")) && !cfg.metrics);
	VERIFIE(json_is_false(json_object_get(propriete("virtual_api"), "default")) && !cfg.virtual_api);
	VERIFIE(json_is_false(json_object_get(propriete("near_respect_rights"), "default")) && !cfg.near_respect_rights);
	VERIFIE(json_is_false(json_object_get(propriete("listen.tls"), "default")) && !cfg.listen[0].tls);
	// Défaut non fixé : pas de « default », marque x-non-fixe.
	VERIFIE_ENTIERS(cfg.ntripsrv_default_write_timeout, CONFIG_NON_FIXE);
	VERIFIE(json_object_get(propriete("ntripsrv_default_write_timeout"), "default") == nullptr);
	VERIFIE(json_is_true(json_object_get(propriete("ntripsrv_default_write_timeout"), "x-non-fixe")));
	// Clé sans valeur par défaut : pas de « default ».
	VERIFIE(json_object_get(propriete("rover_auth_file"), "default") == nullptr);
	VERIFIE(cfg.rover_auth_file == nullptr);
	config_liberer(&cfg);
}

// Chaque défaut annoncé, écrit tel quel, est accepté par la lecture.
static void essai_defauts_acceptes(void)
{
	struct config_cle c;
	for (size_t i = 0; config_decrire_cle(i, &c); i++) {
		char nom[128];
		nom_complet(&c, nom, sizeof nom);
		json_t *d = json_object_get(propriete(nom), "default");
		if (d == nullptr || json_is_array(d)) {
			continue;
		}
		char *valeur = json_dumps(d, JSON_ENCODE_ANY);
		VERIFIE(valeur != nullptr);
		if (valeur == nullptr) {
			continue;
		}
		struct erreur err;
		bool ok = lire(nom, valeur, &err);
		if (!ok) {
			annoncer(nom, valeur, ok, &err);
		}
		VERIFIE(ok);
		free(valeur);
	}
}

// Un nombre accepté ou refusé pour sa seule borne : `hors` dit si le refus doit nommer les bornes.
static void borne(const char *nom, long long x, bool hors)
{
	char valeur[32];
	struct erreur err;
	(void)snprintf(valeur, sizeof valeur, "%lld", x);
	bool ok = lire(nom, valeur, &err);
	bool refus_borne = !ok && strstr(err.texte, "hors des bornes") != nullptr;
	if (refus_borne != hors) {
		annoncer(nom, valeur, ok, &err);
	}
	VERIFIE(refus_borne == hors);
}

// Bornes du schéma : les bornes elles-mêmes passent, un cran au-delà est refusé pour la borne.
static void essai_bornes(void)
{
	struct config_cle c;
	size_t vus = 0;
	for (size_t i = 0; config_decrire_cle(i, &c); i++) {
		char nom[128];
		nom_complet(&c, nom, sizeof nom);
		json_t *p = propriete(nom);
		json_t *mini = json_object_get(p, "minimum");
		json_t *maxi = json_object_get(p, "maximum");
		bool nombre = c.genre == CONFIG_GENRE_ENTIER || c.genre == CONFIG_GENRE_PORT || c.genre == CONFIG_GENRE_REEL;
		VERIFIE((mini != nullptr && maxi != nullptr) == nombre);
		if (!nombre) {
			continue;
		}
		vus++;
		long long a = json_integer_value(mini);
		long long b = json_integer_value(maxi);
		VERIFIE_ENTIERS(a, c.min);
		VERIFIE_ENTIERS(b, c.max);
		borne(nom, a, false);
		borne(nom, b, false);
		borne(nom, a - 1, true);
		borne(nom, b + 1, true);
	}
	VERIFIE(vus > 30);
	// Types RTCM : 1 à 4095.
	struct erreur err;
	VERIFIE(lire("rtcm_filter.pass", "[1, 4095]", &err));
	VERIFIE(!lire("rtcm_filter.pass", "[0]", &err));
	VERIFIE(!lire("rtcm_filter.pass", "[4096]", &err));
	VERIFIE_ENTIERS(json_integer_value(json_object_get(json_object_get(propriete("rtcm_filter.pass"), "items"),
							   "maximum")),
			4095);
}

// vbs.retry_delay (ntrip.md § 6.1, décision du propriétaire du 10/12/2026) : publié pour le
// back-office, entier en secondes, 60 par défaut, de 30 à 3 600, relu au rechargement.
static void essai_vbs_retry_delay(void)
{
	json_t *p = propriete("vbs.retry_delay");
	VERIFIE(p != nullptr);
	if (p == nullptr) {
		return;
	}
	VERIFIE_CHAINES(type_de(p), "integer");
	VERIFIE_ENTIERS(json_integer_value(json_object_get(p, "default")), 60);
	VERIFIE_ENTIERS(json_integer_value(json_object_get(p, "minimum")), 30);
	VERIFIE_ENTIERS(json_integer_value(json_object_get(p, "maximum")), 3600);
	VERIFIE_CHAINES(json_string_value(json_object_get(p, "x-application")), "rechargement");
	VERIFIE_CHAINES(json_string_value(json_object_get(p, "x-unite")), "s");
	VERIFIE_CHAINES(json_string_value(json_object_get(p, "x-groupe")), "near_vbs");
}

// Valeurs permises : chacune passe, une autre est refusée.
static void essai_valeurs_permises(void)
{
	struct config_cle c;
	size_t vus = 0;
	for (size_t i = 0; config_decrire_cle(i, &c); i++) {
		char nom[128];
		nom_complet(&c, nom, sizeof nom);
		json_t *valeurs = json_object_get(propriete(nom), "enum");
		size_t nb;
		bool casse_libre;
		VERIFIE((valeurs != nullptr) == (config_valeurs_permises(c.genre, &nb, &casse_libre) != nullptr));
		if (valeurs == nullptr) {
			continue;
		}
		// x-casse-libre dit vrai : la valeur en minuscules (ou en majuscules) est lue ou refusée
		// comme annoncé.
		json_t *casse = json_object_get(propriete(nom), "x-casse-libre");
		VERIFIE(json_is_boolean(casse) && json_boolean_value(casse) == casse_libre);
		vus++;
		size_t k;
		json_t *e;
		struct erreur err;
		json_array_foreach(valeurs, k, e) {
			bool ok = lire(nom, json_string_value(e), &err);
			if (!ok) {
				annoncer(nom, json_string_value(e), ok, &err);
			}
			VERIFIE(ok);
			char autre[64];
			const char *v = json_string_value(e);
			size_t n = strlen(v) < sizeof autre - 1 ? strlen(v) : sizeof autre - 1;
			bool change = false;
			for (size_t j = 0; j < n; j++) {
				// Casse inversée par table : aucune arithmétique sur les caractères.
				static const char MINUSCULES[] = "abcdefghijklmnopqrstuvwxyz";
				static const char MAJUSCULES[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
				const char *m = v[j] != '\0' ? strchr(MINUSCULES, v[j]) : nullptr;
				const char *g = v[j] != '\0' ? strchr(MAJUSCULES, v[j]) : nullptr;
				autre[j] = v[j];
				if (m != nullptr) {
					autre[j] = MAJUSCULES[m - MINUSCULES];
				} else if (g != nullptr) {
					autre[j] = MINUSCULES[g - MAJUSCULES];
				}
				change = change || autre[j] != v[j];
			}
			autre[n] = '\0';
			if (change) {
				VERIFIE(lire(nom, autre, &err) == json_boolean_value(casse));
			}
		}
		VERIFIE(!lire(nom, "valeur_inconnue", &err));
	}
	VERIFIE_ENTIERS(vus, 5); // syslog.facility, deux log_level, graylog.log_level, conversion
}

// Clés exigées : absentes, le document est refusé ; listes exigées vides aussi.
static void essai_exigees(void)
{
	struct config_cle c;
	struct erreur err;
	size_t vus = 0;
	for (size_t i = 0; config_decrire_cle(i, &c); i++) {
		char nom[128];
		nom_complet(&c, nom, sizeof nom);
		const char *objet_nom = c.section;
		json_t *objet = objet_nom[0] == '\0' ? schema : json_object_get(propriete(objet_nom), "items");
		bool exigee = false;
		size_t k;
		json_t *e;
		json_array_foreach(json_object_get(objet, "required"), k, e) {
			exigee = exigee || strcmp(json_string_value(e), c.cle) == 0;
		}
		VERIFIE(exigee == (c.obligatoire || json_object_get(propriete(nom), "minItems") != nullptr ||
				   strcmp(nom, "listen") == 0));
		if (!exigee) {
			continue;
		}
		vus++;
		bool ok = lire(nom, nullptr, &err);
		if (ok) {
			annoncer(nom, nullptr, ok, &err);
		}
		VERIFIE(!ok);
	}
	VERIFIE(vus > 10);
	VERIFIE(!lire("listen", "[]", &err));
}

// Motifs et longueurs des textes, comparés à la lecture caractère par caractère : chaque octet
// imprimable (et un caractère accentué), seul ou dans un texte, puis aux longueurs limites.
static void essai_motifs(void)
{
	struct config_cle c;
	size_t vus = 0;
	for (size_t i = 0; config_decrire_cle(i, &c); i++) {
		char nom[128];
		nom_complet(&c, nom, sizeof nom);
		json_t *p = propriete(nom);
		const char *motif = json_string_value(json_object_get(p, "pattern"));
		json_t *maxi = json_object_get(p, "maxLength");
		if (motif == nullptr && maxi == nullptr) {
			continue;
		}
		vus++;
		regex_t re;
		VERIFIE(regcomp(&re, motif != nullptr ? motif : ".*", REG_EXTENDED | REG_NOSUB) == 0);
		size_t longueur_max = maxi != nullptr ? (size_t)json_integer_value(maxi) : 0;
		struct erreur err;
		char valeur[1200];
		char lu[400];
		for (int o = 0x20; o <= 0x7f; o++) {
			if (o == 0x7f) { // un caractère accentué : « é »
				(void)snprintf(valeur, sizeof valeur, "\"a\\u00e9\"");
				(void)snprintf(lu, sizeof lu, "a\xc3\xa9");
			} else {
				(void)snprintf(valeur, sizeof valeur, "\"a\\x%02x\"", (unsigned)o);
				(void)snprintf(lu, sizeof lu, "a%c", o);
			}
			bool attendu = regexec(&re, lu, 0, nullptr, 0) == 0;
			bool ok = lire(nom, valeur, &err);
			if (ok != attendu) {
				annoncer(nom, valeur, ok, &err);
			}
			VERIFIE(ok == attendu);
		}
		if (longueur_max > 0 && longueur_max < 300) {
			for (size_t n = longueur_max; n <= longueur_max + 1; n++) {
				memset(lu, 'a', n);
				lu[n] = '\0';
				bool attendu = n <= longueur_max && regexec(&re, lu, 0, nullptr, 0) == 0;
				bool ok = lire(nom, lu, &err);
				if (ok != attendu) {
					annoncer(nom, lu, ok, &err);
				}
				VERIFIE(ok == attendu);
			}
		}
		// Longueur gardée dans le motif (events_name : 32 au plus).
		memset(lu, 'a', 33);
		lu[33] = '\0';
		bool attendu = regexec(&re, lu, 0, nullptr, 0) == 0 && (longueur_max == 0 || 33 <= longueur_max);
		VERIFIE(lire(nom, lu, &err) == attendu);
		regfree(&re);
	}
	VERIFIE(vus >= 8);
}

// Chaque clé nommée par une règle entre clés existe dans le schéma.
static void essai_regles(void)
{
	json_t *regles = json_object_get(schema, "x-regles");
	VERIFIE(json_array_size(regles) > 0);
	size_t k;
	json_t *r;
	json_array_foreach(regles, k, r) {
		size_t j;
		json_t *cle;
		json_array_foreach(json_object_get(r, "cles"), j, cle) {
			VERIFIE(propriete(json_string_value(cle)) != nullptr);
		}
	}
}

// Vrai si le mot `mot` paraît seul dans `texte` (bornes : tout sauf A-Z, a-z, 0-9 et « _ »).
[[nodiscard]] static bool mot_present(const char *texte, const char *mot)
{
	size_t n = strlen(mot);
	for (const char *p = strstr(texte, mot); p != nullptr; p = strstr(p + 1, mot)) {
		bool avant = p == texte || !(isalnum((unsigned char)p[-1]) || p[-1] == '_');
		bool apres = !(isalnum((unsigned char)p[n]) || p[n] == '_');
		if (avant && apres) {
			return true;
		}
	}
	return false;
}

// Une règle est attachée à chaque clé de premier niveau que son texte nomme : sinon le
// back-office ne la montre pas sous cette clé (clickhouse_user et clickhouse_password_file,
// nommées sans être attachées, relecture du train 2).
static void essai_regles_attachees(void)
{
	json_t *regles = json_object_get(schema, "x-regles");
	json_t *proprietes = json_object_get(schema, "properties");
	size_t k;
	json_t *r;
	size_t vues = 0;
	json_array_foreach(regles, k, r) {
		const char *texte = json_string_value(json_object_get(r, "regle"));
		json_t *cles = json_object_get(r, "cles");
		const char *nom;
		json_t *p;
		json_object_foreach(proprietes, nom, p) {
			if (!mot_present(texte, nom)) {
				continue;
			}
			bool attachee = false;
			size_t j;
			json_t *cle;
			size_t n = strlen(nom);
			json_array_foreach(cles, j, cle) {
				const char *c = json_string_value(cle);
				attachee = attachee || strcmp(c, nom) == 0 || (strncmp(c, nom, n) == 0 && c[n] == '.');
			}
			if (!attachee) {
				(void)fprintf(stderr, "règle « %s » : « %s » nommée mais pas attachée\n", texte, nom);
			}
			VERIFIE(attachee);
			vues++;
		}
	}
	VERIFIE(vues >= 20);
}

// Deux règles ne portent ni le même texte ni la même liste de clés : le back-office montrerait
// deux fois la même chose sous chaque clé (deux règles sur les cinq clés des événements,
// réunies en une).
static void essai_regles_sans_double(void)
{
	json_t *regles = json_object_get(schema, "x-regles");
	size_t n = json_array_size(regles);
	for (size_t a = 0; a < n; a++) {
		for (size_t b = a + 1; b < n; b++) {
			json_t *ra = json_array_get(regles, a);
			json_t *rb = json_array_get(regles, b);
			bool pareil = json_equal(json_object_get(ra, "cles"), json_object_get(rb, "cles")) ||
				      json_equal(json_object_get(ra, "regle"), json_object_get(rb, "regle"));
			if (pareil) {
				(void)fprintf(stderr, "    règles %zu et %zu en double\n", a, b);
			}
			VERIFIE(!pareil);
		}
	}
}

// Même contrôle que essai_regles_attachees pour les clés d'une section : une règle attachée à
// une clé de la section (« listen.tls ») est attachée à chaque autre clé de cette section que
// son texte nomme (« proxy_protocol »), sous son nom court ou complet.
static void essai_regles_attachees_sections(void)
{
	json_t *regles = json_object_get(schema, "x-regles");
	size_t k;
	json_t *r;
	size_t vues = 0;
	json_array_foreach(regles, k, r) {
		const char *texte = json_string_value(json_object_get(r, "regle"));
		json_t *cles = json_object_get(r, "cles");
		size_t j;
		json_t *cle;
		json_array_foreach(cles, j, cle) {
			char section[128];
			(void)snprintf(section, sizeof section, "%s", json_string_value(cle));
			char *point = strrchr(section, '.');
			if (point == nullptr) {
				continue;
			}
			*point = '\0';
			json_t *items = json_object_get(propriete(section), "items");
			const char *nom;
			json_t *p;
			json_object_foreach(json_object_get(items, "properties"), nom, p) {
				char complet[192];
				(void)snprintf(complet, sizeof complet, "%s.%s", section, nom);
				if (!mot_present(texte, nom) && !mot_present(texte, complet)) {
					continue;
				}
				bool attachee = false;
				size_t i;
				json_t *autre;
				json_array_foreach(cles, i, autre) {
					attachee = attachee || strcmp(json_string_value(autre), complet) == 0;
				}
				if (!attachee) {
					(void)fprintf(stderr, "règle « %s » : « %s » nommée mais pas attachée\n", texte, complet);
				}
				VERIFIE(attachee);
				vues++;
			}
		}
	}
	VERIFIE(vues >= 10);
}

// Objet de `liste` dont « id » vaut `id`, ou nullptr.
[[nodiscard]] static json_t *par_id(json_t *liste, const char *id)
{
	for (size_t k = 0; k < json_array_size(liste); k++) {
		json_t *e = json_array_get(liste, k);
		const char *v = json_string_value(json_object_get(e, "id"));
		if (id != nullptr && v != nullptr && strcmp(v, id) == 0) {
			return e;
		}
	}
	return nullptr;
}

// Onglets : chaque onglet et chaque sous-onglet a un identifiant unique, un titre et une phrase ;
// chaque clé est rangée dans un sous-onglet de son onglet ; aucun sous-onglet n'est vide.
static void essai_onglets(void)
{
	json_t *onglets = json_object_get(schema, "x-onglets");
	VERIFIE(json_array_size(onglets) >= 5);
	enum { SOUS_MAX = 64 };
	const char *sous_ids[SOUS_MAX] = {};
	size_t garnis[SOUS_MAX] = {};
	size_t nb_sous = 0;
	for (size_t k = 0; k < json_array_size(onglets); k++) {
		json_t *o = json_array_get(onglets, k);
		const char *id = json_string_value(json_object_get(o, "id"));
		VERIFIE(id != nullptr && par_id(onglets, id) == o);
		const char *titre = json_string_value(json_object_get(o, "titre"));
		const char *aide = json_string_value(json_object_get(o, "description"));
		VERIFIE(titre != nullptr && titre[0] != '\0');
		VERIFIE(aide != nullptr && strlen(aide) > 10);
		json_t *sous = json_object_get(o, "sous_onglets");
		VERIFIE(json_array_size(sous) >= 1);
		for (size_t j = 0; j < json_array_size(sous); j++) {
			const json_t *so = json_array_get(sous, j);
			const char *sid = json_string_value(json_object_get(so, "id"));
			const char *stitre = json_string_value(json_object_get(so, "titre"));
			const char *saide = json_string_value(json_object_get(so, "description"));
			VERIFIE(sid != nullptr && stitre != nullptr && stitre[0] != '\0');
			VERIFIE(saide != nullptr && strlen(saide) > 10);
			for (size_t i = 0; sid != nullptr && i < nb_sous; i++) {
				VERIFIE(strcmp(sous_ids[i], sid) != 0);
			}
			VERIFIE(nb_sous < SOUS_MAX);
			if (sid != nullptr && nb_sous < SOUS_MAX) {
				sous_ids[nb_sous++] = sid;
			}
		}
	}
	struct config_cle c;
	for (size_t i = 0; config_decrire_cle(i, &c); i++) {
		char nom[128];
		nom_complet(&c, nom, sizeof nom);
		json_t *p = propriete(nom);
		const char *onglet = json_string_value(json_object_get(p, "x-onglet"));
		const char *sous = json_string_value(json_object_get(p, "x-sous-onglet"));
		const json_t *so = par_id(json_object_get(par_id(onglets, onglet), "sous_onglets"), sous);
		if (so == nullptr) {
			(void)fprintf(stderr, "    %s : onglet ou sous-onglet inconnu\n", nom);
		}
		VERIFIE(so != nullptr);
		for (size_t j = 0; sous != nullptr && j < nb_sous; j++) {
			if (strcmp(sous_ids[j], sous) == 0) {
				garnis[j]++;
			}
		}
	}
	for (size_t j = 0; j < nb_sous; j++) {
		if (garnis[j] == 0) {
			(void)fprintf(stderr, "    sous-onglet %s sans clé\n", sous_ids[j]);
		}
		VERIFIE(garnis[j] > 0);
	}
	// Une section et ses clés vont ensemble, et quelques rangements connus.
	VERIFIE_CHAINES(json_string_value(json_object_get(propriete("listen.tls"), "x-sous-onglet")), "ecoutes");
	VERIFIE_CHAINES(json_string_value(json_object_get(propriete("graylog.host"), "x-sous-onglet")), "envois");
	VERIFIE_CHAINES(json_string_value(json_object_get(propriete("graylog.host"), "x-onglet")), "journaux");
	VERIFIE_CHAINES(json_string_value(json_object_get(propriete("ban_failures"), "x-sous-onglet")), "blocage");
	VERIFIE_CHAINES(json_string_value(json_object_get(propriete("clickhouse_ttl_days"), "x-sous-onglet")),
			"conservation");
}

// Choix recommandés : une valeur recommandée a sa raison (et l'inverse), elle est du type de la
// clé, et la lecture l'accepte écrite telle quelle.
static void essai_recommandes(void)
{
	struct config_cle c;
	size_t vus = 0;
	static const char *const PAIRES[][2] = {
		{ "x-recommande", "x-raison" },
		{ "x-recommande-hub", "x-raison-hub" }, // casters pilotés par le hub
	};
	for (size_t i = 0; config_decrire_cle(i, &c); i++) {
		for (size_t q = 0; q < sizeof PAIRES / sizeof PAIRES[0]; q++) {
			char nom[128];
			nom_complet(&c, nom, sizeof nom);
			json_t *p = propriete(nom);
			json_t *v = json_object_get(p, PAIRES[q][0]);
			const char *raison = json_string_value(json_object_get(p, PAIRES[q][1]));
			VERIFIE((v != nullptr) == (json_object_get(p, PAIRES[q][1]) != nullptr));
			if (v == nullptr) {
				continue;
			}
			vus++;
			VERIFIE(raison != nullptr && strlen(raison) > 10);
			const char *type = type_de(p);
			bool du_type = (strcmp(type, "integer") == 0 && json_is_integer(v)) ||
				       (strcmp(type, "number") == 0 && json_is_number(v)) ||
				       (strcmp(type, "boolean") == 0 && json_is_boolean(v)) ||
				       (strcmp(type, "string") == 0 && json_is_string(v)) ||
				       (strcmp(type, "array") == 0 && json_is_array(v)); // raw_mountpoints
			VERIFIE(du_type);
			json_t *valeurs = json_object_get(p, "enum");
			if (valeurs != nullptr) {
				bool permise = false;
				size_t k;
				json_t *e;
				json_array_foreach(valeurs, k, e) {
					permise = permise || json_equal(e, v);
				}
				VERIFIE(permise);
			}
			char *valeur = json_dumps(v, JSON_ENCODE_ANY);
			VERIFIE(valeur != nullptr);
			if (valeur == nullptr) {
				continue;
			}
			struct erreur err;
			bool ok = lire(nom, valeur, &err);
			if (!ok) {
				annoncer(nom, valeur, ok, &err);
			}
			VERIFIE(ok);
			free(valeur);
		}
	}
	VERIFIE(vus >= 9);
	// Six mois pour les trois durées de conservation (décision du propriétaire du 04/12/2026).
	VERIFIE_ENTIERS(json_integer_value(json_object_get(propriete("log_retention_days"), "x-recommande")), 182);
	VERIFIE_ENTIERS(json_integer_value(json_object_get(propriete("history_retention_days"), "x-recommande")), 182);
	VERIFIE_ENTIERS(json_integer_value(json_object_get(propriete("clickhouse_ttl_days"), "x-recommande")), 182);
	// Coupure des adresses bloquées : le hub protégé (hub_addresses), elle est « allumé,
	// recommandé » pour les casters pilotés par le hub (décision du propriétaire du 06/12/2026).
	// Recommandé pour eux seuls : x-recommande-hub, jamais x-recommande (lu « pour tous »).
	json_t *drop = propriete("blocklist_drop_on_reload");
	VERIFIE(json_is_true(json_object_get(drop, "x-recommande-hub")));
	VERIFIE(json_object_get(drop, "x-recommande") == nullptr && json_object_get(drop, "x-raison") == nullptr);
	const char *raison = json_string_value(json_object_get(drop, "x-raison-hub"));
	static const char marque[] = "Allumé, recommandé pour les casters pilotés par le hub";
	VERIFIE(raison != nullptr && strncmp(raison, marque, sizeof marque - 1) == 0 &&
		strstr(raison, "hub_addresses") != nullptr);
	// Un choix recommandé pour tous n'a pas de x-recommande-hub.
	VERIFIE(json_object_get(propriete("metrics"), "x-recommande-hub") == nullptr);
	// Les adresses du hub : liste d'adresses, vide par défaut, sans choix recommandé.
	json_t *hub = propriete("hub_addresses");
	VERIFIE(hub != nullptr && json_is_array(json_object_get(hub, "default")) &&
		json_array_size(json_object_get(hub, "default")) == 0);
	VERIFIE(json_object_get(hub, "x-recommande") == nullptr);
	// Les flux bruts et les points de montage PPP-RTK : listes de points de montage, vides par
	// défaut, vides recommandées ; chaque nom suit la règle d'un point de montage (celle de
	// rtcm_filter.apply), vérifiée à la lecture pour chaque octet imprimable.
	static const char *const LISTES[] = { "raw_mountpoints", "ppp_rtk_mountpoints" };
	for (size_t q = 0; q < sizeof LISTES / sizeof LISTES[0]; q++) {
		json_t *liste = propriete(LISTES[q]);
		VERIFIE(liste != nullptr && json_is_array(json_object_get(liste, "default")) &&
			json_array_size(json_object_get(liste, "default")) == 0);
		json_t *rec = json_object_get(liste, "x-recommande");
		VERIFIE(json_is_array(rec) && json_array_size(rec) == 0);
		json_t *items = json_object_get(liste, "items");
		json_t *apply = propriete("rtcm_filter.apply");
		VERIFIE(json_equal(json_object_get(items, "pattern"), json_object_get(apply, "pattern")));
		VERIFIE(json_equal(json_object_get(items, "maxLength"), json_object_get(apply, "maxLength")));
		VERIFIE(json_is_true(json_object_get(liste, "uniqueItems")));
		regex_t re;
		VERIFIE(regcomp(&re, json_string_value(json_object_get(items, "pattern")), REG_EXTENDED | REG_NOSUB) == 0);
		for (int o = 0x20; o < 0x7f; o++) {
			json_t *valeur = json_sprintf("[\"a\\x%02x\"]", (unsigned)o);
			json_t *lu = json_sprintf("a%c", o);
			VERIFIE(valeur != nullptr && lu != nullptr);
			if (valeur != nullptr && lu != nullptr) {
				struct erreur err;
				bool attendu = regexec(&re, json_string_value(lu), 0, nullptr, 0) == 0;
				bool ok = lire(LISTES[q], json_string_value(valeur), &err);
				if (ok != attendu) {
					annoncer(LISTES[q], json_string_value(valeur), ok, &err);
				}
				VERIFIE(ok == attendu);
			}
			json_decref(valeur);
			json_decref(lu);
		}
		regfree(&re);
	}
	// Une clé sans choix recommandé n'en annonce pas.
	VERIFIE(json_object_get(propriete("admin_url_credentials"), "x-recommande") == nullptr);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	if (!generer()) {
		(void)fprintf(stderr, "schéma : écriture impossible\n");
		free(texte_schema);
		return 1;
	}
	json_error_t erreur_json;
	schema = json_loadb(texte_schema, taille_schema, 0, &erreur_json);
	if (schema == nullptr) {
		(void)fprintf(stderr, "schéma : JSON illisible, ligne %d\n", erreur_json.line);
		free(texte_schema);
		return 1;
	}
	ESSAI(essai_copie_a_jour);
	ESSAI(essai_cles_decrites);
	ESSAI(essai_secrets);
	ESSAI(essai_secrets_par_nom);
	ESSAI(essai_types_rtcm_texte);
	ESSAI(essai_textes_non_fixes);
	ESSAI(essai_non_fixe_contrat);
	ESSAI(essai_defauts_lus);
	ESSAI(essai_defauts_acceptes);
	ESSAI(essai_bornes);
	ESSAI(essai_vbs_retry_delay);
	ESSAI(essai_valeurs_permises);
	ESSAI(essai_exigees);
	ESSAI(essai_motifs);
	ESSAI(essai_regles);
	ESSAI(essai_regles_attachees);
	ESSAI(essai_regles_attachees_sections);
	ESSAI(essai_regles_sans_double);
	ESSAI(essai_onglets);
	ESSAI(essai_recommandes);
	json_decref(schema);
	free(texte_schema);
	return harnais_bilan();
}
