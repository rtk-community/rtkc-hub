// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Configuration du caster (`caster.yaml`), typée et vérifiée. Chaque clé est décrite dans
// docs/contrats/caster-yaml.md ; les champs portent le nom de la clé YAML.

#ifndef CASTER_CONFIG_CONFIG_H
#define CASTER_CONFIG_CONFIG_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "commun/erreur.h"

// Valeur des entiers dont la clé est absente et dont le défaut n'est pas encore fixé.
enum { CONFIG_NON_FIXE = -1 };

enum { CONFIG_AVERTISSEMENTS_MAX = 64 };

enum niveau_journal {
	NIVEAU_EMERG,
	NIVEAU_ALERT,
	NIVEAU_CRIT,
	NIVEAU_ERR,
	NIVEAU_WARNING,
	NIVEAU_NOTICE,
	NIVEAU_INFO,
	NIVEAU_DEBUG,
	NIVEAU_EDEBUG,
};

enum conversion_rtcm {
	CONVERSION_MSM7_3,
	CONVERSION_MSM7_4,
};

// Liste de types de messages RTCM (1 à 4095).
struct types_rtcm {
	uint16_t *types;
	size_t nb;
};

struct cfg_listen {
	unsigned long ligne;
	char *ip;
	uint16_t port;
	bool tls;
	char *tls_full_certificate_chain;
	char *tls_private_key;
	char *tls_min_version;   // « 1.2 » ou « 1.3 » ; nullptr : « 1.2 » (étape 9)
	bool no_adm;
	bool proxy_protocol;
	int64_t queue_size;
};

struct cfg_proxy {
	unsigned long ligne;
	char *host;
	uint16_t port;
	int64_t table_refresh_delay;
	char *filter_file;
};

struct cfg_vbs {
	unsigned long ligne;
	char *host;
	uint16_t port;
	double vbs_min_km;
	double vbs_max_km;
	double hysteresis_m;
	char *vbs_mountpoint;
	// Délai (s) avant un nouvel essai du VBS après sa perte (ntrip.md § 6.1).
	int64_t retry_delay;
};

// Relais amont (extension, docs/extensions/relais-amont.md) : point de montage `mountpoint` de
// l'amont `host`:`port`, servi ici sous `local_mountpoint`.
struct cfg_relay {
	unsigned long ligne;
	char *host;
	uint16_t port;
	char *mountpoint;          // point de montage amont
	char *local_mountpoint;    // nom servi ici
	char *credentials_file;    // « utilisateur:mot de passe » (0600) ; absent : sans identifiants
	int64_t ntrip_version;     // 1 ou 2 (2 par défaut)
	double gga_latitude;       // position envoyée à l'amont en GGA ; NaN : pas de GGA
	double gga_longitude;
	double gga_altitude;
	int64_t gga_period;        // s entre deux GGA
	int64_t retry_delay_min;   // attente avant un nouvel essai (s), doublée à chaque échec…
	int64_t retry_delay_max;   // … jusqu'à ce plafond
	int64_t silence_timeout;   // amont muet ce temps : coupé (s)
};

struct cfg_syslog {
	unsigned long ligne;
	char *facility;
	enum niveau_journal log_level;
};

struct cfg_graylog {
	unsigned long ligne;
	char *host;
	uint16_t port;
	char *uri;
	bool tls;
	enum niveau_journal log_level;
	int64_t retry_delay;
	int64_t queue_max_size;
	char *drainfile;
	int64_t bulk_max_size;
	char *authorization; // secret : effacé à la libération, jamais affiché
};

struct cfg_convert {
	unsigned long ligne;
	struct types_rtcm types;
	enum conversion_rtcm conversion;
};

struct cfg_rtcm_filter {
	unsigned long ligne;
	char *apply;
	struct types_rtcm pass;
	struct cfg_convert *convert;
	size_t nb_convert;
};

// Modules WebAssembly (docs/extensions/modules-externes.md § 4, docs/extensions/wasm-moteur.md) :
// bornes de chaque instance, défauts provisoires (décision 3 du propriétaire du 04/12/2026, à
// confirmer sur Raspberry Pi).
enum {
	CONFIG_WASM_INSTRUCTIONS_MIN = 1000,
	CONFIG_WASM_INSTRUCTIONS_MAX = 10000000,
	CONFIG_WASM_INSTRUCTIONS_DEFAUT = 1000000,
	CONFIG_WASM_PAGES_MAX = 256, // pages de 64 Kio : 16 Mio
	CONFIG_WASM_PAGES_DEFAUT = 4,
	CONFIG_WASM_FILTRES_MAX = 256,
};

