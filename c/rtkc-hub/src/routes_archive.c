/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Enregistrement des mesures des bases (archive RTCM), PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py). Écrans : Système › Données, et la fiche d'une base. Règles : archive_garde.h.
 *
 *   GET  /api/v1/bases-recording          personnel : réglage, origine, place prise par base
 *   PUT  /api/v1/bases-recording          administrateur : {enabled, days?, erase_older?}
 *   POST /api/v1/bases-recording/erase    administrateur : {mountpoint} ou {all: true}
 *   GET  /api/v1/bases/{mp}/recording     personnel, propriétaire de la base : état et place par jour
 *   PUT  /api/v1/bases/{mp}/recording     administrateur : {enabled}
 *
 * mh-qc relit le réglage et l'interrupteur de chaque base toutes les 30 s. Arrêter n'efface rien :
 * les fichiers gardés partent à leur date, ou par « erase ». Une base arrêtée (bases.enregistrement
 * faux) n'est ni enregistrée ni remise (RINEX de Vigie, RINEX et PPK des rovers) ; bases.rinex_allowed
 * faux refuse seulement les rovers. Un levé absolu reste permis : il garde ses propres mesures, comptées
 * dans la place prise. Administrateur seul : effacer est définitif, et rallumer une base remet ses mesures. Chaque changement va au journal de
 * modération.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "archive.h"
#include "archive_reglage.h"
#include "comptes.h"
#include "disque_separe.h"
#include "log.h"
#include "outils_routes.h"
#include "rinex_job.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_rust.h"
#include "travaux_fichiers.h"

#include "mh_common.h"

static mh_db *entree(mh_ctx *c, mh_user *u, bool admin)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (admin && !mh_require(c, u, MH_ROLE_ADMIN)) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

static void sortie(mh_ctx *c, mh_db *db, mh_user *u)
{
	mh_user_free(u);
	mh_db_release(c->app->db, db);
}

