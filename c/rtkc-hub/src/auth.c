/*
 * mh_auth : conversion en C de crates/hub/src/auth.rs (fonctions pures), de
 * api::station::parse_token et de api::password::token_hash.
 *
 * Règle de cette conversion : la version Rust est l'oracle. Chaque règle de lecture ci-dessous
 * reprend celle de la crate Rust utilisée par le hub (password-hash 0.5, argon2 0.5,
 * jsonwebtoken 12, serde_json 1, base64 0.22, base64ct 1.8), avec la ligne de règle en commentaire.
 * Quand la bibliothèque C (jansson) ne permet pas la même tolérance, le C REFUSE (il n'accepte
 * jamais ce que le Rust refuse) ; ces cas sont listés dans docs/hub-c/architecture.md.
 *
 * Bibliothèques : libargon2 (CC0 / Apache-2.0), OpenSSL 3 (Apache-2.0), jansson (MIT).
 */
#include "mh_auth.h"
#include "b64.h"

#include <argon2.h>
#include <errno.h>
#include <jansson.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mh_common.h"

/* ------------------------------------------------------------------ outils */

static bool eq(const char *s, size_t len, const char *lit)
{
	size_t n = strlen(lit);
	return len == n && memcmp(s, lit, n) == 0;
}

static const char *memchr_c(const char *s, size_t len, char c)
{
	return (const char *)memchr(s, c, len);
}

/* Aléa du système par OpenSSL (RAND_bytes, alimenté par le noyau) : getrandom est une
 * extension Linux/GNU, hors de POSIX.1-2008 (docs/hub-c/regles-c.md § 0). */
static int fill_random(unsigned char *buf, size_t n)
{
	while (n > 0) {
		int k = n > 1024 ? 1024 : (int)n;
		if (RAND_bytes(buf, k) != 1)
			return -1;
		buf += k;
		n -= (size_t)k;
	}
	return 0;
}

/* ------------------------------------------------------------------ rôles */

mh_role mh_role_parse(const char *s, size_t len)
{
	if (eq(s, len, "viewer"))
		return MH_ROLE_VIEWER;
	if (eq(s, len, "owner"))
		return MH_ROLE_OWNER;
	if (eq(s, len, "operator"))
		return MH_ROLE_OPERATOR;
	if (eq(s, len, "admin"))
		return MH_ROLE_ADMIN;
	return MH_ROLE_NONE;
}

const char *mh_role_str(mh_role r)
{
	switch (r) {
	case MH_ROLE_VIEWER:
		return "viewer";
	case MH_ROLE_OWNER:
		return "owner";
	case MH_ROLE_OPERATOR:
		return "operator";
	case MH_ROLE_ADMIN:
		return "admin";
	case MH_ROLE_NONE:
		break;
	}
	return nullptr;
}

/* ------------------------------------------------------------------ jeton aléatoire */

int mh_random_token(char *out, size_t len)
{
	static const char CHARS[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
	const unsigned n = (unsigned)(sizeof CHARS - 1); /* 57 */
	const unsigned limit = 256u - (256u % n);	  /* tirage uniforme : on rejette le haut */
	size_t i = 0;
	while (i < len) {
		unsigned char buf[64];
		if (fill_random(buf, sizeof buf) != 0)
			return -1;
		for (size_t k = 0; k < sizeof buf && i < len; k++)
			if (buf[k] < limit)
				out[i++] = CHARS[buf[k] % n];
	}
	out[len] = '\0';
	return 0;
}

/* ------------------------------------------------------------------ argon2 / PHC */

/* password-hash 0.5, Ident::new : 1 à 32 caractères [a-z0-9-]. */
static bool phc_ident_ok(const char *s, size_t len)
{
	if (len < 1 || len > 32)
		return false;
	for (size_t i = 0; i < len; i++) {
		char c = s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
			return false;
	}
	return true;
}

/* password-hash 0.5, Value::new : au plus 64 octets de [A-Za-z0-9/+.-] (vide permis). */
static bool phc_value_ok(const char *s, size_t len)
{
	if (len > 64)
		return false;
	for (size_t i = 0; i < len; i++) {
		char c = s[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
		      c == '/' || c == '+' || c == '.' || c == '-'))
			return false;
	}
	return true;
}

