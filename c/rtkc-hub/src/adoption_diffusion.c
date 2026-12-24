/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Contrôle de la diffusion des positions de référence adoptées : voir adoption_diffusion.h. */
#include "adoption_diffusion.h"

#include <inttypes.h>
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "log.h"
#include "ntrip.h"
#include "point_reference.h"
#include "rovers_comptes.h"
#include "sql_adoption.h"

#include "gnss_codec/gc_frame.h"

#include "mh_common.h"

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* Lit le flux `cible` sur le caster du hub (compte de service) : 1 et la position de la première
 * 1005/1006, ou 0 et la cause dans err. */
static int lire_relais(const mh_config *cfg, const char *agent, const _Atomic bool *arret, const char *cible,
		       double pos[3], char *err, size_t el)
{
	int64_t fin = mono_ms() + MH_ADOPTION_LECTURE_MS;
	mh_ntrip_ep ep = {.host = cfg->caster_host,
			  .port = cfg->caster_port,
			  .user = cfg->ntrip_service_password ? MH_RC_SERVICE : nullptr,
			  .password = cfg->ntrip_service_password,
			  .agent = agent,
			  .cancel = arret,
			  .deadline_ms = fin};
	char e[512] = "";
	mh_ntrip *c = mh_ntrip_connect(&ep, cible, e, sizeof e);
	if (!c) {
		snprintf(err, el, "flux %s illisible : %s", cible, e);
		return 0;
	}
	gc_framer fr;
	gc_framer_init(&fr);
	uint8_t buf[4096];
	int rc = 0;
	for (;;) {
		size_t n = 0;
		int r = mh_ntrip_read(c, buf, sizeof buf, fin, &n, e, sizeof e);
		if (r == 2) {
			snprintf(err, el, "flux %s : aucune 1005/1006 reçue en %d s", cible, MH_ADOPTION_LECTURE_MS / 1000);
			break;
		}
		if (r == 0) {
			snprintf(err, el, "flux %s : fin du flux avant une 1005/1006", cible);
			break;
		}
		if (r < 0) {
			snprintf(err, el, "flux %s : %s", cible, e);
			break;
		}
		if (gc_framer_push(&fr, buf, n) != GC_OK) {
			snprintf(err, el, "flux %s : mémoire", cible);
			break;
		}
		if (mh_adoption_premiere_du_framer(&fr, pos)) {
			rc = 1;
			break;
		}
		if (mono_ms() >= fin) {
			snprintf(err, el, "flux %s : aucune 1005/1006 reçue en %d s", cible, MH_ADOPTION_LECTURE_MS / 1000);
			break;
		}
	}
	gc_framer_free(&fr);
	mh_ntrip_close(c);
	return rc;
}

typedef struct {
	char id[32], mp[256], detail[1024];
	double x[3], ref[3];
	bool ref_null;
	/* Position que les relais doivent diffuser : la référence ramenée à l'antenne ; sinon la raison. */
	bool diffusable;
	double attendu[3];
	char refus[300];
	double age_s;
} attente;

static void noter(mh_db_pool *pool, const attente *a, const char *etat, const char *relais, const char *detail)
{
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db) {
		mh_warn("adoption n° %s (%s) : contrôle non noté, base injoignable", a->id, a->mp);
		return;
	}
	const char *v[4] = {a->id, etat, relais, detail};
	PGresult *r = mh_q(db, SQL_ADOPTION_NOTER, 4, v, nullptr);
	if (!mh_db_ok(r))
		mh_warn("adoption n° %s (%s) : contrôle non noté : %s", a->id, a->mp, PQresultErrorMessage(r));
	PQclear(r);
	char cle[300];
	snprintf(cle, sizeof cle, "adoption:%s", a->mp);
	if (strcmp(etat, "diffusion_en_attente") != 0) {
		(void)mh_alert_resolve(db, cle);
	} else if (a->age_s >= MH_ADOPTION_ALERTE_S) {
		char m[1400];
		snprintf(m, sizeof m, "position de référence adoptée (n° %s) non diffusée depuis %.0f min : %s", a->id,
			 a->age_s / 60.0, detail);
		(void)mh_alert_raise_mp(db, cle, "warning", "adoption", a->mp, m);
	}
	mh_db_release(pool, db);
}