static void repondre(mh_ctx *c, json_t *doc)
{
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

static const char *dossier(const mh_ctx *c)
{
	return c->app->cfg.archive_dir ? c->app->cfg.archive_dir : "";
}

/* « AAAAMMJJ » en « AAAA-MM-JJ ». */
static json_t *jour(const char *j)
{
	return json_sprintf("%.4s-%.2s-%.2s", j, j + 4, j + 6);
}

/* Dossier des levés absolus, écrit par mh-ppp (même règle que mh_survey_dir, survey.c). */
static const char *dossier_leves(void)
{
	const char *d = getenv("SURVEY_DIR");
	return d ? d : "/var/lib/hub/surveys";
}

/* {mountpoint, bytes, survey_bytes (compris), bytes_per_day, days, first_day, last_day} */
static json_t *place(const char *mp, const mh_arch_place *p, uint64_t leves)
{
	uint64_t pj = p ? mh_archive_par_jour(p) : 0;
	return json_pack("{s:s, s:I, s:I, s:o, s:I, s:o, s:o}", "mountpoint", mp, "bytes",
			 (json_int_t)((p ? p->octets : 0) + leves), "survey_bytes", (json_int_t)leves, "bytes_per_day",
			 pj ? json_integer((json_int_t)pj) : json_null(), "days", (json_int_t)(p ? p->n : 0), "first_day",
			 p ? jour(p->jours[0].jour) : json_null(), "last_day",
			 p ? jour(p->jours[p->n - 1].jour) : json_null());
}

/* Octets des levés de `mp`, retirés de la liste (numéro mis à 0). */
static uint64_t prendre_leves(mh_arch_leve *l, size_t n, const char *mp)
{
	uint64_t o = 0;
	for (size_t i = 0; i < n; i++)
		if (l[i].id && !strcmp(l[i].mp, mp)) {
			o += l[i].octets;
			l[i].id = 0;
		}
	return o;
}

/* Place prise par toutes les bases : {bytes, survey_bytes (compris), first_day, bases: […]}. */
static json_t *places(const mh_ctx *c, size_t bases, int64_t jours, json_t *disque)
{
	mh_arch_place *p = nullptr;
	mh_arch_leve *lv = nullptr;
	size_t n = 0, nl = 0;
	json_t *l = json_array(), *doc = nullptr;
	uint64_t total = 0, leves = 0;
	const char *premier = nullptr;
	bool ok = l && mh_archive_places(dossier(c), nullptr, (int64_t)time(nullptr), &p, &n) == 0 &&
		  mh_archive_leves(dossier_leves(), nullptr, &lv, &nl) == 0;
	for (size_t i = 0; ok && i < n; i++) {
		uint64_t o = prendre_leves(lv, nl, p[i].mp);
		total += p[i].octets + o;
		leves += o;
		if (!premier || strcmp(p[i].jours[0].jour, premier) < 0)
			premier = p[i].jours[0].jour;
		ok = json_array_append_new(l, place(p[i].mp, &p[i], o)) == 0;
	}
	/* Bases dont il ne reste que des levés. */
	for (size_t i = 0; ok && i < nl; i++) {
		if (!lv[i].id)
			continue;
		uint64_t o = prendre_leves(lv + i, nl - i, lv[i].mp);
		total += o;
		leves += o;
		ok = json_array_append_new(l, place(lv[i].mp, nullptr, o)) == 0;
	}
	if (ok && disque) {
		mh_arch_prevision v;
		mh_archive_prevoir(p, n, bases, jours, (uint64_t)json_integer_value(json_object_get(disque, "free_bytes")),
				   (uint64_t)json_integer_value(json_object_get(disque, "reserve_bytes")), &v);
		(void)json_object_set_new(disque, "per_day_bytes", json_integer((json_int_t)v.par_jour));
		(void)json_object_set_new(disque, "per_day_estimated", json_boolean(v.estime));
		(void)json_object_set_new(disque, "days_left", v.jours < 0 ? json_null() : json_integer(v.jours));
	}
	if (ok)
		doc = json_pack("{s:I, s:I, s:o, s:O}", "bytes", (json_int_t)total, "survey_bytes", (json_int_t)leves,
				"first_day", premier ? jour(premier) : json_null(), "bases", l);
	json_decref(l);
	free(lv);
	mh_archive_places_free(p, n);
	return doc;
}

/* Levés en cours, de `mp` seule s'il est donné : [{id, mountpoint}] ; nullptr et l'erreur écrite. */
#define LEVE_EN_COURS "('recording', 'waiting_products', 'computing')"
static json_t *leves_en_cours(mh_ctx *c, mh_db *db, const char *mp)
{
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	return mh_json_cell(c, mh_qt(db,
				     "SELECT COALESCE(json_agg(json_build_object('id', id, 'mountpoint', mountpoint) ORDER BY id),"
				     " '[]'::json) FROM abs_surveys WHERE status IN " LEVE_EN_COURS
				     " AND ($1::text IS NULL OR mountpoint = $1)",
				     1, v, nullptr, t));
}

/* Ce que mh-qc n'écrit plus (MH_ARCHIVE_CLE_ETAT) ; nullptr : rien, ou illisible. */
static json_t *etat_ecriture(mh_db *db)
{
	const char *v[1] = {MH_ARCHIVE_CLE_ETAT};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	json_t *e = mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)
			    ? json_loads(PQgetvalue(r, 0, 0), JSON_REJECT_DUPLICATES, nullptr)
			    : nullptr;
	PQclear(r);
	return e;
}

/* Le disque de `chemin` est sous la réserve : vu ici même, donc aussi quand la base de données, sur ce
 * disque plein, ne reçoit plus l'état de mh-qc. *disque : {free_bytes, total_bytes, reserve_bytes}
 * et, dans le réglage, per_day_bytes, per_day_estimated (rien de mesuré), days_left (avant l'arrêt ; null : la
 * durée réglée tient). */
static bool sous_reserve(const char *chemin, json_t **disque)
{
	mh_place p;
	if (mh_place_chemin(chemin, &p) != 0) {
		*disque = json_null();
		return false;
	}
	*disque = json_pack("{s:I, s:I, s:I}", "free_bytes", (json_int_t)p.libre, "total_bytes", (json_int_t)p.total,
			    "reserve_bytes", (json_int_t)mh_reserve_octets(p.total));
	return mh_reserve_suspendre(p.total, p.libre, false);
}

