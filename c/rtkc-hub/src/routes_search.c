/*
 * Moteur de recherche du back-office (crates/hub/src/api/search.rs : GET /api/v1/search?q=…) :
 * bases, flux RTCM, alertes, sessions, rapports d'erreur, sourcetable, transformations, PPP et
 * liaisons RTK, sources SSR, appareils et applications de rovers, comptes ; selon les droits.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>

#include "ai_contexte.h"
#include "json.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_search.h"
#include "routes_upd.h"
#include "sql_agent.h"
#include "sql_rust.h"
#include "station.h"
#include "text.h"

#include "mh_common.h"

/* like_pattern : « % », « _ » et « \ » pris littéralement. */
static void like_pattern(const char *s, size_t n, mh_buf *out)
{
	mh_buf_putc(out, '%');
	for (size_t i = 0; i < n; i++) {
		if (s[i] == '%' || s[i] == '_' || s[i] == '\\')
			mh_buf_putc(out, '\\');
		mh_buf_putc(out, s[i]);
	}
	mh_buf_putc(out, '%');
}

/* str::to_lowercase (towlower, locale C.UTF-8). */
void mh_recherche_minuscules(const char *s, size_t n, mh_buf *out)
{
	const unsigned char *p = (const unsigned char *)s;
	for (size_t i = 0; i < n;) {
		unsigned char b = p[i];
		size_t w = b < 0x80 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
		if (w > n - i)
			w = n - i;
		uint32_t cp = b;
		if (w > 1) {
			cp = b & (0xffu >> (w + 1));
			for (size_t j = 1; j < w; j++)
				cp = (cp << 6) | (p[i + j] & 0x3fu);
		}
		uint32_t lo = cp < 0x80 ? ((cp >= 'A' && cp <= 'Z') ? cp + 32 : cp) : (uint32_t)towlower((wint_t)cp);
		if (lo < 0x80) {
			mh_buf_putc(out, (char)lo);
		} else if (lo < 0x800) {
			mh_buf_putc(out, (char)(0xc0 | (lo >> 6)));
			mh_buf_putc(out, (char)(0x80 | (lo & 0x3f)));
		} else if (lo < 0x10000) {
			mh_buf_putc(out, (char)(0xe0 | (lo >> 12)));
			mh_buf_putc(out, (char)(0x80 | ((lo >> 6) & 0x3f)));
			mh_buf_putc(out, (char)(0x80 | (lo & 0x3f)));
		} else {
			mh_buf_putc(out, (char)(0xf0 | (lo >> 18)));
			mh_buf_putc(out, (char)(0x80 | ((lo >> 12) & 0x3f)));
			mh_buf_putc(out, (char)(0x80 | ((lo >> 6) & 0x3f)));
			mh_buf_putc(out, (char)(0x80 | (lo & 0x3f)));
		}
		i += w;
	}
}

static json_t *item(const char *title, const char *subtitle, const char *href)
{
	return json_pack("{s:s, s:s, s:s}", "title", title, "subtitle", subtitle, "href", href);
}

static const char *cell(const PGresult *r, int i, const char *col)
{
	int k = PQfnumber(r, col);
	return k < 0 || PQgetisnull(r, i, k) ? "" : PQgetvalue(r, i, k);
}

static bool isnull(const PGresult *r, int i, const char *col)
{
	int k = PQfnumber(r, col);
	return k < 0 || PQgetisnull(r, i, k);
}

typedef struct {
	json_t *groups;
	size_t total;
	bool fail;
	const char *ia; /* compte IA : la question, en minuscules ; nullptr sinon */
	size_t max;	/* compte IA : résultats par groupe, une fois écarté ce qu'il ne lit pas */
} acc;

bool mh_recherche_visible(const char *texte, const char *q)
{
	size_t n = 0;
	char *p = mh_ai_texte_proteger(texte, strlen(texte), &n, nullptr);
	mh_buf m;
	mh_buf_init(&m, 0);
	if (p)
		mh_recherche_minuscules(p, n, &m);
	mh_buf_puts(&m, "");
	bool vu = p && !mh_buf_failed(&m) && m.data && strstr(m.data, q);
	mh_buf_free(&m);
	free(p);
	return vu;
}

