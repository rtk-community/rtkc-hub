/*
 * Évaluation des rovers (crates/hub/src/rovers.rs) : voir rovers.h. Chaque fonction suit la
 * fonction Rust du même nom, avec les écarts documentés dans rovers.h.
 */
#include "rovers.h"
#include "gnss_codec/gc_geo.h"

#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "query.h"
#include "text.h"

#include "mh_common.h"

#define BASELINE_MS ((int64_t)30000)

static const char *const CLASS_STR[MH_RV_NCLASS] = {
	"inconnu", "statique", "pieton", "agricole", "vehicule", "drone", "position_fixe", "mobile",
};

const char *mh_rv_class_str(mh_rv_class c)
{
	return (unsigned)c < MH_RV_NCLASS ? CLASS_STR[c] : "inconnu";
}

/* f64::clamp (NaN reste NaN) */
static double clampd(double x, double lo, double hi)
{
	if (x < lo)
		x = lo;
	if (x > hi)
		x = hi;
	return x;
}

/* ------------------------------------------------------------------ parse_utc */

bool mh_rv_parse_utc(const char *s, size_t n, double *out)
{
	/* s.len() < 6 || !s.is_char_boundary(6) ; les tranches 0..2 et 2..4 paniquent en Rust si
	 * elles coupent un caractère : refusées ici. */
	if (n < 6)
		return false;
	for (size_t k = 2; k <= 6; k += 2)
		if (k < n && ((unsigned char)s[k] & 0xC0) == 0x80)
			return false;
	double h, m, sec;
	if (mh_parse_f64(s, 2, &h) || mh_parse_f64(s + 2, 2, &m) || mh_parse_f64(s + 4, n - 4, &sec))
		return false;
	if (!(h < 24.0 && m < 60.0 && sec < 61.0))
		return false;
	*out = h * 3600.0 + m * 60.0 + sec;
	return true;
}

/* ------------------------------------------------------------------ software */

typedef struct {
	const char *keys[6];
	const char *label;
	mh_rv_class hint;
} known_sw;

static const known_sw KNOWN[] = {
	{{"agopengps", "agio"}, "AgOpenGPS", MH_RV_AGRICOLE},
	{{"mission planner", "ardupilot", "qgroundcontrol", "mavproxy", "px4"}, "station sol de drone", MH_RV_DRONE},
	{{"rtkbase"}, "RTKBase", MH_RV_INCONNU},
	{{"rtklib", "str2str", "rtknavi", "rtkrcv"}, "RTKLIB", MH_RV_INCONNU},
	{{"emlid", "reachview", "reach"}, "Emlid", MH_RV_INCONNU},
	{{"sw maps", "swmaps"}, "SW Maps", MH_RV_INCONNU},
	{{"lefebure"}, "Lefebure NTRIP Client", MH_RV_INCONNU},
	{{"qfield"}, "QField", MH_RV_INCONNU},
	{{"u-center", "ucenter", "u-blox", "ublox"}, "u-blox", MH_RV_INCONNU},
	{{"septentrio"}, "Septentrio", MH_RV_INCONNU},
	{{"trimble"}, "Trimble", MH_RV_INCONNU},
	{{"leica"}, "Leica", MH_RV_INCONNU},
	{{"bnc", "bkg ntrip"}, "BNC (BKG)", MH_RV_INCONNU},
	{{"rtkchub"}, "Hub de RTK Community (simulateur)", MH_RV_INCONNU},
};

static bool contains(const char *h, size_t hn, const char *k)
{
	size_t kn = strlen(k);
	if (kn > hn)
		return false;
	for (size_t i = 0; i + kn <= hn; i++)
		if (!memcmp(h + i, k, kn))
			return true;
	return false;
}

