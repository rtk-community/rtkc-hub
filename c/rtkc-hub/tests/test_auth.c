/*
 * Essais unitaires de mh_auth. Les premiers reprennent un par un les essais Rust de auth.rs
 * (mots_de_passe_et_jetons, adresses_privees) et de api/station.rs (format_du_jeton) ; les suivants
 * fixent des vecteurs connus (jeton HS256 calculé indépendamment, SHA-256) et les cas limites
 * trouvés par la comparaison avec l'oracle Rust (tools/compare.py).
 * Compilé avec AddressSanitizer et UndefinedBehaviorSanitizer (make check).
 */
#include "b64.h"
#include "mh_auth.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                 \
	do {                                                                        \
		checks++;                                                           \
		if (!(cond)) {                                                      \
			failures++;                                                 \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond); \
		}                                                                   \
	} while (0)

#define S(lit) lit, (sizeof lit - 1)

static const uint64_t NOW = 1800000000u;

static bool check(const char *secret, const char *tok, mh_claims *c)
{
	return mh_jwt_check(secret, strlen(secret), tok, strlen(tok), NOW, c);
}

/* auth.rs : mots_de_passe_et_jetons */
static void mots_de_passe_et_jetons(void)
{
	char h[MH_PHC_MAX];
	CHECK(mh_password_hash(S("s3cret!"), h) == 0);
	CHECK(strncmp(h, "$argon2id$v=19$m=19456,t=2,p=1$", 31) == 0);
	CHECK(mh_password_verify(S("s3cret!"), h, strlen(h), 0));
	CHECK(!mh_password_verify(S("autre"), h, strlen(h), 0));
	/* borne de coût : 19456 Kio × 2 passes refusés si la borne est plus basse */
	CHECK(!mh_password_verify(S("s3cret!"), h, strlen(h), 38911));
	CHECK(mh_password_verify(S("s3cret!"), h, strlen(h), 38912));

	char secret[41];
	memset(secret, 'x', 40);
	secret[40] = '\0';
	char *t = mh_jwt_issue(secret, 40, 7, S("alice"), MH_ROLE_OPERATOR, NOW + 3600, false, 0);
	CHECK(t != nullptr);
	mh_claims c;
	CHECK(check(secret, t, &c));
	CHECK(c.sub == 7 && c.role == MH_ROLE_OPERATOR && !c.has_gen);
	CHECK(c.name_len == 5 && memcmp(c.name, "alice", 5) == 0);
	mh_claims_free(&c);
	char other[41];
	memset(other, 'y', 40);
	other[40] = '\0';
	CHECK(!check(other, t, &c));
	free(t);
	CHECK(MH_ROLE_ADMIN > MH_ROLE_OPERATOR && MH_ROLE_OPERATOR > MH_ROLE_VIEWER);
	char r[25];
	CHECK(mh_random_token(r, 24) == 0 && strlen(r) == 24);
	for (int i = 0; i < 24; i++)
		CHECK(strchr("0O1lI", r[i]) == nullptr);
}

/* Vecteur fixe : jeton calculé indépendamment (Python hmac), identique au Rust. */
static void jeton_de_reference(void)
{
	static const char REF[] =
	    "eyJ0eXAiOiJKV1QiLCJhbGciOiJIUzI1NiJ9."
	    "eyJzdWIiOjcsIm5hbWUiOiJhbGljZSIsInJvbGUiOiJvcGVyYXRvciIsImV4cCI6MjAwMDAwMDAwMCwiZ2VuIjozfQ."
	    "mw9YwtKk6AG7I6LAklZQZ-EY8doJHkTt5DO5WukdYCE";
	const char *secret = "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx";
	char *t = mh_jwt_issue(secret, 40, 7, S("alice"), MH_ROLE_OPERATOR, 2000000000u, true, 3);
	CHECK(t && strcmp(t, REF) == 0);
	free(t);
	mh_claims c;
	CHECK(check(secret, REF, &c) && c.has_gen && c.gen == 3 && c.exp == 2000000000u);
	mh_claims_free(&c);
	/* expiré au-delà des 60 s de tolérance, accepté en deçà */
	CHECK(mh_jwt_check(secret, 40, S(REF), 2000000060u, &c));
	mh_claims_free(&c);
	CHECK(!mh_jwt_check(secret, 40, S(REF), 2000000061u, &c));
	/* une signature non canonique (mêmes octets, bits de fin différents) est refusée */
	char bad[sizeof REF];
	memcpy(bad, REF, sizeof REF);
	bad[sizeof REF - 2] = 'F';
	CHECK(!check(secret, bad, &c));
}