/* Écritures suspendues : [{reason, bases}], bases null pour toutes ; `mp` donné : pour elle seule. L'état
 * vient de mh-qc ; plein ou disque manquant, vu d'ici, vaut pour toutes. */
static json_t *suspendues(const mh_ctx *c, mh_db *db, bool plein, const char *mp)
{
	bool absent = mh_disque_absent(db, MH_DISQUE_ARCHIVE, dossier(c)) == 1;
	if (absent || plein)
		return json_pack("[{s:s, s:n}]", "reason", absent ? MH_ABSENT_CODE : MH_RESERVE_CODE, "bases");
	static const char *const cles[][2] = {
		{"sans_disque", MH_ABSENT_CODE}, {"suspendues", MH_RESERVE_CODE}, {"en_echec", "write_error"}};
	json_t *l = json_array(), *e = etat_ecriture(db), *b;
	for (size_t i = 0; l && i < sizeof cles / sizeof *cles; i++) {
		json_t *bases = json_object_get(e, cles[i][0]);
		bool elle = !mp;
		size_t k;
		json_array_foreach(bases, k, b)
			elle = elle || (json_is_string(b) && !strcmp(json_string_value(b), mp));
		if (json_is_array(bases) && json_array_size(bases) && elle)
			(void)json_array_append_new(l, json_pack("{s:s, s:O}", "reason", cles[i][1], "bases", bases));
	}
	json_decref(e);
	return l;
}

/* {enabled, days, kept_days (ménage ; 0 : aucun), origin, setting_unreadable, environment_days,
 *  proposed_days, max_days, stopped_bases, surveys_running, usage, disk, suspended} ; `usage` null : place non mesurée. nullptr :
 *  réponse d'erreur déjà écrite. */
json_t *mh_archive_reglage_doc(mh_ctx *c, mh_db *db)
{
	mh_arch_reglage r;
	if (mh_archive_reglage(db, c->app->cfg.archive_days, &r) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return nullptr;
	}
	json_t *arretees = mh_json_cell(c, mh_q(db,
						"SELECT COALESCE(json_agg(mountpoint ORDER BY mountpoint), '[]'::json) FROM bases"
						" WHERE origin = 'local' AND NOT enregistrement AND state <> 'archived'",
						0, nullptr, nullptr));
	if (!arretees)
		return nullptr;
	json_t *leves = leves_en_cours(c, db, nullptr);
	if (!leves) {
		json_decref(arretees);
		return nullptr;
	}
	json_t *disque = nullptr;
	bool plein = sous_reserve(dossier(c), &disque);
	PGresult *nb = mh_q(db, "SELECT count(*) FROM bases WHERE origin = 'local' AND enregistrement AND state NOT IN ('archived', 'quarantine')", 0,
			    nullptr, nullptr);
	size_t bases = mh_db_ok(nb) && PQntuples(nb) == 1 ? (size_t)mh_db_i64(nb, 0, 0) : 0;
	PQclear(nb);
	json_t *u = places(c, bases, r.jours, json_is_object(disque) ? disque : nullptr);
	json_t *susp = r.jours > 0 ? suspendues(c, db, plein, nullptr) : json_array();
	int64_t env = c->app->cfg.archive_days;
	json_t *doc = json_pack("{s:b, s:I, s:I, s:s, s:b, s:I, s:i, s:i, s:o, s:o, s:o, s:o, s:o}", "enabled", r.jours > 0, "days",
			      (json_int_t)r.jours, "kept_days", (json_int_t)r.garde, "origin",
			      r.reglage ? "reglage" : "environnement", "setting_unreadable", r.illisible, "environment_days",
			      (json_int_t)(env > 0 ? env : 0), "proposed_days", (int)MH_ARCHIVE_JOURS_PROPOSES, "max_days",
			      (int)MH_ARCHIVE_JOURS_MAX, "stopped_bases", arretees, "surveys_running", leves, "usage", u ? u : json_null(),
			      "disk", disque, "suspended", susp);
	if (!doc)
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	return doc;
}

