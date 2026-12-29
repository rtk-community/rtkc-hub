/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Rovers de contrôle et sondes VBS : voir service_probe.h (crates/hub/src/service_probe.rs). */
#include "service_probe.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <jansson.h>

#include "json.h"
#include "ntrip.h"
#include "rovers_comptes.h"
#include "text.h"

#include "gnss_codec/gc_classify.h"
#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_msm.h"
#include "gnss_codec/gc_nmea.h"

/* ------------------------------------------------------------------ réglages */

void mh_probe_settings_default(mh_probe_settings *s)
{
	*s = (mh_probe_settings){.connect_timeout_ms = 10000,
				 .measure_ms = 20000,
				 .enough_epochs = 10,
				 .first_frame_warn_ms = 5000,
				 .latency_warn_ms = 2000.0,
				 .min_sats = 8,
				 .crc_ratio_warn = 0.01,
				 .raise_after = 3,
				 .resolve_after = 2,
				 .tls = MH_PROBE_TLS_AUTO};
}

void mh_probe_settings_free(mh_probe_settings *s)
{
	free(s->user);
	free(s->password);
	s->user = s->password = nullptr;
}

/* get(k).filter(|v| !v.trim().is_empty()) */
static const char *pvar(mh_probe_lookup get, void *ctx, const char *k)
{
	const char *v = get(ctx, k);
	if (!v)
		return nullptr;
	size_t st, len;
	mh_trim_unicode(v, strlen(v), &st, &len);
	return len ? v : nullptr;
}

/* v.trim().parse::<u64>() : vrai et la valeur, faux si illisible (dépassement compris). */
static bool parse_u64(const char *v, uint64_t *out)
{
	size_t st, len;
	mh_trim_unicode(v, strlen(v), &st, &len);
	const char *p = v + st, *e = p + len;
	if (p < e && *p == '+')
		p++;
	if (p == e)
		return false;
	uint64_t n = 0;
	for (; p < e; p++) {
		if (*p < '0' || *p > '9')
			return false;
		if (n > (UINT64_MAX - (uint64_t)(*p - '0')) / 10)
			return false;
		n = n * 10 + (uint64_t)(*p - '0');
	}
	*out = n;
	return true;
}

static int num(mh_probe_lookup get, void *ctx, const char *k, uint64_t def, uint64_t mn, uint64_t mx, uint64_t *out,
	       char *err, size_t el)
{
	const char *v = pvar(get, ctx, k);
	if (!v) {
		*out = def;
		return 0;
	}
	uint64_t n;
	if (!parse_u64(v, &n)) {
		snprintf(err, el, "%s : « %s » n'est pas un nombre entier", k, v);
		return -1;
	}
	*out = n < mn ? mn : n > mx ? mx : n;
	return 0;
}

