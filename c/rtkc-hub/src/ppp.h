/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * PPP temps réel sur les bases : port de crates/hub/src/ppp.rs. Calculs ici (ppp.c), accès à la
 * base dans ppp_db.c. `frame_of` et `network_frame` sont dans engine_pur.c (mh_ppp_frame_of),
 * `load_antex` dans antex.c. Chaque fonction porte le nom de la fonction Rust qu'elle reproduit.
 */
#ifndef MH_PPP_H
#define MH_PPP_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "gnss_engine/ge_ar.h"
#include "gnss_engine/ge_atmo.h"
#include "gnss_engine/ge_frames.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_ppp.h"
#include "gnss_engine/ge_products.h"

/* RefPoint. */
typedef enum { MH_RP_ARP = 0, MH_RP_APC_L1, MH_RP_MARKER } mh_ref_point;

/* RefPoint::parse ; faux pour None. */
NODISCARD bool mh_ref_point_parse(const char *s, size_t n, mh_ref_point *out);
const char *mh_ref_point_name(mh_ref_point p);
const char *mh_ref_point_label(mh_ref_point p);
/* Texte de FeedInfo.point quand les solutions sont exprimées au point de la référence (libellé
 * mh_ref_point_label) ; relu avant une adoption (point_reference.h). */
#define MH_PPP_POINT_PREFIXE "solutions exprimées au "
#define MH_PPP_POINT_EXPRIME MH_PPP_POINT_PREFIXE "%s de la référence"

/* survey::is_null_antenna(a) : premier mot vide, ADVNULLANTENNA, NONE ou UNKNOWN. */
NODISCARD bool mh_survey_is_null_antenna(const char *a, size_t n);
/* ppp::is_null_antenna (nullptr : None, lu ""). */
NODISCARD bool mh_ppp_is_null_antenna(const char *a);
/* ppp::ref_point_of (nullptr : None). */
mh_ref_point mh_ppp_ref_point_of(const char *stored, const char *announced);
/* ppp::arp_to_point_enu : faux pour None. */
NODISCARD bool mh_ppp_arp_to_point_enu(mh_ref_point p, const ge_antenna_model *model, bool has_height,
				       double arp_height_m, double out[3]);
/* ppp::shift_enu. */
void mh_ppp_shift_enu(const double pos[3], const double d[3], double out[3]);
/* ppp::frame_of en repère du moteur. */
ge_ref_frame mh_ppp_frame(const char *base);
/* ppp::change_frame. */
void mh_ppp_change_frame(const double p[3], ge_ref_frame from, ge_ref_frame to, ge_epoch t, double out[3]);
/* ppp::frame_mismatch : nom du repère, ou nullptr. */
const char *mh_ppp_frame_mismatch(const double declared[3], const double in_frame[3], ge_ref_frame frame,
				  const double itrf[3], ge_epoch t);
/* Date (année décimale) et vitesse (m/an, repère de la base) d'une position de référence, PROPRES AU
 * HUB C (repere_reference.h). */
typedef struct {
	bool connue; /* date ET vitesse */
	double an, v[3];
} mh_ref_date;
/* Position de référence à l'instant `t` : portée par sa vitesse si sa date et sa vitesse sont connues,
 * sinon `ref` telle quelle, bit pour bit. */
void mh_ppp_reference_a(const double ref[3], const mh_ref_date *d, ge_epoch t, double out[3]);
/* ppp::to_frame (sur place). */
void mh_ppp_to_frame(ge_ppp_solution *s, ge_ref_frame frame);
/* ppp::solid_fix, ppp::status_of, ppp::offset_enu. */
NODISCARD bool mh_ppp_solid_fix(const ge_ppp_solution *s);
const char *mh_ppp_status_of(const ge_ppp_solution *s);
void mh_ppp_offset_enu(const double pos[3], const double reference[3], double out[3]);

/* Mean. */
typedef struct {
	double sum[3];
	int64_t n;
} mh_ppp_mean;
void mh_ppp_mean_push(mh_ppp_mean *m, const double p[3]);
NODISCARD bool mh_ppp_mean_value(const mh_ppp_mean *m, double out[3]);

/* LiveEdge (MAX_LAG_S, LAG_REBASE_AFTER_S). */
#define MH_PPP_MAX_LAG_S 10.0
typedef struct {
	bool has_latency;
	double latency_s;
	bool has_late_since;
	double late_since_s, late_since_lag;
	double lag_s;
	uint64_t skipped;
} mh_live_edge;
NODISCARD bool mh_live_edge_late(mh_live_edge *e, double epoch_s, double now_s);

/* FeedInfo ; textes nullptr : None (provider : "" si nullptr). */
typedef struct {
	uint64_t frames, ephemerides, msm, epochs, processed, errors;
	const char *last_error;
	uint64_t ssr_sats; /* usize */
	uint64_t ssr_messages;
	const char *provider;
	const char *antenna_model, *point;
	uint64_t late;
	double lag_s;
} mh_ppp_feed;

/* serde_json de FeedInfo, d'ArSummary, de Vec<SlantIono> et de Sat ; ajouté à `out`. */
void mh_ppp_feed_json(const mh_ppp_feed *f, mh_buf *out);
void mh_ar_summary_json(const ge_ar_summary *a, mh_buf *out);
void mh_slants_json(const ge_slant_iono *s, size_t n, mh_buf *out);
void mh_sat_json(gc_sat s, mh_buf *out);

/* format!("{:.P}") et format!("{:+.P}") d'un f64 (NaN, inf comme Rust). */
void mh_fmt_fixed(mh_buf *out, double v, int prec, bool plus);

/* ppp::load_antex (antex.c) : PPP_ANTEX (`env`, nullptr : absent) puis les autres *.atx de son
 * dossier, antennes récepteur réunies. 0 et *has (l'ANTEX dans *out, à libérer par ge_antex_free),
 * ou 0 et !*has (None) ; -1 si la mémoire manque. */
NODISCARD int mh_antex_load(const char *env, ge_antex *out, bool *has);

#endif