static void repondre_reglage(mh_ctx *c, mh_db *db)
{
	json_t *doc = mh_archive_reglage_doc(c, db);
	if (doc)
		mh_resp_json(c, 200, doc);
}

/* Inscrit une action au journal de modération ; `raison` est lue dans l'historique de la base. */
static bool noter(mh_db *db, const mh_user *u, const char *action, const char *cible, const char *raison, const char *det)
{
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, cible, raison, det};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

/* GET /api/v1/bases-recording */
void mh_h_c_seul_archive_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	if (mh_staff(c, &u))
		repondre_reglage(c, db);
	sortie(c, db, &u);
}

/* Premier jour gardé (AAAAMMJJ) que le ménage effacerait avec cette durée. 1, 0 si aucun, -1 (mémoire). */
static int jour_perdu(const mh_ctx *c, int64_t jours, char premier[9])
{
	time_t now = time(nullptr), lim = now - (time_t)(jours * 86400);
	struct tm tm;
	char limite[16];
	if (!gmtime_r(&lim, &tm) || strftime(limite, sizeof limite, "%Y%m%d", &tm) == 0)
		return -1;
	mh_arch_place *p = nullptr;
	size_t n = 0;
	if (mh_archive_places(dossier(c), nullptr, (int64_t)now, &p, &n) != 0)
		return -1;
	int perdu = 0;
	for (size_t i = 0; i < n; i++)
		if (strcmp(p[i].jours[0].jour, perdu ? premier : limite) < 0) {
			memcpy(premier, p[i].jours[0].jour, 9);
			perdu = 1;
		}
	mh_archive_places_free(p, n);
	return perdu;
}

/* PUT /api/v1/bases-recording : {enabled, days?, erase_older?}. days (1 à 3 650) ne vaut que si enabled ; absent :
 * la durée déjà connue, sinon 7. Arrêté : la durée connue reste celle du ménage. Une durée plus courte
 * qui efface des jours déjà gardés demande erase_older: true, sinon 409 confirmation_required. */
void mh_h_c_seul_archive_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, DA, EF, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL},
			  [DA] = {.name = "days", .type = MH_T_OPT_I64},
			  [EF] = {.name = "erase_older", .type = MH_T_OPT_BOOL}};
	if (mh_body_deny(c, "BasesRecording", f, NF) != 0) {
		sortie(c, db, &u);
		return;
	}
	mh_arch_reglage r;
	if (f[EN].b && f[DA].present && (f[DA].i < 1 || f[DA].i > MH_ARCHIVE_JOURS_MAX)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "enregistrement des bases : de 1 à 3650 jours ; pour ne rien enregistrer, éteindre le réglage", 0);
		goto fin;
	}
	if (mh_archive_reglage(db, c->app->cfg.archive_days, &r) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fin;
	}
	int64_t jours = f[EN].b && f[DA].present ? f[DA].i : r.garde;
	if (f[EN].b && jours <= 0)
		jours = MH_ARCHIVE_JOURS_PROPOSES;
	if (jours > MH_ARCHIVE_JOURS_MAX)
		jours = MH_ARCHIVE_JOURS_MAX;
	char jp[9] = "";
	int perdu = jours > 0 && (r.garde <= 0 || jours < r.garde) && !(f[EF].present && f[EF].b) ? jour_perdu(c, jours, jp) : 0;
	if (perdu > 0) {
		char msg[160];
		snprintf(msg, sizeof msg,
			 "cette durée efface des mesures déjà gardées, depuis le %.4s-%.2s-%.2s : confirmer avec erase_older", jp,
			 jp + 4, jp + 6);
		mh_api_error(c, MH_E_CONFLICT, "confirmation_required", msg, 0);
		goto fin;
	}
	if (perdu < 0 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fin;
	}
	char val[64], det[192];
	snprintf(val, sizeof val, "{\"actif\": %s, \"jours\": %" PRId64 "}", f[EN].b ? "true" : "false", jours);
	snprintf(det, sizeof det, "{\"days\": %" PRId64 ", \"previous_days\": %" PRId64 ", \"previous_origin\": \"%s\"}", jours,
		 r.jours, r.reglage ? "reglage" : "environnement");
	const char *v[2] = {MH_ARCHIVE_CLE, val};
	PGresult *q = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(q);
	PQclear(q);
	/* Rallumer, c'est choisir d'écrire là où est le dossier maintenant (disque_separe.h). */
	if (ok && f[EN].b && r.jours <= 0) {
		const char *k[1] = {MH_DISQUES_CLE};
		PGresult *d = mh_q(db, "DELETE FROM settings WHERE key = $1", 1, k, nullptr);
		ok = mh_db_ok(d);
		PQclear(d);
	}
	bool change = !r.reglage || r.illisible || r.garde != jours || (r.jours > 0) != f[EN].b;
	if (ok && change)
		ok = noter(db, &u, f[EN].b ? "bases_recording_on" : "bases_recording_off", MH_ARCHIVE_CLE, "", det);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fin;
	}
	mh_info("enregistrement des bases : %s, %" PRId64 " jour(s) gardé(s) (réglage du back-office)",
		f[EN].b ? "allumé" : "arrêté", jours);
	repondre_reglage(c, db);
