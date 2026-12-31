/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * NEAR base par base (near.h, docs/hub-c/near-bases.md), PROPRE AU HUB C : clés near_excluded et
 * near_reason de PATCH /bases/{mp} et de POST /bases/bulk, objet « near » des fiches, et aperçu.
 *
 *   POST /api/v1/near/preview   opérateur : {"mountpoints": […] ou "filter": {…}, "near_excluded": bool,
 *                               "single": bool, "maintenance": bool} ; maintenance : arrêt d'une seule base
 *   GET  /api/v1/near/state     opérateur : {"caster_pending": bool}, le caster n'a pas repris sa table
 *
 * L'aperçu refait le choix du caster avec les positions en direct et ne rend que des nombres : ni nom,
 * ni compte, ni position de rover. Il n'écrit rien. Ce qu'il ne sait pas est dit « inconnu », jamais
 * zéro.
 */
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "castercfg.h"
#include "chrono.h"
#include "json.h"
#include "log.h"
#include "mapi.h"
#include "near.h"
#include "outils_routes.h"
#include "quotas.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_near.h"
#include "rovers_comptes.h"
#include "rovers_comptes_db.h"
#include "bases_journal.h"
#include "virtuels.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ demande et écriture */

int mh_near_demande_lire(mh_ctx *c, const mh_field *exclue, const mh_field *motif, mh_near_demande *d)
{
	*d = (mh_near_demande){.demande = exclue->present, .exclure = exclue->present && exclue->b,
			       .motif = motif->present};
	mh_buf_init(&d->texte, 0);
	if (!d->motif)
		return 0;
	if (!d->exclure) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "near_reason accompagne near_excluded: true", 0);
		return -1;
	}
	int r = mh_near_motif(motif->s ? motif->s : "", motif->len, &d->texte);
	mh_buf_putc(&d->texte, 0);
	if (r == 0 && !mh_buf_failed(&d->texte))
		return 0;
	mh_api_error(c, r == 0 ? MH_E_INTERNAL : MH_E_BAD_REQUEST, nullptr,
		     r == 0    ? "mémoire"
		     : r == -1 ? "motif trop long (80 caractères au plus)"
			       : "motif illisible (une seule ligne de texte)",
		     0);
	return -1;
}

void mh_near_demande_liberer(mh_near_demande *d)
{
	mh_buf_free(&d->texte);
}

static int refuser(mh_ctx *c, mh_db *db, PGresult *r)
{
	mh_db_error(c, r);
	PQclear(r);
	mh_db_rollback(db);
	return -1;
}

int mh_near_appliquer(mh_ctx *c, mh_db *db, const mh_near_demande *d, const char *noms, size_t choisies, const char *une,
		      int64_t compte, json_t **changees, int64_t *ecartees)
{
	*changees = nullptr;
	*ecartees = 0;
	const char *v[2] = {noms, d->motif ? d->texte.data : nullptr}, *vi[2] = {noms, une ? "true" : "false"};
	static const unsigned t[2] = {MH_OID_TEXT_ARRAY, MH_OID_TEXT}, ti[2] = {MH_OID_TEXT_ARRAY, MH_OID_BOOL};
	/* Bases verrouillées : une base archivée ou effacée entre-temps attend la fin. */
	PGresult *r = mh_qt(db,
			    "SELECT count(*), (SELECT count(DISTINCT m) FROM unnest($1) m) FROM (SELECT 1 FROM bases\n"
			    "   WHERE mountpoint = ANY($1) AND origin = 'local' AND state <> 'archived' ORDER BY mountpoint FOR SHARE) x",
			    1, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1)
		return refuser(c, db, r);
	int64_t servables = mh_db_i64(r, 0, 0);
	*ecartees = mh_db_i64(r, 0, 1) - servables;
	PQclear(r);
	if (une && servables == 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "NEAR ne sert que les bases locales non archivées", 0);
		return -1;
	}
	if (d->exclure) {
		/* Déjà retirée : date gardée ; motif changé seulement s'il est donné. En attente d'un contrôle : le
		 * retrait devient celui de l'équipe, que le hub ne lève pas seul. */
		r = mh_qt(db,
			  "INSERT INTO base_near AS n (mountpoint, excluded, reason, excluded_at)\n"
			  "SELECT mountpoint, true, NULLIF($2, ''), now() FROM bases\n"
			  " WHERE mountpoint = ANY($1) AND origin = 'local' AND state <> 'archived'\n"
			  "ON CONFLICT (mountpoint) DO UPDATE SET excluded = true,\n"
			  "   reason = CASE WHEN $2 IS NULL AND n.reason NOT IN " MH_NEAR_SQL_ATTENTES " THEN n.reason ELSE EXCLUDED.reason END,\n"
			  "   excluded_at = COALESCE(n.excluded_at, now())\n"
			  " WHERE NOT n.excluded OR ($2 IS NOT NULL AND n.reason IS DISTINCT FROM EXCLUDED.reason)\n"
			  "    OR ($2 IS NULL AND n.reason IN " MH_NEAR_SQL_ATTENTES ")\n"
			  "RETURNING mountpoint",
			  2, v, nullptr, t);
	} else {
		r = mh_qt(db,
			  "UPDATE base_near SET excluded = false, reason = NULL, excluded_at = NULL,\n"
			  "       moved_at = CASE WHEN $2 AND NOT excluded THEN NULL ELSE moved_at END\n"
			  " WHERE mountpoint = ANY($1) AND (excluded OR ($2 AND moved_at IS NOT NULL)) RETURNING mountpoint",
			  2, vi, nullptr, ti);
	}
	if (!mh_db_ok(r))
		return refuser(c, db, r);
	int n = PQntuples(r);
	json_t *l = json_array();
	bool ok = l != nullptr;
	for (int i = 0; ok && i < n; i++)
		ok = json_array_append_new(l, json_string(PQgetvalue(r, i, 0))) == 0;
	PQclear(r);
	/* Une ligne au journal par action : bases, motif, auteur. Rien si rien ne change. */
	mh_buf det;
	mh_buf_init(&det, 0);
	json_t *doc = ok && n ? json_pack("{s:I, s:i, s:O}", "selected", (json_int_t)choisies, "changed", n, "bases", l)
			      : nullptr;
	if (ok && n && (!doc || mh_json_dump(doc, &det) != 0))
		ok = false;
	json_decref(doc);
	if (ok && n) {
		mh_buf_putc(&det, 0);
		char act[32];
		mh_i64s(compte, act);
		const char *w[5] = {act, d->exclure ? "base_near_exclude" : "base_near_include", une ? une : "bases",
				    d->motif && d->texte.data[0] ? d->texte.data : nullptr, det.data};
		static const unsigned tw[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		r = mh_buf_failed(&det)
			    ? nullptr
			    : mh_qt(db,
				    "WITH m AS (INSERT INTO moderation_log (actor, action, target, reason, details) VALUES ($1, $2, $3, $4, $5)),\n"
				    " x AS (DELETE FROM base_near WHERE NOT excluded AND moved_at IS NULL)\n"
				    "SELECT 1",
				    5, w, nullptr, tw);
		if (!mh_db_ok(r)) {
			mh_buf_free(&det);
			json_decref(l);
			return refuser(c, db, r);
		}
		PQclear(r);
	}
	mh_buf_free(&det);
	if (!ok) {
		json_decref(l);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		return -1;
	}
	*changees = l;
	return 0;
}

