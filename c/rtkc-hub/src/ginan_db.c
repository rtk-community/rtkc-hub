/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ginan en mode réseau, partie base de données : port de crates/hub/src/ginan.rs. Voir
 * ginan_db.h ; chaque fonction porte le nom de la fonction Rust qu'elle reproduit.
 */
#include "ginan_db.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "chrono.h"
#include "comptes.h"
#include "json.h"
#include "log.h"

#include "mh_common.h"

/* Texte d'une colonne ; nullptr si NULL. */
static const char *col(const PGresult *r, int i, int c)
{
	return PQgetisnull(r, i, c) ? nullptr : PQgetvalue(r, i, c);
}

static bool col_bool(const PGresult *r, int i, int c)
{
	return !PQgetisnull(r, i, c) && PQgetvalue(r, i, c)[0] == 't';
}

/* Erreur d'une requête (Err du Rust) dans `err`. */
static int db_err(const PGresult *r, mh_buf *err)
{
	const char *m = r ? PQresultErrorMessage(r) : "";
	size_t n = strlen(m);
	while (n && (m[n - 1] == '\n' || m[n - 1] == ' '))
		n--;
	mh_buf_put(err, n ? m : "erreur de la base", n ? n : strlen("erreur de la base"));
	return -1;
}

/* ---- réglages et bases ---- */

/* settings : ligne de ssr_config dans `*res` (à libérer), réglages pointant dedans. */
static int settings(mh_db *db, PGresult **res, mh_ginan_settings *s, mh_buf *err)
{
	PGresult *r = mh_q(db,
			   "SELECT ginan_enabled, ginan_mountpoint, ginan_password, ginan_orbit_mountpoint, enabled,\n"
			   "                output_mountpoint, eph_enabled, eph_mountpoint, provider_id, solution_id\n"
			   "           FROM ssr_config WHERE id = 1",
			   0, nullptr, nullptr);
	*res = r;
	if (!mh_db_ok(r))
		return db_err(r, err);
	if (PQntuples(r) < 1) {
		mh_buf_puts(err, "no rows returned by a query that expected to return at least one row");
		return -1;
	}
	static const int not_null[] = {0, 1, 4, 5, 6, 7, 8, 9};
	for (size_t k = 0; k < sizeof not_null / sizeof *not_null; k++)
		if (PQgetisnull(r, 0, not_null[k])) {
			mh_buf_putf(err, "error occurred while decoding column %d: unexpected null", not_null[k]);
			return -1;
		}
	*s = (mh_ginan_settings){
		.ginan_enabled = col_bool(r, 0, 0),
		.ginan_mountpoint = PQgetvalue(r, 0, 1),
		.ginan_password = col(r, 0, 2),
		.ginan_orbit_mountpoint = col(r, 0, 3),
		.enabled = col_bool(r, 0, 4),
		.output_mountpoint = PQgetvalue(r, 0, 5),
		.eph_enabled = col_bool(r, 0, 6),
		.eph_mountpoint = PQgetvalue(r, 0, 7),
		.provider_id = (int32_t)strtol(PQgetvalue(r, 0, 8), nullptr, 10),
		.solution_id = (int32_t)strtol(PQgetvalue(r, 0, 9), nullptr, 10),
	};
	return 0;
}

static bool f64_col(const PGresult *r, int i, int c, double *v)
{
	if (PQgetisnull(r, i, c))
		return false;
	*v = strtod(PQgetvalue(r, i, c), nullptr);
	return true;
}

