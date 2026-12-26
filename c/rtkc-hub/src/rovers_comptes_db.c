/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Comptes des rovers : fichiers du caster depuis la base (rovers_comptes_db.h). */
#include "rovers_comptes_db.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "castercfg.h"
#include "log.h"
#include "nom_flux.h"
#include "rovers_comptes.h"

#include "mh_common.h"

int mh_rc_reserve_tout(mh_db *db)
{
	const char *v[1] = {MH_RC_REGLAGE};
	PGresult *r = mh_q(db,
			   "SELECT COALESCE((SELECT jsonb_typeof(value->'reserve_all') = 'boolean' AND (value->>'reserve_all')::bool\n"
			   "                   FROM settings WHERE key = $1), false)",
			   1, v, nullptr);
	int rc = mh_db_ok(r) && PQntuples(r) == 1 ? mh_db_bool(r, 0, 0) : -1;
	PQclear(r);
	return rc;
}

/* Découpe « A,B,C » (liste du SQL) en pointeurs dans `copie` (modifiée). */
static size_t couper(char *copie, const char **v, size_t max)
{
	size_t n = 0;
	char *p = copie;
	while (*p && n < max) {
		char *c = strchr(p, ',');
		if (c)
			*c = 0;
		v[n++] = p;
		if (!c)
			break;
		p = c + 1;
	}
	return n;
}

/* Empreinte du compte de service, recalculée seulement quand le mot de passe change (20 000 tours
 * à chaque passage sinon). Vide si le mot de passe est refusé (trop court). La copie du mot de
 * passe reste dans la mémoire du processus, qui le garde déjà dans sa configuration. */
static pthread_mutex_t service_verrou = PTHREAD_MUTEX_INITIALIZER;
static char service_pour[MH_RC_MDP_MAX + 1]; /* mot de passe déjà calculé */
static bool service_lu;
static char service_emp[MH_RC_EMPREINTE_MAX];

static const char *empreinte_service(const char *mdp)
{
	size_t n = strnlen(mdp, MH_RC_MDP_MAX + 1);
	pthread_mutex_lock(&service_verrou);
	if (!service_lu || strlen(service_pour) != n || memcmp(service_pour, mdp, n) != 0) {
		service_lu = true;
		snprintf(service_pour, sizeof service_pour, "%.*s", n > MH_RC_MDP_MAX ? 0 : (int)n, mdp);
		if (n > MH_RC_MDP_MAX || mh_rc_empreinte_service(MH_RC_SERVICE, mdp, n, service_emp) != 0) {
			service_emp[0] = 0;
			mh_warn("NTRIP_SERVICE_PASSWORD refusé (%d caractères au moins, sans caractère de contrôle) : "
				"pas de compte de service dans rover.auth",
				(int)MH_RC_SERVICE_MDP_MIN);
		}
	}
	const char *r = service_emp[0] ? service_emp : nullptr;
	pthread_mutex_unlock(&service_verrou);
	return r;
}

/* La liste positive est partagée par les comptes complets. Un groupe par ligne,
 * en réservant aussi la place du retour à la ligne sous la borne de 8192 octets. */
static size_t groupes_diffusion(mh_buf *out, const mh_buf *st, const char *const *attente, size_t n)
{
	size_t groupe = 1, debut = out->len;
	mh_buf_puts(out, "group:diffusion1:NEAR,NEAR4");
	const char *p = st->data, *fin = p + st->len;
	while (p < fin) {
		const char *nl = memchr(p, '\n', (size_t)(fin - p));
		const char *e = nl ? nl : fin;
		if (e - p > 4 && !memcmp(p, "STR;", 4)) {
			const char *nom = p + 4;
			const char *sep = memchr(nom, ';', (size_t)(e - nom));
			size_t l = sep ? (size_t)(sep - nom) : 0;
			bool garder = l && mh_valid_mountpoint(nom, l) &&
				      !(l == 4 && !memcmp(nom, "NEAR", l)) && !(l == 5 && !memcmp(nom, "NEAR4", l));
			for (size_t i = 0; garder && i < n; ++i)
				if (strlen(attente[i]) == l && !memcmp(attente[i], nom, l))
					garder = false;
			if (garder) {
				if (out->len - debut + 1 + l + 1 >= MH_RC_LIGNE_MAX) {
					mh_buf_putc(out, '\n');
					debut = out->len;
					mh_buf_putf(out, "group:diffusion%zu:", ++groupe);
				} else {
					mh_buf_putc(out, ',');
				}
				mh_buf_put(out, nom, l);
			}
		}
		p = nl ? nl + 1 : fin;
	}
	mh_buf_putc(out, '\n');
	return groupe;
}

