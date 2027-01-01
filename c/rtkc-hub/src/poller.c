/*
 * Tâches de fond (crates/hub/src/poller.rs) : voir poller.h. SQL repris mot pour mot ; chaque
 * erreur de base arrête le tour en cours, comme le `?` du Rust.
 */
#include "poller.h"
#include "vbs.h"
#include "watch.h"
#include "outils_routes.h"
#include "sql_rust.h"
#include "suivi_stations.h"
#include "vpn.h"
#include "gnss_codec/gc_geo.h"

#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bases_absentes.h"
#include "castercfg.h"
#include "rovers_comptes_db.h"
#include "rovers_comptes.h"
#include "castreg_muette.h"
#include "disque_separe.h"
#include "disques_hub.h"
#include "fenetres.h"
#include "rover_controles.h"
#include "collecte.h"
#include "garde.h"
#include "comptes.h"
#include "conservation_db.h"
#include "json.h"
#include "log.h"
#include "mapi.h"
#include "liaison_coupure.h"
#include "liaison_sql.h"
#include "text.h"

#include "near.h"
#include "alertes_directes.h"
#include "notify.h"
#include "mh_common.h"

/* ------------------------------------------------------------------ dates */

static int64_t days_from_civil(int64_t y, int64_t m, int64_t d)
{
	y -= m <= 2;
	int64_t era = (y >= 0 ? y : y - 399) / 400;
	int64_t yoe = y - era * 400;
	int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static void civil_from_days(int64_t z, int64_t *y, int64_t *m, int64_t *d)
{
	z += 719468;
	int64_t era = (z >= 0 ? z : z - 146096) / 146097;
	int64_t doe = z - era * 146097;
	int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	int64_t mp = (5 * doy + 2) / 153;
	*d = doy - (153 * mp + 2) / 5 + 1;
	*m = mp + (mp < 10 ? 3 : -9);
	*y = yoe + era * 400 + (*m <= 2);
}

static bool valid_date(int64_t y, int64_t m, int64_t d)
{
	static const int dim[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	if (m < 1 || m > 12 || d < 1)
		return false;
	bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
	return d <= dim[m - 1] + (m == 2 && leap);
}

static int dg(const char *s, size_t i)
{
	return s[i] >= '0' && s[i] <= '9' ? s[i] - '0' : -1;
}

int mh_rfc3339(const char *s, size_t n, mh_instant *out)
{
	if (n < 19)
		return -1;
	int v[14];
	static const size_t pos[14] = {0, 1, 2, 3, 5, 6, 8, 9, 11, 12, 14, 15, 17, 18};
	for (int k = 0; k < 14; k++)
		if ((v[k] = dg(s, pos[k])) < 0)
			return -1;
	if (s[4] != '-' || s[7] != '-' || !(s[10] == 'T' || s[10] == 't' || s[10] == ' ') || s[13] != ':' ||
	    s[16] != ':')
		return -1;
	int64_t y = v[0] * 1000 + v[1] * 100 + v[2] * 10 + v[3], mo = v[4] * 10 + v[5], d = v[6] * 10 + v[7];
	int64_t h = v[8] * 10 + v[9], mi = v[10] * 10 + v[11], se = v[12] * 10 + v[13];
	if (!valid_date(y, mo, d))
		return -1;
	int64_t nano = 0;
	bool intercalaire = se == 60;
	if (intercalaire)
		se = 59;
	size_t i = 19;
	if (i < n && s[i] == '.') {
		i++;
		int64_t f = 0;
		size_t k = 0;
		while (i < n && k < 9 && s[i] >= '0' && s[i] <= '9') {
			f = f * 10 + (s[i++] - '0');
			k++;
		}
		if (k == 0)
			return -1;
		for (size_t j = k; j < 9; j++)
			f *= 10;
		while (i < n && s[i] >= '0' && s[i] <= '9')
			i++;
		nano += f;
	}
	/* horodate (time) : une seconde intercalaire est lue 59,999999999, fraction ignorée. */
	if (intercalaire)
		nano = 999999999;
	if (h > 23 || mi > 59 || se > 59)
		return -1;
	/* Décalage : Z, ou ±HH:MM (− U+2212 accepté), heures < 24 */
	int64_t off;
	if (i < n && (s[i] == 'Z' || s[i] == 'z')) {
		off = 0;
		i++;
	} else {
		bool neg;
		if (i < n && s[i] == '+') {
			neg = false;
			i++;
		} else if (i < n && s[i] == '-') {
			neg = true;
			i++;
		} else if (n - i >= 3 && !memcmp(s + i, "\xe2\x88\x92", 3)) {
			neg = true;
			i += 3;
		} else {
			return -1;
		}
		if (n - i < 2 || dg(s, i) < 0 || dg(s, i + 1) < 0)
			return -1;
		int64_t oh = dg(s, i) * 10 + dg(s, i + 1);
		i += 2;
		if (i >= n || s[i] != ':')
			return -1;
		i++;
		if (n - i < 2 || dg(s, i) < 0 || dg(s, i + 1) < 0 || dg(s, i) > 5)
			return -1;
		int64_t om = dg(s, i) * 10 + dg(s, i + 1);
		i += 2;
		off = oh * 3600 + om * 60;
		if (off >= 86400)
			return -1;
		if (neg)
			off = -off;
	}
	if (i != n)
		return -1;
	out->s = days_from_civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se - off;
	out->ns = nano;
	return 0;
}

/* Microsecondes depuis 1970 telles que sqlx les envoie : num_microseconds de la durée depuis
 * 2000-01-01 (chrono : tronquée vers zéro), remise en référence 1970. */
int64_t mh_instant_us(mh_instant t)
{
	const int64_t e2000 = 946684800;
	int64_t rel = t.s - e2000, n = t.ns;
	/* durée normalisée : secondes et nanosecondes dans [0, 1e9) */
	rel += n / 1000000000;
	n %= 1000000000;
	int64_t us;
	if (rel < 0 && n > 0)
		us = (rel + 1) * 1000000 + (n - 1000000000) / 1000;
	else
		us = rel * 1000000 + n / 1000;
	return us + e2000 * 1000000;
}

int mh_pg_ts_us(const char *s, int64_t *us)
{
	size_t n = strlen(s);
	if (n < 19 || s[4] != '-' || s[7] != '-' || s[10] != ' ' || s[13] != ':' || s[16] != ':')
		return -1;
	mh_instant ins;
	/* même forme que RFC 3339 avec une espace ; décalage « +00 » complété en « +00:00 » */
	char t[64];
	size_t k = 19;
	while (k < n && (s[k] == '.' || (s[k] >= '0' && s[k] <= '9')))
		k++;
	if (n - k == 3 && (s[k] == '+' || s[k] == '-'))
		snprintf(t, sizeof t, "%.*s:00", (int)n, s);
	else
		snprintf(t, sizeof t, "%s", s);
	if (mh_rfc3339(t, strlen(t), &ins) != 0)
		return -1;
	*us = ins.s * 1000000 + ins.ns / 1000; /* PostgreSQL : microsecondes exactes */
	return 0;
}

/* Instant en µs (DateTime<Utc> encodé par sqlx, tronqué à la microseconde) en texte ISO. */
static void ts_text(int64_t us, char out[96])
{
	int64_t s = us >= 0 ? us / 1000000 : -((-us + 999999) / 1000000);
	int64_t f = us - s * 1000000;
	int64_t days = s >= 0 ? s / 86400 : -((-s + 86399) / 86400);
	int64_t r = s - days * 86400;
	int64_t y, m, d;
	civil_from_days(days, &y, &m, &d);
	snprintf(out, 96, "%04" PRId64 "-%02" PRId64 "-%02" PRId64 "T%02" PRId64 ":%02" PRId64 ":%02" PRId64
		 ".%06" PRId64 "Z",
		 y, m, d, r / 3600, r / 60 % 60, r % 60, f);
}

/* DateTime::<Utc>::to_rfc3339 (SecondsFormat::AutoSi) : 0, 3, 6 ou 9 décimales, « +00:00 ». */
static void rfc3339_text(mh_instant t, char out[96])
{
	int64_t s = t.s, ns = t.ns;
	int64_t days = s >= 0 ? s / 86400 : -((-s + 86399) / 86400);
	int64_t r = s - days * 86400;
	int64_t y, m, d;
	civil_from_days(days, &y, &m, &d);
	char frac[16] = "";
	if (ns % 1000000000 != 0) {
		int64_t f = ns % 1000000000;
		if (f % 1000000 == 0)
			snprintf(frac, sizeof frac, ".%03" PRId64, f / 1000000);
		else if (f % 1000 == 0)
			snprintf(frac, sizeof frac, ".%06" PRId64, f / 1000);
		else
			snprintf(frac, sizeof frac, ".%09" PRId64, f);
	}
	snprintf(out, 96, "%04" PRId64 "-%02" PRId64 "-%02" PRId64 "T%02" PRId64 ":%02" PRId64 ":%02" PRId64 "%s+00:00",
		 y, m, d, r / 3600, r / 60 % 60, r % 60, frac);
}

static mh_instant now_instant(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (mh_instant){(int64_t)ts.tv_sec, (int64_t)ts.tv_nsec};
}

/* ------------------------------------------------------------------ fonctions pures */

static bool starts(const char *s, size_t n, const char *p)
{
	size_t l = strlen(p);
	return n >= l && !memcmp(s, p, l);
}

const char *mh_session_kind(const char *kind, size_t kl, const char *ua, size_t ual, bool has_ua,
			    const char *mp, size_t mpl, bool has_mp, const char *user, size_t ul)
{
	bool internal = has_ua && starts(ua, ual, "NTRIP RtkcHub-internal");
	bool vbsd = has_ua && starts(ua, ual, "NTRIP vbs-engine");
	bool client = kl == 6 && !memcmp(kind, "client", 6);
	bool upstream = kl == 14 && !memcmp(kind, "source_fetcher", 14) && has_mp && memchr(mp, '/', mpl);
	/* Le moteur VBS se connecte avec le compte de service quand son mot de passe est réglé : son agent passe
	 * d'abord, sinon ses flux ne seraient plus comptés. */
	if (vbsd && client)
		return "vbsd";
	if (client && (internal || (user && ul == sizeof MH_RC_SERVICE - 1 && !memcmp(user, MH_RC_SERVICE, ul))))
		return "hub";
	if (upstream)
		return "vbs_upstream";
	return nullptr; /* le genre du caster tel quel */
}

#define A_WGS84 6378137.0
#define F_WGS84 (1.0 / 298.257223563)
#define E2_WGS84 (F_WGS84 * (2.0 - F_WGS84))
/* f64::to_degrees : self * 57.2957795130823208767981548141051703 */
#define DEG 57.2957795130823208767981548141051703

void mh_ecef_to_llh(double x, double y, double z, double *lat, double *lon, double *h)
{
	double lo = atan2(y, x);
	double r = sqrt(x * x + y * y);
	double la = atan2(z, r * (1.0 - E2_WGS84));
	double hh = 0.0;
	for (int k = 0; k < 10; k++) {
		double s = sin(la);
		double nn = A_WGS84 / sqrt(1.0 - E2_WGS84 * s * s);
		hh = r / cos(la) - nn;
		double nl = atan2(z, r * (1.0 - E2_WGS84 * nn / (nn + hh)));
		if (fabs(nl - la) < 1e-13) {
			la = nl;
			break;
		}
		la = nl;
	}
	*lat = la * DEG;
	*lon = lo * DEG;
	*h = hh;
}

void mh_str_fields(const char *line, size_t n, mh_buf *identifier, mh_buf *network, mh_buf *country)
{
	size_t a, l;
	mh_trim_unicode(line, n, &a, &l);
	const char *s = line + a;
	/* champs séparés par « ; » */
	const char *f[9] = {nullptr};
	size_t fl[9] = {0}, nf = 0, start = 0;
	for (size_t i = 0; i <= l; i++)
		if (i == l || s[i] == ';') {
			if (nf < 9) {
				f[nf] = s + start;
				fl[nf] = i - start;
			}
			nf++;
			start = i + 1;
		}
	if (nf < 12 || fl[0] != 3 || memcmp(f[0], "STR", 3) != 0)
		return;
	mh_buf_put(identifier, f[2], fl[2]);
	mh_buf_put(network, f[7], fl[7]);
	mh_buf_put(country, f[8], fl[8]);
}

/* ------------------------------------------------------------------ état */

void mh_poller_init(mh_poller *p, const mh_config *cfg, struct mh_db_pool *pool)
{
	*p = (mh_poller){0};
	p->cfg = cfg;
	p->pool = pool;
	p->virt_last = -1;
}

static void ipf_free(mh_ip_flags *f)
{
	for (size_t i = 0; i < f->n; i++)
		free(f->ips[i]);
	free(f->ips);
	f->ips = nullptr;
	f->n = 0;
}

static void watched_free(mh_watched *w);

void mh_poller_free(mh_poller *p)
{
	for (size_t i = 0; i < p->nrv; i++)
		watched_free(p->rv[i]);
	free(p->rv);
	free(p->prev);
	mh_muette_free(&p->muette);
	ipf_free(&p->multi);
	ipf_free(&p->reco);
	*p = (mh_poller){0};
}

/* Table ouverte, capacité puissance de deux, à moitié pleine au plus.
 * Le bit d'occupation laisse tous les numéros de session utilisables. */
static size_t prev_depart(int64_t id, size_t masque)
{
	uint64_t x = (uint64_t)id;
	x ^= x >> 32;
	x *= UINT64_C(0x9e3779b97f4a7c15);
	return (size_t)(x ^ (x >> 32)) & masque;
}

static size_t prev_case(const mh_prev_bytes *v, size_t cap, int64_t id)
{
	size_t i = prev_depart(id, cap - 1);
	for (;;) {
#ifdef MH_ESSAI_SESSIONS
		acces_prev++;
#endif
		if (!v[i].occupe || v[i].id == id)
			return i;
		i = (i + 1) & (cap - 1);
	}
}

static mh_prev_bytes *prev_get(mh_poller *p, int64_t id)
{
	if (!p->capprev)
		return nullptr;
	mh_prev_bytes *e = &p->prev[prev_case(p->prev, p->capprev, id)];
	return e->occupe ? e : nullptr;
}

static int prev_set(mh_poller *p, int64_t id, int64_t rx, int64_t tx)
{
	size_t i = p->capprev ? prev_case(p->prev, p->capprev, id) : 0;
	if (!p->capprev || (!p->prev[i].occupe && p->nprev >= p->capprev / 2)) {
		if (p->capprev > SIZE_MAX / 2)
			return -1;
		size_t cap = p->capprev ? p->capprev * 2 : 64;
		mh_prev_bytes *v = calloc(cap, sizeof *v);
		if (!v)
			return -1;
		for (size_t j = 0; j < p->capprev; j++)
			if (p->prev[j].occupe)
				v[prev_case(v, cap, p->prev[j].id)] = p->prev[j];
		free(p->prev);
		p->prev = v;
		p->capprev = cap;
		i = prev_case(v, cap, id);
	}
	if (!p->prev[i].occupe)
		p->nprev++;
	p->prev[i] = (mh_prev_bytes){.id = id, .rx = rx, .tx = tx, .occupe = true};
	return 0;
}

static void prev_remove(mh_poller *p, int64_t id)
{
	if (!p->capprev)
		return;
	size_t trou = prev_case(p->prev, p->capprev, id);
	if (!p->prev[trou].occupe)
		return;
	/* Décaler uniquement les entrées dont la recherche passe par la case
	 * libérée. Les distances sont circulaires, y compris au retour à zéro. */
	size_t masque = p->capprev - 1;
	for (size_t i = (trou + 1) & masque; p->prev[i].occupe; i = (i + 1) & masque) {
#ifdef MH_ESSAI_SESSIONS
		acces_prev++;
#endif
		size_t depart = prev_depart(p->prev[i].id, masque);
		if (((trou - depart) & masque) < ((i - depart) & masque)) {
			p->prev[trou] = p->prev[i];
			trou = i;
		}
	}
	p->prev[trou].occupe = false;
	p->nprev--;
}

/* ------------------------------------------------------------------ requêtes */

static bool has_nul(mh_ostr s)
{
	return s.p && memchr(s.p, 0, s.n) != nullptr;
}

/* Texte facultatif terminé par un zéro (copie), ou nullptr. */
static char *odup(mh_ostr s)
{
	return s.p ? strndup(s.p, s.n) : nullptr;
}

static void i64s(int64_t v, char out[32])
{
	snprintf(out, 32, "%" PRId64, v);
}

static void f64s(double d, char out[40])
{
	snprintf(out, 40, "%.17g", d);
}

/* Erreur de base : message dans err, -1. */
static int dberr(PGresult *r, const char *what, char *err, size_t el)
{
	snprintf(err, el, "%s : %s", what, r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	return -1;
}

/* rover_watch::upsert_flag (sans session) */
static int upsert_ip_flag(mh_db *db, const char *ip, const char *code, const char *level, const char *msg,
			  json_t *details, char *err, size_t el)
{
	mh_buf d;
	mh_buf_init(&d, 0);
	if (mh_json_dump(details, &d) != 0) {
		mh_buf_free(&d);
		snprintf(err, el, "mémoire");
		return -1;
	}
	const char *v[6] = {nullptr, ip, code, level, msg, d.data};
	PGresult *r = mh_q(db,
			   "INSERT INTO rover_flags (session_id, ip, code, level, message, details) VALUES ($1, $2, $3, $4, $5, $6)\n"
			   "         ON CONFLICT (code, COALESCE(session_id, 0), COALESCE(ip, '')) WHERE closed_at IS NULL\n"
			   "         DO UPDATE SET last_seen_at = now(), level = EXCLUDED.level, message = EXCLUDED.message, details = EXCLUDED.details\n"
			   "         RETURNING (xmax = 0)",
			   6, v, nullptr);
	mh_buf_free(&d);
	if (!mh_db_ok(r))
		return dberr(r, "signalement", err, el);
	bool inserted = PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	PQclear(r);
	if (inserted) {
		char at[96];
		rfc3339_text(now_instant(), at);
		mh_notify_event(db, json_pack("{s:s, s:s, s:s, s:s, s:n, s:s, s:n, s:s}", "type", "rover_flag", "code", code,
					      "level", level, "message", msg, "session_id", "ip", ip, "mountpoint", "at",
					      at));
	}
	return 0;
}

typedef struct {
	char *ip;
	int64_t n;
} ipcount;

/* RoverWatch::sync_ip_flags */
static int sync_ip_flags(mh_db *db, mh_ip_flags *st, const char *code, const char *level, ipcount *flags,
			 size_t nf, bool multi, uint64_t max, char *err, size_t el)
{
	if (nf == 0 && st->synced && st->n == 0)
		return 0;
	for (size_t i = 0; i < nf; i++) {
		char msg[600];
		json_t *det;
		if (multi) {
			snprintf(msg, sizeof msg,
				 "%" PRId64 " sessions simultanées depuis cette adresse (au-delà de %" PRIu64
				 ") : identifiants partagés, robot, ou opérateur mobile qui partage ses adresses (CGNAT)",
				 flags[i].n, max);
			det = json_pack("{s:I}", "sessions", (json_int_t)flags[i].n);
		} else {
			snprintf(msg, sizeof msg,
				 "%" PRId64 " connexions en 10 minutes depuis cette adresse : client qui se reconnecte en boucle",
				 flags[i].n);
			det = json_pack("{s:I}", "sessions_10min", (json_int_t)flags[i].n);
		}
		int rc = upsert_ip_flag(db, flags[i].ip, code, level, msg, det, err, el);
		json_decref(det);
		if (rc != 0)
			return -1;
	}
	char **ips = nf ? calloc(nf, sizeof *ips) : nullptr;
	size_t *lens = nf ? calloc(nf, sizeof *lens) : nullptr;
	if (nf && (!ips || !lens)) {
		free(ips);
		free(lens);
		snprintf(err, el, "mémoire");
		return -1;
	}
	for (size_t i = 0; i < nf; i++) {
		ips[i] = flags[i].ip;
		lens[i] = strlen(flags[i].ip);
	}
	mh_buf arr;
	mh_buf_init(&arr, 0);
	mh_pg_text_array(ips, lens, nf, &arr);
	free(lens);
	const char *v[2] = {code, arr.data ? arr.data : "{}"};
	const unsigned types[2] = {0, MH_OID_TEXT_ARRAY};
	PGresult *r = mh_buf_failed(&arr) ? nullptr
					   : mh_qt(db,
						   "UPDATE rover_flags SET closed_at = now() WHERE closed_at IS NULL AND session_id IS NULL AND code = $1 AND NOT (ip = ANY($2))",
						   2, v, nullptr, types);
	mh_buf_free(&arr);
	if (!mh_db_ok(r)) {
		free(ips);
		return dberr(r, "signalements par adresse", err, el);
	}
	PQclear(r);
	/* adresses gardées pour le tour suivant */
	for (size_t i = 0; i < st->n; i++)
		free(st->ips[i]);
	free(st->ips);
	st->ips = ips;
	st->n = nf;
	for (size_t i = 0; i < nf; i++)
		flags[i].ip = nullptr; /* propriété transférée */
	st->synced = true;
	return 0;
}

/* ------------------------------------------------------------------ collecte des sessions */

typedef struct {
	const char *mp; /* pointe dans la valeur /net, ou dans vbs_key */
	size_t len;
	int64_t rx, tx;
	int32_t clients;
} traffic_e;

typedef struct {
	traffic_e *v;
	size_t n, cap;
} traffic_t;

static traffic_e *traffic_at(traffic_t *t, const char *mp, size_t len)
{
	if (t->n == t->cap) {
		size_t nc = t->cap ? t->cap * 2 : 16;
		traffic_e *nv = realloc(t->v, nc * sizeof *nv);
		if (!nv)
			return nullptr;
		t->v = nv;
		t->cap = nc;
	}
	t->v[t->n] = (traffic_e){mp, len, 0, 0, 0};
	return &t->v[t->n++];
}

/* rover_devices::is_hub_user */
static bool hub_user(mh_ostr u)
{
	if (!u.p || u.n < 23 || !(starts(u.p, u.n, "rv-") || starts(u.p, u.n, "ws-")))
		return false;
	for (size_t i = 3; i < u.n; i++) {
		unsigned char c = (unsigned char)u.p[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
			return false;
	}
	return true;
}

/* Index de la dernière session de ce numéro (HashMap du Rust : la dernière gagne). */
static ssize_t last_of(const mh_cnet *net, int64_t id)
{
	/* mh_mapi_net fournit un tri stable par numéro. Borne supérieure
	 * pour retrouver la dernière session même en cas de doublon. */
	size_t a = 0, b = net->n;
	while (a < b) {
		size_t m = a + (b - a) / 2;
#ifdef MH_ESSAI_SESSIONS
		comparaisons++;
#endif
		if (net->v[m].id <= id)
			a = m + 1;
		else
			b = m;
	}
	return a && net->v[a - 1].id == id ? (ssize_t)(a - 1) : -1;
}

static int cmp_str(const void *a, const void *b)
{
	const mh_ostr *x = a, *y = b;
	size_t m = x->n < y->n ? x->n : y->n;
	int c = memcmp(x->p, y->p, m);
	return c ? c : (x->n > y->n) - (x->n < y->n);
}

static int comparer_volumes(const void *a, const void *b)
{
	const traffic_e *x = a, *y = b;
	return cmp_str(&(mh_ostr){x->mp, x->len}, &(mh_ostr){y->mp, y->len});
}

/* Une contribution au plus par connexion. Trier une fois, puis réunir les
 * noms identiques sans reparcourir toutes les bases pour chaque rover. */
static void reunir_volumes(traffic_t *t)
{
	if (t->n < 2)
		return;
	qsort(t->v, t->n, sizeof *t->v, comparer_volumes);
	size_t j = 0;
	for (size_t i = 1; i < t->n; ++i) {
		if (comparer_volumes(&t->v[i], &t->v[j]))
			t->v[++j] = t->v[i];
		else {
			t->v[j].rx += t->v[i].rx;
			t->v[j].tx += t->v[i].tx;
			t->v[j].clients += t->v[i].clients;
		}
	}
	t->n = j + 1;
}

/* Les noms empruntent la mémoire du résultat SQL. Ne pas dépendre
 * de sa collation. En cas de manque de mémoire, garder le parcours direct. */
static mh_ostr *index_bases(const PGresult *r)
{
	int n = PQntuples(r);
	mh_ostr *v = n ? calloc((size_t)n, sizeof *v) : nullptr;
	if (v) {
		for (int i = 0; i < n; i++)
			v[i] = (mh_ostr){PQgetvalue(r, i, 0), (size_t)PQgetlength(r, i, 0)};
		qsort(v, (size_t)n, sizeof *v, cmp_str);
	}
	return v;
}

static bool base_connue(const PGresult *r, const mh_ostr *index, mh_ostr mp)
{
	if (!mp.p)
		return false;
	if (index)
		return bsearch(&mp, index, (size_t)PQntuples(r), sizeof *index, cmp_str) != nullptr;
	for (int i = 0; i < PQntuples(r); i++)
		if ((size_t)PQgetlength(r, i, 0) == mp.n && !memcmp(PQgetvalue(r, i, 0), mp.p, mp.n))
			return true;
	return false;
}

static bool ostr_eq(mh_ostr a, const char *b)
{
	return a.p && a.n == strlen(b) && !memcmp(a.p, b, a.n);
}

/* vbs::track_probes : état VBS des rovers de contrôle d'après leur session du caster. */
static int track_probes(mh_poller *p, mh_db *db, const mh_cnet *net, char *err, size_t el)
{
	if (!mh_vbs_actif(db, p->cfg))
		return 0;
	PGresult *r = mh_q(db, SQL_VBS_PROBES, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		dberr(r, "sondes", err, el);
		return -1;
	}
	int rc = 0;
	const char *vmp = p->cfg->vbs_mountpoint ? p->cfg->vbs_mountpoint : "";
	for (int i = 0; i < PQntuples(r) && rc == 0; i++) {
		double lat = strtod(PQgetvalue(r, i, 1), nullptr), lon = strtod(PQgetvalue(r, i, 2), nullptr);
		const mh_cnet_session *s = nullptr;
		for (size_t k = 0; k < net->n && !s; k++) {
			const mh_cnet_session *x = &net->v[k];
			static const char ua[] = "NTRIP RtkcHub-internal";
			if (ostr_eq(x->kind, "client") && ostr_eq(x->mountpoint, vmp) && x->user_agent.p &&
			    x->user_agent.n >= sizeof ua - 1 && !memcmp(x->user_agent.p, ua, sizeof ua - 1) &&
			    x->has_position && gc_haversine_km(x->lat, x->lon, lat, lon) < 0.02)
				s = x;
		}
		const char *active = nullptr;
		char *served = nullptr;
		if (s) {
			bool a = s->has_vbs && s->vbs_active;
			active = a ? "t" : "f";
			if (!a && s->virtual_mountpoint.p && !(served = strndup(s->virtual_mountpoint.p, s->virtual_mountpoint.n))) {
				snprintf(err, el, "mémoire");
				rc = -1;
				break;
			}
		}
		const char *v[3] = {PQgetvalue(r, i, 0), active, served};
		static const unsigned t[3] = {MH_OID_INT8, MH_OID_BOOL, MH_OID_TEXT};
		PGresult *u = mh_qt(db, SQL_VBS_PROBE_UPDATE, 3, v, nullptr, t);
		if (!mh_db_ok(u)) {
			dberr(u, "sonde", err, el);
			rc = -1;
		} else {
			PQclear(u);
		}
		free(served);
	}
	PQclear(r);
	return rc;
}

/* Bases « VPN obligatoire » : une source arrivée hors du tunnel est coupée (poll_sessions). */
static int vpn_outside(mh_poller *p, mh_db *db, const mh_cnet *net, char *err, size_t el)
{
	mh_vpn vpn;
	mh_vpn_from_env(&vpn);
	if (!vpn.enabled)
		return 0;
	PGresult *r = mh_q(db, SQL_VPN_REQUIRED, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		dberr(r, "bases VPN", err, el);
		return -1;
	}
	mh_ostr *noms = index_bases(r);
	for (size_t k = 0; k < net->n; k++) {
		const mh_cnet_session *s = &net->v[k];
		if (!ostr_eq(s->kind, "source") || !s->mountpoint.p || !s->ip.p)
			continue;
		bool req = base_connue(r, noms, s->mountpoint);
		if (!req || memchr(s->ip.p, 0, s->ip.n) || memchr(s->mountpoint.p, 0, s->mountpoint.n))
			continue;
		char ip[128], key[256], msg[256];
		snprintf(ip, sizeof ip, "%.*s", (int)(s->ip.n < 120 ? s->ip.n : 120), s->ip.p);
		snprintf(key, sizeof key, "vpn:outside:%.*s", (int)(s->mountpoint.n < 200 ? s->mountpoint.n : 200), s->mountpoint.p);
		if (s->ip.n < 120 && mh_vpn_contains(&vpn, ip)) {
			(void)!mh_alert_resolve(db, key);
		} else {
			json_t *res = nullptr;
			char e2[256];
			if (mh_mapi_drop(p->cfg, s->id, &res, e2, sizeof e2) == 0)
				json_decref(res);
			/* adresse abrégée dans l'alerte (audit de conservation, décision D4) */
			char abr[MH_IP_TRONQUEE_MAX];
			mh_ip_tronquee(ip, strlen(ip), abr);
			snprintf(msg, sizeof msg, "source refusée hors tunnel depuis %s", abr);
			(void)!mh_alert_raise_mp(db, key, "warning", "vpn", key + 12, msg);
		}
	}
	free(noms);
	PQclear(r);
	return 0;
}

/* Contrôles des rovers coupés (table rover_controls, propre au hub C ; sans ligne : allumé). En
 * cas d'échec de lecture, le masque du tour précédent est gardé. */
static void lire_controles(mh_poller *p, mh_db *db)
{
	PGresult *r = mh_q(db, "SELECT code FROM rover_controls WHERE NOT enabled", 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		mh_warn("contrôles des rovers : lecture impossible, réglage précédent gardé");
		return;
	}
	uint32_t m = 0;
	for (int i = 0; i < PQntuples(r); i++) {
		const char *code = PQgetvalue(r, i, 0);
		int k = mh_rc_indice(code, strlen(code));
		if (k >= 0)
			m |= UINT32_C(1) << k;
	}
	PQclear(r);
	p->rc_coupes = m;
}

/* RoverWatch::per_ip : sessions simultanées et reconnexions en rafale, par adresse. */
static int per_ip(mh_poller *p, mh_db *db, mh_ostr *ips, size_t nips, int64_t now_ms, char *err, size_t el)
{
	ipcount *flags = nips ? calloc(nips, sizeof *flags) : nullptr;
	size_t nf = 0;
	int rc = -1;
	if (nips && !flags) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	if (nips) /* /net vide : ips vaut nullptr (qsort exige un tableau) */
		qsort(ips, nips, sizeof *ips, cmp_str);
	for (size_t i = 0; i < nips;) {
		size_t j = i;
		while (j < nips && !cmp_str(&ips[i], &ips[j]))
			j++;
		if ((uint64_t)(j - i) > p->cfg->rover_max_sessions_per_ip && !mh_rc_coupe(p->rc_coupes, "sessions_multiples")) {
			if (!(flags[nf].ip = strndup(ips[i].p, ips[i].n)))
				goto out;
			flags[nf++].n = (int64_t)(j - i);
		}
		i = j;
	}
	if (sync_ip_flags(db, &p->multi, "sessions_multiples", "info", flags, nf, true,
			  p->cfg->rover_max_sessions_per_ip, err, el) != 0)
		goto out;
	if (now_ms - p->last_reconnect_check_ms >= 60000) {
		p->last_reconnect_check_ms = now_ms;
		char mx[32];
		i64s(p->cfg->rover_max_reconnects, mx);
		const char *v[1] = {mx};
		PGresult *r = mh_q(db,
				   "SELECT ip, count(*) FROM sessions WHERE kind = 'client' AND ip IS NOT NULL\n"
				   "                   AND started_at > now() - interval '10 minutes' GROUP BY ip HAVING count(*) > $1",
				   1, v, nullptr);
		if (!mh_db_ok(r)) {
			dberr(r, "reconnexions", err, el);
			goto out;
		}
		/* Contrôle coupé : aucune adresse retenue, les signalements ouverts sont fermés. */
		size_t nr = mh_rc_coupe(p->rc_coupes, "reconnexions") ? 0 : (size_t)PQntuples(r);
		ipcount *rf = nr ? calloc(nr, sizeof *rf) : nullptr;
		bool ok = !nr || rf;
		for (size_t i = 0; ok && i < nr; i++) {
			ok = (rf[i].ip = strdup(PQgetvalue(r, (int)i, 0))) != nullptr;
			rf[i].n = mh_db_i64(r, (int)i, 1);
		}
		PQclear(r);
		int s = ok ? sync_ip_flags(db, &p->reco, "reconnexions", "warning", rf, nr, false, 0, err, el) : -1;
		for (size_t i = 0; i < nr; i++)
			free(rf[i].ip);
		free(rf);
		if (s != 0)
			goto out;
	}
	rc = 0;
out:
	for (size_t i = 0; i < nf; i++)
		free(flags[i].ip);
	free(flags);
	return rc;
}

/* ------------------------------------------------------------------ suivi des rovers (rover_watch.rs) */

struct mh_watched {
	int64_t caster_id;
	mh_rv_track track;
	int64_t sid;
	char *ip;         /* Option<String> */
	char *mountpoint; /* Option<String> */
	char *software;
	mh_rv_class hint; /* MH_RV_INCONNU : None */
	int64_t last_point_ms, last_write_ms;
	mh_rv_class last_class;
	const char *flags[6]; /* codes écrits au dernier passage */
	size_t nflags;
	int64_t last_flags_write_ms;
	double vbs_s;
	int64_t last_seen_ms;
};

static void watched_free(mh_watched *w)
{
	if (!w)
		return;
	mh_rv_track_free(&w->track);
	free(w->ip);
	free(w->mountpoint);
	free(w->software);
	free(w);
}

/* Même ordre que le relevé, y compris après un départ ou une reconnexion. */
static size_t place_rover(const mh_poller *p, int64_t id)
{
	size_t a = 0, b = p->nrv;
	while (a < b) {
		size_t i = a + (b - a) / 2;
		if (p->rv[i]->caster_id < id)
			a = i + 1;
		else
			b = i;
	}
	return a;
}

/* RoverWatch::forget */
static void rv_forget(mh_poller *p, int64_t caster_id)
{
	size_t i = place_rover(p, caster_id);
	if (i == p->nrv || p->rv[i]->caster_id != caster_id)
		return;
	watched_free(p->rv[i]);
	--p->nrv;
	memmove(p->rv + i, p->rv + i + 1, (p->nrv - i) * sizeof *p->rv);
}

/* `as f32` de Rust (arrondi au plus près, ±inf au-delà), écrit pour le type real de PostgreSQL. */
static void f32s(double d, char out[40])
{
	float f;
	if (isnan(d))
		f = (float)d;
	else if (fabs(d) <= (double)FLT_MAX)
		f = (float)d;
	else if (fabs(d) < 0x1.ffffffp127)
		f = d < 0 ? -FLT_MAX : FLT_MAX;
	else
		f = d < 0 ? -INFINITY : INFINITY;
	if (isnan(f))
		snprintf(out, 40, "NaN");
	else if (isinf(f))
		snprintf(out, 40, f < 0 ? "-Infinity" : "Infinity");
	else
		snprintf(out, 40, "%.9g", (double)f); /* 9 chiffres : relu en le même réel 32 bits */
}

/* `as i16` (troncature) */
static void i16s(int64_t v, char out[32])
{
	i64s((int64_t)(int16_t)(uint16_t)(uint64_t)v, out);
}

/* `as i32` (troncature) */
static void i32s(uint32_t v, char out[32])
{
	i64s((int64_t)(int32_t)v, out);
}

/* DateTime::from_timestamp_millis puis encodage de sqlx : texte, ou faux (None). */
static bool ms_ts(int64_t ms, char out[96])
{
	/* bornes de chrono (années ±262 143) */
	if (ms < -8334632851200000 || ms > 8210298412799999)
		return false;
	ts_text(ms * 1000, out);
	return true;
}

/* rover_watch::upsert_flag : 0 et `inserted`, ou -1. `details` est prêté. */
static int upsert_session_flag(mh_db *db, int64_t sid, const char *ip, const char *mp, const mh_rv_flag *f,
			       char *err, size_t el)
{
	json_t *details = f->details ? json_deep_copy(f->details) : json_null();
	if (!details) {
		snprintf(err, el, "mémoire");
		return -1;
	}
	if (mp && json_is_object(details) && json_object_set_new(details, "mountpoint", json_string(mp)) != 0) {
		json_decref(details);
		snprintf(err, el, "mémoire");
		return -1;
	}
	mh_buf d;
	mh_buf_init(&d, 0);
	int rc = mh_json_dump(details, &d);
	json_decref(details);
	if (rc != 0) {
		mh_buf_free(&d);
		snprintf(err, el, "mémoire");
		return -1;
	}
	char ids[32];
	i64s(sid, ids);
	const char *v[6] = {ids, ip, f->code, f->level, f->message, d.data};
	PGresult *r = mh_q(db, SQL_RW_UPSERT_FLAG, 6, v, nullptr);
	mh_buf_free(&d);
	if (!mh_db_ok(r))
		return dberr(r, "signalement", err, el);
	bool inserted = PQntuples(r) == 1 && mh_db_bool(r, 0, 0);
	PQclear(r);
	if (inserted) {
		char at[96];
		rfc3339_text(now_instant(), at);
		mh_notify_event(db, json_pack("{s:s, s:s, s:s, s:s, s:I, s:o, s:o, s:s}", "type", "rover_flag", "code",
					      f->code, "level", f->level, "message", f->message, "session_id",
					      (json_int_t)sid, "ip", ip ? json_string(ip) : json_null(), "mountpoint",
					      mp ? json_string(mp) : json_null(), "at", at));
	}
	return 0;
}

/* RoverWatch::observe : un tour pour une session client ; `sid` : numéro de la session en base. */
static int rv_observe(mh_poller *p, mh_db *db, const mh_cnet_session *s, int64_t sid, int64_t started_ms,
		      int64_t now_ms, char *err, size_t el)
{
	size_t place = place_rover(p, s->id);
	mh_watched *w = place < p->nrv && p->rv[place]->caster_id == s->id ? p->rv[place] : nullptr;
	if (!w) {
		if (p->nrv == p->caprv) {
			size_t nc = p->caprv ? p->caprv * 2 : 32;
			mh_watched **nv = realloc(p->rv, nc * sizeof *nv);
			if (!nv)
				goto nomem;
			p->rv = nv;
			p->caprv = nc;
		}
		if (!(w = calloc(1, sizeof *w)))
			goto nomem;
		mh_buf sw;
		mh_buf_init(&sw, 0);
		mh_rv_software(s->user_agent.p, s->user_agent.n, &sw, &w->hint);
		w->software = mh_buf_failed(&sw) ? nullptr : mh_buf_steal(&sw, nullptr);
		mh_buf_free(&sw);
		w->ip = odup(s->ip);
		if (!w->software || (s->ip.p && !w->ip)) {
			watched_free(w);
			goto nomem;
		}
		mh_rv_track_init(&w->track, started_ms);
		w->caster_id = s->id;
		w->last_class = MH_RV_INCONNU;
		w->last_seen_ms = now_ms;
		memmove(p->rv + place + 1, p->rv + place, (p->nrv - place) * sizeof *p->rv);
		p->rv[place] = w;
		p->nrv++;
	}
	w->sid = sid;
	if (s->has_vbs && s->vbs_active) {
		double dt = (double)(now_ms - w->last_seen_ms) / 1000.0;
		w->vbs_s += dt < 0.0 ? 0.0 : dt > 60.0 ? 60.0 : dt;
	}
	w->last_seen_ms = now_ms;
	free(w->mountpoint);
	w->mountpoint = odup(s->virtual_mountpoint.p ? s->virtual_mountpoint : s->mountpoint);
	if ((s->virtual_mountpoint.p || s->mountpoint.p) && !w->mountpoint)
		goto nomem;

	int64_t count = s->has_gga ? s->gga_count : 0, bad = s->has_gga ? s->gga_bad_count : 0;
	int64_t prev = w->track.gga_count;
	mh_rv_counts(&w->track, now_ms, count, bad);
	bool new_sample = false;
	mh_rv_sample smp = {0};
	if (count > prev && s->has_position && s->has_gga && s->has_quality) {
		mh_instant d;
		int64_t t_ms = now_ms;
		if (s->gga_date.p && mh_rfc3339(s->gga_date.p, s->gga_date.n, &d) == 0)
			t_ms = d.s * 1000 + d.ns / 1000000;
		smp = (mh_rv_sample){.t_ms = t_ms,
				     .lat = s->lat,
				     .lon = s->lon,
				     .has_alt = s->has_alt,
				     .alt = s->alt,
				     .quality = s->quality,
				     .has_nsats = s->has_nsats,
				     .nsats = s->nsats,
				     .has_hdop = s->has_hdop,
				     .hdop = s->hdop,
				     .has_diff_age = s->has_diff_age,
				     .diff_age = s->diff_age};
		smp.has_utc = s->gga_utc.p && mh_rv_parse_utc(s->gga_utc.p, s->gga_utc.n, &smp.utc_s);
		double jv;
		mh_rv_push(&w->track, &smp, &jv);
		new_sample = true;
	}
	if (s->has_distance) {
		w->track.distance_max_km = w->track.has_distance_max ? fmax(w->track.distance_max_km, s->distance_km)
								     : s->distance_km;
		w->track.has_distance_max = true;
	}
	mh_rv_class cls;
	double conf, speed = 0.0;
	if (mh_rv_classify(&w->track, now_ms, w->hint, &cls, &conf) != 0 || w->track.oom)
		goto nomem;
	bool has_speed = mh_rv_current_speed(&w->track, &speed);
	if (has_speed && speed < MH_RV_JUMP_SPEED_MS)
		w->track.max_speed_ms = fmax(w->track.max_speed_ms, speed);

	/* point GGA enrichi : un par minute et par session au plus, et seulement si l'administrateur garde
	 * les traces des rovers (conservation.h : aucune par défaut, rien n'est écrit) */
	bool point = new_sample && now_ms - w->last_point_ms >= 60000;
	if (point) {
		w->last_point_ms = now_ms;
		int32_t traces_h;
		mh_traces_origine traces_o;
		bool traces_ill;
		if (mh_db_traces_rovers(db, &traces_h, &traces_o, &traces_ill, err, el) != 0)
			return -1;
		point = traces_h > 0;
	}
	if (point) {
		char ids[32], lat[40], lon[40], alt[40], q[32], ns[32], hd[40], da[40], sp[40];
		i64s(sid, ids);
		f64s(smp.lat, lat);
		f64s(smp.lon, lon);
		f64s(smp.alt, alt);
		i16s(smp.quality, q);
		i16s(smp.nsats, ns);
		f32s(smp.hdop, hd);
		f32s(smp.diff_age, da);
		f32s(speed, sp);
		const char *v[10] = {ids,
				     lat,
				     lon,
				     w->mountpoint,
				     smp.has_alt ? alt : nullptr,
				     q,
				     smp.has_nsats ? ns : nullptr,
				     smp.has_hdop ? hd : nullptr,
				     smp.has_diff_age ? da : nullptr,
				     has_speed ? sp : nullptr};
		PGresult *r = mh_q(db, SQL_RW_GGA_POINT, 10, v, nullptr);
		if (!mh_db_ok(r))
			return dberr(r, "point GGA", err, el);
		PQclear(r);
	}

	/* résumé de session : toutes les 15 s, ou dès que la classe change */
	if (now_ms - w->last_write_ms >= 15000 || cls != w->last_class) {
		w->last_write_ms = now_ms;
		w->last_class = cls;
		const mh_rv_track *t = &w->track;
		const mh_rv_sample *last = mh_rv_last(t);
		json_t *csj = json_object();
		if (!csj)
			goto nomem;
		for (int k = 0; k < MH_RV_NCLASS; k++)
			if (t->cs_has[k]) {
				double v = round(t->cs[k]);
				json_t *x = isfinite(v) ? json_real(v) : json_null();
				if (json_object_set_new(csj, mh_rv_class_str((mh_rv_class)k), x) != 0) {
					json_decref(csj);
					goto nomem;
				}
			}
		mh_buf cs;
		mh_buf_init(&cs, 0);
		int jr = mh_json_dump(csj, &cs);
		json_decref(csj);
		if (jr != 0) {
			mh_buf_free(&cs);
			goto nomem;
		}
		bool tie;
		double ttff = 0.0;
		bool has_ttff = mh_rv_ttff(t, &ttff);
		char ids[32], conf_s[40], lq[32], ln[32], lh[40], ld[40], la[40], sp[40], gc[32], gb[32], fg[96], ff[96],
			tt[40], tf[40], tfl[40], td[40], ts[40], fl[32], tr[40], mx[40], amin[40], amax[40], dm[40], ju[32],
			vb[40];
		i64s(sid, ids);
		f32s(conf, conf_s);
		if (last) {
			i16s(last->quality, lq);
			i16s(last->nsats, ln);
			f32s(last->hdop, lh);
			f32s(last->diff_age, ld);
			f64s(last->alt, la);
		}
		f32s(speed, sp);
		i64s(t->gga_count, gc);
		i64s(t->gga_bad, gb);
		bool hfg = t->has_first_gga && ms_ts(t->first_gga_ms, fg);
		bool hff = t->has_first_fix && ms_ts(t->first_fix_ms, ff);
		f32s(ttff, tt);
		f32s(t->time_fix_s, tf);
		f32s(t->time_float_s, tfl);
		f32s(t->time_dgnss_s, td);
		f32s(t->time_single_s, ts);
		i32s(t->fix_losses, fl);
		f64s(t->travelled_m, tr);
		f32s(t->max_speed_ms, mx);
		f64s(t->alt_min, amin);
		f64s(t->alt_max, amax);
		f64s(t->distance_max_km, dm);
		i32s(t->jumps, ju);
		f32s(w->vbs_s, vb);
		const char *v[29] = {ids,
				     mh_rv_class_str(cls),
				     conf_s,
				     mh_rv_class_str(mh_rv_dominant(t, &tie)),
				     w->software,
				     last ? lq : nullptr,
				     last && last->has_nsats ? ln : nullptr,
				     last && last->has_hdop ? lh : nullptr,
				     last && last->has_diff_age ? ld : nullptr,
				     last && last->has_alt ? la : nullptr,
				     has_speed ? sp : nullptr,
				     gc,
				     gb,
				     hfg ? fg : nullptr,
				     hff ? ff : nullptr,
				     has_ttff ? tt : nullptr,
				     tf,
				     tfl,
				     td,
				     ts,
				     fl,
				     tr,
				     t->max_speed_ms > 0.0 ? mx : nullptr,
				     t->has_alt_min ? amin : nullptr,
				     t->has_alt_max ? amax : nullptr,
				     t->has_distance_max ? dm : nullptr,
				     ju,
				     cs.data,
				     vb};
		PGresult *r = mh_q(db, SQL_RW_SUMMARY, 29, v, nullptr);
		mh_buf_free(&cs);
		if (!mh_db_ok(r))
			return dberr(r, "résumé du rover", err, el);
		PQclear(r);
		char stamp[96];
		if (last && last->t_ms <= now_ms + 5000 && ms_ts(last->t_ms, stamp)) {
			const char *params[] = {ids, stamp};
			r = mh_q(db, "INSERT INTO rover_derniere_position(session_id,at) VALUES ($1,$2) "
				     "ON CONFLICT(session_id) DO UPDATE SET at=excluded.at "
				     "WHERE rover_derniere_position.at IS DISTINCT FROM excluded.at",
				 2, params, nullptr);
			if (!mh_db_ok(r))
				return dberr(r, "heure GGA", err, el);
			PQclear(r);
		}
	}

	/* signalements de la session : écrits quand ils changent, rafraîchis chaque minute */
	mh_rv_ctx ctx = {.now_ms = now_ms,
			 .source_virtual = s->has_source_virtual && s->source_virtual,
			 .has_distance = s->has_distance,
			 .distance_km = s->distance_km,
			 .max_distance_km = p->near_alerte_km};
	mh_rv_flag fl[6];
	size_t nf;
	if (mh_rv_session_flags(&w->track, &ctx, fl, &nf) != 0)
		goto nomem;
	/* Contrôles coupés (rover_controls, propre au C) : leurs signalements ne sont pas levés, et ceux
	 * déjà ouverts sont fermés ci-dessous avec les autres disparus. */
	size_t garde = 0;
	for (size_t i = 0; i < nf; i++) {
		if (mh_rc_coupe(p->rc_coupes, fl[i].code))
			mh_rv_flags_free(&fl[i], 1);
		else
			fl[garde++] = fl[i];
	}
	nf = garde;
	bool same = nf == w->nflags;
	for (size_t i = 0; same && i < nf; i++)
		same = !strcmp(fl[i].code, w->flags[i]);
	int rc = 0;
	if (!same || now_ms - w->last_flags_write_ms >= 60000) {
		for (size_t i = 0; i < nf && rc == 0; i++)
			rc = upsert_session_flag(db, sid, w->ip, w->mountpoint, &fl[i], err, el);
		if (rc == 0) {
			char *codes[6];
			size_t lens[6];
			for (size_t i = 0; i < nf; i++) {
				codes[i] = (char *)fl[i].code;
				lens[i] = strlen(fl[i].code);
			}
			mh_buf arr;
			mh_buf_init(&arr, 0);
			mh_pg_text_array(codes, lens, nf, &arr);
			char ids[32];
			i64s(sid, ids);
			const char *v[2] = {ids, arr.data ? arr.data : "{}"};
			const unsigned types[2] = {0, MH_OID_TEXT_ARRAY};
			PGresult *r = mh_buf_failed(&arr) ? nullptr : mh_qt(db, SQL_RW_CLOSE_FLAGS, 2, v, nullptr, types);
			mh_buf_free(&arr);
			if (!mh_db_ok(r)) {
				rc = dberr(r, "signalements de la session", err, el);
			} else {
				PQclear(r);
				for (size_t i = 0; i < nf; i++)
					w->flags[i] = fl[i].code;
				w->nflags = nf;
				w->last_flags_write_ms = now_ms;
			}
		}
	}
	mh_rv_flags_free(fl, nf);
	return rc;
nomem:
	snprintf(err, el, "mémoire");
	return -1;
}

/* Une fenêtre de maintenance est-elle en cours (fenetres.c) ? Fichier illisible : on ne sait
 * pas, donc oui (aucune coupure automatique dans le doute). */
static bool maintenance_en_cours(const mh_config *cfg)
{
	if (!cfg->maintenance_dir)
		return false;
	mh_fenetres l = {0};
	char err[256];
	if (mh_fen_lire(cfg->maintenance_dir, &l, err, sizeof err) != 0) {
		mh_warn("sources muettes : fenêtres de maintenance illisibles (%s), aucune coupure", err);
		return true;
	}
	bool oui = false;
	int64_t maintenant = (int64_t)time(nullptr);
	for (size_t i = 0; i < l.n && !oui; i++)
		oui = mh_fen_etat_a(&l.v[i], maintenant) == MH_FEN_EN_COURS;
	mh_fenetres_free(&l);
	return oui;
}

/* Coupure automatique des sources muettes (castreg_muette.h, propre au hub C) : seulement avec
 * HUB_CASTER_COUPURE_AUTO=1 ET le réglage « cut » de Réseau › Caster ; bases locales en service
 * seulement ; jamais pendant une fenêtre de maintenance ; une coupure au plus par minute et par
 * point de montage ; chaque coupure au journal de modération (« caster_silent_cut », sans compte). */
static void couper_muettes(mh_poller *p, mh_db *db, const mh_cnet *net)
{
	if (!mh_castreg_coupure_permise(getenv(MH_CASTREG_COUPURE_ENV))) {
		mh_muette_free(&p->muette);
		return;
	}
	char s[40];
	f64s((double)p->cfg->silent_after_s, s);
	const char *v[1] = {s};
	PGresult *r = mh_q(db,
			   "SELECT coalesce((SELECT value->>'silent_source_action' = 'cut' FROM settings WHERE key = 'caster:reglages'\n"
			   "                   AND jsonb_typeof(value) = 'object'), false),\n"
			   "       coalesce((SELECT (value->>'silent_source_s')::float8 FROM settings WHERE key = 'caster:reglages'\n"
			   "                   AND jsonb_typeof(value) = 'object' AND value->>'silent_source_s' IN ('30', '60')), $1::float8)",
			   1, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_warn("sources muettes : %s", r ? PQresultErrorMessage(r) : "base");
		PQclear(r);
		return;
	}
	bool choisi = mh_db_bool(r, 0, 0);
	double seuil = strtod(PQgetvalue(r, 0, 1), nullptr);
	PQclear(r);
	if (!choisi) {
		mh_muette_free(&p->muette);
		return;
	}
	r = mh_q(db, "SELECT mountpoint FROM bases WHERE origin = 'local' AND state IN ('active', 'degraded')", 0, nullptr,
		 nullptr);
	if (!mh_db_ok(r)) {
		mh_warn("sources muettes : %s", PQresultErrorMessage(r));
		PQclear(r);
		return;
	}
	mh_muette_session *ss = net->n ? calloc(net->n, sizeof *ss) : nullptr;
	mh_muette_coupe *out = net->n ? calloc(net->n, sizeof *out) : nullptr;
	if (net->n && (!ss || !out)) {
		free(ss);
		free(out);
		PQclear(r);
		return;
	}
	mh_ostr *noms = index_bases(r);
	size_t n = 0;
	for (size_t i = 0; i < net->n; i++) {
		const mh_cnet_session *x = &net->v[i];
		if (!ostr_eq(x->kind, "source"))
			continue;
		bool el = base_connue(r, noms, x->mountpoint);
		ss[n++] = (mh_muette_session){.id = x->id, .mp = x->mountpoint.p, .mpn = x->mountpoint.n,
					      .rx = x->received_bytes, .eligible = el};
	}
	free(noms);
	PQclear(r);
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	int64_t mono = (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
	bool couper = !maintenance_en_cours(p->cfg);
	size_t nc = 0;
	if (mh_muette_tour(&p->muette, ss, n, mono, (int64_t)(seuil * 1000.0), couper, out, n, &nc) != 0)
		mh_warn("sources muettes : mémoire");
	for (size_t i = 0; i < nc; i++) {
		char e2[256] = "";
		json_t *res = nullptr;
		bool coupee = mh_mapi_drop(p->cfg, out[i].id, &res, e2, sizeof e2) == 0;
		json_decref(res);
		json_t *d = json_pack("{s:s, s:s, s:I, s:I, s:I, s:b, s:s?}", "key", "silent_source_cut", "from", out[i].mp,
				      "to", (json_int_t)(out[i].muette_ms / 1000), "session_id", (json_int_t)out[i].id,
				      "received_bytes", (json_int_t)out[i].rx, "dropped", coupee, "error",
				      coupee ? nullptr : e2);
		char *dt = d ? json_dumps(d, JSON_COMPACT) : nullptr;
		json_decref(d);
		const char *lv[4] = {"caster_silent_cut", out[i].mp, "source muette", dt};
		PGresult *q = dt ? mh_q(db,
					"INSERT INTO moderation_log (actor, action, target, reason, details)"
					" VALUES (NULL, $1, $2, $3, $4::jsonb)",
					4, lv, nullptr)
				 : nullptr;
		if (!mh_db_ok(q))
			mh_warn("sources muettes : journal (%s)", q ? PQresultErrorMessage(q) : "mémoire");
		PQclear(q);
		free(dt);
		if (coupee)
			mh_info("source muette coupée : %s (session %" PRId64 ", %" PRId64 " s sans données)", out[i].mp, out[i].id,
				out[i].muette_ms / 1000);
		else
			mh_warn("source muette %s : coupure refusée par le caster (%s)", out[i].mp, e2);
	}
	free(ss);
	free(out);
}

/* Une source qui était déjà connectée lors de la déliaison peut
 * subsister après un échec du premier ordre de coupure. Réutiliser
 * le relevé courant. Un nouvel accord a rendu un mot de passe à la base.
 * Seules les bases dont une source est connectée sont examinées : le journal
 * des actions, sans index sur la base, n'est pas relu à chaque relevé. */
static void couper_deliees(mh_poller *p, mh_db *db, const mh_cnet *net)
{
	size_t n = 0;
	char **noms = net->n ? calloc(net->n, sizeof *noms) : nullptr;
	size_t *tailles = net->n ? calloc(net->n, sizeof *tailles) : nullptr;
	for (size_t i = 0; noms && tailles && i < net->n; ++i) {
		const mh_cnet_session *s = &net->v[i];
		if (!mh_ostr_eq(s->kind, "source", 6) || !s->mountpoint.p || has_nul(s->mountpoint))
			continue;
		noms[n] = (char *)s->mountpoint.p;
		tailles[n++] = s->mountpoint.n;
	}
	bool ok = !net->n || (noms && tailles);
	if (n) {
		mh_buf sources;
		mh_buf_init(&sources, 0);
		mh_pg_text_array(noms, tailles, n, &sources);
		const char *v[] = {sources.data};
		static const unsigned t[] = {MH_OID_TEXT_ARRAY};
		PGresult *retraits = mh_buf_failed(&sources) ? nullptr
			: mh_qt(db, "SELECT b.mountpoint FROM bases b WHERE b.origin='local'"
				    " AND b.mountpoint=ANY($1) AND " SQL_LIAISON_DELIEE, 1, v, nullptr, t);
		ok = mh_db_ok(retraits) && mh_couper_sources(p->cfg, net, retraits);
		PQclear(retraits);
		mh_buf_free(&sources);
	}
	if (!ok)
		mh_warn("Station déliée : coupure de la source à réessayer");
	free(noms);
	free(tailles);
}

/* Le relevé du caster est déjà trié par numéro. La réponse SQL est triée
 * explicitement pour rattacher chaque ligne au bon rover. */
typedef struct {
	const mh_cnet_session *s;
	const char *type;
	mh_instant ouverture;
	int64_t sid;
} ligne_session;

static void champ_texte(mh_buf *b, const char *nom, mh_ostr val)
{
	if (!val.p)
		return;
	mh_buf_putf(b, ",\"%s\":", nom);
	mh_json_put_str(val.p, val.n, b);
}

static void encoder_session(mh_buf *b, const ligne_session *l)
{
	const mh_cnet_session *s = l->s;
	char debut[96];
	ts_text(mh_instant_us(l->ouverture), debut);
	bool vbs = s->has_vbs && s->vbs_active;
	mh_buf_putf(b, "{\"caster_id\":%" PRId64 ",\"started_at\":\"%s\",\"received_bytes\":%" PRId64
		    ",\"sent_bytes\":%" PRId64 ",\"vbs_active\":%s",
		    s->id, debut, s->received_bytes, s->sent_bytes, vbs ? "true" : "false");
	if (l->type)
		champ_texte(b, "kind", (mh_ostr){l->type, strlen(l->type)});
	else
		champ_texte(b, "kind", s->kind);
	champ_texte(b, "mountpoint", s->mountpoint);
	champ_texte(b, "virtual_mountpoint", s->virtual_mountpoint);
	champ_texte(b, "user_agent", s->user_agent);
	champ_texte(b, "ip", s->ip);
	if (s->has_port)
		mh_buf_putf(b, ",\"port\":%" PRId32, s->port);
	if (s->has_position)
		mh_buf_putf(b, ",\"lat\":%.17g,\"lon\":%.17g", s->lat, s->lon);
	if (s->has_distance && !vbs)
		mh_buf_putf(b, ",\"distance_km\":%.17g", s->distance_km);
	if (s->has_rtt)
		mh_buf_putf(b, ",\"rtt_us\":%" PRId64, s->rtt);
	if (mh_ostr_eq(s->kind, "client", 6) && hub_user(s->user)) {
		char empreinte[65];
		mh_sha256_hex(s->user.p, s->user.n, empreinte);
		mh_buf_putf(b, ",\"user_hash\":\"%s\"", empreinte);
	}
	mh_buf_putc(b, '}');
}

static PGresult *inscrire_sessions(mh_db *db, const char *json)
{
	const char *v[] = {json};
	return mh_q(db,
		    "WITH e AS (INSERT INTO sessions (caster_id,kind,mountpoint,virtual_mountpoint,ip,port,user_agent,"
		    " started_at,last_seen_at,received_bytes,sent_bytes,lat,lon,distance_km,rtt_us,vbs_active,user_hash)"
		    " SELECT caster_id,kind,mountpoint,virtual_mountpoint,ip,port,user_agent,started_at,now(),"
		    " received_bytes,sent_bytes,lat,lon,distance_km,rtt_us,vbs_active,user_hash"
		    " FROM json_populate_recordset(NULL::sessions,$1::json)"
		    " ON CONFLICT (caster_id) WHERE ended_at IS NULL DO UPDATE SET"
		    " last_seen_at=now(),kind=EXCLUDED.kind,mountpoint=EXCLUDED.mountpoint,"
		    " virtual_mountpoint=EXCLUDED.virtual_mountpoint,received_bytes=EXCLUDED.received_bytes,"
		    " sent_bytes=EXCLUDED.sent_bytes,lat=COALESCE(EXCLUDED.lat,sessions.lat),"
		    " lon=COALESCE(EXCLUDED.lon,sessions.lon),distance_km=EXCLUDED.distance_km,"
		    " rtt_us=EXCLUDED.rtt_us,vbs_active=EXCLUDED.vbs_active,"
		    " user_hash=COALESCE(EXCLUDED.user_hash,sessions.user_hash) RETURNING caster_id,id)"
		    " SELECT caster_id,id FROM e ORDER BY caster_id", 1, v, nullptr);
}

static PGresult *inscrire_volumes(mh_db *db, const char *json, const char *minute)
{
	const char *v[] = {json, minute};
	return mh_q(db,
		    "INSERT INTO traffic(minute,mountpoint,rx_bytes,tx_bytes,clients_max)"
		    " SELECT $2::timestamptz,mountpoint,rx_bytes,tx_bytes,clients_max"
		    " FROM json_populate_recordset(NULL::traffic,$1::json)"
		    " ON CONFLICT (minute,mountpoint) DO UPDATE SET rx_bytes=traffic.rx_bytes+EXCLUDED.rx_bytes,"
		    " tx_bytes=traffic.tx_bytes+EXCLUDED.tx_bytes,"
		    " clients_max=GREATEST(traffic.clients_max,EXCLUDED.clients_max)", 2, v, nullptr);
}

/* Un appel par table dans le cas normal. Une erreur de données ou de
 * contrainte annule entièrement la requête. Seul ce lot est alors divisé.
 * Sur rupture de liaison, ne jamais répéter une addition de sort incertain. */
static int inscrire_lot(mh_db *db, ligne_session *sessions, const traffic_e *trafic, const char *minute,
			size_t debut, size_t fin, size_t *refus, char *err, size_t el)
{
	if (debut == fin)
		return 0;
	mh_buf b;
	mh_buf_init(&b, 128 * 1024 * 1024);
	mh_buf_putc(&b, '[');
	for (size_t i = debut; i < fin; ++i) {
		if (i != debut)
			mh_buf_putc(&b, ',');
		if (sessions)
			encoder_session(&b, &sessions[i]);
		else {
			const traffic_e *t = &trafic[i];
			mh_buf_puts(&b, "{\"mountpoint\":");
			mh_json_put_str(t->mp, t->len, &b);
			mh_buf_putf(&b, ",\"rx_bytes\":%" PRId64 ",\"tx_bytes\":%" PRId64 ",\"clients_max\":%" PRId32 "}",
				    t->rx, t->tx, t->clients);
		}
	}
	mh_buf_putc(&b, ']');
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		snprintf(err, el, "mémoire du relevé");
		return -1;
	}
	PGresult *r = sessions ? inscrire_sessions(db, b.data) : inscrire_volumes(db, b.data, minute);
	mh_buf_free(&b);
	if (mh_db_ok(r)) {
		if (sessions) {
			int k = 0;
			for (size_t i = debut; i < fin; ++i) {
				if (k < PQntuples(r) && mh_db_i64(r, k, 0) == sessions[i].s->id) {
					sessions[i].sid = mh_db_i64(r, k, 1);
					++k;
				} else {
					++*refus;
					mh_warn("session %" PRId64 " sans ligne retournée", sessions[i].s->id);
				}
			}
		} else if (strtoull(PQcmdTuples(r), nullptr, 10) != fin - debut) {
			++*refus;
			mh_warn("trafic : écriture incomplète du lot");
		}
		PQclear(r);
		return 0;
	}
	const char *code = r ? PQresultErrorField(r, PG_DIAG_SQLSTATE) : nullptr;
	const char *nom = sessions ? "session" : "trafic";
	if (!code || (strncmp(code, "22", 2) && strncmp(code, "23", 2) && strcmp(code, "21000") &&
		      strcmp(code, "P0001"))) {
		snprintf(err, el, "%s : lot interrompu (%s)", nom, code ? code : "liaison");
		PQclear(r);
		return -1;
	}
	if (fin - debut == 1) {
		++*refus;
		mh_warn("%s : ligne %zu refusée (%s)", nom, debut + 1, code);
		PQclear(r);
		return 0;
	}
	PQclear(r);
	size_t milieu = debut + (fin - debut) / 2;
	if (inscrire_lot(db, sessions, trafic, minute, debut, milieu, refus, err, el))
		return -1;
	return inscrire_lot(db, sessions, trafic, minute, milieu, fin, refus, err, el);
}

int mh_poll_sessions(mh_poller *p, char *err, size_t el)
{
	mh_cnet net;
	char nerr[512];
	mh_db *db = nullptr;
	mh_instant *start = nullptr;
	ligne_session *lignes = nullptr;
	int64_t *stale = nullptr;
	mh_ostr *srcm = nullptr, *ips = nullptr;
	traffic_t tr = {0};
	char *vbs_key = nullptr;
	int rc = -1;
	if (mh_mapi_net(p->cfg, &net, nerr, sizeof nerr) != 0) {
		p->failures++;
		if ((db = mh_db_acquire(p->pool, 10000))) {
			if (p->failures == 2) {
				char msg[600];
				snprintf(msg, sizeof msg, "caster injoignable : %s", nerr);
				mh_alert_raise_mp(db, "caster:down", "critical", "caster", nullptr, msg);
			}
			/* Disponibilité (collecte.h) : caster injoignable, aucune base présente. */
			char derr[256];
			if (mh_collecte_dispo_relever(db, nullptr, nullptr, 0, derr, sizeof derr) != 0)
				mh_warn("%s", derr);
			/* événement temps réel (st.events du Rust) : NOTIFY lu par mh-backoffice */
			char at[96];
			rfc3339_text(now_instant(), at);
			mh_notify_event(db, json_pack("{s:s, s:b, s:s}", "type", "live", "caster_up", 0, "at", at));
			mh_db_release(p->pool, db);
		}
		return 0;
	}
	if (!(db = mh_db_acquire(p->pool, 10000))) {
		snprintf(err, el, "base injoignable");
		goto out;
	}
	couper_deliees(p, db, &net);
	if (!p->positions_nettoyees) {
		PGresult *old = mh_q(db, "DELETE FROM rover_derniere_position d USING sessions s "
				     "WHERE s.id=d.session_id AND s.ended_at IS NOT NULL", 0, nullptr, nullptr);
		if (!mh_db_ok(old)) {
			dberr(old, "nettoyage des heures GGA", err, el);
			goto out;
		}
		PQclear(old);
		p->positions_nettoyees = true;
	}
	if (p->failures >= 2 || !p->caster_vu)
		mh_alert_resolve(db, "caster:down");
	p->caster_vu = true;
	p->failures = 0;
	couper_muettes(p, db, &net);
	lire_controles(p, db);
	p->near_alerte_km = mh_near_alerte_km(db, p->cfg);
	mh_instant now = now_instant();
	int64_t now_ms = now.s * 1000 + now.ns / 1000000, now_s = now.s;
	char minute[96];
	ts_text((now_s - now_s % 60) * 1000000, minute);
	/* début de chaque session (parse_start : RFC 3339, sinon maintenant) */
	start = net.n ? calloc(net.n, sizeof *start) : nullptr;
	srcm = net.n ? calloc(net.n, sizeof *srcm) : nullptr;
	ips = net.n ? calloc(net.n, sizeof *ips) : nullptr;
	lignes = net.n ? calloc(net.n, sizeof *lignes) : nullptr;
	if (net.n && (!start || !srcm || !ips || !lignes)) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	for (size_t i = 0; i < net.n; i++) {
		const mh_cnet_session *s = &net.v[i];
		if (!s->start.p || mh_rfc3339(s->start.p, s->start.n, &start[i]) != 0)
			start[i] = now_instant();
	}
	size_t nsrc = 0, nips = 0, nlignes = 0, refus = 0;
	int64_t n_sources = 0, n_clients = 0, rx_total = 0, tx_total = 0;
	for (size_t i = 0; i < net.n; i++) {
		const mh_cnet_session *s = &net.v[i];
		if (mh_ostr_eq(s->kind, "adm", 3))
			continue;
		const char *kk = mh_session_kind(s->kind.p, s->kind.n, s->user_agent.p, s->user_agent.n,
						 s->user_agent.p != nullptr, s->mountpoint.p, s->mountpoint.n,
						 s->mountpoint.p != nullptr, s->user.p, s->user.n);
		if (has_nul(s->kind) || has_nul(s->mountpoint) || has_nul(s->virtual_mountpoint) || has_nul(s->ip) ||
		    has_nul(s->user_agent)) {
			mh_warn("session %" PRId64 " : octet nul dans un texte", s->id);
			++refus;
			continue;
		}
		lignes[nlignes++] = (ligne_session){s, kk, start[last_of(&net, s->id)], 0};
		if (!kk && s->mountpoint.p &&
		    (mh_ostr_eq(s->kind, "source", 6) || mh_ostr_eq(s->kind, "source_fetcher", 14)))
			srcm[nsrc++] = s->mountpoint;
	}
	PGresult *r;
	if (nsrc) {
		qsort(srcm, nsrc, sizeof *srcm, cmp_str);
		size_t u = 0;
		for (size_t i = 0; i < nsrc; i++)
			if (!u || cmp_str(&srcm[u - 1], &srcm[i]))
				srcm[u++] = srcm[i];
		char **mv = calloc(u, sizeof *mv);
		size_t *ml = calloc(u, sizeof *ml);
		if (!mv || !ml) {
			free(mv);
			free(ml);
			goto nomem;
		}
		for (size_t i = 0; i < u; i++) {
			mv[i] = (char *)srcm[i].p;
			ml[i] = srcm[i].n;
		}
		mh_buf arr;
		mh_buf_init(&arr, 0);
		mh_pg_text_array(mv, ml, u, &arr);
		const char *v[1] = {arr.data};
		const unsigned t[1] = {MH_OID_TEXT_ARRAY};
		r = mh_buf_failed(&arr) ? nullptr
					: mh_qt(db,
						"UPDATE bases SET last_seen_at = now() WHERE mountpoint IN\n"
						"               (SELECT mountpoint FROM bases WHERE mountpoint = ANY($1) ORDER BY mountpoint FOR UPDATE)",
						1, v, nullptr, t);
		mh_buf_free(&arr);
		if (!mh_db_ok(r)) {
			free(mv);
			free(ml);
			dberr(r, "présence des bases", err, el);
			goto out;
		}
		PQclear(r);
		/* Disponibilité (collecte.h) : bases parmi les sources du caster. */
		char derr[256];
		if (mh_collecte_dispo_relever(db, mv, ml, u, derr, sizeof derr) != 0)
			mh_warn("%s", derr);
		free(mv);
		free(ml);
	} else {
		/* Disponibilité (collecte.h) : aucune source sur le caster. */
		char derr[256];
		if (mh_collecte_dispo_relever(db, nullptr, nullptr, 0, derr, sizeof derr) != 0)
			mh_warn("%s", derr);
	}
	/* sessions ouvertes connues : fermer celles qui ont disparu ou dont le numéro a été réutilisé */
	r = mh_q(db, "SELECT caster_id, started_at FROM sessions WHERE ended_at IS NULL", 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		dberr(r, "sessions ouvertes", err, el);
		goto out;
	}
	size_t no = (size_t)PQntuples(r), ns = 0;
	stale = no ? calloc(no, sizeof *stale) : nullptr;
	if (no && !stale) {
		PQclear(r);
		snprintf(err, el, "mémoire");
		goto out;
	}
	for (size_t i = 0; i < no; i++) {
		int64_t id = mh_db_i64(r, (int)i, 0), us = 0;
		ssize_t k = last_of(&net, id);
		bool st = k < 0;
		if (!st && mh_pg_ts_us(PQgetvalue(r, (int)i, 1), &us) == 0) {
			/* (début annoncé − début en base).num_seconds().abs() > 5, sans débordement */
			int64_t bs = us >= 0 ? us / 1000000 : -((-us + 999999) / 1000000);
			int64_t ds = start[k].s - bs, dn = start[k].ns - (us - bs * 1000000) * 1000;
			if (ds > 100 || ds < -100) {
				st = true;
			} else {
				int64_t d = (ds * 1000000000 + dn) / 1000000000;
				st = (d < 0 ? -d : d) > 5;
			}
		}
		if (st)
			stale[ns++] = id;
	}
	PQclear(r);
	if (ns) {
		mh_buf arr;
		mh_buf_init(&arr, 0);
		mh_pg_i64_array(stale, ns, &arr);
		const char *v[1] = {arr.data};
		const unsigned t[1] = {MH_OID_INT8_ARRAY};
		r = mh_buf_failed(&arr) ? nullptr
					: mh_qt(db,
						"WITH closed AS (UPDATE sessions SET ended_at = last_seen_at,\n"
						"                    lat = round(lat::numeric, 1)::float8, lon = round(lon::numeric, 1)::float8\n"
						"              WHERE ended_at IS NULL AND caster_id = ANY($1) RETURNING id) "
						"DELETE FROM rover_derniere_position d USING closed WHERE d.session_id=closed.id",
						1, v, nullptr, t);
		mh_buf_free(&arr);
		if (!mh_db_ok(r)) {
			dberr(r, "fin des sessions", err, el);
			goto out;
		}
		PQclear(r);
		for (size_t i = 0; i < ns; i++) {
			rv_forget(p, stale[i]);
			if (last_of(&net, stale[i]) < 0)
				prev_remove(p, stale[i]);
		}
		r = mh_q(db,
			 "UPDATE rover_flags f SET closed_at = now() FROM sessions s\n"
			 "              WHERE f.closed_at IS NULL AND f.session_id = s.id AND s.ended_at IS NOT NULL",
			 0, nullptr, nullptr);
		if (!mh_db_ok(r)) {
			dberr(r, "signalements des sessions closes", err, el);
			goto out;
		}
		PQclear(r);
	}
	if (inscrire_lot(db, lignes, nullptr, nullptr, 0, nlignes, &refus, err, el))
		goto out;
	for (size_t i = 0; i < nlignes; ++i) {
		const mh_cnet_session *s = lignes[i].s;
		const char *kk = lignes[i].type;
		int64_t sid = lignes[i].sid;
		if (sid <= 0)
			continue;
		mh_instant ouverture = lignes[i].ouverture;
		bool vbs_active = s->has_vbs && s->vbs_active;
		if (!kk && mh_ostr_eq(s->kind, "client", 6) && s->user.p && s->user.n && !hub_user(s->user)) {
			char jerr[256], started[96];
			ts_text(mh_instant_us(ouverture), started);
			char *mp = odup(s->mountpoint);
			if (s->mountpoint.p && !mp)
				goto nomem;
			if (mh_rc_journal_relever(db, sid, s->user.p, s->user.n, mp, started, s->sent_bytes, jerr,
						  sizeof jerr) != 0)
				mh_warn("%s", jerr);
			free(mp);
		}
		/* écarts d'octets (jamais négatifs) */
		mh_prev_bytes *pv = prev_get(p, s->id);
		int64_t prx = pv ? pv->rx : s->received_bytes, ptx = pv ? pv->tx : s->sent_bytes;
		int64_t drx = s->received_bytes - prx, dtx = s->sent_bytes - ptx;
		drx = drx > 0 ? drx : 0;
		dtx = dtx > 0 ? dtx : 0;
		if (prev_set(p, s->id, s->received_bytes, s->sent_bytes) != 0) {
			snprintf(err, el, "mémoire");
			goto out;
		}
		const char *k = kk ? kk : nullptr;
		bool source = !k && (mh_ostr_eq(s->kind, "source", 6) || mh_ostr_eq(s->kind, "source_fetcher", 14));
		bool client = !k && mh_ostr_eq(s->kind, "client", 6);
		traffic_e *e;
		if (source) {
			n_sources++;
			rx_total += drx;
			if (s->mountpoint.p) {
				if (!(e = traffic_at(&tr, s->mountpoint.p, s->mountpoint.n)))
					goto nomem;
				e->rx += drx;
			}
		} else if (client) {
			n_clients++;
			tx_total += dtx;
			mh_ostr served = vbs_active ? s->mountpoint : (s->virtual_mountpoint.p ? s->virtual_mountpoint : s->mountpoint);
			if (served.p) {
				if (!(e = traffic_at(&tr, served.p, served.n)))
					goto nomem;
				e->tx += dtx;
				e->clients++;
			}
			if (s->ip.p)
				ips[nips++] = s->ip;
			char rerr[512];
			if (rv_observe(p, db, s, sid, ouverture.s * 1000 + ouverture.ns / 1000000,
				       now_ms, rerr, sizeof rerr) != 0)
				mh_warn("suivi du rover %" PRId64 " : %s", s->id, rerr);
		} else if (k && !strcmp(k, "vbsd")) {
			tx_total += dtx;
			if (s->mountpoint.p) {
				if (!(e = traffic_at(&tr, s->mountpoint.p, s->mountpoint.n)))
					goto nomem;
				e->tx += dtx;
			}
		} else if (k && !strcmp(k, "vbs_upstream")) {
			rx_total += drx;
			if (s->mountpoint.p) {
				if (!vbs_key) {
					mh_buf b;
					mh_buf_init(&b, 0);
					mh_buf_putf(&b, "%s:vbsd", p->cfg->vbs_mountpoint ? p->cfg->vbs_mountpoint : "");
					if (mh_buf_failed(&b) || !(vbs_key = mh_buf_steal(&b, nullptr))) {
						mh_buf_free(&b);
						goto nomem;
					}
				}
				if (!(e = traffic_at(&tr, vbs_key, strlen(vbs_key))))
					goto nomem;
				e->rx += drx;
			}
		}
	}
	reunir_volumes(&tr);
	if (inscrire_lot(db, nullptr, tr.v, minute, 0, tr.n, &refus, err, el))
		goto out;
	char perr[512];
	if (per_ip(p, db, ips, nips, now_ms, perr, sizeof perr) != 0)
		mh_warn("règles par adresse : %s", perr);
	if (track_probes(p, db, &net, perr, sizeof perr) != 0)
		mh_warn("sondes VBS : %s", perr);
	if (vpn_outside(p, db, &net, err, el) != 0)
		goto out;
	{
		char at[96];
		rfc3339_text(now, at);
		mh_notify_event(db, json_pack("{s:s, s:b, s:I, s:I, s:f, s:f, s:s}", "type", "live", "caster_up", 1,
					      "sources", (json_int_t)n_sources, "clients", (json_int_t)n_clients,
					      "kbps_in", (double)rx_total * 8.0 / 5.0 / 1000.0, "kbps_out",
					      (double)tx_total * 8.0 / 5.0 / 1000.0, "at", at));
	}
	if (refus)
		snprintf(err, el, "collecte partielle : %zu refus", refus);
	else
		rc = 0;
	goto out;
nomem:
	snprintf(err, el, "mémoire");
out:
	free(lignes);
	free(vbs_key);
	free(tr.v);
	free(start);
	free(stale);
	free(srcm);
	free(ips);
	mh_cnet_free(&net);
	if (db)
		mh_db_release(p->pool, db);
	return rc;
}

/* ------------------------------------------------------------------ boucle de 60 s */

/* poller::record_position */
int mh_record_position(mh_db *db, const char *mp, const char *source, double x, double y, double z,
			   char *err, size_t el)
{
	const char *v[2] = {mp, source};
	PGresult *r = mh_q(db, "SELECT x, y, z FROM base_positions WHERE mountpoint = $1 AND source = $2 ORDER BY at DESC LIMIT 1",
			   2, v, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, "dernière position", err, el);
	bool moved = true;
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) && !PQgetisnull(r, 0, 1) && !PQgetisnull(r, 0, 2)) {
		double lx = strtod(PQgetvalue(r, 0, 0), nullptr), ly = strtod(PQgetvalue(r, 0, 1), nullptr),
		       lz = strtod(PQgetvalue(r, 0, 2), nullptr);
		double dx = lx - x, dy = ly - y, dz = lz - z;
		moved = sqrt(dx * dx + dy * dy + dz * dz) > 0.01;
	}
	PQclear(r);
	if (!moved)
		return 0;
	double lat, lon, h;
	mh_ecef_to_llh(x, y, z, &lat, &lon, &h);
	char xs[40], ys[40], zs[40], la[40], lo[40], hs[40];
	f64s(x, xs);
	f64s(y, ys);
	f64s(z, zs);
	f64s(lat, la);
	f64s(lon, lo);
	f64s(h, hs);
	const char *iv[8] = {mp, source, xs, ys, zs, la, lo, hs};
	r = mh_q(db, "INSERT INTO base_positions (mountpoint, source, x, y, z, lat, lon, h) VALUES ($1, $2, $3, $4, $5, $6, $7, $8)",
		 8, iv, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, "position", err, el);
	PQclear(r);
	const char *uv[5] = {mp, xs, ys, zs, source};
	/* Propre au hub C : une position lue dans le flux est celle de l'antenne, pas du repère au sol. */
	r = mh_q(db, "UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = $5, ref_point = NULLIF(ref_point, 'marker') WHERE mountpoint = $1 AND ref_x IS NULL",
		 5, uv, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, "référence", err, el);
	PQclear(r);
	return 0;
}

/* Alertes ouvertes des bases archivées ou absentes de la table des sources (bases_absentes.h,
 * PROPRE AU HUB C) : closes, avec leur raison. Couvre l'archivage par du SQL direct (aucun appel au
 * hub) à la minute suivante. Nombre d'alertes closes, ou -1. */
static int fermer_alertes_hors_suivi(mh_db *db)
{
	const char *v[1] = {nullptr};
	PGresult *r = mh_q(db, MH_BA_SQL_FERMER_ALERTES, 1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_warn("alertes des bases archivées ou absentes : %s", r ? PQresultErrorMessage(r) : "base");
		PQclear(r);
		return -1;
	}
	int n = PQntuples(r);
	for (int i = 0; i < n && i < 5; i++)
		mh_info("[alerte résolue] %s (base %s hors suivi : archivée ou absente)", PQgetvalue(r, i, 0),
			PQgetvalue(r, i, 1));
	if (n > 5)
		mh_info("alertes des bases archivées ou absentes : %d closes", n);
	PQclear(r);
	return n;
}

/* Présence des bases proxy dans la table des sources du caster local (migration 0185,
 * bases_absentes.h, PROPRE AU HUB C), après un relevé réussi de /sourcetables :
 *   1. une base proxy de retour dans la table (toutes tables confondues) n'est plus absente ;
 *   2. chaque base proxy listée est notée vue maintenant ; une base proxy sans relevé prend pour
 *      dernière présence connue la dernière écriture de sa ligne (updated_at) ;
 *   3. une base proxy ni listée ni vue comme source vivante depuis `jours` jours devient absente :
 *      ses alertes ouvertes sont closes (elle sort des alertes). Rien n'est supprimé.
 * L'instant de comparaison est l'heure de la base, avancée de MH_ESSAI_DECALAGE_HORLOGE_S (essais
 * seulement, 0 sans la variable). 0, ou -1 et l'erreur. */
static int presence_relever(mh_db *db, const mh_sourcetables *st, int jours, char *err, size_t el)
{
	char **nv = st->n ? calloc(st->n, sizeof *nv) : nullptr;
	size_t *nl = st->n ? calloc(st->n, sizeof *nl) : nullptr;
	size_t n = 0;
	if (st->n && (!nv || !nl)) {
		free(nv);
		free(nl);
		snprintf(err, el, "mémoire");
		return -1;
	}
	for (size_t i = 0; i < st->n; i++) {
		if (!st->v[i].name.p || memchr(st->v[i].name.p, 0, st->v[i].name.n))
			continue;
		nv[n] = (char *)st->v[i].name.p;
		nl[n++] = st->v[i].name.n;
	}
	mh_buf arr;
	mh_buf_init(&arr, 0);
	if (n)
		mh_pg_text_array(nv, nl, n, &arr);
	else
		mh_buf_puts(&arr, "{}");
	free(nv);
	free(nl);
	if (mh_buf_failed(&arr)) {
		mh_buf_free(&arr);
		snprintf(err, el, "mémoire");
		return -1;
	}
	char dec[32], js[16];
	snprintf(dec, sizeof dec, "%" PRId64, mh_ba_decalage(getenv("MH_ESSAI_DECALAGE_HORLOGE_S")));
	snprintf(js, sizeof js, "%d", jours);
	const char *v[2] = {arr.data, dec};
	static const unsigned t2[2] = {MH_OID_TEXT_ARRAY, MH_OID_TEXT};
	int rc = -1;
	PGresult *r = mh_qt(db,
			    "UPDATE base_sourcetable_presence SET absent_since = NULL\n"
			    " WHERE absent_since IS NOT NULL AND mountpoint = ANY($1::text[])\n"
			    " RETURNING mountpoint",
			    1, v, nullptr, t2);
	if (!mh_db_ok(r)) {
		dberr(r, "bases de retour dans la table des sources", err, el);
		goto out;
	}
	for (int i = 0; i < PQntuples(r); i++)
		mh_info("table des sources : %s de retour, n'est plus absente", PQgetvalue(r, i, 0));
	PQclear(r);
	r = mh_qt(db,
		  "INSERT INTO base_sourcetable_presence (mountpoint, listed_at)\n"
		  "SELECT b.mountpoint, now() + make_interval(secs => $2::float8) FROM bases b\n"
		  " WHERE b.origin = 'proxy' AND b.mountpoint = ANY($1::text[])\n"
		  "ON CONFLICT (mountpoint) DO UPDATE SET listed_at = EXCLUDED.listed_at",
		  2, v, nullptr, t2);
	if (!mh_db_ok(r)) {
		dberr(r, "présence dans la table des sources", err, el);
		goto out;
	}
	PQclear(r);
	const char *v1[1] = {dec};
	r = mh_q(db,
		 "INSERT INTO base_sourcetable_presence (mountpoint, listed_at)\n"
		 "SELECT mountpoint, LEAST(updated_at, now() + make_interval(secs => $1::float8)) FROM bases\n"
		 " WHERE origin = 'proxy' ON CONFLICT (mountpoint) DO NOTHING",
		 1, v1, nullptr);
	if (!mh_db_ok(r)) {
		dberr(r, "première présence des bases proxy", err, el);
		goto out;
	}
	PQclear(r);
	const char *va[2] = {dec, js};
	r = mh_q(db,
		 "WITH t AS (SELECT now() + make_interval(secs => $1::float8) AS m, make_interval(days => $2::int) AS d)\n"
		 "UPDATE base_sourcetable_presence a SET absent_since = t.m FROM bases b, t\n"
		 " WHERE b.mountpoint = a.mountpoint AND b.origin = 'proxy' AND a.absent_since IS NULL\n"
		 "   AND a.listed_at < t.m - t.d AND (b.last_seen_at IS NULL OR b.last_seen_at < t.m - t.d)\n"
		 " RETURNING a.mountpoint",
		 2, va, nullptr);
	if (!mh_db_ok(r)) {
		dberr(r, "bases absentes de la table des sources", err, el);
		goto out;
	}
	int na = PQntuples(r);
	PQclear(r);
	if (na > 0) {
		mh_info("table des sources : %d base(s) proxy absente(s) depuis plus de %d jour(s), hors des comptes", na,
			jours);
		/* Alertes ouvertes des bases absentes : closes (la surveillance ne les suit plus). */
		if (fermer_alertes_hors_suivi(db) < 0) {
			snprintf(err, el, "alertes des bases absentes : fermeture refusée");
			goto out;
		}
	}
	rc = 0;
out:
	mh_buf_free(&arr);
	return rc;
}

int mh_poll_tables(mh_poller *p, char *err, size_t el)
{
	mh_sourcetables st;
	mh_rtcm rt = {0};
	mh_db *db = nullptr;
	int rc = -1;
	mh_buf a[7];
	for (int k = 0; k < 7; k++)
		mh_buf_init(&a[k], 0);
	if (mh_mapi_sourcetables(p->cfg, &st, err, el) != 0)
		return -1;
	if (!(db = mh_db_acquire(p->pool, 10000))) {
		snprintf(err, el, "base injoignable");
		goto out;
	}
	/* Réglage « bases:table_sources » (bases_absentes.h, propre au hub C) : sans réglage, une entrée
	 * relayée d'un caster amont n'est PAS enregistrée comme base du réseau (écart voulu avec le Rust,
	 * banc/ecarts_c.json). */
	bool relayees = false;
	int jours = MH_BA_JOURS_DEFAUT;
	{
		PGresult *rg = mh_q(db, MH_BA_SQL_REGLAGE, 0, nullptr, nullptr);
		if (!mh_db_ok(rg) || PQntuples(rg) != 1) {
			dberr(rg, "réglage des bases relayées", err, el);
			goto out;
		}
		relayees = mh_db_bool(rg, 0, 0);
		jours = (int)mh_db_i64(rg, 0, 1);
		PQclear(rg);
	}
	/* entrées des tables distantes, triées par nom (tri stable), doublons retirés (la première) */
	size_t ne = 0;
	mh_st_entry **e = st.n ? calloc(st.n, sizeof *e) : nullptr;
	if (st.n && !e) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	for (size_t i = 0; i < st.n; i++)
		if (!mh_ostr_eq(st.v[i].host, "LOCAL", 5))
			e[ne++] = &st.v[i];
	for (size_t i = 1; i < ne; i++) { /* insertion : stable */
		mh_st_entry *t = e[i];
		size_t j = i;
		while (j > 0 && cmp_str(&e[j - 1]->name, &t->name) > 0) {
			e[j] = e[j - 1];
			j--;
		}
		e[j] = t;
	}
	size_t nm = 0;
	for (int k = 0; k < 7; k++)
		mh_buf_putc(&a[k], '{');
	bool nul = false;
	for (size_t i = 0; i < ne; i++) {
		if (i && !cmp_str(&e[i - 1]->name, &e[i]->name))
			continue;
		if (e[i]->is_virtual)
			continue;
		mh_buf idb, nwb, ctb;
		mh_buf_init(&idb, 0);
		mh_buf_init(&nwb, 0);
		mh_buf_init(&ctb, 0);
		mh_str_fields(e[i]->str.p, e[i]->str.n, &idb, &nwb, &ctb);
		char *tv[5] = {(char *)e[i]->name.p, idb.data ? idb.data : (char *)"", ctb.data ? ctb.data : (char *)"",
			       nwb.data ? nwb.data : (char *)"", (char *)e[i]->str.p};
		size_t tl[5] = {e[i]->name.n, idb.len, ctb.len, nwb.len, e[i]->str.n};
		static const int col[5] = {0, 1, 2, 3, 6};
		for (int k = 0; k < 5; k++) {
			nul = nul || memchr(tv[k], 0, tl[k]);
			mh_buf one;
			mh_buf_init(&one, 0);
			mh_pg_text_array(&tv[k], &tl[k], 1, &one); /* « {"x"} » */
			if (nm)
				mh_buf_putc(&a[col[k]], ',');
			if (one.len >= 2)
				mh_buf_put(&a[col[k]], one.data + 1, one.len - 2);
			mh_buf_free(&one);
		}
		char la[40], lo[40];
		f64s(e[i]->lat, la);
		f64s(e[i]->lon, lo);
		mh_buf_putf(&a[4], "%s%s", nm ? "," : "", la);
		mh_buf_putf(&a[5], "%s%s", nm ? "," : "", lo);
		mh_buf_free(&idb);
		mh_buf_free(&nwb);
		mh_buf_free(&ctb);
		nm++;
	}
	free(e);
	for (int k = 0; k < 7; k++)
		mh_buf_putc(&a[k], '}');
	for (int k = 0; k < 7; k++)
		if (mh_buf_failed(&a[k])) {
			snprintf(err, el, "mémoire");
			goto out;
		}
	if (nm && relayees) {
		if (nul) {
			snprintf(err, el, "sourcetables : octet nul dans un texte");
			goto out;
		}
		const char *v[7] = {a[0].data, a[1].data, a[2].data, a[3].data, a[4].data, a[5].data, a[6].data};
		PGresult *r = mh_q(db,
				   "INSERT INTO bases (mountpoint, origin, identifier, country, network, lat, lon, str_line)\n"
				   "             SELECT * FROM UNNEST($1::text[], array_fill('proxy'::text, ARRAY[cardinality($1::text[])]), $2::text[], $3::text[], $4::text[], $5::float8[], $6::float8[], $7::text[])\n"
				   "             ON CONFLICT (mountpoint) DO UPDATE SET identifier = EXCLUDED.identifier, country = EXCLUDED.country,\n"
				   "               network = EXCLUDED.network, lat = EXCLUDED.lat, lon = EXCLUDED.lon, str_line = EXCLUDED.str_line, updated_at = now()\n"
				   "             WHERE bases.origin = 'proxy'",
				   7, v, nullptr);
		if (!mh_db_ok(r)) {
			dberr(r, "bases proxy", err, el);
			goto out;
		}
		PQclear(r);
	}
	/* Présence des bases proxy dans la table des sources (après leur écriture éventuelle). */
	if (presence_relever(db, &st, jours, err, el) != 0)
		goto out;
	/* positions 1005/1006 vues par le caster */
	mh_db_release(p->pool, db);
	db = nullptr;
	if (mh_mapi_rtcm(p->cfg, &rt, err, el) != 0)
		goto out;
	if (!(db = mh_db_acquire(p->pool, 10000))) {
		snprintf(err, el, "base injoignable");
		goto out;
	}
	for (size_t i = 0; i < rt.n; i++) {
		char *mp = strndup(rt.v[i].mp.p, rt.v[i].mp.n);
		if (!mp) {
			snprintf(err, el, "mémoire");
			goto out;
		}
		int x = mh_record_position(db, mp, "rtcm1005", (double)rt.v[i].x * 1e-4, (double)rt.v[i].y * 1e-4,
					(double)rt.v[i].z * 1e-4, err, el);
		free(mp);
		if (x != 0)
			goto out;
	}
	rc = 0;
out:
	for (int k = 0; k < 7; k++)
		mh_buf_free(&a[k]);
	mh_rtcm_free(&rt);
	mh_sourcetables_free(&st);
	if (db)
		mh_db_release(p->pool, db);
	return rc;
}

/* alerts::set */
static void alert_set(mh_db *db, bool active, const char *key, const char *level, const char *source,
		      const char *mp, const char *msg)
{
	if (active)
		mh_alert_raise_mp(db, key, level, source, mp, msg);
	else
		mh_alert_resolve(db, key);
}

static void check_local_silence(mh_poller *p, mh_db *db)
{
	char s[40];
	f64s((double)p->cfg->silent_after_s, s);
	const char *v[1] = {s};
	/* Seuil : réglage « Source muette » du hub C (Réseau › Caster, settings « caster:reglages »,
	 * 30 ou 60 s), sinon ALERT_SILENT_AFTER_S. Le hub signale la base, il ne coupe rien. */
	PGresult *r = mh_q(db,
			   "SELECT mountpoint, (last_seen_at IS NULL OR last_seen_at < now() - make_interval(secs => coalesce(\n"
			   "             (SELECT (value->>'silent_source_s')::float8 FROM settings WHERE key = 'caster:reglages'\n"
			   "               AND jsonb_typeof(value) = 'object' AND value->>'silent_source_s' IN ('30', '60')),\n"
			   "             $1::float8))) AS silent\n"
			   "           FROM bases WHERE origin = 'local' AND state IN ('active', 'degraded')",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_warn("surveillance des bases locales : %s", PQresultErrorMessage(r));
		PQclear(r);
		return;
	}
	for (int i = 0; i < PQntuples(r); i++) {
		const char *mp = PQgetvalue(r, i, 0);
		mh_buf k;
		mh_buf_init(&k, 0);
		mh_buf_putf(&k, "base:silent:%s", mp);
		if (!mh_buf_failed(&k))
			alert_set(db, mh_db_bool(r, i, 1), k.data, "critical", "base", mp, "aucune source connectée");
		mh_buf_free(&k);
	}
	PQclear(r);
}

/* Alerte « hub:qc_stalled ». « active » comme check_hub_services du Rust (poller.rs) : une base est
 * surveillée ET une base est vivante (pas forcément la même). Écart voulu avec le Rust (issue #163,
 * décision du propriétaire du 08/12/2026) : tant que le QC n'a encore rien écrit (table vide), le
 * hub C attend 5 minutes avant d'alerter, au lieu d'alerter tout de suite (fausse alerte critique
 * sur un hub neuf). Dès qu'un résultat existe, même règle que le Rust : plus vieux que 300 s. */
bool mh_qc_stalled(mh_poller *p, int64_t monitored, int64_t alive, bool has_qc, double age_s, int64_t now_ms)
{
	bool active = monitored > 0 && alive > 0;
	if (!active || has_qc) {
		p->qc_deadline_ms = 0;
		return active && has_qc && age_s > 300.0;
	}
	if (p->qc_deadline_ms == 0)
		p->qc_deadline_ms = now_ms + 300000;
	return now_ms >= p->qc_deadline_ms;
}

/* Un agent arrêté ne livre plus de métriques. Sa dernière date persiste après purge. */
void mh_check_agent(mh_poller *p, mh_db *db)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) {
		mh_warn("agent de la machine : horloge indisponible");
		return;
	}
	int64_t ms = (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
	if (!p->horloge_hote) {
		p->debut_hote_ms = ms;
		p->horloge_hote = true;
	}
	PGresult *r = mh_q(db, "SELECT inventory <> '{}'::jsonb, extract(epoch FROM now() - updated_at)::float8"
			   " FROM host_state WHERE id = 1", 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1 || PQgetisnull(r, 0, 0) || PQgetisnull(r, 0, 1)) {
		mh_warn("agent de la machine : état illisible");
		PQclear(r);
		return;
	}
	const char *jeton = p->cfg->host_agent_token;
	int constat = mh_hote_muette(jeton && *jeton, mh_db_bool(r, 0, 0), ms - p->debut_hote_ms,
				      strtod(PQgetvalue(r, 0, 1), nullptr));
	PQclear(r);
	if (constat >= 0)
		alert_set(db, constat > 0, "host:agent", "warning", "serveur", nullptr,
			  constat == 2 ? "l'agent de la machine n'a encore rien envoyé : la température, la mémoire et le disque de la "
					 "base de données ne sont pas surveillés"
				       : "la machine ne donne plus de nouvelles depuis plus de 10 min : la température, la mémoire et "
					 "le disque de la base de données ne sont plus surveillés");
}

/* ------------------------------------------------------------------ réserve des disques */

/* Disques vus par l'agent (mh_ha_volumes). Faux s'il en a déjà donné et ne donne plus rien : ses alertes
 * restent alors ouvertes, host:agent dit que plus rien ne les surveille. *age : secondes depuis ce relevé. */
static bool disques_agent(mh_db *db, mh_disques *l, int64_t *age)
{
	PGresult *r = mh_q(db,
			   "SELECT (data->'hub_volumes')::text, at > now() - interval '10 minutes',"
			   " greatest(0, extract(epoch FROM now() - at))::int8 FROM host_metrics"
			   " ORDER BY at DESC LIMIT 1",
			   0, nullptr, nullptr);
	bool complet = mh_db_ok(r) && PQntuples(r) == 0;
	if (mh_db_ok(r) && PQntuples(r) == 1 && mh_db_bool(r, 0, 1)) {
		json_t *v = PQgetisnull(r, 0, 0) ? nullptr : json_loads(PQgetvalue(r, 0, 0), JSON_REJECT_DUPLICATES, nullptr);
		complet = true;
		*age = mh_db_i64(r, 0, 2);
		mh_disques_volumes(l, v);
		json_decref(v);
	}
	PQclear(r);
	return complet;
}

/* Disque à part des enregistrements qui manque (disque_separe.h) : rien n'est écrit à sa place. */
static void check_absents(const mh_config *cfg, mh_db *db)
{
	const char *leves = getenv("SURVEY_DIR");
	const char *const t[][3] = {{MH_DISQUE_ARCHIVE, cfg->archive_dir, "data/archive"},
				    {MH_DISQUE_LEVES, leves ? leves : "/var/lib/hub/surveys", "data/surveys"}};
	for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
		int a = t[i][1] && *t[i][1] ? mh_disque_absent(db, t[i][0], t[i][1]) : 0;
		if (a < 0)
			continue;
		char cle[64], m[400];
		snprintf(cle, sizeof cle, "host:disk_missing:%s", t[i][0]);
		snprintf(m, sizeof m,
			 "le disque des enregistrements manque (%s) : rien n'est écrit sur le disque du système. Rebrancher le disque puis "
			 "relancer le hub, ou éteindre puis rallumer l'enregistrement pour écrire ici",
			 t[i][2]);
		alert_set(db, a == 1, cle, "critical", "serveur", nullptr, m);
	}
}

