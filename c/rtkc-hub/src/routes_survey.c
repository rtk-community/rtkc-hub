/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Levé absolu des bases (api/survey.rs) : création, suivi, annulation, adoption du résultat ;
 * noms d'antennes connus des fichiers ANTEX du hub. L'enregistrement et le calcul (survey::run)
 * sont faits par le service gnss-ppp ; les routes lisent et règlent la table abs_surveys.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_journal.h"
#include "castercfg.h"
#include "engine.h"
#include "json.h"
#include "leve_adoption_texte.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes_bases.h"
#include "sql_point_reference.h"
#include "sql_rust.h"
#include "station.h"
#include "text.h"

#include "mh_common.h"

/* Longueur du caractère UTF-8 en s[i] (texte valide) et son point de code. */
static size_t utf8_at(const char *s, size_t n, size_t i, uint32_t *cp)
{
	unsigned char ch = (unsigned char)s[i];
	size_t k = ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
	if (i + k > n)
		k = n - i;
	uint32_t v = k == 1 ? ch : k == 2 ? (ch & 0x1fu) : k == 3 ? (ch & 0x0fu) : (ch & 0x07u);
	for (size_t j = 1; j < k; j++)
		v = (v << 6) | ((unsigned char)s[i + j] & 0x3fu);
	*cp = v;
	return k;
}

/* split_whitespace().collect::<Vec<_>>().join(" ") */
static void join_words(const char *s, size_t n, mh_buf *out)
{
	bool word = false, any = false;
	for (size_t i = 0; i < n;) {
		uint32_t cp;
		size_t k = utf8_at(s, n, i, &cp);
		if (mh_uni_space(cp)) {
			word = false;
		} else {
			if (!word && any)
				mh_buf_putc(out, ' ');
			mh_buf_put(out, s + i, k);
			word = any = true;
		}
		i += k;
	}
}

/* POST /api/v1/bases/{mp}/surveys */
void mh_h_survey_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "hours", .type = MH_T_OPT_F64}};
	mh_buf ant, m;
	mh_buf_init(&ant, 0);
	mh_buf_init(&m, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_body(c, "NewSurvey", f, 1) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	double hours = f[0].present ? f[0].d : 24.0;
	if (!(hours >= 0.02 && hours <= 72.0)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "durée de 1 min à 72 h", 0);
		goto fields;
	}
	if (mh_nul_500(c, mp, mpl))
		goto fields;
	const char *v1[1] = {mp};
	static const unsigned t1[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_SURVEY_BASE, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto fields;
	}
	bool has_ant = !PQgetisnull(r, 0, 0);
	if (has_ant)
		join_words(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), &ant);
	char arp[40];
	bool has_arp = !PQgetisnull(r, 0, 1);
	if (has_arp)
		mh_f64s(strtod(PQgetvalue(r, 0, 1), nullptr), arp);
	PQclear(r);
	r = mh_qt(db, SQL_SURVEY_BUSY, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	bool busy = mh_db_bool(r, 0, 0);
	PQclear(r);
	if (busy) {
		mh_buf_puts(&m, "un levé de ");
		mh_buf_put(&m, mp, mpl);
		mh_buf_puts(&m, " est déjà en cours");
		mh_api_error(c, MH_E_CONFLICT, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
		goto fields;
	}
	if (mh_buf_failed(&ant) || mh_nul_500(c, u.name, u.name_len)) {
		if (mh_buf_failed(&ant))
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	char secs[40];
	mh_f64s(hours * 3600.0, secs);
	const char *v5[5] = {mp, u.name, secs, has_ant ? (ant.data ? ant.data : "") : nullptr, has_arp ? arp : nullptr};
	static const unsigned t5[5] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_TEXT, MH_OID_FLOAT8};
	r = mh_qt(db, SQL_SURVEY_INSERT, 5, v5, nullptr, t5);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	json_t *o = json_pack("{s:I}", "id", (json_int_t)mh_db_i64(r, 0, 0));
	PQclear(r);
	mh_resp_json(c, 200, o);
fields:
	mh_fields_free(f, 1);
done:
	mh_user_free(&u);
out:
	mh_buf_free(&ant);
	mh_buf_free(&m);
	mh_db_release(c->app->db, db);
}

/* Avis d'adoption de chaque levé calculé, par numéro (propre au hub C, docs/hub-c/adoption-leve.md) :
 * la page montre la même décision que celle de mh_h_survey_adopt. */
static json_t *avis_des_leves(const json_t *leves)
{
	json_t *tous = json_object();
	size_t i;
	const json_t *l;
	json_array_foreach(leves, i, l)
	{
		const char *st = json_string_value(json_object_get(l, "status"));
		const json_t *res = json_object_get(l, "result");
		if (!st || strcmp(st, "done") != 0 || !json_is_object(res))
			continue;
		mh_leve_mesures q = mh_leve_lire(res);
		mh_leve_decision d = mh_leve_controler(&q);
		char id[32];
		mh_i64s(json_integer_value(json_object_get(l, "id")), id);
		if (json_object_set_new(tous, id, mh_leve_avis(&q, &d)) != 0) {
			json_decref(tous);
			return nullptr;
		}
	}
	return tous;
}

/* GET /api/v1/bases/{mp}/surveys */
void mh_h_survey_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	json_t *v = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp)
		goto done;
	const char *v1[1] = {mp};
	static const unsigned t1[1] = {MH_OID_TEXT};
	if (u.role == MH_ROLE_OWNER) {
		if (mh_nul_500(c, mp, mpl))
			goto done;
		PGresult *r = mh_qt(db, SQL_SURVEY_OWNER, 1, v1, nullptr, t1);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto done;
		}
		bool mine = PQntuples(r) > 0 && !PQgetisnull(r, 0, 0) && mh_db_i64(r, 0, 0) == u.id;
		PQclear(r);
		if (!mine) {
			mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
			goto done;
		}
	} else if (!mh_staff(c, &u)) {
		goto done;
	}
	if (mh_nul_500(c, mp, mpl))
		goto done;
	if (!(v = mh_json_cell(c, mh_qt(db, SQL_SURVEY_LIST, 1, v1, nullptr, t1))))
		goto done;
	PGresult *r = mh_qt(db, SQL_SURVEY_FRAME, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	const char *fr = mh_ppp_frame_of(PQntuples(r) > 0 && !PQgetisnull(r, 0, 0) ? PQgetvalue(r, 0, 0) : nullptr);
	PQclear(r);
	json_t *avis = avis_des_leves(v);
	if (!avis) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:o,s:s,s:o}", "surveys", v, "frame", fr, "adoption_checks", avis));
	v = nullptr;
