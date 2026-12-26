// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Schéma des réglages de `caster.yaml` (docs/contrats/caster-yaml.md § Schéma des réglages).
// Un seul point de vérité : genre, bornes, obligation et défaut de chaque clé sont lus dans les
// tables de config.c (config_decrire_cle) ; la table REGLAGES ci-dessous ne donne que ce que la
// lecture ne sait pas. Une clé ajoutée à config.c sans sa ligne ici, ou une ligne ici sans clé,
// fait échouer schema_ecrire, donc `caster --schema` et `make test` (tests/test_schema.c).

#define _POSIX_C_SOURCE 200809L

#include "config/schema.h"

#include <jansson.h>
#include <stdint.h>
#include <string.h>

#include "config/config.h"

#define NB(t) (sizeof(t) / sizeof((t)[0]))

enum { NOM_MAX = 128, MONTAGE_MAX = 100 };

// Nom de point de montage : même règle que la lecture (config.c, mountpoint_valide).
#define MOTIF_MONTAGE "^[A-Za-z0-9_.-]+$"

[[nodiscard]] static bool nom_de_montage(const char *t)
{
	size_t n = 0;
	for (; t[n] != '\0'; n++) {
		char c = t[n];
		bool lettre = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
		if (!lettre && c != '_' && c != '-' && c != '.') {
			return false;
		}
	}
	return n > 0 && n <= MONTAGE_MAX;
}

// Moment où une clé changée prend effet.
enum application {
	A_RECHARGEMENT, // au rechargement (SIGHUP) ; pour les nouvelles connexions s'il y a lieu
	A_REDEMARRAGE,  // au redémarrage du caster seulement
	A_SANS_EFFET,   // lue et vérifiée, mais la fonction n'est pas encore servie
};

static const char *const NOMS_APPLICATION[] = {
	[A_RECHARGEMENT] = "rechargement",
	[A_REDEMARRAGE] = "redemarrage",
	[A_SANS_EFFET] = "sans_effet",
};

// Secret : le back-office ne l'affiche jamais en clair.
enum secret {
	S_AUCUN,
	S_VALEUR, // la valeur est un secret (mot de passe, jeton)
	S_CHEMIN, // la valeur nomme un fichier de secrets (mots de passe, clés)
};

static const char *const NOMS_SECRET[] = {
	[S_AUCUN] = nullptr,
	[S_VALEUR] = "valeur",
	[S_CHEMIN] = "chemin",
};

// Groupes d'affichage, dans l'ordre du back-office. `sous_onglet` : où se rangent les clés du
// groupe quand RANGEMENTS ne dit rien d'elles.
static const struct {
	const char *id;
	const char *titre;
	const char *sous_onglet;
} GROUPES[] = {
	{ "ecoutes", "Écoutes", "ecoutes" },
	{ "acces", "Accès", "comptes" },
	{ "ntrip", "NTRIP", "delais" },
	{ "near_vbs", "Base la plus proche et VBS", "near_vbs" },
	{ "filtres_rtcm", "Filtres RTCM", "filtres_rtcm" },
	{ "amont", "Casters amont", "amont" },
	{ "journaux", "Journaux", "fichiers" },
	{ "conservation", "Conservation des journaux", "conservation" },
	{ "administration", "Administration", "api" },
	{ "nats", "Événements et NATS", "sorties" },
	{ "wasm", "Modules WebAssembly", "wasm_regle" },
};

// Onglets du back-office, dans l'ordre (conception-secours.md § 9.1 : réglages classés par
// onglets et sous-onglets, chacun avec un titre clair et une phrase qui dit à quoi il sert).
static const struct {
	const char *id;
	const char *titre;
	const char *aide;
} ONGLETS[] = {
	{ "reseau", "Réseau", "Où le caster écoute, et les délais et limites de ses connexions." },
	{ "acces", "Accès", "Qui a le droit d'entrer : comptes, blocages et noms de bases admis." },
	{ "flux", "Bases et flux", "Les bases servies, le choix de la base la plus proche, les filtres et les relais." },
	{ "journaux", "Journaux", "Ce que le caster écrit sur le disque, et combien de temps c'est gardé." },
	{ "administration", "Administration", "L'accès du hub au caster : API d'administration et métriques." },
	{ "evenements", "Événements", "Les événements que le caster publie, et où il les envoie." },
	{ "modules", "Modules",
	  "Les petits programmes WebAssembly ajoutés au caster : règle d'accès et filtres RTCM. Éteints par défaut." },
};

// Sous-onglets, dans l'ordre d'affichage de chaque onglet.
static const struct {
	const char *id;
	const char *onglet;
	const char *titre;
	const char *aide;
} SOUS_ONGLETS[] = {
	{ "ecoutes", "reseau", "Écoutes et TLS", "Adresses, ports et certificats où arrivent les bases et les rovers." },
	{ "mandataires", "reseau", "Mandataires de confiance",
	  "Les mandataires (proxy) placés devant le caster, qui donnent l'adresse réelle du client." },
	{ "delais", "reseau", "Délais", "Le temps laissé à une connexion muette avant de la couper." },
	{ "limites", "reseau", "Limites", "Nombre de connexions, tailles des requêtes et retard gardé en mémoire." },
	{ "comptes", "acces", "Comptes", "Les fichiers des comptes des rovers et des bases." },
	{ "blocage", "acces", "Blocage et bannissement",
	  "La liste de blocage, et le bannissement après des mots de passe faux." },
	{ "noms_bases", "acces", "Noms des bases",
	  "La longueur des noms de bases acceptés quand source.auth laisse entrer toute base." },
	{ "sourcetable", "flux", "Sourcetable", "La liste des bases annoncée aux rovers." },
	{ "near_vbs", "flux", "Base la plus proche et VBS",
	  "Le choix de la base servie selon la position du rover, et le service de base virtuelle." },
	{ "filtres_rtcm", "flux", "Filtres RTCM", "Les messages RTCM transmis, jetés ou convertis." },
	{ "amont", "flux", "Casters amont et relais", "Les flux pris sur d'autres casters." },
	{ "fichiers", "journaux", "Fichiers et niveau", "Les fichiers de journaux et leur niveau de détail." },
	{ "conservation", "journaux", "Conservation",
	  "Durée et poids au-delà desquels journaux, historique et événements sont effacés." },
	{ "envois", "journaux", "Envoi vers syslog et Graylog", "L'envoi du journal vers un autre serveur." },
	{ "api", "administration", "API d'administration", "Comment le hub s'identifie et ce qu'il peut demander." },
	{ "metriques", "administration", "Métriques", "La page de surveillance lue par Prometheus." },
	{ "sorties", "evenements", "Sorties et identité",
	  "Le nom du caster dans ses événements et les sorties vers caster-nats et GELF." },
	{ "clickhouse", "evenements", "ClickHouse", "L'écriture des événements dans ClickHouse." },
	{ "wasm_regle", "modules", "Règle d'accès", "Le module qui peut refuser un rover de plus, et ses plafonds." },
	{ "wasm_filtres", "modules", "Filtres RTCM par base",
	  "Les modules qui laissent passer, changent ou retirent les trames d'une base." },
	{ "wasm_erreurs", "modules", "Erreurs et alertes",
	  "Quand alerter sur les erreurs des modules, et quand mettre un module de côté." },
};

// Clés rangées ailleurs que dans le sous-onglet de leur groupe. Une ligne vaut pour la clé et,
// si c'est une section, pour ses clés (« graylog » vaut pour « graylog.host »), sauf ligne plus
// précise.
static const struct {
	const char *nom;
	const char *sous_onglet;
} RANGEMENTS[] = {
	{ "trusted_http_proxy", "mandataires" },
	{ "trusted_http_ip_header", "mandataires" },
	{ "blocklist_file", "blocage" },
	{ "blocklist_drop_on_reload", "blocage" },
	{ "hub_addresses", "blocage" },
	{ "ban_failures", "blocage" },
	{ "ban_window", "blocage" },
	{ "ban_duration", "blocage" },
	{ "ban_max_duration", "blocage" },
	{ "mountpoint_name_min", "noms_bases" },
	{ "mountpoint_name_max", "noms_bases" },
	{ "max_clients", "limites" },
	{ "backlog_socket", "limites" },
	{ "backlog_evbuffer", "limites" },
	{ "http_content_length_max", "limites" },
	{ "http_header_max_size", "limites" },
	{ "sourcetable_file", "sourcetable" },
	{ "syslog", "envois" },
	{ "graylog", "envois" },
	{ "metrics", "metriques" },
	{ "clickhouse_url", "clickhouse" },
	{ "clickhouse_database", "clickhouse" },
	{ "clickhouse_table", "clickhouse" },
	{ "clickhouse_user", "clickhouse" },
	{ "clickhouse_password_file", "clickhouse" },
	{ "clickhouse_queue_max", "clickhouse" },
	{ "clickhouse_batch_max", "clickhouse" },
	{ "clickhouse_flush_ms", "clickhouse" },
	{ "clickhouse_timeout", "clickhouse" },
	{ "clickhouse_max_attempts", "clickhouse" },
	{ "wasm_rtcm_filter", "wasm_filtres" },
	{ "wasm_alert_errors", "wasm_erreurs" },
	{ "wasm_alert_window", "wasm_erreurs" },
	{ "wasm_disable_after_errors", "wasm_erreurs" },
};