/* Jeton lié à une session (champ « sid », propre au hub C) : « Se déconnecter » révoque la session,
 * et le jeton tombe avec elle (src/comptes.c, mh_auth_user). */
static void jeton_de_session(void)
{
	const char *secret = "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx";
	/* sans session : exactement le jeton d'avant (et du Rust) */
	char *a = mh_jwt_issue(secret, 40, 7, S("alice"), MH_ROLE_OPERATOR, 2000000000u, true, 3);
	char *b = mh_jwt_issue_sid(secret, 40, 7, S("alice"), MH_ROLE_OPERATOR, 2000000000u, true, 3, nullptr);
	char *v = mh_jwt_issue_sid(secret, 40, 7, S("alice"), MH_ROLE_OPERATOR, 2000000000u, true, 3, "");
	CHECK(a && b && v && !strcmp(a, b) && !strcmp(a, v));
	mh_claims c;
	CHECK(check(secret, a, &c) && c.sid[0] == '\0');
	mh_claims_free(&c);
	/* avec session : le champ revient tel quel, le reste ne change pas */
	char *s = mh_jwt_issue_sid(secret, 40, 7, S("alice"), MH_ROLE_OPERATOR, 2000000000u, true, 3, "Ab3dEf6hJk9mNp2q");
	CHECK(s && strcmp(s, a) != 0);
	CHECK(check(secret, s, &c) && !strcmp(c.sid, "Ab3dEf6hJk9mNp2q") && c.has_gen && c.gen == 3 && c.sub == 7 &&
	      c.role == MH_ROLE_OPERATOR && c.exp == 2000000000u);
	mh_claims_free(&c);
	/* numéro de session mal formé : aucun jeton n'est émis */
	CHECK(mh_jwt_issue_sid(secret, 40, 7, S("alice"), MH_ROLE_OPERATOR, 2000000000u, true, 3, "a\"b") == nullptr);
	CHECK(mh_jwt_issue_sid(secret, 40, 7, S("alice"), MH_ROLE_OPERATOR, 2000000000u, true, 3, "a b") == nullptr);
	CHECK(mh_jwt_issue_sid(secret, 40, 7, S("alice"), MH_ROLE_OPERATOR, 2000000000u, true, 3,
			       "012345678901234567890123456789012") == nullptr); /* 33 caractères */
	free(a);
	free(b);
	free(v);
	free(s);
}

/* Cas limites trouvés par la comparaison avec l'oracle (tools/compare.py). */
static char *forge(const char *secret, const char *hdr, const char *payload)
{
	/* jeton signé à la main : en-tête et charge utile donnés en JSON */
	size_t hl = strlen(hdr), pl = strlen(payload);
	char *t = malloc(mh_b64_encoded_len(hl) + mh_b64_encoded_len(pl) + 48);
	size_t o = mh_b64_encode(MH_B64_URL, (const unsigned char *)hdr, hl, t);
	t[o++] = '.';
	o += mh_b64_encode(MH_B64_URL, (const unsigned char *)payload, pl, t + o);
	/* signature HS256 calculée ici directement avec OpenSSL */
	unsigned char mac[32];
	unsigned int ml = 0;
	HMAC(EVP_sha256(), secret, (int)strlen(secret), (const unsigned char *)t, o, mac, &ml);
	t[o++] = '.';
	mh_b64_encode(MH_B64_URL, mac, ml, t + o);
	return t;
}

static bool forged_hdr_ok(const char *hdr, const char *payload)
{
	const char *secret = "k";
	char *t = forge(secret, hdr, payload);
	mh_claims c;
	bool ok = check(secret, t, &c);
	if (ok)
		mh_claims_free(&c);
	free(t);
	return ok;
}

static bool forged_ok(const char *payload)
{
	return forged_hdr_ok("{\"alg\":\"HS256\"}", payload);
}