/* Alertes de disque ouvertes en base au dernier tour : la base muette ne les fait pas dire une seconde fois. */
static char ouvertes[2 * MH_DISQUES_MAX][64];

/* Base de données muette : les disques vus d'ici sont dits quand même, sans elle. */
static void disques_sans_base(const mh_config *cfg)
{
	mh_disques l = {.n = 0};
	mh_disques_locaux(&l, cfg);
	for (size_t i = 0; i < l.n; i++) {
		char cle[64], m[400];
		mh_disque_cle(&l.d[i], cle);
		mh_disque_message(&l.d[i], m);
		bool connue = false, dite = mh_alerte_directe_age(cle) >= 0;
		for (size_t k = 0; k < sizeof ouvertes / sizeof *ouvertes; k++)
			connue = connue || !strcmp(ouvertes[k], cle);
		if (connue)
			continue;
		if (mh_reserve_suspendre(l.d[i].place.total, l.d[i].place.libre, dite))
			mh_alerte_directe(cle, "critical", "serveur", nullptr, m);
		else if (dite)
			mh_alerte_directe_finie(cle);
	}
}

void mh_check_disques(mh_poller *p, mh_db *db)
{
	if (!db) {
		disques_sans_base(p->cfg);
		return;
	}
	mh_alertes_directes_destinataires(db);
	check_absents(p->cfg, db);
	mh_disques l = {.n = 0};
	mh_disques_locaux(&l, p->cfg);
	size_t locaux = l.n;
	int64_t releve = 0;
	bool complet = disques_agent(db, &l, &releve);
	PGresult *r = mh_q(db, "SELECT key FROM alerts WHERE resolved_at IS NULL AND key LIKE '" MH_RESERVE_CLE "%'", 0, nullptr,
			   nullptr);
	if (!mh_db_ok(r)) {
		mh_warn("réserve des disques : alertes illisibles");
		PQclear(r);
		return;
	}
	int no = PQntuples(r);
	for (int k = 0; k < (int)(sizeof ouvertes / sizeof *ouvertes); k++)
		snprintf(ouvertes[k], sizeof ouvertes[k], "%s", k < no ? PQgetvalue(r, k, 0) : "");
	for (size_t i = 0; i < l.n; i++) {
		const mh_disque *d = &l.d[i];
		char cle[64], m[400];
		mh_disque_cle(d, cle);
		bool ouverte = false;
		for (int k = 0; k < no; k++)
			ouverte = ouverte || !strcmp(PQgetvalue(r, k, 0), cle);
		int64_t age = mh_alerte_directe_age(cle);
		bool dite = age >= 0; /* partie sans avoir pu être inscrite */
		bool bas = mh_reserve_suspendre(d->place.total, d->place.libre, ouverte || dite);
		/* Le dernier relevé rangé est d'avant l'alerte : il ne dit pas qu'elle est finie. */
		if (!bas && dite && !ouverte && i >= locaux && releve >= age)
			continue;
		if (bas == ouverte && !dite)
			continue;
		mh_disque_message(d, m);
		alert_set(db, bas, cle, "critical", "serveur", nullptr, m);
	}
	/* Disque retiré ou renuméroté depuis : rien ne résoudrait son alerte. */
	for (int k = 0; complet && k < no; k++) {
		const char *cle = PQgetvalue(r, k, 0);
		bool vu = false;
		for (size_t i = 0; i < l.n && !vu; i++) {
			char c[64];
			mh_disque_cle(&l.d[i], c);
			vu = !strcmp(c, cle);
		}
		if (!vu)
			mh_alert_resolve(db, cle);
	}
	PQclear(r);
}

