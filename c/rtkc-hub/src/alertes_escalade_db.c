/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Escalade des alertes : lecture du réglage, choix des alertes dues, envoi et marque en base (voir
 * alertes_escalade_db.h). Propre au hub C, éteinte d'origine.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "alertes_escalade_db.h"
#include "json.h"
#include "log.h"
#include "mail.h"
#include "notify.h"

/* Dernier essai d'envoi, réussi ou non (horloge monotone ; 0 : aucun) ; la date du dernier message
 * réussi est aussi en base (alert_escalations), pour un redémarrage. Un seul fil appelle
 * mh_alerts_escalader (boucle des notifications de mh-poller). */
static int64_t dernier_ms;

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int dberr(PGresult *r, char *err, size_t el)
{
	snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	return -1;
}

bool mh_escalade_http_permis(void)
{
	const char *prive = getenv("ALERT_WEBHOOK_PRIVE");
	return prive && !strcmp(prive, "1");
}

int mh_db_escalade_reglage(mh_db *db, mh_escalade *e, bool *illisible, char *err, size_t el)
{
	mh_escalade_defaut(e);
	*illisible = false;
	const char *v[1] = {MH_ESCALADE_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0) &&
	    !mh_escalade_lire(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), mh_escalade_http_permis(), e))
		*illisible = true;
	PQclear(r);
	return 0;
}

/* Même règle que les webhooks personnels (notify.c) : l'adresse vient de l'interface, elle ne peut
 * viser que l'extérieur, sauf si l'exploitant l'a permis (ALERT_WEBHOOK_PRIVE=1). */
static bool webhook(const char *url, const char *texte, size_t n, int32_t delai_min)
{
	json_t *b = json_pack("{s:s, s:b, s:i, s:i}", "text", texte, "escalation", 1, "alerts", (int)n, "delay_min",
			      (int)delai_min);
	mh_buf d;
	mh_buf_init(&d, 0);
	bool ok = false;
	int st = 0;
	bool filtre = !mh_escalade_http_permis();
	if (b && mh_json_dump(b, &d) == 0 && !mh_buf_failed(&d) &&
	    (filtre ? mh_http_post_json_public(url, d.data ? d.data : "", d.len, &st)
		    : mh_http_post_json(url, d.data ? d.data : "", d.len, &st)) == 0)
		ok = st >= 200 && st < 300;
	json_decref(b);
	mh_buf_free(&d);
	return ok;
}

static bool courriel(const mh_config *cfg, const char *a, const char *texte, size_t n)
{
	mh_buf subj, body;
	mh_buf_init(&subj, 0);
	mh_buf_init(&body, 0);
	mh_buf_putf(&subj, "[Hub de RTK Community] escalade : %zu alerte%s sans réponse", n, n > 1 ? "s" : "");
	mh_buf_putc(&subj, 0);
	mh_buf_putf(&body,
		    "%s\n\nCe message vous est envoyé parce que l'administrateur du Hub de RTK Community vous a désigné comme deuxième personne à prévenir.\nDétail et accusé de réception : %s\n",
		    texte, cfg->public_url ? cfg->public_url : "(adresse du hub)");
	mh_buf_putc(&body, 0);
	bool ok = !mh_buf_failed(&subj) && !mh_buf_failed(&body) && mh_mail_send(cfg, a, subj.data, body.data) == 0;
	mh_buf_free(&subj);
	mh_buf_free(&body);
	return ok;
}

