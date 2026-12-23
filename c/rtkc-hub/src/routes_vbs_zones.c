/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Forme et surface des tuiles de vbsd par zone, PROPRE AU HUB C (voir vbs_zones.h ; ROUTES_C_SEUL
 * de tools/routes_rust.py, le hub Rust répond 404). Écrit en salle blanche à partir de la fiche
 * d'interface de vbsd (§ 3 bis), sans lecture du code de vbsd ni de son patch.
 *
 *   GET /api/v1/vbs/zones/settings  personnel : réglage, fichier écrit, zones en service
 *   PUT /api/v1/vbs/zones/settings  administrateur : {enabled, zones (facultatif si éteint)}
 *
 * Désactivé par défaut : aucun fichier de zones, vbsd garde sa grille unique (--tiles). Allumé :
 * le hub valide les zones (règles de la fiche), écrit zones.txt dans le dossier des fichiers de
 * vbsd (atomiquement) ; éteint : il l'efface et garde les zones en base pour plus tard. Chaque
 * changement est journalisé. vbsd ne relit pas ce fichier au SIGHUP : rien ne change avant son
 * redémarrage, que le hub ne fait pas (action réelle sur le serveur) ; la réponse dit si le
 * service tourne avec le réglage enregistré (copie en service déposée par son conteneur) et ce que
 * le conteneur a dit du fichier (appliqué, refusé avec la ligne de vbsd, vbsd sans --zones).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "comptes.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_vbs_zones.h"
#include "sql_rust.h"
#include "vbs.h"
#include "vbs_zones.h"

#include "mh_common.h"

static const char RESTART_NOTE[] =
	"vbsd ne relit pas les zones au rechargement : le réglage s'applique au prochain redémarrage du "
	"conteneur de vbsd (les rovers du VBS sont alors coupés), que le hub ne fait pas lui-même";

static const char *conf_dir(const mh_config *cfg)
{
	return cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs";
}

/* Réglage : 1 enregistré ; 0 absent (éteint, aucune zone) ; -3 illisible (éteint) ; -2 base en
 * échec. `en` et `z` (à libérer) : zones enregistrées, même éteintes. */
static int etat(mh_db *db, bool *en, mh_vbsz_zones *z)
{
	*en = false;
	z->v = nullptr;
	z->n = 0;
	const char *v[1] = {MH_VBSZ_CLE};
	PGresult *q = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(q)) {
		out = 0;
		if (PQntuples(q) > 0 && !PQgetisnull(q, 0, 0)) {
			const char *s = PQgetvalue(q, 0, 0);
			size_t n = strlen(s);
			json_error_t e;
			json_t *j = n <= MH_VBSZ_REGLAGE_MAX ? json_loadb(s, n, JSON_REJECT_DUPLICATES, &e) : nullptr;
			json_t *a = json_object_get(j, "enabled"), *zs = json_object_get(j, "zones");
			char err[512];
			out = -3;
			if (json_is_boolean(a) && (json_is_null(zs) || json_array_size(zs) == 0)) {
				*en = false;
				out = json_is_true(a) ? -3 : 1; /* allumé sans zone : illisible */
			} else if (json_is_boolean(a) && mh_vbsz_depuis_json(zs, z, err, sizeof err) == 0) {
				*en = json_is_true(a);
				out = 1;
			}
			json_decref(j);
		}
	}
	PQclear(q);
	return out;
}

static mh_db *entree(mh_ctx *c, mh_user *u, bool admin)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (!(admin ? mh_require(c, u, MH_ROLE_ADMIN) : mh_staff(c, u)) ||
	    (admin && !mh_vbs_exploitation(c, db, u))) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* Lit au plus cap octets d'un fichier ordinaire : 1 lu (à libérer), 0 absent, -1 erreur. */