/* password-hash 0.5, Value::decimal : chiffres seulement, non vide, sans zéro de tête, u32. */
static bool phc_decimal(const char *s, size_t len, uint32_t *out)
{
	if (len == 0)
		return false;
	for (size_t i = 0; i < len; i++)
		if (s[i] < '0' || s[i] > '9')
			return false;
	if (s[0] == '0' && len > 1)
		return false;
	uint64_t v = 0;
	for (size_t i = 0; i < len; i++) {
		v = v * 10 + (uint64_t)(s[i] - '0');
		if (v > UINT32_MAX)
			return false;
	}
	*out = (uint32_t)v;
	return true;
}

typedef struct {
	const char *s;
	size_t len;
} slice;

/* Découpe comme str::split('$') : rend le champ suivant, faux quand il n'y en a plus. */
typedef struct {
	const char *p;
	size_t left;
	bool done;
} splitter;

static bool split_next(splitter *sp, char sep, slice *out)
{
	if (sp->done)
		return false;
	const char *q = memchr_c(sp->p, sp->left, sep);
	if (!q) {
		out->s = sp->p;
		out->len = sp->left;
		sp->done = true;
		return true;
	}
	out->s = sp->p;
	out->len = (size_t)(q - sp->p);
	sp->left -= out->len + 1;
	sp->p = q + 1;
	return true;
}

struct phc {
	slice alg;
	bool has_version;
	uint32_t version;
	slice params;
	bool has_salt, has_hash;
	slice salt;
	unsigned char hash[64];
	size_t hash_len;
};

/* PasswordHash::parse (password-hash 0.5, lib.rs), champ par champ. */
static bool phc_parse(const char *s, size_t len, struct phc *h)
{
	memset(h, 0, sizeof *h);
	if (len == 0)
		return false;
	splitter sp = {s, len, false};
	slice f, field;
	bool have = false;
	split_next(&sp, '$', &f);
	if (f.len != 0) /* le premier champ doit être vide : la chaîne commence par « $ » */
		return false;
	if (!split_next(&sp, '$', &h->alg) || !phc_ident_ok(h->alg.s, h->alg.len))
		return false;

	have = split_next(&sp, '$', &field);
	/* v=<version>, seulement si le champ ne contient pas de « , » */
	if (have && field.len >= 2 && field.s[0] == 'v' && field.s[1] == '=' &&
	    !memchr_c(field.s, field.len, ',')) {
		if (!phc_value_ok(field.s + 2, field.len - 2) ||
		    !phc_decimal(field.s + 2, field.len - 2, &h->version))
			return false;
		h->has_version = true;
		have = false;
	}
	if (!have)
		have = split_next(&sp, '$', &field);
	/* <param>=<valeur>[,…] si le champ contient « = » */
	if (have && memchr_c(field.s, field.len, '=')) {
		if (field.len > 127)
			return false;
		splitter ps = {field.s, field.len, false};
		slice pair;
		while (split_next(&ps, ',', &pair)) {
			splitter kv = {pair.s, pair.len, false};
			slice name, value, extra;
			split_next(&kv, '=', &name);
			if (!phc_ident_ok(name.s, name.len))
				return false;
			if (!split_next(&kv, '=', &value) || !phc_value_ok(value.s, value.len))
				return false;
			if (split_next(&kv, '=', &extra))
				return false;
		}
		h->params = field;
		have = false;
	}
	if (!have)
		have = split_next(&sp, '$', &field);
	if (have) {
		/* Salt::from_b64 : 4 à 64 caractères de [a-zA-Z0-9/+.-] (décodé plus tard) */
		if (field.len < 4 || field.len > 64 || !phc_value_ok(field.s, field.len))
			return false;
		h->salt = field;
		h->has_salt = true;
	}
	if (split_next(&sp, '$', &field)) {
		/* Output::decode : B64 canonique, au plus 64 octets, au moins 10 */
		if (mh_b64_decode(MH_B64_STD, field.s, field.len, h->hash, sizeof h->hash,
				  &h->hash_len) != 0)
			return false;
		if (h->hash_len < 10 || h->hash_len > 64)
			return false;
		h->has_hash = true;
	}
	if (split_next(&sp, '$', &field)) /* données en trop */
		return false;
	return true;
}