// Filtre RTCM d'un point de montage, écrit en WebAssembly (`wasm_rtcm_filter`).
struct cfg_wasm_filtre {
	unsigned long ligne;
	char *file;               // module (.wasm), relatif au dossier de caster.yaml
	char *sha256;             // empreinte SHA-256 du fichier, 64 chiffres hexadécimaux
	char *apply;              // point de montage de la base filtrée
	int64_t max_instructions; // plafond d'instructions par appel
	int64_t max_memory_pages; // mémoire du module, en pages de 64 Kio
};

struct caster_config {
	struct cfg_listen *listen;
	size_t nb_listen;
	struct cfg_proxy *proxy;
	size_t nb_proxy;
	struct cfg_vbs *vbs;
	size_t nb_vbs;
	struct cfg_syslog *syslog;
	size_t nb_syslog;
	struct cfg_graylog *graylog;
	size_t nb_graylog;
	struct cfg_rtcm_filter *rtcm_filter;
	size_t nb_rtcm_filter;
	struct cfg_relay *relay;   // relais amont (extension) ; vide : éteint
	size_t nb_relay;

	char **trusted_http_proxy; // adresses ou préfixes (« a.b.c.d/n »)
	size_t nb_trusted_http_proxy;
	char *trusted_http_ip_header;

	char *host_auth_file;
	char *blocklist_file;
	// Au rechargement : coupe aussi les connexions déjà ouvertes d'une adresse que la blocklist
	// bloque (quota 0) ; false : comme l'actuel (elles restent, auth.md § 4.1).
	bool blocklist_drop_on_reload;
	char **hub_addresses; // extension : adresses ou préfixes du hub qui pilote ce caster
	size_t nb_hub_addresses;
	// Extension : points de montage relayés en flux brut (octets tels qu'ils arrivent, sans
	// découpage RTCM ; docs/contrats/ntrip.md § 7.1). Vide : tout flux est découpé, comme l'actuel.
	char **raw_mountpoints;
	size_t nb_raw_mountpoints;
	// Extension : points de montage PPP-RTK (corrections d'état), jamais servis par NEAR ni par le
	// VBS, quelle que soit leur ligne STR (ntrip.md § 2.3). Vide : rien n'est écarté de plus.
	char **ppp_rtk_mountpoints;
	size_t nb_ppp_rtk_mountpoints;
	char *source_auth_file;
	char *sourcetable_file;
	char *access_log;
	char *log;
	enum niveau_journal log_level;
	// Jours de journaux gardés (journaux.md § 6) : 0 à 36 500, 182 par défaut ; 0 : ni rotation ni
	// effacement (comme l'actuel).
	int64_t log_retention_days;
	// Plafond de taille des journaux, en Mio (journaux.md § 6) : 0 à 1 048 576, 1 024 par défaut ;
	// 0 : sans plafond. Sans effet si log_retention_days vaut 0.
	int64_t log_max_mb;

	double hysteresis_m;
	bool near_respect_rights;   // NEAR ne choisit que parmi les bases permises au rover (ntrip.md § 2.3)
	int64_t backlog_socket;
	int64_t backlog_evbuffer;
	char *admin_user;
	bool virtual_api;           // état des points de montage virtuels (admin-api.md § 6) ; false : éteint
	// API d'administration JSON (admin-api.md § 1) : identifiants aussi en en-tête Authorization
	// (Basic, Bearer) ; false : comme l'actuel (un Basic juste reçoit 404 sur /adm/api/v1/*).
	bool admin_header_auth;
	// Identifiants dans l'adresse (GET) ou le corps (POST), forme de l'actuel ; true par défaut.
	bool admin_url_credentials;

	int64_t ntripsrv_default_read_timeout;
	int64_t ntripsrv_default_write_timeout;
	int64_t ntripcli_default_read_timeout;  // connexions sortantes (VBS)
	int64_t ntripcli_default_write_timeout;
	int64_t source_read_timeout;
	int64_t idle_max_delay;
	int64_t http_content_length_max;
	int64_t http_header_max_size;

	// Extensions de ce caster, absentes de l'actuel (docs/extensions/acces.md).
	char *rover_auth_file;     // comptes des rovers ; absent : rovers servis sans contrôle (comme l'actuel)
	int64_t ban_failures;      // authentifications fausses avant bannissement (0 : désactivé)
	int64_t ban_window;        // fenêtre où elles sont comptées (s)
	int64_t ban_duration;      // premier bannissement (s), doublé à chaque nouveau
	int64_t ban_max_duration;  // plafond du bannissement (s)
	int64_t max_clients;       // plafond global de connexions (0 : d'après la limite de descripteurs)
	bool metrics;              // page des métriques (docs/contrats/metrics.md) ; false : éteinte
	// Noms qu'une source prend par le joker « * » : A-Z et 0-9, de mountpoint_name_min à
	// mountpoint_name_max caractères (auth.md § 3.1 ; décision du propriétaire du 03/12/2026).
	int64_t mountpoint_name_min; // 1 à 100, 3 par défaut
	int64_t mountpoint_name_max; // 1 à 100, ≥ min, 5 par défaut

