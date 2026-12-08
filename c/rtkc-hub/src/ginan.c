/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ginan en mode réseau : port de crates/hub/src/ginan.rs (partie sans base de données). Voir
 * ginan.h ; chaque fonction porte le nom de la fonction Rust qu'elle reproduit.
 */
#include "ginan.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "chrono.h"
#include "engine.h"
#include "ppp.h"
#include "gnss_engine/ge_frames.h"
#include "gnss_engine/ge_models.h"
#include "text.h"

#include "mh_common.h"

/* ---- outils de texte (UTF-8 valide) ---- */

static bool is_alnum(unsigned char c)
{
	return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static char upper(char c)
{
	return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

/* Égalité d'une tranche et d'un texte terminé. */
static bool slice_is(const char *s, size_t n, const char *lit)
{
	return strlen(lit) == n && !memcmp(s, lit, n);
}

/* ---- réglages ---- */

const char *mh_ginan_orbit_mountpoint(const mh_ginan_settings *s, size_t *n)
{
	if (s->ginan_orbit_mountpoint) {
		size_t a, l;
		mh_trim_unicode(s->ginan_orbit_mountpoint, strlen(s->ginan_orbit_mountpoint), &a, &l);
		if (!l)
			return nullptr;
		*n = l;
		return s->ginan_orbit_mountpoint + a;
	}
	if (!s->enabled)
		return nullptr;
	*n = strlen(s->output_mountpoint);
	return s->output_mountpoint;
}

void mh_ginan_stream_ids(const mh_ginan_settings *s, int32_t *provider, int32_t *solution)
{
	int32_t p = s->provider_id < 0 ? 0 : s->provider_id > 65535 ? 65535 : s->provider_id;
	int32_t q = s->solution_id < 0 ? 0 : s->solution_id > 15 ? 15 : s->solution_id;
	*provider = p;
	*solution = (q + 1) % 16;
}

/* ---- identifiants ---- */

/* id_seed : au plus 4 caractères dans `out` (terminé), rend leur nombre. */
static size_t id_seed(const char *identifier, const char *mountpoint, char out[5])
{
	size_t a, l;
	mh_trim_unicode(identifier, strlen(identifier), &a, &l);
	const unsigned char *b = (const unsigned char *)identifier + a;
	bool code = false;
	if (l == 4) {
		code = is_alnum(b[0]) && is_alnum(b[1]) && is_alnum(b[2]) && is_alnum(b[3]);
	} else if (l == 9) {
		code = true;
		for (size_t i = 0; i < 4; i++)
			code = code && is_alnum(b[i]);
		for (size_t i = 4; i < 6; i++)
			code = code && b[i] >= '0' && b[i] <= '9';
		for (size_t i = 6; i < 9; i++)
			code = code && ((b[i] >= 'A' && b[i] <= 'Z') || (b[i] >= 'a' && b[i] <= 'z'));
	}
	const char *src = code ? identifier + a : mountpoint;
	size_t sn = code ? l : strlen(mountpoint), k = 0;
	/* Les octets d'un caractère non ASCII sont tous ≥ 0x80 : aucun n'est alphanumérique ASCII. */
	for (size_t i = 0; i < sn && k < 4; i++)
		if (is_alnum((unsigned char)src[i]))
			out[k++] = upper(src[i]);
	out[k] = '\0';
	return k;
}

static bool taken_has(const char *const *taken, size_t nt, const char *s)
{
	for (size_t i = 0; i < nt; i++)
		if (!strcmp(taken[i], s))
			return true;
	return false;
}

bool mh_ginan_pick_id(const char *identifier, const char *mountpoint, const char *const *taken, size_t nt, char out[5])
{
	static const char alph[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
	char seed[5];
	for (size_t k = id_seed(identifier, mountpoint, seed); k < 4; k++)
		seed[k] = '0';
	seed[4] = '\0';
	memcpy(out, seed, 5);
	if (!taken_has(taken, nt, out))
		return true;
	for (size_t i = 0; i < 36; i++) {
		memcpy(out, seed, 5);
		out[3] = alph[i];
		if (!taken_has(taken, nt, out))
			return true;
	}
	for (size_t i = 0; i < 36; i++)
		for (size_t j = 0; j < 36; j++) {
			memcpy(out, seed, 5);
			out[2] = alph[i];
			out[3] = alph[j];
			if (!taken_has(taken, nt, out))
				return true;
		}
	return false;
}

/* ---- antennes ---- */

static bool ascii(const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)s[i] >= 0x80)
			return false;
	return true;
}

bool mh_ginan_sinex_antenna(const char *a, char out[21])
{
	size_t n = strlen(a), pos = 0, ts, tl, rs, rl, xs, xl;
	if (!mh_next_word(a, n, &pos, &ts, &tl))
		return false;
	const char *r = "NONE";
	if (mh_next_word(a, n, &pos, &rs, &rl))
		r = a + rs;
	else
		rl = 4;
	if (mh_next_word(a, n, &pos, &xs, &xl) || tl > 16 || rl > 4 || !ascii(a + ts, tl) || !ascii(r, rl))
		return false;
	/* format!("{t:<16}{r:>4}") en majuscules ASCII */
	memset(out, ' ', 20);
	for (size_t i = 0; i < tl; i++)
		out[i] = upper(a[ts + i]);
	for (size_t i = 0; i < rl; i++)
		out[20 - rl + i] = upper(r[i]);
	out[20] = '\0';
	return true;
}

/* ---- station ---- */

void mh_ginan_station_free(mh_ginan_station *st)
{
	free(st->id);
	free(st->mountpoint);
	free(st->receiver_type);
	st->id = st->mountpoint = st->receiver_type = nullptr;
}

static char *dup_n(const char *s, size_t n)
{
	char *p = malloc(n + 1);
	if (p) {
		memcpy(p, s, n);
		p[n] = '\0';
	}
	return p;
}

int mh_ginan_station_of(const mh_ginan_base *b, const ge_antex *atx, ge_epoch t, mh_ginan_station *out, mh_buf *reason)
{
	*out = (mh_ginan_station){0};
	if (!strcmp(b->origin, "remote")) {
		mh_buf_puts(reason, "flux lu sur un caster externe : il n'est pas servi par le caster du hub");
		return mh_buf_failed(reason) ? -1 : 1;
	}
	if (!b->ginan_id) {
		mh_buf_puts(reason, "identifiant Ginan pas encore attribué");
		return mh_buf_failed(reason) ? -1 : 1;
	}
	size_t ra = 0, rl = 0;
	if (b->antenna)
		mh_trim_unicode(b->antenna, strlen(b->antenna), &ra, &rl);
	if (!b->antenna || !rl || mh_survey_is_null_antenna(b->antenna + ra, rl)) {
		mh_buf_puts(reason,
			    "antenne réelle inconnue (antenne nulle annoncée) : renseigner l'antenne réelle de la base");
		return mh_buf_failed(reason) ? -1 : 1;
	}
	char *real = dup_n(b->antenna + ra, rl);
	if (!real)
		return -1;
	char type[21];
	bool lu = mh_ginan_sinex_antenna(real, type);
	if (!lu)
		mh_buf_putf(reason, "nom d'antenne illisible : « %s »", real);
	free(real);
	if (!lu)
		return mh_buf_failed(reason) ? -1 : 1;
	if (!b->has_ref[0] || !b->has_ref[1] || !b->has_ref[2]) {
		mh_buf_puts(reason, "position de référence inconnue");
		return mh_buf_failed(reason) ? -1 : 1;
	}
	mh_ref_point point = mh_ppp_ref_point_of(b->ref_point, b->announced_antenna);
	const char *serial = b->antenna_serial ? b->antenna_serial : "";
	const ge_antenna_model *model = atx ? ge_antex_receiver(atx, type, 20, serial, strlen(serial)) : nullptr;
	double d[3];
	if (!mh_ppp_arp_to_point_enu(point, model, b->has_arp_height, b->arp_height_m, d)) {
		if (point == MH_RP_APC_L1 && !atx)
			mh_buf_puts(reason, "référence au centre de phase L1 et ANTEX absent (PPP_ANTEX) : ARP inconnu");
		else if (point == MH_RP_APC_L1) {
			size_t a, l;
			mh_trim_unicode(type, 20, &a, &l);
			mh_buf_putf(reason,
				    "référence au centre de phase L1 et PCO L1 de « %.*s » absent de l'ANTEX : ARP inconnu",
				    (int)(a + l), type);
		} else
			mh_buf_puts(reason, "référence au repère au sol et hauteur d'antenne inconnue : ARP inconnu");
		return mh_buf_failed(reason) ? -1 : 1;
	}
	/* ppp::shift_enu(reference, -d) */
	const double neg[3] = {-d[0], -d[1], -d[2]};
	double arp[3];
	mh_ppp_shift_enu(b->ref, neg, arp);
	/* ppp::frame_of(ref_frame).to_itrf2020(arp, t) */
	ge_ref_frame f = !strcmp(mh_ppp_frame_of(b->ref_frame), "ITRF2020") ? GE_FRAME_ITRF2020 : GE_FRAME_ETRF2000;
	ge_ref_frame_to_itrf2020(f, arp, t, out->apriori_itrf2020);
	memcpy(out->antenna_type, type, sizeof type);
	out->id = strdup(b->ginan_id);
	out->mountpoint = strdup(b->mountpoint);
	bool ok = out->id && out->mountpoint;
	if (ok && b->receiver_type) {
		size_t a, l;
		mh_trim_unicode(b->receiver_type, strlen(b->receiver_type), &a, &l);
		if (l) {
			/* chars().take(20) */
			const unsigned char *s = (const unsigned char *)b->receiver_type + a;
			size_t i = 0;
			uint32_t cp;
			for (int c = 0; c < 20 && i < l; c++)
				i += mh_utf8_dec(s + i, l - i, &cp);
			ok = (out->receiver_type = dup_n(b->receiver_type + a, i)) != nullptr;
		}
	}
	if (!ok) {
		mh_ginan_station_free(out);
		return -1;
	}
	return 0;
}

/* ---- rendu ---- */

/* q : chaîne YAML entre guillemets doubles. */
static void q(mh_buf *o, const char *s, size_t n)
{
	mh_buf_putc(o, '"');
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c == '"')
			mh_buf_puts(o, "\\\"");
		else if (c == '\\')
			mh_buf_puts(o, "\\\\");
		else if (c < 0x20)
			mh_buf_putf(o, "\\x%02x", c);
		else
			mh_buf_putc(o, (char)c);
	}
	mh_buf_putc(o, '"');
}

