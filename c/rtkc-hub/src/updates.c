/*
 * Mises à jour des stations (crates/hub/src/updates.rs) : signature, versions, plan par lots,
 * changement de clé. Voir updates.h.
 */
#include "updates.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include "b64.h"
#include "chrono.h"
#include "json.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ signature */

/* Même clé que deploy/station/cle-publication.pub de la Station. */
const char *mh_publication_key(void)
{
	return "ed25519:TLGx94ZQeCJB8BQjmCJmFZVITLA/xBTSfpEp6g6Sc8U=";
}

static EVP_PKEY *key_of(const unsigned char seed[32])
{
	return EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed, 32);
}

int mh_upd_sign(const unsigned char seed[32], const json_t *v, char out[100])
{
	mh_buf m;
	mh_buf_init(&m, 0);
	int rc = -1;
	EVP_PKEY *k = key_of(seed);
	EVP_MD_CTX *ctx = EVP_MD_CTX_new();
	unsigned char sig[64];
	size_t sl = sizeof sig;
	/* canonical : serde_json::to_string d'une valeur aux clés triées (mh_json_dump trie toujours). */
	if (k && ctx && mh_json_dump(v, &m) == 0 && EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, k) == 1 &&
	    EVP_DigestSign(ctx, sig, &sl, (const unsigned char *)(m.data ? m.data : ""), m.len) == 1 && sl == 64) {
		memcpy(out, "ed25519:", 8);
		size_t l = mh_b64_encode(MH_B64_STD, sig, 64, out + 8);
		while (l % 4)
			out[8 + l++] = '=';
		out[8 + l] = '\0';
		rc = 0;
	}
	EVP_MD_CTX_free(ctx);
	EVP_PKEY_free(k);
	mh_buf_free(&m);
	return rc;
}

void mh_upd_key_string(const unsigned char pub[32], char out[64])
{
	memcpy(out, "ed25519:", 8);
	size_t l = mh_b64_encode(MH_B64_STD, pub, 32, out + 8);
	while (l % 4) /* base64 STANDARD : avec bourrage */
		out[8 + l++] = '=';
	out[8 + l] = '\0';
}

bool mh_upd_version_ok(const char *v, size_t n)
{
	/* core = v.split('-').next() : X.Y.Z, chaque partie de 1 à 6 chiffres */
	size_t core = 0;
	while (core < n && v[core] != '-')
		core++;
	size_t parts = 0, len = 0;
	for (size_t i = 0; i <= core; i++) {
		if (i == core || v[i] == '.') {
			if (len == 0 || len > 6)
				return false;
			parts++;
			len = 0;
		} else if (v[i] >= '0' && v[i] <= '9') {
			len++;
		} else {
			return false;
		}
	}
	if (parts != 3 || n > 48)
		return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)v[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-'))
			return false;
	}
	return true;
}

int mh_upd_generate(unsigned char seed[32], unsigned char pub[32])
{
	if (RAND_bytes(seed, 32) != 1)
		return -1;
	EVP_PKEY *k = key_of(seed);
	size_t pl = 32;
	int rc = k && EVP_PKEY_get_raw_public_key(k, pub, &pl) == 1 && pl == 32 ? 0 : -1;
	EVP_PKEY_free(k);
	return rc;
}

static const unsigned char PKCS8_HEAD[16] = {0x30, 0x51, 0x02, 0x01, 0x01, 0x30, 0x05, 0x06,
					     0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20};
static const unsigned char PKCS8_MID[3] = {0x81, 0x21, 0x00};