done:
	mh_user_free(&u);
out:
	json_decref(v);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/surveys/{id}/cancel */
void mh_h_survey_cancel(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_buf d;
	mh_buf_init(&d, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	mh_buf_puts(&d, "annulé par ");
	mh_buf_put(&d, u.name, u.name_len);
	if (mh_buf_failed(&d) || mh_nul_500(c, d.data, d.len)) {
		if (mh_buf_failed(&d))
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	char ids[32];
	mh_i64s(id, ids);
	const char *v[2] = {ids, d.data};
	static const unsigned t[2] = {MH_OID_INT8, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_SURVEY_CANCEL, 2, v, nullptr, t);
	if (!mh_db_ok(r))
		mh_db_error(c, r);
	else if (strtol(PQcmdTuples(r), nullptr, 10) == 0)
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	else
		mh_resp_json(c, 200, json_pack("{s:b}", "cancelled", true));
	PQclear(r);
done:
	mh_user_free(&u);
out:
	mh_buf_free(&d);
	mh_db_release(c->app->db, db);
}

/* serde_json Value::as_f64 */
static bool as_f64(const json_t *v, double *out)
{
	if (json_is_real(v)) {
		*out = json_real_value(v);
		return true;
	}
	if (json_is_integer(v)) {
		*out = (double)json_integer_value(v);
		return true;
	}
	return false;
}

/* Les raisons montrées à l'opérateur (« expected_reasons ») sont-elles celles d'aujourd'hui, sans égard à l'ordre ? */
static bool memes_raisons(const mh_field *vues, const mh_leve_decision *d)
{
	bool memes = vues->nsv == d->n;
	for (size_t i = 0; memes && i < d->n; i++) {
		const char *code = mh_leve_raison_code(d->raisons[i]);
		memes = false;
		for (size_t j = 0; j < vues->nsv && !memes; j++)
			memes = vues->svl[j] == strlen(code) && !memcmp(vues->sv[j], code, vues->svl[j]);
	}
	return memes;
}

/* 409 : levé refusé, changé depuis l'affichage, ou à confirmer (« confirm »: true). Le texte suffit à un client
 * qui ne connaît pas les codes ; le même en anglais dans « error_en ». */
static void refuser_leve(mh_ctx *c, int64_t id, const char *mp, int64_t compte, bool change, const mh_leve_mesures *q,
			 const mh_leve_decision *d)
{
	bool refus = d->verdict == MH_LEVE_REFUSE;
	/* Refus pour l'antenne : un nouveau levé n'y changerait rien tant qu'elle n'est pas déclarée. */
	bool antenne = refus && (d->raisons[0] == MH_LEVE_ANTENNE_ABSENTE || d->raisons[0] == MH_LEVE_ANTENNE_INCONNUE);
	bool table = refus && d->raisons[0] == MH_LEVE_SANS_SATELLITES;
	const char *code = refus ? "survey_unreliable" : change ? "survey_changed" : "survey_confirm_required";
	mh_buf fr, en;
	mh_buf_init(&fr, 0);
	mh_buf_init(&en, 0);
	mh_buf_puts(&fr, refus ? "ce levé ne peut pas devenir la position de la base : "
			 : change
			     ? d->n ? "ce levé a changé depuis son affichage, et doit être confirmé : " : "ce levé a changé depuis son affichage"
			     : "ce levé doit être confirmé avant de devenir la position de la base : ");
	mh_leve_texte(q, d, false, &fr);
	mh_buf_puts(&fr, antenne  ? ". Déclarer l'antenne de la base, puis refaire un levé de 24 h"
			 : table  ? ". Mettre à jour la table d'antennes de l'IGS (igs20.atx), puis refaire le levé"
			 : refus  ? ". Refaire un levé, 24 h de préférence"
			 : change ? ". Relire sa position et ses avertissements dans la page de la base avant de l'adopter"
			       : ". Pour l'adopter quand même, recharger la page de la base et confirmer (API : « confirm »: true)");
	mh_buf_puts(&en, refus ? "this survey cannot become the position of the base: "
			 : change
			     ? d->n ? "this survey has changed since it was displayed, and must be confirmed: "
				    : "this survey has changed since it was displayed"
			     : "this survey must be confirmed before it becomes the position of the base: ");
	mh_leve_texte(q, d, true, &en);
	mh_buf_puts(&en, antenne  ? ". Declare the antenna of the base, then run a new 24 h survey"
			 : table  ? ". Update the IGS antenna table (igs20.atx), then run the survey again"
			 : refus  ? ". Run a new survey, preferably 24 h"
			 : change ? ". Read its position and its warnings again on the page of the base before adopting it"
			       : ". To adopt it anyway, reload the page of the base and confirm (API: \"confirm\": true)");
	json_t *codes = json_array();
	for (size_t i = 0; codes && i < d->n; i++)
		json_array_append_new(codes, json_string(mh_leve_raison_code(d->raisons[i])));
	json_t *plus = nullptr;
	if (mh_buf_failed(&fr) || mh_buf_failed(&en) || !codes ||
	    !(plus = json_pack("{s:O, s:s}", "reasons", codes, "error_en", en.data))) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	} else {
		mh_warn("adoption du levé %" PRId64 " sur %s par le compte %" PRId64 " non faite (409 %s) : %s", id, mp, compte,
			code, fr.data);
		mh_station_error_details(c, 409, code, fr.data, -1, plus);
	}
	json_decref(codes);
	mh_buf_free(&fr);
	mh_buf_free(&en);
}

/* Ligne de SQL_LEVE_LIGNE : résultat dans *res (nullptr si illisible), et si ce calcul n'est pas celui que l'opérateur a
 * vu. Faux : levé sans résultat. */
static bool leve_lu(const PGresult *r, const mh_field *vu, json_t **res, bool *change)
{
	json_decref(*res);
	*res = nullptr;
	*change = vu->present && (PQgetisnull(r, 0, 3) || mh_db_i64(r, 0, 3) != vu->i * 1000000 + vu->ns / 1000);
	if (PQgetisnull(r, 0, 1) || strcmp(PQgetvalue(r, 0, 2), "done") != 0)
		return false;
	*res = mh_json_parse_serde(PQgetvalue(r, 0, 1), (size_t)PQgetlength(r, 0, 1));
	return true;
}

/* POST /api/v1/surveys/{id}/adopt */
void mh_h_survey_adopt(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	/* « expected_* » : le levé tel qu'il a été montré. Facultatifs : un client qui ne les envoie pas adopte le
	 * levé d'aujourd'hui, avec « confirm » seul s'il le faut. */
	enum { POINT, CONFIRM, VU_CALCUL, VU_RAISONS, NF };
	mh_field f[NF] = {[POINT] = {.name = "point", .type = MH_T_STR},
			  [CONFIRM] = {.name = "confirm", .type = MH_T_OPT_BOOL, .c_seul = true},
			  [VU_CALCUL] = {.name = "expected_computed_at", .type = MH_T_OPT_UTC, .c_seul = true},
			  [VU_RAISONS] = {.name = "expected_reasons", .type = MH_T_OPT_STRVEC, .c_seul = true}};
	json_t *res = nullptr;
	char *mp = nullptr;
	bool tx = false;
	mh_buf m;
	mh_buf_init(&m, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || mh_body(c, "AdoptBody", f, NF) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto fields;
	char ids[32];
	mh_i64s(id, ids);
	const char *vi[1] = {ids};
	static const unsigned ti[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_LEVE_LIGNE, 1, vi, nullptr, ti);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	if (PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto fields;
	}
	mp = strdup(PQgetvalue(r, 0, 0));
	bool change, had = leve_lu(r, &f[VU_CALCUL], &res, &change);
	PQclear(r);
	if (!mp || (had && !res)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	if (!had) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "levé sans résultat", 0);
		goto fields;
	}
	const char *pt = f[POINT].s;
	size_t pl = f[POINT].len;
	bool l1 = pl == 5 && !memcmp(pt, "l1_pc", 5), arp = pl == 3 && !memcmp(pt, "arp", 3),
	     marker = pl == 6 && !memcmp(pt, "marker", 6);
	if (!l1 && !arp && !marker) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "point : l1_pc, arp ou marker", 0);
		goto fields;
	}
	/* Propre au hub C : base verrouillée jusqu'à l'écriture, et levé calculé avec ses réglages. */
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	tx = true;
	/* Verrou pris par une requête à part : celle du contrôle, lancée ensuite, relit la base et son antenne
	 * (base_antenna) telles que les a laissées la modification attendue. */
	const char *vv[1] = {mp};
	r = mh_q(db, "SELECT 1 FROM bases WHERE mountpoint = $1 FOR UPDATE", 1, vv, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	PQclear(r);
	/* Le levé a pu être recalculé pendant l'attente du verrou : c'est celui de maintenant qui est jugé, et il ne
	 * change plus jusqu'à l'écriture. */
	r = mh_qt(db, SQL_LEVE_LIGNE " FOR SHARE", 1, vi, nullptr, ti);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	had = leve_lu(r, &f[VU_CALCUL], &res, &change);
	PQclear(r);
	if (!had) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "levé sans résultat", 0);
		goto fields;
	}
	if (!res) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	const char *vm[3] = {mp, ids, l1 ? "apc_l1" : arp ? "arp" : "marker"};
	static const unsigned tm[3] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT};
	r = mh_qt(db, SQL_LEVE_ADOPTION, 3, vm, nullptr, tm);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0); /* RowNotFound */
		else
			mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	const char *frame = mh_ppp_frame_of(PQgetisnull(r, 0, 0) ? nullptr : PQgetvalue(r, 0, 0));
	const char *refus = mh_db_bool(r, 0, 1) ? "la hauteur d'antenne de la base a changé depuis ce levé : le repère au "
						  "sol peut être faux de la différence. Refaire un levé, ou adopter l'ARP"
			    : mh_db_bool(r, 0, 2) ? "l'antenne de la base n'est plus celle avec laquelle ce levé a été "
						    "calculé : refaire un levé"
						  : nullptr;
	PQclear(r);
	const char *key = !strcmp(frame, "ETRF2000") ? "etrf2000" : "itrf2020";
	/* result[key][point] : tableau d'au moins trois nombres */
	json_t *a = json_is_object(res) ? json_object_get(res, key) : nullptr;
	a = json_is_object(a) ? json_object_get(a, pt) : nullptr;
	double p[3];
	if (!json_is_array(a) || json_array_size(a) < 3 || !as_f64(json_array_get(a, 0), &p[0]) ||
	    !as_f64(json_array_get(a, 1), &p[1]) || !as_f64(json_array_get(a, 2), &p[2])) {
		mh_buf_puts(&m, "point ");
		mh_buf_put(&m, pt, pl);
		mh_buf_puts(&m, " non calculé (antenne ou hauteur d'ARP inconnue)");
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
		goto fields;
	}
	if (refus) {
		mh_warn("adoption du levé %" PRId64 " sur %s par le compte %" PRId64 " refusée (409) : %s", id, mp, u.id, refus);
		mh_api_error(c, MH_E_CONFLICT, nullptr, refus, 0);
		goto fields;
	}
	/* Propre au hub C : un levé douteux ne devient pas la référence sans accord, ou pas du tout. L'accord vaut
	 * pour le résultat et les raisons qui ont été montrés, pas pour un calcul refait entre-temps. */
	mh_leve_mesures q = mh_leve_lire(res);
	mh_leve_decision avis = mh_leve_controler(&q);
	change = change || (f[VU_RAISONS].present && !memes_raisons(&f[VU_RAISONS], &avis));
	if (avis.verdict == MH_LEVE_REFUSE || change ||
	    (avis.verdict == MH_LEVE_A_CONFIRMER && !(f[CONFIRM].present && f[CONFIRM].b))) {
		refuser_leve(c, id, mp, u.id, change, &q, &avis);
		goto fields;
	}
	char sx[40], sy[40], sz[40];
	mh_f64s(p[0], sx);
	mh_f64s(p[1], sy);
	mh_f64s(p[2], sz);
	mh_buf_putf(&m, "levé absolu %" PRId64, id);
	if (mh_buf_failed(&m)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	const char *v6[6] = {mp, sx, sy, sz, m.data, l1 ? "apc_l1" : arp ? "arp" : "marker"};
	static const unsigned t6[6] = {MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_TEXT, MH_OID_TEXT};
	r = mh_qt(db, SQL_SURVEY_ADOPT, 6, v6, nullptr, t6);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	PQclear(r);
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	tx = false;
	char err[256];
	(void)!mh_caster_sync(db, &c->app->cfg, err, sizeof err);
	mh_resp_json(c, 200,
		     json_pack("{s:b,s:s,s:s,s:s%}", "adopted", true, "mountpoint", mp, "frame", frame, "point", pt, pl));
	/* Journal des bases (propre au hub C, désactivé par défaut) : auteur de la validation, et accord
	 * donné à un levé à confirmer. */
	json_t *note = json_pack("{s:I,s:s%,s:s}", "survey_id", (json_int_t)id, "point", pt, pl, "frame", frame);
	if (avis.verdict == MH_LEVE_A_CONFIRMER) {
		mh_buf_reset(&m);
		mh_leve_texte(&q, &avis, false, &m);
		mh_info("levé %" PRId64 " adopté sur %s après confirmation par le compte %" PRId64 " : %s", id, mp, u.id,
			mh_buf_failed(&m) ? "" : m.data);
		json_object_set_new(note, "confirmed", json_string(mh_buf_failed(&m) ? "" : m.data));
	}
	mh_base_journal_noter(db, mp, strlen(mp), "reference_adopted", u.id, "position de référence validée", note);
fields:
	if (tx)
		mh_db_rollback(db);
	mh_fields_free(f, NF);
done:
	mh_user_free(&u);
out:
	json_decref(res);
	free(mp);
	mh_buf_free(&m);
	mh_db_release(c->app->db, db);
}