/* Compte IA : ne garde que les résultats dont le texte rendu, une fois protégé, contient encore la
 * question. Un résultat trouvé par une donnée masquée ou non montrée la confirmerait. */
static bool garder_visibles(json_t *items, const char *q)
{
	for (size_t i = json_array_size(items); i-- > 0;) {
		static const char *const CHAMPS[2] = {"title", "subtitle"};
		bool vu = false;
		for (int k = 0; k < 2 && !vu; k++) {
			const char *s = json_string_value(json_object_get(json_array_get(items, i), CHAMPS[k]));
			vu = s && mh_recherche_visible(s, q);
		}
		if (!vu && json_array_remove(items, i) != 0)
			return false;
	}
	return true;
}

static void push(acc *a, const char *key, const char *label, json_t *items)
{
	if (!items) {
		a->fail = true;
		return;
	}
	if (a->ia && !garder_visibles(items, a->ia)) {
		json_decref(items);
		a->fail = true;
		return;
	}
	while (a->ia && json_array_size(items) > a->max)
		if (json_array_remove(items, json_array_size(items) - 1) != 0)
			break;
	if (json_array_size(items) == 0) {
		json_decref(items);
		return;
	}
	a->total += json_array_size(items);
	if (json_array_append_new(a->groups, json_pack("{s:s, s:s, s:o}", "key", key, "label", label, "items", items)) != 0)
		a->fail = true;
}

static bool add(json_t *items, json_t *it)
{
	return it && json_array_append_new(items, it) == 0;
}

/* u16::from_str / i64::from_str (« + » permis, « - » pour i64). */
static bool parse_int(const char *s, size_t n, bool sign, int64_t *out)
{
	size_t i = 0;
	bool neg = false;
	if (n && (s[0] == '+' || (sign && s[0] == '-'))) {
		neg = s[0] == '-';
		i = 1;
	}
	if (i >= n)
		return false;
	int64_t v = 0;
	for (; i < n; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		if (ckd_mul(&v, v, (int64_t)10) || (neg ? ckd_sub(&v, v, (int64_t)(s[i] - '0')) : ckd_add(&v, v, (int64_t)(s[i] - '0'))))
			return false;
	}
	*out = v;
	return true;
}