void mh_rv_software(const char *ua, size_t n, mh_buf *label, mh_rv_class *hint)
{
	*hint = MH_RV_INCONNU;
	size_t a = 0, len = 0;
	if (ua)
		mh_trim_unicode(ua, n, &a, &len);
	if (!ua || len == 0) {
		mh_buf_puts(label, "inconnu");
		return;
	}
	const char *u = ua + a;
	char *l = malloc(len);
	if (!l) {
		label->failed = true;
		return;
	}
	for (size_t i = 0; i < len; i++) /* to_ascii_lowercase */
		l[i] = (u[i] >= 'A' && u[i] <= 'Z') ? (char)(u[i] + 32) : u[i];
	for (size_t i = 0; i < sizeof KNOWN / sizeof KNOWN[0]; i++)
		for (size_t k = 0; k < 6 && KNOWN[i].keys[k]; k++)
			if (contains(l, len, KNOWN[i].keys[k])) {
				free(l);
				mh_buf_puts(label, KNOWN[i].label);
				*hint = KNOWN[i].hint;
				return;
			}
	free(l);
	/* « NTRIP Truc/1.2 » → « Truc » */
	const char *name = u;
	size_t nn = len;
	if (nn >= 6 && (!memcmp(name, "NTRIP ", 6) || !memcmp(name, "Ntrip ", 6))) {
		name += 6;
		nn -= 6;
	}
	size_t e = 0;
	while (e < nn && name[e] != '/' && name[e] != ' ')
		e++;
	/* chars().take(40) */
	size_t i = 0, c = 0;
	while (i < e && c < 40) {
		unsigned char b = (unsigned char)name[i];
		size_t w = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
		i += w;
		c++;
	}
	mh_buf_put(label, name, i > e ? e : i);
}

/* ------------------------------------------------------------------ anneaux */

#define RING_AT(arr, start, cap, k) (arr)[((start) + (k)) % (cap)]

/* Fait de la place pour un élément de plus : agrandit, ou retire le plus ancien à MH_RV_MAX. */
static bool ring_room(void **arr, size_t *start, size_t *len, size_t *cap, size_t elt, bool *oom)
{
	if (*len < *cap)
		return true;
	if (*cap >= MH_RV_MAX) {
		*start = (*start + 1) % *cap;
		(*len)--;
		return true;
	}
	size_t nc = *cap ? *cap * 2 : 16;
	if (nc > MH_RV_MAX)
		nc = MH_RV_MAX;
	unsigned char *n = malloc(nc * elt);
	if (!n) {
		*oom = true;
		return false;
	}
	for (size_t k = 0; k < *len; k++)
		memcpy(n + k * elt, (unsigned char *)*arr + ((*start + k) % *cap) * elt, elt);
	free(*arr);
	*arr = n;
	*start = 0;
	*cap = nc;
	return true;
}

void mh_rv_track_init(mh_rv_track *t, int64_t started_ms)
{
	memset(t, 0, sizeof *t);
	t->started_ms = started_ms;
	t->class_ = MH_RV_INCONNU;
}

void mh_rv_track_free(mh_rv_track *t)
{
	free(t->s);
	free(t->c);
	free(t->j);
	memset(t, 0, sizeof *t);
}

void mh_rv_counts(mh_rv_track *t, int64_t now_ms, int64_t count, int64_t bad)
{
	t->gga_count = count;
	t->gga_bad = bad;
	void *arr = t->c;
	if (ring_room(&arr, &t->c0, &t->cn, &t->ccap, sizeof *t->c, &t->oom)) {
		t->c = arr;
		RING_AT(t->c, t->c0, t->ccap, t->cn) = (mh_rv_count){now_ms, count, bad};
		t->cn++;
	}
	while (t->cn && now_ms - RING_AT(t->c, t->c0, t->ccap, 0).t > MH_RV_WINDOW_MS) {
		t->c0 = (t->c0 + 1) % t->ccap;
		t->cn--;
	}
}

void mh_rv_window_counts(const mh_rv_track *t, int64_t *ok, int64_t *bad, double *span)
{
	if (!t->cn) {
		*ok = *bad = 0;
		*span = 0.0;
		return;
	}
	mh_rv_count a = RING_AT(t->c, t->c0, t->ccap, 0), b = RING_AT(t->c, t->c0, t->ccap, t->cn - 1);
	*ok = b.a - a.a;
	*bad = b.b - a.b;
	*span = (double)(b.t - a.t) / 1000.0;
}

static double dist_m(const mh_rv_sample *a, const mh_rv_sample *b)
{
	return gc_haversine_km(a->lat, a->lon, b->lat, b->lon) * 1000.0;
}

static double bearing_deg(const mh_rv_sample *a, const mh_rv_sample *b)
{
	double p1 = gc_to_radians(a->lat), p2 = gc_to_radians(b->lat);
	double dl = gc_to_radians(b->lon - a->lon);
	double y = sin(dl) * cos(p2);
	double x = cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl);
	return fmod(gc_to_degrees(atan2(y, x)) + 360.0, 360.0);
}