/* bases : lignes dans `*res` (à libérer), tableau `*out` (à libérer) pointant dedans. */
static int bases(mh_db *db, PGresult **res, mh_ginan_base **out, size_t *n, mh_buf *err)
{
	*out = nullptr;
	*n = 0;
	PGresult *r = mh_q(
		db,
		"SELECT mountpoint, origin, identifier, ginan_id, ref_x, ref_y, ref_z, ref_frame, ref_point,\n"
		"                receiver->>'antenna' AS announced_antenna, base_antenna(mountpoint, receiver) AS antenna,\n"
		"                receiver->>'antenna_serial' AS antenna_serial, arp_height_m,\n"
		"                receiver->>'receiver' AS receiver_type\n"
		"           FROM bases WHERE ginan_enabled AND state <> 'archived' ORDER BY mountpoint",
		0, nullptr, nullptr);
	*res = r;
	if (!mh_db_ok(r))
		return db_err(r, err);
	int nt = PQntuples(r);
	mh_ginan_base *b = calloc((size_t)nt + 1, sizeof *b);
	if (!b) {
		mh_buf_puts(err, "mémoire");
		return -1;
	}
	/* Règle « base mobile (navire) » des bases (base_rules, migration 0164, propre au hub C ; sans
	 * ligne : éteinte, il faut l'allumer) : une base de situation « mobile » n'est jamais donnée à Ginan, même cochée.
	 * Lecture impossible (tables absentes) : aucune base écartée, comme le hub Rust. */
	PGresult *rmob = mh_q(db,
			      "SELECT s.mountpoint FROM base_situation s WHERE s.situation = 'mobile'\n"
			      "   AND EXISTS (SELECT 1 FROM base_rules WHERE code = 'mobile' AND enabled)",
			      0, nullptr, nullptr);
	int nmob = mh_db_ok(rmob) ? PQntuples(rmob) : 0;
	int m = 0;
	for (int i = 0; i < nt; i++) {
		if (PQgetisnull(r, i, 0) || PQgetisnull(r, i, 1) || PQgetisnull(r, i, 2)) {
			mh_buf_puts(err, "error occurred while decoding column: unexpected null");
			PQclear(rmob);
			free(b);
			return -1;
		}
		bool mobile = false;
		for (int k = 0; k < nmob && !mobile; k++)
			mobile = !strcmp(PQgetvalue(rmob, k, 0), PQgetvalue(r, i, 0));
		if (mobile)
			continue;
		mh_ginan_base *x = &b[m++];
		x->mountpoint = PQgetvalue(r, i, 0);
		x->origin = PQgetvalue(r, i, 1);
		x->identifier = PQgetvalue(r, i, 2);
		x->ginan_id = col(r, i, 3);
		for (int k = 0; k < 3; k++)
			x->has_ref[k] = f64_col(r, i, 4 + k, &x->ref[k]);
		x->ref_frame = col(r, i, 7);
		x->ref_point = col(r, i, 8);
		x->announced_antenna = col(r, i, 9);
		x->antenna = col(r, i, 10);
		x->antenna_serial = col(r, i, 11);
		x->has_arp_height = f64_col(r, i, 12, &x->arp_height_m);
		x->receiver_type = col(r, i, 13);
	}
	PQclear(rmob);
	*out = b;
	*n = (size_t)m;
	return 0;
}

/* ---- identifiants ---- */

