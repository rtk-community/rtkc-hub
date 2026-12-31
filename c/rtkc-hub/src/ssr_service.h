/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Service de combinaison SSR (port de crates/hub/src/bin/gnss_ssr.rs, sauf main, dans
 * ssr_main.c) : lecture de chaque source (un fil par source, comme une tâche tokio : reader),
 * repère annoncé (note_crs), statistiques (refresh_stats), éphémérides réunies (merged_nav),
 * publication (Publisher) et cycle de combinaison (combine_once), configuration de Ginan
 * (ginan_task).
 *
 * Partage entre fils : chaque source a son magasin (Feeder), ses statistiques et son état, chacun
 * sous son verrou, pris dans le même ordre que le Rust (magasin, puis statistiques).
 */
#ifndef MH_SSR_SERVICE_H
#define MH_SSR_SERVICE_H

#include <pthread.h>
#include <stdatomic.h>

#include "config.h"
#include "db.h"
#include "ntrip.h"
#include "ssr.h"
#include "ssr_db.h"
#include "gnss_codec/gc_crs.h"
#include "gnss_engine/ge_stream.h"

/* Contexte du service. */
typedef struct {
	mh_db_pool *pool;
	const mh_config *cfg;
	const char *agent;          /* ntrip::INTERNAL_USER_AGENT */
	const _Atomic bool *stop;   /* arrêt du programme (nullptr : jamais) */
} mh_ssr_ctx;

/* Heure du service (now_unix_ms) : horloge du système, ou heure fixée pour les essais
 * (mh_ssr_clock_fix ; 0 rend l'horloge). */
int64_t mh_ssr_now_ms(void);
void mh_ssr_clock_fix(int64_t ms);

/* Une source lue (tâche `reader` et son Shared). */
typedef struct mh_ssr_task {
	mh_ssr_source src;
	pthread_mutex_t mu_feeder, mu_stats, mu_status;
	ge_feeder feeder;
	mh_ssr_stats stats;
	char status[16];
	pthread_t th;
	_Atomic bool cancel, done;
	_Atomic int64_t connexion_ms;
	int64_t tour_connexion;
	unsigned perimees, indisponibles;
	bool perimee; /* réservée à la boucle de supervision */
	int64_t lente_ms; /* idem : dernière fois où ses horloges arrivaient trop lentement (0 : jamais, ou périmées) */
	const mh_ssr_ctx *ctx;
	struct mh_ssr_task *next;
} mh_ssr_task;

/* tokio::spawn(reader(…)) : tâche lancée (copie de la source), ou nullptr. */
NODISCARD mh_ssr_task *mh_ssr_task_start(const mh_ssr_ctx *ctx, const mh_ssr_source *s);
/* JoinHandle::abort puis libération. */
void mh_ssr_task_stop(mh_ssr_task *t);
/* État (`shared.status`) recopié dans out. */
void mh_ssr_task_status(mh_ssr_task *t, char out[16]);
/* Statistiques recopiées (mh_ssr_stats_free) ; -1 si la mémoire manque. */
NODISCARD int mh_ssr_task_stats(mh_ssr_task *t, mh_ssr_stats *out);

/* refresh_stats(shared, now). */
void mh_ssr_refresh_stats(mh_ssr_task *t, ge_epoch now);
/* Bloc « statistiques des sources toutes les 10 s » de main : refresh_stats puis
 * store_source_stats de chaque source (état « silent » si muette depuis silent_after_s). */
void mh_ssr_stats_tick(const mh_ssr_ctx *ctx, mh_ssr_task *tasks, int64_t now_ms);

/* Publisher. */
typedef struct {
	mh_ntrip *conn;
	char *mountpoint;
	char *password;
	uint64_t sent_msgs, sent_bytes;
	uint8_t update_interval;
	bool has_update_interval; /* un lot non vide a été envoyé sur cette connexion */
} mh_ssr_publisher;
void mh_ssr_publisher_free(mh_ssr_publisher *p);
/* Envoie un lot du même indice IDF004, en ouvrant une transmission distincte si l'indice change. */
NODISCARD int mh_ssr_publisher_send(const mh_ssr_ctx *ctx, mh_ssr_publisher *p, uint8_t update_interval,
				   const uint8_t *data, size_t n, char *err, size_t el);

/* IOD SSR et jeu de satellites combinés ((u8, BTreeSet<Sat>)). */
typedef struct {
	uint8_t iod;
	gc_sat *set;
	size_t n_set;
} mh_ssr_iod;
void mh_ssr_iod_free(mh_ssr_iod *i);

/* Sources combinées au cycle précédent (last_active). */
typedef struct {
	int64_t *ids;
	size_t n;
} mh_ssr_active;
void mh_ssr_active_free(mh_ssr_active *a);

/* combine_once : un cycle de combinaison et de publication. */
void mh_ssr_combine_once(const mh_ssr_ctx *ctx, const mh_ssr_config *sc, mh_ssr_task *tasks, mh_ssr_publisher *p,
			 mh_ssr_iod *iod, mh_ssr_active *last_active);

/* Traitement d'un morceau lu (cœur de la boucle de lecture de `reader`, sans le réseau) : tramage
 * propre au comptage et au repère annoncé, magasin, statistiques ; rend vrai et le repère annoncé
 * le plus récent du morceau dans *crs s'il y en a un. Exposé pour le fuzz. */
NODISCARD bool mh_ssr_feed_chunk(mh_ssr_task *t, gc_framer *framer, const uint8_t *buf, size_t n,
				 gc_announced_crs *crs);

/* ginan_task : configuration de Ginan régénérée toutes les HUB_GINAN_INTERVAL_S secondes. */
void *mh_ssr_ginan_main(void *ctx);

/* État de la boucle principale de main (sources, publication, IOD, dernière configuration…). */
typedef struct {
	mh_ssr_task *tasks; /* triées par identifiant */
	mh_ssr_publisher pub;
	bool has_pub;
	mh_ssr_iod iod;
	mh_ssr_active last_active;
	int64_t last_stats_ms, next_combine_ms, last_reload_ms;
	mh_ssr_config sc;
	bool has_sc;
} mh_ssr_loop;
void mh_ssr_loop_init(mh_ssr_loop *lp);
void mh_ssr_loop_free(mh_ssr_loop *lp);
/* Un tour de la boucle de main (tick d'une seconde) à l'heure `now_ms` : configuration et
 * sources toutes les 10 s, statistiques toutes les 10 s, combinaison à la cadence réglée. */
void mh_ssr_loop_step(const mh_ssr_ctx *ctx, mh_ssr_loop *lp, int64_t now_ms);

#endif