static int lire(const char *p, size_t cap, char **out, size_t *n)
{
	*out = nullptr;
	*n = 0;
	int fd = open(p, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return errno == ENOENT ? 0 : -1;
	char *b = malloc(cap + 1);
	if (!b) {
		close(fd);
		return -1;
	}
	while (*n < cap) {
		ssize_t k = read(fd, b + *n, cap - *n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			break;
		*n += (size_t)k;
	}
	close(fd);
	b[*n] = '\0';
	*out = b;
	return 1;
}

/* Écrit (fichier temporaire, puis renommage, 0644) ou efface (texte nullptr) zones.txt. */
static int ecrire(const char *dir, const char *txt, char *err, size_t el)
{
	char p[4200], t[4200];
	if ((size_t)snprintf(p, sizeof p, "%s/%s", dir, MH_VBSZ_FICHIER) >= sizeof p ||
	    (size_t)snprintf(t, sizeof t, "%s/.%s.tmp", dir, MH_VBSZ_FICHIER) >= sizeof t) {
		snprintf(err, el, "chemin trop long");
		return -1;
	}
	if (!txt) {
		if (unlink(p) != 0 && errno != ENOENT) {
			snprintf(err, el, "%.300s : %s", p, strerror(errno));
			return -1;
		}
		return 0;
	}
	int fd = open(t, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
	if (fd < 0) {
		snprintf(err, el, "%.300s : %s", t, strerror(errno));
		return -1;
	}
	(void)fchmod(fd, 0644);
	size_t n = strlen(txt), off = 0;
	int e = 0;
	while (off < n) {
		ssize_t k = write(fd, txt + off, n - off);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0) {
			e = errno;
			break;
		}
		off += (size_t)k;
	}
	if (!e && fsync(fd) != 0)
		e = errno;
	if (close(fd) != 0 && !e)
		e = errno;
	if (!e && rename(t, p) != 0)
		e = errno;
	if (e) {
		unlink(t);
		snprintf(err, el, "%.300s : %s", p, strerror(e));
		return -1;
	}
	return 0;
}

/* {present, matches_setting} d'un fichier comparé au texte attendu (nullptr : aucun fichier). */
static json_t *compare(const char *p, const char *attendu, bool *pareil)
{
	char *b;
	size_t n;
	int r = lire(p, MH_VBSZ_FICHIER_MAX, &b, &n);
	*pareil = r == 0 ? attendu == nullptr : r == 1 && attendu && strlen(attendu) == n && !memcmp(b, attendu, n);
	json_t *o = r < 0 ? json_pack("{s:n, s:n, s:s}", "present", "matches_setting", "reason", strerror(errno))
			  : json_pack("{s:b, s:b}", "present", r == 1, "matches_setting", *pareil);
	free(b);
	return o;
}

/* État dit par le conteneur de vbsd au démarrage (zones-etat.txt, à côté de la copie en service). */
static json_t *verdict(const char *serv)
{
	char p[4300];
	const char *s = strrchr(serv, '/');
	snprintf(p, sizeof p, "%.*s/zones-etat.txt", s ? (int)(s - serv) : 1, s ? serv : ".");
	char *b;
	size_t n;
	if (lire(p, 400, &b, &n) != 1)
		return json_pack("{s:n, s:s}", "state", "reason",
				 "état non déposé par le conteneur de vbsd (pas encore redémarré avec cette version)");
	while (n && (b[n - 1] == '\n' || b[n - 1] == '\r'))
		b[--n] = '\0';
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)b[i] < 0x20 || (unsigned char)b[i] == 0x7f)
			b[i] = ' ';
	const char *st = "unknown", *line = nullptr;
	if (!strcmp(b, "applied") || !strcmp(b, "none") || !strcmp(b, "unsupported") || !strcmp(b, "unwritable"))
		st = b;
	else if (!strncmp(b, "refused ", 8)) {
		st = "refused";
		line = b + 8;
	}
	json_t *o = json_pack("{s:s, s:s?}", "state", st, "vbsd_line", line);
	free(b);
	return o;
}

static void repondre(mh_ctx *c, const mh_config *cfg, int m, bool en, const mh_vbsz_zones *z)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	char *txt = z->n ? mh_vbsz_texte(z) : nullptr;
	const char *attendu = en ? txt : nullptr;
	char p[4200];
	snprintf(p, sizeof p, "%s/%s", conf_dir(cfg), MH_VBSZ_FICHIER);
	bool f_ok = false, s_ok = false;
	json_t *file = compare(p, attendu, &f_ok);
	char serv[4200];
	json_t *svc;
	bool connu = cfg->vbsd_bin && *cfg->vbsd_bin;
	if (connu) {
		(void)mh_vbs_zones_en_service(cfg, serv, sizeof serv);
		svc = compare(serv, attendu, &s_ok);
		if (svc)
			json_object_set_new(svc, "container", verdict(serv));
	} else {
		svc = json_pack("{s:n, s:n, s:s}", "present", "matches_setting", "reason",
				"VBSD_BIN absent : copie en service inconnue ici");
	}
	json_t *zs = mh_vbsz_json(z);
	json_t *doc = json_pack("{s:b, s:s, s:b, s:b, s:o, s:o, s:o, s:o, s:s, s:{s:i, s:i, s:i, s:i, s:i}}",
				"enabled", en, "origin", m == 1 ? "reglage" : "defaut", "default_enabled", 0,
				"setting_unreadable", m == -3, "zones", zs ? zs : json_array(), "file", file ? file : json_null(),
				"in_service", svc ? svc : json_null(), "restart_needed",
				connu ? json_boolean(!s_ok) : json_null(), "restart_note", RESTART_NOTE, "limits",
				"zones_max", MH_VBSZ_ZONES_MAX, "area_km2_min", MH_VBSZ_SURFACE_MIN, "area_km2_max",
				MH_VBSZ_SURFACE_MAX, "polygon_vertices_max", MH_VBSZ_SOMMETS_MAX, "vertices_total_max",
				MH_VBSZ_SOMMETS_TOTAL);
	free(txt);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/vbs/zones/settings */
void mh_h_c_seul_vbs_zones_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	bool en;
	mh_vbsz_zones z;
	int m = etat(db, &en, &z);
	repondre(c, &c->app->cfg, m, en, &z);
	mh_vbsz_free(&z);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/vbs/zones/settings : {enabled, zones}. zones facultatif : les zones enregistrées sont
 * gardées ; allumer sans aucune zone est refusé. */
