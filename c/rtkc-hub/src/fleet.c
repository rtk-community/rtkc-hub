/*
 * Agent réseau du hub : crates/hub/src/fleet.rs (voir fleet.h).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fleet.h"
#include "json.h"
#include "log.h"

#include "mh_common.h"

#define SRC_HUB 1u
#define SRC_STATIONS 2u

typedef struct {
	char *s;
	size_t n;
} str_t;

typedef struct {
	str_t *v;
	size_t n, cap;
	bool failed;
} strset;

static int str_cmp(const char *a, size_t an, const char *b, size_t bn)
{
	int c = memcmp(a, b, an < bn ? an : bn);
	if (c)
		return c;
	return an < bn ? -1 : an > bn ? 1 : 0;
}

/* Ensemble trié (BTreeSet<String>) : insertion à sa place, doublon ignoré. */
static void set_add(strset *s, const char *p, size_t n)
{
	size_t lo = 0, hi = s->n;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		int c = str_cmp(s->v[mid].s, s->v[mid].n, p, n);
		if (c == 0)
			return;
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (s->n == s->cap) {
		size_t cap = s->cap ? s->cap * 2 : 8;
		str_t *v = realloc(s->v, cap * sizeof *v);
		if (!v) {
			s->failed = true;
			return;
		}
		s->v = v;
		s->cap = cap;
	}
	char *c = malloc(n + 1);
	if (!c) {
		s->failed = true;
		return;
	}
	memcpy(c, p, n);
	c[n] = 0;
	memmove(s->v + lo + 1, s->v + lo, (s->n - lo) * sizeof *s->v);
	s->v[lo] = (str_t){c, n};
	s->n++;
}

static void set_free(strset *s)
{
	for (size_t i = 0; i < s->n; i++)
		free(s->v[i].s);
	free(s->v);
	*s = (strset){0};
}

typedef struct {
	str_t family;
	strset mps;
	unsigned srcs;
} fam_e;

typedef struct {
	fam_e *v;
	size_t n, cap;
	bool failed;
} fam_map;

/* BTreeMap<String, …>::entry : rang de la famille (créée à sa place), ou SIZE_MAX. */
static size_t fam_at(fam_map *m, const char *p, size_t n)
{
	size_t lo = 0, hi = m->n;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		int c = str_cmp(m->v[mid].family.s, m->v[mid].family.n, p, n);
		if (c == 0)
			return mid;
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (m->n == m->cap) {
		size_t cap = m->cap ? m->cap * 2 : 8;
		fam_e *v = realloc(m->v, cap * sizeof *v);
		if (!v) {
			m->failed = true;
			return SIZE_MAX;
		}
		m->v = v;
		m->cap = cap;
	}
	char *c = malloc(n + 1);
	if (!c) {
		m->failed = true;
		return SIZE_MAX;
	}
	memcpy(c, p, n);
	c[n] = 0;
	memmove(m->v + lo + 1, m->v + lo, (m->n - lo) * sizeof *m->v);
	m->v[lo] = (fam_e){.family = {c, n}};
	m->n++;
	return lo;
}

static void fam_add(fam_map *m, const char *f, size_t fl, const char *mp, unsigned src)
{
	size_t i = fam_at(m, f, fl);
	if (i == SIZE_MAX)
		return;
	set_add(&m->v[i].mps, mp, strlen(mp));
	if (m->v[i].mps.failed)
		m->failed = true;
	m->v[i].srcs |= src;
}

static void fam_free(fam_map *m)
{
	for (size_t i = 0; i < m->n; i++) {
		free(m->v[i].family.s);
		set_free(&m->v[i].mps);
	}
	free(m->v);
}

/* fleet::verdict_family */
const char *mh_fleet_verdict_family(const char *v)
{
	if (!strcmp(v, "moved"))
		return "position";
	if (!strcmp(v, "network"))
		return "flux.latency";
	if (!strcmp(v, "equipment"))
		return "materiel.equipment";
	if (!strcmp(v, "silent"))
		return "hub.silent";
	return nullptr;
}

