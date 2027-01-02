/*
 * Configuration par variables d'environnement : conversion de crates/hub/src/config.rs.
 * Mêmes noms, mêmes défauts, mêmes refus au démarrage. Les chaînes sont possédées par la
 * structure (mh_config_free).
 */
#ifndef MH_CONFIG_H
#define MH_CONFIG_H

#include "compat.h"
#include <stddef.h>
#include <stdint.h>

#include "garde.h"

typedef struct {
	char *database_url;
	char *caster_host;
	uint16_t caster_port;
	uint16_t caster_adm_port;
	char *mapi_user;
	char *mapi_password; /* secret : jamais journalisé */
	char *ntrip_service_password; /* NTRIP_SERVICE_PASSWORD, compte « hub-services » ; nul : aucun. Secret */
	char *caster_config_dir;
	bool caster_hashed_auth;
	bool ginan_managed;
	char *sourcetable_header;
	char *bind;
	char *tls_bind; /* NULL : pas de HTTPS */
	uint16_t tls_port; /* port publié des Stations (HUB_TLS_PORT) ; 0 : celui de tls_bind */
	char *tls_dir;
	mh_strlist tls_sans;
	char *station_plain_http;
	char *tls_admin;
	char *jwt_secret; /* secret */
	bool auth_off;
	mh_netlist admin_allow;
	mh_netlist admin_deny;
	mh_netlist trusted_proxies;
	mh_netlist passerelles; /* conteneur : passerelle du réseau Docker, d'où arrive la machine hôte */
	mh_strlist allowed_hosts;
	mh_strlist allowed_origins;
	char *mfa_policy;
	char *host_agent_token; /* secret */
	char *admin_password;   /* secret */
	/* Fichier privé où va le mot de passe généré au premier démarrage (premier_mdp.h). */
	char *admin_password_file;
	char *upstream_host;
	uint16_t upstream_port;
	char *bench_name;
	mh_strlist bench_mounts_declared;
	mh_strlist bench_mounts_hidden;
	char *webhook_url;
	char *telegram_token; /* secret */
	char *telegram_chat_id;
	char *anthropic_api_key; /* secret */
	char *anthropic_api_url;
	double ai_price_in_eur_per_mtok;
	double ai_price_out_eur_per_mtok;
	bool ai_prix_poses; /* AI_PRICE_*_EUR_PER_MTOK vraiment donnés, pas les valeurs de repli */
	char *smtp_url; /* peut contenir un mot de passe : jamais journalisé */
	char *smtp_from;
	int64_t retention_days;
	int64_t silent_after_s;
	char *archive_dir;
	int64_t archive_days;
	double station_quota_per_min;
	double latency_warn_ms;
	double position_warn_m;
	char *public_url;
	char *totp_issuer; /* HUB_TOTP_ISSUER : nom affiché par l'application d'authentification */
	char *source_url; /* HUB_SOURCE_URL : code source de la version servie (GET /source) */
	char *public_caster_host;
	/* HUB_OPERATOR_NAME, HUB_OPERATOR_CONTACT (ancienne page /vie-privee du Rust) : valeurs par défaut
	 * des pages publiques tant que l'administrateur n'a rien écrit (routes_publiques.c,
	 * publiques_donnees.c) ; nuls si absents ou blancs. */
	char *operator_name;
	char *operator_contact;
	bool has_public_caster_port;
	uint16_t public_caster_port;
	char *decipede_dir;
	char *decipede_url;
	/* HUB_DECIPEDE=on : création d'un jeton de réseau Decipede permise (contrat 16) ; off d'origine.
	 * Un jeton déjà créé marche dans les deux cas. */
	bool decipede_creation;
	char *updates_dir;
	bool receiver_firmware;
	char *blocklist_base;
	double rover_max_distance_km;
	uint64_t rover_max_sessions_per_ip;
	int64_t rover_max_reconnects;
	/* VBS */
	bool vbs_enabled;
	bool vbs_admin; /* Neuf opérations d’administration, ouvertes d’origine ; VBS_ADMIN=0 les ferme. */
	char *vbs_mountpoint;
	char *vbs_config_dir;
	char *vbsd_bin;
	char *vbsd_etat; /* chemin dans le dossier où le lanceur de vbsd dit son état */
	char *vbs_frame;
	int64_t vbs_live_after_s;
	double vbs_coverage_step_km;
	double vbs_coverage_margin_km;
	char *vbs_tiles;
	/* Propre au hub C : âge (heures) au-delà duquel la carte de couverture se dit périmée
	 * (VBS_COVERAGE_STALE_H, 12 par défaut ; vbs_couverture.h). */
	double vbs_coverage_stale_h;
	/* Propre au hub C : portée (km) au-delà de toute base active, tuile hors couverture
	 * (VBS_COVERAGE_MAX_KM, 28 par défaut ; vbs_couverture.h). */
	double vbs_coverage_max_km;
	/* VRS_BASES_ECARTEES : liste des bases mises de côté publiée par le service VRS (marquées
	 * « no-near » dans la table du caster) ; nullptr : rien n'est lu. */
	char *vrs_set_aside_file;
	/* Propres au hub C */
	/* Le back-office reste joignable (places.h) : connexions ouvertes par adresse (0 : sans limite) et
	 * secondes laissées à un client pour chaque requête. */
	unsigned max_connections_per_ip; /* HUB_MAX_CONNECTIONS_PER_IP, 128 par défaut */
	unsigned request_timeout_s;	 /* HUB_REQUEST_TIMEOUT_S, 60 par défaut */
	unsigned workers;  /* MH_WORKERS, 8 par défaut */
	unsigned db_pool;  /* MH_DB_POOL, 12 par défaut : les fils HTTP et les travaux de fond ; budget dans
			    * docker-compose.yml, contrôlé par « make budget-base-check » */
	char *migrations_dir; /* MH_MIGRATIONS_DIR, défaut /usr/share/rtkc-hub/migrations */
	/* Fichiers que le Rust embarque (include_str!, include_bytes!), lus au démarrage :
	 * MH_STATIC_DIR (c/rtkc-hub/static), défaut /usr/share/rtkc-hub/static ;
	 * MH_CHARTE_CSS (crates/charte/charte.css), défaut /usr/share/rtkc-hub/charte.css. */
	char *static_dir;
	char *charte_css;
	/* MH_MANUEL_DIR (docs/manuel : fr/guide-proprietaire.md, fr/manuel.md, en/manual.md), pages
	 * /aide et /help ; défaut /usr/share/rtkc-hub/manuel. */
	char *manuel_dir;
	/* MH_MAINTENANCE_DIR : dossier de fenetres.jsonl (fenêtres de maintenance déclarées,
	 * src/fenetres.c), chemin absolu ; absent : fonction fermée (403 feature_disabled). */
	char *maintenance_dir;
	/* MH_CSP_MODE (src/csp.h) : « rapport » (défaut : Content-Security-Policy-Report-Only, rien
	 * n'est bloqué) ou « bloquant » (Content-Security-Policy). Autre valeur : démarrage refusé. */
	bool csp_bloquant;
	/* MH_BASCULE_DIR : dossier de reglages.conf et des relevés du contrôle de bascule
	 * (deploy/bascule/controle-bascule.sh). Absent : routes /api/v1/bascule fermées. */
	char *bascule_dir;
	char *seuils_surveillance; /* MH_SEUILS_SURVEILLANCE (position_calculee.h) ; nullptr : rien d'éprouvé */
	/* MH_SECOURS_CASTER_ETAT : fichier d'état écrit par caster-bascule (dépôt du caster,
	 * docs/bascule.md), chemin absolu, relu en lecture seule par GET /api/v1/bascule/caster
	 * (src/routes_secours_caster.c). Absent : route fermée (403 feature_disabled). */
	char *secours_caster_etat;
	/* MH_SRTM_DIR : dossier des tuiles SRTM (.hgt) de la hauteur des rovers au-dessus du sol
	 * (src/srtm.h, deploy/srtm-installer.sh), chemin absolu ; absent : `agl_m` reste nul. Le calcul
	 * s'allume en plus dans le back-office (éteint par défaut). */
	char *srtm_dir;
	/* MH_ALTI_DIR : dossier racine des grilles de l'altimétrie (géoïde, relief IGN, Copernicus,
	 * SRTM si MH_SRTM_DIR n'est pas réglé), chemin absolu (src/altimetrie.h,
	 * deploy/altimetrie/installer-grilles.py) ; les sous-dossiers se règlent dans le back-office.
	 * Absent : aucune grille, l'altitude des bases et le relief au-delà de SRTM restent nuls. */
	char *alti_dir;
} mh_config;

