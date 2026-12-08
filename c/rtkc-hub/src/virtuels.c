/* Points de montage virtuels du caster (NEAR, NEAR4, VBS) : voir virtuels.h. Propre au hub C. */
#include "virtuels.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "json.h"
#include "log.h"
#include "mapi.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ noms (échappement par octet) */

/* Longueur de la suite UTF-8 valide qui commence en s[0] (n octets disponibles), 0 si invalide. */
static size_t utf8_seq(const unsigned char *s, size_t n, uint32_t *cp)
{
	unsigned char c = s[0];
	if (c < 0x80) {
		*cp = c;
		return 1;
	}
	size_t len;
	uint32_t v, min;
	if (c >= 0xC2 && c <= 0xDF) {
		len = 2, v = c & 0x1F, min = 0x80;
	} else if (c >= 0xE0 && c <= 0xEF) {
		len = 3, v = c & 0x0F, min = 0x800;
	} else if (c >= 0xF0 && c <= 0xF4) {
		len = 4, v = c & 0x07, min = 0x10000;
	} else {
		return 0;
	}
	if (len > n)
		return 0;
	for (size_t i = 1; i < len; i++) {
		if ((s[i] & 0xC0) != 0x80)
			return 0;
		v = (v << 6) | (s[i] & 0x3F);
	}
	if (v < min || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF))
		return 0;
	*cp = v;
	return len;
}

int mh_virt_name(const char *s, size_t n, mh_buf *out)
{
	/* 1. caractères (UTF-8 de jansson) → octets */
	unsigned char raw[MH_VIRT_MAX_NAME];
	size_t k = 0;
	for (size_t i = 0; i < n;) {
		uint32_t cp;
		size_t l = utf8_seq((const unsigned char *)s + i, n - i, &cp);
		if (!l || cp > 0xFF || k == sizeof raw)
			return -1;
		raw[k++] = (unsigned char)cp;
		i += l;
	}
	/* 2. octets → UTF-8 ; contrôle ou suite invalide → U+FFFD */
	for (size_t i = 0; i < k;) {
		uint32_t cp;
		size_t l = utf8_seq(raw + i, k - i, &cp);
		if (!l || cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F)) {
			mh_buf_puts(out, "\xEF\xBF\xBD");
			i += l ? l : 1;
		} else {
			mh_buf_put(out, raw + i, l);
			i += l;
		}
	}
	return mh_buf_failed(out) ? -1 : 0;
}

/* ------------------------------------------------------------------ lecture de /virtual */

typedef struct {
	char *err;
	size_t el;
	bool bad;
} rd;

static void refuse(rd *r, const char *list, size_t i, const char *key)
{
	if (r->bad)
		return;
	r->bad = true;
	if (list)
		snprintf(r->err, r->el, "réponse illisible (%s[%zu].%s)", list, i, key);
	else
		snprintf(r->err, r->el, "réponse illisible (%s)", key);
}

/* Champs lus ; chaque lecteur rend une valeur neuve, ou nullptr et `bad` posé. */
typedef struct {
	rd *r;
	const json_t *o;
	const char *list;
	size_t i;
} ctx;

static json_t *get(ctx *c, const char *k, bool *null_ok)
{
	json_t *x = json_object_get(c->o, k);
	if (!x) {
		refuse(c->r, c->list, c->i, k);
		return nullptr;
	}
	if (null_ok)
		*null_ok = json_is_null(x);
	return x;
}

static json_t *f_name(ctx *c, const char *k, bool nullable)
{
	bool isnull = false;
	json_t *x = get(c, k, &isnull);
	if (!x)
		return nullptr;
	if (nullable && isnull)
		return json_null();
	if (!json_is_string(x)) {
		refuse(c->r, c->list, c->i, k);
		return nullptr;
	}
	mh_buf b;
	mh_buf_init(&b, 4 * MH_VIRT_MAX_NAME);
	json_t *v = nullptr;
	if (mh_virt_name(json_string_value(x), json_string_length(x), &b) == 0)
		v = json_stringn(b.data ? b.data : "", b.len);
	mh_buf_free(&b);
	if (!v)
		refuse(c->r, c->list, c->i, k);
	return v;
}