bool mh_rv_push(mh_rv_track *t, const mh_rv_sample *s, double *jumpv)
{
	bool jump = false;
	if (!t->has_first_gga) {
		t->has_first_gga = true;
		t->first_gga_ms = s->t_ms;
	}
	if (s->quality == 4 && !t->has_first_fix) {
		t->has_first_fix = true;
		t->first_fix_ms = s->t_ms;
	}
	if (s->has_alt) {
		t->alt_min = t->has_alt_min ? fmin(t->alt_min, s->alt) : s->alt;
		t->alt_max = t->has_alt_max ? fmax(t->alt_max, s->alt) : s->alt;
		t->has_alt_min = t->has_alt_max = true;
	}
	if (t->sn) {
		mh_rv_sample p = RING_AT(t->s, t->s0, t->scap, t->sn - 1);
		double dt = (double)(s->t_ms - p.t_ms) / 1000.0;
		if (dt <= 0.0)
			return false;
		/* temps attribué à la qualité précédente, sans compter les trous de plus d'une minute */
		double credit = fmin(dt, 60.0);
		switch (p.quality) {
		case 4:
			t->time_fix_s += credit;
			break;
		case 5:
			t->time_float_s += credit;
			break;
		case 2:
			t->time_dgnss_s += credit;
			break;
		default:
			t->time_single_s += credit;
		}
		if (p.quality == 4 && s->quality != 4)
			t->fix_losses++;
		double d = dist_m(&p, s);
		double v = d / dt;
		if (v > MH_RV_JUMP_SPEED_MS && d > 1000.0) {
			t->jumps++;
			void *arr = t->j;
			if (ring_room(&arr, &t->j0, &t->jn, &t->jcap, sizeof *t->j, &t->oom)) {
				t->j = arr;
				RING_AT(t->j, t->j0, t->jcap, t->jn) = (mh_rv_jump){s->t_ms, v};
				t->jn++;
			}
			jump = true;
			*jumpv = v;
		} else {
			double noise = s->quality == 4 ? 0.5 : s->quality == 5 ? 1.0 : 5.0;
			if (d > noise)
				t->travelled_m += d;
		}
	}
	void *arr = t->s;
	if (ring_room(&arr, &t->s0, &t->sn, &t->scap, sizeof *t->s, &t->oom)) {
		t->s = arr;
		RING_AT(t->s, t->s0, t->scap, t->sn) = *s;
		t->sn++;
	}
	while (t->sn && s->t_ms - RING_AT(t->s, t->s0, t->scap, 0).t_ms > MH_RV_WINDOW_MS) {
		t->s0 = (t->s0 + 1) % t->scap;
		t->sn--;
	}
	while (t->jn && s->t_ms - RING_AT(t->j, t->j0, t->jcap, 0).t > MH_RV_WINDOW_MS) {
		t->j0 = (t->j0 + 1) % t->jcap;
		t->jn--;
	}
	return jump;
}

void mh_rv_recent_jumps(const mh_rv_track *t, size_t *n, double *vmax)
{
	*n = t->jn;
	double m = 0.0;
	for (size_t k = 0; k < t->jn; k++)
		m = fmax(m, RING_AT(t->j, t->j0, t->jcap, k).v);
	*vmax = m;
}

const mh_rv_sample *mh_rv_last(const mh_rv_track *t)
{
	return t->sn ? &RING_AT(t->s, t->s0, t->scap, t->sn - 1) : nullptr;
}

bool mh_rv_current_speed(const mh_rv_track *t, double *v)
{
	const mh_rv_sample *b = mh_rv_last(t);
	if (!b)
		return false;
	for (size_t k = t->sn; k-- > 0;) {
		const mh_rv_sample *a = &RING_AT(t->s, t->s0, t->scap, k);
		if (b->t_ms - a->t_ms >= BASELINE_MS / 2) {
			*v = dist_m(a, b) / ((double)(b->t_ms - a->t_ms) / 1000.0);
			return true;
		}
	}
	return false;
}

/* f64::total_cmp */
static int total_cmp(const void *pa, const void *pb)
{
	double a = *(const double *)pa, b = *(const double *)pb;
	int64_t x, y;
	memcpy(&x, &a, 8);
	memcpy(&y, &b, 8);
	x ^= (int64_t)((uint64_t)(x >> 63) >> 1);
	y ^= (int64_t)((uint64_t)(y >> 63) >> 1);
	return (x > y) - (x < y);
}