long mh_ginan_assign_ids(mh_db *db, mh_buf *err)
{
	PGresult *rt = mh_q(db, "SELECT ginan_id FROM bases WHERE ginan_id IS NOT NULL", 0, nullptr, nullptr);
	PGresult *rn = nullptr;
	const char **taken = nullptr;
	char(*fresh)[5] = nullptr;
	long n = -1;
	if (!mh_db_ok(rt)) {
		db_err(rt, err);
		goto out;
	}
	rn = mh_q(db,
		  "SELECT mountpoint, identifier FROM bases\n"
		  "          WHERE ginan_enabled AND ginan_id IS NULL AND state <> 'archived' ORDER BY mountpoint",
		  0, nullptr, nullptr);
	if (!mh_db_ok(rn)) {
		db_err(rn, err);
		goto out;
	}
	size_t nt = (size_t)PQntuples(rt), nn = (size_t)PQntuples(rn);
	taken = calloc(nt + nn + 1, sizeof *taken);
	fresh = calloc(nn + 1, sizeof *fresh);
	if (!taken || !fresh) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	for (size_t i = 0; i < nt; i++)
		taken[i] = PQgetvalue(rt, (int)i, 0);
	n = 0;
	size_t nf = 0;
	for (size_t i = 0; i < nn; i++) {
		if (PQgetisnull(rn, (int)i, 0) || PQgetisnull(rn, (int)i, 1)) {
			mh_buf_puts(err, "error occurred while decoding column: unexpected null");
			n = -1;
			goto out;
		}
		const char *mp = PQgetvalue(rn, (int)i, 0), *ident = PQgetvalue(rn, (int)i, 1);
		if (!mh_ginan_pick_id(ident, mp, taken, nt + nf, fresh[nf]))
			continue;
		const char *v[2] = {mp, fresh[nf]};
		PGresult *u = mh_q(db, "UPDATE bases SET ginan_id = $2 WHERE mountpoint = $1 AND ginan_id IS NULL", 2, v,
				   nullptr);
		if (!mh_db_ok(u)) {
			/* Identifiant pris entre-temps (contrainte d'unicité) : nouvel essai au tour suivant. */
			const char *m = PQresultErrorMessage(u);
			mh_log(MH_LOG_WARN, "identifiant Ginan de %s : %.*s", mp, (int)strcspn(m, "\n"), m);
		} else if (!strcmp(PQcmdTuples(u), "1")) {
			n++;
			taken[nt + nf] = fresh[nf];
			nf++;
		}
		PQclear(u);
	}
out:
	PQclear(rt);
	PQclear(rn);
	free(taken);
	free(fresh);
	return n;
}

/* ---- flux de Ginan ---- */

static mh_ginan_instant instant_col(const PGresult *r, int i, int c)
{
	mh_ginan_instant t = {0};
	if (!PQgetisnull(r, i, c) && mh_chrono_from_pg(PQgetvalue(r, i, c), &t.secs, &t.nanos))
		t.has = true;
	return t;
}

/* stream : erreurs de la base lues comme « rien ». */
static mh_ginan_stream stream(mh_db *db, const char *mountpoint)
{
	mh_ginan_stream st = {0};
	const char *v[1] = {mountpoint};
	PGresult *r = mh_q(db,
			   "SELECT started_at, received_bytes FROM sessions\n"
			   "          WHERE ended_at IS NULL AND kind = 'source' AND mountpoint = $1\n"
			   "          ORDER BY started_at DESC LIMIT 1",
			   1, v, nullptr);
	/* Option<(Horodate, i64)> : une ligne dont une colonne est NULL ne se lit pas (None). */
	if (mh_db_ok(r) && PQntuples(r) > 0 && !PQgetisnull(r, 0, 0) && !PQgetisnull(r, 0, 1)) {
		mh_ginan_instant s = instant_col(r, 0, 0);
		if (s.has) {
			st.live = true;
			st.since = s;
			st.has_received_bytes = true;
			st.received_bytes = strtoll(PQgetvalue(r, 0, 1), nullptr, 10);
		}
	}
	PQclear(r);
	r = mh_q(db,
		 "SELECT max(COALESCE(ended_at, last_seen_at)) FROM sessions WHERE kind = 'source' AND mountpoint = $1",
		 1, v, nullptr);
	if (mh_db_ok(r) && PQntuples(r) > 0)
		st.last_seen = instant_col(r, 0, 0);
	PQclear(r);
	return st;
}

/* ---- source SSR et état ---- */