// Choix recommandés (conception-secours.md § 9.1 : « pour chaque réglage, l'option que nous
// recommandons est marquée, avec sa raison en une phrase »). Seulement là où un choix est
// recommandé pour tous les exploitants (x-recommande, x-raison), ou, `pour` = "hub", pour tous les
// casters pilotés par le hub (x-recommande-hub, x-raison-hub : un lecteur qui les ignore ne voit
// aucune recommandation) ; `valeur` est écrite en JSON et vérifiée contre le genre, les bornes et
// les valeurs permises de la clé (schema_ecrire échoue sinon).
static const struct {
	const char *nom;
	const char *valeur;
	const char *raison;
	const char *pour; // nullptr : tous les exploitants ; "hub" : casters pilotés par le hub
} RECOMMANDES[] = {
	{ "log_level", "\"INFO\"", "Assez de détail pour comprendre un incident, sans remplir le disque.", nullptr },
	{ "log_retention_days", "182",
	  "Six mois : la durée décidée pour les journaux (RGPD : pas plus longtemps que nécessaire).", nullptr },
	{ "log_max_mb", "1024", "Un plafond de taille évite qu'un disque plein arrête le service.", nullptr },
	{ "history_retention_days", "182", "Six mois, comme les journaux : une seule durée à retenir.", nullptr },
	{ "history_max_mb", "1024", "Un plafond de taille évite qu'un disque plein arrête le service.", nullptr },
	{ "clickhouse_ttl_days", "182", "Six mois, comme les journaux : une seule durée à retenir.", nullptr },
	{ "clickhouse_max_mb", "1024", "Un plafond de taille évite qu'un disque plein arrête ClickHouse.", nullptr },
	{ "ban_failures", "5",
	  "Freine les essais de mots de passe sans gêner un utilisateur qui se trompe une ou deux fois.", nullptr },
	{ "admin_header_auth", "true",
	  "Permet au hub d'envoyer le mot de passe dans un en-tête plutôt que dans l'adresse, où il "
	  "finirait dans des journaux.", nullptr },
	{ "metrics", "true",
	  "Permet de surveiller le caster ; la page reste réservée au compte d'administration.", nullptr },
	// Flux brut : seulement pour une base qui n'envoie pas du RTCM 3 (ntrip.md § 7.1).
	{ "raw_mountpoints", "[]",
	  "Vide : un flux RTCM 3 découpé en trames garde les filtres, les statistiques par type et la "
	  "position de la base ; n'y mettre que les bases dont le flux n'est pas du RTCM 3.",
	  nullptr },
	// PPP-RTK (décision du propriétaire du 07/12/2026) : écarter du choix automatique tout flux
	// PPP-RTK servi par ce caster.
	{ "ppp_rtk_mountpoints", "[]",
	  "Y écrire chaque point de montage PPP-RTK de ce caster : un rover proche d'une base ne doit "
	  "jamais recevoir ce flux par le choix automatique, même si la sourcetable ne dit pas « SSR ». "
	  "Vide tant que ce caster ne sert aucun flux PPP-RTK.",
	  nullptr },
	// Décision du propriétaire du 06/12/2026 : allumé et recommandé pour les casters pilotés par
	// le hub, une fois l'adresse du hub protégée (hub_addresses, auth.md § 4.3).
	{ "blocklist_drop_on_reload", "true",
	  "Allumé, recommandé pour les casters pilotés par le hub, avec ses adresses dans hub_addresses : "
	  "une adresse bloquée perd aussitôt ses connexions ouvertes, et celles du hub ne sont jamais "
	  "coupées.",
	  "hub" },
};

// Ce que la lecture ne sait pas, clé par clé. `nom` : « clé » à la racine, « section.clé »
// dans une section. Membres rangés du plus grand au plus petit (clang-analyzer Padding).
struct reglage {
	const char *nom;
	const char *groupe;
	const char *unite;    // nullptr : sans unité
	const char *aide;     // une phrase ou deux, en français simple
	const char *motif;    // contrôle de plus qu'un texte non vide (expression POSIX étendue)
	enum application application;
	enum secret secret;
	unsigned au_moins;    // listes : nombre minimal d'éléments (la clé est alors exigée)
};

#define R(n, g, a, u, s, texte) { .nom = (n), .groupe = (g), .application = (a), .unite = (u), .secret = (s), .aide = (texte) }

