/*
 * API des stations v1 (crates/hub/src/api/station.rs) : ce que les routes des stations partagent
 * (station.c) — extracteur `Station` (jeton `st1.`), portées, enveloppe, compteurs, dates de chrono.
 */
#ifndef MH_STATION_H
#define MH_STATION_H

#include <stdint.h>

#include "comptes.h"

/* État facultatif de l’enregistrement, contrat 08. */
NODISCARD bool mh_station_recording_ok(json_t *v);

/* Station authentifiée (station::Station). Appartient à l'appelant : mh_station_free. */
typedef struct {
	char token_id[13];
	char *mountpoint; /* alloué */
	char **scopes;    /* alloués */
	size_t nscopes;
} mh_station;

/* Station::from_request_parts : 0 et `s` rempli, ou -1 et l'erreur écrite. */
NODISCARD int mh_station_auth(mh_ctx *c, mh_db *db, mh_station *s);
void mh_station_free(mh_station *s);
/* Station::require : vrai si la portée est dans le jeton, sinon 403 scope_missing écrit. */
NODISCARD bool mh_station_require(mh_ctx *c, const mh_station *s, const char *scope);
/* Station::require_vpn (garde des mises à jour) : vrai si permis, sinon 403 vpn_required écrit. */
NODISCARD bool mh_station_require_vpn(mh_ctx *c);

/* station::instance_id : 0, ou -1 et l'erreur écrite (503). */
NODISCARD int mh_station_instance(mh_ctx *c, mh_db *db, char out[64]);
/* station::envelope (api_version, mountpoint, hub_instance_id, time_scale). */
NODISCARD json_t *mh_station_envelope(const char *mp, const char *instance);
/* station::counters (source, référence, dernier événement) : 0, ou -1 et l'erreur écrite. */
NODISCARD int mh_station_counters(mh_ctx *c, mh_db *db, const char *mp, int64_t out[3]);
/* StationError avec des champs en plus (details) ; prend `details`. */
void mh_station_error_details(mh_ctx *c, int status, const char *code, const char *msg, long retry,
			      json_t *details);

/* ---- dates (chrono) ---- */
/* Maintenant (CLOCK_REALTIME) en secondes et nanosecondes. */
void mh_now_utc(int64_t *secs, int32_t *nanos);
/* station::utc : « AAAA-MM-JJTHH:MM:SS.mmmZ » (années hors de 0..9999 signées comme chrono) ;
 * faux hors de la plage de chrono. */
NODISCARD bool mh_utc_fmt(int64_t secs, int32_t nanos, char out[48]);
/* utc(Utc::now()) en valeur JSON. */
NODISCARD json_t *mh_utc_now_json(void);
/* Horodate::parse_from_rfc3339 (seconde intercalaire lue 59,999999999) : vrai et l'instant. */
NODISCARD bool mh_rfc3339(const char *s, size_t n, int64_t *secs, int32_t *nanos);
/* DateTime::<Utc>::from_timestamp_millis : faux hors de la plage de chrono. */
NODISCARD bool mh_from_millis(int64_t ms, int64_t *secs, int32_t *nanos);
/* Horodatage texte de PostgreSQL en secondes et nanosecondes. */
NODISCARD bool mh_pg_ts(const char *pg, int64_t *secs, int32_t *nanos);

/* station::round : (x · 10^d).round() / 10^d, null si absent ou non fini ; prend rien. */
NODISCARD json_t *mh_round_json(bool some, double x, int digits);
/* uuid::Uuid::parse_str puis to_string (minuscules, tirets) ; faux si illisible. */
NODISCARD bool mh_uuid_parse(const char *s, size_t n, char out[37]);

/* updates::public_key (clé publique de signature `ed25519:<base64>`, gardée en mémoire), ou
 * nullptr si le dépôt est inaccessible ; allouée. */
NODISCARD char *mh_updates_public_key(mh_ctx *c, mh_db *db);
/* updates::key_rotations : tableau JSON (vide si la base refuse). */
NODISCARD json_t *mh_updates_key_rotations(mh_db *db);

/* base64 STANDARD (crate base64 0.22 : bourrage canonique, bits de fin nuls) : 0, ou -1. */
NODISCARD int mh_b64_std_decode(const char *s, size_t n, mh_buf *out);
/* Fichier texte entier en UTF-8 valide (read_to_string) ; alloué, ou nullptr. */
NODISCARD char *mh_read_text(const char *dir, const char *name, size_t *len);
/* tls::public_info sans la méta : certificat de l'AC (alloué) et son empreinte « AA:BB:… ». */
NODISCARD bool mh_tls_public_info(const mh_config *cfg, char **ca, size_t *cal, char fp[100]);

/* ---- preuve d'appairage (pairing_proof.rs) ---- */
/* parse_pub : « ed25519:<base64 de 32 octets> ». */
NODISCARD bool mh_pairing_parse_pub(const char *s, size_t n, unsigned char out[32]);
/* verify_request : nullptr si la signature de la requête est bonne, sinon le message du Rust. */
NODISCARD const char *mh_pairing_verify(const mh_ctx *c, const unsigned char pub[32], const char *method,
					const char *path, const char *body, size_t blen);
/* code (§ 20.2) : 0 et « XXXX-XXXX », ou -1. */
NODISCARD int mh_pairing_code(const char *ca_fp, const char *station_pub, const char *station_nonce,
			      const char *hub_nonce, char out[10]);

/* pairing::tls_only (routes_enrol.c) : vrai en HTTPS, sinon 403 « tls_required » écrit ; puis
 * mh_pairing_no_store pose « cache-control: no-store » sur la réponse de la route. */
NODISCARD bool mh_pairing_tls_only(mh_ctx *c);
void mh_pairing_no_store(mh_ctx *c);

/* station::mint_token_tx dans la transaction ouverte (routes_station_tokens.c) : 0, le jeton
 * « st1.<id>.<secret> » et son identifiant ; sinon -1, transaction annulée et ApiError écrite. */
NODISCARD int mh_station_mint_tx(mh_ctx *c, mh_db *db, const char *mp, size_t mpl, char *const *sv, const size_t *svl,
				 size_t nsv, bool has_days, int64_t days, int64_t actor, char token[64], char id[13]);

#endif
