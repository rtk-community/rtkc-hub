/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Ginan observé, lecture du flux par mh-poller : voir ginan_observe.h. */
#include <inttypes.h>
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "db.h"
#include "ginan_observe.h"
#include "log.h"
#include "ntrip.h"
#include "outils_routes.h"
#include "rovers_comptes.h"
#include "ssr_ages.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_ssr.h"

#include "mh_common.h"

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static ge_epoch maintenant(void)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	return ge_epoch_from_unix_utc((double)t.tv_sec + (double)t.tv_nsec * 1e-9, nullptr);
}

/* Ce que le hub demande à Ginan (ssr_config, ginan_state), lu avant la lecture du flux. */
typedef struct {
	bool lu, demande;
	char mp[256];
	char *json;
} demande_t;

static bool reglage_allume(mh_db *db)
{
	const char *v[1] = {MH_GINAN_OBS_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	bool on = false;
	if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) &&
	    !mh_ssr_ages_reglage_lire(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), &on))
		on = false;
	PQclear(r);
	return on;
}

static void lire_demande(mh_db *db, demande_t *d)
{
	PGresult *r = mh_q(db,
			   "SELECT c.ginan_enabled, c.ginan_mountpoint,\n"
			   "       json_build_object('ginan_enabled', c.ginan_enabled, 'mountpoint', c.ginan_mountpoint,\n"
			   "                         'ssr_enabled', c.enabled, 'config_status', g.status,\n"
			   "                         'stations', COALESCE(jsonb_array_length(g.stations), 0),\n"
			   "                         'source_live', COALESCE((g.stream->>'live')::boolean, false))::text\n"
			   "  FROM ssr_config c LEFT JOIN ginan_state g ON g.id = 1 WHERE c.id = 1",
			   0, nullptr, nullptr);
	if (mh_db_ok(r) && PQntuples(r) == 1) {
		d->lu = true;
		d->demande = !strcmp(PQgetvalue(r, 0, 0), "t");
		snprintf(d->mp, sizeof d->mp, "%s", PQgetvalue(r, 0, 1));
		d->json = strdup(PQgetvalue(r, 0, 2));
	}
	PQclear(r);
}

/* Résultat d'une lecture du flux. */
typedef struct {
	bool connecte;
	char erreur[1024];
	uint64_t octets, ssr;
	json_t *types; /* {"1057": n, …} */
	ge_ssr_store st;
} lecture_t;

static void compter(json_t *types, uint16_t ty)
{
	char k[8];
	snprintf(k, sizeof k, "%u", (unsigned)ty);
	json_t *v = json_object_get(types, k);
	json_int_t n = v ? json_integer_value(v) : 0;
	(void)json_object_set_new(types, k, json_integer(n + 1));
}

/* Lit `mp` sur le caster du hub (compte de service) pendant MH_GINAN_OBS_LECTURE_MS au plus. */
static void lire_flux(const mh_config *cfg, const char *agent, const _Atomic bool *arret, const char *mp, lecture_t *l)
{
	int64_t fin = mono_ms() + MH_GINAN_OBS_LECTURE_MS;
	mh_ntrip_ep ep = {.host = cfg->caster_host,
			  .port = cfg->caster_port,
			  .user = cfg->ntrip_service_password ? MH_RC_SERVICE : nullptr,
			  .password = cfg->ntrip_service_password,
			  .agent = agent,
			  .cancel = arret,
			  .deadline_ms = fin};
	char e[512] = "";
	mh_ntrip *c = mh_ntrip_connect(&ep, mp, e, sizeof e);
	if (!c) {
		snprintf(l->erreur, sizeof l->erreur, "point de montage %s illisible sur le caster du hub : %s", mp,
			 *e ? e : "cause inconnue");
		return;
	}
	l->connecte = true;
	gc_framer fr;
	gc_framer_init(&fr);
	uint8_t buf[8192];
	for (;;) {
		size_t n = 0;
		int r = mh_ntrip_read(c, buf, sizeof buf, fin, &n, e, sizeof e);
		if (r != 1 || (arret && *arret))
			break;
		l->octets += n;
		if (gc_framer_push(&fr, buf, n) != GC_OK)
			break;
		gc_frame f;
		while (gc_framer_next_frame(&fr, &f) == GC_OK) {
			size_t off, pl;
			gc_frame_payload(f.raw, f.len, &off, &pl);
			uint16_t ty = gc_msg_type(f.raw + off, pl);
			compter(l->types, ty);
			gc_ssr_message m;
			if (gc_decode_ssr(f.raw + off, pl, &m) != GC_OK)
				continue;
			size_t nu = 0;
			if (ge_ssr_ingest(&l->st, &m, maintenant(), &nu) == GC_OK)
				l->ssr++;
			gc_ssr_message_free(&m);
		}
		if (mono_ms() >= fin)
			break;
	}
	gc_framer_free(&fr);
	mh_ntrip_close(c);
}

/* Dernier état noté au journal (un seul fil appelle mh_ginan_observer). */
static char dernier[640];