static bool quantile(double *v, size_t n, double q, double *out)
{
	if (!n)
		return false;
	qsort(v, n, sizeof *v, total_cmp);
	size_t i = (size_t)round((double)(n - 1) * q);
	*out = v[i];
	return true;
}

int mh_rv_motion_of(const mh_rv_track *t, mh_rv_motion *m)
{
	memset(m, 0, sizeof *m);
	size_t n = t->sn;
	m->samples = n;
	if (n < 2)
		return 0;
	const mh_rv_sample **s = malloc(n * sizeof *s);
	double *hs = malloc(n * sizeof *hs), *hs2 = malloc(n * sizeof *hs2), *vs = malloc(n * sizeof *vs);
	const mh_rv_sample **pts = malloc(n * sizeof *pts);
	int rc = -1;
	if (!s || !hs || !hs2 || !vs || !pts)
		goto out;
	for (size_t k = 0; k < n; k++)
		s[k] = &RING_AT(t->s, t->s0, t->scap, k);
	m->span_s = (double)(s[n - 1]->t_ms - s[0]->t_ms) / 1000.0;
	double slat = -0.0, slon = -0.0; /* Sum for f64 : fold(-0.0, +) */
	for (size_t k = 0; k < n; k++)
		slat += s[k]->lat;
	/* Placer les longitudes sur le même tour que le premier point. À cheval sur
	 * 180°, la moyenne de 179,99° et -179,99° doit rester à l’antiméridien. */
	for (size_t k = 0; k < n; k++) {
		double lon = s[k]->lon;
		double delta = lon - s[0]->lon;
		if (delta > 180.0)
			lon -= 360.0;
		else if (delta < -180.0)
			lon += 360.0;
		slon += lon;
	}
	double clat = slat / (double)n, clon = slon / (double)n;
	double spread = 0.0;
	for (size_t k = 0; k < n; k++)
		spread = fmax(spread, gc_haversine_km(s[k]->lat, s[k]->lon, clat, clon) * 1000.0);
	m->spread_m = spread;
	m->identical_positions = true;
	for (size_t k = 0; k < n; k++)
		if (!(s[k]->lat == s[0]->lat && s[k]->lon == s[0]->lon))
			m->identical_positions = false;
	double utc[3];
	size_t nu = 0;
	for (size_t k = n, taken = 0; k-- > 0 && taken < 3; taken++)
		if (s[k]->has_utc)
			utc[nu++] = s[k]->utc_s;
	m->frozen_utc = nu == 3 && utc[1] == utc[0] && utc[2] == utc[0];

	/* vitesses horizontale et verticale sur une base de 30 s, sans les sauts */
	size_t nh = 0, nv = 0, j = 0;
	for (size_t i = 0; i < n; i++) {
		while (j < i && s[i]->t_ms - s[j + 1]->t_ms >= BASELINE_MS)
			j++;
		double dt = (double)(s[i]->t_ms - s[j]->t_ms) / 1000.0;
		if (dt * 1000.0 < (double)BASELINE_MS * 0.8)
			continue;
		double v = dist_m(s[j], s[i]) / dt;
		if (v > MH_RV_JUMP_SPEED_MS)
			continue;
		hs[nh++] = v;
		if (s[j]->has_alt && s[i]->has_alt) {
			double a = s[j]->alt, b = s[i]->alt;
			/* altitude d'un fix autonome : trop bruitée pour une vitesse verticale */
			if (s[i]->quality != 1 || fabs(b - a) > 20.0)
				vs[nv++] = fabs((b - a) / dt);
		}
	}
	memcpy(hs2, hs, nh * sizeof *hs);
	m->has_speed_median = quantile(hs2, nh, 0.5, &m->speed_median_ms);
	m->has_speed_p90 = quantile(hs, nh, 0.9, &m->speed_p90_ms);
	m->has_vertical_p90 = quantile(vs, nv, 0.9, &m->vertical_p90_ms);
	bool any = false;
	double lo = 1.7976931348623157e308, hi = -1.7976931348623157e308;
	for (size_t k = 0; k < n; k++)
		if (s[k]->has_alt) {
			any = true;
			lo = fmin(lo, s[k]->alt);
			hi = fmax(hi, s[k]->alt);
		}
	if (any) {
		m->has_alt_range = true;
		m->alt_range_m = hi - lo;
	}

	/* demi-tours : caps successifs entre points espacés d'au moins 15 m */
	size_t np = 0;
	pts[np++] = s[0];
	for (size_t k = 1; k < n; k++)
		if (dist_m(pts[np - 1], s[k]) >= 15.0)
			pts[np++] = s[k];
	double prev = 0.0;
	for (size_t k = 0; k + 1 < np; k++) {
		double cap = bearing_deg(pts[k], pts[k + 1]);
		if (k > 0) {
			double d = fmod(fabs(cap - prev), 360.0);
			if (fmin(d, 360.0 - d) >= 150.0)
				m->u_turns++;
		}
		prev = cap;
	}
	rc = 0;
out:
	free(s);
	free(hs);
	free(hs2);
	free(vs);
	free(pts);
	return rc;
}