fin:
	mh_fields_free(f, NF);
	sortie(c, db, &u);
}

/* Travaux finis des rovers (table `ppk` ou rinex) : fichiers effacés, travaux marqués expirés comme
 * au bout de leurs 24 h. Leur nombre, ou -1. */
static int64_t expirer_travaux(mh_ctx *c, mh_db *db, bool ppk, const char *mp)
{
#define EXPIRER(TABLE)                                                                                                 \
	"UPDATE " TABLE " SET error = 'expiré : mesures effacées par l''administrateur du hub',"                       \
	" finished_at = LEAST(finished_at, now() - interval '24 hours')"                                               \
	" WHERE state IN ('done', 'partial') AND error IS NULL AND ($1::text IS NULL OR mountpoint = $1) RETURNING id"
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = ppk ? mh_qt(db, EXPIRER("ppk_jobs"), 1, v, nullptr, t) : mh_qt(db, EXPIRER("rinex_jobs"), 1, v, nullptr, t);
	int64_t n = mh_db_ok(r) ? PQntuples(r) : -1;
	for (int i = 0; i < n; i++)
		mh_travail_effacer(&c->app->cfg, PQgetvalue(r, i, 0));
	PQclear(r);
	return n;
}

/* Mesures des levés finis ; leur résultat reste, sans le calcul final s'il était attendu. 0, ou -1. */
static int effacer_leves(mh_db *db, const char *mp, uint64_t *octets)
{
	mh_arch_leve *l = nullptr;
	size_t n = 0;
	if (mh_archive_leves(dossier_leves(), mp, &l, &n) != 0)
		return -1;
	int rc = 0;
	for (size_t i = 0; i < n; i++) {
		char id[32];
		mh_i64s(l[i].id, id);
		const char *v[2] = {id, l[i].mp};
		/* Relu après la liste : un levé lancé entre-temps est vu en cours. */
		PGresult *r = mh_q(db,
				   "WITH fini AS (UPDATE abs_surveys SET next_try_at = NULL, detail = 'mesures effacées : pas de calcul"
				   " avec les données finales' WHERE id = $1 AND mountpoint = $2 AND status = 'done' AND next_try_at IS NOT NULL)"
				   " SELECT EXISTS (SELECT 1 FROM abs_surveys WHERE id = $1 AND status IN " LEVE_EN_COURS ")",
				   2, v, nullptr);
		bool ok = mh_db_ok(r), en_cours = ok && mh_db_bool(r, 0, 0);
		PQclear(r);
		if (en_cours)
			continue;
		if (ok && mh_archive_leve_effacer(dossier_leves(), &l[i]) == 0)
			*octets += l[i].octets;
		else
			rc = -1;
	}
	free(l);
	return rc;
}