int mh_alerts_escalader(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	mh_escalade e;
	bool illisible;
	if (mh_db_escalade_reglage(db, &e, &illisible, err, el) != 0)
		return -1;
	if (!e.enabled)
		return 0;
	if (!mh_escalade_permis(dernier_ms, mono_ms()))
		return 0;
	char delai[16], lot[16], pause[16];
	snprintf(delai, sizeof delai, "%" PRId32, e.delai_min);
	snprintf(lot, sizeof lot, "%d", (int)MH_ESC_LOT);
	snprintf(pause, sizeof pause, "%d", (int)MH_ESC_PAUSE_MS / 1000);
	const char *v[4] = {e.critiques_seules ? "t" : "f", delai, lot, pause};
	PGresult *r = mh_q(db,
			   "SELECT a.id, a.level, a.source, a.mountpoint, a.message,"
			   " EXTRACT(EPOCH FROM (now() - a.opened_at))::bigint,"
			   " EXTRACT(EPOCH FROM (now() - COALESCE(m.at, a.opened_at)))::bigint"
			   " FROM alerts a LEFT JOIN alert_level_rises m ON m.alert_id = a.id"
			   /* resolve_notified_at : alerte regroupée (notify.c), c'est le résumé qui est escaladé */
			   " WHERE a.resolved_at IS NULL AND a.acked_at IS NULL AND a.resolve_notified_at IS NULL"
			   " AND (a.level = 'critical' OR (a.level = 'warning' AND NOT $1::boolean))"
			   " AND COALESCE(m.at, a.opened_at) <= now() - make_interval(mins => $2::int)"
			   " AND NOT EXISTS (SELECT 1 FROM alert_escalations x WHERE x.alert_id = a.id"
			   " AND (x.level = 'critical' OR a.level <> 'critical'))"
			   /* pause tenue aussi après un redémarrage de mh-poller (une date à venir ne bloque rien) */
			   " AND NOT EXISTS (SELECT 1 FROM alert_escalations p WHERE p.at <= now()"
			   " AND p.at > now() - make_interval(secs => $4::int))"
			   " ORDER BY a.level, a.opened_at, a.id LIMIT $3::int", /* « critical » avant « warning » */
			   4, v, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	if (PQntuples(r) == 0) {
		PQclear(r);
		return 0;
	}
	mh_escalade_alerte *al = calloc((size_t)PQntuples(r), sizeof *al);
	int64_t *ids = calloc((size_t)PQntuples(r), sizeof *ids);
	size_t n = 0;
	for (int i = 0; al && ids && i < PQntuples(r); i++) {
		int64_t age = mh_db_i64(r, i, 5), niveau_s = mh_db_i64(r, i, 6);
		const char *niveau = PQgetvalue(r, i, 1);
		if (!mh_escalade_due(&e, niveau, false, false, false, niveau_s))
			continue;
		ids[n] = mh_db_i64(r, i, 0);
		al[n++] = (mh_escalade_alerte){.niveau = niveau,
					       .source = PQgetvalue(r, i, 2),
					       .base = PQgetisnull(r, i, 3) ? nullptr : PQgetvalue(r, i, 3),
					       .message = PQgetvalue(r, i, 4),
					       .age_s = age,
					       .niveau_s = niveau_s};
	}
	mh_buf texte, arr, niv; /* niv : niveau signalé de chaque alerte, « {critical,warning} » */
	mh_buf_init(&niv, 0);
	mh_buf_putc(&niv, '{');
	for (size_t i = 0; i < n; i++)
		mh_buf_putf(&niv, "%s%s", i ? "," : "", al[i].niveau);
	mh_buf_puts(&niv, "}");
	mh_buf_putc(&niv, 0);
	mh_buf_init(&texte, 0);
	mh_buf_init(&arr, 0);
	bool memoire = !al || !ids;
	if (n) {
		mh_escalade_texte(al, n, e.delai_min, &texte);
		mh_pg_i64_array(ids, n, &arr);
	}
	mh_buf_putc(&texte, 0);
	mh_buf_putc(&arr, 0);
	PQclear(r); /* al[] désignait ses textes : le message est écrit */
	free(al);
	free(ids);
	if (memoire || mh_buf_failed(&texte) || mh_buf_failed(&arr) || mh_buf_failed(&niv)) {
		mh_buf_free(&niv);
		mh_buf_free(&texte);
		mh_buf_free(&arr);
		snprintf(err, el, "mémoire");
		return -1;
	}
	if (!n) {
		mh_buf_free(&niv);
		mh_buf_free(&texte);
		mh_buf_free(&arr);
		return 0;
	}
	dernier_ms = mono_ms();
	bool par_courriel = *e.courriel && cfg->smtp_url && cfg->smtp_from && courriel(cfg, e.courriel, texte.data, n);
	bool par_webhook = *e.webhook && webhook(e.webhook, texte.data, n, e.delai_min);
	mh_buf_free(&texte);
	if (!par_courriel && !par_webhook) {
		mh_buf_free(&niv);
		mh_buf_free(&arr);
		mh_warn("escalade des alertes : %zu alerte(s) due(s), aucun envoi n'a réussi (nouvel essai dans 5 minutes)", n);
		return 0;
	}
	/* Le niveau noté est celui du message envoyé : si l'alerte devient critique pendant l'envoi d'un
	 * avertissement, elle sera signalée de nouveau. */
	const char *w[4] = {arr.data, par_courriel ? "t" : "f", par_webhook ? "t" : "f", niv.data};
	static const unsigned T[4] = {MH_OID_INT8_ARRAY, 16, 16, 0};
	PGresult *u = mh_qt(db,
			    "INSERT INTO alert_escalations (alert_id, level, email, webhook)"
			    " SELECT x.id, x.niveau, $2, $3 FROM unnest($1, $4::text[]) AS x(id, niveau)"
			    " JOIN alerts a ON a.id = x.id" /* purgée pendant l'envoi : rien à noter */
			    " ON CONFLICT (alert_id) DO UPDATE SET at = now(), level = EXCLUDED.level,"
			    " email = EXCLUDED.email, webhook = EXCLUDED.webhook",
			    4, w, nullptr, T);
	mh_buf_free(&arr);
	mh_buf_free(&niv);
	if (!mh_db_ok(u))
		return dberr(u, err, el);
	PQclear(u);
	mh_info("escalade des alertes : %zu alerte(s) signalée(s) au deuxième destinataire (%s%s%s)", n,
		par_courriel ? "courriel" : "", par_courriel && par_webhook ? ", " : "", par_webhook ? "webhook" : "");
	return 0;
}