int mh_upd_stage(const char *dir, const unsigned char seed[32], const unsigned char pub[32], const char *stamp,
		 char out[1024])
{
	if (snprintf(out, 1024, "%s/signing.key.new-%s", dir, stamp) >= 1024)
		return -1;
	unsigned char b[83];
	memcpy(b, PKCS8_HEAD, 16);
	memcpy(b + 16, seed, 32);
	memcpy(b + 48, PKCS8_MID, 3);
	memcpy(b + 51, pub, 32);
	int fd = open(out, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	int rc = -1;
	if (fd >= 0) {
		size_t w = 0;
		while (w < sizeof b) {
			ssize_t k = write(fd, b + w, sizeof b - w);
			if (k < 0 && errno == EINTR)
				continue;
			if (k <= 0)
				break;
			w += (size_t)k;
		}
		rc = w == sizeof b && fsync(fd) == 0 ? 0 : -1;
		close(fd);
		if (rc != 0)
			unlink(out);
	}
	OPENSSL_cleanse(b, sizeof b);
	return rc;
}

int mh_upd_commit(const char *dir, const char *staged, const char *stamp, char err[256])
{
	char cur[1024], prev[1024];
	snprintf(cur, sizeof cur, "%s/signing.key", dir);
	snprintf(prev, sizeof prev, "%s/signing.key.prev-%s", dir, stamp);
	if (link(cur, prev) != 0) {
		snprintf(err, 256, "ancienne clé non conservée : %s", strerror(errno));
		return -1;
	}
	if (rename(staged, cur) != 0) {
		snprintf(err, 256, "nouvelle clé non installée : %s", strerror(errno));
		unlink(prev);
		return -1;
	}
	int fd = open(dir, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (fsync(fd) != 0) { /* sync_all du dossier : erreur ignorée, comme le Rust */
		}
		close(fd);
	}
	return 0;
}

/* ------------------------------------------------------------------ plan par lots */

void mh_plan_free(mh_plan *p)
{
	for (size_t i = 0; i < p->nb; i++) {
		for (size_t k = 0; k < p->b[i].nmps; k++)
			free(p->b[i].mps[k]);
		free(p->b[i].mps);
		free(p->b[i].mpl);
	}
	free(p->b);
	p->b = nullptr;
	p->nb = 0;
}

/* Unexpected de serde pour une valeur relue (Content) : « integer `5` », « string "x" »… */
static void unexpected(const json_t *v, mh_buf *out)
{
	switch (json_typeof(v)) {
	case JSON_NULL: mh_buf_puts(out, "null"); break; /* relevé sur le hub Rust (Content::Unit) */
	case JSON_TRUE: mh_buf_puts(out, "boolean `true`"); break;
	case JSON_FALSE: mh_buf_puts(out, "boolean `false`"); break;
	case JSON_ARRAY: mh_buf_puts(out, "sequence"); break;
	case JSON_OBJECT: mh_buf_puts(out, "map"); break;
	case JSON_INTEGER: mh_buf_putf(out, "integer `%" JSON_INTEGER_FORMAT "`", json_integer_value(v)); break;
	case JSON_REAL: {
		/* Display de f64 avec « .0 » (serde : Unexpected::Float) */
		mh_buf t;
		mh_buf_init(&t, 64);
		mh_json_put_f64(json_real_value(v), &t);
		mh_buf_puts(out, "floating point `");
		mh_buf_put(out, t.data ? t.data : "", t.len);
		mh_buf_putc(out, '`');
		mh_buf_free(&t);
		break;
	}
	case JSON_STRING: {
		/* Debug de &str */
		const char *s = json_string_value(v);
		size_t n = json_string_length(v);
		mh_buf_puts(out, "string \"");
		for (size_t k = 0; k < n; k++) {
			char ch = s[k];
			if (ch == '"' || ch == '\\')
				mh_buf_putc(out, '\\');
			if (ch == '\n')
				mh_buf_puts(out, "\\n");
			else if (ch == '\r')
				mh_buf_puts(out, "\\r");
			else if (ch == '\t')
				mh_buf_puts(out, "\\t");
			else
				mh_buf_putc(out, ch);
		}
		mh_buf_putc(out, '"');
		break;
	}
	}
}

static int invalid_type(const json_t *v, const char *expected, mh_buf *err)
{
	mh_buf_puts(err, "invalid type: ");
	unexpected(v, err);
	mh_buf_putf(err, ", expected %s", expected);
	return -1;
}

/* i64 depuis Content (U64, I64 ; sinon invalid type) */
static int content_i64(const json_t *v, int64_t *out, mh_buf *err)
{
	if (!json_is_integer(v))
		return invalid_type(v, "i64", err);
	*out = json_integer_value(v);
	return 0;
}

static int batch_field(const char *k, const json_t *v, mh_batch *b, bool *seen, mh_buf *err)
{
	if (!strcmp(k, "at_utc")) {
		if (seen[0]) {
			mh_buf_puts(err, "duplicate field `at_utc`");
			return -1;
		}
		seen[0] = true;
		if (!json_is_string(v))
			return invalid_type(v, "an RFC 3339 formatted date and time string", err);
		const char *e = mh_chrono_parse(json_string_value(v), json_string_length(v), &b->at_s, &b->at_ns);
		if (e) {
			mh_buf_puts(err, e);
			return -1;
		}
	} else if (!strcmp(k, "share")) {
		if (seen[1]) {
			mh_buf_puts(err, "duplicate field `share`");
			return -1;
		}
		seen[1] = true;
		if (json_is_null(v))
			return 0;
		if (!json_is_number(v))
			return invalid_type(v, "f64", err);
		b->has_share = true;
		b->share = json_number_value(v);
	} else if (!strcmp(k, "min")) {
		if (seen[2]) {
			mh_buf_puts(err, "duplicate field `min`");
			return -1;
		}
		seen[2] = true;
		if (json_is_null(v))
			return 0;
		if (!json_is_integer(v))
			return invalid_type(v, "usize", err);
		if (json_integer_value(v) < 0) {
			mh_buf_putf(err, "invalid value: integer `%" JSON_INTEGER_FORMAT "`, expected usize", json_integer_value(v));
			return -1;
		}
		b->has_min = true;
		b->min = (uint64_t)json_integer_value(v);
	} else if (!strcmp(k, "mountpoints")) {
		if (seen[3]) {
			mh_buf_puts(err, "duplicate field `mountpoints`");
			return -1;
		}
		seen[3] = true;
		if (json_is_null(v))
			return 0;
		if (!json_is_array(v))
			return invalid_type(v, "a sequence", err);
		size_t n = json_array_size(v);
		b->has_mps = true;
		b->mps = calloc(n ? n : 1, sizeof *b->mps);
		b->mpl = calloc(n ? n : 1, sizeof *b->mpl);
		if (!b->mps || !b->mpl) {
			mh_buf_puts(err, "out of memory");
			return -1;
		}
		for (size_t i = 0; i < n; i++) {
			const json_t *x = json_array_get(v, i);
			if (!json_is_string(x))
				return invalid_type(x, "a string", err);
			b->mps[i] = malloc(json_string_length(x) + 1);
			if (!b->mps[i]) {
				mh_buf_puts(err, "out of memory");
				return -1;
			}
			memcpy(b->mps[i], json_string_value(x), json_string_length(x) + 1);
			b->mpl[i] = json_string_length(x);
			b->nmps = i + 1;
		}
	}
	return 0;
}

static const char *const BATCH_FIELDS[4] = {"at_utc", "share", "min", "mountpoints"};

static int batch_from(const json_t *v, mh_batch *b, mh_buf *err)
{
	bool seen[4] = {false};
	if (json_is_object(v)) {
		const char *k;
		json_t *x;
		json_object_foreach((json_t *)v, k, x)
		{
			if (batch_field(k, x, b, seen, err) != 0)
				return -1;
		}
	} else if (json_is_array(v)) {
		size_t n = json_array_size(v);
		for (size_t i = 0; i < n && i < 4; i++)
			if (batch_field(BATCH_FIELDS[i], json_array_get(v, i), b, seen, err) != 0)
				return -1;
		if (n == 0) {
			mh_buf_puts(err, "invalid length 0, expected struct Batch with 4 elements");
			return -1;
		}
		if (n > 4) {
			mh_buf_putf(err, "invalid length %zu, expected 4 elements in sequence", n);
			return -1;
		}
	} else {
		return invalid_type(v, "struct Batch", err);
	}
	if (!seen[0]) {
		mh_buf_puts(err, "missing field `at_utc`");
		return -1;
	}
	return 0;
}

int mh_plan_from_pairs(const json_t *pairs, mh_plan *p, mh_buf *err)
{
	memset(p, 0, sizeof *p);
	p->window_min = 120;
	p->jitter_min = 15;
	bool seen[3] = {false};
	size_t n = json_array_size(pairs);
	for (size_t i = 0; i < n; i++) {
		const json_t *pr = json_array_get(pairs, i);
		const char *k = json_string_value(json_array_get(pr, 0));
		const json_t *v = json_array_get(pr, 1);
		if (!k)
			continue;
		if (!strcmp(k, "batches")) {
			if (seen[0]) {
				mh_buf_puts(err, "duplicate field `batches`");
				goto fail;
			}
			seen[0] = true;
			if (!json_is_array(v)) {
				invalid_type(v, "a sequence", err);
				goto fail;
			}
			size_t nb = json_array_size(v);
			mh_plan_free(p);
			p->b = calloc(nb ? nb : 1, sizeof *p->b);
			if (!p->b) {
				mh_buf_puts(err, "out of memory");
				goto fail;
			}
			for (size_t j = 0; j < nb; j++) {
				p->nb = j + 1;
				if (batch_from(json_array_get(v, j), &p->b[j], err) != 0)
					goto fail;
			}
			p->nb = nb;
		} else if (!strcmp(k, "window_min") || !strcmp(k, "jitter_min")) {
			bool w = k[0] == 'w';
			if (seen[w ? 1 : 2]) {
				mh_buf_putf(err, "duplicate field `%s`", k);
				goto fail;
			}
			seen[w ? 1 : 2] = true;
			if (content_i64(v, w ? &p->window_min : &p->jitter_min, err) != 0)
				goto fail;
		}
	}
	if (!seen[0]) {
		mh_buf_puts(err, "missing field `batches`");
		goto fail;
	}
	return 0;
fail:
	mh_plan_free(p);
	return -1;
}

json_t *mh_plan_json(const mh_plan *p)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < p->nb; i++) {
		const mh_batch *b = &p->b[i];
		char at[64];
		json_t *mps = nullptr;
		if (b->has_mps) {
			mps = json_array();
			for (size_t k = 0; mps && k < b->nmps; k++)
				if (json_array_append_new(mps, json_stringn(b->mps[k], b->mpl[k])) != 0) {
					json_decref(mps);
					mps = nullptr;
				}
		}
		json_t *o = mh_chrono_ser(b->at_s, b->at_ns, at) && (!b->has_mps || mps)
				    ? json_pack("{s:s, s:o, s:o, s:o}", "at_utc", at, "share",
						b->has_share ? json_real(b->share) : json_null(), "min",
						b->has_min ? json_integer((json_int_t)b->min) : json_null(), "mountpoints",
						b->has_mps ? mps : json_null())
				    : nullptr;
		if (!o) {
			if (b->has_mps && !mps) {
			}
			json_decref(a);
			return nullptr;
		}
		if (json_array_append_new(a, o) != 0) {
			json_decref(a);
			return nullptr;
		}
	}
	if (!a)
		return nullptr;
	return json_pack("{s:o, s:I, s:I}", "batches", a, "window_min", (json_int_t)p->window_min, "jitter_min",
			 (json_int_t)p->jitter_min);
}