/* POST /api/v1/bases-recording/erase : {mountpoint} ou {all: true} → {erased_bytes, jobs_expired,
 * surveys_kept: [{id, mountpoint}] (levés en cours)}. Avec l'archive partent les mesures des levés
 * finis et les fichiers des travaux finis des rovers. Refusé (409) pendant qu'un calcul lit l'archive,
 * et à un compte sans double authentification quand le hub l'exige (403 mfa_enrolment_required). */
void mh_h_c_seul_archive_effacer(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	if (mh_step_up(c, db, &u) != 0) {
		sortie(c, db, &u);
		return;
	}
	enum { MP, TOUT, NF };
	mh_field f[NF] = {[MP] = {.name = "mountpoint", .type = MH_T_OPT_STR}, [TOUT] = {.name = "all", .type = MH_T_OPT_BOOL}};
	if (mh_body_deny(c, "EraseRecording", f, NF) != 0) {
		sortie(c, db, &u);
		return;
	}
	bool tout = f[TOUT].present && f[TOUT].b;
	if (tout == f[MP].present || (f[MP].present && !mh_archive_safe_mount(f[MP].s, f[MP].len))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "une base (mountpoint) ou toutes (all: true)", 0);
		goto fin;
	}
	if (!mh_archive_reserver()) {
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     "un calcul lit les enregistrements en ce moment : rien n'est effacé, réessayer dans quelques minutes", 0);
		goto fin;
	}
	uint64_t octets;
	const char *mp = tout ? nullptr : f[MP].s, *cible = tout ? MH_ARCHIVE_CLE : f[MP].s;
	/* La demande au journal, puis les travaux des rovers, puis les mesures : interrompu, il en reste une
	 * trace et aucun fichier préparé n'est remis ; refaire la demande termine. */
	int64_t rinex = -1, ppk = -1;
	if (noter(db, &u, "bases_recording_erasing", cible, "effacement des enregistrements demandé", "{}")) {
		rinex = expirer_travaux(c, db, false, mp);
		ppk = expirer_travaux(c, db, true, mp);
	}
	if (rinex < 0 || ppk < 0) {
		mh_archive_liberer();
		mh_warn("enregistrements des bases : demande d'effacement non notée ou travaux des rovers non clos, mesures gardées");
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fin;
	}
	int rc = mh_archive_effacer(dossier(c), mp, &octets);
	mh_rinex_portail_oublier();
	mh_archive_liberer();
	if (effacer_leves(db, mp, &octets) != 0)
		rc = -1;
	int64_t travaux = rinex + ppk;
	char det[96];
	snprintf(det, sizeof det, "{\"erased_bytes\": %" PRIu64 ", \"jobs_expired\": %" PRId64 "}", octets, travaux);
	bool note = noter(db, &u, "bases_recording_erased", cible, "enregistrements effacés", det);
	mh_info("enregistrements des bases effacés (%s) : %" PRIu64 " octets", tout ? "toutes" : f[MP].s, octets);
	if (rc != 0 || !note) {
		mh_warn("enregistrements des bases : effacement %s", rc != 0 ? "incomplet" : "non noté au journal des actions");
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fin;
	}
	json_t *gardes = leves_en_cours(c, db, mp);
	if (gardes)
		repondre(c, json_pack("{s:I, s:I, s:o}", "erased_bytes", (json_int_t)octets, "jobs_expired", (json_int_t)travaux,
				      "surveys_kept", gardes));
fin:
	mh_fields_free(f, NF);
	sortie(c, db, &u);
}

/* {mountpoint, enabled (interrupteur de la base), hub_enabled, kept_days, surveys_running, usage,
 *  days: [{day, bytes}], suspended (null, « disk_reserve », « disk_missing » ou « write_error ») } */