static int declare_source(mh_db *db, const char *mountpoint, mh_buf *err)
{
	const char *v[2] = {MH_GINAN_SOURCE_NAME, mountpoint};
	PGresult *r = mh_q(
		db,
		"INSERT INTO ssr_sources (name, kind, mountpoint, weight, enabled, notes)\n"
		"         VALUES ($1, 'ssr', $2, 0, false, 'Flux SSR de Ginan (mode réseau, caster du hub). Poids 0 : une fois "
		"activée, comparée au combiné sans y entrer ; poids > 0 pour la mêler (pas si Ginan part des orbites "
		"combinées)')\n"
		"         ON CONFLICT (name) DO NOTHING",
		2, v, nullptr);
	if (!mh_db_ok(r)) {
		db_err(r, err);
		PQclear(r);
		return -1;
	}
	PQclear(r);
	r = mh_q(db,
		 "UPDATE ssr_sources SET mountpoint = $2\n"
		 "          WHERE name = $1 AND (host IS NULL OR btrim(host) = '') AND mountpoint <> $2",
		 2, v, nullptr);
	int rc = mh_db_ok(r) ? 0 : db_err(r, err);
	PQclear(r);
	return rc;
}

static void put_instant(mh_buf *o, mh_ginan_instant t)
{
	char s[64];
	if (t.has && mh_chrono_ser(t.secs, t.nanos, s))
		mh_json_put_str(s, strlen(s), o);
	else
		mh_buf_puts(o, "null");
}

static void put_opt_str(mh_buf *o, const char *s)
{
	if (s)
		mh_json_put_str(s, strlen(s), o);
	else
		mh_buf_puts(o, "null");
}

static void stations_json(const mh_ginan_report *r, mh_buf *o)
{
	mh_buf_putc(o, '[');
	for (size_t i = 0; i < r->n_stations; i++) {
		const mh_ginan_station *s = &r->stations[i];
		mh_buf_puts(o, i ? ",{\"id\":" : "{\"id\":");
		put_opt_str(o, s->id);
		mh_buf_puts(o, ",\"mountpoint\":");
		put_opt_str(o, s->mountpoint);
		mh_buf_puts(o, ",\"antenna_type\":");
		put_opt_str(o, s->antenna_type);
		mh_buf_puts(o, ",\"receiver_type\":");
		put_opt_str(o, s->receiver_type);
		mh_buf_puts(o, ",\"apriori_itrf2020\":[");
		for (int k = 0; k < 3; k++) {
			if (k)
				mh_buf_putc(o, ',');
			mh_json_put_f64(s->apriori_itrf2020[k], o);
		}
		mh_buf_puts(o, "]}");
	}
	mh_buf_putc(o, ']');
}

static void skipped_json(const mh_ginan_report *r, mh_buf *o)
{
	mh_buf_putc(o, '[');
	for (size_t i = 0; i < r->n_skipped; i++) {
		mh_buf_puts(o, i ? ",{\"mountpoint\":" : "{\"mountpoint\":");
		put_opt_str(o, r->skipped[i].mountpoint);
		mh_buf_puts(o, ",\"reason\":");
		put_opt_str(o, r->skipped[i].reason);
		mh_buf_putc(o, '}');
	}
	mh_buf_putc(o, ']');
}

static void stream_json(const mh_ginan_stream *s, mh_buf *o)
{
	mh_buf_puts(o, s->live ? "{\"live\":true,\"since\":" : "{\"live\":false,\"since\":");
	put_instant(o, s->since);
	mh_buf_puts(o, ",\"received_bytes\":");
	if (s->has_received_bytes)
		mh_buf_putf(o, "%lld", (long long)s->received_bytes);
	else
		mh_buf_puts(o, "null");
	mh_buf_puts(o, ",\"last_seen\":");
	put_instant(o, s->last_seen);
	mh_buf_putc(o, '}');
}

void mh_ginan_report_json(const mh_ginan_report *r, mh_buf *o)
{
	mh_buf_puts(o, "{\"status\":");
	put_opt_str(o, r->status ? r->status : "");
	mh_buf_puts(o, ",\"detail\":");
	put_opt_str(o, r->detail);
	mh_buf_puts(o, ",\"stations\":");
	stations_json(r, o);
	mh_buf_puts(o, ",\"skipped\":");
	skipped_json(r, o);
	mh_buf_puts(o, r->written ? ",\"written\":true,\"stream\":" : ",\"written\":false,\"stream\":");
	if (r->has_stream)
		stream_json(&r->stream, o);
	else
		mh_buf_puts(o, "null");
	mh_buf_putc(o, '}');
}

