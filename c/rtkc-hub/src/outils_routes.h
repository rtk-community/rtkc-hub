/*
 * Outils des routes de l'étape 2 (suite) : paramètres typés comme ceux de sqlx, résultat JSON
 * d'une requête, droits (AuthUser::require, require_staff).
 */
#ifndef MH_OUTILS_ROUTES_H
#define MH_OUTILS_ROUTES_H

#include "comptes.h"
#include "text.h"

/* Précondition des commandes VBS depuis Vigie (routes_demo.c). */
NODISCARD bool mh_vbs_exploitation(mh_ctx *c, mh_db *db, const mh_user *u);

/* OID des types que sqlx annonce pour ses paramètres (bool, i64, i32, &str, f64, Value). */
#define MH_OID_BOOL 16u
#define MH_OID_INT8 20u
#define MH_OID_INT4 23u
#define MH_OID_TEXT 25u
#define MH_OID_FLOAT8 701u
#define MH_OID_JSONB 3802u

/* Display de f64 (Rust) : mh_f64_display, dans text.h. */
/* f64 en texte relu exactement par float8in (« %.17g », NaN, Infinity). */
void mh_f64s(double v, char out[40]);

/* Valeur JSON de la première colonne de la première ligne (query_scalar::<Value>), relue comme
 * serde_json ; prend `r`. nullptr et l'erreur écrite si la requête a échoué, rendu aucune ligne
 * ou NULL (sqlx : erreur de décodage), ou un JSON illisible. */
NODISCARD json_t *mh_json_cell(mh_ctx *c, PGresult *r);
/* Idem, puis réponse 200 avec la valeur. */
void mh_json_reply(mh_ctx *c, PGresult *r);

/* AuthUser::require_staff, require : vrai si permis, sinon 403 écrit. */
NODISCARD bool mh_staff(mh_ctx *c, const mh_user *u);
NODISCARD bool mh_require(mh_ctx *c, const mh_user *u, mh_role min);
/* Texte lié par sqlx contenant un octet nul : PostgreSQL le refuse (erreur interne). Vrai si `s`
 * en contient un, et l'erreur 500 écrite. */
NODISCARD bool mh_nul_500(mh_ctx *c, const char *s, size_t n);

/* station::utc : horodatage texte de PostgreSQL (UTC) écrit « AAAA-MM-JJTHH:MM:SS.mmmZ »
 * (format de chrono %.3f : millisecondes tronquées). Faux si le texte ne se lit pas. */
NODISCARD bool mh_utc3(const char *pg, char out[40]);
/* Horodatage texte de PostgreSQL (UTC, années 0000 à 9999) en microsecondes depuis 1970. */
NODISCARD bool mh_pg_ts_epoch_us(const char *pg, int64_t *us);
/* Idem en valeur JSON (chaîne), ou null si la cellule est NULL. */
NODISCARD json_t *mh_utc3_cell(const PGresult *r, int row, int col);
/* chars().filter(|c| !c.is_control()) dans `out` (texte UTF-8 valide), puis, si `take` > 0,
 * seulement les `take` premiers caractères gardés. */
void mh_strip_control(const char *s, size_t n, size_t take, mh_buf *out);

/* decipede::station_base_url (routes_core.c) : adresse HTTPS du hub pour les stations ; allouée. */
NODISCARD char *mh_station_base_url(const mh_config *cfg);

/* Jeton de réseau Decipede (routes_decipede.c) : 1 s'il existe, 0 sinon, -1 si la base ne répond pas. */
NODISCARD int mh_decipede_jeton(mh_db *db);

/* From<sqlx::Error> for StationError : 503 « unavailable », nouvel essai dans 30 s ; prend `r`. */
void mh_station_unavailable(mh_ctx *c, PGresult *r);
/* rover_devices::rate_limit (60 par minute et par adresse) : vrai si permis, sinon 429 écrit. */
NODISCARD bool mh_rover_rate_limit(mh_ctx *c);

#endif
