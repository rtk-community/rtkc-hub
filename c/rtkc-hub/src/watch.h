/*
 * Surveillance automatique des bases (crates/hub/src/watch.rs) : diagnostic par règles,
 * enregistrement du verdict (base_watch), alertes par verdict, actions automatiques
 * (rétrogradation, quarantaine, correction de la position déclarée, retour à l'actif).
 * Tâches de fond voisines du poller : receivers::check_stalled, db::purge, db::privacy_check.
 */
#ifndef MH_WATCH_H
#define MH_WATCH_H

#include "buf.h"
#include "compat.h"
#include "config.h"
#include "db.h"
#include "fleet.h"

typedef struct {
	bool enabled;
	double move_warn_m, move_crit_m;
	int32_t sustain_min;
	bool auto_degrade, auto_quarantine, auto_restore, notify_owner, auto_correct;
	double correct_after_h;
} mh_watch_config;

/* Option<f64> */
typedef struct {
	bool some;
	double v;
} mh_optf;

typedef struct {
	int64_t ppp_n;
	mh_optf ppp_dh_med, ppp_du_med, ppp_off_ratio, ppp_dh_prev;
	const char *pos_source; /* "rtk", "ppp", "réseau" ou "" */
	mh_optf pos1005_dev_m;
	int64_t reconnects_1h;
	mh_optf latency_ms, latency_ms_24h, crc_ratio, epoch_gap_ratio, sats, sats_24h, silent_s;
	const char *state, *origin;
} mh_evidence;

/* MH_V_UNCERTAIN (« uncertain ») est PROPRE AU HUB C : jamais rendu par mh_diagnose, seulement par
 * mh_diagnose_c quand le réglage « ne peut pas juger » est allumé (voir plus bas). */
typedef enum {
	MH_V_OK,
	MH_V_MOVED,
	MH_V_NETWORK,
	MH_V_EQUIPMENT,
	MH_V_SILENT,
	MH_V_UNKNOWN,
	MH_V_UNCERTAIN
} mh_verdict;
const char *mh_verdict_str(mh_verdict v);

/* watch::diagnose (pure) : verdict, confiance, résumé (écrit dans `summary`). */
mh_verdict mh_diagnose(const mh_evidence *e, const mh_watch_config *c, double silent_after_s, double *confidence,
		       mh_buf *summary);
/*
 * « Ne peut pas juger », PROPRE AU HUB C (docs/hub-c/surveillance-incertaine.md ; écart voulu avec le
 * hub Rust, ÉTEINT PAR DÉFAUT). Le diagnostic du Rust (mh_diagnose) rend « ok » dès qu'aucune règle
 * d'anomalie ne s'applique, même quand rien ne permet de dire que l'antenne n'a pas bougé. Réglage
 * allumé, un « ok » qui n'est pas appuyé par assez de positions devient « uncertain », confiance 0,
 * avec la raison dans le résumé. Aucun seuil nouveau : ce sont les seuils que la règle
 * « antenne déplacée » de mh_diagnose emploie déjà pour conclure (3 solutions, 80 % des solutions).
 *
 *   MH_WI_SANS_POSITION  aucune solution assez précise sur la période (PPP, RTK ou réseau) : le
 *                        flux est régulier, mais la position n'est pas contrôlée
 *   MH_WI_PEU_SOLUTIONS  1 ou 2 solutions : il en faut 3 pour conclure, dans un sens ou dans l'autre
 *   MH_WI_PARTAGE        écart médian au-delà du seuil d'alerte (move_warn_m), mais moins de 80 % des
 *                        solutions au-delà : ni « déplacée » ni « stable »
 *   MH_WI_DISPERSE       l'inverse : écart médian sous le seuil, mais 80 % des solutions ou plus
 *                        au-delà (les unes à l'horizontale, les autres à la verticale)
 * Source « réseau » (ajustement du réseau) : il y a toujours 3 solutions au moins, et la « part »
 * vaut 1 si le contrôle du réseau dit « déplacée », 0 sinon. Les deux derniers cas se lisent donc
 * « écart au-delà du seuil, mais le contrôle du réseau ne dit pas déplacée », et l'inverse.
 *
 * Réglage : clé MH_WATCH_INCERTAIN_CLE de `settings`, {"enabled": bool} ; absent ou illisible :
 * éteint (sortie de mh_diagnose_c identique, octet pour octet, à celle de mh_diagnose).
 */