/* « sid » dans un jeton reçu : pris s'il est bien formé ; sinon le jeton reste accepté (le Rust
 * ignore ce champ) mais sans session. */
static bool sid_de(const char *payload, const char *attendu)
{
	const char *secret = "k";
	char *t = forge(secret, "{\"alg\":\"HS256\"}", payload);
	mh_claims c;
	bool ok = check(secret, t, &c);
	bool pareil = ok && !strcmp(c.sid, attendu);
	if (ok)
		mh_claims_free(&c);
	free(t);
	return pareil;
}

static void sid_lu(void)
{
#define BASE "\"sub\":1,\"name\":\"a\",\"role\":\"admin\",\"exp\":1800003600"
	CHECK(sid_de("{" BASE "}", ""));
	CHECK(sid_de("{" BASE ",\"sid\":\"abcDEF0123456789\"}", "abcDEF0123456789"));
	CHECK(sid_de("{" BASE ",\"sid\":\"\"}", ""));
	CHECK(sid_de("{" BASE ",\"sid\":5}", ""));
	CHECK(sid_de("{" BASE ",\"sid\":null}", ""));
	CHECK(sid_de("{" BASE ",\"sid\":[\"x\"]}", ""));
	CHECK(sid_de("{" BASE ",\"sid\":\"a'b\"}", ""));
	CHECK(sid_de("{" BASE ",\"sid\":\"a\\u0000b\"}", ""));
	CHECK(sid_de("{" BASE ",\"sid\":\"012345678901234567890123456789012\"}", ""));
	CHECK(sid_de("{" BASE ",\"sid\":\"01234567890123456789012345678901\"}", "01234567890123456789012345678901"));
#undef BASE
}

static void cas_limites_json(void)
{
	char p[512];
#define P(fmt, ...) (snprintf(p, sizeof p, fmt, __VA_ARGS__), forged_ok(p))
	CHECK(P("{\"sub\":7,\"name\":\"a\",\"role\":\"admin\",\"exp\":%u}", 1900000000u));
	/* « -0 » : flottant pour serde_json, refusé pour un entier */
	CHECK(!P("{\"sub\":-0,\"name\":\"a\",\"role\":\"admin\",\"exp\":%u}", 1900000000u));
	/* rôle sous forme d'énumération serde {"admin":null} : accepté comme le Rust */
	CHECK(P("{\"sub\":7,\"name\":\"a\",\"role\":{\"admin\":null},\"exp\":%u}", 1900000000u));
	CHECK(!P("{\"sub\":7,\"name\":\"a\",\"role\":{\"admin\":1},\"exp\":%u}", 1900000000u));
	/* « aud » présent : refusé, lisible ou non ; « nbf » vide accepté, non vide refusé */
	CHECK(!P("{\"sub\":7,\"name\":\"a\",\"role\":\"admin\",\"exp\":%u,\"aud\":[]}", 1900000000u));
	CHECK(!P("{\"sub\":7,\"name\":\"a\",\"role\":\"admin\",\"exp\":%u,\"aud\":[1]}", 1900000000u));
	CHECK(!P("{\"sub\":7,\"name\":\"a\",\"role\":\"admin\",\"exp\":%u,\"aud\":5}", 1900000000u));
	CHECK(P("{\"sub\":7,\"name\":\"a\",\"role\":\"admin\",\"exp\":%u,\"aud\":null}", 1900000000u));
	CHECK(P("{\"sub\":7,\"name\":\"a\",\"role\":\"admin\",\"exp\":%u,\"nbf\":[]}", 1900000000u));
	CHECK(!P("{\"sub\":7,\"name\":\"a\",\"role\":\"admin\",\"exp\":%u,\"nbf\":[1]}", 1900000000u));
	/* doublon d'un champ connu : refusé (serde « duplicate field ») */
	CHECK(!P("{\"sub\":7,\"sub\":8,\"name\":\"a\",\"role\":\"admin\",\"exp\":%u}", 1900000000u));
	/* octet nul dans le nom : accepté, longueur exacte */
	CHECK(P("{\"sub\":7,\"name\":\"a\\u0000b\",\"role\":\"admin\",\"exp\":%u}", 1900000000u));
#undef P
}