bool mh_password_verify(const char *pw, size_t pw_len, const char *phc, size_t phc_len,
			uint64_t max_work)
{
	struct phc h;
	if (!phc_parse(phc, phc_len, &h) || !h.has_salt || !h.has_hash)
		return false;

	argon2_type type;
	if (eq(h.alg.s, h.alg.len, "argon2d"))
		type = Argon2_d;
	else if (eq(h.alg.s, h.alg.len, "argon2i"))
		type = Argon2_i;
	else if (eq(h.alg.s, h.alg.len, "argon2id"))
		type = Argon2_id;
	else
		return false;

	uint32_t version = ARGON2_VERSION_13;
	if (h.has_version) {
		if (h.version != 0x10 && h.version != 0x13)
			return false;
		version = h.version;
	}

	/* argon2 0.5, Params::try_from(&PasswordHash) : m, t, p, keyid, data ; le dernier l'emporte
	 * en cas de doublon (la lecture ne refuse pas les doublons) ; tout autre nom est refusé. */
	uint32_t m = 19 * 1024, t = 2, p = 1;
	unsigned char data[32];
	size_t data_len = 0;
	if (h.params.len) {
		splitter ps = {h.params.s, h.params.len, false};
		slice pair;
		while (split_next(&ps, ',', &pair)) {
			const char *eqp = memchr_c(pair.s, pair.len, '=');
			size_t nlen = (size_t)(eqp - pair.s);
			const char *v = eqp + 1;
			size_t vlen = pair.len - nlen - 1;
			if (eq(pair.s, nlen, "m")) {
				if (!phc_decimal(v, vlen, &m))
					return false;
			} else if (eq(pair.s, nlen, "t")) {
				if (!phc_decimal(v, vlen, &t))
					return false;
			} else if (eq(pair.s, nlen, "p")) {
				if (!phc_decimal(v, vlen, &p))
					return false;
			} else if (eq(pair.s, nlen, "keyid")) {
				unsigned char keyid[8];
				size_t klen;
				if (mh_b64_decode(MH_B64_STD, v, vlen, keyid, sizeof keyid, &klen) != 0)
					return false;
			} else if (eq(pair.s, nlen, "data")) {
				if (mh_b64_decode(MH_B64_STD, v, vlen, data, sizeof data, &data_len) != 0)
					return false;
			} else {
				return false;
			}
		}
	}
	/* ParamsBuilder::build : m ≥ 8, t ≥ 1, 1 ≤ p ≤ 0xFFFFFF, m ≥ 8·p */
	if (m < 8 || t < 1 || p < 1 || p > 0xFFFFFF || (uint64_t)m < 8ull * p)
		return false;
	if (max_work && (uint64_t)m * t > max_work)
		return false;

	unsigned char salt[64];
	size_t salt_len;
	if (mh_b64_decode(MH_B64_STD, h.salt.s, h.salt.len, salt, sizeof salt, &salt_len) != 0)
		return false;
	if (salt_len < 8) /* argon2 0.5 : MIN_SALT_LEN */
		return false;
	if ((uint64_t)pw_len > 0xFFFFFFFFull)
		return false;

	unsigned char out[64];
	argon2_context ctx;
	memset(&ctx, 0, sizeof ctx);
	ctx.out = out;
	ctx.outlen = (uint32_t)h.hash_len;
	ctx.pwd = (uint8_t *)(uintptr_t)(pw_len ? pw : "");
	ctx.pwdlen = (uint32_t)pw_len;
	ctx.salt = salt;
	ctx.saltlen = (uint32_t)salt_len;
	ctx.ad = data_len ? data : nullptr;
	ctx.adlen = (uint32_t)data_len;
	ctx.t_cost = t;
	ctx.m_cost = m;
	ctx.lanes = p;
	ctx.threads = 1;
	ctx.version = version;
	ctx.flags = ARGON2_DEFAULT_FLAGS;
	if (argon2_ctx(&ctx, type) != ARGON2_OK) {
		OPENSSL_cleanse(out, sizeof out);
		return false;
	}
	bool ok = CRYPTO_memcmp(out, h.hash, h.hash_len) == 0;
	OPENSSL_cleanse(out, sizeof out);
	return ok;
}

int mh_password_hash(const char *pw, size_t pw_len, char out[MH_PHC_MAX])
{
	unsigned char salt[16], hash[32];
	char salt_b64[32], hash_b64[48];
	if ((uint64_t)pw_len > 0xFFFFFFFFull || fill_random(salt, sizeof salt) != 0)
		return -1;
	int rc = argon2id_hash_raw(2, 19 * 1024, 1, pw_len ? pw : "", pw_len, salt, sizeof salt,
				   hash, sizeof hash);
	if (rc != ARGON2_OK)
		return -1;
	mh_b64_encode(MH_B64_STD, salt, sizeof salt, salt_b64);
	mh_b64_encode(MH_B64_STD, hash, sizeof hash, hash_b64);
	OPENSSL_cleanse(hash, sizeof hash);
	int n = snprintf(out, MH_PHC_MAX, "$argon2id$v=19$m=19456,t=2,p=1$%s$%s", salt_b64, hash_b64);
	return (n > 0 && n < MH_PHC_MAX) ? 0 : -1;
}

