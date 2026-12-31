/*
 * Évaluation des rovers à partir de leurs trames GGA (crates/hub/src/rovers.rs) : type d'usage
 * d'après le mouvement, logiciel d'après le User-Agent, qualité du fix, règles de modération.
 * Fonctions pures, sans base de données : comparées à l'oracle Rust (tools/compare_rovers.py).
 *
 * Mêmes calculs dans le même ordre que le Rust (f64, libm de la glibc, arrondis de Rust :
 * round = round de C, f64::min/max = fmin/fmax, `%` = fmod), pour des résultats identiques au bit.
 *
 * Pour la dispersion, les longitudes sont ramenées à ±180° de la première avant la moyenne.
 * Cela corrige le classement des pistes qui franchissent l’antiméridien, sans modifier les GGA.
 *
 * Différence voulue (« C plus strict ») : les fenêtres glissantes (échantillons, compteurs,
 * sauts) sont bornées à MH_RV_MAX éléments ; au-delà, le plus ancien est retiré. Le Rust n'a pas
 * de borne ; en usage normal (une GGA par tour de 5 s), une fenêtre de 10 minutes en tient 120.
 */
#ifndef MH_ROVERS_H
#define MH_ROVERS_H

#include <stddef.h>
#include <stdint.h>
#include <jansson.h>

#include "buf.h"
#include "compat.h"

#define MH_RV_WINDOW_MS ((int64_t)10 * 60000)
#define MH_RV_JUMP_SPEED_MS 150.0
#define MH_RV_MAX 4096

typedef enum {
	MH_RV_INCONNU = 0,
	MH_RV_STATIQUE,
	MH_RV_PIETON,
	MH_RV_AGRICOLE,
	MH_RV_VEHICULE,
	MH_RV_DRONE,
	MH_RV_POSITION_FIXE,
	MH_RV_MOBILE,
	MH_RV_NCLASS
} mh_rv_class;

/* Class::as_str */
const char *mh_rv_class_str(mh_rv_class c);

/* Une trame GGA valide (rovers::Sample). */
typedef struct {
	int64_t t_ms;
	double lat, lon;
	bool has_alt, has_nsats, has_hdop, has_diff_age, has_utc;
	double alt;
	int32_t quality;
	int32_t nsats;
	double hdop, diff_age;
	double utc_s;
} mh_rv_sample;

/* rovers::parse_utc : vrai et les secondes du jour. Le Rust panique si l'octet 2 ou 4 coupe un
 * caractère UTF-8 (tranche de &str) : ici, faux. */
NODISCARD bool mh_rv_parse_utc(const char *s, size_t n, double *out);

/* rovers::software : libellé (dans `label`) et indice d'usage (MH_RV_INCONNU : aucun).
 * `ua` == nullptr : None. */
void mh_rv_software(const char *ua, size_t n, mh_buf *label, mh_rv_class *hint);

typedef struct {
	size_t samples;
	double span_s, spread_m;
	bool has_speed_median, has_speed_p90, has_vertical_p90, has_alt_range;
	double speed_median_ms, speed_p90_ms, vertical_p90_ms, alt_range_m;
	uint32_t u_turns;
	bool frozen_utc, identical_positions;
} mh_rv_motion;

typedef struct {
	int64_t t, a, b;
} mh_rv_count;

typedef struct {
	int64_t t;
	double v;
} mh_rv_jump;

/* rovers::Track. Les fenêtres sont des anneaux (début, longueur, capacité). */
typedef struct {
	mh_rv_sample *s;
	size_t s0, sn, scap;
	mh_rv_count *c;
	size_t c0, cn, ccap;
	mh_rv_jump *j;
	size_t j0, jn, jcap;
	int64_t started_ms, gga_count, gga_bad;
	bool has_first_gga, has_first_fix, has_alt_min, has_alt_max, has_distance_max;
	int64_t first_gga_ms, first_fix_ms;
	double time_fix_s, time_float_s, time_dgnss_s, time_single_s;
	uint32_t fix_losses, jumps;
	double travelled_m, max_speed_ms, alt_min, alt_max, distance_max_km;
	bool cs_has[MH_RV_NCLASS];
	double cs[MH_RV_NCLASS]; /* class_seconds (HashMap : entrée présente ou non) */
	mh_rv_class class_;
	double confidence;
	bool has_last_classified;
	int64_t last_classified_ms;
	bool oom; /* une fenêtre n'a pas pu grandir (mémoire) */
} mh_rv_track;

void mh_rv_track_init(mh_rv_track *t, int64_t started_ms);
void mh_rv_track_free(mh_rv_track *t);
void mh_rv_counts(mh_rv_track *t, int64_t now_ms, int64_t count, int64_t bad);
void mh_rv_window_counts(const mh_rv_track *t, int64_t *ok, int64_t *bad, double *span);
/* Track::push : vrai et la vitesse dans *jump si le déplacement est un saut. */
bool mh_rv_push(mh_rv_track *t, const mh_rv_sample *s, double *jump);
void mh_rv_recent_jumps(const mh_rv_track *t, size_t *n, double *vmax);
const mh_rv_sample *mh_rv_last(const mh_rv_track *t);
NODISCARD bool mh_rv_current_speed(const mh_rv_track *t, double *v);
/* Track::motion ; -1 si la mémoire manque. */
NODISCARD int mh_rv_motion_of(const mh_rv_track *t, mh_rv_motion *m);
/* Track::classify ; -1 si la mémoire manque (rien n'est changé). */
NODISCARD int mh_rv_classify(mh_rv_track *t, int64_t now_ms, mh_rv_class hint, mh_rv_class *c, double *conf);
/* Track::dominant. `tie` : vrai si plusieurs classes ont la durée la plus longue (le Rust prend
 * alors la dernière dans l'ordre d'un HashMap, tiré au hasard). */
mh_rv_class mh_rv_dominant(const mh_rv_track *t, bool *tie);
NODISCARD bool mh_rv_ttff(const mh_rv_track *t, double *s);
void mh_rv_classify_motion(const mh_rv_motion *m, bool has_q, int32_t q, mh_rv_class hint, mh_rv_class *c,
			   double *conf);

/* rovers::Flag : message alloué ; details : valeur JSON (nullptr pour Null), possédée. */
typedef struct {
	const char *code, *level;
	char *message;
	json_t *details;
} mh_rv_flag;

typedef struct {
	int64_t now_ms;
	bool source_virtual;
	bool has_distance;
	double distance_km, max_distance_km;
} mh_rv_ctx;

/* rovers::session_flags : 0 et jusqu'à 6 signalements (à libérer par mh_rv_flags_free), ou -1. */
NODISCARD int mh_rv_session_flags(const mh_rv_track *t, const mh_rv_ctx *ctx, mh_rv_flag out[6], size_t *n);
void mh_rv_flags_free(mh_rv_flag *f, size_t n);

#endif