/* GET /api/v1/search?q=…&limit=… */
void mh_h_search_search(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[2] = {{.name = "q", .type = MH_Q_STR}, {.name = "limit", .type = MH_Q_I64}};
	mh_buf text, pat, pre, b, low, stl;
	mh_buf_init(&text, 0);
	mh_buf_init(&pat, 0);
	mh_buf_init(&pre, 0);
	mh_buf_init(&b, 0);
	mh_buf_init(&low, 0);
	mh_buf_init(&stl, 0);
	acc a = {.groups = json_array()};
	PGresult *r = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_query(c, q, 2) != 0)
		goto done;
	if (!q[0].present) {
		static const char m[] = "Failed to deserialize query string: missing field `q`";
		mh_resp_text(c, 400, "text/plain; charset=utf-8", m, sizeof m - 1);
		goto done;
	}
	size_t st0, tl;
	mh_trim_unicode(q[0].s, q[0].len, &st0, &tl);
	if (mh_utf8_chars(q[0].s + st0, tl) < 2) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "deux caractères au moins", 0);
		goto done;
	}
	/* 80 caractères au plus */
	size_t cut = 0, chars = 0;
	while (cut < tl && chars < 80) {
		unsigned char ch = (unsigned char)q[0].s[st0 + cut];
		cut += ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
		chars++;
	}
	mh_buf_put(&text, q[0].s + st0, cut);
	mh_buf_puts(&text, "");
	like_pattern(text.data, text.len, &pat);
	mh_buf_puts(&pat, "");
	mh_buf_puts(&pre, pat.data + 1); /* trim_start_matches('%') : un seul « % » de tête */
	int64_t lim = q[1].present ? q[1].i : 8;
	lim = lim < 1 ? 1 : lim > 25 ? 25 : lim;
	mh_recherche_minuscules(text.data, text.len, &low);
	mh_buf_puts(&low, "");
	if (mh_buf_failed(&text) || mh_buf_failed(&pat) || mh_buf_failed(&pre) || mh_buf_failed(&low) || !a.groups) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (memchr(text.data, 0, text.len)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "octet nul", 0);
		goto done;
	}
	char ls[32], os[32];
	/* compte IA : la limite s'applique après le tri de ce qu'il peut lire (push), sinon une page courte dirait
	 * que des résultats ont été écartés */
	a.max = (size_t)lim;
	if (u.agent)
		lim = INT32_MAX;
	mh_i64s(lim, ls);
	mh_i64s(u.id, os);
	/* Compte IA : ni sessions ni rapports d'erreur (chercher une adresse ou un appareil les
	 * révélerait), ni alertes écartées, ni résultat dû à une donnée masquée. */
	a.ia = u.agent ? low.data : nullptr;
	bool owner = u.role == MH_ROLE_OWNER, staff = !owner, operator_ = u.role >= MH_ROLE_OPERATOR;
	const char *own = owner ? os : nullptr;
	static const unsigned t4[4] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_INT8, MH_OID_TEXT};
	static const unsigned t3[3] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_INT8};
	static const unsigned t2[2] = {MH_OID_TEXT, MH_OID_INT8};
	const char *v2[2] = {pat.data, ls};

	/* Bases */
	const char *v[4] = {pat.data, ls, own, pre.data};
	r = mh_qt(db, SQL_SEARCH_BASES, 4, v, nullptr, t4);
	if (!mh_db_ok(r))
		goto dberr;
	json_t *items = json_array();
	for (int i = 0; items && i < PQntuples(r); i++) {
		const char *mp = cell(r, i, "mountpoint");
		mh_buf_reset(&b);
		mh_buf_putf(&b, "%s · %s · ", cell(r, i, "state"), cell(r, i, "origin"));
		bool first = true;
		static const char *const PARTS[3] = {"identifier", "network", "country"};
		for (int k = 0; k < 3; k++) {
			const char *pv = cell(r, i, PARTS[k]);
			if (!*pv)
				continue;
			if (!first)
				mh_buf_puts(&b, " · ");
			mh_buf_puts(&b, pv);
			first = false;
		}
		char href[600];
		snprintf(href, sizeof href, "#/bases/%s", mp);
		if (mh_buf_failed(&b) || !add(items, item(mp, b.data ? b.data : "", href))) {
			json_decref(items);
			items = nullptr;
		}
	}
	PQclear(r);
	push(&a, "bases", "Bases", items);

	/* Flux RTCM */
	int64_t mt;
	bool has_mt = parse_int(text.data, text.len, false, &mt) && mt >= 1001 && mt <= 4095;
	char mts[16];
	snprintf(mts, sizeof mts, "%" PRId64, has_mt ? mt : 0);
	const char *vr[4] = {pat.data, ls, own, has_mt ? mts : nullptr};
	r = mh_qt(db, SQL_SEARCH_RTCM, 4, vr, nullptr, t4);
	if (!mh_db_ok(r))
		goto dberr;
	items = json_array();
	for (int i = 0; items && i < PQntuples(r); i++) {
		const char *mp = cell(r, i, "mountpoint");
		json_t *rcv = isnull(r, i, "receiver") ? nullptr : mh_json_parse_serde(cell(r, i, "receiver"), strlen(cell(r, i, "receiver")));
		json_t *suite = isnull(r, i, "suite") ? nullptr : mh_json_parse_serde(cell(r, i, "suite"), strlen(cell(r, i, "suite")));
		mh_buf_reset(&b);
		if (has_mt && suite) {
			json_t *ts = json_object_get(json_object_get(suite, "types"), mts);
			json_t *nn = json_object_get(ts, "n"), *iv = json_object_get(ts, "interval_s");
			uint64_t nv = json_is_integer(nn) && json_integer_value(nn) >= 0 ? (uint64_t)json_integer_value(nn) : 0;
			mh_buf_putf(&b, "émet %s : %" PRIu64 " en 1 min, toutes les ", mts, nv);
			if (json_is_number(iv))
				mh_buf_putf(&b, "%.0f", json_number_value(iv));
			else
				mh_buf_puts(&b, "?");
			mh_buf_puts(&b, " s");
		} else {
			const char *g1 = json_string_value(json_object_get(rcv, "receiver"));
			const char *g2 = json_string_value(json_object_get(rcv, "firmware"));
			const char *g3 = json_string_value(json_object_get(rcv, "antenna"));
			mh_buf_putf(&b, "récepteur %s %s · antenne %s", g1 ? g1 : "", g2 ? g2 : "", g3 ? g3 : "");
		}
		json_decref(rcv);
		json_decref(suite);
		char href[600];
		snprintf(href, sizeof href, "#/bases/%s", mp);
		if (mh_buf_failed(&b) || !add(items, item(mp, b.data ? b.data : "", href))) {
			json_decref(items);
			items = nullptr;
		}
	}
	PQclear(r);
	push(&a, "rtcm", "Flux RTCM", items);

	/* Alertes */
	const char *va[3] = {pat.data, ls, own};
	r = mh_qt(db, SQL_IA_CHERCHER_ALERTES, 3, va, nullptr, t3);
	if (!mh_db_ok(r))
		goto dberr;
	items = json_array();
	for (int i = 0; items && i < PQntuples(r); i++) {
		if (u.agent && mh_ai_alerte_ecartee(cell(r, i, "key"), cell(r, i, "source")))
			continue;
		mh_buf_reset(&b);
		mh_buf_putf(&b, "%s · %s%s", cell(r, i, "level"), cell(r, i, "mountpoint"),
			    !strcmp(cell(r, i, "open"), "t") ? " · ouverte" : " · résolue");
		if (mh_buf_failed(&b) || !add(items, item(cell(r, i, "message"), b.data, "#/alertes"))) {
			json_decref(items);
			items = nullptr;
		}
	}
	PQclear(r);
	push(&a, "alerts", "Alertes", items);

	if (staff && !u.agent) {
		/* Sessions */
		int64_t idx;
		bool has_id = parse_int(text.data, text.len, true, &idx);
		char ids[32];
		mh_i64s(has_id ? idx : 0, ids);
		const char *vs[3] = {pat.data, ls, has_id ? ids : nullptr};
		r = mh_qt(db, SQL_SEARCH_SESSIONS, 3, vs, nullptr, t3);
		if (!mh_db_ok(r))
			goto dberr;
		items = json_array();
		for (int i = 0; items && i < PQntuples(r); i++) {
			const char *id = cell(r, i, "id"), *kind = cell(r, i, "kind");
			bool open = !strcmp(cell(r, i, "open"), "t");
			const char *mp = !isnull(r, i, "virtual_mountpoint") ? cell(r, i, "virtual_mountpoint") : cell(r, i, "mountpoint");
			char title[700], href[64];
			snprintf(title, sizeof title, "session n° %s · %s", id, mp);
			mh_buf_reset(&b);
			mh_buf_putf(&b, "%s · %s · %s", !strcmp(kind, "source") ? "source" : "client", cell(r, i, "user_agent"),
				    open ? "en cours" : "terminée");
			if (!strcmp(kind, "client") && open)
				snprintf(href, sizeof href, "#/rovers/%s", id);
			else
				snprintf(href, sizeof href, "#/sessions");
			if (mh_buf_failed(&b) || !add(items, item(title, b.data, href))) {
				json_decref(items);
				items = nullptr;
			}
		}
		PQclear(r);
		push(&a, "sessions", "Sessions", items);

		/* Rapports d'erreur */
		r = mh_qt(db, SQL_SEARCH_REPORTS, 2, v2, nullptr, t2);
		if (!mh_db_ok(r))
			goto dberr;
		items = json_array();
		for (int i = 0; items && i < PQntuples(r); i++) {
			mh_buf_reset(&b);
			mh_buf_putf(&b, "%s · %s · %s", cell(r, i, "origin"), cell(r, i, "software"), cell(r, i, "code"));
			if (mh_buf_failed(&b) || !add(items, item(cell(r, i, "message"), b.data, "#/rapports"))) {
				json_decref(items);
				items = nullptr;
			}
		}
		PQclear(r);
		push(&a, "reports", "Rapports d'erreur", items);
	}

	if (staff) {
		/* Caster : lignes STR de la sourcetable générée */
		char *src = mh_read_text(c->app->cfg.caster_config_dir, "sourcetable.dat", &tl);
		items = json_array();
		const char *p = src ? src : "";
		size_t n = src ? tl : 0, i = 0;
		while (items && i < n && (int64_t)json_array_size(items) < lim) {
			const char *e = memchr(p + i, '\n', n - i);
			size_t ll = e ? (size_t)(e - (p + i)) : n - i;
			const char *line = p + i;
			i += ll + (e ? 1 : 0);
			if (ll && line[ll - 1] == '\r')
				ll--;
			/* parse_str_line : trim puis split(';'), « STR », 12 champs au moins */
			size_t ta, tln;
			mh_trim_unicode(line, ll, &ta, &tln);
			const char *f[20];
			size_t fl[20], nf = 0, total_fields = 1;
			const char *fs = line + ta;
			for (size_t k = 0; k <= tln; k++)
				if (k == tln || line[ta + k] == ';') {
					if (nf < 20) {
						f[nf] = fs;
						fl[nf] = (size_t)(line + ta + k - fs);
						nf++;
					}
					if (k < tln)
						total_fields++;
					fs = line + ta + k + 1;
				}
			if (nf < 8 || fl[0] != 3 || memcmp(f[0], "STR", 3) != 0 || total_fields < 12)
				continue;
			bool hit = false;
			static const int FIELDS[5] = {1, 2, 3, 4, 7};
			for (int k = 0; k < 5 && !hit; k++) {
				mh_buf_reset(&stl);
				mh_recherche_minuscules(f[FIELDS[k]], fl[FIELDS[k]], &stl);
				mh_buf_puts(&stl, "");
				hit = !mh_buf_failed(&stl) && strstr(stl.data, low.data) != nullptr;
			}
			if (!hit)
				continue;
			mh_buf_reset(&b);
			mh_buf_puts(&b, "sourcetable · ");
			mh_buf_put(&b, f[2], fl[2]);
			mh_buf_puts(&b, " · ");
			mh_buf_put(&b, f[3], fl[3]);
			mh_buf_puts(&b, " · ");
			mh_buf_put(&b, f[4], fl[4]);
			char *mp = strndup(f[1], fl[1]);
			if (!mp || mh_buf_failed(&b) || !add(items, item(mp, b.data, "#/caster"))) {
				json_decref(items);
				items = nullptr;
			}
			free(mp);
		}
		free(src);
		push(&a, "caster", "Caster (sourcetable)", items);

		/* Transformations */
		r = mh_qt(db, SQL_SEARCH_RELAYS, 2, v2, nullptr, t2);
		if (!mh_db_ok(r))
			goto dberr;
		items = json_array();
		for (int k = 0; items && k < PQntuples(r); k++) {
			mh_buf_reset(&b);
			mh_buf_putf(&b, "%s → %s · %s", cell(r, k, "source_mount"), cell(r, k, "target_mount"), cell(r, k, "status"));
			if (mh_buf_failed(&b) || !add(items, item(cell(r, k, "name"), b.data, "#/relais"))) {
				json_decref(items);
				items = nullptr;
			}
		}
		PQclear(r);
		push(&a, "relays", "Transformations", items);

		/* Moteur : PPP et liaisons RTK */
		r = mh_qt(db, SQL_SEARCH_ENGINE, 2, v2, nullptr, t2);
		if (!mh_db_ok(r))
			goto dberr;
		items = json_array();
		for (int k = 0; items && k < PQntuples(r); k++) {
			const char *kind = PQgetvalue(r, k, 0), *mp = PQgetvalue(r, k, 1);
			char title[700], href[600];
			if (!PQgetisnull(r, k, 2))
				snprintf(title, sizeof title, "%s %s ← %s", kind, mp, PQgetvalue(r, k, 2));
			else
				snprintf(title, sizeof title, "%s %s", kind, mp);
			mh_buf_reset(&b);
			mh_buf_putf(&b, "%s %s", PQgetvalue(r, k, 3), PQgetisnull(r, k, 4) ? "" : PQgetvalue(r, k, 4));
			snprintf(href, sizeof href, "#/bases/%s", mp);
			if (mh_buf_failed(&b) || !add(items, item(title, b.data, href))) {
				json_decref(items);
				items = nullptr;
			}
		}
		PQclear(r);
		push(&a, "engine", "Calculs GNSS (PPP, RTK)", items);

		/* Sources SSR */
		r = mh_qt(db, SQL_SEARCH_SSR, 2, v2, nullptr, t2);
		if (!mh_db_ok(r))
			goto dberr;
		items = json_array();
		for (int k = 0; items && k < PQntuples(r); k++) {
			mh_buf_reset(&b);
			mh_buf_putf(&b, "%s · %s%s / %s", cell(r, k, "kind"),
				    isnull(r, k, "host") ? "caster local" : cell(r, k, "host"),
				    !strcmp(cell(r, k, "tls"), "t") ? " (TLS)" : "", cell(r, k, "mountpoint"));
			if (mh_buf_failed(&b) || !add(items, item(cell(r, k, "name"), b.data, "#/moteur"))) {
				json_decref(items);
				items = nullptr;
			}
		}
		PQclear(r);
		push(&a, "ssr", "Sources SSR", items);
	}

	if (operator_) {
		for (int pass = 0; pass < 2; pass++) {
			r = pass == 0 ? mh_qt(db, SQL_SEARCH_DEVICES, 2, v2, nullptr, t2) : mh_qt(db, SQL_SEARCH_APPS, 2, v2, nullptr, t2);
			if (!mh_db_ok(r))
				goto dberr;
			items = json_array();
			for (int k = 0; items && k < PQntuples(r); k++) {
				mh_buf_reset(&b);
				mh_buf_putf(&b, "%s%s", cell(r, k, "id"),
					    !strcmp(cell(r, k, "revoked"), "t") ? (pass == 0 ? " · révoqué" : " · révoquée") : "");
				if (mh_buf_failed(&b) || !add(items, item(cell(r, k, "name"), b.data, "#/rovers/appareils"))) {
					json_decref(items);
					items = nullptr;
				}
			}
			PQclear(r);
			if (pass == 0)
				push(&a, "devices", "Appareils de rovers", items);
			else
				push(&a, "apps", "Applications de flotte", items);
		}
	}

	if (u.role == MH_ROLE_ADMIN) {
		r = mh_qt(db, SQL_SEARCH_ACCOUNTS, 2, v2, nullptr, t2);
		if (!mh_db_ok(r))
			goto dberr;
		items = json_array();
		for (int k = 0; items && k < PQntuples(r); k++) {
			mh_buf_reset(&b);
			mh_buf_putf(&b, "%s%s", cell(r, k, "role"), !strcmp(cell(r, k, "disabled"), "t") ? " · désactivé" : "");
			if (mh_buf_failed(&b) || !add(items, item(cell(r, k, "username"), b.data, "#/comptes"))) {
				json_decref(items);
				items = nullptr;
			}
		}
		PQclear(r);
		push(&a, "accounts", "Comptes", items);
	}
	if (a.fail) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:s, s:I, s:O}", "q", text.data, "total", (json_int_t)a.total, "groups", a.groups));
	goto done;
dberr:
	mh_db_error(c, r);
	PQclear(r);
done:
	mh_user_free(&u);
out:
	json_decref(a.groups);
	mh_qfields_free(q, 2);
	mh_buf_free(&text);
	mh_buf_free(&pat);
	mh_buf_free(&pre);
	mh_buf_free(&b);
	mh_buf_free(&low);
	mh_buf_free(&stl);
	mh_db_release(c->app->db, db);
}