int mh_probe_settings_from_lookup(mh_probe_settings *s, mh_probe_lookup get, void *ctx, char *err, size_t el)
{
	mh_probe_settings d;
	mh_probe_settings_default(&d);
	*s = d;
	/* TLS d'abord (évalué avant la construction du résultat) */
	const char *t = pvar(get, ctx, "SERVICE_PROBE_TLS");
	size_t st = 0, len = 4;
	if (!t)
		t = "auto";
	else
		mh_trim_unicode(t, strlen(t), &st, &len);
	char *lo = malloc(len + 1);
	if (!lo) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	for (size_t i = 0; i < len; i++) {
		char ch = t[st + i];
		lo[i] = (ch >= 'A' && ch <= 'Z') ? (char)(ch - 'A' + 'a') : ch; /* to_ascii_lowercase */
	}
	lo[len] = 0;
	if (!strcmp(lo, "auto"))
		s->tls = MH_PROBE_TLS_AUTO;
	else if (!strcmp(lo, "on") || !strcmp(lo, "1") || !strcmp(lo, "yes") || !strcmp(lo, "true"))
		s->tls = MH_PROBE_TLS_ON;
	else if (!strcmp(lo, "off") || !strcmp(lo, "0") || !strcmp(lo, "no") || !strcmp(lo, "false"))
		s->tls = MH_PROBE_TLS_OFF;
	else {
		snprintf(err, el, "SERVICE_PROBE_TLS : « %s » inconnu (auto, on ou off)", lo);
		free(lo);
		return -1;
	}
	free(lo);
	uint64_t v;
	if (num(get, ctx, "SERVICE_PROBE_CONNECT_TIMEOUT_S", 10, 1, 25, &v, err, el))
		return -1;
	s->connect_timeout_ms = (int64_t)v * 1000;
	if (num(get, ctx, "SERVICE_PROBE_MEASURE_S", 20, 2, 120, &v, err, el))
		return -1;
	s->measure_ms = (int64_t)v * 1000;
	if (num(get, ctx, "SERVICE_PROBE_EPOCHS", d.enough_epochs, 1, 10000, &v, err, el))
		return -1;
	s->enough_epochs = (uint32_t)v;
	if (num(get, ctx, "SERVICE_PROBE_FIRST_FRAME_MS", d.first_frame_warn_ms, 100, 120000, &v, err, el))
		return -1;
	s->first_frame_warn_ms = (uint32_t)v;
	if (num(get, ctx, "SERVICE_PROBE_LATENCY_MS", 2000, 100, 600000, &v, err, el))
		return -1;
	s->latency_warn_ms = (double)v;
	if (num(get, ctx, "SERVICE_PROBE_MIN_SATS", d.min_sats, 0, 200, &v, err, el))
		return -1;
	s->min_sats = (uint32_t)v;
	if (num(get, ctx, "SERVICE_PROBE_RAISE_AFTER", d.raise_after, 1, 100, &v, err, el))
		return -1;
	s->raise_after = (uint32_t)v;
	if (num(get, ctx, "SERVICE_PROBE_RESOLVE_AFTER", d.resolve_after, 1, 100, &v, err, el))
		return -1;
	s->resolve_after = (uint32_t)v;
	const char *u = pvar(get, ctx, "SERVICE_PROBE_USER"), *p = pvar(get, ctx, "SERVICE_PROBE_PASSWORD");
	s->user = u ? strdup(u) : nullptr;
	s->password = p ? strdup(p) : nullptr;
	if ((u && !s->user) || (p && !s->password)) {
		mh_probe_settings_free(s);
		snprintf(err, el, "mémoire");
		return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------ chemin */

static char *trimmed_dup(const char *s, size_t n)
{
	size_t st, len;
	mh_trim_unicode(s, n, &st, &len);
	if (!len)
		return nullptr;
	char *r = malloc(len + 1);
	if (r) {
		memcpy(r, s + st, len);
		r[len] = 0;
	}
	return r;
}

char *mh_probe_public_host(const mh_config *cfg)
{
	if (cfg->public_caster_host)
		return trimmed_dup(cfg->public_caster_host, strlen(cfg->public_caster_host));
	const char *u = cfg->public_url;
	if (!u)
		return nullptr;
	/* split("://").nth(1) */
	const char *a = strstr(u, "://");
	if (!a)
		return nullptr;
	const char *rest = a + 3, *b = strstr(rest, "://");
	size_t rn = b ? (size_t)(b - rest) : strlen(rest);
	const char *h;
	size_t hn;
	if (rn > 0 && rest[0] == '[') { /* hôte IPv6 entre crochets */
		h = rest + 1;
		const char *c = memchr(h, ']', rn - 1);
		hn = c ? (size_t)(c - h) : rn - 1;
	} else {
		h = rest;
		hn = 0;
		while (hn < rn && h[hn] != '/' && h[hn] != ':')
			hn++;
	}
	return trimmed_dup(h, hn);
}

int mh_probe_route_make(const mh_config *cfg, bool via_public, const mh_probe_settings *s, mh_probe_route *r)
{
	*r = (mh_probe_route){0};
	char *pub = via_public ? mh_probe_public_host(cfg) : nullptr;
	if (pub) {
		uint16_t port = cfg->has_public_caster_port ? cfg->public_caster_port : cfg->caster_port;
		r->host = pub;
		r->port = port;
		r->tls = s->tls == MH_PROBE_TLS_ON ? true : s->tls == MH_PROBE_TLS_OFF ? false : port == 443;
		r->public_ = true;
	} else {
		r->host = strdup(cfg->caster_host ? cfg->caster_host : "");
		r->port = cfg->caster_port;
		if (!r->host)
			return -1;
	}
	/* Identifiants réglés, sinon, vers le caster local seulement (jamais par le chemin public), le
	 * compte de service : il ouvre aussi les bases réservées aux comptes. */
	const char *u = s->user, *pw = s->password;
	if (!pw && !r->public_ && cfg->ntrip_service_password) {
		u = MH_RC_SERVICE;
		pw = cfg->ntrip_service_password;
	}
	if (pw) {
		r->user = strdup(u ? u : "");
		r->password = strdup(pw);
		if (!r->user || !r->password) {
			mh_probe_route_free(r);
			return -1;
		}
	}
	return 0;
}

void mh_probe_route_free(mh_probe_route *r)
{
	free(r->host);
	free(r->user);
	free(r->password);
	*r = (mh_probe_route){0};
}

void mh_probe_route_label(const mh_probe_route *r, mh_buf *out)
{
	mh_buf_putf(out, "%s:%u%s", r->host, r->port, r->tls ? " (TLS)" : "");
}

int mh_probe_gga(double lat, double lon, double alt, int64_t now_s, char *out, size_t cap)
{
	int64_t sod = now_s % 86400;
	if (sod < 0)
		sod += 86400;
	gc_gga_fields g = {.lat = lat,
			   .lon = lon,
			   .alt_m = alt,
			   .utc_h = (uint32_t)(sod / 3600),
			   .utc_m = (uint32_t)(sod % 3600 / 60),
			   .utc_s = (double)(sod % 60),
			   .quality = 1,
			   .nsats = 12,
			   .hdop = 1.0};
	size_t n = 0;
	return gc_build_gga_full(&g, out, cap, &n) == GC_OK ? 0 : -1;
}

/* ------------------------------------------------------------------ mesure */

void mh_probe_measurement_failed(mh_probe_measurement *m, const char *error)
{
	*m = (mh_probe_measurement){0};
	m->error = strdup(error);
}

void mh_probe_measurement_free(mh_probe_measurement *m)
{
	free(m->error);
	m->error = nullptr;
}

uint32_t mh_probe_total_sats(const mh_probe_measurement *m)
{
	uint32_t t = 0;
	for (size_t i = 0; i < m->nsats; i++)
		t += m->sats[i].n;
	return t;
}

static void put_json_str(mh_buf *out, const char *s)
{
	json_t *j = json_string(s);
	if (!j || mh_json_dump(j, out) != 0)
		out->failed = true;
	json_decref(j);
}

void mh_probe_measurement_json(const mh_probe_measurement *m, mh_buf *out)
{
	mh_buf_puts(out, "{\"connect_ms\":");
	if (m->has_connect)
		mh_buf_putf(out, "%u", m->connect_ms);
	else
		mh_buf_puts(out, "null");
	mh_buf_puts(out, ",\"first_frame_ms\":");
	if (m->has_first_frame)
		mh_buf_putf(out, "%u", m->first_frame_ms);
	else
		mh_buf_puts(out, "null");
	mh_buf_putf(out, ",\"frames\":%u,\"bytes\":%llu,\"crc_errors\":%u,\"epochs\":%u,\"latency_ms_avg\":", m->frames,
		    (unsigned long long)m->bytes, m->crc_errors, m->epochs);
	if (m->has_latency)
		mh_json_put_f64(m->latency_ms_avg, out);
	else
		mh_buf_puts(out, "null");
	mh_buf_puts(out, ",\"latency_ms_max\":");
	if (m->has_latency)
		mh_json_put_f64(m->latency_ms_max, out);
	else
		mh_buf_puts(out, "null");
	mh_buf_puts(out, ",\"sats\":{");
	for (size_t i = 0; i < m->nsats; i++) {
		if (i)
			mh_buf_putc(out, ',');
		put_json_str(out, m->sats[i].code);
		mh_buf_putf(out, ":%u", m->sats[i].n);
	}
	mh_buf_putf(out, "},\"has_1005\":%s,\"station_id\":", m->has_1005 ? "true" : "false");
	if (m->has_station_id)
		mh_buf_putf(out, "%d", m->station_id);
	else
		mh_buf_puts(out, "null");
	mh_buf_puts(out, ",\"position\":");
	if (m->has_position) {
		for (int i = 0; i < 3; i++) {
			mh_buf_putc(out, i ? ',' : '[');
			mh_json_put_f64(m->position[i], out);
		}
		mh_buf_putc(out, ']');
	} else
		mh_buf_puts(out, "null");
	mh_buf_putf(out, ",\"duration_ms\":%u,\"error\":", m->duration_ms);
	if (m->error)
		put_json_str(out, m->error);
	else
		mh_buf_puts(out, "null");
	mh_buf_putc(out, '}');
}

void mh_probe_collector_init(mh_probe_collector *c, const char *mountpoint)
{
	memset(c, 0, sizeof *c);
	mh_qc_init(&c->an, mountpoint, nullptr);
}

void mh_probe_collector_free(mh_probe_collector *c)
{
	mh_qc_free(&c->an);
	for (size_t i = 0; i < 8; i++)
		free(c->epochs[i].t);
	memset(c->epochs, 0, sizeof c->epochs);
}

/* BTreeSet<i64>::insert : tableau trié, sans doublon. */
static void set_insert(mh_probe_collector *c, mh_probe_epochs *e, int64_t k)
{
	size_t lo = 0, hi = e->n;
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		if (e->t[mid] < k)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo < e->n && e->t[lo] == k)
		return;
	if (e->n == e->cap) {
		size_t nc = e->cap ? e->cap * 2 : 64;
		int64_t *q = realloc(e->t, nc * sizeof *q);
		if (!q) {
			c->oom = true;
			return;
		}
		e->t = q;
		e->cap = nc;
	}
	memmove(e->t + lo + 1, e->t + lo, (e->n - lo) * sizeof *e->t);
	e->t[lo] = k;
	e->n++;
}

/* Le dernier 1005 ne vient pas de la station des MSM. Une source virtuelle (NEAR) peut changer de base
 * pendant la mesure : le 1005 de la base quittée reste alors le dernier reçu, en attendant le suivant. */
static bool autre_station(const mh_probe_collector *c)
{
	return c->seen_id && c->an.has_position && c->an.last_position.station_id != c->observed_id &&
	       !(c->bascule && c->an.last_position.station_id == c->quitte_id);
}

/* on_frame : époques distinctes des MSM, par constellation. */
static void on_frame(void *ctx, const gc_frame *f)
{
	mh_probe_collector *c = ctx;
	uint16_t type = gc_frame_msg_type(f->raw, f->len);
	if (gc_family_of(type) != GC_FAMILY_MSM || f->len < 6) {
		gc_station_position p;
		if ((type == 1005 || type == 1006) && c->bascule &&
		    gc_decode_1005(f->raw + 3, f->len - 6, &p) == GC_OK && p.station_id == c->quitte_id)
			c->station_mismatch = true; /* la base quittée émet encore */
		return;
	}
	gc_msm_header h;
	if (gc_msm_observations(f->raw + 3, f->len - 6, &h) != GC_OK)
		return;
	/* Un seul changement, durable, est une bascule de base. Deux flux mêlés alternent. */
	if (c->seen_id && c->observed_id != h.station_id) {
		if (c->bascule)
			c->station_mismatch = true;
		c->bascule = true;
		c->quitte_id = c->observed_id;
	}
	c->observed_id = h.station_id;
	c->seen_id = true;
	if (autre_station(c))
		c->station_mismatch = true;
	int64_t key = h.epoch.kind == GC_EPOCH_GLONASS ? (int64_t)h.epoch.day * 86400000 + (int64_t)h.epoch.tod_ms
						       : (int64_t)h.epoch.tow;
	size_t ci = (size_t)h.constellation;
	if (ci >= 8)
		return;
	mh_probe_epochs *e = &c->epochs[ci];
	size_t before = e->n;
	set_insert(c, e, key);
	if (before == e->n)
		return; /* une répétition ou un fragment ne donne pas une cadence */
	if (before && c->elapsed_ms > e->last_ms) {
		uint32_t gap = c->elapsed_ms - e->last_ms;
		if (gap > e->interval_ms)
			e->interval_ms = gap;
	}
	e->last_ms = c->elapsed_ms;
}

typedef struct {
	mh_probe_collector *c;
	size_t n;
} push_ctx;

static void count_frame(void *ctx, const gc_frame *f)
{
	push_ctx *p = ctx;
	p->n++;
	on_frame(p->c, f);
}

void mh_probe_collector_push(mh_probe_collector *c, const uint8_t *data, size_t n, uint32_t elapsed_ms,
			     int64_t now_unix_ms)
{
	c->elapsed_ms = elapsed_ms;
	push_ctx p = {c, 0};
	(void)mh_qc_push_frames(&c->an, data, n, now_unix_ms, count_frame, &p);
	if (p.n && !c->has_first_frame) {
		c->has_first_frame = true;
		c->first_frame_ms = elapsed_ms;
	}
}

uint32_t mh_probe_collector_epochs(const mh_probe_collector *c)
{
	size_t m = 0;
	for (size_t i = 0; i < 8; i++)
		if (c->epochs[i].n > m)
			m = c->epochs[i].n;
	return (uint32_t)m;
}

bool mh_probe_collector_enough(const mh_probe_collector *c, const mh_probe_settings *s)
{
	return mh_probe_collector_epochs(c) >= s->enough_epochs && c->an.has_position;
}

int mh_probe_collector_finish(mh_probe_collector *c, uint32_t connect_ms, uint32_t duration_ms, int64_t now_unix_ms,
			      const char *error, mh_probe_measurement *m)
{
	*m = (mh_probe_measurement){0};
	uint32_t epochs = mh_probe_collector_epochs(c);
	uint32_t win = duration_ms / 1000 + (duration_ms % 1000 != 0); /* div_ceil(1000).max(1) */
	if (win < 1)
		win = 1;
	mh_qc_window w;
	if (mh_qc_close_window(&c->an, win, now_unix_ms, &w) != 0)
		return -1;
	m->has_connect = true;
	m->connect_ms = connect_ms;
	m->has_first_frame = c->has_first_frame;
	m->first_frame_ms = c->first_frame_ms;
	m->frames = w.frames;
	m->bytes = w.bytes;
	m->crc_errors = w.crc_errors;
	m->epochs = epochs;
	m->station_mismatch = c->station_mismatch || autre_station(c);
	/* La cadence la plus lente constatée protège les flux irréguliers. En cas de
	 * doute (une époque, réception groupée), ne pas conclure à un arrêt. */
	uint32_t last = 0, interval = 0;
	for (size_t i = 0; i < 8; i++) {
		const mh_probe_epochs *e = &c->epochs[i];
		if (e->last_ms > last)
			last = e->last_ms;
		if (e->interval_ms > interval)
			interval = e->interval_ms;
	}
	m->stalled = interval && duration_ms > last && duration_ms - last > 3ULL * interval;
	m->has_latency = w.has_latency;
	m->latency_ms_avg = w.latency_ms_avg;
	m->latency_ms_max = w.latency_ms_max;
	json_t *sj = mh_json_parse_serde(w.sats.data ? w.sats.data : "{}", w.sats.data ? w.sats.len : 2);
	const char *k;
	json_t *v;
	json_object_foreach(sj, k, v)
	{
		if (m->nsats < MH_QC_CONST) {
			snprintf(m->sats[m->nsats].code, sizeof m->sats[0].code, "%s", k);
			m->sats[m->nsats++].n = (uint32_t)json_integer_value(v);
		}
	}
	json_decref(sj);
	/* BTreeMap : codes triés */
	for (size_t i = 1; i < m->nsats; i++)
		for (size_t j = i; j > 0 && strcmp(m->sats[j - 1].code, m->sats[j].code) > 0; j--) {
			mh_probe_sat t = m->sats[j];
			m->sats[j] = m->sats[j - 1];
			m->sats[j - 1] = t;
		}
	m->has_1005 = w.has_1005;
	if (w.has_position) {
		m->has_station_id = true;
		m->station_id = (int32_t)w.position.station_id;
		m->has_position = true;
		m->position[0] = w.position.x;
		m->position[1] = w.position.y;
		m->position[2] = w.position.z;
	}
	m->duration_ms = duration_ms;
	m->error = error ? strdup(error) : nullptr;
	mh_qc_window_free(&w);
	return (error && !m->error) ? -1 : 0;
}

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int64_t unix_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static uint32_t since(int64_t t0)
{
	int64_t d = mono_ms() - t0;
	return d < 0 ? 0 : d > (int64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)d;
}

/* Duration::as_secs_f64 écrit comme le Display de f64 (le plus court qui se relit). */
static void secs_display(int64_t ms, char *out, size_t n)
{
	double v = (double)(ms / 1000) + (double)(ms % 1000 * 1000000) / 1e9;
	for (int p = 1; p <= 17; p++) {
		snprintf(out, n, "%.*f", p, v);
		if (strtod(out, nullptr) == v)
			break;
	}
	/* zéros de fin, puis le point s'il reste seul */
	size_t l = strlen(out);
	while (l > 1 && out[l - 1] == '0')
		out[--l] = 0;
	if (l > 1 && out[l - 1] == '.')
		out[--l] = 0;
}

void mh_probe_measure(const mh_probe_route *r, const char *mountpoint, const char *gga, const mh_probe_settings *s,
		      const char *ca_file, mh_probe_measurement *m)
{
	mh_probe_measure_cancel(r, mountpoint, gga, s, ca_file, nullptr, m);
}

void mh_probe_measure_cancel(const mh_probe_route *r, const char *mountpoint, const char *gga,
			     const mh_probe_settings *s, const char *ca_file, const _Atomic bool *cancel,
			     mh_probe_measurement *m)
{
	char agent[64];
	snprintf(agent, sizeof agent, "NTRIP RtkcHub-internal/%s", MH_VERSION);
	int64_t t0 = mono_ms();
	mh_ntrip_ep ep = {.host = r->host,
			  .port = r->port,
			  .user = r->user,
			  .password = r->password,
			  .agent = agent,
			  .tls = r->tls,
			  .ca_file = ca_file,
			  .cancel = cancel,
			  .deadline_ms = t0 + s->connect_timeout_ms};
	char err[512];
	bool timed_out = false;
	mh_ntrip *c = mh_ntrip_connect_gga(&ep, mountpoint, gga, &timed_out, err, sizeof err);
	if (!c) {
		if (timed_out) {
			char sec[40], msg[96];
			secs_display(s->connect_timeout_ms, sec, sizeof sec);
			snprintf(msg, sizeof msg, "pas de réponse du caster en %s s", sec);
			mh_probe_measurement_failed(m, msg);
		} else
			mh_probe_measurement_failed(m, err);
		return;
	}
	uint32_t connect_ms = since(t0);
	int64_t t1 = mono_ms(), deadline = t1 + s->measure_ms;
	mh_probe_collector col;
	mh_probe_collector_init(&col, mountpoint);
	static _Thread_local uint8_t buf[16 * 1024];
	char *error = nullptr;
	for (;;) {
		size_t n = 0;
		int rc = mh_ntrip_read(c, buf, sizeof buf, deadline, &n, err, sizeof err);
		if (rc == 2)
			break; /* fin de la durée de lecture */
		if (rc == 0) {
			error = strdup("le caster a fermé le flux");
			break;
		}
		if (rc < 0) {
			mh_buf e;
			mh_buf_init(&e, 0);
			mh_buf_putf(&e, "flux interrompu : %s", err);
			error = mh_buf_failed(&e) ? nullptr : mh_buf_steal(&e, nullptr);
			mh_buf_free(&e);
			break;
		}
		mh_probe_collector_push(&col, buf, n, since(t1), unix_ms());
		if (mh_probe_collector_enough(&col, s))
			break;
	}
	mh_ntrip_close(c);
	if (mh_probe_collector_finish(&col, connect_ms, since(t1), unix_ms(), error, m) != 0)
		mh_probe_measurement_failed(m, "mémoire");
	free(error);
	mh_probe_collector_free(&col);
}

/* ------------------------------------------------------------------ classement */

const char *mh_probe_state_str(mh_probe_state s)
{
	return s == MH_PROBE_OK ? "ok" : s == MH_PROBE_DEGRADED ? "degraded" : "down";
}

const char *mh_probe_state_label(mh_probe_state s)
{
	return s == MH_PROBE_OK ? "rétabli" : s == MH_PROBE_DEGRADED ? "dégradé" : "en panne";
}

static int add_reason(mh_probe_verdict *v, mh_buf *b)
{
	if (mh_buf_failed(b) || !b->data) {
		mh_buf_free(b);
		return -1;
	}
	char **q = realloc(v->reasons, (v->nreasons + 1) * sizeof *q);
	if (!q) {
		mh_buf_free(b);
		return -1;
	}
	v->reasons = q;
	v->reasons[v->nreasons++] = mh_buf_steal(b, nullptr);
	mh_buf_free(b);
	return 0;
}

#define REASON(...)                                    \
	do {                                           \
		mh_buf rb_;                            \
		mh_buf_init(&rb_, 0);                  \
		mh_buf_putf(&rb_, __VA_ARGS__);        \
		if (add_reason(v, &rb_) != 0)          \
			goto oom;                      \
	} while (0)

int mh_probe_classify(const mh_probe_measurement *m, const mh_probe_settings *s, mh_probe_verdict *v)
{
	*v = (mh_probe_verdict){.state = MH_PROBE_DOWN};
	if (!m->has_connect) {
		REASON("%s", m->error ? m->error : "connexion impossible");
		return 0;
	}
	if (m->frames == 0) {
		REASON("aucune trame RTCM valide en %.0f s", round((double)m->duration_ms / 1000.0));
		if (m->error)
			REASON("%s", m->error);
		return 0;
	}
	if (m->error)
		REASON("%s après %.0f s", m->error, (double)m->duration_ms / 1000.0);
	if (m->epochs == 0)
		REASON("aucune observation (messages MSM) reçue");
	else {
		if (m->station_mismatch)
			REASON("identifiants de station RTCM incohérents");
		if (m->stalled)
			REASON("observations interrompues au-delà de trois intervalles mesurés");
		uint32_t sats = mh_probe_total_sats(m);
		if (sats < s->min_sats)
			REASON("%u satellites seulement (moins de %u)", sats, s->min_sats);
	}
	if (!m->has_1005)
		REASON("position de la base (1005/1006) non reçue");
	if (m->has_first_frame && m->first_frame_ms > s->first_frame_warn_ms)
		REASON("première trame après %u ms (plus de %u ms)", m->first_frame_ms, s->first_frame_warn_ms);
	if (m->has_latency && m->latency_ms_avg > s->latency_warn_ms)
		REASON("corrections vieilles de %.0f ms en moyenne (plus de %.0f ms)", m->latency_ms_avg, s->latency_warn_ms);
	double crc_ratio = (double)m->crc_errors / (double)((uint64_t)m->frames + m->crc_errors);
	if (crc_ratio > s->crc_ratio_warn)
		REASON("%.1f %% de trames rejetées (CRC)", crc_ratio * 100.0);
	v->state = v->nreasons ? MH_PROBE_DEGRADED : MH_PROBE_OK;
	return 0;
oom:
	mh_probe_verdict_free(v);
	return -1;
}

void mh_probe_verdict_free(mh_probe_verdict *v)
{
	for (size_t i = 0; i < v->nreasons; i++)
		free(v->reasons[i]);
	free(v->reasons);
	v->reasons = nullptr;
	v->nreasons = 0;
}

void mh_probe_verdict_json(const mh_probe_verdict *v, mh_buf *out)
{
	mh_buf_putf(out, "{\"state\":\"%s\",\"reasons\":[", mh_probe_state_str(v->state));
	for (size_t i = 0; i < v->nreasons; i++) {
		if (i)
			mh_buf_putc(out, ',');
		put_json_str(out, v->reasons[i]);
	}
	mh_buf_puts(out, "]}");
}

void mh_probe_hysteresis_resumed(mh_probe_hysteresis *h, bool open)
{
	*h = (mh_probe_hysteresis){.open = open};
}

mh_probe_action mh_probe_hysteresis_observe(mh_probe_hysteresis *h, mh_probe_state state, const mh_probe_settings *s)
{
	mh_probe_action none = {MH_PROBE_NONE, MH_PROBE_OK};
	if (state == MH_PROBE_OK) {
		h->successes++;
		h->failures = 0;
		h->downs = 0;
		if (h->open && h->successes >= s->resolve_after) {
			h->open = false;
			h->open_critical = false;
			return (mh_probe_action){MH_PROBE_RESOLVE, MH_PROBE_OK};
		}
		return none;
	}
	h->successes = 0;
	h->failures++;
	h->downs = state == MH_PROBE_DOWN ? h->downs + 1 : 0;
	bool down_confirmed = h->downs >= s->raise_after;
	if (!h->open) {
		if (h->failures >= s->raise_after) {
			h->open = true;
			/* des cycles dégradés et en panne mêlés : dégradé tant que la panne n'est pas confirmée */
			h->open_critical = down_confirmed;
			return (mh_probe_action){MH_PROBE_RAISE, down_confirmed ? MH_PROBE_DOWN : MH_PROBE_DEGRADED};
		}
	} else if (down_confirmed && !h->open_critical) {
		h->open_critical = true;
		return (mh_probe_action){MH_PROBE_ESCALATE, MH_PROBE_DOWN};
	}
	return none;
}

void mh_probe_alert_key(const char *name, mh_buf *out)
{
	mh_buf_putf(out, "service:probe:%s", name);
}

void mh_probe_alert_message(mh_probe_state state, const char *mountpoint, const mh_probe_verdict *v,
			    const mh_probe_route *r, bool via_public, mh_buf *out)
{
	mh_buf_putf(out, "le service rendu aux rovers sur %s est %s : ", mountpoint, mh_probe_state_label(state));
	if (!v->nreasons)
		mh_buf_puts(out, "cycles précédents insatisfaisants");
	for (size_t i = 0; i < v->nreasons; i++)
		mh_buf_putf(out, "%s%s", i ? " ; " : "", v->reasons[i]);
	mh_buf_puts(out, " (");
	if (r->public_)
		mh_buf_puts(out, "mesuré par l'adresse publique ");
	else
		mh_buf_puts(out, "mesuré par le caster interne ");
	mh_probe_route_label(r, out);
	if (!r->public_ && via_public)
		mh_buf_puts(out, " : adresse publique non configurée, chemin public non essayé");
	mh_buf_putc(out, ')');
}

/* ------------------------------------------------------------------ sondes VBS */

/* f64::total_cmp : -NaN < -inf < … < +inf < +NaN */
static int64_t total_key(double d)
{
	int64_t b;
	memcpy(&b, &d, sizeof b);
	return b ^ (int64_t)((uint64_t)(b >> 63) >> 1);
}

ptrdiff_t mh_vbs_nearest_known_base(const double pos[3], const mh_vbs_known_base *b, size_t n, double *km)
{
	gc_llh p = gc_ecef_to_llh((gc_ecef){pos[0], pos[1], pos[2]});
	ptrdiff_t best = -1;
	double bk = 0;
	for (size_t i = 0; i < n; i++) {
		gc_llh q = gc_ecef_to_llh((gc_ecef){b[i].x, b[i].y, b[i].z});
		double d = gc_haversine_km(p.lat, p.lon, q.lat, q.lon);
		if (best < 0 || total_key(d) < total_key(bk)) { /* min_by : la première à égalité */
			best = (ptrdiff_t)i;
			bk = d;
		}
	}
	if (best >= 0)
		*km = bk;
	return best;
}

void mh_vbs_probe_assess(const mh_qc_window *w, double lat, double lon, const mh_vbs_known_base *bases, size_t nb,
			 mh_vbs_probe_assessment *out)
{
	*out = (mh_vbs_probe_assessment){0};
	if (w->frames == 0) {
		out->kind = "down";
		return;
	}
	if (!w->has_position)
		return;
	out->has_station_id = true;
	out->station_id = (int32_t)w->position.station_id;
	gc_llh l = gc_ecef_to_llh((gc_ecef){w->position.x, w->position.y, w->position.z});
	out->has_pos = true;
	out->pos_lat = l.lat;
	out->pos_lon = l.lon;
	out->pos_dist_km = gc_haversine_km(l.lat, l.lon, lat, lon);
	double km = 0;
	double pos[3] = {w->position.x, w->position.y, w->position.z};
	ptrdiff_t i = mh_vbs_nearest_known_base(pos, bases, nb, &km);
	if (i >= 0 && km < 0.05) {
		/* une base physique : pass-through de vbsd ou repli NEAR */
		out->kind = "passthrough";
		out->served_by = bases[i].mountpoint;
	} else
		out->kind = "synthesised";
}

/* to_value(champ de QcWindow) : texte serde relu. */
static json_t *field(const mh_buf *b)
{
	return b->data ? mh_json_parse_serde(b->data, b->len) : json_null();
}

int mh_vbs_probe_detail_json(const mh_qc_window *w, mh_buf *out)
{
	json_t *o = json_object();
	if (!o)
		return -1;
	json_object_set_new(o, "sats", field(&w->sats));
	json_object_set_new(o, "bands", field(&w->bands));
	json_object_set_new(o, "latency_ms", w->has_latency ? json_real(w->latency_ms_avg) : json_null());
	json_object_set_new(o, "msg", field(&w->msg_counts));
	json_object_set_new(o, "score", field(&w->score_detail));
	int rc = mh_json_dump(o, out); /* json! : clés triées (BTreeMap de serde_json) */
	json_decref(o);
	return rc;
}

int mh_vbs_probe_event_json(const char *probe, const mh_qc_window *w, const mh_vbs_probe_assessment *a, mh_buf *out)
{
	json_t *o = json_object();
	if (!o)
		return -1;
	json_object_set_new(o, "type", json_string("vbs_probe"));
	json_object_set_new(o, "probe", json_string(probe));
	json_object_set_new(o, "score", json_integer(w->score));
	json_object_set_new(o, "kind", a->kind ? json_string(a->kind) : json_null());
	json_object_set_new(o, "served_by", a->served_by ? json_string(a->served_by) : json_null());
	json_object_set_new(o, "station_id", a->has_station_id ? json_integer(a->station_id) : json_null());
	json_object_set_new(o, "frames", json_integer(w->frames));
	int rc = mh_json_dump(o, out);
	json_decref(o);
	return rc;
}

void mh_vbs_probe_silent_key(const char *probe, mh_buf *out)
{
	mh_buf_putf(out, "vbs:probe:silent:%s", probe);
}

void mh_vbs_probe_silent_message(const char *probe, const char *vbs_mountpoint, mh_buf *out)
{
	mh_buf_putf(out, "sonde VBS %s : aucune donnée reçue sur %s", probe, vbs_mountpoint);
}
