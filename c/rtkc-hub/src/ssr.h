/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Combinaison de flux SSR, configuration et sources : port de crates/hub/src/ssr.rs (SsrConfig,
 * SsrSource et leurs méthodes, compare_ok). L'accès à la base est dans ssr_db.c, le service
 * gnss-ssr dans ssr_service.c. Chaque fonction porte le nom de la fonction Rust qu'elle reproduit.
 *
 * Les textes sont ceux de la base (UTF-8, sans octet nul) ; nullptr vaut None.
 */
#ifndef MH_SSR_H
#define MH_SSR_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "config.h"
#include "gnss_engine/ge_combine.h"

/* Seuils d'« écarts faibles » d'une source au combiné (RMS après alignement, m) : radial,
 * tangentiel, normal, horloge (COMPARE_LIMITS_M). */
extern const double MH_SSR_COMPARE_LIMITS_M[4];

/* SsrConfig (ligne ssr_config) ; textes possédés (mh_ssr_config_free). */
typedef struct {
	bool enabled;
	char *output_mountpoint;
	char *output_password; /* secret : jamais journalisé */
	double update_interval_s, max_clock_dev_m, max_orbit_dev_m;
	int32_t min_providers;
	char *phase_bias_from;
	int32_t provider_id, solution_id;
	char *ppp_mountpoint;
	double ppp_interval_s, ppp_log_interval_s, ppp_offset_warn_m;
	bool ppp_ar, atmo_enabled, ppp_iono_constraint;
	bool eph_enabled;
	char *eph_mountpoint;
	bool ginan_enabled;
	char *ginan_mountpoint;
	char *ginan_orbit_mountpoint;
} mh_ssr_config;
void mh_ssr_config_free(mh_ssr_config *c);

/* SsrSource (ligne ssr_sources) ; textes possédés (mh_ssr_source_free). */
typedef struct {
	int64_t id;
	char *name, *kind, *host;
	bool has_port;
	int32_t port;
	char *mountpoint, *auth_env;
	char *username, *password; /* identifiants : jamais rendus ni journalisés */
	double weight;
	bool enabled;
	char *failover_group;
	int32_t priority;
	bool tls;
} mh_ssr_source;
void mh_ssr_source_free(mh_ssr_source *s);
/* Copie profonde ; -1 si la mémoire manque (rien n'est alloué). */
NODISCARD int mh_ssr_source_copy(const mh_ssr_source *s, mh_ssr_source *out);
/* PartialEq dérivé (le poids comparé par ==, un NaN n'est égal à rien). */
NODISCARD bool mh_ssr_source_eq(const mh_ssr_source *a, const mh_ssr_source *b);

/* SsrConfig::ginan_orbit_mountpoint : texte (dans la configuration) et sa longueur, ou nullptr. */
const char *mh_ssr_ginan_orbit_mountpoint(const mh_ssr_config *c, size_t *len);
/* SsrConfig::ginan_echo. */
NODISCARD bool mh_ssr_ginan_echo(const mh_ssr_config *c, const mh_ssr_source *s);
/* SsrConfig::combine_config(sources). */
void mh_ssr_combine_config(const mh_ssr_config *c, const mh_ssr_source *const *sources, size_t n,
			   ge_combine_config *out);

/* SsrSource::effective_username : texte alloué, ou nullptr (None, ou mémoire). */
NODISCARD char *mh_ssr_effective_username(const mh_ssr_source *s);
/* SsrSource::uses_reserved_account (SSR_RESERVED_ACCOUNTS). */
NODISCARD bool mh_ssr_uses_reserved_account(const mh_ssr_source *s);
/* SsrSource::group : texte alloué (nullptr si la mémoire manque). */
NODISCARD char *mh_ssr_group(const mh_ssr_source *s);
/* SsrSource::auth_present : -1 (None), 0 ou 1. */
NODISCARD int mh_ssr_auth_present(const mh_ssr_source *s);

/* SsrSource::endpoint(cfg) : ntrip::Endpoint, textes possédés (mh_ssr_ep_free). `ca` : contenu
 * de SSR_TLS_CA_FILE (extra_ca), lu seulement pour une source TLS. L'agent (internal()) est
 * celui des connexions internes du hub. */
typedef struct {
	char *host;
	uint16_t port;
	char *user, *password;
	bool tls;
	bool has_ca;
	char *ca_file;   /* chemin de l'autorité ajoutée (has_ca) */
	uint8_t *ca;     /* son contenu (essais) */
	size_t ca_len;
} mh_ssr_ep;
NODISCARD int mh_ssr_endpoint(const mh_ssr_source *s, const char *caster_host, uint16_t caster_port, mh_ssr_ep *out);
void mh_ssr_ep_free(mh_ssr_ep *e);

/* compare_ok. */
NODISCARD bool mh_ssr_compare_ok(const double rms[4]);

/* Variable d'environnement lue comme std::env::var : nullptr si absente ou non UTF-8. */
const char *mh_ssr_env(const char *name);

#endif
