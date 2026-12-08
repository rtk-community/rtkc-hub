/*
 * Double authentification : conversion de crates/hub/src/mfa.rs (TOTP RFC 6238, secret chiffré
 * ChaCha20-Poly1305 avec une clé dérivée de JWT_SECRET par HKDF-SHA256, codes de secours).
 * Le QR code (mfa::qr_svg, crate qrcode) est dans qr.c.
 */
#ifndef MH_MFA_H
#define MH_MFA_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

#define MH_TOTP_STEP_S 30
#define MH_TOTP_DIGITS 6
#define MH_STEP_UP_S 300
#define MH_RECOVERY_CODES 10

/* mfa::code_at */
uint32_t mh_totp_code_at(const unsigned char *secret, size_t n, int64_t step);
/* mfa::verify : pas accepté (> 0 normalement) dans *step, vrai si le code va. */
NODISCARD bool mh_totp_verify(const unsigned char *secret, size_t n, const char *code,
			      size_t code_len, int64_t now, int64_t last_step, int64_t *step);
/* mfa::open : « v1:<base64(nonce ‖ chiffré ‖ étiquette)> » → secret (out, *len ≤ cap). */
NODISCARD int mh_mfa_open(const char *jwt_secret, const char *sealed, unsigned char *out,
			  size_t cap, size_t *len);
/* mfa::seal (essais et outil du banc) ; rend une chaîne allouée ou NULL. */
NODISCARD char *mh_mfa_seal(const char *jwt_secret, const unsigned char *secret, size_t n);
/* mfa::recovery_codes : 10 codes « ABCDE-FGHJK » (11 octets + zéro chacun). */
NODISCARD int mh_recovery_codes(char codes[MH_RECOVERY_CODES][12]);
/* mfa::normalize_recovery : alphanumériques ASCII en majuscules. */
void mh_normalize_recovery(const char *s, size_t n, mh_buf *out);

/* mfa::base32 (sans remplissage), ajouté à `out`. */
void mh_base32(const unsigned char *b, size_t n, mh_buf *out);
/* mfa::otpauth_uri, ajoutée à `out`. */
void mh_otpauth_uri(const char *issuer, size_t il, const char *account, size_t al,
		    const unsigned char *secret, size_t sl, mh_buf *out);
/* mfa::new_secret : 20 octets aléatoires ; 0, ou -1 si l'aléa manque. */
NODISCARD int mh_new_secret(unsigned char out[20]);

#endif