void mh_check_hub_services(mh_poller *p, mh_db *db)
{
	PGresult *r = mh_q(db,
			   "SELECT (SELECT count(*) FROM bases WHERE state NOT IN ('archived', 'quarantine') AND (qc_enabled OR origin = 'local')),\n"
			   "                (SELECT extract(epoch FROM now() - max(at))::float8 FROM stream_qc),\n"
			   "                (SELECT count(*) FROM bases WHERE (qc_enabled OR origin = 'local') AND last_seen_at > now() - interval '2 minutes')",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		mh_warn("surveillance des services du hub : %s", r ? PQresultErrorMessage(r) : "base");
		PQclear(r);
		return;
	}
	/* Deux comptes indépendants, comme le Rust : « surveillées » exclut quarantaine et archives,
	 * « vivantes » (vues depuis moins de 2 min) ne filtre pas l'état. */
	int64_t monitored = mh_db_i64(r, 0, 0);
	bool has_qc = !PQgetisnull(r, 0, 1);
	double last_qc = has_qc ? strtod(PQgetvalue(r, 0, 1), nullptr) : 0;
	int64_t alive = mh_db_i64(r, 0, 2);
	PQclear(r);
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	bool stalled = mh_qc_stalled(p, monitored, alive, has_qc, last_qc,
				     (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000);
	alert_set(db, stalled, "hub:qc_stalled", "critical", "hub", nullptr,
		  "le service QC n'écrit plus de résultats depuis 5 min");
	r = mh_q(db,
		 "SELECT target_mount FROM transform_rules WHERE enabled AND (status_at IS NULL OR status_at < now() - interval '5 minutes')\n"
		 "           AND created_at < now() - interval '5 minutes'",
		 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_warn("surveillance des services du hub : %s", PQresultErrorMessage(r));
		PQclear(r);
		return;
	}
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_puts(&m, "relais sans compte rendu depuis 5 min : ");
	for (int i = 0; i < PQntuples(r); i++)
		mh_buf_putf(&m, "%s%s", i ? ", " : "", PQgetvalue(r, i, 0));
	bool any = PQntuples(r) > 0;
	PQclear(r);
	if (!mh_buf_failed(&m))
		alert_set(db, any, "hub:transform_stalled", "warning", "hub", nullptr, m.data);
	mh_buf_free(&m);
}

/* Suite d'un changement d'état automatique (poller::spawn_all) : fichiers du caster, puis
 * coupure de la source d'une base mise en quarantaine. */
static void after_changes(mh_poller *p, mh_db *db, const mh_watch_change *ch, size_t n)
{
	char err[512];
	if (mh_caster_sync(db, p->cfg, err, sizeof err) < 0)
		mh_warn("configuration du caster : %s", err);
	mh_cnet net = {0};
	if (mh_mapi_net(p->cfg, &net, err, sizeof err) != 0)
		return;
	for (size_t i = 0; i < n; i++) {
		if (strcmp(ch[i].state, "quarantine") != 0)
			continue;
		for (size_t k = 0; k < net.n; k++) {
			const mh_cnet_session *s = &net.v[k];
			if (!ostr_eq(s->kind, "source") || !s->mountpoint.p ||
			    !mh_ostr_eq(s->mountpoint, ch[i].mountpoint, strlen(ch[i].mountpoint)))
				continue;
			json_t *res = nullptr;
			if (mh_mapi_drop(p->cfg, s->id, &res, err, sizeof err) == 0)
				json_decref(res);
		}
	}
	mh_cnet_free(&net);
	/* st.vbs_refresh : la boucle de couverture recalcule au tour suivant. */
	mh_vbs_refresh_set(p->cfg);
}

/* Règle « muette 30 min » des bases (base_rules, migration 0164, PROPRE AU HUB C ; décision D7 du
 * propriétaire du 16/12/2026) : une base active que le hub suit (locale, ou contrôlée par le QC)
 * et dont rien n'arrive depuis 30 min passe « dégradée » ; elle est rétablie « active » dès qu'elle
 * revient (vue depuis moins de 2 min), si personne n'a changé son état entre-temps. La règle ne
 * rétablit que ce qu'elle a fait (base_rule_actions). Coupée, elle ne rétrograde plus ; ce
 * qu'elle a déjà rétrogradé reste rétabli au retour. Rien n'est fait en mode commun (agent réseau),
 * ni quand plus de la moitié des bases suivies se taisent à la fois (panne du caster ou du réseau
 * du hub, pas des bases). Changement d'état noté comme les autres (déclencheur des évènements de
 * l'API des stations, acteur « regles ») ; alerte « regle:muette:<mp> » ouverte jusqu'au retour. */
static int regle_muette_etat(mh_db *db, const char *mp, const char *etat, const char *raison, bool degrader)
{
	if (mh_db_begin(db) != 0)
		return -1;
	const char *vr[1] = {raison};
	PGresult *r = mh_q(db, "SELECT set_config('hub.actor', 'regles', true), set_config('hub.reason', $1, true)", 1,
			   vr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	const char *v[2] = {mp, etat};
	if (ok) {
		if (degrader)
			r = mh_q(db, "UPDATE bases SET state = $2, updated_at = now() WHERE mountpoint = $1 AND state = 'active'", 2, v,
				 nullptr);
		else
			r = mh_q(db, "UPDATE bases SET state = $2, updated_at = now() WHERE mountpoint = $1 AND state = 'degraded'", 2,
				 v, nullptr);
		ok = mh_db_ok(r) && strcmp(PQcmdTuples(r), "1") == 0;
		PQclear(r);
	}
	if (ok) {
		if (degrader)
			r = mh_q(db,
				 "INSERT INTO base_rule_actions (mountpoint, code, prior_state, at) VALUES ($1, 'muette', 'active', now())"
				 " ON CONFLICT (mountpoint) DO UPDATE SET code = 'muette', prior_state = 'active', at = now()",
				 1, v, nullptr);
		else
			r = mh_q(db, "DELETE FROM base_rule_actions WHERE mountpoint = $1", 1, v, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok) {
		mh_db_rollback(db);
		return -1;
	}
	if (mh_db_commit(db) != 0)
		return -1;
	mh_buf k, m;
	mh_buf_init(&k, 0);
	mh_buf_init(&m, 0);
	mh_buf_putf(&k, "base:state:%s:%s:%lld", mp, etat, (long long)time(nullptr));
	mh_buf_putf(&m, "état → %s (règle « muette 30 min »)", etat);
	if (!mh_buf_failed(&k) && !mh_buf_failed(&m)) {
		mh_alert_raise_mp(db, k.data, "info", "base", mp, m.data);
		mh_alert_resolve(db, k.data);
	}
	mh_buf_free(&k);
	mh_buf_free(&m);
	mh_buf_init(&k, 0);
	mh_buf_putf(&k, "regle:muette:%s", mp);
	if (!mh_buf_failed(&k))
		alert_set(db, degrader, k.data, "warning", "base", mp,
			  "muette depuis plus de 30 min : base passée « dégradée » (règle automatique)");
	mh_buf_free(&k);
	return 0;
}

static void regle_muette(mh_poller *p, mh_db *db, const mh_common_mode *common)
{
	/* Quelqu'un d'autre a changé l'état : la règle oublie la base et ferme son alerte. */
	PGresult *r = mh_q(db,
			   "DELETE FROM base_rule_actions a WHERE NOT EXISTS (SELECT 1 FROM bases b\n"
			   "  WHERE b.mountpoint = a.mountpoint AND b.state = 'degraded') RETURNING a.mountpoint",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_warn("règle « muette » des bases : %s", PQresultErrorMessage(r));
		PQclear(r);
		return;
	}
	for (int i = 0; i < PQntuples(r); i++) {
		mh_buf k;
		mh_buf_init(&k, 0);
		mh_buf_putf(&k, "regle:muette:%s", PQgetvalue(r, i, 0));
		if (!mh_buf_failed(&k))
			mh_alert_resolve(db, k.data);
		mh_buf_free(&k);
	}
	PQclear(r);
	mh_watch_change ch[64];
	size_t nch = 0;
	/* Retour : vue depuis moins de 2 min. */
	r = mh_q(db,
		 "SELECT a.mountpoint FROM base_rule_actions a JOIN bases b ON b.mountpoint = a.mountpoint\n"
		 " WHERE a.code = 'muette' AND b.state = 'degraded' AND b.last_seen_at > now() - interval '2 minutes'\n"
		 " ORDER BY a.mountpoint LIMIT 32",
		 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_warn("règle « muette » des bases : %s", PQresultErrorMessage(r));
		PQclear(r);
		return;
	}
	for (int i = 0; i < PQntuples(r); i++) {
		const char *mp = PQgetvalue(r, i, 0);
		if (regle_muette_etat(db, mp, "active", "restored", false) != 0) {
			mh_warn("règle « muette » : %s non rétablie", mp);
			continue;
		}
		mh_info("règle « muette » : %s de retour, rétablie", mp);
		ch[nch++] = (mh_watch_change){.mountpoint = (char *)mp, .state = (char *)"active"};
	}
	/* Silence : règle allumée par l'administrateur (sans ligne : éteinte), hors mode commun et hors panne d'ensemble. */
	PGresult *s = nullptr;
	if (!mh_common_note(common, "silent")) {
		s = mh_q(db,
			 "WITH suivies AS (SELECT mountpoint, last_seen_at < now() - interval '30 minutes' AS muette\n"
			 "                   FROM bases WHERE state = 'active' AND (origin = 'local' OR qc_enabled)\n"
			 "                    AND last_seen_at IS NOT NULL AND NOT " MH_BA_SQL_ABSENTE("bases") ")\n"
			 "SELECT mountpoint FROM suivies WHERE muette\n"
			 "   AND EXISTS (SELECT 1 FROM base_rules WHERE code = 'muette' AND enabled)\n"
			 "   AND (SELECT count(*) FILTER (WHERE muette) * 2 <= count(*) OR count(*) FILTER (WHERE muette) < 3 FROM suivies)\n"
			 " ORDER BY mountpoint LIMIT 32",
			 0, nullptr, nullptr);
		if (!mh_db_ok(s)) {
			mh_warn("règle « muette » des bases : %s", PQresultErrorMessage(s));
			PQclear(s);
			s = nullptr;
		}
	}
	for (int i = 0; s && i < PQntuples(s); i++) {
		const char *mp = PQgetvalue(s, i, 0);
		if (regle_muette_etat(db, mp, "degraded", "silent", true) != 0) {
			mh_warn("règle « muette » : %s non rétrogradée", mp);
			continue;
		}
		mh_warn("règle « muette » : %s muette depuis 30 min, dégradée", mp);
		ch[nch++] = (mh_watch_change){.mountpoint = (char *)mp, .state = (char *)"degraded"};
	}
	if (nch)
		after_changes(p, db, ch, nch);
	PQclear(s);
	PQclear(r);
}

bool mh_poll_minute_mode(mh_poller *p, mh_common_mode *mode)
{
	mh_db *db = mh_db_acquire(p->pool, 10000);
	if (!db) {
		mh_warn("tâches de la minute : base injoignable");
		mh_check_disques(p, nullptr);
		return false;
	}
	char err[512];
	/* Avant la table du caster, qui la rend à NEAR aussitôt (propre au hub C, near.h). */
	if (mh_near_confirmer(db, err, sizeof err) != 0)
		mh_warn("NEAR : %s", err);
	int sync = mh_caster_sync(db, p->cfg, err, sizeof err);
	if (sync < 0)
		mh_warn("configuration du caster : %s", err);
	const mh_caster_volume *volume = mh_caster_dernier_volume();
	if (volume->mesure) {
		char msg[700];
		snprintf(msg, sizeof msg, "Fichiers du caster à 80 %% ou plus de leur limite. Vérifier %s.", volume->texte);
		alert_set(db, *volume->texte && !volume->refus, "caster:taille_fichiers", "warning", "caster", nullptr, msg);
		snprintf(msg, sizeof msg, "Le Hub a conservé le lot précédent. Vérifier la taille de %s.", volume->texte);
		alert_set(db, volume->refus, "caster:lot_incomplet", "critical", "caster", nullptr, msg);
	}
	/* Caster injoignable ou base illisible : rien de nouveau à dire, l'alerte reste comme elle est. */
	if (sync >= 0 || *mh_caster_refuses()) {
		char msg[700];
		snprintf(msg, sizeof msg, "le caster garde l'ancienne version de : %s ; leurs derniers changements ne sont pas "
			 "appliqués. La ligne en cause est dans son journal", mh_caster_refuses());
		alert_set(db, sync < 0, "caster:fichier_refuse", "critical", "caster", nullptr, msg);
	}
	if (!mh_clore_fenetres(db))
		mh_warn("mise à jour : échec de la clôture des fenêtres échues");
	/* Journal des comptes des rovers (propre au hub C) : conservation courte par défaut. Les totaux
	 * par jour (éteints par défaut) sont tirés du journal avant sa purge. */
	if (mh_rc_usage_cumuler(db, err, sizeof err) < 0)
		mh_warn("%s", err);
	if (mh_rc_usage_purger(db, err, sizeof err) < 0)
		mh_warn("%s", err);
	if (mh_rc_journal_purger(db, err, sizeof err) < 0)
		mh_warn("%s", err);
	check_local_silence(p, db);
	/* Agent réseau d'abord : les modes communs retiennent les actions automatiques. */
	mh_common_mode common;
	if (mh_fleet_tick(db, p->cfg, &common, err, sizeof err) != 0)
		mh_warn("agent réseau : %s", err);
	regle_muette(p, db, &common);
	*mode = common;
	(void)fermer_alertes_hors_suivi(db);
	if (mh_receivers_check_stalled(db, err, sizeof err) != 0)
		mh_warn("ordres firmware sans suite : %s", err);
	mh_check_hub_services(p, db);
	mh_check_agent(p, db);
	mh_check_disques(p, db);
	/* Rovers distincts (collecte.h) : rien si la collecte est éteinte. */
	if (mh_collecte_distincts_relever(db, err, sizeof err) != 0)
		mh_warn("rovers distincts : %s", err);
	/* Écarts des sources SSR (collecte.h) : rien si la collecte est éteinte. */
	if (mh_collecte_ssr_relever(db, err, sizeof err) != 0)
		mh_warn("écarts SSR : %s", err);
	mh_db_release(p->pool, db);
	return true;
}

/* Entrée synchrone des outils et des essais. */
void mh_poll_minute(mh_poller *p)
{
	mh_common_mode mode = {0};
	if (mh_poll_minute_mode(p, &mode))
		mh_poll_surveillance(p, &mode, nullptr);
	mh_common_mode_free(&mode);
}

void mh_poll_surveillance(mh_poller *p, const mh_common_mode *mode, bool (*interrompre)(void))
{
	mh_db *db = mh_db_connect_single_delai(p->cfg->database_url, 5);
	if (!db) {
		mh_warn("surveillance automatique : base injoignable");
		return;
	}
	char err[512];
	mh_watch_change *ch = nullptr;
	size_t nch = 0;
	bool near = false;
	if (mh_watch_run_once(db, (double)p->cfg->silent_after_s, mode, &ch, &nch, &near, err, sizeof err) != 0)
		mh_warn("surveillance automatique : %s", err);
	else if (nch)
		after_changes(p, db, ch, nch);
	else if (near && mh_caster_sync(db, p->cfg, err, sizeof err) < 0)
		mh_warn("configuration du caster : %s", err);
	mh_watch_changes_free(ch, nch);
	/* Chaque petit lot a sa transaction. Aucune attente du remplissage pour le
	 * premier verdict, ni pour un tour déjà demandé par le fil de la minute. */
	while (interrompre && !interrompre()) {
		PGresult *r = mh_q(db, "SELECT watch_remplir(64) FROM watch_config WHERE id=1 AND enabled", 0, nullptr,
				   nullptr);
		if (!mh_db_ok(r))
			mh_warn("surveillance : remplissage interrompu, reprise au prochain tour");
		bool suite = mh_db_ok(r) && PQntuples(r) == 1 && mh_db_i64(r, 0, 0) > 0;
		PQclear(r);
		if (!suite)
			break;
	}
	mh_db_close_single(db);
}

/* Boucle de l'heure (poller::spawn_all) : purge, puis contrôle de vie privée des rovers. */
void mh_poll_hour(mh_poller *p)
{
	mh_db *db = mh_db_acquire(p->pool, 10000);
	if (!db) {
		mh_warn("purge : base injoignable");
		return;
	}
	char err[512];
	uint64_t n = 0;
	if (mh_db_purge(db, p->cfg->retention_days, &n, err, sizeof err) != 0)
		mh_warn("purge : %s", err);
	else if (n > 0)
		mh_info("purge : %" PRIu64 " lignes supprimées", n);
	mh_buf v;
	mh_buf_init(&v, 0);
	if (mh_privacy_check(db, p->cfg->retention_days, &v, err, sizeof err) != 0) {
		mh_warn("contrôle de vie privée : %s", err);
	} else if (v.len == 0) {
		(void)mh_alert_resolve(db, "privacy:rovers");
	} else {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_puts(&m, "données de rovers au-delà de leur rétention : ");
		mh_buf_put(&m, v.data, v.len);
		mh_buf_putc(&m, 0);
		if (!mh_buf_failed(&m) && !mh_buf_failed(&v))
			(void)mh_alert_raise_mp(db, "privacy:rovers", "warning", "vie privée", nullptr, m.data);
		mh_buf_free(&m);
	}
	mh_buf_free(&v);
	mh_db_release(p->pool, db);
}

/* pairing::expire (et invitations::expire) : demandes et invitations échues closes, jetons en
 * clair effacés, alertes « pairing:<id> » résolues. Chaque seconde (pairing::spawn_expiry). */
void mh_pairing_expire(mh_poller *p)
{
	mh_db *db = mh_db_acquire(p->pool, 10000);
	if (!db)
		return;
	PGresult *r = mh_q(db, SQL_INV_FIN_RECU, 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok) {
		r = mh_q(db, SQL_PAIRING_EXPIRE, 0, nullptr, nullptr);
		if (mh_db_ok(r)) {
			for (int i = 0; i < PQntuples(r); i++) {
				char key[160];
				snprintf(key, sizeof key, "pairing:%s", PQgetvalue(r, i, 0));
				(void)mh_alert_resolve(db, key);
			}
		} else {
			ok = false;
		}
		PQclear(r);
	}
	if (!ok)
		mh_warn("pairing expiry failed");
	mh_db_release(p->pool, db);
}