int mh_rc_fichiers(mh_db *db, const char *service, mh_buf *st, mh_buf *rauth, char *err, size_t el)
{
	int tout = mh_rc_reserve_tout(db);
	if (tout < 0) {
		snprintf(err, el, "réglage des comptes des rovers illisible");
		return -1;
	}
	PGresult *res = mh_q(db, "SELECT mountpoint, bool_or(attente) FROM ("
			     "SELECT mountpoint,false attente FROM rover_reserved_mounts UNION ALL"
			     " SELECT mountpoint,true FROM bases_en_attente) r GROUP BY mountpoint ORDER BY mountpoint COLLATE \"C\"", 0,
			     nullptr, nullptr);
	PGresult *cpt = mh_q(db,
			     "SELECT username, password_hash,\n"
			     "       CASE WHEN suspended OR (expires_at IS NOT NULL AND expires_at <= now()) THEN 0\n"
			     "            ELSE max_sessions END,\n"
			     "       all_mounts,\n"
			     "       array_to_string(ARRAY(SELECT DISTINCT m COLLATE \"C\" FROM unnest(mounts) m "
			     " WHERE NOT EXISTS (SELECT 1 FROM bases_en_attente a WHERE a.mountpoint=m) ORDER BY 1), ',')\n"
			     "  FROM rover_accounts ORDER BY username COLLATE \"C\"",
			     0, nullptr, nullptr);
	int rc = -1;
	const char **reserves = nullptr, **observees = nullptr;
	mh_rc_compte *v = nullptr;
	char **copies = nullptr;
	const char ***droits = nullptr;
	if (!mh_db_ok(res) || !mh_db_ok(cpt)) {
		snprintf(err, el, "comptes des rovers : %s", mh_db_ok(res) ? mh_db_state(cpt) : mh_db_state(res));
		goto out;
	}
	size_t nr = (size_t)PQntuples(res), n = (size_t)PQntuples(cpt);
	observees = calloc(nr ? nr : 1, sizeof *observees);
	reserves = calloc(nr ? nr : 1, sizeof *reserves);
	v = calloc(n + 1, sizeof *v); /* + le compte de service */
	copies = calloc(n ? n : 1, sizeof *copies);
	droits = calloc(n ? n : 1, sizeof *droits);
	if (!observees || !reserves || !v || !copies || !droits) {
		snprintf(err, el, "mémoire");
		goto out;
	}
	for (size_t i = 0; i < nr; i++)
		reserves[i] = PQgetvalue(res, (int)i, 0);
	for (size_t i = 0; i < n; i++) {
		int r = (int)i;
		copies[i] = strdup(PQgetvalue(cpt, r, 4));
		size_t k = 1;
		for (const char *p = copies[i] ? copies[i] : ""; *p; p++)
			k += *p == ',';
		if (k > MH_RC_DROITS_MAX)
			k = MH_RC_DROITS_MAX;
		droits[i] = copies[i] ? calloc(k, sizeof **droits) : nullptr;
		if (!copies[i] || !droits[i]) {
			snprintf(err, el, "mémoire");
			goto out;
		}
		v[i] = (mh_rc_compte){.nom = PQgetvalue(cpt, r, 0),
				      .empreinte = PQgetvalue(cpt, r, 1),
				      .sessions = atoi(PQgetvalue(cpt, r, 2)),
				      .tous = mh_db_bool(cpt, r, 3),
				      .droits = droits[i]};
		v[i].nd = copies[i][0] ? couper(copies[i], droits[i], k) : 0;
	}
	/* Compte de service : après les comptes des rovers ; jamais si un compte porte déjà son nom
	 * (créé avant que le nom soit réservé) : ce compte-là garde ses droits, le service est averti. */
	size_t nv = n;
	const char *se = service && service[0] ? empreinte_service(service) : nullptr;
	if (se) {
		bool pris = false;
		for (size_t i = 0; i < n && !pris; i++)
			pris = strcmp(v[i].nom, MH_RC_SERVICE) == 0;
		if (pris)
			mh_warn("un compte de rover s'appelle « %s » : pas de compte de service dans rover.auth "
				"(renommez ou supprimez ce compte)",
				MH_RC_SERVICE);
		else
			v[nv++] = (mh_rc_compte){.nom = MH_RC_SERVICE, .empreinte = se, .sessions = -1, .service = true, .tous = true};
	}
	size_t sautes = 0;
	bool complet = false;
	for (size_t i = 0; i < n; ++i)
		complet |= v[i].tous;
	size_t attente = 0;
	for (size_t i = 0; i < nr; ++i) {
		if (!mh_db_bool(res, (int)i, 1))
			continue;
		if (!mh_valid_mountpoint(reserves[i], strlen(reserves[i]))) {
			snprintf(err, el, "liste des bases en observation invalide");
			goto out;
		}
		observees[attente++] = reserves[i];
	}
	size_t groupes = 0;
	if (attente && complet) {
		if (!st || !st->data || mh_buf_failed(st)) {
			snprintf(err, el, "table des bases en service indisponible");
			goto out;
		}
		groupes = groupes_diffusion(rauth, st, observees, attente);
	}
	mh_rc_rendre_attente(v, nv, reserves, nr, tout == 1, groupes, rauth, &sautes);
	if (sautes)
		mh_warn("comptes des rovers : %zu compte(s) illisible(s) laissé(s) hors du fichier du caster", sautes);
	/* Bases réservées jamais choisies par NEAR (ouvert) : marque « no-near » dans la sourcetable. */
	if (!tout && nr && st && !mh_buf_failed(st)) {
		mh_buf liste, marquee;
		mh_buf_init(&liste, 0);
		mh_buf_init(&marquee, 0);
		for (size_t i = 0; i < nr; i++)
			mh_buf_putf(&liste, "%s\n", reserves[i]);
		mh_mark_set_aside(st->data ? st->data : "", st->len, liste.data ? liste.data : "", liste.len, &marquee);
		bool ok = !mh_buf_failed(&liste) && !mh_buf_failed(&marquee);
		if (ok) {
			mh_buf_reset(st);
			mh_buf_put(st, marquee.data ? marquee.data : "", marquee.len);
		}
		mh_buf_free(&liste);
		mh_buf_free(&marquee);
		if (!ok) {
			snprintf(err, el, "mémoire");
			goto out;
		}
	}
	rc = mh_buf_failed(rauth) ? -1 : 0;
	if (rc)
		snprintf(err, el, "mémoire");
out:
	if (copies)
		for (size_t i = 0; i < (size_t)(mh_db_ok(cpt) ? PQntuples(cpt) : 0); i++) {
			free(copies[i]);
			if (droits)
				free(droits[i]);
		}
	free(copies);
	free((void *)droits);
	free(v);
	free(observees);
	free(reserves);
	PQclear(res);
	PQclear(cpt);
	return rc;
}