void mh_near_journal(mh_db *db, const mh_near_demande *d, const json_t *changees, int64_t compte)
{
	size_t n = json_array_size(changees);
	mh_bases_reglages r;
	bool illisible;
	if (!n || mh_bases_reglages_charger(db, &r, &illisible) != 0 || !r.journal)
		return;
	char *txt = json_dumps(changees, JSON_COMPACT);
	char act[32];
	mh_i64s(compte, act);
	const char *v[5] = {txt, act, d->exclure ? "near_excluded" : "near_included",
			    d->exclure ? "base retirée de NEAR" : "base de nouveau servie par NEAR",
			    d->motif ? d->texte.data : ""};
	static const unsigned t[5] = {MH_OID_JSONB, MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT};
	PGresult *res = txt ? mh_qt(db,
				    "INSERT INTO base_journal (mountpoint, kind, actor, message, details)\n"
				    "SELECT b.mountpoint, $3, $2, $4, jsonb_strip_nulls(jsonb_build_object('reason', NULLIF($5, '')))\n"
				    "  FROM jsonb_array_elements_text($1) x JOIN bases b ON b.mountpoint = x",
				    5, v, nullptr, t)
			    : nullptr;
	if (!mh_db_ok(res))
		mh_warn("journal des bases : changement de NEAR non noté");
	PQclear(res);
	free(txt);
}

void mh_near_dire_caster(const mh_config *cfg, json_t *doc, const mh_user *u, int sync, const char *err)
{
	/* L'échec a pu venir avant la marque « à reprendre » : posée ici, le hub réessaie. */
	if (sync < 0 && mh_caster_mark_pending(cfg) != 0)
		mh_warn("NEAR : reprise de la table du caster non notée");
	/* Un autre fichier refusé par le caster n'empêche pas ces changements d'être en service. */
	bool fait = mh_caster_repris(sync, "sourcetable") && mh_caster_repris(sync, "source.auth");
	json_object_set_new(doc, "caster_reloaded", json_boolean(fait));
	if (!fait && u->role >= MH_ROLE_OPERATOR)
		json_object_set_new(doc, "caster_error", json_string(err[0] ? err : "erreur"));
}

/* ------------------------------------------------------------------ fiches */

static json_t *cellule(const PGresult *r, int i, int j)
{
	return PQgetisnull(r, i, j) ? json_null() : json_string(PQgetvalue(r, i, j));
}