/* En-tête : extension indispensable inconnue refusée (RFC 7515 § 4.1.11), clé vide refusée. */
static void entete_et_cle_vide(void)
{
	static const char CHARGE[] = "{\"sub\":7,\"name\":\"a\",\"role\":\"admin\",\"exp\":1900000000}";
	static const char *const OK[] = {
	    "{\"alg\":\"HS256\"}", "{\"alg\":\"HS256\",\"crit\":null}", "{\"alg\":\"HS256\",\"zz\":1}",
	    "{\"alg\":\"HS256\",\"b64\":true}", "{\"alg\":\"HS256\",\"b64\":true,\"crit\":[\"b64\"]}"};
	static const char *const KO[] = {
	    "{\"alg\":\"HS256\",\"crit\":[]}", "{\"alg\":\"HS256\",\"crit\":\"b64\"}",
	    "{\"alg\":\"HS256\",\"crit\":[\"b64\"]}", "{\"alg\":\"HS256\",\"zz\":1,\"crit\":[\"zz\"]}",
	    "{\"alg\":\"HS256\",\"b64\":true,\"crit\":[\"b64\",\"b64\"]}", "{\"alg\":\"HS256\",\"b64\":false}",
	    "{\"alg\":\"HS256\",\"b64\":null}", "{\"alg\":\"HS256\",\"nonce\":1}"};
	for (size_t i = 0; i < sizeof OK / sizeof *OK; i++)
		CHECK(forged_hdr_ok(OK[i], CHARGE));
	for (size_t i = 0; i < sizeof KO / sizeof *KO; i++)
		CHECK(!forged_hdr_ok(KO[i], CHARGE));
	mh_claims c;
	char *t = forge("", "{\"alg\":\"HS256\"}", CHARGE);
	CHECK(!check("", t, &c));
	free(t);
	CHECK(mh_jwt_issue("", 0, 7, S("a"), MH_ROLE_ADMIN, NOW + 60, false, 0) == nullptr);
}

/* auth.rs : adresses_privees */
static void adresses_privees(void)
{
	static const unsigned char ok4[][4] = {{127, 0, 0, 1}, {10, 1, 2, 3}, {172, 16, 5, 5},
					       {192, 168, 1, 8}, {169, 254, 1, 1}};
	static const unsigned char ko4[][4] = {{8, 8, 8, 8}, {172, 32, 0, 1}};
	for (size_t i = 0; i < sizeof ok4 / sizeof ok4[0]; i++)
		CHECK(mh_is_private_ip(ok4[i], 4));
	for (size_t i = 0; i < sizeof ko4 / sizeof ko4[0]; i++)
		CHECK(!mh_is_private_ip(ko4[i], 4));
	unsigned char v6[16] = {0};
	v6[15] = 1; /* ::1 */
	CHECK(mh_is_private_ip(v6, 16));
	memset(v6, 0, 16);
	v6[0] = 0xfd; /* fd00::1 */
	v6[15] = 1;
	CHECK(mh_is_private_ip(v6, 16));
	v6[0] = 0xfe; /* fe80::1 */
	v6[1] = 0x80;
	CHECK(mh_is_private_ip(v6, 16));
	memset(v6, 0, 16);
	v6[10] = v6[11] = 0xff; /* ::ffff:192.168.0.2 */
	v6[12] = 192, v6[13] = 168, v6[14] = 0, v6[15] = 2;
	CHECK(mh_is_private_ip(v6, 16));
	v6[12] = 1, v6[13] = 2, v6[14] = 3, v6[15] = 4; /* ::ffff:1.2.3.4 */
	CHECK(!mh_is_private_ip(v6, 16));
	memset(v6, 0, 16);
	v6[0] = 0x20, v6[1] = 0x01, v6[2] = 0x0d, v6[3] = 0xb8, v6[15] = 1; /* 2001:db8::1 */
	CHECK(!mh_is_private_ip(v6, 16));
}

/* api/station.rs : format_du_jeton */
static void format_du_jeton(void)
{
	const char *id, *sec;
	CHECK(mh_station_token_parse(S("st1.aaaaaaaaaaaa.B-_9B-_9B-_9B-_9B-_9B-_9B-_9B-_9"), &id, &sec));
	CHECK(!mh_station_token_parse(S("st1.abc.def"), &id, &sec));
	CHECK(!mh_station_token_parse(S("st2.aaaaaaaaaaaa.bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"), &id, &sec));
	CHECK(!mh_station_token_parse(S("st1.aaaaaaaaaaaa.bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb/"), &id, &sec));
}