int mh_rc_journal_relever(mh_db *db, int64_t sid, const char *user, size_t ul, const char *mp, const char *debut,
			  int64_t envoyes, char *err, size_t el)
{
	if (!mh_rc_nom_ok(user, ul))
		return 0; /* jamais un compte (jeton d'appareil, nom illisible) */
	char nom[MH_RC_NOM_MAX + 1], s_id[32], s_oct[32];
	memcpy(nom, user, ul);
	nom[ul] = 0;
	snprintf(s_id, sizeof s_id, "%lld", (long long)sid);
	snprintf(s_oct, sizeof s_oct, "%lld", (long long)(envoyes > 0 ? envoyes : 0));
	const char *v[5] = {s_id, nom, mp, debut, s_oct};
	PGresult *r = mh_q(db,
			   "INSERT INTO rover_account_connections (session_id, account_id, mountpoint, started_at, last_seen_at, sent_bytes)\n"
			   "SELECT $1::bigint, a.id, $3, $4::timestamptz, now(), $5::bigint FROM rover_accounts a WHERE a.username = $2\n"
			   "ON CONFLICT (session_id) DO UPDATE SET last_seen_at = now(), mountpoint = EXCLUDED.mountpoint,\n"
			   "  sent_bytes = GREATEST(rover_account_connections.sent_bytes, EXCLUDED.sent_bytes)",
			   5, v, nullptr);
	int rc = mh_db_ok(r) ? 0 : -1;
	if (rc)
		snprintf(err, el, "journal des comptes des rovers : %s", mh_db_state(r));
	PQclear(r);
	return rc;
}