static bool eq(const char *s, size_t n, const char *lit)
{
	return n == strlen(lit) && !memcmp(s, lit, n);
}

/* fleet::sys_name */
static void sys_name(const char *s, size_t n, mh_buf *out)
{
	static const char *const T[][2] = {{"G", "GPS"},	 {"R", "GLONASS"}, {"E", "Galileo"}, {"C", "BeiDou"},
					   {"J", "QZSS"},	 {"S", "SBAS"},	   {"I", "NavIC"}};
	for (size_t i = 0; i < sizeof T / sizeof T[0]; i++)
		if (eq(s, n, T[i][0])) {
			mh_buf_puts(out, T[i][1]);
			return;
		}
	mh_buf_put(out, s, n);
}

/* fleet::describe sur un texte (ptr, longueur) : libellé dans `label`. */
static void describe_n(const char *f, size_t n, mh_buf *label, const char **cause, const char **level)
{
	const char *colon = memchr(f, ':', n);
	size_t hn = colon ? (size_t)(colon - f) : n;
	const char *arg = colon ? colon + 1 : nullptr;
	size_t an = colon ? n - hn - 1 : 0;
	static const struct {
		const char *head, *label, *cause, *level;
	} T[] = {
		{"signal.cn0", "C/N0 en baisse", "ionosphère (scintillation), météo spatiale, ou neige et pluie verglaçante sur une région", "info"},
		{"signal.sats", "moins de satellites que d'habitude", "constellation réduite (satellites en maintenance), ionosphère, ou corrections de flux retirées", "info"},
		{"signal.sys", nullptr, "constellation indisponible ou en maintenance (avis NANU, NAGU, CSNO), ou mise à jour commune de firmware", "warning"},
		{"signal.band", nullptr, "brouillage régional ou signal retiré par la constellation", "warning"},
		{"flux.caster", "caster injoignable", "caster central ou son accès réseau en panne", "critical"},
		{"flux.caster_refused", "refus du caster", "comptes ou points de montage du caster central modifiés", "critical"},
		{"flux.internet", "accès internet coupé", "panne d'un fournisseur d'accès commun ou du réseau électrique local", "warning"},
		{"flux.receiver", "récepteurs muets ou qui décrochent", "mise à jour commune (firmware, système) ou panne électrique", "warning"},
		{"flux.latency", "latence ou réseau dégradé", "réseau entre les bases et le hub (fournisseur, tunnel, serveur du hub)", "warning"},
		{"materiel.power", "alimentation", "réseau électrique local (micro-coupures)", "warning"},
		{"materiel.temp", "chaleur", "épisode de forte chaleur", "info"},
		{"materiel.equipment", "équipement (QC)", "cause commune côté flux : décodage du hub, corrections ou caster", "warning"},
		{"position", "antennes déplacées", "corrections PPP/SSR fausses, référence du réseau ou repère changé : ce ne sont pas les antennes", "critical"},
		{"hub.silent", "bases muettes", "côté hub ou caster (service arrêté, pare-feu, certificat) : les stations ne sont pas en cause", "critical"},
	};
	for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
		if (!eq(f, hn, T[i].head))
			continue;
		*cause = T[i].cause;
		*level = T[i].level;
		if (T[i].label)
			mh_buf_puts(label, T[i].label);
		else if (!strcmp(T[i].head, "signal.sys")) {
			if (arg)
				sys_name(arg, an, label);
			else
				mh_buf_puts(label, "?");
			mh_buf_puts(label, " absent");
		} else {
			mh_buf_puts(label, "bande ");
			if (arg)
				mh_buf_put(label, arg, an);
			else
				mh_buf_puts(label, "?");
			mh_buf_puts(label, " affaiblie");
		}
		return;
	}
	mh_buf_put(label, f, hn);
	*cause = "cause commune à plusieurs bases";
	*level = "info";
}

char *mh_fleet_describe(const char *family, const char **cause, const char **level)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	describe_n(family, strlen(family), &b, cause, level);
	mh_buf_putc(&b, 0);
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	return mh_buf_steal(&b, nullptr);
}

