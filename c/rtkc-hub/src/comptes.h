/*
 * Comptes (étape 1) : ce que les routes partagent.
 *   - lecture des corps JSON comme axum (mh_body) ;
 *   - compte de la requête (auth.rs : AuthUser, tls_admin_guard ; garde.rs : dev_admin) ;
 *   - sessions du navigateur (sessions.rs) ;
 *   - alertes de sécurité (alerts.rs : raise ; securite.rs : alerte) ;
 *   - dates au format de chrono.
 */
#ifndef MH_COMPTES_H
#define MH_COMPTES_H

#include "app.h"
#include "db.h"
#include "mh_auth.h"
#include "serde.h"

/* ---- corps JSON ---- */
/* Lit le corps dans `f` ; sinon répond 400 « corps de requête invalide : … » et rend -1. */
NODISCARD int mh_body(mh_ctx *c, const char *struct_name, mh_field *f, size_t nf);
/* Idem pour une structure en #[serde(deny_unknown_fields)]. */
NODISCARD int mh_body_deny(mh_ctx *c, const char *struct_name, mh_field *f, size_t nf);
/* axum::Json<T> seul (sans Body<T>) : 0, ou -1 et le rejet d'axum (415, 400, 422, text/plain). */
NODISCARD int mh_body_axum(mh_ctx *c, const char *struct_name, mh_field *f, size_t nf);
/* Body<serde_json::Value> : 0 et la valeur (à libérer), ou -1 et la réponse 400 écrite. */
NODISCARD int mh_body_value(mh_ctx *c, json_t **out);

/* ---- adresse du client (clientip::client_ip), en texte comme IpAddr::to_string ---- */
void mh_client_ip_text(const mh_ctx *c, char out[64]);
/* La requête est-elle arrivée en HTTPS (écouteur TLS, ou X-Forwarded-Proto: https) ? */
NODISCARD bool mh_https(const mh_ctx *c);
/* Valeur d'un en-tête si elle est en ASCII visible (HeaderValue::to_str), sinon NULL. */
NODISCARD const mh_slice *mh_header_str(const mh_ctx *c, const char *name);

/* ---- compte de la requête ---- */
typedef struct {
	int64_t id;
	char *name; /* alloué ; peut contenir des octets nuls (name_len fait foi) */
	size_t name_len;
	mh_role role;
	bool agent;
	char sid[49]; /* session du jeton présenté ; vide : jeton sans session */
} mh_user;

/* Adresse brute de la connexion : boucle locale ou tunnel WireGuard (WG_SUBNET, 10.88.0 par défaut). */
NODISCARD bool mh_peer_tunnel(const unsigned char *ip, size_t len);
/* auth::tls_admin_allowed */
NODISCARD bool mh_tls_admin_allowed(const mh_ctx *c);
/* AuthUser::from_request_parts : 0 et `u` rempli, ou -1 et la réponse d'erreur écrite. */
NODISCARD int mh_auth_user(mh_ctx *c, mh_db *db, mh_user *u);
void mh_user_free(mh_user *u);

/* ---- sessions du navigateur ---- */
#define MH_SESSION_COOKIE "rtkc_hub_session"
/* sessions::cookie_token : jeton du cookie (≤ 128 octets) dans out[129], vrai s'il y en a un. */
NODISCARD bool mh_cookie_token(const mh_ctx *c, char out[129]);
void mh_set_cookie(mh_ctx *c, const char *token, bool https);
void mh_clear_cookie(mh_ctx *c, bool https);
/* sessions::create : 0, le jeton (48 caractères) dans token et le numéro de la session
 * (user_sessions.id, 16 caractères) dans sid, ou -1 (erreur base). */
NODISCARD int mh_session_create(mh_db *db, int64_t user_id, const char *ip, const char *agent,
				size_t agent_len, char token[49], char sid[17]);
/* sessions::revoke_* : nombre de sessions révoquées, -1 si la base refuse. */
NODISCARD long mh_session_revoke_token(mh_db *db, const char *token);
/* Révoque la session `sid` du compte `user_id` (celle d'un jeton JWT : champ « sid »). */
NODISCARD long mh_session_revoke_sid(mh_db *db, const char *sid, int64_t user_id);
/* Jeton JWT de l'en-tête « Authorization: Bearer … » de la requête, signature vérifiée : vrai et
 * `out` rempli (à libérer : mh_claims_free). Ne dit rien de la session ni du compte. */
NODISCARD bool mh_bearer_claims(const mh_ctx *c, mh_claims *out);
NODISCARD long mh_session_revoke_all(mh_db *db, int64_t user_id);
void mh_sha256_hex(const char *s, size_t n, char out[65]);

/* ---- alertes ---- */
/* alerts::raise ; vrai si l'alerte est nouvelle. */
bool mh_alert_raise(mh_db *db, const char *key, const char *level, const char *source,
		    const char *message);
/* Idem avec la base concernée (mountpoint, ou nullptr). */
bool mh_alert_raise_mp(mh_db *db, const char *key, const char *level, const char *source,
		       const char *mountpoint, const char *message);
/* Idem avec les données de l'alerte (`data` : texte JSON, ou nullptr pour None). */
bool mh_alert_raise_data(mh_db *db, const char *key, const char *level, const char *source,
			 const char *mountpoint, const char *message, const char *data);