/* « to_ascii_uppercase().replace(['-', ' '], "") » */
static void squash(const char *s, size_t n, mh_buf *out)
{
	for (size_t i = 0; i < n; i++) {
		char ch = s[i];
		if (ch == '-' || ch == ' ')
			continue;
		mh_buf_putc(out, (char)(ch >= 'a' && ch <= 'z' ? ch - 32 : ch));
	}
}

static bool has_sub(const char *h, size_t hn, const char *nd, size_t nn)
{
	for (size_t i = 0; i + nn <= hn; i++)
		if (!memcmp(h + i, nd, nn))
			return true;
	return false;
}

/* GET /api/v1/antex/antennas?q= */
void mh_h_survey_antennas(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[1] = {{.name = "q", .type = MH_Q_STR}};
	int auth = mh_auth_user(c, db, &u);
	mh_db_release(c->app->db, db);
	if (auth != 0)
		return;
	mh_buf needle, cand;
	mh_buf_init(&needle, 0);
	mh_buf_init(&cand, 0);
	if (mh_query(c, q, 1) != 0 || !mh_staff(c, &u))
		goto done;
	char **names;
	size_t n;
	mh_antex_names(&names, &n);
	if (q[0].present)
		squash(q[0].s, q[0].len, &needle);
	json_t *hits = json_array();
	for (size_t i = 0; hits && i < n && json_array_size(hits) < 50; i++) {
		bool hit = needle.len == 0;
		if (!hit) {
			cand.len = 0;
			squash(names[i], strlen(names[i]), &cand);
			hit = !mh_buf_failed(&cand) && cand.len >= needle.len &&
			      has_sub(cand.data, cand.len, needle.data, needle.len);
		}
		if (hit)
			json_array_append_new(hits, json_string(names[i]));
	}
	if (!hits || mh_buf_failed(&needle) || mh_buf_failed(&cand)) {
		json_decref(hits);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_resp_json(c, 200, json_pack("{s:I,s:o}", "loaded", (json_int_t)n, "antennas", hits));
done:
	mh_qfields_free(q, 1);
	mh_user_free(&u);
	mh_buf_free(&needle);
	mh_buf_free(&cand);
}