/* Value::as_f64 */
static bool as_f64(const json_t *o, const char *k, double *out)
{
	if (!o || !json_is_object(o))
		return false;
	const json_t *v = json_object_get(o, k);
	if (!v || !json_is_number(v))
		return false;
	*out = json_number_value(v);
	return true;
}

static bool is_common(size_t count, size_t total)
{
	return count >= 2 && total >= 2 && (double)count >= MH_FLEET_COMMON_RATIO * (double)total;
}

typedef struct {
	json_t *ev;
	size_t count;
	const char *family;
	size_t fl;
} ev_sort;

static int ev_cmp(const void *a, const void *b)
{
	const ev_sort *x = a, *y = b;
	if (x->count != y->count)
		return x->count > y->count ? -1 : 1;
	return str_cmp(x->family, x->fl, y->family, y->fl);
}

int mh_fleet_correlate(const mh_fleet_watch *w, size_t nw, const mh_fleet_station *s, size_t ns,
		       json_t **events_out, json_t **stations_out)
{
	int rc = -1;
	fam_map fam = {0};
	strset watched = {0}, reporting = {0}, base = {0};
	json_t *per = json_array(), *events = json_array();
	ev_sort *sorted = nullptr;
	size_t ne = 0, taken = 0;
	if (!per || !events)
		goto out;
	for (size_t i = 0; i < nw; i++)
		set_add(&watched, w[i].mountpoint, strlen(w[i].mountpoint));
	for (size_t i = 0; i < ns; i++)
		set_add(&reporting, s[i].mountpoint, strlen(s[i].mountpoint));
	for (size_t i = 0; i < nw; i++) {
		const char *f = mh_fleet_verdict_family(w[i].verdict);
		if (f)
			fam_add(&fam, f, strlen(f), w[i].mountpoint, SRC_HUB);
		double sv, s24;
		if (as_f64(w[i].evidence, "sats", &sv) && as_f64(w[i].evidence, "sats_24h", &s24) && s24 >= 8.0 &&
		    sv < 0.7 * s24)
			fam_add(&fam, "signal.sats", strlen("signal.sats"), w[i].mountpoint, SRC_HUB);
	}
	for (size_t i = 0; i < ns; i++) {
		const json_t *a = s[i].agents && json_is_object(s[i].agents) ? s[i].agents : nullptr;
		const json_t *dg = a ? json_object_get(a, "diagnoses") : nullptr;
		json_t *diags = dg && json_is_array(dg) ? json_deep_copy(dg) : json_array();
		if (!diags)
			goto out;
		size_t k;
		json_t *d;
		json_array_foreach(diags, k, d)
		{
			const json_t *f = json_is_object(d) ? json_object_get(d, "family") : nullptr;
			if (!f || !json_is_string(f))
				continue;
			size_t fl = json_string_length(f);
			if (fl == 0 || fl > 64)
				continue;
			fam_add(&fam, json_string_value(f), fl, s[i].mountpoint, SRC_STATIONS);
		}
		double lr;
		bool has_lr = as_f64(a, "learning_ratio", &lr);
		json_t *o = json_pack("{s:s, s:o, s:o, s:o}", "mountpoint", s[i].mountpoint, "at_utc",
				      s[i].at_utc ? json_string(s[i].at_utc) : json_null(), "diagnoses", diags,
				      "learning_ratio", has_lr ? json_real(lr) : json_null());
		if (!o || json_array_append_new(per, o) != 0)
			goto out;
	}
	if (fam.failed || watched.failed || reporting.failed)
		goto out;
	sorted = calloc(fam.n ? fam.n : 1, sizeof *sorted);
	if (!sorted)
		goto out;
	for (size_t i = 0; i < fam.n; i++) {
		fam_e *e = &fam.v[i];
		set_free(&base);
		if (e->srcs & SRC_HUB)
			for (size_t j = 0; j < watched.n; j++)
				set_add(&base, watched.v[j].s, watched.v[j].n);
		if (e->srcs & SRC_STATIONS)
			for (size_t j = 0; j < reporting.n; j++)
				set_add(&base, reporting.v[j].s, reporting.v[j].n);
		if (base.failed)
			goto out;
		if (!is_common(e->mps.n, base.n))
			continue;
		const char *cause, *level;
		mh_buf label;
		mh_buf_init(&label, 0);
		describe_n(e->family.s, e->family.n, &label, &cause, &level);
		json_t *mps = json_array(), *srcs = json_array();
		bool bad = !mps || !srcs;
		for (size_t j = 0; !bad && j < e->mps.n; j++)
			bad = json_array_append_new(mps, json_stringn(e->mps.v[j].s, e->mps.v[j].n)) != 0;
		if (!bad && (e->srcs & SRC_HUB))
			bad = json_array_append_new(srcs, json_string("hub")) != 0;
		if (!bad && (e->srcs & SRC_STATIONS))
			bad = json_array_append_new(srcs, json_string("stations")) != 0;
		json_t *ev = nullptr;
		if (bad || mh_buf_failed(&label)) {
			json_decref(mps);
			json_decref(srcs);
		} else {
			/* json_pack prend « o » même en cas d'échec (jansson 2.14) */
			ev = json_pack("{s:s%, s:s%, s:s, s:s, s:I, s:I, s:o, s:o}", "family", e->family.s, e->family.n,
				       "label", label.data ? label.data : "", label.len, "cause", cause, "level", level,
				       "count", (json_int_t)e->mps.n, "total", (json_int_t)base.n, "mountpoints", mps,
				       "sources", srcs);
		}
		mh_buf_free(&label);
		if (!ev)
			goto out;
		sorted[ne++] = (ev_sort){ev, e->mps.n, e->family.s, e->family.n};
	}
	qsort(sorted, ne, sizeof *sorted, ev_cmp);
	for (; taken < ne; taken++)
		if (json_array_append_new(events, sorted[taken].ev) != 0) {
			taken++;
			goto out;
		}
	*events_out = events;
	*stations_out = per;
	events = per = nullptr;
	rc = 0;
out:
	for (size_t i = taken; i < ne; i++)
		json_decref(sorted[i].ev);
	free(sorted);
	json_decref(events);
	json_decref(per);
	fam_free(&fam);
	set_free(&watched);
	set_free(&reporting);
	set_free(&base);
	return rc;
}

