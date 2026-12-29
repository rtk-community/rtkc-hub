/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Levé absolu d'une base (port de crates/hub/src/survey.rs) : jours couverts, produits IGS/CODE
 * (dépôt manuel, puis téléchargement des finaux avant les rapides), deux PPP statiques
 * (GPS + Galileo, GPS seul) par `mh-ppp post`, et résultat en ITRF2020 et ETRF2000 (ARP, repère,
 * centre de phase L1). La boucle du service (enregistrement du flux, calcul d'un levé en base)
 * vient avec `live` (étape 8 de la migration).
 *
 * Les instants sont ceux d'horodate : secondes depuis 1970 et nanosecondes (0 à 999 999 999).
 */
#ifndef MH_SURVEY_H
#define MH_SURVEY_H

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

typedef struct {
	int64_t secs;
	int32_t nanos;
} mh_hdate;

/* Jour civil UTC : année, jour de l'année, semaine GPS de son minuit. */
typedef struct {
	int32_t year;
	uint32_t doy;
	int64_t week;
} mh_survey_day;

/* Dossier des levés (`SURVEY_DIR`, sinon /var/lib/hub/surveys) : chaîne allouée. */
NODISCARD char *mh_survey_dir(void);
/* PathBuf::join : `base` puis `name` (sans doubler le séparateur) ; chaîne allouée. */
NODISCARD char *mh_path_join(const char *base, const char *name);
/* Jour de l'instant `t` (Day::of). */
mh_survey_day mh_survey_day_of(mh_hdate t);
/* days(a, b) : jours UTC de [a, b] ; tableau alloué (*n jours), nullptr si mémoire épuisée. */
NODISCARD mh_survey_day *mh_survey_days(mh_hdate a, mh_hdate b, size_t *n);
/* Day::fill : {yyyy}, {ddd}, {wwww} remplacés ; ajouté à `out`. */
void mh_survey_fill(const mh_survey_day *d, const char *tpl, mh_buf *out);

/* Famille de produits d'un centre d'analyse (modèles d'URL). */
typedef struct {
	const char *name, *kind;
	const char *const *orbit;
	size_t n_orbit;
	const char *const *clock;
	size_t n_clock;
	const char *const *bias;
	size_t n_bias;
} mh_survey_family;

/* Les familles du Rust (FAMILIES), dans l'ordre. */
const mh_survey_family *mh_survey_families(size_t *n);

typedef struct {
	char **v;
	size_t n, cap;
} mh_paths;

/* Produits trouvés (Products) : chemins alloués. `family` et `kind` sont statiques (ou dans
 * `own`, pour les familles d'un essai). */
typedef struct {
	const char *family, *kind;
	mh_paths sp3, clk, bia;
} mh_survey_products;

void mh_survey_products_free(mh_survey_products *p);
NODISCARD int mh_paths_push(mh_paths *p, const char *s);
void mh_paths_free(mh_paths *p);

/* MultiGzDecoder::new(corps).read_to_end (flate2) : 0 et le contenu ajouté à `out`, ou -1 et le
 * message d'io::Error de flate2 (`*e`, statique). */
NODISCARD int mh_survey_gunzip(const uint8_t *p, size_t n, mh_buf *out, const char **e);
/* fetch(url, dest) : 1 si obtenu (ou déjà là), 0 sinon, -1 et le message (erreur qui arrête la
 * recherche : décompression impossible, écriture). */
NODISCARD int mh_survey_fetch(const char *url, const char *dest, char *err, size_t el);
/* manual_products(dossier, jours) : 1 et *out si complet, 0 sinon. */
NODISCARD int mh_survey_manual_products(const char *dir, const mh_survey_day *days, size_t nd,
					mh_survey_products *out);
/* find_products avec les familles données (essais : modèles réécrits vers 127.0.0.1) :
 * 1 et *out, 0 (aucun jeu), -1 et le message. */
NODISCARD int mh_survey_find_products_in(const mh_survey_family *fams, size_t nf, const mh_survey_day *days,
					 size_t nd, bool want_final_only, mh_survey_products *out, char *err,
					 size_t el);
/* find_products (familles du Rust). */
NODISCARD int mh_survey_find_products(const mh_survey_day *days, size_t nd, bool want_final_only,
				      mh_survey_products *out, char *err, size_t el);

/* SurveyInput. */
typedef struct {
	const char *tag;
	const char *const *source;
	size_t n_source;
	mh_hdate starts_at, ends_at;
	const char *antenna; /* nullptr : None */
	bool has_arp_height;
	double arp_height_m;
} mh_survey_input;

/* assemble(sum, j, p) : résultat, ou nullptr (None). */
/* Pas moyen (s) des solutions d'un calcul (`epochs` de « post »), lacunes ignorées. Faux : moins de trois solutions, ou
 * cadence irrégulière. */
NODISCARD bool mh_survey_step(const json_t *epochs, double *step);
NODISCARD json_t *mh_survey_assemble(const json_t *sum, const mh_survey_input *j, const mh_survey_products *p);
/* compute(inp, p) : 0, *result et *primary (à libérer), ou -1 et le message. `exe` : le
 * programme qui fait `post` (/proc/self/exe pour mh-ppp). Champs propres au C dans *result, en plus de ceux du
 * Rust : check_retained_enu, check_retained_minus_last_enu et galileo_share (mh_survey_sans_propres les retire). */
NODISCARD int mh_survey_compute(const char *exe, const mh_survey_input *inp, const mh_survey_products *p,
				json_t **result, json_t **primary, char *err, size_t el);
void mh_survey_sans_propres(json_t *result);
/* antex_files() : chemins (PPP_ANTEX d'abord, puis les autres .atx de son dossier, triés). */
NODISCARD int mh_survey_antex_files(mh_paths *out);
/* Display de f64 (Rust), pour --arp-height. */
void mh_survey_f64_display(double v, mh_buf *out);
/* Display de Horodate : « 2026-11-25 12:34:56.123 UTC ». */
void mh_hdate_display(mh_hdate t, mh_buf *out);
/* (b - a).whole_minutes() as f64 / 60.0. */
double mh_survey_hours(mh_hdate a, mh_hdate b);

#endif