	// Événements (docs/contrats/evenements.md), lus au démarrage seulement.
	char *events_socket;       // prise Unix vers caster-nats ; absente : événements éteints
	char *events_key_file;     // clés d'empreinte (obligatoire avec events_socket)
	char *events_name;         // nom du caster dans les événements (obligatoire avec events_socket)
	int64_t events_totals_period; // période des totaux de rovers (s), 3 600 à 86 400, 3 600 par défaut
	// Binaires d'essai seulement (compilés avec CASTER_ESSAIS) : période courte, 10 à 3 599 s, pour
	// que les essais n'attendent pas une heure. Clé inconnue, donc refusée, du binaire de production.
	int64_t essai_events_totals_period;
	// Sortie GELF des événements (docs/extensions/historique-gelf.md § 2), lue au démarrage
	// seulement : « IP:port » ou « [IPv6]:port » ; absente : éteinte.
	char *events_gelf;

	// Historique des connexions en CSV (docs/extensions/historique-gelf.md § 1), relu au
	// rechargement : chemin ; absent : éteint.
	char *history_csv;
	int64_t history_retention_days; // 0 à 36 500, 182 par défaut ; 0 : un seul fichier, jamais effacé
	int64_t history_max_mb;         // 0 à 1 048 576 Mio, 1024 par défaut ; 0 : pas de plafond

	// ClickHouse (docs/extensions/clickhouse.md), lu au démarrage seulement. Demande
	// events_key_file et events_name (empreintes et nom des événements), pas events_socket.
	char *clickhouse_url;           // « http://hôte:port » ; absente : écriture éteinte
	char *clickhouse_database;      // nul : « caster »
	char *clickhouse_table;         // nul : « evenements »
	char *clickhouse_user;          // nul : aucun en-tête d'utilisateur
	char *clickhouse_password_file; // fichier du mot de passe : secret, ni son chemin ni son contenu
					// ne sont recopiés au journal, aux événements ou aux métriques
	int64_t clickhouse_queue_max;   // événements en attente, 10 à 1 000 000, 20 000 par défaut
	int64_t clickhouse_batch_max;   // événements par INSERT, 1 à 10 000, 1 000 par défaut
	int64_t clickhouse_flush_ms;    // délai au plus avant l'envoi d'un lot, 100 à 60 000, 5 000
	int64_t clickhouse_timeout;     // délai d'une requête (s), 1 à 120, 10 par défaut
	int64_t clickhouse_ttl_days;    // durée de vie des lignes (jours), 0 (aucune) à 36 500, 182 par
					// défaut ; appliquée au rechargement (ALTER TABLE … MODIFY TTL)
	int64_t clickhouse_max_attempts; // essais d'un même lot avant de le jeter, 1 à 1 000, 10
	int64_t clickhouse_max_mb;      // taille de la table (Mio) avant de jeter les plus vieux jours,
					// 0 (pas de plafond) à 1 048 576, 1 024 par défaut ; appliquée au
					// rechargement

	// API d'administration en Protobuf (docs/contrats/admin-protobuf.md), lue au démarrage seulement.
	bool protobuf_api;             // POST /adm/api/pb/v1 ; false : éteinte (comportement de l'actuel)
	char *protobuf_api_state_file; // quarantaines et arrêts d'urgence (obligatoire avec protobuf_api)

	// Modules WebAssembly (docs/extensions/modules-externes.md § 4), relus au rechargement. Tout
	// absent : éteint, le moteur n'est même pas démarré.
	char *wasm_access_rule_file;     // règle d'accès des rovers ; absente : pas de règle
	char *wasm_access_rule_sha256;   // empreinte du fichier (obligatoire avec lui)
	int64_t wasm_access_rule_max_instructions;
	int64_t wasm_access_rule_max_memory_pages;
	struct cfg_wasm_filtre *wasm_rtcm_filter; // filtres par point de montage ; vide : aucun
	size_t nb_wasm_rtcm_filter;
	int64_t wasm_alert_errors;       // erreurs de modules qui font une alerte…
	int64_t wasm_alert_window;       // … dans cette fenêtre (s)
	int64_t wasm_disable_after_errors; // erreurs de suite qui mettent un module de côté ; 0 : jamais

	// Avertissements (clés inconnues…), « ligne N : texte », au plus CONFIG_AVERTISSEMENTS_MAX.
	char **avertissements;
	size_t nb_avertissements;
};