void mh_h_c_seul_vbs_zones_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, ZS, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}, [ZS] = {.name = "zones", .type = MH_T_OPT_VALUE}};
	mh_vbsz_zones avant = {0}, apres = {0};
	char *txt = nullptr, *txt0 = nullptr;
	json_t *zj = nullptr;
	if (mh_body_deny(c, "VbsZonesSettings", f, NF) != 0)
		goto out;
	bool en0;
	int m = etat(db, &en0, &avant);
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	bool en = f[EN].b;
	char err[512] = "";
	txt0 = avant.n ? mh_vbsz_texte(&avant) : nullptr;
	if (avant.n && !txt0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const json_t *demande = f[ZS].present ? f[ZS].j : nullptr;
	json_t *copie = demande ? nullptr : mh_vbsz_json(&avant); /* zones absentes : celles d'avant */
	const json_t *src = demande ? demande : copie;
	if (src && json_array_size(src) > 0 && mh_vbsz_depuis_json(src, &apres, err, sizeof err) != 0) {
		json_decref(copie);
		char msg[600];
		snprintf(msg, sizeof msg, "zones de vbsd : %s", err);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, msg, 0);
		goto done;
	}
	json_decref(copie);
	if (demande && !json_is_array(demande)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "zones de vbsd : zones : tableau attendu", 0);
		goto done;
	}
	if (en && apres.n == 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "zones de vbsd : au moins une zone pour allumer le réglage", 0);
		goto done;
	}
	zj = mh_vbsz_json(&apres);
	txt = apres.n ? mh_vbsz_texte(&apres) : nullptr;
	if (!zj || (apres.n && !txt) || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	char *zs = json_dumps(zj, JSON_COMPACT);
	const char *v[3] = {MH_VBSZ_CLE, en ? "true" : "false", zs ? zs : "[]"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', "
			   "$2::boolean, 'zones', $3::jsonb), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   3, v, nullptr);
	bool ok = mh_db_ok(r) && zs;
	PQclear(r);
	bool change = m != 1 || en0 != en || (txt0 == nullptr) != (txt == nullptr) || (txt0 && txt && strcmp(txt0, txt));
	if (ok && change) {
		char id[32];
		mh_i64s(u.id, id);
		json_t *noms = json_array();
		for (size_t i = 0; noms && i < apres.n; i++)
			json_array_append_new(noms, json_string(apres.v[i].nom));
		json_t *det = json_pack("{s:b, s:b, s:I, s:o}", "enabled", en, "previous_enabled", en0, "zones",
					(json_int_t)apres.n, "names", noms ? noms : json_array());
		char *ds = det ? json_dumps(det, JSON_COMPACT) : nullptr;
		json_decref(det);
		const char *lv[5] = {id, "vbs_zones_settings", MH_VBSZ_CLE, "", ds ? ds : "{}"};
		static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		PGresult *lr = mh_qt(db, SQL_MODERATION_LOG, 5, lv, nullptr, t);
		ok = mh_db_ok(lr) && ds;
		PQclear(lr);
		free(ds);
	}
	free(zs);
	/* Fichier écrit avant la validation : un réglage enregistré mais pas écrit serait trompeur. */
	int w = ok ? ecrire(conf_dir(&c->app->cfg), en ? txt : nullptr, err, sizeof err) : 0;
	if (!ok || w < 0 || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		if (ok && w == 0) {
			char e2[512];
			bool en_avant = en0 && txt0;
			if (ecrire(conf_dir(&c->app->cfg), en_avant ? txt0 : nullptr, e2, sizeof e2) < 0)
				mh_warn("zones de vbsd : zones.txt non remis : %s", e2);
		}
		if (w < 0)
			mh_warn("zones de vbsd : zones.txt non écrit : %s", err);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if (change)
		mh_info("zones de vbsd : réglage %s dans le back-office (%zu zone(s)) ; appliqué au prochain redémarrage "
			"de vbsd",
			en ? "allumé" : "éteint", apres.n);
	{
		bool en2;
		mh_vbsz_zones z2;
		int m2 = etat(db, &en2, &z2);
		repondre(c, &c->app->cfg, m2, en2, &z2);
		mh_vbsz_free(&z2);
	}
done:
	mh_fields_free(f, NF);
out:
	json_decref(zj);
	free(txt);
	free(txt0);
	mh_vbsz_free(&avant);
	mh_vbsz_free(&apres);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

void mh_vbsz_sync_demarrage(mh_db *db, const mh_config *cfg)
{
	bool en;
	mh_vbsz_zones z;
	int m = etat(db, &en, &z);
	if (m == 1) {
		char *txt = en && z.n ? mh_vbsz_texte(&z) : nullptr;
		char err[512];
		if (!(en && z.n && !txt) && ecrire(conf_dir(cfg), txt, err, sizeof err) < 0)
			mh_warn("zones de vbsd : zones.txt non écrit au démarrage : %s", err);
		free(txt);
	}
	mh_vbsz_free(&z);
}