#define MH_WATCH_INCERTAIN_CLE "surveillance:incertitude"
enum { MH_WI_SOLUTIONS_MIN = 3 }; /* le « ppp_n >= 3 » de mh_diagnose */
#define MH_WI_PART_MIN 0.8	  /* le « off >= 0.8 » de mh_diagnose */

typedef enum {
	MH_WI_JUGE,
	MH_WI_SANS_POSITION,
	MH_WI_PEU_SOLUTIONS,
	MH_WI_PARTAGE,
	MH_WI_DISPERSE
} mh_watch_incertitude;

/* Ce qui empêche de dire « stable » d'après les indices (MH_WI_JUGE : rien). Ne vaut que pour un
 * diagnostic « ok » de mh_diagnose. */
NODISCARD mh_watch_incertitude mh_watch_incertitude_de(const mh_evidence *e, const mh_watch_config *c);

/* mh_diagnose, puis, si `incertain` est vrai et que le verdict est « ok » sans assez de positions :
 * MH_V_UNCERTAIN, confiance 0 et résumé remplacé par la raison. `summary` doit être vide à l'appel.
 * `incertain` faux : exactement mh_diagnose. */
mh_verdict mh_diagnose_c(const mh_evidence *e, const mh_watch_config *c, double silent_after_s, bool incertain,
			 double *confidence, mh_buf *summary);

/* Résumé destiné au suivi et aux alertes. Le diagnostic historique ci-dessus garde ses textes
 * pour les comparaisons. Les mêmes mesures et seuils alimentent les deux formulations. */
mh_verdict mh_diagnose_publie(const mh_evidence *e, const mh_watch_config *c, double silent_after_s, bool incertain,
			 double *confidence, mh_buf *summary);

/* Alertes de la surveillance quand le verdict est « ne peut pas juger » : vrai si l'alerte ouverte du
 * genre `alerte` doit rester telle quelle (ni fermée, ni rouverte, ni réécrite). C'est le cas de
 * « antenne déplacée » seulement : le hub ne sait plus dire si l'antenne est revenue, il ne ferme
 * donc pas l'alerte de lui-même. Les autres (accès internet, équipement, hors ligne) se ferment
 * comme avec « ok » : le flux est mesuré, et il est régulier. Tout autre verdict : faux. */
NODISCARD bool mh_watch_alerte_gardee(mh_verdict verdict, mh_verdict alerte);

/* Lecture du réglage (valeur JSON de settings) : faux si illisible, et *actif vaut alors faux. */
NODISCARD bool mh_watch_incertain_lire(const char *txt, size_t n, bool *actif);

/* serde_json::to_value(Evidence) écrit comme serde_json (réels non finis en null). */
void mh_evidence_json(const mh_evidence *e, mh_buf *out);
/* Rust format!("{:.N}") / format!("{:+.N}") d'un f64. */
void mh_rs_fixed(mh_buf *out, double v, int prec, bool plus);

/* Changement d'état automatique rendu par mh_watch_run_once. */
typedef struct {
	char *mountpoint, *state;
} mh_watch_change;

/* watch::run_once : 0 et les changements (à libérer par mh_watch_changes_free), ou -1 (err). *near
 * (propre au hub C, near.h) : une base est sortie de NEAR ou y est revenue, sourcetable à refaire. */
NODISCARD int mh_watch_run_once(mh_db *db, double silent_after_s, const mh_common_mode *common,
				mh_watch_change **out, size_t *n, bool *near, char *err, size_t el);
void mh_watch_changes_free(mh_watch_change *v, size_t n);

/* receivers::check_stalled : 0, ou -1 (err). */
NODISCARD int mh_receivers_check_stalled(mh_db *db, char *err, size_t el);
/* db::purge : 0 et le nombre de lignes, ou -1 (err) ; db::privacy_check : écarts joints par
 * « ; » dans `out` (vide si aucun), 0 ou -1. ROVER_TRACK_HOURS lu à chaque appel. */
NODISCARD int mh_db_purge(mh_db *db, int64_t retention_days, uint64_t *n, char *err, size_t el);
/* QC_DETAIL_DAYS : jours de contrôle qualité gardés en détail avant le résumé horaire (0 : pas de
 * résumé). `s` peut être nul ; *bad dit que la valeur est illisible. */
int32_t mh_qc_detail_days(const char *s, bool *bad);
NODISCARD int mh_privacy_check(mh_db *db, int64_t retention_days, mh_buf *out, char *err, size_t el);
/* db::retention_interval_days : faux si None. */
NODISCARD bool mh_retention_interval_days(int64_t days, int64_t factor, int32_t *out);

#endif