/* ------------------------------------------------------------------ JWT HS256 */

void mh_claims_free(mh_claims *c)
{
	if (c && c->name) {
		OPENSSL_cleanse(c->name, c->name_len);
		free(c->name);
		c->name = nullptr;
	}
}

/* Tampon qui grandit, pour écrire le JSON. */
typedef struct {
	char *p;
	size_t len, cap;
	bool oom;
} buf;

static void put(buf *b, const char *s, size_t n)
{
	if (b->oom)
		return;
	if (b->len + n + 1 > b->cap) {
		size_t cap = b->cap ? b->cap : 64;
		while (cap < b->len + n + 1)
			cap *= 2;
		char *np = realloc(b->p, cap);
		if (!np) {
			b->oom = true;
			return;
		}
		b->p = np;
		b->cap = cap;
	}
	memcpy(b->p + b->len, s, n);
	b->len += n;
	b->p[b->len] = '\0';
}

static void puts_(buf *b, const char *s)
{
	put(b, s, strlen(s));
}

/* serde_json : « " » et « \ » échappés, \b \f \n \r \t, les autres < 0x20 en \u00xx
 * (hexadécimal minuscule) ; tout le reste tel quel (UTF-8, « / », 0x7f compris). */
static void put_json_str(buf *b, const char *s, size_t n)
{
	static const char HEX[] = "0123456789abcdef";
	put(b, "\"", 1);
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		char esc[7];
		switch (c) {
		case '"':
			put(b, "\\\"", 2);
			break;
		case '\\':
			put(b, "\\\\", 2);
			break;
		case '\b':
			put(b, "\\b", 2);
			break;
		case '\f':
			put(b, "\\f", 2);
			break;
		case '\n':
			put(b, "\\n", 2);
			break;
		case '\r':
			put(b, "\\r", 2);
			break;
		case '\t':
			put(b, "\\t", 2);
			break;
		default:
			if (c < 0x20) {
				memcpy(esc, "\\u00", 4);
				esc[4] = HEX[c >> 4];
				esc[5] = HEX[c & 15];
				put(b, esc, 6);
			} else {
				put(b, (const char *)&c, 1);
			}
		}
	}
	put(b, "\"", 1);
}

static void put_b64url(buf *b, const unsigned char *d, size_t n)
{
	size_t el = mh_b64_encoded_len(n);
	char *tmp = malloc(el + 1);
	if (!tmp) {
		b->oom = true;
		return;
	}
	mh_b64_encode(MH_B64_URL, d, n, tmp);
	put(b, tmp, el);
	free(tmp);
}

/* Signature HS256 du message, en base64url sans bourrage (43 caractères). */
static bool hs256_b64(const char *secret, size_t slen, const char *msg, size_t mlen, char out[44])
{
	unsigned char mac[32];
	unsigned int maclen = 0;
	if (slen > (size_t)INT32_MAX)
		return false;
	if (!HMAC(EVP_sha256(), slen ? secret : "", (int)slen, (const unsigned char *)msg, mlen, mac,
		  &maclen) ||
	    maclen != 32)
		return false;
	mh_b64_encode(MH_B64_URL, mac, 32, out);
	OPENSSL_cleanse(mac, sizeof mac);
	return true;
}

/* Numéro de session acceptable dans un jeton : 1 à MH_JWT_SID_MAX lettres ou chiffres ASCII. */
static bool sid_ok(const char *s, size_t n)
{
	if (n == 0 || n > MH_JWT_SID_MAX)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9')))
			return false;
	return true;
}

char *mh_jwt_issue(const char *secret, size_t secret_len, int64_t sub, const char *name,
		   size_t name_len, mh_role role, uint64_t exp, bool has_gen, int64_t gen)
{
	return mh_jwt_issue_sid(secret, secret_len, sub, name, name_len, role, exp, has_gen, gen, nullptr);
}