/* agent::check_scope puis agent::authenticate (jeton `ai1.`) : 0 et `u` (compte lecteur marqué
 * agent), ou -1 et l'erreur écrite (403 hors de la portée, 401, 429). */
NODISCARD int mh_agent_auth(mh_ctx *c, mh_db *db, const char *tok, size_t n, mh_user *u);
/* alerts::escalate : relève l'alerte ouverte au niveau donné (jamais ne l'abaisse) ; vrai si elle a
 * changé. */
bool mh_alert_escalate(mh_db *db, const char *key, const char *level, const char *message);
/* alerts::resolve ; vrai si une alerte ouverte a été close. */
bool mh_alert_resolve(mh_db *db, const char *key);
/* alerts::notify_event (pg_notify sur « hub_events ») ; prend `ev`. */
void mh_notify_event(mh_db *db, json_t *ev);
/* Alertes que la base refuse d'inscrire (alertes_directes.h, posé au démarrage des services ; nullptr : rien). */
typedef struct {
	/* refusée : à dire sans elle */
	void (*refusee)(mh_db *db, const char *cle, const char *level, const char *source, const char *mp, const char *message);
	/* avant d'inscrire : 'n' jamais dite, 's' déjà envoyée seule, 'g' dite dans un message groupé, 'e' envoi en échec */
	char (*deja_dite)(const char *cle, const char *level);
	void (*inscrite)(const char *cle); /* elle est dans la base */
	void (*finie)(const char *cle);	   /* résolue sans y être jamais entrée */
} mh_alertes_refusees;
extern const mh_alertes_refusees *mh_alertes_refus;
/* securite::alerte (clé préfixée « securite: », source « securite ») ; une alerte nouvelle est
 * envoyée par courriel aux administrateurs (SMTP_URL et SMTP_FROM réglés). */
void mh_securite_alerte(mh_ctx *c, mh_db *db, const char *cle, const char *level,
			const char *message);
/* Idem sans requête (hubctl : securite::reset_password_local). */
void mh_securite_alerte_cfg(const mh_config *cfg, mh_db *db, const char *cle, const char *level,
			    const char *message);
/* Courriel à chaque administrateur qui a une adresse ; rien si l'envoi de courriel n'est pas réglé. */
void mh_courriel_admins(const mh_config *cfg, mh_db *db, const char *sujet, const char *message);

/* securite::evenement : alerte « quoi:<millisecondes> » (niveau warning) avec le message des
 * actions d'administrateur. */
void mh_securite_evenement(mh_ctx *c, mh_db *db, const char *quoi, const char *detail);

/* Erreur de base (sqlx::Error → ApiError) : 23505 → 409, 23503 → 400, sinon 500. */
void mh_db_error(mh_ctx *c, const PGresult *r);

/* ---- outils des routes (routes_comptes.c) ---- */
/* Connexion prêtée pour la durée de la route ; nullptr et 500 si aucune. */
NODISCARD mh_db *mh_db_or_500(mh_ctx *c);
/* Garde tls_admin (route_layer des routes /auth/…) : faux et 403 écrit si refusé. */
NODISCARD bool mh_guard_tls_admin(mh_ctx *c);
void mh_i64s(int64_t v, char out[32]);
void mh_no_store(mh_ctx *c);
/* Path<i64> d'axum : 0, ou -1 et la réponse 400 « Invalid URL: Cannot parse … » écrite. */
NODISCARD int mh_path_id(mh_ctx *c, const char *name, int64_t *id);
NODISCARD bool mh_path_i64(const char *s, int64_t *out);
/* Action critique : double authentification activée, si elle est exigée de ce compte. 0, ou -1 et
 * l'erreur écrite. À réserver à ce qui donne la main sur le hub ou sur le matériel, sort des secrets
 * ou peut tout effacer ou couper : comptes, IA, clés, publications, sauvegardes, stockage, bascule,
 * DNS, réglages du caster. Jamais pour le travail courant (décision du propriétaire, 29/12/2026). */
NODISCARD int mh_step_up(mh_ctx *c, mh_db *db, const mh_user *u);
/* mfa::enabled : 1, 0, ou -1 (erreur écrite). */
NODISCARD int mh_mfa_enabled(mh_ctx *c, mh_db *db, int64_t id);
/* api::mfa::check_password : 0, ou -1 (erreur écrite). */
NODISCARD int mh_check_password(mh_ctx *c, mh_db *db, const mh_user *u, const char *pw, size_t pwl);
NODISCARD int mh_require_human(mh_ctx *c, const mh_user *u);
/* Étape d'une transaction : 0, ou -1 (ROLLBACK et erreur écrite) ; prend `r`. */
NODISCARD int mh_tx_step(mh_ctx *c, mh_db *db, PGresult *r);
/* core::set_password : nouvelle génération de session (>= 0), ou -1 (erreur écrite). */
NODISCARD int64_t mh_set_password(mh_ctx *c, mh_db *db, int64_t id, const char *pw, size_t pwl);

/* str::trim + to_lowercase (ASCII et Latin, voir comptes.c) dans out. */
void mh_trim_lower(const char *s, size_t n, mh_buf *out);

#endif
