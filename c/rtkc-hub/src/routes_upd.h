/*
 * Outils communs aux routes des mises à jour et des firmwares (routes_updates.c,
 * routes_updates_st.c, routes_receivers.c).
 */
#ifndef MH_ROUTES_UPD_H
#define MH_ROUTES_UPD_H

#include "comptes.h"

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

#endif