/* store : erreurs journalisées, comme le Rust. */
static void store(mh_db *db, const mh_ginan_report *r)
{
	mh_buf st, sk, sm;
	mh_buf_init(&st, 0);
	mh_buf_init(&sk, 0);
	mh_buf_init(&sm, 0);
	stations_json(r, &st);
	skipped_json(r, &sk);
	if (r->has_stream)
		stream_json(&r->stream, &sm);
	if (mh_buf_failed(&st) || mh_buf_failed(&sk) || mh_buf_failed(&sm)) {
		mh_log(MH_LOG_WARN, "état Ginan : mémoire");
	} else {
		const char *v[6] = {r->status ? r->status : "", r->detail, st.data ? st.data : "[]",
				    sk.data ? sk.data : "[]", r->written ? "true" : "false",
				    r->has_stream ? sm.data : nullptr};
		PGresult *q = mh_q(
			db,
			"INSERT INTO ginan_state (id, status, detail, stations, skipped, stream, written_at, updated_at)\n"
			"         VALUES (1, $1, $2, $3, $4, $6, CASE WHEN $5 THEN now() END, now())\n"
			"         ON CONFLICT (id) DO UPDATE SET status = EXCLUDED.status, detail = EXCLUDED.detail,\n"
			"            stations = EXCLUDED.stations, skipped = EXCLUDED.skipped, stream = EXCLUDED.stream,\n"
			"            written_at = COALESCE(EXCLUDED.written_at, ginan_state.written_at), updated_at = now()",
			6, v, nullptr);
		if (!mh_db_ok(q)) {
			const char *m = PQresultErrorMessage(q);
			mh_log(MH_LOG_WARN, "état Ginan : %.*s", (int)strcspn(m, "\n"), m);
		}
		PQclear(q);
	}
	mh_buf_free(&st);
	mh_buf_free(&sk);
	mh_buf_free(&sm);
}

void mh_ginan_report_free(mh_ginan_report *r)
{
	free(r->status);
	free(r->detail);
	for (size_t i = 0; i < r->n_stations; i++)
		mh_ginan_station_free(&r->stations[i]);
	free(r->stations);
	for (size_t i = 0; i < r->n_skipped; i++) {
		free(r->skipped[i].mountpoint);
		free(r->skipped[i].reason);
	}
	free(r->skipped);
	*r = (mh_ginan_report){0};
}

/* ---- fichiers ---- */

/* std::fs::create_dir_all (droits 0777 moins le masque). 0, ou -1 et errno. */
static int create_dir_all(const char *path)
{
	if (!*path)
		return 0;
	struct stat sb;
	if (mkdir(path, 0777) == 0)
		return 0;
	int e = errno;
	if (e != ENOENT) {
		if (stat(path, &sb) == 0 && S_ISDIR(sb.st_mode))
			return 0;
		errno = e;
		return -1;
	}
	/* Path::parent : sans les « / » de fin, jusqu'au dernier « / » (sans ceux qui le précèdent,
	 * sauf la racine) ; "" si le chemin n'a qu'un élément (rien à créer). */
	size_t n = strlen(path);
	while (n && path[n - 1] == '/')
		n--;
	if (!n) {
		/* racine : pas de parent (« failed to create whole tree ») ; mkdir("/") rend EEXIST */
		errno = e;
		return -1;
	}
	while (n && path[n - 1] != '/')
		n--;
	while (n > 1 && path[n - 1] == '/')
		n--;
	if (n) {
		char *p = malloc(n + 1);
		if (!p) {
			errno = ENOMEM;
			return -1;
		}
		memcpy(p, path, n);
		p[n] = '\0';
		int rc = create_dir_all(p);
		e = errno;
		free(p);
		if (rc != 0) {
			errno = e;
			return -1;
		}
	}
	if (mkdir(path, 0777) == 0)
		return 0;
	e = errno;
	if (stat(path, &sb) == 0 && S_ISDIR(sb.st_mode))
		return 0;
	errno = e;
	return -1;
}