char *mh_jwt_issue_sid(const char *secret, size_t secret_len, int64_t sub, const char *name,
		       size_t name_len, mh_role role, uint64_t exp, bool has_gen, int64_t gen, const char *sid)
{
	const char *rs = mh_role_str(role);
	if (!rs || secret_len == 0) /* clé vide refusée, comme EncodingKey::from_secret */
		return nullptr;
	if (sid && !*sid)
		sid = nullptr;
	if (sid && !sid_ok(sid, strlen(sid)))
		return nullptr;
	/* Ordre des champs de la structure Rust Claims : sub, name, role, exp, gen (si présent). */
	buf claims = {0}, tok = {0};
	char num[32];
	puts_(&claims, "{\"sub\":");
	snprintf(num, sizeof num, "%lld", (long long)sub);
	puts_(&claims, num);
	puts_(&claims, ",\"name\":");
	put_json_str(&claims, name, name_len);
	puts_(&claims, ",\"role\":\"");
	puts_(&claims, rs);
	puts_(&claims, "\",\"exp\":");
	snprintf(num, sizeof num, "%llu", (unsigned long long)exp);
	puts_(&claims, num);
	if (has_gen) {
		puts_(&claims, ",\"gen\":");
		snprintf(num, sizeof num, "%lld", (long long)gen);
		puts_(&claims, num);
	}
	if (sid) {
		/* Propre au hub C : session du jeton (lettres et chiffres seulement, rien à échapper). */
		puts_(&claims, ",\"sid\":\"");
		puts_(&claims, sid);
		puts_(&claims, "\"");
	}
	puts_(&claims, "}");
	/* Header::default() de jsonwebtoken, sérialisé : {"typ":"JWT","alg":"HS256"} */
	static const char HDR[] = "{\"typ\":\"JWT\",\"alg\":\"HS256\"}";
	put_b64url(&tok, (const unsigned char *)HDR, sizeof HDR - 1);
	put(&tok, ".", 1);
	if (!claims.oom)
		put_b64url(&tok, (const unsigned char *)claims.p, claims.len);
	free(claims.p);
	char sig[44];
	if (claims.oom || tok.oom || !hs256_b64(secret, secret_len, tok.p, tok.len, sig)) {
		free(tok.p);
		return nullptr;
	}
	put(&tok, ".", 1);
	put(&tok, sig, 43);
	if (tok.oom) {
		free(tok.p);
		return nullptr;
	}
	return tok.p;
}

/* Profondeur d'imbrication d'une valeur (un scalaire vaut 0). */
static size_t json_depth(const json_t *v)
{
	size_t d = 0;
	if (json_is_array(v)) {
		size_t i;
		const json_t *e;
		json_array_foreach(v, i, e)
		{
			size_t x = json_depth(e);
			if (x > d)
				d = x;
		}
		return d + 1;
	}
	if (json_is_object(v)) {
		const char *k;
		const json_t *e;
		json_object_foreach((json_t *)v, k, e)
		{
			size_t x = json_depth(e);
			if (x > d)
				d = x;
		}
		return d + 1;
	}
	return 0;
}

/* Lecture serde d'une variante d'énumération sans données : soit "Nom", soit {"Nom": null}. */
static bool unit_variant(const json_t *v, const char **s, size_t *len)
{
	if (json_is_string(v)) {
		*s = json_string_value(v);
		*len = json_string_length(v);
		return true;
	}
	if (json_is_object(v) && json_object_size(v) == 1) {
		const char *k;
		json_t *e;
		json_object_foreach((json_t *)v, k, e)
		{
			if (!json_is_null(e))
				return false;
			*s = k;
			*len = strlen(k);
			return true;
		}
	}
	return false;
}

/* Option<String> de serde : absent, null ou chaîne. */
static bool opt_string(const json_t *o, const char *key)
{
	const json_t *v = json_object_get(o, key);
	return !v || json_is_null(v) || json_is_string(v);
}

/* Profondeur maximale d'une valeur mise en mémoire tampon par serde (énumérations « untagged »,
 * champs inconnus de l'en-tête) : l'objet qui la contient consomme un niveau sur 128 (serde_json,
 * remaining_depth). */
#define SERDE_BUFFERED_MAX_DEPTH 126

/* Champs de l'en-tête que jsonwebtoken lit lui-même ; les autres vont dans Header::extras. */
static bool champ_d_entete(const char *k)
{
	static const char *const CONNUS[] = {"typ", "alg", "cty", "jku", "jwk", "kid", "x5u", "x5c",
					     "x5t", "x5t#S256", "crit", "enc", "zip", "url", "nonce"};
	for (size_t i = 0; i < sizeof CONNUS / sizeof *CONNUS; i++)
		if (!strcmp(k, CONNUS[i]))
			return true;
	return false;
}

/* Header::from_encoded (jsonwebtoken 12) : JSON, « alg » doit valoir HS256, et une extension déclarée
 * indispensable (« crit », RFC 7515 § 4.1.11) mais inconnue fait refuser le jeton. */