int mh_near_joindre(mh_ctx *c, mh_db *db, json_t *doc, const char *mp)
{
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	/* « reserved » : le caster écarte alors la base de NEAR, sauf si tout le réseau est réservé. */
	PGresult *r = mh_qt(db,
			    "SELECT COALESCE(n.mountpoint, s.mountpoint), COALESCE(n.excluded, false), n.reason,\n"
			    "       to_json(n.excluded_at) #>> '{}', to_json(n.moved_at) #>> '{}', s.mountpoint IS NOT NULL,\n"
			    "       CASE WHEN n.moved_at IS NULL THEN NULL WHEN w.verdict = 'moved' AND " MH_NEAR_SQL_RECENT " THEN 'moved'\n"
			    "            WHEN " MH_NEAR_SQL_APPUYE " THEN 'stable' ELSE 'unknown' END,\n"
			    "       CASE n.reason WHEN '" MH_NEAR_A_CONFIRMER "' THEN 'owner_position'\n"
			    "            WHEN '" MH_NEAR_A_CONTROLER "' THEN 'automatic_service' END\n"
			    "  FROM (SELECT * FROM base_near WHERE $1 IS NULL OR mountpoint = $1) n\n"
			    "  FULL JOIN (SELECT mountpoint FROM rover_reserved_mounts WHERE ($1 IS NULL OR mountpoint = $1)\n"
			    "              AND NOT EXISTS (SELECT 1 FROM settings WHERE key = '" MH_RC_REGLAGE "'\n"
			    "                  AND jsonb_typeof(value) = 'object' AND value->'reserve_all' = 'true'::jsonb)) s\n"
			    "    ON s.mountpoint = n.mountpoint LEFT JOIN base_watch w ON w.mountpoint = n.mountpoint",
			    1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	int n = PQntuples(r);
	json_t *par = json_object();
	bool ok = par != nullptr;
	for (int i = 0; ok && i < n; i++)
		ok = json_object_set_new(par, PQgetvalue(r, i, 0),
					 json_pack("{s:b, s:o, s:o, s:o, s:o, s:o, s:b}", "excluded", mh_db_bool(r, i, 1), "reason",
						   cellule(r, i, 2), "pending", cellule(r, i, 7), "excluded_at", cellule(r, i, 3),
						   "moved_at", cellule(r, i, 4), "moved_state", cellule(r, i, 6), "reserved",
						   mh_db_bool(r, i, 5))) == 0;
	PQclear(r);
	json_t *items = mp ? nullptr : json_object_get(doc, "items"), *b;
	size_t k;
	if (ok && mp && json_object_get(par, mp))
		ok = json_object_set(doc, "near", json_object_get(par, mp)) == 0;
	json_array_foreach(items, k, b)
	{
		const char *m = json_string_value(json_object_get(b, "mountpoint"));
		json_t *x = ok && m ? json_object_get(par, m) : nullptr;
		if (x)
			ok = json_object_set(b, "near", x) == 0;
	}
	json_decref(par);
	if (ok)
		return 0;
	mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	return -1;
}

int mh_near_joindre_ou_liberer(mh_ctx *c, mh_db *db, json_t *doc, const char *mp)
{
	int rc = mh_near_joindre(c, db, doc, mp);
	if (rc != 0)
		json_decref(doc);
	return rc;
}

/* ------------------------------------------------------------------ aperçu */

/* Base de l'aperçu, triée par nom. */
typedef struct {
	char *nom; /* emprunté au texte de la sourcetable */
	size_t n;
	mh_near_base b;
	bool sans_near;	    /* écartée seulement par la marque « no-near », d'après le relevé */
	bool marquee;	    /* marque « no-near » dans la table publiée */
} fiche;

static int par_nom(const void *a, const void *b)
{
	const fiche *x = a, *y = b;
	size_t m = x->n < y->n ? x->n : y->n;
	int c = m ? memcmp(x->nom, y->nom, m) : 0;
	return c ? c : (x->n > y->n) - (x->n < y->n);
}

static fiche *trouver(fiche *v, size_t n, const char *nom, size_t l)
{
	fiche cle = {.nom = (char *)(uintptr_t)nom, .n = l};
	return n && nom ? bsearch(&cle, v, n, sizeof *v, par_nom) : nullptr;
}

/* Fichier du dossier du caster : texte (à libérer), ou nullptr. */
static char *lire(const char *dossier, const char *nom, size_t *n)
{
	char p[4096];
	if (snprintf(p, sizeof p, "%s/%s", dossier, nom) >= (int)sizeof p)
		return nullptr;
	int fd = open(p, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return nullptr;
	mh_buf b;
	mh_buf_init(&b, (size_t)64 * 1024 * 1024);
	char t[8192];
	ssize_t k;
	while ((k = read(fd, t, sizeof t)) > 0)
		mh_buf_put(&b, t, (size_t)k);
	close(fd);
	mh_buf_putc(&b, 0);
	if (k < 0 || mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	*n = b.len - 1;
	return mh_buf_steal(&b, nullptr);
}

bool mh_near_acces_rovers(const mh_config *cfg)
{
	size_t n = 0;
	char *yaml = lire(cfg->caster_config_dir, "caster.yaml", &n);
	bool actif = false;
	for (size_t i = 0; yaml && i < n;) {
		const char *debut = yaml + i, *nl = memchr(debut, '\n', n - i);
		size_t fin = nl ? (size_t)(nl - yaml) : n;
		const char cle[] = "rover_auth_file:";
		if (fin - i >= sizeof cle - 1 && !memcmp(debut, cle, sizeof cle - 1)) {
			size_t j = i + sizeof cle - 1;
			while (j < fin && (yaml[j] == ' ' || yaml[j] == '\t'))
				j++;
			actif = j < fin && (yaml[j] == '/' || yaml[j] == '.' ||
				((yaml[j] == '"' || yaml[j] == '\'') && j + 1 < fin && yaml[j+1] == '/'));
			break;
		}
		i = fin + 1;
	}
	free(yaml);
	return actif;
}

int mh_near_suit_droits(const mh_config *cfg)
{
	size_t n = 0;
	char *yaml = lire(cfg->caster_config_dir, "caster.yaml", &n);
	int r = yaml ? mh_near_droits(yaml, n) : -1;
	free(yaml);
	return r;
}

/* Lignes STR de la sourcetable publiée : NEAR se sert de ces positions-là, pas de celles des flux. */
static fiche *table(char *s, size_t n, size_t *nb)
{
	size_t cap = 0, k = 0;
	fiche *v = nullptr;
	*nb = 0;
	for (size_t a = 0; a < n;) {
		char *nl = memchr(s + a, '\n', n - a);
		size_t e = nl ? (size_t)(nl - s) : n;
		if (e - a > 4 && !memcmp(s + a, "STR;", 4)) {
			const char *ch[19];
			size_t c = 0;
			for (size_t i = a; c < 19 && i <= e; c++) {
				ch[c] = s + i;
				while (i < e && s[i] != ';')
					i++;
				i++;
			}
			if (c >= 11) {
				if (k == cap) {
					size_t nc = cap ? cap * 2 : 256;
					fiche *g = realloc(v, nc * sizeof *g);
					if (!g) {
						free(v);
						return nullptr;
					}
					v = g;
					cap = nc;
				}
				v[k] = (fiche){.nom = s + (ch[1] - s), .n = (size_t)(ch[2] - ch[1]) - 1};
				/* strtod s'arrête au « ; » suivant. */
				v[k].b.lat = strtod(ch[9], nullptr);
				v[k].b.lon = strtod(ch[10], nullptr);
				/* Champ libre (le 19e), comme mh_mark_no_near. */
				for (const char *p = c == 19 ? ch[18] : s + e; p + 7 <= s + e && *p != ';'; p++)
					v[k].marquee = v[k].marquee || !strncasecmp(p, "no-near", 7);
				k++;
			}
		}
		a = e + 1;
	}
	if (!v)
		v = calloc(1, sizeof *v);
	else
		qsort(v, k, sizeof *v, par_nom);
	*nb = v ? k : 0;
	return v;
}

typedef struct {
	int64_t id;
	double lat, lon;
} ou;

static int par_id(const void *a, const void *b)
{
	const ou *x = a, *y = b;
	return (x->id > y->id) - (x->id < y->id);
}

/* Consultation ponctuelle de /net : la date de la dernière GGA n'est pas celle
 * de la dernière collecte d'une session. Aucun ajout à l'historique des positions. */
typedef struct {
	const char *nom;
	mh_cnet net;
	bool disponible;
	size_t directs, virtuels;
	struct timespec instant;
} maintenance;

typedef struct {
	json_t *releve;	 /* relevé du caster, ou nul */
	maintenance *arret; /* nul pour l'aperçu des réglages */
	ou *pos;	 /* positions en direct, triées par numéro de session */
	size_t npos;
	bool generale;
	bool limiter;	 /* tout le réseau réservé, et NEAR suit la liste de chaque compte */
	PGresult *comptes; /* alors : comptes connectés, triés par nom */
	int64_t choisies, servables, changees, avant, apres;
	const char *cause; /* effet inconnu : pourquoi */
} donnees;

static bool recent(const maintenance *a, const char *date, size_t n)
{
	int64_t sec;
	int32_t ns;
	if (!date || mh_chrono_parse(date, n, &sec, &ns))
		return false;
	double age = difftime(a->instant.tv_sec, sec) + (double)(a->instant.tv_nsec - ns) / 1e9;
	return age >= 0 && age <= (double)MH_NEAR_RELEVE_S;
}

static bool servie(const maintenance *a, const mh_cnet_session *s)
{
	return mh_ostr_eq(s->kind, "client", 6) && s->source_virtual &&
	       mh_ostr_eq(s->virtual_mountpoint, a->nom, strlen(a->nom));
}

static int par_session(const void *id, const void *valeur)
{
	int64_t cle = *(const int64_t *)id, session = ((const mh_cnet_session *)valeur)->id;
	return (cle > session) - (cle < session);
}

static void preparer_arret(const mh_config *cfg, donnees *d)
{
	maintenance *a = d->arret;
	char err[256];
	a->disponible = mh_mapi_net(cfg, &a->net, err, sizeof err) == 0;
	clock_gettime(CLOCK_REALTIME, &a->instant);
	if (!a->disponible) {
		d->cause = "caster";
		return;
	}
	for (size_t i = 0; i < a->net.n; i++) {
		const mh_cnet_session *s = &a->net.v[i];
		if (servie(a, s))
			a->virtuels++;
		else if (mh_ostr_eq(s->kind, "client", 6) && !s->source_virtual &&
			 mh_ostr_eq(s->mountpoint, a->nom, strlen(a->nom)))
			a->directs++;
	}
	const json_t *date = json_object_get(d->releve, "at");
	if (!d->cause && !recent(a, json_string_value(date), json_string_length(date)))
		d->cause = "stale";
	if (!d->cause && json_is_true(json_object_get(d->releve, "truncated")))
		d->cause = "truncated";
	if (!d->cause && mh_caster_pending(cfg))
		d->cause = "pending";
}

static int releve(mh_ctx *c, mh_db *db, donnees *d)
{
	const char *w[1] = {MH_VIRT_KEY};
	PGresult *r = mh_q(db, "SELECT value::text, extract(epoch FROM now() - updated_at)::float8 FROM settings WHERE key = $1", 1, w,
		 nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0))
		d->releve = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
	const char *etat = json_string_value(json_object_get(d->releve, "state"));
	if (!etat || strcmp(etat, "ok") != 0)
		d->cause = "caster";
	else if (strtod(PQgetvalue(r, 0, 1), nullptr) > (double)MH_NEAR_RELEVE_S)
		d->cause = "stale";
	PQclear(r);
	return 0;
}

/* Ce que la base de données sait : relevé du caster, positions, effet sur les bases choisies. Les
 * bases qui resteraient écartées malgré « servir » (antenne déplacée, réservées) sont rendues dans
 * *reste. `seule` : règle du PATCH (mh_near_appliquer), qui lève un retrait d'office s'il est seul.
 * 0, ou -1 et l'erreur écrite. */
static int charger(mh_ctx *c, mh_db *db, const char *noms, bool exclure, bool seule, donnees *d, PGresult **reste)
{
	const char *v[3] = {noms, exclure ? "true" : "false", seule ? "true" : "false"}, *vr[2] = {noms, v[2]};
	static const unsigned t[3] = {MH_OID_TEXT_ARRAY, MH_OID_BOOL, MH_OID_BOOL};
	*reste = nullptr;
	PGresult *r = mh_qt(db,
			    "SELECT count(*), count(*) FILTER (WHERE COALESCE(n.excluded, false) IS DISTINCT FROM $2\n"
			    "                             OR ($3 AND NOT $2 AND n.moved_at IS NOT NULL)),\n"
			    "       (SELECT count(DISTINCT m) FROM unnest($1) m)\n"
			    "  FROM bases b LEFT JOIN base_near n ON n.mountpoint = b.mountpoint\n"
			    " WHERE b.mountpoint = ANY($1) AND b.origin = 'local' AND b.state <> 'archived'",
			    3, v, nullptr, t);
	if (!mh_db_ok(r) || PQntuples(r) != 1)
		goto echec;
	d->servables = mh_db_i64(r, 0, 0);
	d->changees = mh_db_i64(r, 0, 1);
	d->choisies = mh_db_i64(r, 0, 2);
	PQclear(r);
	r = mh_qt(db,
		  "SELECT mountpoint FROM base_near WHERE moved_at IS NOT NULL AND mountpoint = ANY($1) AND (excluded OR NOT $2)\n"
		  "UNION SELECT mountpoint FROM bases_en_attente WHERE mountpoint = ANY($1)\n"
		  "UNION SELECT mountpoint FROM rover_reserved_mounts WHERE mountpoint = ANY($1)\n"
		  "  AND NOT EXISTS (SELECT 1 FROM settings WHERE key = '" MH_RC_REGLAGE "'\n"
		  "      AND jsonb_typeof(value) = 'object' AND value->'reserve_all' = 'true'::jsonb)",
		  2, vr, nullptr, t);
	if (!mh_db_ok(r))
		goto echec;
	*reste = r;
	if (releve(c, db, d))
		return -1;
	if (d->cause)
		return 0;
	if (!d->arret) {
		r = mh_q(db,
			 "SELECT caster_id, lat, lon FROM sessions WHERE ended_at IS NULL AND kind = 'client'\n"
			 "   AND lat IS NOT NULL AND lon IS NOT NULL",
			 0, nullptr, nullptr);
		if (!mh_db_ok(r))
			goto echec;
		int n = PQntuples(r);
		d->pos = calloc(n ? (size_t)n : 1, sizeof *d->pos);
		for (int i = 0; d->pos && i < n; i++)
			d->pos[i] = (ou){mh_db_i64(r, i, 0), strtod(PQgetvalue(r, i, 1), nullptr),
					 strtod(PQgetvalue(r, i, 2), nullptr)};
		PQclear(r);
		if (!d->pos) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			return -1;
		}
		d->npos = (size_t)n;
		qsort(d->pos, d->npos, sizeof *d->pos, par_id);
	}
	int tout = d->limiter ? mh_rc_reserve_tout(db) : 0;
	d->limiter = tout == 1;
	if (tout == 0)
		return 0;
	const char *vc[2] = {MH_VIRT_KEY, MH_RC_SERVICE};
	r = tout < 0 ? nullptr
		     : mh_q(db,
			    "SELECT * FROM (SELECT username, all_mounts, to_json(mounts)::text FROM rover_accounts\n"
			    " WHERE NOT suspended AND (expires_at IS NULL OR expires_at > now()) AND username <> $2\n"
			    "   AND username IN (SELECT x->>'user' FROM settings, jsonb_array_elements(CASE WHEN\n"
			    "       jsonb_typeof(value->'rovers') = 'array' THEN value->'rovers' ELSE '[]'::jsonb END) x WHERE key = $1)\n"
			    "UNION ALL SELECT $2, true, '[]') a ORDER BY username COLLATE \"C\"",
			    2, vc, nullptr);
	if (!mh_db_ok(r))
		goto echec;
	d->comptes = r;
	return 0;
echec:
	mh_db_error(c, r);
	PQclear(r);
	return -1;
}

/* Bases d'un compte limité, par rang dans la table. */
typedef struct {
	bool tous;
	int *rangs;
	size_t n;
} liste;

static int par_rang(const void *a, const void *b)
{
	int x = *(const int *)a, y = *(const int *)b;
	return (x > y) - (x < y);
}

static void listes_liberer(liste *l, int n)
{
	for (int i = 0; l && i < n; i++)
		free(l[i].rangs);
	free(l);
}

static liste *listes(const PGresult *comptes, fiche *v, size_t nb)
{
	int n = PQntuples(comptes);
	liste *l = calloc(n ? (size_t)n : 1, sizeof *l);
	for (int i = 0; l && i < n; i++) {
		l[i].tous = mh_db_bool(comptes, i, 1);
		json_t *m = mh_json_parse_serde(PQgetvalue(comptes, i, 2), (size_t)PQgetlength(comptes, i, 2)), *x;
		size_t j;
		l[i].rangs = calloc(json_array_size(m) + 1, sizeof(int));
		if (!m || !l[i].rangs) {
			json_decref(m);
			listes_liberer(l, n);
			return nullptr;
		}
		json_array_foreach(m, j, x)
		{
			const char *nom = json_string_value(x);
			const fiche *f = nom ? trouver(v, nb, nom, strlen(nom)) : nullptr;
			if (f)
				l[i].rangs[l[i].n++] = (int)(f - v);
		}
		qsort(l[i].rangs, l[i].n, sizeof(int), par_rang);
		json_decref(m);
	}
	return l;
}

static int rang_compte(const PGresult *comptes, const char *nom)
{
	int lo = 0, hi = nom ? PQntuples(comptes) : 0;
	while (lo < hi) {
		int m = lo + (hi - lo) / 2, c = strcmp(PQgetvalue(comptes, m, 0), nom);
		if (c == 0)
			return m;
		if (c < 0)
			lo = m + 1;
		else
			hi = m;
	}
	return -1;
}

/* Rovers sur NEAR, avec leur position, la base servie et la liste de leur compte (`l`, nul si NEAR ne
 * la suit pas). -1 : mémoire. */
static int rovers(const donnees *d, fiche *v, size_t nb, const liste *l, mh_near_rover **out, size_t *nr)
{
	const json_t *rv = json_object_get(d->releve, "rovers"), *mps = json_object_get(d->releve, "mountpoints"), *x;
	size_t i, j;
	json_t *near = json_object();
	mh_near_rover *w = calloc(json_array_size(rv) + 1, sizeof *w);
	*out = w;
	*nr = 0;
	if (!near || !w) {
		json_decref(near);
		return -1;
	}
	json_array_foreach(mps, j, x)
	{
		const char *ty = json_string_value(json_object_get(x, "type")), *nm = json_string_value(json_object_get(x, "name"));
		if (ty && nm && (!d->generale || !strcmp(nm, "NEAR")) && !strcmp(ty, "near") && json_object_set_new(near, nm, json_true()) != 0) {
			json_decref(near);
			return -1;
		}
	}
	json_array_foreach(rv, i, x)
	{
		const char *mp = json_string_value(json_object_get(x, "mountpoint")),
			   *par = json_string_value(json_object_get(x, "served_by")),
			   *base = json_string_value(json_object_get(x, "base"));
		if (!mp || !json_object_get(near, mp) || (par && !strcmp(par, "vbs")))
			continue;
		ou cle = {.id = json_integer_value(json_object_get(x, "id"))};
		const ou *p = d->npos ? bsearch(&cle, d->pos, d->npos, sizeof *d->pos, par_id) : nullptr;
		const fiche *f = base ? trouver(v, nb, base, strlen(base)) : nullptr;
		const char *user = json_string_value(json_object_get(x, "user"));
		int k = l ? rang_compte(d->comptes, user) : -1;
		if (d->arret) {
			/* Les deux relevés doivent décrire le même abonnement. Les connexions de
			 * /net non retrouvées ici seront comptées à part, parmi les inconnues. */
			const maintenance *a = d->arret;
			if (!base || strcmp(base, a->nom) || !par || strcmp(par, "base") || !a->net.n)
				continue;
			const mh_cnet_session *s = bsearch(&cle.id, a->net.v, a->net.n, sizeof *a->net.v, par_session);
			if (!s || !servie(a, s) || !mh_ostr_eq(s->mountpoint, mp, strlen(mp)))
				continue;
			/* /net sait donner des coordonnées même quand la GGA est sans
			 * solution. Le caster admet les qualités 1 à 8 (near_position_gga). */
			if (f && f->b.avant && (!l || (user && mh_ostr_eq(s->user, user, strlen(user)))) &&
			    s->has_position && s->has_gga && s->has_quality && s->quality >= 1 && s->quality <= 8 &&
			    recent(a, s->gga_date.p, s->gga_date.n)) {
				cle.lat = s->lat;
				cle.lon = s->lon;
				p = &cle;
			}
		}
		/* Servi par une base que la table ne connaît pas, ou compte inconnu : effet inconnu, comme
		 * sans position. */
		w[(*nr)++] = (mh_near_rover){.position = p && (!base || f) && (!l || k >= 0), .lat = p ? p->lat : 0.0, .lon = p ? p->lon : 0.0,
					     .base = f ? (int)(f - v) : -1};
		if (k >= 0 && !l[k].tous) {
			w[*nr - 1].limite = true;
			w[*nr - 1].permises = l[k].rangs;
			w[*nr - 1].np = l[k].n;
			if (d->arret && !bsearch(&w[*nr - 1].base, l[k].rangs, l[k].n, sizeof(int), par_rang))
				w[*nr - 1].position = false; /* droits et relevé se contredisent */
		}
	}
	json_decref(near);
	return 0;
}

static bool near_present(const donnees *d)
{
	const json_t *mps = json_object_get(d->releve, "mountpoints"), *x;
	size_t j;
	json_array_foreach(mps, j, x)
	{
		const char *ty = json_string_value(json_object_get(x, "type"));
		const char *nom = json_string_value(json_object_get(x, "name"));
		if (ty && (!d->generale || (nom && !strcmp(nom, "NEAR"))) && !strcmp(ty, "near") && !json_is_false(json_object_get(x, "in_sourcetable")))
			return true;
	}
	return false;
}

/* Calcul sans la base de données. -1 : mémoire. */
static int calculer(const mh_config *cfg, donnees *d, char *const *mps, const size_t *mpl, size_t nn, bool exclure,
		    const PGresult *reste, double *avance, double suite, double alerte, mh_near_bilan *bilan)
{
	int rc = -1;
	size_t n = 0, nb = 0, nr = 0, i;
	fiche *v = nullptr;
	mh_near_base *b = nullptr;
	mh_near_rover *w = nullptr;
	liste *l = nullptr;
	const json_t *x;
	char *yaml = lire(cfg->caster_config_dir, "caster.yaml", &n);
	*avance = yaml ? mh_near_avance(yaml, n) : MH_NEAR_AVANCE_M;
	free(yaml);
	char *txt = lire(cfg->caster_config_dir, "sourcetable.dat", &n);
	if (!txt) {
		d->cause = "table";
		return 0;
	}
	if (!near_present(d)) {
		d->cause = "near_absent";
		free(txt);
		return 0;
	}
	if (!(v = table(txt, n, &nb)))
		goto out;
	json_array_foreach(json_object_get(d->releve, "bases"), i, x)
	{
		const char *nom = json_string_value(json_object_get(x, "mountpoint")),
			   *ex = json_string_value(json_object_get(x, "exclusion"));
		fiche *f = nom ? trouver(v, nb, nom, strlen(nom)) : nullptr;
		if (!f)
			continue;
		f->b.avant = f->b.apres = json_is_true(json_object_get(x, "near_candidate"));
		f->sans_near = !f->b.avant && ex && !strcmp(ex, "no_near");
		/* Table et relevé se contredisent : le dernier changement n'est pas encore pris, ou pas
		 * encore relevé. L'effet serait compté depuis une situation déjà passée. */
		if (f->marquee ? f->b.avant : f->sans_near) {
			d->cause = "pending";
			rc = 0;
			goto out;
		}
	}
	for (i = 0; i < nn; i++) {
		fiche *f = trouver(v, nb, mps[i], mpl[i]);
		if (f)
			f->b.apres = exclure ? false : f->b.avant || f->sans_near;
	}
	for (int k = 0; !exclure && k < PQntuples(reste); k++) {
		fiche *f = trouver(v, nb, PQgetvalue(reste, k, 0), (size_t)PQgetlength(reste, k, 0));
		if (f)
			f->b.apres = f->b.avant;
	}
	if (d->limiter && !(l = listes(d->comptes, v, nb)))
		goto out;
	if (rovers(d, v, nb, l, &w, &nr) != 0 || !(b = calloc(nb ? nb : 1, sizeof *b)))
		goto out;
	for (i = 0; i < nb; i++) {
		b[i] = v[i].b;
		d->avant += b[i].avant;
		d->apres += b[i].apres;
	}
	rc = mh_near_simuler(b, nb, w, nr, *avance, suite != 0.0 ? suite : *avance, alerte, bilan);
out:
	free(b);
	free(w);
	if (l)
		listes_liberer(l, PQntuples(d->comptes));
	free(v);
	free(txt);
	return rc;
}

static bool limite_apercu(mh_ctx *c, const mh_user *u)
{
	char cle[48];
	snprintf(cle, sizeof cle, "near:%" PRId64, u->id);
	uint64_t attente = mh_limiter_check(mh_limiter(), cle, MH_NEAR_APERCUS_MIN, mh_now_s());
	if (attente) {
		mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)attente);
		return false;
	}
	return true;
}