/* Path::join(dir, name). */
static char *join(const char *dir, const char *name)
{
	size_t n = strlen(dir);
	bool slash = n && dir[n - 1] != '/';
	size_t len = n + (slash ? 1 : 0) + strlen(name) + 1;
	char *p = malloc(len);
	if (p)
		snprintf(p, len, "%s%s%s", dir, slash ? "/" : "", name);
	return p;
}

/* 1 écrit, 0 inchangé, -1 et errno. */
static int write_files(const char *dir, const char *stations, size_t ns, const char *secret, size_t nsec)
{
	if (create_dir_all(dir) != 0)
		return -1;
	char *a = join(dir, MH_GINAN_STATIONS_FILE), *b = join(dir, MH_GINAN_SECRET_FILE);
	int rc = -1, e = ENOMEM;
	if (a && b) {
		int ra = mh_ginan_write_if_changed(a, stations, ns, 0644);
		e = errno;
		if (ra >= 0) {
			int rb = mh_ginan_write_if_changed(b, secret, nsec, 0600);
			e = errno;
			if (rb >= 0)
				rc = ra || rb;
		}
	}
	free(a);
	free(b);
	errno = e;
	return rc;
}

/* Dit au moteur (tiers/ginan/lanceur.sh) de s'arrêter ou de repartir. Les fichiers de configuration restent :
 * sans eux, il est déjà au repos. 0, ou -1 et errno. */
static int mark_off(const char *dir, bool off)
{
	char *mark = join(dir, MH_GINAN_OFF_FILE), *stations = join(dir, MH_GINAN_STATIONS_FILE);
	int rc = -1, e = ENOMEM;
	if (mark && stations) {
		struct stat sb;
		if (!off)
			rc = unlink(mark) == 0 || errno == ENOENT ? 0 : -1;
		else
			rc = stat(stations, &sb) != 0 || mh_ginan_write_if_changed(mark, "", 0, 0644) >= 0 ? 0 : -1;
		e = errno;
	}
	free(mark);
	free(stations);
	errno = e;
	return rc;
}

/* ---- génération ---- */

/* Notes jointes par « ; » ; `front` : insérée en tête. */
typedef struct {
	mh_buf b;
	size_t n;
} notes;

static void note_push(notes *ns, const char *s)
{
	if (ns->n++)
		mh_buf_puts(&ns->b, " ; ");
	mh_buf_puts(&ns->b, s);
}

static void note_front(notes *ns, const char *s)
{
	mh_buf t;
	mh_buf_init(&t, 0);
	mh_buf_puts(&t, s);
	if (ns->n++) {
		mh_buf_puts(&t, " ; ");
		if (ns->b.len)
			mh_buf_put(&t, ns->b.data, ns->b.len);
	}
	if (mh_buf_failed(&t)) {
		ns->b.failed = true;
		mh_buf_free(&t);
		return;
	}
	mh_buf_free(&ns->b);
	ns->b = t;
}

static char *note_text(notes *ns)
{
	if (!ns->n)
		return nullptr;
	return strdup(ns->b.data ? ns->b.data : "");
}

static mh_ginan_instant now_instant(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (mh_ginan_instant){.has = true, .secs = (int64_t)ts.tv_sec, .nanos = (int32_t)ts.tv_nsec};
}