/* updates::jitter_s */
static int64_t jitter_s(const char *mp, size_t n, uint64_t salt, int64_t jitter_min)
{
	if (jitter_min <= 0)
		return 0;
	uint64_t h = 0xcbf29ce484222325ull ^ salt;
	for (size_t i = 0; i < n; i++) {
		h ^= (unsigned char)mp[i];
		h *= 0x100000001b3ull;
	}
	return (int64_t)(h % ((uint64_t)jitter_min * 60));
}

typedef struct {
	char *s;
	size_t n;
} sv;

static int cmp_sv(const void *a, const void *b)
{
	const sv *x = a, *y = b;
	size_t m = x->n < y->n ? x->n : y->n;
	int c = memcmp(x->s, y->s, m);
	return c ? c : (x->n > y->n) - (x->n < y->n);
}

static bool ts_lt(int64_t as, int32_t an, int64_t bs, int32_t bn)
{
	return as < bs || (as == bs && an < bn);
}

int mh_upd_assign(const mh_plan *p, char **mps, size_t *mpl, size_t n, uint64_t salt, mh_slot **out, size_t *nout,
		  mh_buf *err)
{
	*out = nullptr;
	*nout = 0;
	if (p->nb == 0) {
		mh_buf_puts(err, "au moins un lot");
		return -1;
	}
	if (p->window_min < 1 || p->window_min > 24 * 60 * 7 || p->jitter_min < 0 || p->jitter_min > 24 * 60) {
		mh_buf_puts(err, "window_min de 1 à 10080, jitter_min de 0 à 1440");
		return -1;
	}
	sv *all = calloc(n ? n : 1, sizeof *all);
	bool *taken = calloc(n ? n : 1, sizeof *taken);
	mh_slot *o = calloc(n ? n : 1, sizeof *o);
	int rc = -1;
	if (!all || !taken || !o) {
		mh_buf_puts(err, "mémoire");
		goto fin;
	}
	for (size_t i = 0; i < n; i++)
		all[i] = (sv){mps[i], mpl[i]};
	if (n)
		qsort(all, n, sizeof *all, cmp_sv);
	size_t m = 0;
	for (size_t i = 0; i < n; i++)
		if (m == 0 || cmp_sv(&all[m - 1], &all[i]) != 0)
			all[m++] = all[i];
	n = m;
	size_t no = 0;
	for (size_t bi = 0; bi < p->nb; bi++) {
		const mh_batch *b = &p->b[bi];
		if (bi > 0 && ts_lt(b->at_s, b->at_ns, p->b[bi - 1].at_s, p->b[bi - 1].at_ns)) {
			mh_buf_putf(err, "lot %zu : heure antérieure au lot précédent", bi + 1);
			goto fin;
		}
		size_t want = 0;
		bool listed = b->has_mps;
		if (!listed) {
			double share = b->has_share ? b->share : 1.0;
			if (!(share >= 0.0 && share <= 1.0) || share <= 0.0) {
				mh_buf_putf(err, "lot %zu : share entre 0 et 1", bi + 1);
				goto fin;
			}
			double c = ceil(share * (double)n);
			uint64_t target = c >= 18446744073709551616.0 ? UINT64_MAX : c <= 0 ? 0 : (uint64_t)c;
			uint64_t mn = b->has_min ? b->min : 1;
			if (target < mn)
				target = mn;
			if (target > n)
				target = n;
			size_t already = 0;
			for (size_t i = 0; i < n; i++)
				already += taken[i];
			want = target > already ? (size_t)target - already : 0;
		}
		for (size_t i = 0; i < n; i++) {
			if (taken[i])
				continue;
			if (listed) {
				bool in = false;
				for (size_t k = 0; !in && k < b->nmps; k++)
					in = b->mpl[k] == all[i].n && !memcmp(b->mps[k], all[i].s, all[i].n);
				if (!in)
					continue;
			} else {
				if (want == 0)
					break;
				want--;
			}
			taken[i] = true;
			int64_t j = jitter_s(all[i].s, all[i].n, salt, p->jitter_min);
			mh_slot *s = &o[no++];
			s->mp = all[i].s;
			s->mpl = all[i].n;
			s->batch = bi;
			s->nb_s = b->at_s + j;
			s->nb_ns = b->at_ns;
			s->na_s = s->nb_s + p->window_min * 60;
			s->na_ns = s->nb_ns;
			/* DateTime + Duration panique hors de la plage de chrono */
			char t[64];
			if (!mh_chrono_ser(s->nb_s, s->nb_ns, t) || !mh_chrono_ser(s->na_s, s->na_ns, t)) {
				rc = -2;
				goto fin;
			}
		}
	}
	*out = o;
	*nout = no;
	o = nullptr;
	rc = 0;
fin:
	free(all);
	free(taken);
	free(o);
	return rc;
}