/* 0 si tout est lu ; sinon -1 et un message (sans valeur secrète) dans err. */
NODISCARD int mh_config_from_env(mh_config *c, char *err, size_t errlen);
/* Nom affiché par l'application d'authentification (émetteur de l'adresse otpauth) : réglage
 * HUB_TOTP_ISSUER du hub C ; le hub Rust garde ce nom fixe. Sans dépendance : config.c est
 * construit dans tous les programmes du hub C. */
#define MH_TOTP_ISSUER_DEFAUT "Hub de RTK Community"
#define MH_TOTP_ISSUER_MAX 64
/* Vrai si s[0..n) peut servir de nom affiché : 1 à MH_TOTP_ISSUER_MAX octets d'UTF-8 valide
 * (ni forme trop longue, ni demi-codet, ni au-delà de U+10FFFF), sans « : » (il sépare le nom
 * du compte dans l'adresse), sans caractère de contrôle (U+0000 à U+001F, U+007F à U+009F,
 * U+2028, U+2029), sans espace ni tabulation au début ou à la fin. */
NODISCARD bool mh_totp_issuer_valide(const char *s, size_t n);
/* Code source de la version servie, offert à tout visiteur (AGPL-3.0, article 13) : réglage
 * HUB_SOURCE_URL. Celui qui sert une version modifiée y met l'adresse du code de sa version. https
 * seulement, forme de maj_adresse.h ; une adresse refusée arrête le démarrage. */
#define MH_SOURCE_URL_DEFAUT "https://github.com/rtk-community/rtkc-hub"
void mh_config_free(mh_config *c);

/* config::on_off : on/1/yes/true → 1, off/0/no/false → 0, autre → -1. */
NODISCARD int mh_on_off(const char *v);

#endif