/* Arrêt de la source, pas seulement retrait de NEAR. Les directs perdent la
 * source demandée. Les virtuels non recoupés ne deviennent jamais des replis. */
static json_t *impact(const donnees *d, const mh_near_bilan *b, double alerte)
{
	const maintenance *a = d->arret;
	char date[64];
	bool horodate = mh_chrono_ser(a->instant.tv_sec, (int32_t)a->instant.tv_nsec, date);
	bool coherent = b->total <= a->virtuels;
	const char *cause = coherent ? d->cause : "caster";
	size_t replis = cause ? 0 : b->change, sans = cause ? 0 : b->sans_base;
	size_t inconnus = a->virtuels - replis - sans;
	return json_pack("{s:s,s:s?,s:s?,s:s?,s:i,s:o,s:o,s:o,s:o,s:o,s:o,s:f,s:o,s:b,s:b}",
			 "state", cause ? "unknown" : "ok", "cause", cause,
			 "calculated_at", horodate ? date : nullptr, "at", json_string_value(json_object_get(d->releve, "at")),
			 "position_max_age_s", MH_NEAR_RELEVE_S,
			 "direct", a->disponible ? json_integer((json_int_t)a->directs) : json_null(),
			 "fallback", cause ? json_null() : json_integer((json_int_t)replis),
			 "without_base", cause ? json_null() : json_integer((json_int_t)sans),
			 "unknown", a->disponible ? json_integer((json_int_t)inconnus) : json_null(),
			 "max_extra_km", replis ? json_real(round(b->supplement_km * 10) / 10) : json_null(),
			 "longest_km", replis ? json_real(round(b->plus_loin_km * 10) / 10) : json_null(),
			 "alert_km", alerte, "beyond_alert", cause ? json_null() : json_integer((json_int_t)b->au_dela),
			 "faithful", (int)(!cause && !b->non_retrouves && b->total == a->virtuels),
			 "truncated", (int)json_is_true(json_object_get(d->releve, "truncated")));
}