/* Valeur d'une liste fermée du caster (type, served_by, last_reason, exclusion, conversion) : gardée
 * telle quelle si c'est un mot [a-z0-9_]{1,32} (une valeur nouvelle du caster s'affiche brute). */
static json_t *f_word(ctx *c, const char *k, bool nullable)
{
	bool isnull = false;
	json_t *x = get(c, k, &isnull);
	if (!x)
		return nullptr;
	if (nullable && isnull)
		return json_null();
	const char *s = json_is_string(x) ? json_string_value(x) : nullptr;
	size_t n = s ? json_string_length(x) : 0;
	bool ok = s && n >= 1 && n <= 32;
	for (size_t i = 0; ok && i < n; i++)
		ok = (s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '_';
	if (!ok) {
		refuse(c->r, c->list, c->i, k);
		return nullptr;
	}
	return json_stringn(s, n);
}

static json_t *f_bool(ctx *c, const char *k)
{
	json_t *x = get(c, k, nullptr);
	if (!x)
		return nullptr;
	if (!json_is_boolean(x)) {
		refuse(c->r, c->list, c->i, k);
		return nullptr;
	}
	return json_boolean(json_is_true(x));
}

static json_t *f_count(ctx *c, const char *k)
{
	json_t *x = get(c, k, nullptr);
	if (!x)
		return nullptr;
	if (!json_is_integer(x) || json_integer_value(x) < 0) {
		refuse(c->r, c->list, c->i, k);
		return nullptr;
	}
	return json_integer(json_integer_value(x));
}

/* distance_km : réel de 0 à 100 000 km, ou null. */
static json_t *f_km(ctx *c, const char *k)
{
	bool isnull = false;
	json_t *x = get(c, k, &isnull);
	if (!x)
		return nullptr;
	if (isnull)
		return json_null();
	double d = json_is_number(x) ? json_number_value(x) : -1.0;
	if (!(d >= 0.0 && d <= 100000.0)) {
		refuse(c->r, c->list, c->i, k);
		return nullptr;
	}
	return json_real(d);
}

/* choice_time : « AAAA-MM-JJTHH:MM:SS[.f…]Z » (UTC), ou null. */
static json_t *f_time(ctx *c, const char *k)
{
	bool isnull = false;
	json_t *x = get(c, k, &isnull);
	if (!x)
		return nullptr;
	if (isnull)
		return json_null();
	static const char PAT[] = "dddd-dd-ddTdd:dd:dd";
	const char *s = json_is_string(x) ? json_string_value(x) : nullptr;
	size_t n = s ? json_string_length(x) : 0, p = sizeof PAT - 1;
	bool ok = s && n > p && n <= p + 11 && s[n - 1] == 'Z';
	for (size_t i = 0; ok && i < p; i++)
		ok = PAT[i] == 'd' ? (s[i] >= '0' && s[i] <= '9') : s[i] == PAT[i];
	if (ok && n > p + 1) {
		ok = s[p] == '.' && n > p + 2;
		for (size_t i = p + 1; ok && i < n - 1; i++)
			ok = s[i] >= '0' && s[i] <= '9';
	}
	if (!ok) {
		refuse(c->r, c->list, c->i, k);
		return nullptr;
	}
	return json_stringn(s, n);
}

/* Liste de types RTCM (entiers de 0 à 4095, au plus MH_VIRT_MAX_LIST). */
static json_t *types_list(ctx *c, const json_t *a, const char *k)
{
	json_t *out = json_array();
	bool ok = out && json_is_array(a) && json_array_size(a) <= MH_VIRT_MAX_LIST;
	for (size_t i = 0; ok && i < json_array_size(a); i++) {
		const json_t *t = json_array_get(a, i);
		ok = json_is_integer(t) && json_integer_value(t) >= 0 && json_integer_value(t) <= 4095 &&
		     json_array_append_new(out, json_integer(json_integer_value(t))) == 0;
	}
	if (!ok) {
		json_decref(out);
		refuse(c->r, c->list, c->i, k);
		return nullptr;
	}
	return out;
}

/* rtcm_filter : null, ou { pass: [types] | null, convert: [ {types, conversion} ] | null }. */
static json_t *f_filter(ctx *c, const char *k)
{
	bool isnull = false;
	json_t *x = get(c, k, &isnull);
	if (!x)
		return nullptr;
	if (isnull)
		return json_null();
	if (!json_is_object(x)) {
		refuse(c->r, c->list, c->i, k);
		return nullptr;
	}
	json_t *pass = json_object_get(x, "pass"), *conv = json_object_get(x, "convert");
	json_t *op = !pass || json_is_null(pass) ? json_null() : types_list(c, pass, "rtcm_filter.pass");
	json_t *oc = nullptr;
	if (!conv || json_is_null(conv)) {
		oc = json_null();
	} else if (json_is_array(conv) && json_array_size(conv) <= MH_VIRT_MAX_LIST && (oc = json_array())) {
		for (size_t i = 0; !c->r->bad && i < json_array_size(conv); i++) {
			const json_t *e = json_array_get(conv, i);
			if (!json_is_object(e)) {
				refuse(c->r, c->list, c->i, "rtcm_filter.convert");
				break;
			}
			ctx sub = {c->r, e, c->list, c->i};
			json_t *ty = types_list(&sub, json_object_get(e, "types"), "rtcm_filter.convert.types");
			json_t *cv = f_word(&sub, "conversion", false);
			if (!ty || !cv || json_array_append_new(oc, json_pack("{s:o, s:o}", "types", ty, "conversion", cv)) != 0) {
				if (!ty || !cv) {
					json_decref(ty);
					json_decref(cv);
				}
				refuse(c->r, c->list, c->i, "rtcm_filter.convert");
			}
		}
	} else {
		refuse(c->r, c->list, c->i, "rtcm_filter.convert");
	}
	if (c->r->bad || !op || !oc) {
		json_decref(op);
		json_decref(oc);
		refuse(c->r, c->list, c->i, k);
		return nullptr;
	}
	return json_pack("{s:o, s:o}", "pass", op, "convert", oc);
}

/* Ajoute la clé (valeur neuve, prise) ; rien si la valeur manque (`bad` déjà posé). */
static void put(json_t *o, const char *k, json_t *v, rd *r)
{
	if (!v || json_object_set_new(o, k, v) != 0) {
		if (!r->bad) {
			r->bad = true;
			snprintf(r->err, r->el, "mémoire");
		}
	}
}

static json_t *mountpoint(ctx *c)
{
	json_t *o = json_object();
	put(o, "name", f_name(c, "name", false), c->r);
	put(o, "type", f_word(c, "type", false), c->r);
	put(o, "in_sourcetable", f_bool(c, "in_sourcetable"), c->r);
	put(o, "rtcm_filter", f_filter(c, "rtcm_filter"), c->r);
	put(o, "rovers", f_count(c, "rovers"), c->r);
	return o;
}

static json_t *rover(ctx *c)
{
	json_t *o = json_object();
	put(o, "id", f_count(c, "id"), c->r);
	put(o, "mountpoint", f_name(c, "mountpoint", false), c->r);
	put(o, "served_by", f_word(c, "served_by", false), c->r);
	put(o, "base", f_name(c, "base", true), c->r);
	put(o, "distance_km", f_km(c, "distance_km"), c->r);
	put(o, "choice_time", f_time(c, "choice_time"), c->r);
	put(o, "switches", f_count(c, "switches"), c->r);
	put(o, "last_reason", f_word(c, "last_reason", true), c->r);
	put(o, "user", f_name(c, "user", true), c->r);
	return o;
}

static json_t *base(ctx *c)
{
	json_t *o = json_object();
	put(o, "mountpoint", f_name(c, "mountpoint", false), c->r);
	put(o, "near_candidate", f_bool(c, "near_candidate"), c->r);
	put(o, "exclusion", f_word(c, "exclusion", true), c->r);
	put(o, "rovers", f_count(c, "rovers"), c->r);
	put(o, "virtual_rovers", f_count(c, "virtual_rovers"), c->r);
	return o;
}

/* Une liste du contrat et son total : au plus `max` entrées gardées (`*cut` posé au-delà). */
static void list(const json_t *root, json_t *out, const char *k, const char *ktotal, size_t max,
		 json_t *(*one)(ctx *), bool *cut, rd *r)
{
	const json_t *a = json_object_get(root, k), *t = json_object_get(root, ktotal);
	if (!json_is_array(a)) {
		refuse(r, nullptr, 0, k);
		return;
	}
	if (!json_is_integer(t) || json_integer_value(t) < 0) {
		refuse(r, nullptr, 0, ktotal);
		return;
	}
	json_t *arr = json_array();
	size_t n = json_array_size(a);
	if (n > max) {
		n = max;
		*cut = true;
	}
	for (size_t i = 0; arr && !r->bad && i < n; i++) {
		const json_t *e = json_array_get(a, i);
		if (!json_is_object(e)) {
			refuse(r, k, i, "(objet)");
			break;
		}
		ctx c = {r, e, k, i};
		json_t *v = one(&c);
		if (r->bad || !v || json_array_append_new(arr, v) != 0) {
			if (r->bad)
				json_decref(v);
			put(out, k, nullptr, r);
		}
	}
	json_int_t total = json_integer_value(t);
	if ((json_int_t)json_array_size(a) > total)
		total = (json_int_t)json_array_size(a);
	put(out, k, arr, r);
	put(out, ktotal, json_integer(total), r);
}

int mh_virt_parse(const char *s, size_t n, json_t **out, char *err, size_t el)
{
	*out = nullptr;
	rd r = {err, el, false};
	json_error_t je;
	json_t *root = json_loadb(s, n, JSON_ALLOW_NUL | JSON_REJECT_DUPLICATES, &je);
	if (!root || !json_is_object(root)) {
		snprintf(err, el, "réponse illisible (pas un objet JSON)");
		json_decref(root);
		return -1;
	}
	json_t *o = json_object();
	if (!o) {
		json_decref(root);
		snprintf(err, el, "mémoire");
		return -1;
	}
	bool cut = false;
	list(root, o, "mountpoints", "mountpoints_total", MH_VIRT_MAX_MP, mountpoint, &cut, &r);
	if (!r.bad)
		list(root, o, "rovers", "rovers_total", MH_VIRT_MAX_ROVERS, rover, &cut, &r);
	if (!r.bad)
		list(root, o, "bases", "bases_total", MH_VIRT_MAX_BASES, base, &cut, &r);
	const json_t *tr = json_object_get(root, "truncated");
	if (!r.bad && !json_is_boolean(tr))
		refuse(&r, nullptr, 0, "truncated");
	if (!r.bad)
		put(o, "truncated", json_boolean(cut || json_is_true(tr)), &r);
	json_decref(root);
	if (r.bad) {
		json_decref(o);
		return -1;
	}
	*out = o;
	return 0;
}

/* ------------------------------------------------------------------ relevé */

mh_virt_state mh_virt_snapshot(bool answered, int status, const char *body, size_t n, const char *at,
			       json_t **doc)
{
	char err[256] = "";
	*doc = nullptr;
	if (answered && status == 404) {
		*doc = json_pack("{s:s, s:s, s:n, s:n}", "state", "absent", "at", at, "error", "error_at");
		return MH_VIRT_ABSENT;
	}
	if (answered && status >= 200 && status < 300) {
		json_t *o;
		if (mh_virt_parse(body ? body : "", body ? n : 0, &o, err, sizeof err) == 0) {
			if (json_object_set_new(o, "state", json_string("ok")) != 0 ||
			    json_object_set_new(o, "at", json_string(at)) != 0 ||
			    json_object_set_new(o, "error", json_null()) != 0 ||
			    json_object_set_new(o, "error_at", json_null()) != 0) {
				json_decref(o);
				return MH_VIRT_ERROR;
			}
			*doc = o;
			return MH_VIRT_OK;
		}
	} else if (!answered) {
		snprintf(err, sizeof err, "caster injoignable (pas de réponse, ou réponse de plus de 8 Mio)");
	} else if (status == 401 || status == 403) {
		snprintf(err, sizeof err, "accès refusé par le caster (HTTP %d) : vérifier le compte d'administration", status);
	} else {
		snprintf(err, sizeof err, "réponse HTTP %d du caster", status);
	}
	*doc = json_pack("{s:s, s:s, s:s}", "state", "error", "error", err, "error_at", at);
	return MH_VIRT_ERROR;
}

/* Heure UTC « AAAA-MM-JJTHH:MM:SS.mmmZ » (horloge du système). */
static void now_text(char out[40])
{
	struct timespec ts;
	struct tm tm;
	clock_gettime(CLOCK_REALTIME, &ts);
	time_t t = ts.tv_sec;
	if (!gmtime_r(&t, &tm) || !strftime(out, 40, "%Y-%m-%dT%H:%M:%S", &tm)) {
		snprintf(out, 40, "1970-01-01T00:00:00.000Z");
		return;
	}
	size_t l = strlen(out);
	snprintf(out + l, 40 - l, ".%03ldZ", (long)(ts.tv_nsec / 1000000));
}

void mh_virt_collect(const mh_config *cfg, mh_db_pool *pool, int *last)
{
	mh_db *db = nullptr;
	int status = 0;
	mh_buf body;
	mh_buf_init(&body, 8 * 1024 * 1024);
	bool answered = mh_mapi_get_basic(cfg, "virtual", &status, &body) == 0 && !mh_buf_failed(&body);
	char at[40];
	now_text(at);
	json_t *doc;
	mh_virt_state st = mh_virt_snapshot(answered, status, body.data, body.len, at, &doc);
	mh_buf_free(&body);
	mh_buf txt;
	mh_buf_init(&txt, 0);
	if (!doc || mh_json_dump(doc, &txt) != 0 || mh_buf_failed(&txt)) {
		mh_warn("points de montage virtuels : relevé non écrit (mémoire)");
		goto out;
	}
	/* La base n'est prise qu'après la réponse du caster (jusqu'à 10 s). */
	if (!(db = mh_db_acquire(pool, 10000))) {
		mh_warn("points de montage virtuels : base indisponible, relevé non écrit");
		goto out;
	}
	const char *v[2] = {MH_VIRT_KEY, txt.data};
	/* « error » fusionné (jsonb ||) : le dernier relevé réussi et son heure restent. */
	PGresult *r = st == MH_VIRT_ERROR
			      ? mh_q(db,
				     "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())\n"
				     "ON CONFLICT (key) DO UPDATE SET value = settings.value || EXCLUDED.value, updated_at = now()",
				     2, v, nullptr)
			      : mh_q(db,
				     "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())\n"
				     "ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
				     2, v, nullptr);
	if (!mh_db_ok(r))
		mh_warn("points de montage virtuels : relevé non écrit en base");
	PQclear(r);
	if ((int)st != *last) {
		if (st == MH_VIRT_ERROR)
			mh_warn("points de montage virtuels du caster : %s",
				json_string_value(json_object_get(doc, "error")));
		else
			mh_info("points de montage virtuels du caster : %s",
				st == MH_VIRT_OK ? "relevés" : "non disponibles avec ce caster (404)");
		*last = (int)st;
	}
out:
	if (db)
		mh_db_release(pool, db);
	json_decref(doc);
	mh_buf_free(&txt);
}