void mh_ginan_observer(mh_db_pool *pool, const mh_config *cfg, const char *agent, const _Atomic bool *arret)
{
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db)
		return;
	demande_t d = {0};
	bool on = reglage_allume(db);
	if (on)
		lire_demande(db, &d);
	mh_db_release(pool, db);
	if (!on) {
		dernier[0] = '\0';
		free(d.json);
		return;
	}
	if (!d.lu || !d.json) {
		mh_warn("Ginan observé : configuration SSR illisible, contrôle reporté");
		free(d.json);
		return;
	}
	/* Magasin sans rejet des corrections âgées à la réception : on veut VOIR les corrections
	 * périmées ; l'exploitation est jugée ensuite avec les seuils du moteur. */
	ge_ssr_options moteur, large;
	ge_ssr_options_default(&moteur);
	large = moteur;
	large.max_age_orbit_s = large.max_age_clock_s = large.max_age_hr_clock_s = large.max_age_bias_s = 7 * 86400.0;
	lecture_t l = {.types = json_object()};
	ge_ssr_store_init(&l.st, &large);
	if (!l.types) {
		ge_ssr_store_free(&l.st);
		free(d.json);
		return;
	}
	lire_flux(cfg, agent, arret, d.mp, &l);
	ge_epoch now = maintenant();
	json_t *ages = mh_ssr_ages_json(&l.st, now, moteur.max_age_orbit_s, moteur.max_age_clock_s);
	size_t sats = 0, ok = 0;
	if (ages && !mh_ssr_ages_total(ages, &sats, &ok))
		ok = 0;
	double ro, rh;
	mh_gobs_plus_recent(&l.st, now, &ro, &rh);
	mh_gobs_etat e = mh_gobs_classer(l.connecte, l.ssr, ok);
	char cause[1100];
	if (e == MH_GOBS_ABSENT)
		snprintf(cause, sizeof cause, "%s", l.erreur);
	else
		mh_gobs_cause(e, l.octets, l.ssr, ro, rh, moteur.max_age_orbit_s, moteur.max_age_clock_s,
			      MH_GINAN_OBS_LECTURE_MS / 1000, cause, sizeof cause);
	char dcause[1300];
	const char *code = mh_gobs_divergence(d.demande, e, cause, dcause, sizeof dcause);
	json_t *obs = json_pack("{s:I,s:I,s:o,s:o,s:o,s:o}", "bytes", (json_int_t)l.octets, "ssr_messages", (json_int_t)l.ssr,
				"messages", l.types, "ages", ages ? ages : json_null(), "newest_orbit_s",
				isfinite(ro) ? json_real(round(ro * 10) / 10) : json_null(), "newest_clock_s",
				isfinite(rh) ? json_real(round(rh * 10) / 10) : json_null());
	char *otxt = obs ? json_dumps(obs, JSON_COMPACT) : nullptr;
	json_decref(obs);
	ge_ssr_store_free(&l.st);
	if (!otxt) {
		mh_warn("Ginan observé : mémoire");
		free(d.json);
		return;
	}
	db = mh_db_acquire(pool, 10000);
	if (db) {
		const char *v[8] = {mh_gobs_nom(e),     *cause ? cause : nullptr, d.json, otxt, code ? "true" : "false",
				    code,               code ? dcause : nullptr,  MH_GINAN_OBS_CLE};
		static const unsigned t[8] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB, MH_OID_JSONB,
					      MH_OID_BOOL, MH_OID_TEXT, MH_OID_TEXT,  MH_OID_TEXT};
		PGresult *r = mh_qt(
			db,
			"INSERT INTO ginan_observation (id, verifie_at, etat, cause, demande, observe, divergence,\n"
			"                               divergence_code, divergence_cause, divergence_depuis)\n"
			"SELECT 1, now(), $1, $2, $3, $4, $5, $6, $7, CASE WHEN $6 IS NULL THEN NULL ELSE now() END\n"
			" WHERE EXISTS (SELECT 1 FROM settings WHERE key = $8 AND value->'enabled' = 'true'::jsonb)\n"
			"ON CONFLICT (id) DO UPDATE SET verifie_at = EXCLUDED.verifie_at, etat = EXCLUDED.etat,\n"
			"  cause = EXCLUDED.cause, demande = EXCLUDED.demande, observe = EXCLUDED.observe,\n"
			"  divergence = EXCLUDED.divergence, divergence_code = EXCLUDED.divergence_code,\n"
			"  divergence_cause = EXCLUDED.divergence_cause,\n"
			"  divergence_depuis = CASE WHEN EXCLUDED.divergence_code IS NULL THEN NULL\n"
			"                           WHEN ginan_observation.divergence_code = EXCLUDED.divergence_code\n"
			"                           THEN ginan_observation.divergence_depuis\n"
			"                           ELSE EXCLUDED.divergence_depuis END",
			8, v, nullptr, t);
		if (!mh_db_ok(r))
			mh_warn("Ginan observé : contrôle non noté : %s", PQresultErrorMessage(r));
		PQclear(r);
		mh_db_release(pool, db);
	} else {
		mh_warn("Ginan observé : contrôle non noté, base injoignable");
	}
	/* Journal : à chaque changement d'état ou de cause de divergence (pas à chaque contrôle). */
	char resume[640];
	snprintf(resume, sizeof resume, "%s|%s", mh_gobs_nom(e), code ? code : "");
	if (strcmp(resume, dernier) != 0) {
		snprintf(dernier, sizeof dernier, "%s", resume);
		if (e == MH_GOBS_PUBLIE && !code)
			mh_info("Ginan observé : %s publie, %zu satellites exploitables sur %zu", d.mp, ok, sats);
		else
			mh_warn("Ginan observé : %s %s%s%s%s%s", d.mp, mh_gobs_nom(e), *cause ? " : " : "", cause,
				code ? " ; divergence : " : "", code ? dcause : "");
	}
	free(otxt);
	free(d.json);
}