/* POST /api/v1/near/preview */
void mh_h_c_seul_near_preview(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field q[MH_BASES_FILTRE_N];
	mh_bases_filtre(q);
	mh_field f[5] = {{.name = "mountpoints", .type = MH_T_OPT_STRVEC},
			 {.name = "filter", .type = MH_T_OPT_STRUCT, .sub = q, .nsub = MH_BASES_FILTRE_N, .sub_name = "ListQuery"},
			 {.name = "near_excluded", .type = MH_T_BOOL},
			 {.name = "single", .type = MH_T_OPT_BOOL},
			 {.name = "maintenance", .type = MH_T_OPT_BOOL}};
	mh_bases_choix ch = {0};
	mh_buf noms;
	mh_buf_init(&noms, 0);
	donnees d = {0};
	maintenance arret = {0};
	PGresult *reste = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	if (!limite_apercu(c, &u))
		goto done;
	if (mh_body_deny(c, "NearPreview", f, 5) != 0)
		goto done;
	if (mh_bases_choisir(c, db, &f[0], &f[1], q, &ch) != 0)
		goto fields;
	for (size_t i = 0; i < ch.n; i++)
		if (memchr(ch.mps[i], 0, ch.mpl[i])) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "nom de base illisible", 0);
			goto fields;
		}
	bool seule = f[3].present && f[3].b;
	if (seule && (!f[0].present || ch.n != 1)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "single demande une seule base, par son nom", 0);
		goto fields;
	}
	if (f[4].present && f[4].b) {
		if (!seule || !f[2].b) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "maintenance demande single et near_excluded", 0);
			goto fields;
		}
		arret.nom = ch.mps[0];
		d.arret = &arret;
	}
	mh_pg_text_array(ch.mps, ch.mpl, ch.n, &noms);
	if (mh_buf_failed(&noms)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	int droits = mh_near_suit_droits(&c->app->cfg);
	d.limiter = droits == 1;
	if (charger(c, db, noms.data, f[2].b, seule, &d, &reste) != 0)
		goto fields;
	double alerte = mh_near_alerte_km(db, &c->app->cfg);
	/* Le calcul se fait sans garder de connexion. */
	mh_db_release(c->app->db, db);
	db = nullptr;
	if (d.arret) {
		if (d.servables != 1) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "base locale non archivée attendue", 0);
			goto fields;
		}
		if (droits < 0)
			d.cause = "table";
		preparer_arret(&c->app->cfg, &d);
	}
	double avance = MH_NEAR_AVANCE_M;
	mh_near_bilan b = {0};
	if (!d.cause && calculer(&c->app->cfg, &d, ch.mps, ch.mpl, ch.n, f[2].b, reste, &avance, 0, alerte, &b) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	if (d.arret) {
		mh_resp_json(c, 200, impact(&d, &b, alerte));
		goto fields;
	}
	const json_t *at = json_object_get(d.releve, "at");
	bool connu = !d.cause;
	json_t *rov = connu ? json_pack("{s:I, s:I, s:I, s:I, s:I, s:I, s:o}", "total", (json_int_t)b.total, "change",
					(json_int_t)b.change, "without_base", (json_int_t)b.sans_base, "unknown",
					(json_int_t)b.inconnus, "not_reproduced", (json_int_t)b.non_retrouves,
					"beyond_alert", (json_int_t)b.au_dela, "longest_km",
					b.change ? json_real(round(b.plus_loin_km * 10.0) / 10.0) : json_null())
			    : json_null();
	mh_resp_json(c, 200,
		     json_pack("{s:s, s:s?, s:s?, s:I, s:I, s:I, s:I, s:o, s:o, s:o, s:o, s:b, s:o, s:f}", "state",
			       connu ? "ok" : "unknown", "cause", d.cause, "at", json_string_value(at), "selected",
			       (json_int_t)d.choisies, "changed", (json_int_t)d.changees, "skipped",
			       (json_int_t)(d.choisies - d.servables), "still_out",
			       (json_int_t)(f[2].b ? 0 : PQntuples(reste)), "candidates_before",
			       connu ? json_integer((json_int_t)d.avant) : json_null(), "candidates_after",
			       connu ? json_integer((json_int_t)d.apres) : json_null(), "rovers", rov, "faithful",
			       connu ? json_boolean(b.non_retrouves == 0) : json_null(), "truncated",
			       (int)json_is_true(json_object_get(d.releve, "truncated")), "hysteresis_m",
			       connu ? json_real(avance) : json_null(), "alert_km", alerte));
fields:
	mh_fields_free(f, 5);
done:
	mh_cnet_free(&arret.net);
	mh_bases_choix_liberer(&ch);
	mh_buf_free(&noms);
	PQclear(reste);
	PQclear(d.comptes);
	json_decref(d.releve);
	free(d.pos);
	mh_user_free(&u);
out:
	if (db)
		mh_db_release(c->app->db, db);
}