static void empreinte(void)
{
	char a[65], b[65];
	CHECK(mh_reset_token_hash(S("tok"), a) == 0);
	CHECK(strcmp(a, "1a7674eb4ee78df7e1ac439a93c3fa8e3c945784d4dec9fd8e3011738b2f1d62") == 0);
	/* blancs Unicode (espace insécable, espace idéographique) retirés comme str::trim */
	CHECK(mh_reset_token_hash(S("\xc2\xa0 tok\xe3\x80\x80\n"), b) == 0 && strcmp(a, b) == 0);
	/* espace sans chasse U+200B : pas un blanc pour Rust, gardé */
	CHECK(mh_reset_token_hash(S("\xe2\x80\x8btok"), b) == 0 && strcmp(a, b) != 0);
}

static void base64_stricte(void)
{
	unsigned char out[8];
	size_t n;
	CHECK(mh_b64_decode(MH_B64_URL, S("QQ"), out, sizeof out, &n) == 0 && n == 1 && out[0] == 'A');
	CHECK(mh_b64_decode(MH_B64_URL, S("QR"), out, sizeof out, &n) != 0); /* bits de fin */
	CHECK(mh_b64_decode(MH_B64_URL, S("QQ=="), out, sizeof out, &n) != 0);
	CHECK(mh_b64_decode(MH_B64_URL, S("Q"), out, sizeof out, &n) != 0);
	CHECK(mh_b64_decode(MH_B64_STD, S("-_"), out, sizeof out, &n) != 0);
	CHECK(mh_b64_decode(MH_B64_STD, S("+/8"), out, sizeof out, &n) == 0 && n == 2);
	CHECK(mh_b64_decode(MH_B64_STD, S("AAAAAAAAAAAA"), out, sizeof out, &n) != 0); /* > cap */
}

static void phc_formes(void)
{
	/* Chaînes refusées avant tout calcul (aucun argon2 lancé). */
	static const char *ko[] = {
	    "",
	    "$",
	    "argon2id$v=19$m=16,t=1,p=1$c2FsdHNhbHQ$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
	    "$argon2id$v=19$m=016,t=1,p=1$c2FsdHNhbHQ$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
	    "$argon2id$v=19$m=16,t=1,p=1,x=1$c2FsdHNhbHQ$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
	    "$argon2id$v=18$m=16,t=1,p=1$c2FsdHNhbHQ$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
	    "$argon2id$v=19$m=16,t=1,p=1$c2FsdHNhbHQ",
	    "$argon2id$v=19$m=16,t=1,p=1$c2FsdHNhbHQ$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA$",
	    "$argon2id$v=19$m=7,t=1,p=1$c2FsdHNhbHQ$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
	    "$argon2id$v=19$m=16,t=1,p=3$c2FsdHNhbHQ$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
	    "$scrypt$v=19$m=16,t=1,p=1$c2FsdHNhbHQ$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
	};
	for (size_t i = 0; i < sizeof ko / sizeof ko[0]; i++)
		CHECK(!mh_password_verify(S("pw"), ko[i], strlen(ko[i]), 0));
	/* Doublon de paramètre : le dernier l'emporte (comme la crate argon2). */
	char h[MH_PHC_MAX];
	CHECK(mh_password_hash(S("pw"), h) == 0);
	/* même chaîne avec « m=8, » ajouté devant : toujours m=19456 au final */
	char dup[MH_PHC_MAX + 8];
	snprintf(dup, sizeof dup, "$argon2id$v=19$m=8,%s", h + strlen("$argon2id$v=19$"));
	CHECK(mh_password_verify(S("pw"), dup, strlen(dup), 0));
}

int main(void)
{
	mots_de_passe_et_jetons();
	jeton_de_reference();
	jeton_de_session();
	cas_limites_json();
	entete_et_cle_vide();
	sid_lu();
	adresses_privees();
	format_du_jeton();
	empreinte();
	base64_stricte();
	phc_formes();
	printf("%d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
