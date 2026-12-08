/*
 * Outils communs aux routes des mises à jour et des firmwares (routes_updates.c,
 * routes_updates_st.c, routes_receivers.c).
 */
#ifndef MH_ROUTES_UPD_H
#define MH_ROUTES_UPD_H

#include "comptes.h"
#include "updates.h"

/* Numéro de la colonne `name` (colonnes « r.* »), -1 si absente. */
NODISCARD int mh_upd_col(const PGresult *r, const char *name);
/* Cellules en valeurs JSON comme sqlx puis serde : NULL (ou colonne absente) → null. */
NODISCARD json_t *mh_upd_text(const PGresult *r, int i, int k);
NODISCARD json_t *mh_upd_i64(const PGresult *r, int i, int k);
NODISCARD json_t *mh_upd_f64(const PGresult *r, int i, int k);
/* DateTime<Utc> écrit par serde (AutoSi, « Z »). */
NODISCARD json_t *mh_upd_ts(const PGresult *r, int i, int k);
/* jsonb relu comme serde_json::Value. */
NODISCARD json_t *mh_upd_val(const PGresult *r, int i, int k);
/* sreply des routes des stations : content-type application/json et x-request-id. Prend `v`. */
void mh_upd_sreply(mh_ctx *c, int status, json_t *v);
void mh_upd_sha256_hex(const char *b, size_t n, char out[65]);
/* En-tête lu comme `h.get(n).and_then(to_str).map(str::trim)` : faux si absent ou illisible. */
bool mh_upd_header(const mh_ctx *c, const char *name, const char **p, size_t *n);
/* create_dir_all : 0 ou errno. */
NODISCARD int mh_upd_mkdirs(const char *path);
/* std::fs::write : 0 ou errno. */
NODISCARD int mh_upd_write_file(const char *path, const char *b, size_t n);
/* tokio::fs::read : 0, ou -1. */
NODISCARD int mh_upd_read_file(const char *path, mh_buf *out);
/* Binaire avec reprise (« Range: bytes=N- ») : 200 ou 206, accept-ranges, etag (si non nul),
 * content-range. */
void mh_upd_send_file(mh_ctx *c, const mh_buf *bytes, const char *etag);
void mh_upd_now(int64_t *s, int32_t *ns);

#define MH_OID_TIMESTAMPTZ 1184u

/* Demande de plan de mise à jour (NewRollout lu) : version publiée, nom (facultatif), plan par
 * lots, stations visées (liste, réseau, toutes), échecs tolérés (facultatif). */
typedef struct {
	int64_t release_id;
	const char *name;
	size_t name_len;
	bool has_name;
	const mh_plan *plan;
	char *const *mps;
	const size_t *mpl;
	size_t nmps;
	const char *network;
	size_t network_len;
	bool has_network;
	bool all;
	bool has_max_failures;
	int64_t max_failures;
} mh_upd_demande;

/* Cœur de rollout_create (routes_updates.c), droits déjà vérifiés par l'appelant : plan, entrées
 * par station, évènements des stations et journal de modération (acteur `u`). `tx` vrai : la
 * transaction est ouverte par l'appelant (ni BEGIN ni COMMIT ici ; ROLLBACK en cas d'erreur).
 * 0 et le numéro du plan, ou -1 et l'erreur écrite. */
NODISCARD int mh_upd_rollout_creer(mh_ctx *c, mh_db *db, const mh_user *u, const mh_upd_demande *d, bool tx,
				   int64_t *id);

#endif
