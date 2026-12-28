/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Travaux RINEX et PPK des rovers et portail RINEX : outils communs (routes_rover_rinex.c,
 * routes_rover_ppk.c, routes_rinex_portal.c, routes_rover_events.c).
 */
#ifndef MH_RINEX_JOB_H
#define MH_RINEX_JOB_H

#include <jansson.h>

#include "app.h"
#include "archive.h"
#include "compat.h"
#include "db.h"

/* rover_rinex::sys_of : « GPS », « GLO », « GAL », « BDS », « QZS ». */
NODISCARD bool mh_rinex_sys_of(const char *name, size_t n, gc_constellation *out);
/* rover_rinex::job_json (une ligne de rinex_jobs, SELECT *). */
NODISCARD json_t *mh_rinex_job_json(const PGresult *r);
/* Idempotency-Key (HeaderValue::to_str, trim, Uuid::parse_str) : forme canonique, ou faux. */
NODISCARD bool mh_rinex_idem_key(const mh_ctx *c, char key[37]);
/* reply(status, v, replayed) : réponse des travaux (prend `v`). */
void mh_rinex_reply(mh_ctx *c, int status, json_t *v, bool replayed);

/* Au démarrage du back-office, avant de servir : travaux PPK qu'un arrêt brutal a laissés ouverts
 * marqués en échec (aucun autre programme n'en calcule). Propre au hub C. */
void mh_ppk_demarrage(mh_db *db);

/* std::fs::create_dir_all : 0, ou -1 (errno). */
NODISCARD int mh_mkdir_p(const char *path);
/* std::fs::write : 0, ou -1 et l'erreur écrite comme io::Error ; MH_RESERVE_TEXTE, et rien d'écrit,
 * si la réserve du disque serait entamée. */
NODISCARD int mh_write_file(const char *path, const void *data, size_t n, char *err, size_t el);

/* Tableau text[] rendu par PostgreSQL (« {a,"b c"} ») : éléments alloués. 0 ou -1. */
NODISCARD int mh_pg_text_array_parse(const char *s, char ***out, size_t *n);
void mh_pg_text_array_free(char **v, size_t n);

/* rinex_portal : conformité d'un RINEX d'observations (gnss_engine::rinexqc::check_obs) telle
 * que le reçu la donne : {version, conform, errors, warnings, findings (10 premiers), sats, slips}.
 * nullptr (mémoire). */
NODISCARD json_t *mh_rinex_conformity(const char *obs, size_t n);

/* Oublie les RINEX gardés en mémoire par le portail (enregistrements effacés). */
void mh_rinex_portail_oublier(void);

/* Document de GET /api/v1/bases-recording, joint aussi à GET /api/v1/conservation?recording=1. */
NODISCARD json_t *mh_archive_reglage_doc(mh_ctx *c, mh_db *db);

/* Accès d'une demande de rover (RINEX ou PPK) à l'archive : vrai si le hub enregistre (*jours
 * gardés), sinon 503 écrit : « rinex_unavailable », « disk_missing » si le disque
 * à part de l'archive manque (disque_separe.h), ou « unavailable » si la base ne répond pas. */
NODISCARD bool mh_rinex_archive_ouverte(mh_ctx *c, mh_db *db, int64_t *jours);

/* Demande qui rangera `octets` dans le dossier des travaux : vrai, et 507 « disk_reserve » écrit, si la
 * réserve du disque serait entamée (disque_reserve.h). */
NODISCARD bool mh_rover_disque_plein(mh_ctx *c, uint64_t octets);

/* Base arrêtée (bases.enregistrement faux) : vrai, et 403 « rinex_not_allowed » écrit (503 si la base
 * de données ne répond pas). */
NODISCARD bool mh_rinex_base_arretee(mh_ctx *c, mh_db *db, const char *mp);

/* rover_rinex::produce : RINEX d'une base sur [from, to] depuis l'archive, et reçu (couverture,
 * trous, éphémérides, coordonnée diffusée, empreintes). 0, ou -1 et le texte de l'erreur du Rust
 * (anyhow) dans `err`. */
NODISCARD int mh_rinex_produce(mh_db *db, const mh_config *cfg, const char *mp, int64_t from_s, int32_t from_ns,
			       int64_t to_s, int32_t to_ns, double interval, char *const *systems, size_t nsys,
			       mh_arch_product *prod, json_t **receipt, char *err, size_t el);

/* Plafond d'une demande de RINEX (propre au hub C) : le calcul garde toutes les époques en mémoire, il
 * n'en prend pas plus de MH_RINEX_MAX_EPOQUES (4 h à 1 s, 24 h à 6 s). Vrai si la demande de `duree_s`
 * secondes au pas `pas_s` dépasse ; `msg` dit alors quoi demander à la place. */
#define MH_RINEX_MAX_EPOQUES 14400
NODISCARD bool mh_rinex_trop_grand(double duree_s, double pas_s, char *msg, size_t ml);

/* Tour de calcul du RINEX, commun aux rovers et au portail : un seul à la fois, pour que la mémoire
 * reste bornée. Quand les deux attendent, un calcul du portail passe entre deux travaux de rovers.
 * Faux : un autre calcul est en cours, ou un rover passe d'abord ; redemander chaque seconde garde la
 * place. Rendu par le fil qui l'a pris, une fois le produit libéré : la mémoire retourne au système. */
NODISCARD bool mh_rinex_tour_prendre(void);
void mh_rinex_tour_rendre(void);

#endif