long mh_rc_journal_purger(mh_db *db, char *err, size_t el)
{
	PGresult *r = mh_q(db,
			   "DELETE FROM rover_account_connections\n"
			   " WHERE last_seen_at < now() - make_interval(days => " MH_RC_SQL_JOURNAL_JOURS ")",
			   0, nullptr, nullptr);
	long n = -1;
	if (mh_db_ok(r))
		n = strtol(PQcmdTuples(r), nullptr, 10);
	else
		snprintf(err, el, "purge du journal des comptes des rovers : %s", mh_db_state(r));
	PQclear(r);
	return n;
}

/* Premier jour (UTC) que le journal contient encore en entier : la purge efface les sessions vues
 * pour la dernière fois avant « maintenant − J jours », donc toute session commencée ce jour-là ou
 * après est encore là. */
#define RC_SQL_JOUR_COMPLET "((now() AT TIME ZONE 'UTC')::date - (" MH_RC_SQL_JOURNAL_JOURS " - 1))"

long mh_rc_usage_cumuler(mh_db *db, char *err, size_t el)
{
	PGresult *r = mh_q(db,
			   "INSERT INTO rover_account_usage_daily (account_id, day, mountpoint, sessions, duration_s, sent_bytes)\n"
			   "SELECT account_id, (started_at AT TIME ZONE 'UTC')::date, COALESCE(mountpoint, ''), count(*),\n"
			   "       COALESCE(sum(GREATEST(0, floor(extract(epoch FROM last_seen_at - started_at)))), 0)::bigint,\n"
			   "       COALESCE(sum(sent_bytes), 0)::bigint\n"
			   "  FROM rover_account_connections\n"
			   " WHERE " MH_RC_SQL_USAGE_JOURS " > 0\n"
			   "   AND (started_at AT TIME ZONE 'UTC')::date >= " RC_SQL_JOUR_COMPLET "\n"
			   "   AND (started_at AT TIME ZONE 'UTC')::date < (now() AT TIME ZONE 'UTC')::date\n"
			   " GROUP BY 1, 2, 3\n"
			   "ON CONFLICT (account_id, day, mountpoint) DO UPDATE SET sessions = EXCLUDED.sessions,\n"
			   "  duration_s = EXCLUDED.duration_s, sent_bytes = EXCLUDED.sent_bytes\n"
			   "  WHERE (rover_account_usage_daily.sessions, rover_account_usage_daily.duration_s,\n"
			   "         rover_account_usage_daily.sent_bytes)\n"
			   "        IS DISTINCT FROM (EXCLUDED.sessions, EXCLUDED.duration_s, EXCLUDED.sent_bytes)",
			   0, nullptr, nullptr);
	long n = -1;
	if (mh_db_ok(r))
		n = strtol(PQcmdTuples(r), nullptr, 10);
	else
		snprintf(err, el, "totaux d'usage des comptes des rovers : %s", mh_db_state(r));
	PQclear(r);
	return n;
}

long mh_rc_usage_purger(mh_db *db, char *err, size_t el)
{
	PGresult *r = mh_q(db,
			   "DELETE FROM rover_account_usage_daily\n"
			   " WHERE " MH_RC_SQL_USAGE_JOURS " = 0\n"
			   "    OR day < (now() AT TIME ZONE 'UTC')::date - (" MH_RC_SQL_USAGE_JOURS " - 1)",
			   0, nullptr, nullptr);
	long n = -1;
	if (mh_db_ok(r))
		n = strtol(PQcmdTuples(r), nullptr, 10);
	else
		snprintf(err, el, "purge des totaux d'usage des comptes des rovers : %s", mh_db_state(r));
	PQclear(r);
	return n;
}