void mh_common_mode_free(mh_common_mode *c)
{
	for (int i = 0; i < 4; i++) {
		free(c->note[i]);
		c->note[i] = nullptr;
	}
}

static const char *const VERDICTS[4] = {"moved", "network", "equipment", "silent"};

const char *mh_common_note(const mh_common_mode *c, const char *verdict)
{
	for (int i = 0; i < 4; i++)
		if (!strcmp(VERDICTS[i], verdict))
			return c->note[i];
	return nullptr;
}

json_t *mh_fleet_station_context(const json_t *fleet, const char *mp)
{
	json_t *evs = json_array();
	if (!evs)
		return nullptr;
	size_t i;
	const json_t *e;
	json_array_foreach(json_object_get(fleet, "events"), i, e)
	{
		bool you = false;
		size_t j;
		const json_t *m;
		json_array_foreach(json_object_get(e, "mountpoints"), j, m)
		{
			if (json_is_string(m) && !strcmp(json_string_value(m), mp))
				you = true;
		}
		json_t *o = json_pack("{s:O, s:O, s:O, s:O, s:O, s:O, s:O, s:b}", "family", json_object_get(e, "family"),
				      "label", json_object_get(e, "label"), "cause", json_object_get(e, "cause"), "level",
				      json_object_get(e, "level"), "count", json_object_get(e, "count"), "total",
				      json_object_get(e, "total"), "sources", json_object_get(e, "sources"),
				      "includes_you", you);
		if (!o || json_array_append_new(evs, o) != 0) {
			json_decref(evs);
			return nullptr;
		}
	}
	return json_pack("{s:O, s:O, s:o}", "reporting", json_object_get(fleet, "reporting"), "watched",
			 json_object_get(fleet, "watched"), "events", evs);
}