static bool header_ok(const unsigned char *d, size_t n)
{
	json_error_t err;
	json_t *h = json_loadb((const char *)d, n, JSON_REJECT_DUPLICATES | JSON_ALLOW_NUL, &err);
	bool ok = false;
	const char *alg;
	size_t alg_len;
	if (!h)
		return false;
	if (!json_is_object(h)) /* comme le Rust, qui refuse un en-tête en tableau */
		goto out;
	if (!unit_variant(json_object_get(h, "alg"), &alg, &alg_len) ||
	    !eq(alg, alg_len, "HS256"))
		goto out;
	if (!opt_string(h, "typ") || !opt_string(h, "cty") || !opt_string(h, "jku") ||
	    !opt_string(h, "kid") || !opt_string(h, "x5u") || !opt_string(h, "x5t") ||
	    !opt_string(h, "x5t#S256") || !opt_string(h, "enc") || !opt_string(h, "zip") ||
	    !opt_string(h, "url") || !opt_string(h, "nonce"))
		goto out;
	const json_t *x5c = json_object_get(h, "x5c");
	if (x5c && !json_is_null(x5c)) {
		size_t i;
		const json_t *e;
		if (!json_is_array(x5c))
			goto out;
		json_array_foreach(x5c, i, e) if (!json_is_string(e)) goto out;
	}
	const json_t *jwk = json_object_get(h, "jwk");
	if (jwk && !json_is_null(jwk)) /* clé publique embarquée : jamais émise par le hub, refusée */
		goto out;
	/* « b64 » : absent, ou vrai. « crit » : absent, null, ou exactement ["b64"] avec « b64 » présent. */
	const json_t *b64 = json_object_get(h, "b64"), *crit = json_object_get(h, "crit");
	if (b64 && !json_is_true(b64))
		goto out;
	if (crit && !json_is_null(crit)) {
		const json_t *e = json_array_get(crit, 0);
		if (!b64 || json_array_size(crit) != 1 || !json_is_string(e) ||
		    !eq(json_string_value(e), json_string_length(e), "b64"))
			goto out;
	}
	const char *k;
	json_t *v;
	json_object_foreach(h, k, v)
	{
		if (!champ_d_entete(k) && json_depth(v) > SERDE_BUFFERED_MAX_DEPTH)
			goto out;
	}
	ok = true;
out:
	json_decref(h);
	return ok;
}

/* Un littéral « -0 » hors chaîne ? serde_json le lit comme le flottant -0.0 (un i64 ou un u64
 * le refuse), jansson comme l'entier 0 : sans cette vérification, le C accepterait "sub":-0.
 * On refuse donc tout « -0 » entier (plus strict que le Rust pour les champs inconnus). */
static bool has_neg_zero_int(const unsigned char *d, size_t n)
{
	bool in_str = false;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = d[i];
		if (in_str) {
			if (c == '\\')
				i++;
			else if (c == '"')
				in_str = false;
		} else if (c == '"') {
			in_str = true;
		} else if (c == '-' && i + 1 < n && d[i + 1] == '0') {
			unsigned char nx = i + 2 < n ? d[i + 2] : ' ';
			if (!(nx >= '0' && nx <= '9') && nx != '.' && nx != 'e' && nx != 'E')
				return true;
		}
	}
	return false;
}