int mh_ginan_sync(mh_db *db, const char *dir, const char *caster, const ge_antex *atx, double now_unix_s, bool managed,
		  mh_ginan_report *r, mh_buf *err)
{
	*r = (mh_ginan_report){0};
	if (managed) {
		r->status = strdup("managed");
		r->detail = strdup(
			"Configuration et publication réservées au superviseur de génération ; aucune écriture legacy.");
		if (!r->status || !r->detail) {
			mh_buf_puts(err, "mémoire");
			return -1;
		}
		store(db, r);
		return 0;
	}
	PGresult *rs = nullptr, *rb = nullptr;
	mh_ginan_base *bs = nullptr;
	size_t nb = 0;
	notes ns = {0};
	mh_buf_init(&ns.b, 0);
	mh_buf files, secret;
	mh_buf_init(&files, 0);
	mh_buf_init(&secret, 0);
	int rc = -1;
	mh_ginan_settings s;
	if (settings(db, &rs, &s, err) != 0)
		goto out;
	if (!s.ginan_enabled) {
		r->status = strdup("disabled");
		if (!r->status) {
			mh_buf_puts(err, "mémoire");
			goto out;
		}
		if (dir && mark_off(dir, true) != 0)
			mh_warn("Ginan : arrêt non transmis au moteur, %s : %s", dir, strerror(errno));
		store(db, r);
		(void)mh_alert_resolve(db, MH_GINAN_SILENT_ALERT);
		rc = 0;
		goto out;
	}
	if (declare_source(db, s.ginan_mountpoint, err) != 0 || mh_ginan_assign_ids(db, err) < 0)
		goto out;
	ge_epoch t;
	char label[48];
	mh_ginan_apriori_epoch(now_unix_s, &t, label);
	if (bases(db, &rb, &bs, &nb, err) != 0)
		goto out;
	r->stations = calloc(nb + 1, sizeof *r->stations);
	r->skipped = calloc(nb + 1, sizeof *r->skipped);
	if (!r->stations || !r->skipped) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	for (size_t i = 0; i < nb; i++) {
		mh_buf reason;
		mh_buf_init(&reason, 0);
		int k = mh_ginan_station_of(&bs[i], atx, t, &r->stations[r->n_stations], &reason);
		if (k == 0) {
			r->n_stations++;
		} else if (k == 1) {
			mh_ginan_skip *x = &r->skipped[r->n_skipped];
			x->mountpoint = strdup(bs[i].mountpoint);
			x->reason = strdup(reason.data ? reason.data : "");
			if (x->mountpoint && x->reason)
				r->n_skipped++;
			else {
				free(x->mountpoint);
				free(x->reason);
				k = -1;
			}
		}
		mh_buf_free(&reason);
		if (k < 0) {
			mh_buf_puts(err, "mémoire");
			goto out;
		}
	}
	size_t on = 0;
	const char *orbit = mh_ginan_orbit_mountpoint(&s, &on);
	if (orbit && on == strlen(s.output_mountpoint) && !memcmp(orbit, s.output_mountpoint, on)) {
		const char *v[1] = {MH_GINAN_SOURCE_NAME};
		PGresult *q = mh_q(db, "SELECT EXISTS (SELECT 1 FROM ssr_sources WHERE name = $1 AND enabled AND weight > 0)",
				   1, v, nullptr);
		bool in_combination = mh_db_ok(q) && PQntuples(q) > 0 && col_bool(q, 0, 0);
		PQclear(q);
		if (in_combination) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_putf(&m,
				    "la source « %s » est dans la combinaison (poids > 0) alors que Ginan part des orbites "
				    "combinées (%s) : orbites comptées deux fois ; poids 0 (comparée seulement), ou un autre "
				    "flux d'orbites pour Ginan",
				    MH_GINAN_SOURCE_NAME, s.output_mountpoint);
			note_push(&ns, m.data ? m.data : "");
			if (mh_buf_failed(&m))
				ns.b.failed = true;
			mh_buf_free(&m);
		}
	}
	if (!orbit)
		note_push(&ns, "aucun flux SSR d'orbites : Ginan part des éphémérides radiodiffusées seules");
	if (!dir) {
		r->status = strdup("no_dir");
		note_front(&ns, "HUB_GINAN_DIR non défini : aucun fichier écrit");
		if (mh_buf_failed(&ns.b) || !r->status || !(r->detail = note_text(&ns))) {
			mh_buf_puts(err, "mémoire");
			goto out;
		}
		store(db, r);
		rc = 0;
		goto out;
	}
	if (!s.ginan_password || !*s.ginan_password) {
		r->status = strdup("error");
		r->detail = strdup("mot de passe de la source Ginan absent (redémarrer le back-office)");
		if (!r->status || !r->detail) {
			mh_buf_puts(err, "mémoire");
			goto out;
		}
		store(db, r);
		rc = 0;
		goto out;
	}
	{
		const mh_ginan_skipped *sk = nullptr;
		mh_ginan_skipped *skc = calloc(r->n_skipped + 1, sizeof *skc);
		if (!skc) {
			mh_buf_puts(err, "mémoire");
			goto out;
		}
		for (size_t i = 0; i < r->n_skipped; i++)
			skc[i] = (mh_ginan_skipped){r->skipped[i].mountpoint, r->skipped[i].reason};
		sk = skc;
		mh_ginan_render_stations(&s, caster, r->stations, r->n_stations, sk, r->n_skipped, label, &files);
		free(skc);
	}
	mh_ginan_render_secret(s.ginan_password, &secret);
	if (mh_buf_failed(&files) || mh_buf_failed(&secret)) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	int w = write_files(dir, files.data ? files.data : "", files.len, secret.data ? secret.data : "", secret.len);
	if (w >= 0 && mark_off(dir, false) != 0)
		w = -1;
	if (w >= 0) {
		r->written = w == 1;
		r->status = strdup(w == 1 ? "written" : "unchanged");
	} else {
		int e = errno;
		r->status = strdup("error");
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_putf(&m, "écriture dans %s : %s (os error %d)", dir, strerror(e), e);
		note_front(&ns, m.data ? m.data : "");
		if (mh_buf_failed(&m))
			ns.b.failed = true;
		mh_buf_free(&m);
	}
	if (!r->status) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	/* Ginan publie-t-il ? Alerte si les fichiers sont prêts depuis longtemps et que rien n'arrive. */
	mh_ginan_stream st = stream(db, s.ginan_mountpoint);
	mh_ginan_instant first = {0};
	PGresult *q = mh_q(db, "SELECT written_at FROM ginan_state WHERE id = 1", 0, nullptr, nullptr);
	if (mh_db_ok(q) && PQntuples(q) > 0)
		first = instant_col(q, 0, 0);
	PQclear(q);
	if (r->written && !first.has)
		first = now_instant();
	mh_ginan_instant last_seen = st.last_seen;
	if (mh_ginan_silent(st.live, last_seen, first, r->n_stations, now_instant())) {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_putf(&m,
			    "Ginan ne publie pas sur %s : conteneur ginan démarré (profil compose « ginan ») ? journal : "
			    "docker compose logs ginan",
			    s.ginan_mountpoint);
		if (!mh_buf_failed(&m))
			(void)mh_alert_raise_mp(db, MH_GINAN_SILENT_ALERT, "warning", "ginan", s.ginan_mountpoint,
						m.data);
		mh_buf_free(&m);
	} else if (st.live) {
		(void)mh_alert_resolve(db, MH_GINAN_SILENT_ALERT);
	}
	r->has_stream = true;
	r->stream = st;
	if (mh_buf_failed(&ns.b)) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	if (ns.n && !(r->detail = note_text(&ns))) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	store(db, r);
	rc = 0;
out:
	if (rc != 0)
		mh_ginan_report_free(r);
	PQclear(rs);
	PQclear(rb);
	free(bs);
	mh_buf_free(&ns.b);
	mh_buf_free(&files);
	mh_buf_free(&secret);
	return rc;
}