static void qs(mh_buf *o, const char *s)
{
	q(o, s, strlen(s));
}

/* comment : sauts de ligne remplacés par des espaces. */
static void comment(mh_buf *o, const char *s)
{
	for (; *s; s++)
		mh_buf_putc(o, (*s == '\n' || *s == '\r') ? ' ' : *s);
}

/* format!("{:.4}", v) */
static void f4(mh_buf *o, double v)
{
	if (isnan(v))
		mh_buf_puts(o, "NaN");
	else if (isinf(v))
		mh_buf_puts(o, v < 0 ? "-inf" : "inf");
	else
		mh_buf_putf(o, "%.4f", v);
}

void mh_ginan_render_stations(const mh_ginan_settings *s, const char *caster, const mh_ginan_station *st, size_t ns,
			      const mh_ginan_skipped *sk, size_t nk, const char *epoch, mh_buf *o)
{
	mh_buf root;
	mh_buf_init(&root, 0);
	mh_buf_putf(&root, "http://%s/", caster);
	mh_buf_puts(o, "# Généré par le Hub de RTK Community (gnss-ssr) — ne pas modifier : réécrit quand les bases ou les\n");
	mh_buf_puts(o, "# réglages changent. Partie « réseau » de la configuration de Ginan, lue après reseau.yaml et\n");
	mh_buf_puts(o, "# avant secret.yaml : pea --config reseau.yaml stations.yaml secret.yaml\n");
	mh_buf_putf(o, "# Positions a priori : ARP en ITRF2020 au %s (référence validée du hub, antenne réelle).\n", epoch);
	mh_buf_putf(o, "# %zu base(s) donnée(s) à Ginan", ns);
	if (!nk) {
		mh_buf_puts(o, ".\n");
	} else {
		mh_buf_puts(o, " ; écartées :\n");
		for (size_t i = 0; i < nk; i++) {
			mh_buf_puts(o, "#   - ");
			comment(o, sk[i].mountpoint);
			mh_buf_puts(o, " : ");
			comment(o, sk[i].reason);
			mh_buf_putc(o, '\n');
		}
	}
	size_t on = 0;
	const char *orbit = mh_ginan_orbit_mountpoint(s, &on);
	mh_buf_puts(o, "inputs:\n  satellite_data:\n");
	mh_buf_puts(o, "    satellite_data_root: ");
	q(o, root.data ? root.data : "", root.len);
	mh_buf_putc(o, '\n');
	mh_buf_puts(o, "    rtcm_inputs:\n      ssr_antenna_offset: APC\n");
	if (!s->eph_enabled && !orbit) {
		mh_buf_puts(o, "      rtcm_inputs: []\n");
	} else {
		mh_buf_puts(o, "      rtcm_inputs:\n");
		if (s->eph_enabled) {
			mh_buf_puts(o, "        - ");
			qs(o, s->eph_mountpoint);
			mh_buf_putc(o, '\n');
		}
		if (orbit) {
			mh_buf_puts(o, "        - ");
			q(o, orbit, on);
			mh_buf_putc(o, '\n');
		}
	}
	mh_buf_puts(o, "  gnss_observations:\n");
	mh_buf_puts(o, "    gnss_observations_root: ");
	q(o, root.data ? root.data : "", root.len);
	mh_buf_putc(o, '\n');
	if (!ns) {
		mh_buf_puts(o, "    rtcm_inputs: {}\n");
	} else {
		mh_buf_puts(o, "    rtcm_inputs:\n");
		for (size_t i = 0; i < ns; i++) {
			mh_buf_putf(o, "      %s: [", st[i].id);
			qs(o, st[i].mountpoint);
			mh_buf_puts(o, "]\n");
		}
	}
	mh_buf_puts(o, "satellite_options:\n  global:\n    models:\n      pos:\n");
	mh_buf_putf(o, "        sources: %s\n", orbit ? "[SSR, BROADCAST]" : "[BROADCAST]");
	if (ns) {
		mh_buf_puts(o, "receiver_options:\n");
		for (size_t i = 0; i < ns; i++) {
			mh_buf_putf(o, "  %s:\n", st[i].id);
			mh_buf_puts(o, "    aliases: [" MH_GINAN_ALIAS "]\n");
			mh_buf_puts(o, "    antenna_type: ");
			qs(o, st[i].antenna_type);
			mh_buf_putc(o, '\n');
			if (st[i].receiver_type) {
				mh_buf_puts(o, "    receiver_type: ");
				qs(o, st[i].receiver_type);
				mh_buf_putc(o, '\n');
			}
			mh_buf_puts(o, "    apriori_position: [");
			f4(o, st[i].apriori_itrf2020[0]);
			mh_buf_puts(o, ", ");
			f4(o, st[i].apriori_itrf2020[1]);
			mh_buf_puts(o, ", ");
			f4(o, st[i].apriori_itrf2020[2]);
			mh_buf_puts(o, "]\n");
			mh_buf_puts(o, "    models:\n      eccentricity:\n        enable: true\n        offset: [0.0, 0.0, 0.0]\n");
		}
	}
	int32_t provider, solution;
	mh_ginan_stream_ids(s, &provider, &solution);
	const char *label = s->ginan_mountpoint;
	mh_buf_puts(o, "outputs:\n  ssr_outputs:\n");
	mh_buf_putf(o, "    ephemeris_sources: [%s]\n", orbit ? "SSR" : "BROADCAST");
	mh_buf_puts(o, "  streams:\n");
	mh_buf_puts(o, "    labels: [");
	qs(o, label);
	mh_buf_puts(o, "]\n");
	mh_buf_putf(o, "    %s:\n", label);
	mh_buf_reset(&root);
	mh_buf_putf(&root, "http://<USER>:<PASS>@%s/%s", caster, label);
	mh_buf_puts(o, "      url: ");
	q(o, root.data ? root.data : "", root.len);
	mh_buf_putc(o, '\n');
	mh_buf_putf(o, "      provider_id: %" PRId32 "\n      solution_id: %" PRId32 "\n", provider, solution);
	mh_buf_puts(o, "      messages:\n");
	static const unsigned msgs[6][2] = {{1060, 5}, {1059, 30}, {1265, 30}, {1243, 5}, {1242, 30}, {1267, 30}};
	for (size_t i = 0; i < 6; i++)
		mh_buf_putf(o, "        rtcm_%u: { udi: %u }\n", msgs[i][0], msgs[i][1]);
	if (mh_buf_failed(&root))
		o->failed = true;
	mh_buf_free(&root);
}