static bool in(double x, double lo, double hi)
{
	return x >= lo && x <= hi;
}

void mh_rv_classify_motion(const mh_rv_motion *m, bool has_q, int32_t q, mh_rv_class hint, mh_rv_class *c,
			   double *conf)
{
	if (m->samples < 3 || m->span_s < 20.0) {
		*c = MH_RV_INCONNU;
		*conf = 0.0;
		return;
	}
	double cf = fmin((double)m->samples / 12.0, 1.0) * clampd(m->span_s / 120.0, 0.3, 1.0);
	if (m->frozen_utc) {
		*c = MH_RV_POSITION_FIXE;
		*conf = 0.9;
		return;
	}
	if (m->identical_positions && has_q && (q == 1 || q == 2) && m->span_s >= 60.0) {
		*c = MH_RV_POSITION_FIXE;
		*conf = 0.7;
		return;
	}
	double static_radius = has_q && q == 4 ? 1.0 : has_q && q == 5 ? 2.5 : 15.0;
	double med = m->has_speed_median ? m->speed_median_ms : 0.0;
	double p90 = m->has_speed_p90 ? m->speed_p90_ms : 0.0;
	*conf = cf;
	if (m->spread_m <= static_radius || (p90 < 0.15 && m->spread_m <= static_radius * 3.0)) {
		*c = MH_RV_STATIQUE;
		return;
	}
	double vp90 = m->has_vertical_p90 ? m->vertical_p90_ms : 0.0;
	double ar = m->has_alt_range ? m->alt_range_m : 0.0;
	bool climbing = vp90 >= 1.0 && ar >= 10.0 && vp90 >= 0.5 * fmax(med, 0.1);
	if (climbing || (hint == MH_RV_DRONE && med > 0.3)) {
		*c = MH_RV_DRONE;
		return;
	}
	bool slow = in(med, 0.4, 4.5);
	if (slow && (m->u_turns >= 2 || (hint == MH_RV_AGRICOLE && med <= 6.0))) {
		*c = MH_RV_AGRICOLE;
		return;
	}
	if (hint == MH_RV_AGRICOLE && med > 0.3 && med <= 6.0) {
		*c = MH_RV_AGRICOLE;
		*conf = cf * 0.8;
		return;
	}
	if (med >= 4.5 || p90 >= 8.0) {
		*c = MH_RV_VEHICULE;
		return;
	}
	if (in(med, 0.3, 2.2)) {
		*c = MH_RV_PIETON;
		*conf = cf * 0.8;
		return;
	}
	*c = MH_RV_MOBILE;
	*conf = cf * 0.6;
}

int mh_rv_classify(mh_rv_track *t, int64_t now_ms, mh_rv_class hint, mh_rv_class *c, double *conf)
{
	mh_rv_motion m;
	if (mh_rv_motion_of(t, &m) != 0)
		return -1;
	const mh_rv_sample *l = mh_rv_last(t);
	mh_rv_classify_motion(&m, l != nullptr, l ? l->quality : 0, hint, c, conf);
	if (t->has_last_classified) {
		double dt = clampd((double)(now_ms - t->last_classified_ms) / 1000.0, 0.0, 60.0);
		if (!t->cs_has[t->class_]) {
			t->cs_has[t->class_] = true;
			t->cs[t->class_] = 0.0;
		}
		t->cs[t->class_] += dt;
	}
	t->has_last_classified = true;
	t->last_classified_ms = now_ms;
	t->class_ = *c;
	t->confidence = *conf;
	return 0;
}

