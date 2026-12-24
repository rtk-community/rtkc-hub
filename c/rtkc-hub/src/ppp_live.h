/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Service temps réel de gnss-ppp (`gnss-ppp live`) : port de crates/hub/src/bin/gnss_ppp.rs
 * (ssr_time_gap, SharedSsr, ssr_reader, follow, run, live, StreamHub, stream_reader,
 * rtk_supervisor, rtk_follow, rtk_antenna_note) et de la boucle des levés de
 * crates/hub/src/survey.rs (run, record, process).
 *
 * Les tâches tokio deviennent des fils : un lecteur SSR partagé, un fil par base suivie en PPP,
 * un lecteur par flux partagé (diffusé aux liaisons qui l'utilisent), un fil par liaison RTK, un
 * fil par levé en cours d'enregistrement. `JoinHandle::abort` devient une demande d'arrêt vue à
 * chaque attente (lecture, connexion, pause). Les trois boucles (`live`, `rtk_supervisor`,
 * `survey::run`) sont des fonctions « un tour » : mh-ppp les appelle à leur cadence (15 s, 15 s,
 * 30 s), le banc d'essai tour par tour.
 *
 * Écarts voulus avec le Rust (docs/hub-c/architecture.md, § 7 ; make essai-ppp-relance) :
 *  - repère, antenne, hauteur ou point de référence changé (la base, ou la référence d'une liaison
 *    RTK) : le suivi est relancé au tour suivant, et l'état de l'ancien réglage (position, écart,
 *    moyenne, alerte ppp:offset) est effacé ; le Rust garde l'ancien réglage jusqu'au redémarrage ;
 *  - démarrage du service : les moyennes PPP et RTK gardées en base sont oubliées ;
 *  - alerte « ppp:silent » aussi quand une base qui a déjà eu une solution n'en a plus de neuve
 *    depuis PPP_SILENT_AFTER_S (30 min), fermée quand la base quitte le suivi ; le Rust n'alerte que
 *    s'il n'y en a jamais eu, et laisse l'alerte ouverte ;
 *  - liaison RTK : une époque en avance de plus de MH_LIVE_MAX_AHEAD_S sur l'heure du serveur est
 *    refusée ; le Rust la garde et jette ensuite toutes les époques normales.
 */
#ifndef MH_PPP_LIVE_H
#define MH_PPP_LIVE_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "config.h"
#include "db.h"
#include "survey.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_ssr.h"
#include "gnss_engine/ge_time.h"

typedef struct {
	mh_db_pool *pool;
	const mh_config *cfg;
	const char *agent;	   /* User-Agent des clients NTRIP internes */
	const _Atomic bool *stop;  /* arrêt de tout le service (nullptr : jamais) */
	const char *exe;	   /* programme qui fait `post` (calcul des levés) */
	const mh_survey_family *fams; /* familles de produits (nullptr : celles du Rust) */
	size_t n_fams;
} mh_live_ctx;

typedef struct mh_live mh_live;

/* Heure du service (now_unix_ms, Horodate::now) : figée par les essais (0 : horloge réelle). */
void mh_live_clock_fix(int64_t ms);
int64_t mh_live_now_ms(void);

/* ssr_time_gap(store, t) : vrai, l'écart et l'âge maximal s'il dépasse l'âge maximal. */
NODISCARD bool mh_live_ssr_time_gap(const ge_ssr_store *s, ge_epoch t, double *gap, double *max);

/* Époque datée trop loin dans le futur. La coupe des époques en attente d'une liaison RTK garde 10 s
 * avant la plus récente : 5 s d'avance laissent 5 s de latence au flux normal. */
#define MH_LIVE_MAX_AHEAD_S 5.0
NODISCARD bool mh_live_epoch_ahead(double epoch_s, double now_s);

/* PPP_SILENT_AFTER_S : secondes sans solution PPP neuve avant l'alerte ppp:silent, de 1 à
 * MH_LIVE_SILENT_MAX_S ; absent ou vide : MH_LIVE_SILENT_AFTER_S ; -1 si la valeur est refusée. */
#define MH_LIVE_SILENT_AFTER_S 1800
#define MH_LIVE_SILENT_MAX_S 604800
NODISCARD int64_t mh_live_silent_after(const char *v);

/* Lecteur SSR (ssr_reader), un morceau du flux : trames complètes, messages SSR (familles SSR et
 * IGS SSR) décodés et versés à `store` à l'instant `now`, sous le verrou en écriture `lock`
 * (nullptr : aucun) pris seulement s'il y a des trames ; sous ce verrou, *messages compte les
 * messages versés et *last_rx_ms (nullptr : rien) reçoit l'heure du service à chacun. Faux si la
 * mémoire manque ou s'il n'y a aucune trame. */
bool mh_live_ssr_feed(gc_framer *framer, ge_ssr_store *store, pthread_rwlock_t *lock, const uint8_t *buf, size_t n,
		      ge_epoch now, _Atomic uint64_t *messages, _Atomic int64_t *last_rx_ms);

/* rtk_antenna_note(who, name, found, applied) : `name` nullptr pour None, `found` faux pour None
 * (`how` alors ignoré). */
void mh_live_rtk_antenna_note(mh_buf *o, const char *who, const char *name, bool found, ge_antenna_match how,
			      bool applied);

/* Service neuf (ANTEX chargé comme ppp::load_antex) ; nullptr si la mémoire manque. */
NODISCARD mh_live *mh_live_new(const mh_live_ctx *x);
/* Un tour de la boucle de `live` (réglages, bases suivies, lecteur SSR, états effacés). */
void mh_live_ppp_step(mh_live *l);
/* Un tour de `rtk_supervisor` (liaisons, flux partagés, ajustement réseau un tour sur quatre). */
void mh_live_rtk_step(mh_live *l);
/* Un tour de `survey::run` (enregistrements, produits, calculs). */
void mh_live_survey_step(mh_live *l);
/* Arrêt de toutes les tâches et attente de leur fin, puis libération. */
void mh_live_free(mh_live *l);

/* ---- observation (essais) ---- */
typedef struct {
	bool ssr;		/* lecteur SSR présent */
	char *ssr_mountpoint;
	uint64_t ssr_messages;
	size_t ssr_sats;
	char **ppp;		/* bases suivies (triées) */
	size_t n_ppp;
	char **rtk;		/* liaisons « base<référence » (triées) */
	size_t n_rtk;
	char **streams;		/* flux partagés qui ont un abonné (triés) */
	size_t n_streams;
	int64_t *recorders;	/* levés en cours d'enregistrement (triés) */
	size_t n_recorders;
} mh_live_view;
NODISCARD int mh_live_view_get(mh_live *l, mh_live_view *v);
void mh_live_view_free(mh_live_view *v);

#endif