/* GET /api/v1/near/state */
void mh_h_c_seul_near_state(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		if (mh_require(c, &u, MH_ROLE_OPERATOR))
			mh_resp_json(c, 200, json_pack("{s:b}", "caster_pending", (int)mh_caster_pending(&c->app->cfg)));
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

/* Réglage du réseau. Aucune liste de sessions, aucune identité dans la réponse. */
static double avance_fichier(const mh_config *cfg, bool *modifiable)
{
	size_t n = 0;
	char *s = lire(cfg->caster_config_dir, "caster.yaml", &n);
	double v = s ? mh_near_avance(s, n) : MH_NEAR_AVANCE_M;
	*modifiable = s && !mh_near_bloc(s, n, 0, nullptr);
	free(s);
	return v;
}

static json_t *comptages(mh_db *db, json_t *releve_caster)
{
	/* La requête ne transmet ni positions, ni identités. Une seule cause par base. */
	char *txt = json_dumps(releve_caster, JSON_COMPACT);
	if (!txt)
		return nullptr;
	const char *v[] = {txt};
	PGresult *r = mh_q(db,
		"WITH b AS (SELECT x.mountpoint mp, b.state, CASE WHEN x.near_candidate THEN 'ok' "
		"WHEN n.moved_at IS NOT NULL THEN 'moved' WHEN m.mountpoint IS NOT NULL AND NOT EXISTS "
		"(SELECT 1 FROM settings WHERE key='" MH_RC_REGLAGE "' AND value->'reserve_all'='true'::jsonb) THEN 'reserved' "
		"WHEN n.excluded AND n.reason IN " MH_NEAR_SQL_ATTENTES " THEN 'pending' "
		"WHEN n.excluded THEN 'removed' ELSE 'other' END statut "
		"FROM jsonb_to_recordset($1::jsonb->'bases') x(mountpoint text, near_candidate boolean, exclusion text) "
		"LEFT JOIN bases b USING(mountpoint) LEFT JOIN base_near n USING(mountpoint) "
		"LEFT JOIN rover_reserved_mounts m USING(mountpoint) "
		"WHERE coalesce(x.exclusion,'') NOT IN ('ssr','ppp_rtk','virtual_line')), "
		"rv AS (SELECT * FROM jsonb_to_recordset($1::jsonb->'rovers') "
		"x(mountpoint text,served_by text,distance_km float8) WHERE mountpoint='NEAR') "
		"SELECT jsonb_build_object('total',count(*),'offered',count(*) FILTER(WHERE statut='ok'),"
		"'offered_to_validate',count(*) FILTER(WHERE statut='ok' AND state='validation'),"
		"'outside',jsonb_build_object('moved',count(*) FILTER(WHERE statut='moved'),"
		"'reserved',count(*) FILTER(WHERE statut='reserved'),'removed',count(*) FILTER(WHERE statut='removed'),"
		"'pending',count(*) FILTER(WHERE statut='pending'),"
		"'other',count(*) FILTER(WHERE statut='other')),'moved_mountpoint',"
		"CASE WHEN count(*) FILTER(WHERE statut='moved')=1 THEN min(mp) FILTER(WHERE statut='moved') END)::text,"
		"(SELECT jsonb_build_object('connected',count(*),'served',count(*) FILTER(WHERE served_by<>'none'),"
		"'median_km',round((percentile_cont(0.5) WITHIN GROUP (ORDER BY distance_km) "
		"FILTER(WHERE served_by='base'))::numeric,1))::text FROM rv) FROM b", 1, v, nullptr);
	free(txt);
	json_t *o = nullptr;
	if (mh_db_ok(r) && PQntuples(r) == 1) {
		json_t *b = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
		json_t *rv = mh_json_parse_serde(PQgetvalue(r, 0, 1), (size_t)PQgetlength(r, 0, 1));
		o = json_pack("{s:o,s:o}", "bases", b, "rovers", rv);
	}
	PQclear(r);
	return o;
}

static json_t *valeurs(const mh_near_reglage *r, double avance)
{
	return json_pack("{s:b,s:f,s:f}", "enabled", (int)r->actif, "hysteresis_m", r->avance != 0.0 ? r->avance : avance,
			 "alert_km", r->km);
}

static void etat_general(mh_ctx *c, mh_db *db, const mh_user *u, bool ecriture, double avance_demandee,
			 int sync, const char *erreur)
{
	const mh_config *cfg = &c->app->cfg;
	mh_near_reglage r;
	donnees d = {.generale = true};
	if (mh_near_lire(db, cfg->rover_max_distance_km, &r)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	if (releve(c, db, &d))
		return;
	bool modifiable;
	double avance = avance_fichier(cfg, &modifiable);
	bool pending = sync < 0 || mh_caster_pending(cfg) || (!d.cause && near_present(&d) != r.actif) ||
		       (r.avance != 0.0 && r.avance != avance);
	json_t *res = d.cause ? json_pack("{s:n,s:n}", "bases", "rovers") : comptages(db, d.releve);
	json_t *v = valeurs(&r, avance);
	if (v)
		json_object_set_new(v, "alert_km_saved", json_boolean(r.km_enregistre));
	json_t *infos = json_pack("{s:{s:f,s:f},s:{s:[i,i,i,i],s:[i,i,i]},s:b,s:b,s:b,s:s,s:s?,s:s?,s:b}",
		"defaults", "hysteresis_m", MH_NEAR_AVANCE_M, "alert_km", cfg->rover_max_distance_km,
		"choices", "hysteresis_m", 500, 1000, 2000, 5000, "alert_km", 20, 50, 100,
		"hysteresis_adjustable", (int)modifiable, "pending", (int)pending, "editable", u->role == MH_ROLE_ADMIN,
		"state", d.cause ? "unknown" : "ok", "cause", d.cause, "at", json_string_value(json_object_get(d.releve, "at")),
		"truncated", (int)json_is_true(json_object_get(d.releve, "truncated")));
	if (!res || !infos || !v || json_object_update(res, v) || json_object_update(res, infos)) {
		json_decref(res);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else {
		if (ecriture) {
			/* pending décrit tout le service. Le résultat de ce PUT ne dépend
			 * pas d’une avance écrite en parallèle par un autre administrateur. */
			if (sync >= 0 && avance_demandee != 0.0 && avance_demandee != avance) {
				json_object_set_new(res, "caster_reloaded", json_false());
				json_object_set_new(res, "caster_error", json_string("avance NEAR en attente"));
			} else {
				mh_near_dire_caster(cfg, res, u, sync, erreur);
			}
		}
		mh_resp_json(c, 200, res);
	}
	json_decref(v);
	json_decref(infos);
	json_decref(d.releve);
}

void mh_h_c_seul_near_get(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (!mh_auth_user(c, db, &u)) {
		if (mh_staff(c, &u))
			etat_general(c, db, &u, false, 0, 0, "");
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

static bool enregistrer(mh_db *db, const mh_user *u, const json_t *modifs, json_t *avant, json_t *apres)
{
	char id[32];
	snprintf(id, sizeof id, "%" PRId64, u->id);
	json_t *det = json_pack("{s:o,s:o}", "before", avant, "after", apres);
	char *journal = det ? json_dumps(det, JSON_COMPACT) : nullptr, *txt = json_dumps(modifs, JSON_COMPACT);
	json_decref(det);
	const char *v[] = {txt, id, journal};
	PGresult *r = !txt || !journal ? nullptr : mh_q(db,
		"WITH e AS (INSERT INTO settings (key,value,updated_at) VALUES ('" MH_NEAR_REG "',$1::jsonb,now()) "
		"ON CONFLICT (key) DO UPDATE SET value = settings.value || EXCLUDED.value, updated_at = now()) "
		"INSERT INTO moderation_log(actor,action,target,details) SELECT $2::bigint,'near_settings','NEAR',$3::jsonb "
		"WHERE $3::jsonb->'before' IS DISTINCT FROM $3::jsonb->'after'",
		3, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	free(txt);
	free(journal);
	return ok;
}

void mh_h_c_seul_near_put(mh_ctx *c)
{
	const mh_config *cfg = &c->app->cfg;
	double origine = cfg->rover_max_distance_km;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[] = {{.name = "enabled", .type = MH_T_OPT_BOOL}, {.name = "hysteresis_m", .type = MH_T_OPT_F64},
			{.name = "alert_km", .type = MH_T_OPT_F64}};
	bool tx = false, modifiable;
	json_t *modifs = nullptr;
	if (mh_auth_user(c, db, &u))
		goto fin;
	if (!mh_require(c, &u, MH_ROLE_ADMIN) || mh_body_deny(c, "NearSettings", f, 3))
		goto done;
	if (!(f[0].present || f[1].present || f[2].present) || f[0].null || f[1].null || f[2].null ||
	    (f[1].present && !mh_near_valide(f[1].d, true, origine)) ||
	    (f[2].present && !mh_near_valide(f[2].d, false, origine))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "réglage NEAR invalide", 0);
		goto done;
	}
	if (mh_db_begin(db))
		goto erreur;
	tx = true;
	/* La première écriture aussi doit sérialiser la lecture de l'état antérieur. */
	PGresult *q = mh_q(db, "SELECT pg_advisory_xact_lock(hashtext('" MH_NEAR_REG "'))", 0, nullptr, nullptr);
	bool ok = mh_db_ok(q);
	PQclear(q);
	mh_near_reglage r;
	if (!ok || mh_near_lire(db, origine, &r))
		goto erreur;
	double avance = avance_fichier(cfg, &modifiable);
	if (f[1].present && !modifiable) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "avance non réglable", 0);
		goto done;
	}
	mh_near_reglage apres = r;
	modifs = json_object();
	if (!modifs)
		goto erreur;
	if (f[0].present && f[0].b != r.actif) {
		apres.actif = f[0].b;
		json_object_set_new(modifs, "enabled", json_boolean(apres.actif));
	}
	if (f[1].present && f[1].d != (r.avance != 0.0 ? r.avance : avance)) {
		apres.avance = f[1].d;
		json_object_set_new(modifs, "hysteresis_m", json_real(apres.avance));
	}
	bool recharger = json_object_size(modifs) != 0;
	if (f[2].present && (!r.km_enregistre || f[2].d != r.km)) {
		apres.km = f[2].d;
		json_object_set_new(modifs, "alert_km", json_real(apres.km));
	}
	if (json_object_size(modifs) && !enregistrer(db, &u, modifs, valeurs(&r, avance), valeurs(&apres, avance)))
		goto erreur;
	if (mh_db_commit(db))
		goto erreur;
	tx = false;
	char detail[512] = "";
	int sync = recharger ? mh_caster_sync(db, cfg, detail, sizeof detail) : 0;
	etat_general(c, db, &u, true, f[1].present ? f[1].d : 0, sync,
		     sync < 0 ? "application au caster en attente" : "");
	goto done;
erreur:
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
done:
	if (tx)
		mh_db_rollback(db);
	json_decref(modifs);
	mh_fields_free(f, 3);
	mh_user_free(&u);
fin:
	mh_db_release(c->app->db, db);
}

void mh_h_c_seul_near_settings_preview(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f = {.name = "hysteresis_m", .type = MH_T_F64};
	donnees d = {0}; /* L’avance vaut pour tous les montages de type near. */
	PGresult *reste = nullptr;
	if (mh_auth_user(c, db, &u))
		goto out;
	if (!mh_require(c, &u, MH_ROLE_ADMIN) || !limite_apercu(c, &u) || mh_body_deny(c, "NearAdvance", &f, 1))
		goto done;
	if (!mh_near_valide(f.d, true, 0)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "avance invalide", 0);
		goto done;
	}
	const mh_config *cfg = &c->app->cfg;
	d.limiter = mh_near_suit_droits(cfg) == 1;
	if (charger(c, db, "{}", false, false, &d, &reste))
		goto done;
	mh_db_release(c->app->db, db);
	db = nullptr;
	bool modifiable;
	double avant = avance_fichier(cfg, &modifiable);
	mh_near_bilan b = {0};
	if (!d.cause && calculer(cfg, &d, nullptr, nullptr, 0, false, reste, &avant, f.d, 0, &b)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	bool quatre = false;
	size_t pos;
	json_t *mp;
	json_array_foreach(json_object_get(d.releve, "mountpoints"), pos, mp) {
		const char *nom = json_string_value(json_object_get(mp, "name"));
		const char *type = json_string_value(json_object_get(mp, "type"));
		if (nom && !strcmp(nom, "NEAR4") && type && !strcmp(type, "near"))
			quatre = true;
	}
	json_t *rv = d.cause ? json_null() : json_pack("{s:I,s:I,s:I,s:I,s:o}", "total", (json_int_t)b.total,
		"change", (json_int_t)b.change, "unknown", (json_int_t)b.inconnus, "not_reproduced", (json_int_t)b.non_retrouves,
		"longest_km", b.change ? json_real(round(b.plus_loin_km * 10) / 10) : json_null());
	mh_resp_json(c, 200, json_pack("{s:s,s:s?,s:s?,s:b,s:f,s:f,s:b,s:o,s:o}", "state", d.cause ? "unknown" : "ok",
		"cause", d.cause, "at", json_string_value(json_object_get(d.releve, "at")),
		"truncated", (int)json_is_true(json_object_get(d.releve, "truncated")), "hysteresis_before_m", avant,
		"hysteresis_after_m", f.d, "near4", (int)quatre, "faithful", d.cause ? json_null() : json_boolean(!b.non_retrouves && !b.inconnus), "rovers", rv));
done:
	PQclear(reste);
	PQclear(d.comptes);
	free(d.pos);
	json_decref(d.releve);
	mh_fields_free(&f, 1);
	mh_user_free(&u);
out:
	if (db)
		mh_db_release(c->app->db, db);
}