void mh_ginan_render_secret(const char *password, mh_buf *o)
{
	mh_buf_puts(o, "# Généré par le Hub de RTK Community — secret : compte de la source Ginan sur le caster du hub.\n"
		       "outputs:\n  metadata:\n    user: ");
	qs(o, MH_GINAN_UPLOAD_USER);
	mh_buf_puts(o, "\n    pass: ");
	qs(o, password);
	mh_buf_putc(o, '\n');
}

/* ---- écriture ---- */

/* Contenu du fichier égal à `content` ? (std::fs::read_to_string réussi et égal : un contenu
 * égal à un texte UTF-8 valide est lui-même valide.) */
static bool same_content(const char *path, const char *content, size_t n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	bool same = true;
	size_t off = 0;
	char b[8192];
	for (;;) {
		ssize_t r = read(fd, b, sizeof b);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			same = false;
			break;
		}
		if (r == 0)
			break;
		if ((size_t)r > n - off || memcmp(b, content + off, (size_t)r)) {
			same = false;
			break;
		}
		off += (size_t)r;
	}
	close(fd);
	return same && off == n;
}

int mh_ginan_write_if_changed(const char *path, const char *content, size_t n, unsigned mode)
{
	struct stat sb;
	if (same_content(path, content, n) && stat(path, &sb) == 0 && (sb.st_mode & 0777) == mode)
		return 0;
	/* Path::parent et Path::file_name (chemin qui finit par un nom de fichier). */
	size_t pl = strlen(path);
	while (pl > 1 && path[pl - 1] == '/')
		pl--;
	size_t cut = pl;
	while (cut > 0 && path[cut - 1] != '/')
		cut--;
	const char *name = path + cut;
	size_t nl = pl - cut;
	size_t dl = cut;
	if (dl > 1)
		dl--; /* sans le « / » final, sauf pour la racine */
	if (!nl || slice_is(name, nl, ".."))
		name = "ginan", nl = 5;
	mh_buf tmp;
	mh_buf_init(&tmp, 0);
	if (pl == 1 && path[0] == '/') {
		mh_buf_puts(&tmp, "./.ginan.tmp"); /* parent de « / » : aucun, « . » */
	} else {
		mh_buf_put(&tmp, path, dl);
		if (dl && !(dl == 1 && path[0] == '/'))
			mh_buf_putc(&tmp, '/');
		mh_buf_putc(&tmp, '.');
		mh_buf_put(&tmp, name, nl);
		mh_buf_puts(&tmp, ".tmp");
	}
	if (mh_buf_failed(&tmp)) {
		mh_buf_free(&tmp);
		errno = ENOMEM;
		return -1;
	}
	int ret = -1, err = 0;
	(void)unlink(tmp.data);
	int fd = open(tmp.data, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, (mode_t)mode);
	if (fd < 0) {
		err = errno;
		goto out;
	}
	for (size_t off = 0; off < n;) {
		ssize_t w = write(fd, content + off, n - off);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			err = errno;
			close(fd);
			goto out;
		}
		off += (size_t)w;
	}
	if (fsync(fd) != 0) {
		err = errno;
		close(fd);
		goto out;
	}
	close(fd);
	if (chmod(tmp.data, (mode_t)mode) != 0 || rename(tmp.data, path) != 0) {
		err = errno;
		goto out;
	}
	ret = 1;