mh_rv_class mh_rv_dominant(const mh_rv_track *t, bool *tie)
{
	*tie = false;
	int best = -1;
	for (int k = 1; k < MH_RV_NCLASS; k++) {
		if (!t->cs_has[k])
			continue;
		if (best < 0) {
			best = k;
			continue;
		}
		int o = total_cmp(&t->cs[k], &t->cs[best]);
		if (o > 0) {
			best = k;
			*tie = false;
		} else if (o == 0) {
			*tie = true;
		}
	}
	return best < 0 ? t->class_ : (mh_rv_class)best;
}

bool mh_rv_ttff(const mh_rv_track *t, double *s)
{
	if (!t->has_first_fix || !t->has_first_gga)
		return false;
	*s = (double)(t->first_fix_ms - t->first_gga_ms) / 1000.0;
	return true;
}

/* ------------------------------------------------------------------ signalements */

void mh_rv_flags_free(mh_rv_flag *f, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		free(f[i].message);
		json_decref(f[i].details);
		f[i].message = nullptr;
		f[i].details = nullptr;
	}
}

static char *fmt(const char *f, ...) __attribute__((format(printf, 1, 2)));
static char *fmt(const char *f, ...)
{
	va_list ap;
	va_start(ap, f);
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_buf_vputf(&b, f, ap);
	va_end(ap);
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	return mh_buf_steal(&b, nullptr);
}

int mh_rv_session_flags(const mh_rv_track *t, const mh_rv_ctx *ctx, mh_rv_flag out[6], size_t *n)
{
	size_t k = 0;
	double age_s = (double)(ctx->now_ms - t->started_ms) / 1000.0;
	if (ctx->source_virtual && t->gga_count == 0 && age_s >= 30.0) {
		out[k] = (mh_rv_flag){"gga_absente", "info",
				      strdup("le rover demande une base virtuelle (NEAR) sans envoyer de GGA : aucune base ne peut lui être servie"),
				      json_pack("{s:f}", "age_s", round(age_s))};
		k++;
	}
	int64_t ok, bad;
	double span;
	mh_rv_window_counts(t, &ok, &bad, &span);
	if (bad >= 5 && (double)bad >= (double)ok) {
		out[k] = (mh_rv_flag){"gga_invalides", "warning",
				      fmt("%" PRId64 " GGA rejetées sur %" PRId64
					  " (sans fix, mal formées ou somme de contrôle fausse)",
					  bad, ok + bad),
				      json_pack("{s:I, s:I}", "valid", (json_int_t)ok, "invalid", (json_int_t)bad)};
		k++;
	}
	if (span >= 60.0 && (double)(ok + bad) / span > 2.0) {
		double r = (double)(ok + bad) / span;
		out[k] = (mh_rv_flag){"gga_trop_frequente", "info",
				      fmt("%.1f GGA par seconde : une toutes les 1 à 10 s suffit", r),
				      json_pack("{s:f}", "per_s", round(r * 10.0) / 10.0)};
		k++;
	}
	size_t nj;
	double vmax;
	mh_rv_recent_jumps(t, &nj, &vmax);
	if (nj > 0) {
		out[k] = (mh_rv_flag){"saut_position", "warning",
				      fmt("%zu saut(s) de position impossible(s) (%.0f km/h) : position falsifiée ou récepteur défaillant",
					  nj, vmax * 3.6),
				      json_pack("{s:I, s:f}", "jumps", (json_int_t)nj, "max_speed_kmh", round(vmax * 3.6))};
		k++;
	}
	if (ctx->has_distance && ctx->distance_km > ctx->max_distance_km) {
		double d = ctx->distance_km;
		out[k] = (mh_rv_flag){"hors_couverture", "info",
				      fmt("à %.0f km de la base servie (au-delà de %.0f km) : RTK dégradé ou impossible", d,
					  ctx->max_distance_km),
				      json_pack("{s:f}", "distance_km", round(d * 10.0) / 10.0)};
		k++;
	}
	if (t->class_ == MH_RV_POSITION_FIXE) {
		out[k] = (mh_rv_flag){"position_fixe", "info",
				      strdup("GGA figée ou position saisie : le rover ne transmet pas sa position réelle"),
				      nullptr};
		k++;
	}
	*n = k;
	for (size_t i = 0; i < k; i++)
		if (!out[i].message || (strcmp(out[i].code, "position_fixe") && !out[i].details)) {
			mh_rv_flags_free(out, k);
			*n = 0;
			return -1;
		}
	return 0;
}