/* Revendications : la structure Claims du hub, puis ClaimsForValidation de jsonwebtoken. */
static bool claims_ok(const unsigned char *d, size_t n, uint64_t now, mh_claims *out)
{
	json_error_t err;
	json_t *c;
	bool ok = false;
	if (has_neg_zero_int(d, n))
		return false;
	c = json_loadb((const char *)d, n, JSON_REJECT_DUPLICATES | JSON_ALLOW_NUL, &err);
	if (!c)
		return false;
	if (!json_is_object(c)) /* le Rust accepte aussi la forme tableau : refusée ici */
		goto out;

	/* Claims { sub: i64, name: String, role: Role, exp: usize, gen: Option<i64> } */
	const json_t *sub = json_object_get(c, "sub"), *name = json_object_get(c, "name");
	const json_t *role = json_object_get(c, "role"), *exp = json_object_get(c, "exp");
	const json_t *gen = json_object_get(c, "gen");
	const char *rs;
	size_t rlen;
	if (!json_is_integer(sub) || !json_is_string(name) || !json_is_integer(exp))
		goto out;
	if (json_integer_value(exp) < 0)
		goto out;
	if (!unit_variant(role, &rs, &rlen))
		goto out;
	mh_role r = mh_role_parse(rs, rlen);
	if (r == MH_ROLE_NONE)
		goto out;
	if (gen && !json_is_null(gen) && !json_is_integer(gen))
		goto out;

	/* ClaimsForValidation : « nbf » en tableau ou objet NON VIDE fait perdre sa place au lecteur
	 * serde_json (deserialize_any puis end_seq/end_map) et le jeton est refusé ; vide ([] ou {}),
	 * il est accepté. « iss » est mis en tampon (profondeur bornée). */
	const json_t *nbf = json_object_get(c, "nbf");
	if (nbf && ((json_is_array(nbf) && json_array_size(nbf) > 0) ||
		    (json_is_object(nbf) && json_object_size(nbf) > 0)))
		goto out;
	const json_t *aud = json_object_get(c, "aud"), *iss = json_object_get(c, "iss");
	if (iss && json_depth(iss) > SERDE_BUFFERED_MAX_DEPTH)
		goto out;

	/* validate() : exp < now - 60 → expiré (u64, comme le Rust). */
	uint64_t e = (uint64_t)json_integer_value(exp);
	if (e < now - 60)
		goto out;
	/* « aud » présent sans audience attendue → refus, lisible ou non (null compte pour absent) */
	if (aud && !json_is_null(aud))
		goto out;

	size_t nl = json_string_length(name);
	out->name = malloc(nl + 1);
	if (!out->name)
		goto out;
	memcpy(out->name, json_string_value(name), nl);
	out->name[nl] = '\0';
	out->name_len = nl;
	out->sub = (int64_t)json_integer_value(sub);
	out->role = r;
	out->exp = e;
	out->has_gen = gen && !json_is_null(gen);
	out->gen = out->has_gen ? (int64_t)json_integer_value(gen) : 0;
	/* « sid » : champ propre au hub C, que le Rust ignore. Mal formé, il est ignoré de même. */
	const json_t *sid = json_object_get(c, "sid");
	out->sid[0] = '\0';
	if (json_is_string(sid) && sid_ok(json_string_value(sid), json_string_length(sid))) {
		memcpy(out->sid, json_string_value(sid), json_string_length(sid));
		out->sid[json_string_length(sid)] = '\0';
	}
	ok = true;
out:
	json_decref(c);
	return ok;
}

bool mh_jwt_check(const char *secret, size_t secret_len, const char *tok, size_t tok_len,
		  uint64_t now, mh_claims *out)
{
	memset(out, 0, sizeof *out);
	out->role = MH_ROLE_NONE;
	if (secret_len == 0) /* clé vide refusée, comme DecodingKey::from_secret */
		return false;
	/* rsplitn(2, '.') deux fois : signature après le dernier point, charge utile avant. */
	const char *last = nullptr;
	for (size_t i = tok_len; i > 0; i--)
		if (tok[i - 1] == '.') {
			last = tok + i - 1;
			break;
		}
	if (!last)
		return false;
	size_t msg_len = (size_t)(last - tok);
	const char *sig = last + 1;
	size_t sig_len = tok_len - msg_len - 1;
	const char *mid = nullptr;
	for (size_t i = msg_len; i > 0; i--)
		if (tok[i - 1] == '.') {
			mid = tok + i - 1;
			break;
		}
	if (!mid)
		return false;
	size_t hdr_len = (size_t)(mid - tok);
	const char *pl = mid + 1;
	size_t pl_len = msg_len - hdr_len - 1;

	bool ok = false;
	unsigned char *hdr = malloc(hdr_len / 4 * 3 + 3), *payload = nullptr;
	size_t hn, pn;
	if (!hdr || mh_b64_decode(MH_B64_URL, tok, hdr_len, hdr, hdr_len / 4 * 3 + 3, &hn) != 0)
		goto out;
	if (!header_ok(hdr, hn))
		goto out;
	/* Signature : la chaîne base64 doit être exactement celle recalculée (comparaison à temps
	 * constant, comme jsonwebtoken). */
	char want[44];
	if (!hs256_b64(secret, secret_len, tok, msg_len, want))
		goto out;
	if (sig_len != 43 || CRYPTO_memcmp(sig, want, 43) != 0)
		goto out;
	payload = malloc(pl_len / 4 * 3 + 3);
	if (!payload ||
	    mh_b64_decode(MH_B64_URL, pl, pl_len, payload, pl_len / 4 * 3 + 3, &pn) != 0)
		goto out;
	ok = claims_ok(payload, pn, now, out);
out:
	free(hdr);
	free(payload);
	return ok;
}

/* ------------------------------------------------------------------ adresses privées */