out:
	mh_buf_free(&tmp);
	if (ret < 0)
		errno = err;
	return ret;
}

/* ---- époque et silence ---- */

void mh_ginan_apriori_epoch(double now_unix_s, ge_epoch *t, char label[48])
{
	/* `as i64` : saturé, NaN → 0 */
	int64_t secs = isnan(now_unix_s)		     ? 0
		       : now_unix_s >= 9223372036854775807.0 ? INT64_MAX
		       : now_unix_s <= -9223372036854775808.0 ? INT64_MIN
							     : (int64_t)now_unix_s;
	/* Horodate::from_timestamp(secs, 0), sinon Horodate::now() */
	if (secs < -8334601228800 || secs > 8210266876799) {
		struct timespec ts;
		secs = clock_gettime(CLOCK_REALTIME, &ts) == 0 ? (int64_t)ts.tv_sec : 0;
	}
	int64_t days = secs >= 0 ? secs / 86400 : -((-secs + 86399) / 86400);
	int64_t y, m, d;
	mh_civil_from_days(days, &y, &m, &d);
	int64_t first = mh_days_from_civil(y, m, 1) * 86400;
	*t = ge_epoch_from_unix_utc((double)first, nullptr);
	/* format("%Y-%m-%d") : {année:04} de 0 à 9999, sinon {année:+05} */
	if (y >= 0 && y <= 9999)
		snprintf(label, 48, "%04" PRId64 "-%02" PRId64 "-01", y, m);
	else
		snprintf(label, 48, "%c%04" PRId64 "-%02" PRId64 "-01", y < 0 ? '-' : '+', y < 0 ? -y : y, m);
}

/* (now - t).whole_seconds() ≥ SILENT_AFTER_S */
static bool old(mh_ginan_instant t, mh_ginan_instant now)
{
	if (!t.has)
		return false;
	int64_t s = now.secs - t.secs;
	int32_t ns = now.nanos - t.nanos;
	if (s > 0 && ns < 0)
		s--;
	else if (s < 0 && ns > 0)
		s++;
	return s >= MH_GINAN_SILENT_AFTER_S;
}

bool mh_ginan_silent(bool live, mh_ginan_instant last_seen, mh_ginan_instant first_written, size_t n_stations,
		     mh_ginan_instant now)
{
	if (live || !n_stations)
		return false;
	return old(first_written, now) && (!last_seen.has || old(last_seen, now));
}