// Lit et vérifie une configuration en mémoire. En cas d'échec, `cfg` est vide (rien à libérer)
// et `err` dit pourquoi.
[[nodiscard]] bool config_lire_texte(const char *texte, size_t taille, struct caster_config *cfg,
				     struct erreur *err);

// Idem depuis un fichier (au plus YAML_TAILLE_MAX octets lus).
[[nodiscard]] bool config_lire_fichier(const char *chemin, struct caster_config *cfg, struct erreur *err);

// Vrai si deux adresses littérales désignent la même adresse, comparées une fois lues : « ::1 »
// et « 0:0::1 » sont égales ; « 127.0.0.1 » et « ::ffff:127.0.0.1 » ne le sont pas (familles
// différentes). Texte comparé tel quel si l'une des deux n'est pas une adresse.
[[nodiscard]] bool config_meme_adresse(const char *a, const char *b);

// Libère tout et efface les secrets. Accepte une configuration vide.
void config_liberer(struct caster_config *cfg);

// Résumé lisible, sans aucun secret.
void config_resumer(const struct caster_config *cfg, FILE *f);

[[nodiscard]] const char *config_nom_niveau(enum niveau_journal niveau);

// Durée d'une période des totaux de rovers (s) : la clé d'essai si elle est posée, sinon
// events_totals_period.
[[nodiscard]] int64_t config_periode_totaux(const struct caster_config *cfg);

// ---------------------------------------------------------------------------------------------
// Description des clés, tirée des tables de lecture elles-mêmes (schéma des réglages :
// src/config/schema.c, docs/contrats/caster-yaml.md § Schéma des réglages). Rien n'y est
// recopié à la main : genre, bornes, obligation et défaut sont ceux que la lecture applique.

enum config_genre {
	CONFIG_GENRE_TEXTE,       // texte non vide (chemins, URI)
	CONFIG_GENRE_HOTE,        // nom d'hôte ou adresse IP
	CONFIG_GENRE_IP,          // adresse IPv4 ou IPv6 littérale
	CONFIG_GENRE_MOUNTPOINT,  // nom de point de montage
	CONFIG_GENRE_ENTETE_HTTP, // nom d'en-tête HTTP
	CONFIG_GENRE_UTILISATEUR, // nom de compte sans « : »
	CONFIG_GENRE_FACILITE,    // facilité syslog (valeurs permises)
	CONFIG_GENRE_ENTIER,      // entier borné
	CONFIG_GENRE_PORT,        // entier de 1 à 65 535
	CONFIG_GENRE_BOOLEEN,
	CONFIG_GENRE_REEL,        // réel borné
	CONFIG_GENRE_NIVEAU,      // niveau de journal (valeurs permises)
	CONFIG_GENRE_CONVERSION,  // conversion RTCM (valeurs permises)
	CONFIG_GENRE_TYPES_RTCM,  // liste de types RTCM (1 à 4 095)
	CONFIG_GENRE_SECTIONS,    // liste d'éléments « clé: valeur » d'une section (`sous_section`)
	CONFIG_GENRE_ADRESSES,    // liste d'adresses IP ou de préfixes
	CONFIG_GENRE_MOUNTPOINTS, // liste de noms de points de montage
	CONFIG_GENRE_INCONNU,     // clé lue par une fonction que la description ne connaît pas
};

struct config_cle {
	const char *section;      // "" : racine ; sinon « listen », « rtcm_filter.convert »…
	const char *cle;
	const char *sous_section; // CONFIG_GENRE_SECTIONS : nom de la section des éléments
	const char *defaut_texte; // défaut d'un texte ou d'un niveau ; nullptr : aucun
	int64_t min;              // bornes des entiers, ports et réels
	int64_t max;
	int64_t defaut_entier;
	double defaut_reel;
	enum config_genre genre;
	bool obligatoire;
	bool a_defaut;            // le défaut (entier, réel, booléen ou texte selon le genre) est connu
	bool non_fixe;            // entier dont le défaut n'est pas encore fixé (CONFIG_NON_FIXE)
	bool defaut_booleen;
};

// Décrit la clé numéro `indice` (0, 1, 2…) : racine d'abord, puis chaque section dans l'ordre
// de la lecture. Faux au-delà de la dernière. Les clés réservées aux essais (préfixe « essai_ »)
// ne sont jamais décrites.
[[nodiscard]] bool config_decrire_cle(size_t indice, struct config_cle *sortie);

// Valeurs permises d'un genre à liste fermée (facilité, niveau, conversion) ; nullptr sinon.
// `casse_libre` : vrai si la lecture les accepte dans toute casse (niveaux, facilités).
[[nodiscard]] const char *const *config_valeurs_permises(enum config_genre genre, size_t *nb, bool *casse_libre);

#endif