static void controler_une(mh_db_pool *pool, const mh_config *cfg, const char *agent, const _Atomic bool *arret,
			  const attente *a)
{
	if (a->ref_null || memcmp(a->ref, a->x, sizeof a->x) != 0) {
		mh_info("adoption n° %s (%s) : la référence a changé depuis par une autre voie, contrôle arrêté", a->id,
			a->mp);
		noter(pool, a, "remplacee", "[]", "référence changée depuis par une autre voie");
		return;
	}
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db) {
		mh_warn("adoption n° %s (%s) : relais non lus, base injoignable", a->id, a->mp);
		return;
	}
	const char *v[1] = {a->mp};
	PGresult *r = mh_q(db, SQL_ADOPTION_RELAIS, 1, v, nullptr);
	mh_db_release(pool, db);
	if (!mh_db_ok(r)) {
		mh_warn("adoption n° %s (%s) : relais non lus : %s", a->id, a->mp, PQresultErrorMessage(r));
		PQclear(r);
		return;
	}
	int nr = PQntuples(r);
	if (nr == 0) {
		PQclear(r);
		mh_info("adoption n° %s (%s) : plus aucun relais ne diffuse cette référence", a->id, a->mp);
		noter(pool, a, "aucun_relais", "[]", "");
		return;
	}
	if (!a->diffusable) {
		PQclear(r);
		char e[400];
		snprintf(e, sizeof e, "relais en attente : %s", a->refus);
		if (strcmp(e, a->detail) != 0)
			mh_warn("adoption n° %s (%s) : %s", a->id, a->mp, e);
		noter(pool, a, "diffusion_en_attente", "[]", e);
		return;
	}
	json_t *relais = json_array();
	bool tous = relais != nullptr;
	mh_buf cause;
	mh_buf_init(&cause, 0);
	for (int i = 0; i < nr; i++) {
		const char *cible = PQgetvalue(r, i, 0);
		double lu[3];
		char e[700] = "";
		int ok = lire_relais(cfg, agent, arret, cible, lu, e, sizeof e);
		json_t *o;
		if (ok && mh_adoption_conforme(lu, a->attendu)) {
			o = json_pack("{s:s, s:s, s:[f,f,f]}", "cible", cible, "etat", "verifiee", "lu", lu[0], lu[1], lu[2]);
		} else {
			tous = false;
			if (ok)
				snprintf(e, sizeof e, "flux %s : la 1005 lue (%.4f ; %.4f ; %.4f) n'est pas la position adoptée", cible,
					 lu[0], lu[1], lu[2]);
			o = ok ? json_pack("{s:s, s:s, s:[f,f,f], s:s}", "cible", cible, "etat", "differente", "lu", lu[0], lu[1],
					   lu[2], "cause", e)
			       : json_pack("{s:s, s:s, s:s}", "cible", cible, "etat", "illisible", "cause", e);
			if (cause.len)
				mh_buf_puts(&cause, " ; ");
			mh_buf_puts(&cause, e);
		}
		if (!o || json_array_append_new(relais, o) != 0)
			tous = false;
	}
	PQclear(r);
	char *txt = relais ? json_dumps(relais, JSON_COMPACT) : nullptr;
	json_decref(relais);
	const char *detail = mh_buf_failed(&cause) ? "cause illisible (mémoire)" : cause.len ? cause.data : "";
	if (tous && txt) {
		mh_info("adoption n° %s (%s) : diffusée et vérifiée (%d relais relu%s)", a->id, a->mp, nr, nr > 1 ? "s" : "");
		noter(pool, a, "diffusee_verifiee", txt, "");
	} else {
		if (strcmp(detail, a->detail) != 0)
			mh_warn("adoption n° %s (%s) : diffusion non vérifiée : %s", a->id, a->mp, detail);
		noter(pool, a, "diffusion_en_attente", txt ? txt : "[]", *detail ? detail : "contrôle incomplet");
	}
	free(txt);
	mh_buf_free(&cause);
}

void mh_adoption_controler(mh_db_pool *pool, const mh_config *cfg, const char *agent, const _Atomic bool *arret)
{
	mh_db *db = mh_db_acquire(pool, 10000);
	if (!db)
		return;
	PGresult *r = mh_q(db, SQL_ADOPTION_EN_ATTENTE, 0, nullptr, nullptr);
	mh_db_release(pool, db);
	if (!mh_db_ok(r)) {
		/* Table absente (hub pas encore migré) ou base injoignable : tour suivant. */
		mh_debug("adoptions en attente non lues : %s", PQresultErrorMessage(r));
		PQclear(r);
		return;
	}
	int n = PQntuples(r);
	attente *as = n ? calloc((size_t)n, sizeof *as) : nullptr;
	if (n && !as) {
		PQclear(r);
		return;
	}
	for (int i = 0; i < n; i++) {
		attente *a = &as[i];
		snprintf(a->id, sizeof a->id, "%s", PQgetvalue(r, i, 0));
		snprintf(a->mp, sizeof a->mp, "%s", PQgetvalue(r, i, 1));
		for (int k = 0; k < 3; k++)
			a->x[k] = strtod(PQgetvalue(r, i, 2 + k), nullptr);
		a->ref_null = PQgetisnull(r, i, 5) || PQgetisnull(r, i, 6) || PQgetisnull(r, i, 7);
		for (int k = 0; k < 3 && !a->ref_null; k++)
			a->ref[k] = strtod(PQgetvalue(r, i, 5 + k), nullptr);
		if (!a->ref_null) {
			mh_position_antenne pa;
			a->diffusable = mh_position_antenne_de(
				a->ref, PQgetisnull(r, i, 10) ? nullptr : PQgetvalue(r, i, 10),
				PQgetisnull(r, i, 11) ? nullptr : PQgetvalue(r, i, 11), !PQgetisnull(r, i, 12),
				strtod(PQgetvalue(r, i, 12), nullptr), &pa, a->refus, sizeof a->refus);
			memcpy(a->attendu, pa.pos, sizeof a->attendu);
		}
		a->age_s = strtod(PQgetvalue(r, i, 8), nullptr);
		snprintf(a->detail, sizeof a->detail, "%s", PQgetvalue(r, i, 9));
	}
	PQclear(r);
	for (int i = 0; i < n && !(arret && *arret); i++)
		controler_une(pool, cfg, agent, arret, &as[i]);
	free(as);
}