static void repondre_base(mh_ctx *c, mh_db *db, const char *mp)
{
	const char *v[1] = {mp};
	PGresult *q = mh_q(db, "SELECT enregistrement FROM bases WHERE mountpoint = $1 AND origin = 'local'", 1, v, nullptr);
	mh_arch_reglage r;
	json_t *leves;
	if (!mh_db_ok(q)) {
		mh_db_error(c, q);
	} else if (PQntuples(q) != 1) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else if (mh_archive_reglage(db, c->app->cfg.archive_days, &r) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else if ((leves = leves_en_cours(c, db, mp))) {
		mh_arch_place *p = nullptr;
		mh_arch_leve *lv = nullptr;
		size_t n = 0, nl = 0;
		bool lu = mh_archive_places(dossier(c), mp, (int64_t)time(nullptr), &p, &n) == 0 &&
			  mh_archive_leves(dossier_leves(), mp, &lv, &nl) == 0;
		json_t *l = json_array();
		for (size_t i = 0; n && i < p->n; i++)
			(void)json_array_append_new(l, json_pack("{s:o, s:I}", "day", jour(p->jours[i].jour), "bytes",
								 (json_int_t)p->jours[i].octets));
		char chemin[4096];
		int w = snprintf(chemin, sizeof chemin, "%s/%s", dossier(c), mp);
		json_t *disque = nullptr;
		bool plein = w > 0 && (size_t)w < sizeof chemin && sous_reserve(chemin, &disque);
		json_decref(disque);
		bool ecrite = r.jours > 0 && mh_db_bool(q, 0, 0);
		json_t *susp = ecrite ? suspendues(c, db, plein, mp) : nullptr;
		json_t *raison = json_object_get(json_array_get(susp, 0), "reason");
		repondre(c, json_pack("{s:s, s:b, s:b, s:I, s:o, s:o, s:o, s:O?}", "mountpoint", mp, "enabled", mh_db_bool(q, 0, 0),
				      "hub_enabled", r.jours > 0, "kept_days", (json_int_t)r.garde, "surveys_running", leves,
				      "usage", lu ? place(mp, n ? p : nullptr, prendre_leves(lv, nl, mp)) : json_null(), "days", l,
				      "suspended", raison));
		json_decref(susp);
		free(lv);
		mh_archive_places_free(p, n);
	}
	PQclear(q);
}

/* Nom de base du chemin, terminé par un zéro ; nullptr et l'erreur écrite sinon. */
static const char *base_du_chemin(mh_ctx *c)
{
	size_t n;
	const char *mp = mh_bases_path(c, "mp", &n);
	if (mp && !mh_archive_safe_mount(mp, n)) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return nullptr;
	}
	return mp;
}

/* GET /api/v1/bases/{mp}/recording */
void mh_h_c_seul_archive_base_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	const char *mp = base_du_chemin(c);
	if (mp && (u.role == MH_ROLE_OWNER ? mh_bases_check_owner(c, db, &u, mp, strlen(mp)) == 0 : mh_staff(c, &u)))
		repondre_base(c, db, mp);
	sortie(c, db, &u);
}

/* PUT /api/v1/bases/{mp}/recording : {enabled} */
void mh_h_c_seul_archive_base_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	const char *mp = base_du_chemin(c);
	mh_field f[1] = {{.name = "enabled", .type = MH_T_BOOL}};
	if (!mp || mh_body_deny(c, "BaseRecording", f, 1) != 0) {
		sortie(c, db, &u);
		return;
	}
	const char *v[2] = {mp, f[0].b ? "true" : "false"};
	PGresult *q = nullptr;
	bool ok = mh_db_begin(db) == 0;
	if (ok) {
		q = mh_q(db,
			 "UPDATE bases SET enregistrement = $2::bool WHERE mountpoint = $1 AND origin = 'local'"
			 " AND enregistrement <> $2::bool",
			 2, v, nullptr);
		ok = mh_db_ok(q);
	}
	if (ok && !strcmp(PQcmdTuples(q), "1"))
		ok = noter(db, &u, f[0].b ? "base_recording_on" : "base_recording_off", mp,
			   f[0].b ? "enregistrement des mesures rallumé" : "enregistrement des mesures arrêté", "{}");
	PQclear(q);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else {
		repondre_base(c, db, mp);
	}
	mh_fields_free(f, 1);
	sortie(c, db, &u);
}
