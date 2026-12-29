/*
 * mh_auth : authentification du hub RTK Community, version C.
 *
 * Conversion de crates/hub/src/auth.rs (parties sans réseau ni base de données), plus
 * api::station::parse_token et api::password::token_hash. La version Rust reste la référence
 * (« oracle ») : c/rtkc-hub/tools/compare.py vérifie que les deux répondent pareil.
 *
 * Toutes les chaînes d'entrée sont (pointeur, longueur) : aucune n'a besoin d'un zéro final et un
 * octet nul au milieu est traité comme n'importe quel autre octet.
 */
#ifndef MH_AUTH_H
#define MH_AUTH_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h" /* NODISCARD (src/compat.h) */

/* Rôles, dans l'ordre de auth.rs (Viewer < Owner < Operator < Admin). */
typedef enum {
	MH_ROLE_NONE = -1,
	MH_ROLE_VIEWER = 0,
	MH_ROLE_OWNER = 1,
	MH_ROLE_OPERATOR = 2,
	MH_ROLE_ADMIN = 3,
} mh_role;

NODISCARD mh_role mh_role_parse(const char *s, size_t len);
const char *mh_role_str(mh_role r); /* NULL si MH_ROLE_NONE */

/* ---- Mots de passe (argon2, chaîne PHC) ---- */

/* Taille suffisante pour la chaîne PHC produite par mh_password_hash (zéro final compris). */
#define MH_PHC_MAX 160

/* Comme auth::hash_password : argon2id v=19, m=19456, t=2, p=1, sel de 16 octets, sortie 32. */
NODISCARD int mh_password_hash(const char *pw, size_t pw_len, char out[MH_PHC_MAX]);

/* Comme auth::verify_password : vrai seulement si `phc` se lit et si le mot de passe correspond.
 * Les paramètres (algorithme, version, m, t, p, keyid, data, longueur de sortie) sont ceux de la
 * chaîne, comme dans la crate argon2 0.5. `max_work` borne le coût m × t (Kio × passes ; 0 = aucune
 * borne, comme le Rust) : au-delà, refus au lieu d'une allocation de plusieurs Gio ou d'un calcul
 * de plusieurs heures commandés par une chaîne PHC abîmée en base. */
NODISCARD bool mh_password_verify(const char *pw, size_t pw_len, const char *phc, size_t phc_len,
			uint64_t max_work);

/* Comme auth::random_token : `len` caractères de l'alphabet sans 0/O/1/l/I, puis un zéro final
 * (`out` tient len + 1 octets). 0 si réussi, -1 si l'aléa du système manque. */
NODISCARD int mh_random_token(char *out, size_t len);

/* ---- Jetons de session JWT (HS256) ---- */

#define MH_JWT_SID_MAX 32

typedef struct {
	int64_t sub;
	char *name; /* alloué, terminé par un zéro ; peut contenir des octets nuls (name_len fait foi) */
	size_t name_len;
	mh_role role;
	uint64_t exp;
	bool has_gen;
	int64_t gen;
	/* Propre au hub C : numéro de la session (user_sessions.id) à laquelle le jeton est lié ; vide
	 * si le jeton n'en porte pas (jeton d'avant, ou champ mal formé : ignoré comme le fait le Rust
	 * pour un champ inconnu). */
	char sid[MH_JWT_SID_MAX + 1];
} mh_claims;

void mh_claims_free(mh_claims *c);

/* Comme auth::issue_token (has_gen faux) ou auth::issue_session_token (has_gen vrai), mais avec
 * l'échéance `exp` (secondes Unix) donnée par l'appelant : la fonction ne lit pas l'horloge.
 * Rend une chaîne allouée (à libérer avec free) ou NULL. */
NODISCARD char *mh_jwt_issue(const char *secret, size_t secret_len, int64_t sub, const char *name,
		   size_t name_len, mh_role role, uint64_t exp, bool has_gen, int64_t gen);
/* Même jeton, lié à une session : champ « sid » ajouté après « gen » (propre au hub C). `sid` nul ou
 * vide : exactement mh_jwt_issue. `sid` : 1 à MH_JWT_SID_MAX lettres ou chiffres, sinon NULL. La
 * session révoquée (« Se déconnecter », appareil fermé), le jeton ne vaut plus. */
NODISCARD char *mh_jwt_issue_sid(const char *secret, size_t secret_len, int64_t sub, const char *name,
		       size_t name_len, mh_role role, uint64_t exp, bool has_gen, int64_t gen, const char *sid);

/* Comme auth::check_token (jsonwebtoken 12, Validation::default : HS256 seul, « exp » exigé,
 * 60 s de tolérance, « aud », extensions « crit » inconnues et clé vide refusés), avec l'heure
 * `now` donnée par l'appelant.
 * Vrai et `out` rempli si le jeton est accepté (libérer ensuite avec mh_claims_free). */
NODISCARD bool mh_jwt_check(const char *secret, size_t secret_len, const char *tok, size_t tok_len,
		  uint64_t now, mh_claims *out);

/* ---- Divers ---- */

/* Comme auth::is_private_ip. `addr` : 4 octets (IPv4) ou 16 octets (IPv6), ordre réseau. */
NODISCARD bool mh_is_private_ip(const unsigned char *addr, size_t len);

/* Comme api::station::parse_token : « st1.<id 12>.<secret 32> », caractères [A-Za-z0-9_-].
 * En cas de succès, *id et *secret pointent dans `t`. */
NODISCARD bool mh_station_token_parse(const char *t, size_t len, const char **id, const char **secret);

/* Comme api::password::token_hash : SHA-256 en hexadécimal minuscule du jeton débarrassé des
 * blancs Unicode de début et de fin (str::trim). */
NODISCARD int mh_reset_token_hash(const char *t, size_t len, char out[65]);

#endif
