/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Règles du relais transformateur (crates/hub/src/transform.rs) : lecture des règles comme serde
 * (Rules, CoordinateTransformation, deny_unknown_fields), validation (Rules::validate) et
 * application trame par trame (Transformer : filtrage, décimation, réécriture des 1005/1006,
 * messages de transformation 1021/1026/1023). Partagé par le back-office (création d'un relais,
 * api/ops.rs) et par mh-transform (bin/gnss_transform.rs).
 *
 * Le calcul est celui de c_port (prouvé au bit près contre gnss-codec et gnss-engine) :
 * gc_framer, gc_rewrite_1005, gc_encode_frame, gc_encode_1021/1023/1026, ge_helmert_1021,
 * ge_residus_1023, ge_zone_robuste, ge_decimal_year. Rien n'est recodé ici.
 *
 * Fonctions pures (sans réseau ni base) : comparées à l'oracle Rust (oracle-transform) et fuzzées.
 */
#ifndef MH_TRANSFORM_H
#define MH_TRANSFORM_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "serde.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_transfo.h"
#include "gnss_engine/ge_frames.h"
#include "gnss_engine/ge_frames_rtcm.h"

/* ---- lecture et validation (Rules, CoordinateTransformation) ---- */

enum { MH_CT_INTERVAL, MH_CT_PROJ, MH_CT_NGF, MH_CT_ROT, MH_CT_SYS, MH_CT_GRID, MH_CT_HEIGHT, MH_CT_GEOID, MH_CT_N };
enum { MH_RU_REWRITE, MH_RU_FROMREF, MH_RU_KEEP, MH_RU_DROP, MH_RU_MININT, MH_RU_CT, MH_RU_N };

/* Descripteurs des champs pour serde.c ; `ru` est la structure Rules (deny_unknown_fields), `ct`
 * sa sous-structure CoordinateTransformation. */
typedef struct {
	mh_field ct[MH_CT_N];
	mh_field ru[MH_RU_N];
} mh_rules_fields;

void mh_rules_fields_init(mh_rules_fields *x);
void mh_rules_fields_free(mh_rules_fields *x);
/* Rules::validate : nullptr, ou le message (statique ou écrit dans buf). */
const char *mh_rules_validate(const mh_rules_fields *x, char *buf, size_t bl);
/* serde_json::to_value(&rules) en texte compact (clés triées, comme le jsonb relu). 0 ou -1. */
NODISCARD int mh_rules_text(const mh_rules_fields *x, mh_buf *out);

/* Règles relues (champs de Rules). */
typedef struct {
	bool has_rewrite;
	double rewrite[3];
	bool from_reference;
	uint16_t *keep, *drop; /* triés, sans doublon */
	size_t nkeep, ndrop;
	uint16_t *mi_type; /* min_interval_s : clés triées */
	uint32_t *mi_s;
	size_t nmi;
	bool has_ct;
	struct {
		uint32_t interval_s;
		char *projection; /* chaîne (peut contenir \0 : projection_len) */
		size_t projection_len;
		bool ngf_heights;
		bool has_rotation;
		char *rotation;
		size_t rotation_len;
		uint8_t system_id;
		bool has_grid_extent;
		double grid_extent_deg;
		bool has_height_indicator;
		uint8_t height_indicator;
		bool geoid_sign_reversed;
	} ct;
} mh_rules;

/* serde_json::from_value::<Rules>(valeur) pour la valeur JSON `s` (texte d'un jsonb, n octets) :
 * 0 et les règles, ou -1 et le message de serde (sans position : from_value) dans `err`. */
NODISCARD int mh_rules_parse(const char *s, size_t n, mh_rules *out, mh_buf *err);
void mh_rules_free(mh_rules *r);

/* ---- Transformer ---- */

/* TransfoBase : repère de la base, latitude et longitude (degrés), grille du géoïde (ou nullptr). */
typedef struct {
	ge_ref_frame frame;
	double lat, lon;
	const ge_grille_reguliere *geoid;
} mh_transfo_base;

typedef struct {
	const mh_rules *rules; /* emprunté : vit plus longtemps que le Transformer */
	bool has_position;
	double position[3];
	/* Hauteur de l'ARP au-dessus du repère qui a servi à calculer `position` (point_reference.h) ;
	 * écrite dans les 1006 à la place de celle de la source. */
	bool has_hauteur;
	double hauteur_m;
	/* last_sent : une ligne par règle, indexée par satellite pour les éphémérides */
	bool (*mi_has)[64];
	int64_t (*mi_last)[64];
	/* Emetteur (messages de transformation) */
	bool transfo;
	struct {
		uint32_t interval_s;
		uint8_t system_id;
		bool has_height_indicator;
		uint8_t height_indicator;
		ge_convention_rotation convention;
		ge_repere_base repere;
		ge_zone zone;
		uint8_t lcc[GC_MAX_FRAME]; /* trame 1026 déjà encadrée */
		size_t lcc_len;
		bool has_hauteurs;
		gc_residuals1023 hauteurs;
		bool has_ecart;
		double ecart_grille_m;
		bool has_dernier;
		int64_t dernier_ms;
	} e;
	uint64_t passed, dropped, rewritten, transfo_sent;
} mh_transformer;

/* Transformer::new(rules, reference) : `reference` nullptr pour None. 0, ou -1 (mémoire). */
NODISCARD int mh_transformer_init(mh_transformer *t, const mh_rules *rules, const double *reference);
void mh_transformer_free(mh_transformer *t);
/* Propre au hub C : hauteur d'antenne des 1006 réécrites. À appeler après mh_transformer_init. */
void mh_transformer_hauteur(mh_transformer *t, double hauteur_m);
/* with_transformation : 0, ou -1 et le message du Rust dans err. */
NODISCARD int mh_transformer_with_transformation(mh_transformer *t, const mh_transfo_base *b, char *err, size_t el);
/* ecart_grille_m : vrai et la valeur, ou faux (None). */
bool mh_transformer_ecart(const mh_transformer *t, double *ecart);
/* transformation_frames(now_ms) : 0 et les trames ajoutées à `out` (rien si l'intervalle n'est pas
 * écoulé ou l'option absente), ou -1 et le message dans err. */
NODISCARD int mh_transformer_frames(mh_transformer *t, int64_t now_ms, mh_buf *out, char *err, size_t el);
/* apply(trame brute, now_ms) : vrai et la trame à émettre ajoutée à `out`, faux si filtrée. */
bool mh_transformer_apply(mh_transformer *t, const uint8_t *raw, size_t len, int64_t now_ms, mh_buf *out);

#endif