static bool private_v4(const unsigned char *a)
{
	return a[0] == 10 || (a[0] == 172 && (a[1] & 0xf0) == 16) || (a[0] == 192 && a[1] == 168) ||
	       a[0] == 127 || (a[0] == 169 && a[1] == 254);
}

bool mh_is_private_ip(const unsigned char *a, size_t len)
{
	if (len == 4)
		return private_v4(a);
	if (len != 16)
		return false;
	static const unsigned char MAPPED[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
	static const unsigned char LOOP[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
	if (memcmp(a, MAPPED, 12) == 0)
		return private_v4(a + 12);
	unsigned seg0 = ((unsigned)a[0] << 8) | a[1];
	return memcmp(a, LOOP, 16) == 0 || (seg0 & 0xfe00) == 0xfc00 || (seg0 & 0xffc0) == 0xfe80;
}

/* ------------------------------------------------------------------ jetons des stations */

static bool tok_chars(const char *s, size_t len, size_t want)
{
	if (len != want)
		return false;
	for (size_t i = 0; i < len; i++) {
		char c = s[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
		      c == '_' || c == '-'))
			return false;
	}
	return true;
}

bool mh_station_token_parse(const char *t, size_t len, const char **id, const char **secret)
{
	if (len < 4 || memcmp(t, "st1.", 4) != 0)
		return false;
	const char *rest = t + 4;
	size_t rlen = len - 4;
	const char *dot = memchr_c(rest, rlen, '.');
	if (!dot)
		return false;
	size_t idlen = (size_t)(dot - rest);
	if (!tok_chars(rest, idlen, 12) || !tok_chars(dot + 1, rlen - idlen - 1, 32))
		return false;
	*id = rest;
	*secret = dot + 1;
	return true;
}

/* ------------------------------------------------------------------ empreinte des jetons */

/* char::is_whitespace de Rust (propriété Unicode White_Space). */
static bool uni_space(uint32_t c)
{
	return (c >= 0x09 && c <= 0x0d) || c == 0x20 || c == 0x85 || c == 0xa0 || c == 0x1680 ||
	       (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f ||
	       c == 0x205f || c == 0x3000;
}

/* Décode le caractère UTF-8 en s[0..len) ; rend sa longueur, 0 si invalide. */
static size_t utf8_fwd(const unsigned char *s, size_t len, uint32_t *cp)
{
	if (len == 0)
		return 0;
	unsigned char c = s[0];
	size_t n;
	uint32_t v;
	if (c < 0x80) {
		*cp = c;
		return 1;
	} else if ((c & 0xe0) == 0xc0) {
		n = 2;
		v = c & 0x1f;
	} else if ((c & 0xf0) == 0xe0) {
		n = 3;
		v = c & 0x0f;
	} else if ((c & 0xf8) == 0xf0) {
		n = 4;
		v = c & 0x07;
	} else {
		return 0;
	}
	if (len < n)
		return 0;
	for (size_t i = 1; i < n; i++) {
		if ((s[i] & 0xc0) != 0x80)
			return 0;
		v = (v << 6) | (s[i] & 0x3f);
	}
	*cp = v;
	return n;
}

/* Le caractère qui finit en s[len-1] ; rend sa longueur, 0 si invalide. */
static size_t utf8_back(const unsigned char *s, size_t len, uint32_t *cp)
{
	size_t k = 1;
	while (k <= 4 && k <= len && (s[len - k] & 0xc0) == 0x80)
		k++;
	if (k > 4 || k > len)
		return 0;
	return utf8_fwd(s + len - k, k, cp) == k ? k : 0;
}

int mh_reset_token_hash(const char *t, size_t len, char out[65])
{
	const unsigned char *s = (const unsigned char *)t;
	uint32_t cp;
	size_t n;
	while (len > 0 && (n = utf8_fwd(s, len, &cp)) > 0 && uni_space(cp)) {
		s += n;
		len -= n;
	}
	while (len > 0 && (n = utf8_back(s, len, &cp)) > 0 && uni_space(cp))
		len -= n;
	unsigned char md[SHA256_DIGEST_LENGTH];
	if (!SHA256(len ? s : (const unsigned char *)"", len, md))
		return -1;
	static const char HEX[] = "0123456789abcdef";
	for (size_t i = 0; i < SHA256_DIGEST_LENGTH; i++) {
		out[2 * i] = HEX[md[i] >> 4];
		out[2 * i + 1] = HEX[md[i] & 15];
	}
	out[64] = '\0';
	return 0;
}