static const struct reglage REGLAGES[] = {
	// Racine.
	{ .nom = "listen", .groupe = "ecoutes", .application = A_RECHARGEMENT, .au_moins = 1,
	  .aide = "Adresses et ports où le caster attend les bases et les rovers. Au moins une écoute." },
	R("proxy", "amont", A_SANS_EFFET, nullptr, S_AUCUN,
	  "Casters amont dont on importe la sourcetable et les flux (lu, pas encore servi)."),
	R("vbs", "near_vbs", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Points de montage aiguillés vers le service VBS (base virtuelle) selon la distance du rover."),
	R("syslog", "journaux", A_SANS_EFFET, nullptr, S_AUCUN, "Envoi du journal vers syslog (lu, pas encore servi)."),
	R("graylog", "journaux", A_SANS_EFFET, nullptr, S_AUCUN,
	  "Envoi du journal vers un serveur Graylog (lu, pas encore servi)."),
	R("rtcm_filter", "filtres_rtcm", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Filtres et conversions RTCM appliqués au point de montage demandé par les rovers."),
	R("raw_mountpoints", "filtres_rtcm", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Points de montage relayés en flux brut : les octets de la base partent vers les rovers tels "
	  "qu'ils arrivent, sans découpage en trames RTCM (pour un flux qui n'est pas du RTCM 3, "
	  "par exemple un flux SSR propriétaire). Vide : tout flux est découpé en trames, comme l'actuel."),
	R("ppp_rtk_mountpoints", "near_vbs", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Points de montage PPP-RTK (corrections d'état, pour les rovers loin de tout réseau) : jamais "
	  "choisis par la base la plus proche (NEAR) ni par le VBS, quel que soit le format écrit dans la "
	  "sourcetable ; un rover les reçoit seulement en les demandant par leur nom. Vide : rien de plus "
	  "n'est écarté."),
	R("trusted_http_proxy", "acces", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Mandataires de confiance (adresses ou préfixes a.b.c.d/n) : eux seuls peuvent donner "
	  "l'adresse réelle du client."),
	R("trusted_http_ip_header", "acces", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "En-tête HTTP qui porte l'adresse du client derrière un mandataire de confiance (souvent "
	  "X-Forwarded-For). Absent : aucun en-tête n'est cru."),
	R("host_auth_file", "amont", A_RECHARGEMENT, nullptr, S_CHEMIN,
	  "Fichier des identifiants pour se connecter aux casters amont."),
	R("blocklist_file", "acces", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Fichier de la liste de blocage et des quotas par préfixe IP."),
	R("blocklist_drop_on_reload", "acces", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "À chaque rechargement (signal, API, révision du hub), coupe aussitôt les connexions déjà "
	  "ouvertes d'une adresse que la liste de blocage bloque (quota 0). Éteinte : elles restent "
	  "jusqu'à leur fin, comme l'actuel ; seules les nouvelles sont refusées."),
	R("hub_addresses", "acces", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Adresses ou préfixes (a.b.c.d/n) du hub qui pilote ce caster : la liste de blocage ne leur "
	  "est pas appliquée (connexions ouvertes jamais coupées par blocklist_drop_on_reload, nouvelles "
	  "connexions acceptées), avec une ligne WARNING. Vide : aucune adresse protégée."),
	R("source_auth_file", "acces", A_RECHARGEMENT, nullptr, S_CHEMIN,
	  "Fichier des mots de passe des bases et du compte d'administration."),
	R("sourcetable_file", "ntrip", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Fichier des lignes STR des bases locales (sourcetable)."),
	R("access_log", "journaux", A_REDEMARRAGE, nullptr, S_AUCUN, "Fichier du journal des accès."),
	R("log", "journaux", A_REDEMARRAGE, nullptr, S_AUCUN, "Fichier du journal général."),
	R("log_level", "journaux", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Niveau de détail du journal général (INFO conseillé)."),
	R("log_retention_days", "conservation", A_RECHARGEMENT, "jours", S_AUCUN,
	  "Âge maximal d'une ligne de journal, en jours (un fichier par jour ; les fichiers trop vieux sont "
	  "effacés). 0 : ni rotation ni effacement."),
	R("log_max_mb", "conservation", A_RECHARGEMENT, "Mio", S_AUCUN,
	  "Taille totale maximale des journaux : au-delà, les plus anciens sont effacés. 0 : sans plafond. "
	  "Sans effet si log_retention_days vaut 0."),
	R("hysteresis_m", "near_vbs", A_RECHARGEMENT, "m", S_AUCUN,
	  "Avance minimale d'une autre base avant de changer la base servie à un rover NEAR. 0 : 500 m."),
	R("near_respect_rights", "near_vbs", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "NEAR ne choisit que parmi les bases que le rover pourrait demander par leur nom : celles de son "
	  "compte, et celles ouvertes à tous. Sans effet sans rover_auth_file."),
	R("backlog_socket", "ntrip", A_RECHARGEMENT, "octets", S_AUCUN,
	  "Tampon d'envoi du système pour chaque client (nouvelles connexions)."),
	R("backlog_evbuffer", "ntrip", A_RECHARGEMENT, "octets", S_AUCUN,
	  "Retard maximal gardé en mémoire pour un client : au-delà, il est coupé."),
	R("admin_user", "administration", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Nom de l'entrée de source.auth qui donne le compte d'administration."),
	R("virtual_api", "administration", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Allume l'état des points de montage virtuels (NEAR, VBS) pour le hub."),
	R("ntripsrv_default_read_timeout", "ntrip", A_RECHARGEMENT, "s", S_AUCUN,
	  "Délai de lecture des connexions reçues (requête, base ou rover muets). 0 : 60 s."),
	R("ntripsrv_default_write_timeout", "ntrip", A_RECHARGEMENT, "s", S_AUCUN,
	  "Temps laissé à une réponse pour partir. Absent ou 0 : 60 s."),
	R("ntripcli_default_read_timeout", "ntrip", A_RECHARGEMENT, "s", S_AUCUN,
	  "Délai de lecture des connexions sortantes (VBS). 0 : 60 s."),
	R("ntripcli_default_write_timeout", "ntrip", A_RECHARGEMENT, "s", S_AUCUN,
	  "Délai d'écriture des connexions sortantes (VBS), connexion comprise. 0 : 60 s."),
	R("source_read_timeout", "ntrip", A_RECHARGEMENT, "s", S_AUCUN,
	  "Une base muette pendant ce temps est coupée. 0 : 60 s."),
	R("idle_max_delay", "ntrip", A_RECHARGEMENT, "s", S_AUCUN,
	  "Un client à qui rien n'est envoyé pendant ce temps est coupé. 0 : 60 s."),
	R("http_content_length_max", "ntrip", A_RECHARGEMENT, "octets", S_AUCUN,
	  "Taille maximale annoncée du corps d'une requête HTTP (au-delà : refus 413)."),
	R("http_header_max_size", "ntrip", A_RECHARGEMENT, "octets", S_AUCUN,
	  "Longueur maximale d'une ligne d'en-tête HTTP ou de la ligne de requête."),
	R("rover_auth_file", "acces", A_RECHARGEMENT, nullptr, S_CHEMIN,
	  "Fichier des comptes des rovers. Absent : rovers servis sans contrôle."),
	R("ban_failures", "acces", A_RECHARGEMENT, "échecs", S_AUCUN,
	  "Identifications fausses d'une adresse avant son bannissement. 0 : bannissement éteint."),
	R("ban_window", "acces", A_RECHARGEMENT, "s", S_AUCUN, "Fenêtre où ces échecs sont comptés."),
	R("ban_duration", "acces", A_RECHARGEMENT, "s", S_AUCUN,
	  "Durée du premier bannissement, doublée à chaque nouveau ; au plus ban_max_duration."),
	R("ban_max_duration", "acces", A_RECHARGEMENT, "s", S_AUCUN, "Durée maximale d'un bannissement."),
	R("max_clients", "acces", A_RECHARGEMENT, "connexions", S_AUCUN,
	  "Nombre maximal de connexions ouvertes. 0 : d'après la limite de fichiers du système."),
	R("mountpoint_name_min", "acces", A_RECHARGEMENT, "caractères", S_AUCUN,
	  "Longueur minimale d'un nom de base admis par le joker « * » de source.auth (A-Z, 0-9)."),
	R("mountpoint_name_max", "acces", A_RECHARGEMENT, "caractères", S_AUCUN,
	  "Longueur maximale de ce nom ; au moins mountpoint_name_min."),
	R("metrics", "administration", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Allume la page des métriques Prometheus (compte d'administration)."),
	R("events_socket", "nats", A_REDEMARRAGE, nullptr, S_AUCUN,
	  "Prise Unix vers caster-nats. Absente : rien n'est envoyé à caster-nats ; les événements restent "
	  "allumés si events_gelf ou clickhouse_url est présente. Demande events_key_file et events_name."),
	R("events_key_file", "nats", A_REDEMARRAGE, nullptr, S_CHEMIN,
	  "Fichier des clés des empreintes d'événements, créé s'il manque. Exigé dès que events_socket, "
	  "events_gelf ou clickhouse_url est présente ; refusé sans aucune des trois."),
	{ .nom = "events_name", .groupe = "nats", .application = A_REDEMARRAGE, .motif = "^[a-z0-9_-]{1,32}$",
	  .aide = "Nom du caster dans les événements et les sujets NATS (a-z, 0-9, _ et -, 32 au plus). "
		  "Exigé dès que events_socket, events_gelf ou clickhouse_url est présente ; refusé sans aucune des trois." },
	R("events_totals_period", "nats", A_REDEMARRAGE, "s", S_AUCUN, "Période des totaux de rovers publiés."),
	R("admin_header_auth", "administration", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "API d'administration JSON : admet le compte d'administration dans l'en-tête Authorization "
	  "(Basic ou Bearer)."),
	R("admin_url_credentials", "administration", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "API d'administration JSON : admet les identifiants dans l'adresse ou le corps (user=…&password=…), "
	  "comme l'actuel. false demande admin_header_auth."),
	R("protobuf_api", "administration", A_REDEMARRAGE, nullptr, S_AUCUN,
	  "Allume l'API d'administration en Protobuf (POST /adm/api/pb/v1 : quarantaine, arrêt d'urgence, "
	  "révision de configuration), pour les clients de la machine même. Demande protobuf_api_state_file."),
	R("protobuf_api_state_file", "administration", A_REDEMARRAGE, nullptr, S_AUCUN,
	  "Fichier d'état des quarantaines et arrêts d'urgence de l'API Protobuf, réécrit à chaque opération. "
	  "Illisible au démarrage : le caster refuse de démarrer. Exigé avec protobuf_api, refusé sans elle."),
	R("events_gelf", "nats", A_REDEMARRAGE, nullptr, S_AUCUN,
	  "Adresse IP littérale et port (127.0.0.1:12201 ou [::1]:12201) où les événements partent aussi en "
	  "GELF sur UDP. Absente : pas de GELF. Demande events_key_file et events_name. L'adresse d'un client "
	  "n'y part jamais en clair, par deux verrous indépendants : elle est remplacée par une empreinte à "
	  "l'émission, et un événement dont le champ d'adresse n'est pas une empreinte est jeté."),
	{ .nom = "history_csv", .groupe = "journaux", .application = A_RECHARGEMENT, .motif = "^.*[^/]$",
	  .aide = "Fichier de l'historique des connexions en CSV, une ligne par session finie, un fichier par "
		  "jour. Absent : historique éteint." },
	R("history_retention_days", "conservation", A_RECHARGEMENT, "jours", S_AUCUN,
	  "Âge maximal d'une ligne de l'historique des connexions, en jours. 0 : un seul fichier, jamais "
	  "effacé par l'âge."),
	R("history_max_mb", "conservation", A_RECHARGEMENT, "Mio", S_AUCUN,
	  "Taille totale maximale de l'historique : au-delà, les plus vieux fichiers sont effacés. 0 : sans plafond."),
	R("clickhouse_url", "nats", A_REDEMARRAGE, nullptr, S_AUCUN,
	  "Adresse http://hôte[:port][/chemin] de ClickHouse où les événements sont écrits. Absente : "
	  "écriture éteinte. Demande events_key_file et events_name."),
	{ .nom = "clickhouse_database", .groupe = "nats", .application = A_REDEMARRAGE,
	  .motif = "^[A-Za-z_][A-Za-z0-9_]{0,63}$",
	  .aide = "Base ClickHouse de la table des événements. Absente : caster. Demande clickhouse_url." },
	{ .nom = "clickhouse_table", .groupe = "nats", .application = A_REDEMARRAGE,
	  .motif = "^[A-Za-z_][A-Za-z0-9_]{0,63}$",
	  .aide = "Table ClickHouse des événements. Absente : evenements. Demande clickhouse_url." },
	{ .nom = "clickhouse_user", .groupe = "nats", .application = A_REDEMARRAGE,
	  .motif = "^[A-Za-z0-9_.@-]{1,64}$",
	  .aide = "Utilisateur ClickHouse. Absent : aucun. Demande clickhouse_url." },
	R("clickhouse_password_file", "nats", A_REDEMARRAGE, nullptr, S_CHEMIN,
	  "Fichier du mot de passe ClickHouse (une ligne). Demande clickhouse_user."),
	R("clickhouse_queue_max", "nats", A_REDEMARRAGE, "événements", S_AUCUN,
	  "Événements en attente d'écriture au plus ; au-delà, les plus anciens sont jetés et comptés."),
	R("clickhouse_batch_max", "nats", A_REDEMARRAGE, "événements", S_AUCUN,
	  "Événements par envoi (INSERT) au plus."),
	R("clickhouse_flush_ms", "nats", A_REDEMARRAGE, "ms", S_AUCUN,
	  "Délai au plus avant l'envoi d'un lot incomplet."),
	R("clickhouse_timeout", "nats", A_REDEMARRAGE, "s", S_AUCUN,
	  "Délai total d'une requête vers ClickHouse ; au-delà, elle est annulée et compte pour un essai."),
	R("clickhouse_ttl_days", "conservation", A_RECHARGEMENT, "jours", S_AUCUN,
	  "Durée de vie des lignes dans ClickHouse. 0 : rien n'est effacé par l'âge."),
	R("clickhouse_max_attempts", "nats", A_REDEMARRAGE, "essais", S_AUCUN,
	  "Essais d'un même lot ; après le dernier en échec, le lot est jeté et compté."),
	R("clickhouse_max_mb", "conservation", A_RECHARGEMENT, "Mio", S_AUCUN,
	  "Taille maximale de la table ClickHouse : au-delà, les plus vieux jours sont supprimés. 0 : sans plafond."),
	R("relay", "amont", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Relais amont : un point de montage d'un autre caster servi ici sous un nom local (256 au plus)."),
	R("wasm_access_rule_file", "wasm", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Module WebAssembly (.wasm) de la règle d'accès des rovers : il peut seulement ajouter un refus (403) "
	  "à ce que le caster accorde. Absent : pas de règle. Module illisible ou en erreur : le caster garde sa "
	  "décision. Demande wasm_access_rule_sha256."),
	{ .nom = "wasm_access_rule_sha256", .groupe = "wasm", .application = A_RECHARGEMENT, .motif = "^[0-9a-fA-F]{64}$",
	  .aide = "Empreinte SHA-256 du fichier de la règle d'accès (64 chiffres hexadécimaux) : un fichier qui ne "
		  "l'a pas n'est pas chargé. Va avec wasm_access_rule_file." },
	R("wasm_access_rule_max_instructions", "wasm", A_RECHARGEMENT, "instructions", S_AUCUN,
	  "Plafond d'instructions de la règle d'accès à chaque appel ; atteint, l'appel est arrêté et le caster "
	  "garde sa décision. Provisoire, à confirmer sur Raspberry Pi."),
	R("wasm_access_rule_max_memory_pages", "wasm", A_RECHARGEMENT, "pages de 64 Kio", S_AUCUN,
	  "Mémoire de la règle d'accès au plus. Provisoire, à confirmer sur Raspberry Pi."),
	R("wasm_rtcm_filter", "wasm", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Filtres RTCM écrits en WebAssembly, un par point de montage de base (256 au plus) : ils changent ce qui "
	  "part vers les rovers, jamais ce que le caster lit de la base."),
	R("wasm_alert_errors", "wasm", A_RECHARGEMENT, "erreurs", S_AUCUN,
	  "Erreurs de modules WebAssembly (tous ensemble) qui déclenchent une alerte dans la fenêtre "
	  "wasm_alert_window."),
	R("wasm_alert_window", "wasm", A_RECHARGEMENT, "s", S_AUCUN,
	  "Fenêtre où ces erreurs sont comptées."),
	R("wasm_disable_after_errors", "wasm", A_RECHARGEMENT, "erreurs", S_AUCUN,
	  "Erreurs de suite d'un même module (sans un appel réussi entre elles) qui le mettent de côté jusqu'au "
	  "prochain rechargement : le caster décide alors seul (règle) ou envoie les trames d'origine (filtre), "
	  "avec un événement et l'alerte wasm_mis_de_cote. 0 : jamais."),

	// listen
	R("listen.ip", "ecoutes", A_RECHARGEMENT, nullptr, S_AUCUN, "Adresse d'écoute ; 0.0.0.0 ou :: pour toutes."),
	R("listen.port", "ecoutes", A_RECHARGEMENT, nullptr, S_AUCUN, "Port d'écoute."),
	R("listen.tls", "ecoutes", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Écoute en TLS (NTRIP 1 et 2, administration). Non admis avec proxy_protocol."),
	R("listen.tls_full_certificate_chain", "ecoutes", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Chaîne de certificats (PEM), exigée avec tls ; relue au rechargement sans couper les connexions."),
	R("listen.tls_private_key", "ecoutes", A_RECHARGEMENT, nullptr, S_CHEMIN,
	  "Clé privée (PEM, au propriétaire seul), exigée avec tls ; relue au rechargement."),
	{ .nom = "listen.tls_min_version", .groupe = "ecoutes", .application = A_RECHARGEMENT, .motif = "^1\\.[23]$",
	  .aide = "Version TLS minimale : 1.2 ou 1.3. Absente : 1.2. TLS 1.0 et 1.1 sont fermés par deux verrous "
		  "indépendants : cette version minimale, et la liste fixe des suites TLS 1.2, dont aucune ne sert en TLS 1.0 ou 1.1." },
	R("listen.no_adm", "ecoutes", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "N'offre pas l'administration (/adm/) sur cette écoute."),
	R("listen.proxy_protocol", "ecoutes", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Chaque connexion commence par une ligne PROXY v1 venue d'un mandataire de confiance."),
	R("listen.queue_size", "ecoutes", A_REDEMARRAGE, "connexions", S_AUCUN,
	  "File d'attente des connexions ; une écoute gardée au rechargement garde sa file."),

	// proxy
	R("proxy.host", "amont", A_SANS_EFFET, nullptr, S_AUCUN, "Nom ou adresse du caster amont."),
	R("proxy.port", "amont", A_SANS_EFFET, nullptr, S_AUCUN, "Port du caster amont."),
	R("proxy.table_refresh_delay", "amont", A_SANS_EFFET, "s", S_AUCUN,
	  "Période de relecture de la sourcetable amont."),
	R("proxy.filter_file", "amont", A_SANS_EFFET, nullptr, S_CHEMIN,
	  "Fichier de filtre de la sourcetable importée, avec identifiants (sourcetable-filter.json)."),

	// vbs
	R("vbs.host", "near_vbs", A_RECHARGEMENT, nullptr, S_AUCUN, "Nom ou adresse du caster VBS."),
	R("vbs.port", "near_vbs", A_RECHARGEMENT, nullptr, S_AUCUN, "Port du caster VBS."),
	R("vbs.vbs_min_km", "near_vbs", A_RECHARGEMENT, "km", S_AUCUN,
	  "En deçà de cette distance, la base vivante la plus proche est servie."),
	R("vbs.vbs_max_km", "near_vbs", A_RECHARGEMENT, "km", S_AUCUN,
	  "Au-delà de cette distance, la base la plus proche est servie ; au moins vbs_min_km."),
	R("vbs.hysteresis_m", "near_vbs", A_RECHARGEMENT, "m", S_AUCUN,
	  "Marge ajoutée de chaque côté de la fenêtre avant de quitter le VBS."),
	R("vbs.vbs_mountpoint", "near_vbs", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Point de montage virtuel aiguillé vers le VBS (un seul élément par point de montage)."),
	R("vbs.retry_delay", "near_vbs", A_RECHARGEMENT, "s", S_AUCUN,
	  "Après la perte du VBS, temps passé sur la base la plus proche avant un nouvel essai du VBS."),

	// syslog
	R("syslog.facility", "journaux", A_SANS_EFFET, nullptr, S_AUCUN, "Facilité syslog."),
	R("syslog.log_level", "journaux", A_SANS_EFFET, nullptr, S_AUCUN, "Niveau envoyé à syslog."),

	// graylog
	R("graylog.host", "journaux", A_SANS_EFFET, nullptr, S_AUCUN, "Nom ou adresse du serveur Graylog."),
	R("graylog.port", "journaux", A_SANS_EFFET, nullptr, S_AUCUN, "Port du serveur Graylog."),
	R("graylog.uri", "journaux", A_SANS_EFFET, nullptr, S_AUCUN, "Chemin de l'entrée GELF HTTP (par exemple /gelf)."),
	R("graylog.tls", "journaux", A_SANS_EFFET, nullptr, S_AUCUN, "Envoi en HTTPS."),
	R("graylog.log_level", "journaux", A_SANS_EFFET, nullptr, S_AUCUN, "Niveau envoyé à Graylog."),
	R("graylog.retry_delay", "journaux", A_SANS_EFFET, "s", S_AUCUN,
	  "Attente avant de se reconnecter après une perte de connexion."),
	R("graylog.queue_max_size", "journaux", A_SANS_EFFET, "octets", S_AUCUN,
	  "Taille maximale de la file en mémoire ; au-delà, vidage dans drainfile."),
	R("graylog.drainfile", "journaux", A_SANS_EFFET, nullptr, S_AUCUN,
	  "Modèle du nom du fichier de vidage (motifs strftime admis)."),
	R("graylog.bulk_max_size", "journaux", A_SANS_EFFET, "octets", S_AUCUN,
	  "Taille maximale d'un envoi groupé. 0 : pas d'envoi groupé."),
	R("graylog.authorization", "journaux", A_SANS_EFFET, nullptr, S_VALEUR,
	  "Valeur de l'en-tête Authorization envoyé à Graylog."),

	// rtcm_filter
	R("rtcm_filter.apply", "filtres_rtcm", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Point de montage demandé par les rovers filtrés (par exemple NEAR4) ; un filtre par point de montage."),
	R("rtcm_filter.pass", "filtres_rtcm", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Types RTCM transmis tels quels (« 1005,1006 » ou [1005, 1006]) ; les autres sont jetés "
	  "s'ils ne sont pas convertis."),
	R("rtcm_filter.convert", "filtres_rtcm", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Conversions de types RTCM ; pour un type, la première qui le cite s'applique."),
	R("rtcm_filter.convert.types", "filtres_rtcm", A_RECHARGEMENT, nullptr, S_AUCUN, "Types RTCM à convertir."),
	R("rtcm_filter.convert.conversion", "filtres_rtcm", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Conversion de MSM7 vers MSM4 (msm7_3 donne aussi du MSM4)."),

	// relay
	R("relay.host", "amont", A_RECHARGEMENT, nullptr, S_AUCUN, "Nom ou adresse du caster amont."),
	R("relay.port", "amont", A_RECHARGEMENT, nullptr, S_AUCUN, "Port du caster amont."),
	R("relay.mountpoint", "amont", A_RECHARGEMENT, nullptr, S_AUCUN, "Point de montage demandé au caster amont."),
	R("relay.local_mountpoint", "amont", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Nom sous lequel ce caster sert le flux, comme une base."),
	R("relay.credentials_file", "amont", A_RECHARGEMENT, nullptr, S_CHEMIN,
	  "Fichier des identifiants (une ligne utilisateur:mot de passe, 0600). Absent : sans identifiants."),
	R("relay.ntrip_version", "amont", A_RECHARGEMENT, nullptr, S_AUCUN, "Version NTRIP de la requête : 1 ou 2."),
	R("relay.gga_latitude", "amont", A_RECHARGEMENT, "degrés", S_AUCUN,
	  "Latitude de la GGA envoyée à l'amont. Absente avec gga_longitude : aucune GGA."),
	R("relay.gga_longitude", "amont", A_RECHARGEMENT, "degrés", S_AUCUN,
	  "Longitude de la GGA envoyée à l'amont ; va avec gga_latitude."),
	R("relay.gga_altitude", "amont", A_RECHARGEMENT, "m", S_AUCUN, "Altitude de la GGA envoyée à l'amont."),
	R("relay.gga_period", "amont", A_RECHARGEMENT, "s", S_AUCUN,
	  "Une GGA à la connexion, puis une à chaque période."),
	R("relay.retry_delay_min", "amont", A_RECHARGEMENT, "s", S_AUCUN,
	  "Attente avant un nouvel essai après le premier échec, doublée à chaque échec de suite."),
	R("relay.retry_delay_max", "amont", A_RECHARGEMENT, "s", S_AUCUN,
	  "Plafond de cette attente ; au moins retry_delay_min."),
	R("relay.silence_timeout", "amont", A_RECHARGEMENT, "s", S_AUCUN,
	  "Un amont muet pendant ce temps est coupé, puis un nouvel essai est fait."),

	// wasm_rtcm_filter
	R("wasm_rtcm_filter.file", "wasm", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Module WebAssembly (.wasm) du filtre. Illisible au rechargement : le filtre précédent est gardé."),
	{ .nom = "wasm_rtcm_filter.sha256", .groupe = "wasm", .application = A_RECHARGEMENT, .motif = "^[0-9a-fA-F]{64}$",
	  .aide = "Empreinte SHA-256 du fichier du filtre (64 chiffres hexadécimaux) : un fichier qui ne l'a pas "
		  "n'est pas chargé." },
	R("wasm_rtcm_filter.apply", "wasm", A_RECHARGEMENT, nullptr, S_AUCUN,
	  "Point de montage de la base dont les trames passent par ce filtre (un filtre par point de montage)."),
	R("wasm_rtcm_filter.max_instructions", "wasm", A_RECHARGEMENT, "instructions", S_AUCUN,
	  "Plafond d'instructions du filtre pour chaque trame ; atteint, la trame part sans changement. Provisoire."),
	R("wasm_rtcm_filter.max_memory_pages", "wasm", A_RECHARGEMENT, "pages de 64 Kio", S_AUCUN,
	  "Mémoire du filtre au plus. Provisoire, à confirmer sur Raspberry Pi."),
};

#undef R

// Textes dont l'absence n'a pas encore de sens fixé par ce caster (« non fixé » du contrat) :
// marqués x-non-fixe comme les entiers à CONFIG_NON_FIXE. Une clé d'ici qui a un défaut dans
// config.c est une erreur (schema_ecrire la refuse).
static const char *const TEXTES_NON_FIXES[] = {
	"access_log", "log", "graylog.uri", "graylog.drainfile", "graylog.authorization",
};

// Règles qui lient plusieurs clés (verifier_racine et les fonctions verifier_* de config.c) ;
// le back-office les montre, `caster -c FICHIER --check` reste juge (contrat, § Schéma).
static const struct {
	const char *cles[5];
	const char *regle;
} REGLES[] = {
	{ { "ban_duration", "ban_max_duration" }, "ban_duration ne dépasse pas ban_max_duration." },
	{ { "mountpoint_name_min", "mountpoint_name_max" }, "mountpoint_name_min ne dépasse pas mountpoint_name_max." },
	{ { "events_socket", "events_gelf", "clickhouse_url", "events_key_file", "events_name" },
	  "events_socket, events_gelf et clickhouse_url demandent chacune events_key_file et events_name ; "
	  "events_key_file et events_name demandent au moins une de ces trois sorties, seule ou avec les autres "
	  "(les trois se combinent)." },
	{ { "clickhouse_url", "clickhouse_database", "clickhouse_table", "clickhouse_user", "clickhouse_password_file" },
	  "clickhouse_database, clickhouse_table, clickhouse_user et clickhouse_password_file demandent clickhouse_url." },
	{ { "clickhouse_user", "clickhouse_password_file" }, "clickhouse_password_file demande clickhouse_user." },
	{ { "admin_header_auth", "admin_url_credentials" },
	  "admin_url_credentials à false demande admin_header_auth à true." },
	{ { "blocklist_drop_on_reload", "hub_addresses", "protobuf_api" },
	  "Sur un caster piloté par le hub (protobuf_api à true), blocklist_drop_on_reload à true va avec "
	  "hub_addresses (les "
	  "adresses du hub) : sans elle, la connexion du hub peut être coupée ; admis, avec une ligne "
	  "WARNING au démarrage et à chaque rechargement." },
	{ { "raw_mountpoints", "rtcm_filter", "wasm_rtcm_filter" },
	  "Un point de montage de raw_mountpoints ne peut pas être l'apply d'un rtcm_filter ni d'un "
	  "wasm_rtcm_filter (un flux brut n'a pas de trames RTCM)." },
	{ { "ppp_rtk_mountpoints", "vbs" },
	  "Un point de montage de ppp_rtk_mountpoints ne peut pas être un vbs_mountpoint (point de "
	  "montage virtuel)." },
	{ { "protobuf_api", "protobuf_api_state_file" },
	  "protobuf_api à true demande protobuf_api_state_file (chemin non vide), refusée sans elle." },
	{ { "listen.tls", "listen.proxy_protocol" }, "tls et proxy_protocol ne vont pas ensemble sur une écoute." },
	{ { "relay.gga_latitude", "relay.gga_longitude" }, "gga_latitude et gga_longitude vont ensemble." },
	{ { "relay.retry_delay_min", "relay.retry_delay_max" }, "retry_delay_min ne dépasse pas retry_delay_max." },
	{ { "relay.host", "relay.port" }, "Un relais vers une écoute de ce caster est refusé (boucle)." },
	{ { "listen" }, "Pas deux écoutes sur la même adresse et le même port." },
	{ { "listen.tls", "listen.tls_full_certificate_chain", "listen.tls_private_key" },
	  "Avec tls, la chaîne de certificats et la clé privée sont exigées." },
	{ { "vbs.vbs_min_km", "vbs.vbs_max_km" }, "vbs_min_km ne dépasse pas vbs_max_km." },
	{ { "vbs.vbs_mountpoint" }, "Pas deux éléments vbs sur le même point de montage." },
	{ { "rtcm_filter.apply" }, "Pas deux éléments rtcm_filter sur le même point de montage." },
	{ { "wasm_access_rule_file", "wasm_access_rule_sha256" },
	  "wasm_access_rule_file et wasm_access_rule_sha256 vont ensemble." },
	{ { "wasm_rtcm_filter.apply" }, "Pas deux éléments wasm_rtcm_filter sur le même point de montage." },
};

enum { SECTIONS_MAX = 16 };

// Objet JSON des propriétés de chaque section (racine comprise), pour y ranger ses clés.
struct section_json {
	const char *nom;
	json_t *objet;     // l'objet qui porte « properties » et « required » (non possédé)
	json_t *proprietes;
	json_t *exigees;
};

struct ecriture {
	struct section_json sections[SECTIONS_MAX];
	size_t nb_sections;
	struct erreur *err;
	bool sous_onglets_vus[NB(SOUS_ONGLETS)];
	bool recommandes_vus[NB(RECOMMANDES)];
};

// Pose un membre ; la valeur est libérée par jansson en cas d'échec (nullptr compris).
[[nodiscard]] static bool poser(json_t *objet, const char *cle, json_t *valeur)
{
	return json_object_set_new(objet, cle, valeur) == 0;
}

[[nodiscard]] static bool ajouter(json_t *tableau, json_t *valeur)
{
	return json_array_append_new(tableau, valeur) == 0;
}

[[nodiscard]] static const struct reglage *trouver_reglage(const char *nom, size_t *indice)
{
	for (size_t k = 0; k < NB(REGLAGES); k++) {
		if (strcmp(REGLAGES[k].nom, nom) == 0) {
			*indice = k;
			return &REGLAGES[k];
		}
	}
	return nullptr;
}

[[nodiscard]] static bool groupe_connu(const char *id)
{
	for (size_t k = 0; k < NB(GROUPES); k++) {
		if (strcmp(GROUPES[k].id, id) == 0) {
			return true;
		}
	}
	return false;
}

// Sous-onglet d'une clé : sa ligne de RANGEMENTS, sinon celle de la section qui la contient
// (de la plus proche à la plus large), sinon le sous-onglet de son groupe.
[[nodiscard]] static const char *sous_onglet_de(const char *nom, const char *groupe)
{
	char prefixe[NOM_MAX];
	(void)snprintf(prefixe, sizeof prefixe, "%s", nom);
	for (;;) {
		for (size_t k = 0; k < NB(RANGEMENTS); k++) {
			if (strcmp(RANGEMENTS[k].nom, prefixe) == 0) {
				return RANGEMENTS[k].sous_onglet;
			}
		}
		char *point = strrchr(prefixe, '.');
		if (point == nullptr) {
			break;
		}
		*point = '\0';
	}
	for (size_t k = 0; k < NB(GROUPES); k++) {
		if (strcmp(GROUPES[k].id, groupe) == 0) {
			return GROUPES[k].sous_onglet;
		}
	}
	return nullptr;
}

// Onglet d'un sous-onglet ; nullptr : sous-onglet inconnu.
[[nodiscard]] static const char *onglet_de(const char *sous_onglet, size_t *indice)
{
	for (size_t k = 0; sous_onglet != nullptr && k < NB(SOUS_ONGLETS); k++) {
		if (strcmp(SOUS_ONGLETS[k].id, sous_onglet) == 0) {
			*indice = k;
			return SOUS_ONGLETS[k].onglet;
		}
	}
	return nullptr;
}

// Valeur recommandée d'une clé, vérifiée comme la lecture la vérifierait (genre, bornes, valeurs
// permises) ; nullptr si elle ne convient pas. Parmi les listes, seule une liste de points de
// montage peut avoir une valeur recommandée.
[[nodiscard]] static json_t *valeur_recommandee(const struct config_cle *c, const char *texte)
{
	json_t *v = json_loads(texte, JSON_DECODE_ANY, nullptr);
	bool ok = v != nullptr;
	switch (c->genre) {
	case CONFIG_GENRE_ENTIER:
	case CONFIG_GENRE_PORT:
		ok = ok && json_is_integer(v) && json_integer_value(v) >= (json_int_t)c->min &&
		     json_integer_value(v) <= (json_int_t)c->max;
		break;
	case CONFIG_GENRE_REEL:
		ok = ok && json_is_number(v) && json_number_value(v) >= (double)c->min &&
		     json_number_value(v) <= (double)c->max;
		break;
	case CONFIG_GENRE_BOOLEEN:
		ok = ok && json_is_boolean(v);
		break;
	case CONFIG_GENRE_MOUNTPOINTS: {
		ok = ok && json_is_array(v);
		for (size_t k = 0; ok && k < json_array_size(v); k++) {
			json_t *e = json_array_get(v, k);
			ok = json_is_string(e) && nom_de_montage(json_string_value(e));
		}
		break;
	}
	case CONFIG_GENRE_TYPES_RTCM:
	case CONFIG_GENRE_SECTIONS:
	case CONFIG_GENRE_ADRESSES:
	case CONFIG_GENRE_INCONNU:
		ok = false;
		break;
	default: {
		ok = ok && json_is_string(v) && json_string_value(v)[0] != '\0';
		size_t nb;
		bool casse_libre;
		const char *const *valeurs = config_valeurs_permises(c->genre, &nb, &casse_libre);
		if (ok && valeurs != nullptr) {
			bool permise = false;
			for (size_t k = 0; k < nb; k++) {
				permise = permise || strcmp(valeurs[k], json_string_value(v)) == 0;
			}
			ok = permise;
		}
		break;
	}
	}
	if (!ok) {
		json_decref(v);
		return nullptr;
	}
	return v;
}

[[nodiscard]] static struct section_json *section_de(struct ecriture *e, const char *nom)
{
	for (size_t k = 0; k < e->nb_sections; k++) {
		if (strcmp(e->sections[k].nom, nom) == 0) {
			return &e->sections[k];
		}
	}
	return nullptr;
}

// Prépare un objet « type: object » qui recevra les clés d'une section.
[[nodiscard]] static bool ouvrir_section(struct ecriture *e, const char *nom, json_t *objet)
{
	if (e->nb_sections >= SECTIONS_MAX) {
		erreur_fixer(e->err, 0, "schéma : trop de sections");
		return false;
	}
	json_t *proprietes = json_object();
	json_t *exigees = json_array();
	bool ok = poser(objet, "type", json_string("object"));
	ok = poser(objet, "additionalProperties", json_true()) && ok;
	// Garder des références : les objets restent vivants dans l'arbre, posés tout de suite.
	ok = ok && proprietes != nullptr && exigees != nullptr;
	if (!ok) {
		json_decref(proprietes);
		json_decref(exigees);
		erreur_fixer(e->err, 0, "schéma : mémoire épuisée");
		return false;
	}
	e->sections[e->nb_sections++] = (struct section_json){
		.nom = nom, .objet = objet, .proprietes = proprietes, .exigees = exigees
	};
	return true;
}

// Range « required » puis « properties » à la fin de chaque section (ordre fixe de la sortie).
[[nodiscard]] static bool fermer_sections(struct ecriture *e)
{
	bool ok = true;
	for (size_t k = 0; k < e->nb_sections; k++) {
		struct section_json *s = &e->sections[k];
		if (json_array_size(s->exigees) > 0) {
			ok = poser(s->objet, "required", s->exigees) && ok;
		} else {
			json_decref(s->exigees);
		}
		ok = poser(s->objet, "properties", s->proprietes) && ok;
		s->exigees = nullptr;
		s->proprietes = nullptr;
	}
	e->nb_sections = 0;
	return ok;
}

static void abandonner_sections(struct ecriture *e)
{
	for (size_t k = 0; k < e->nb_sections; k++) {
		json_decref(e->sections[k].exigees);
		json_decref(e->sections[k].proprietes);
	}
	e->nb_sections = 0;
}

[[nodiscard]] static const char *type_json(enum config_genre genre)
{
	switch (genre) {
	case CONFIG_GENRE_ENTIER:
	case CONFIG_GENRE_PORT:
		return "integer";
	case CONFIG_GENRE_REEL:
		return "number";
	case CONFIG_GENRE_BOOLEEN:
		return "boolean";
	case CONFIG_GENRE_TYPES_RTCM:
	case CONFIG_GENRE_SECTIONS:
	case CONFIG_GENRE_ADRESSES:
	case CONFIG_GENRE_MOUNTPOINTS:
		return "array";
	case CONFIG_GENRE_INCONNU:
		return nullptr;
	default:
		return "string";
	}
}

// Contrôles d'un texte, selon son genre (mêmes règles que config.c : tests/test_schema.c les
// compare à la lecture, caractère par caractère).
[[nodiscard]] static bool poser_texte(json_t *o, const struct config_cle *c, const struct reglage *r)
{
	bool ok = poser(o, "minLength", json_integer(1));
	const char *motif = r->motif;
	json_int_t longueur = 0;
	switch (c->genre) {
	case CONFIG_GENRE_HOTE:
		motif = "^[A-Za-z0-9._:-]+$";
		longueur = 253;
		break;
	case CONFIG_GENRE_MOUNTPOINT:
		motif = MOTIF_MONTAGE;
		longueur = MONTAGE_MAX;
		break;
	case CONFIG_GENRE_ENTETE_HTTP:
		motif = "^[A-Za-z0-9!#$%&'*+.^_`|~-]+$";
		longueur = 64;
		break;
	case CONFIG_GENRE_UTILISATEUR:
		motif = "^[^:]+$";
		break;
	case CONFIG_GENRE_IP:
		ok = poser(o, "x-format", json_string("adresse-ip")) && ok;
		break;
	default:
		break;
	}
	if (longueur > 0) {
		ok = poser(o, "maxLength", json_integer(longueur)) && ok;
	}
	if (motif != nullptr) {
		ok = poser(o, "pattern", json_string(motif)) && ok;
	}
	size_t nb;
	bool casse_libre;
	const char *const *valeurs = config_valeurs_permises(c->genre, &nb, &casse_libre);
	if (valeurs != nullptr) {
		json_t *liste = json_array();
		ok = liste != nullptr && ok;
		for (size_t k = 0; liste != nullptr && k < nb; k++) {
			ok = ajouter(liste, json_string(valeurs[k])) && ok;
		}
		ok = poser(o, "enum", liste) && ok;
		// La lecture accepte aussi « info », « Daemon »… : dit ici, l'enum garde la forme écrite.
		ok = poser(o, "x-casse-libre", json_boolean(casse_libre)) && ok;
	}
	return ok;
}

[[nodiscard]] static bool non_fixe(const char *nom)
{
	for (size_t k = 0; k < NB(TEXTES_NON_FIXES); k++) {
		if (strcmp(TEXTES_NON_FIXES[k], nom) == 0) {
			return true;
		}
	}
	return false;
}

// Propriété d'une clé : type et contrôles, défaut, puis annotations.
[[nodiscard]] static json_t *propriete(struct ecriture *e, const struct config_cle *c, const struct reglage *r,
				       const char *nom)
{
	json_t *o = json_object();
	if (o == nullptr) {
		return nullptr;
	}
	bool ok;
	if (c->genre == CONFIG_GENRE_TYPES_RTCM) {
		// Liste YAML ([1005, 1006]) ou texte à virgules (« 1005,1006 ») : les deux sont lus.
		json_t *types = json_array();
		ok = types != nullptr && ajouter(types, json_string("array"));
		ok = types != nullptr && ajouter(types, json_string("string")) && ok;
		ok = poser(o, "type", types) && ok;
	} else {
		ok = poser(o, "type", json_string(type_json(c->genre)));
	}
	switch (c->genre) {
	case CONFIG_GENRE_ENTIER:
	case CONFIG_GENRE_PORT:
	case CONFIG_GENRE_REEL:
		ok = poser(o, "minimum", json_integer((json_int_t)c->min)) && ok;
		ok = poser(o, "maximum", json_integer((json_int_t)c->max)) && ok;
		break;
	case CONFIG_GENRE_BOOLEEN:
		break;
	case CONFIG_GENRE_TYPES_RTCM: {
		json_t *items = json_object();
		ok = items != nullptr && poser(items, "type", json_string("integer")) && ok;
		ok = items != nullptr && poser(items, "minimum", json_integer(1)) && ok;
		ok = items != nullptr && poser(items, "maximum", json_integer(4095)) && ok;
		ok = poser(o, "items", items) && ok;
		if (c->obligatoire) {
			ok = poser(o, "minItems", json_integer(1)) && ok;
		}
		// Forme texte : nombres séparés par des virgules, blancs admis autour (chacun de 1 à
		// 4095, borne vérifiée par la lecture). Motif volontairement plus strict que la lecture,
		// qui admet aussi un signe ou des zéros en tête (« +1005 », « 01005 ») : ce que le
		// back-office écrit selon ce motif est toujours lu.
		ok = poser(o, "pattern", json_string("^[ \t]*[0-9]{1,4}[ \t]*(,[ \t]*[0-9]{1,4}[ \t]*)*$")) && ok;
		ok = poser(o, "x-forme-texte", json_string("types séparés par des virgules, par exemple « 1005,1006 »")) &&
		     ok;
		break;
	}
	case CONFIG_GENRE_ADRESSES: {
		json_t *items = json_object();
		ok = items != nullptr && poser(items, "type", json_string("string")) && ok;
		ok = items != nullptr && poser(items, "x-format", json_string("adresse-ip-ou-prefixe")) && ok;
		ok = poser(o, "items", items) && ok;
		break;
	}
	case CONFIG_GENRE_MOUNTPOINTS: {
		json_t *items = json_object();
		ok = items != nullptr && poser(items, "type", json_string("string")) && ok;
		ok = items != nullptr && poser(items, "minLength", json_integer(1)) && ok;
		ok = items != nullptr && poser(items, "maxLength", json_integer(MONTAGE_MAX)) && ok;
		ok = items != nullptr && poser(items, "pattern", json_string(MOTIF_MONTAGE)) && ok;
		ok = poser(o, "items", items) && ok;
		ok = poser(o, "uniqueItems", json_true()) && ok;
		break;
	}
	case CONFIG_GENRE_SECTIONS: {
		json_t *items = json_object();
		ok = poser(o, "items", items) && ok;
		ok = ok && ouvrir_section(e, c->sous_section, items);
		if (r->au_moins > 0) {
			ok = poser(o, "minItems", json_integer(r->au_moins)) && ok;
		}
		break;
	}
	case CONFIG_GENRE_INCONNU:
		ok = false;
		break;
	default:
		ok = poser_texte(o, c, r) && ok;
		break;
	}
	if (c->a_defaut) {
		json_t *d;
		switch (c->genre) {
		case CONFIG_GENRE_ENTIER:
		case CONFIG_GENRE_PORT:
			d = json_integer((json_int_t)c->defaut_entier);
			break;
		case CONFIG_GENRE_REEL:
			d = json_real(c->defaut_reel);
			break;
		case CONFIG_GENRE_BOOLEEN:
			d = json_boolean(c->defaut_booleen);
			break;
		default:
			d = json_string(c->defaut_texte);
			break;
		}
		ok = poser(o, "default", d) && ok;
	} else if (!c->obligatoire && r->au_moins == 0 &&
		   (c->genre == CONFIG_GENRE_TYPES_RTCM || c->genre == CONFIG_GENRE_SECTIONS ||
		    c->genre == CONFIG_GENRE_ADRESSES || c->genre == CONFIG_GENRE_MOUNTPOINTS)) {
		ok = poser(o, "default", json_array()) && ok;
	}
	ok = poser(o, "description", json_string(r->aide)) && ok;
	ok = poser(o, "x-groupe", json_string(r->groupe)) && ok;
	size_t rang = 0;
	const char *sous_onglet = sous_onglet_de(nom, r->groupe);
	const char *onglet = onglet_de(sous_onglet, &rang);
	if (onglet == nullptr) {
		erreur_fixer(e->err, 0, "schéma : clé « %s » : sous-onglet inconnu (GROUPES ou RANGEMENTS)", nom);
		json_decref(o);
		return nullptr;
	}
	e->sous_onglets_vus[rang] = true;
	ok = poser(o, "x-onglet", json_string(onglet)) && ok;
	ok = poser(o, "x-sous-onglet", json_string(sous_onglet)) && ok;
	for (size_t k = 0; k < NB(RECOMMANDES); k++) {
		if (strcmp(RECOMMANDES[k].nom, nom) != 0) {
			continue;
		}
		json_t *v = valeur_recommandee(c, RECOMMANDES[k].valeur);
		if (v == nullptr || e->recommandes_vus[k] || RECOMMANDES[k].raison[0] == '\0') {
			erreur_fixer(e->err, 0,
				     "schéma : clé « %s » : valeur recommandée refusée par ses propres contrôles, "
				     "donnée deux fois, ou sans raison",
				     nom);
			json_decref(v);
			json_decref(o);
			return nullptr;
		}
		e->recommandes_vus[k] = true;
		bool hub = RECOMMANDES[k].pour != nullptr;
		ok = poser(o, hub ? "x-recommande-hub" : "x-recommande", v) && ok;
		ok = poser(o, hub ? "x-raison-hub" : "x-raison", json_string(RECOMMANDES[k].raison)) && ok;
	}
	ok = poser(o, "x-application", json_string(NOMS_APPLICATION[r->application])) && ok;
	if (r->unite != nullptr) {
		ok = poser(o, "x-unite", json_string(r->unite)) && ok;
	}
	if (r->secret != S_AUCUN) {
		ok = poser(o, "x-secret", json_string(NOMS_SECRET[r->secret])) && ok;
		if (r->secret == S_VALEUR) {
			ok = poser(o, "writeOnly", json_true()) && ok;
		}
	}
	if (c->non_fixe || non_fixe(nom)) {
		ok = poser(o, "x-non-fixe", json_true()) && ok;
	}
	if (!ok) {
		erreur_fixer(e->err, 0, "schéma : clé « %s » : écriture impossible (mémoire, ou genre non décrit)", nom);
		json_decref(o);
		return nullptr;
	}
	return o;
}

// Range chaque clé décrite par config.c dans sa section, avec ce que REGLAGES dit d'elle.
[[nodiscard]] static bool ranger_cles(struct ecriture *e, bool *utilises)
{
	struct config_cle c;
	for (size_t i = 0; config_decrire_cle(i, &c); i++) {
		char nom[NOM_MAX];
		if (c.section[0] == '\0') {
			(void)snprintf(nom, sizeof nom, "%s", c.cle);
		} else {
			(void)snprintf(nom, sizeof nom, "%s.%s", c.section, c.cle);
		}
		size_t k;
		const struct reglage *r = trouver_reglage(nom, &k);
		if (r == nullptr) {
			erreur_fixer(e->err, 0,
				     "schéma : clé « %s » lue par src/config/config.c mais absente de la table "
				     "REGLAGES de src/config/schema.c",
				     nom);
			return false;
		}
		utilises[k] = true;
		if (!groupe_connu(r->groupe)) {
			erreur_fixer(e->err, 0, "schéma : clé « %s » : groupe inconnu", nom);
			return false;
		}
		if (r->aide == nullptr || r->aide[0] == '\0') {
			erreur_fixer(e->err, 0, "schéma : clé « %s » : aide absente", nom);
			return false;
		}
		if (non_fixe(nom) && (c.a_defaut || c.genre != CONFIG_GENRE_TEXTE)) {
			erreur_fixer(e->err, 0, "schéma : « %s » marquée non fixée mais elle a un défaut ou n'est pas un texte",
				     nom);
			return false;
		}
		struct section_json *s = section_de(e, c.section);
		if (s == nullptr) {
			erreur_fixer(e->err, 0, "schéma : clé « %s » : section non annoncée", nom);
			return false;
		}
		json_t *p = propriete(e, &c, r, nom);
		if (p == nullptr || !poser(s->proprietes, c.cle, p)) {
			if (p != nullptr) {
				erreur_fixer(e->err, 0, "schéma : mémoire épuisée");
			}
			return false;
		}
		if ((c.obligatoire || r->au_moins > 0) && !ajouter(s->exigees, json_string(c.cle))) {
			erreur_fixer(e->err, 0, "schéma : mémoire épuisée");
			return false;
		}
	}
	for (size_t k = 0; k < NB(REGLAGES); k++) {
		if (!utilises[k]) {
			erreur_fixer(e->err, 0,
				     "schéma : « %s » décrite dans src/config/schema.c mais inconnue de la lecture "
				     "(src/config/config.c)",
				     REGLAGES[k].nom);
			return false;
		}
	}
	for (size_t k = 0; k < NB(SOUS_ONGLETS); k++) {
		if (!e->sous_onglets_vus[k]) {
			erreur_fixer(e->err, 0, "schéma : sous-onglet « %s » sans aucune clé", SOUS_ONGLETS[k].id);
			return false;
		}
	}
	for (size_t k = 0; k < NB(RECOMMANDES); k++) {
		if (!e->recommandes_vus[k]) {
			erreur_fixer(e->err, 0, "schéma : valeur recommandée pour « %s », clé inconnue",
				     RECOMMANDES[k].nom);
			return false;
		}
	}
	return true;
}

[[nodiscard]] static bool annexes(json_t *racine)
{
	json_t *groupes = json_array();
	bool ok = groupes != nullptr;
	for (size_t k = 0; groupes != nullptr && k < NB(GROUPES); k++) {
		json_t *g = json_object();
		ok = g != nullptr && poser(g, "id", json_string(GROUPES[k].id)) && ok;
		ok = g != nullptr && poser(g, "titre", json_string(GROUPES[k].titre)) && ok;
		ok = ajouter(groupes, g) && ok;
	}
	ok = poser(racine, "x-groupes", groupes) && ok;
	json_t *onglets = json_array();
	ok = onglets != nullptr && ok;
	for (size_t k = 0; onglets != nullptr && k < NB(ONGLETS); k++) {
		json_t *o = json_object();
		json_t *sous = json_array();
		ok = o != nullptr && poser(o, "id", json_string(ONGLETS[k].id)) && ok;
		ok = o != nullptr && poser(o, "titre", json_string(ONGLETS[k].titre)) && ok;
		ok = o != nullptr && poser(o, "description", json_string(ONGLETS[k].aide)) && ok;
		for (size_t j = 0; sous != nullptr && j < NB(SOUS_ONGLETS); j++) {
			if (strcmp(SOUS_ONGLETS[j].onglet, ONGLETS[k].id) != 0) {
				continue;
			}
			json_t *so = json_object();
			ok = so != nullptr && poser(so, "id", json_string(SOUS_ONGLETS[j].id)) && ok;
			ok = so != nullptr && poser(so, "titre", json_string(SOUS_ONGLETS[j].titre)) && ok;
			ok = so != nullptr && poser(so, "description", json_string(SOUS_ONGLETS[j].aide)) && ok;
			ok = ajouter(sous, so) && ok;
		}
		if (o != nullptr) {
			ok = poser(o, "sous_onglets", sous) && ok;
		} else {
			json_decref(sous);
		}
		ok = ajouter(onglets, o) && ok;
	}
	ok = poser(racine, "x-onglets", onglets) && ok;
	json_t *regles = json_array();
	ok = regles != nullptr && ok;
	for (size_t k = 0; regles != nullptr && k < NB(REGLES); k++) {
		json_t *r = json_object();
		json_t *cles = json_array();
		for (size_t j = 0; cles != nullptr && j < NB(REGLES[k].cles) && REGLES[k].cles[j] != nullptr; j++) {
			ok = ajouter(cles, json_string(REGLES[k].cles[j])) && ok;
		}
		ok = r != nullptr && cles != nullptr && ok;
		ok = r != nullptr && poser(r, "cles", cles) && ok;
		ok = r != nullptr && poser(r, "regle", json_string(REGLES[k].regle)) && ok;
		ok = ajouter(regles, r) && ok;
	}
	ok = poser(racine, "x-regles", regles) && ok;
	return ok;
}

// Chaque clé nommée par une règle existe (sinon la règle est restée d'une clé retirée).
[[nodiscard]] static bool verifier_regles(struct erreur *err)
{
	for (size_t k = 0; k < NB(TEXTES_NON_FIXES); k++) {
		size_t i;
		if (trouver_reglage(TEXTES_NON_FIXES[k], &i) == nullptr) {
			erreur_fixer(err, 0, "schéma : « %s » marquée non fixée, clé inconnue", TEXTES_NON_FIXES[k]);
			return false;
		}
	}
	for (size_t k = 0; k < NB(REGLES); k++) {
		for (size_t j = 0; j < NB(REGLES[k].cles) && REGLES[k].cles[j] != nullptr; j++) {
			size_t i;
			if (trouver_reglage(REGLES[k].cles[j], &i) == nullptr) {
				erreur_fixer(err, 0, "schéma : règle sur « %s », clé inconnue", REGLES[k].cles[j]);
				return false;
			}
		}
	}
	// Rangement : chaque sous-onglet nomme un onglet connu, chaque onglet a un sous-onglet, chaque
	// ligne de RANGEMENTS nomme une clé et un sous-onglet connus.
	for (size_t k = 0; k < NB(SOUS_ONGLETS); k++) {
		bool connu = false;
		for (size_t j = 0; j < NB(ONGLETS); j++) {
			connu = connu || strcmp(ONGLETS[j].id, SOUS_ONGLETS[k].onglet) == 0;
		}
		if (!connu) {
			erreur_fixer(err, 0, "schéma : sous-onglet « %s », onglet inconnu", SOUS_ONGLETS[k].id);
			return false;
		}
	}
	for (size_t j = 0; j < NB(ONGLETS); j++) {
		bool garni = false;
		for (size_t k = 0; k < NB(SOUS_ONGLETS); k++) {
			garni = garni || strcmp(ONGLETS[j].id, SOUS_ONGLETS[k].onglet) == 0;
		}
		if (!garni) {
			erreur_fixer(err, 0, "schéma : onglet « %s » sans sous-onglet", ONGLETS[j].id);
			return false;
		}
	}
	// Chaque groupe nomme un sous-onglet connu ; une clé n'a qu'une ligne de RECOMMANDES.
	for (size_t k = 0; k < NB(GROUPES); k++) {
		size_t i;
		if (onglet_de(GROUPES[k].sous_onglet, &i) == nullptr) {
			erreur_fixer(err, 0, "schéma : groupe « %s », sous-onglet inconnu", GROUPES[k].id);
			return false;
		}
	}
	for (size_t k = 0; k < NB(RECOMMANDES); k++) {
		for (size_t j = 0; j < k; j++) {
			if (strcmp(RECOMMANDES[j].nom, RECOMMANDES[k].nom) == 0) {
				erreur_fixer(err, 0, "schéma : « %s » recommandé deux fois", RECOMMANDES[k].nom);
				return false;
			}
		}
	}
	for (size_t k = 0; k < NB(RANGEMENTS); k++) {
		size_t i;
		if (trouver_reglage(RANGEMENTS[k].nom, &i) == nullptr ||
		    onglet_de(RANGEMENTS[k].sous_onglet, &i) == nullptr) {
			erreur_fixer(err, 0, "schéma : rangement de « %s », clé ou sous-onglet inconnu", RANGEMENTS[k].nom);
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool schema_ecrire(FILE *f, struct erreur *err)
{
	struct ecriture e = { .err = err };
	bool utilises[NB(REGLAGES)] = {};

	erreur_effacer(err);
	if (!verifier_regles(err)) {
		return false;
	}
	json_t *racine = json_object();
	if (racine == nullptr) {
		erreur_fixer(err, 0, "schéma : mémoire épuisée");
		return false;
	}
	bool ok = poser(racine, "$schema", json_string("https://json-schema.org/draft/2020-12/schema"));
	ok = poser(racine, "title", json_string("caster.yaml")) && ok;
	ok = poser(racine, "description",
		   json_string("Réglages du caster d'origine (docs/contrats/caster-yaml.md). Écrit par "
			       "`caster --schema` ; ne pas modifier à la main : `make schema`.")) &&
	     ok;
	ok = poser(racine, "x-version-format", json_integer(SCHEMA_VERSION_FORMAT)) && ok;
	ok = ok && annexes(racine);
	if (!ok) {
		erreur_fixer(err, 0, "schéma : mémoire épuisée");
		json_decref(racine);
		return false;
	}
	ok = ouvrir_section(&e, "", racine) && ranger_cles(&e, utilises);
	if (!ok) {
		abandonner_sections(&e);
		json_decref(racine);
		return false;
	}
	if (!fermer_sections(&e)) {
		erreur_fixer(err, 0, "schéma : mémoire épuisée");
		json_decref(racine);
		return false;
	}
	ok = json_dumpf(racine, f, JSON_INDENT(2) | JSON_PRESERVE_ORDER) == 0 && fputc('\n', f) != EOF;
	json_decref(racine);
	if (!ok) {
		erreur_fixer(err, 0, "schéma : écriture impossible");
	}
	return ok;
}
