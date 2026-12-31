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
#include "disque_separe.h"
#include "engine.h"
#include "json.h"
#include "leve_adoption_texte.h"
#include "leve_outils.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "repere_reference.h"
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

/* L'antenne est-elle dans la table du hub ? Même recherche que le calcul, sur les noms seuls. Table non chargée : inconnu. */
static void antenne_connue(const char *antenne, mh_leve_mesures *m)
{
	char **noms;
	size_t n;
	mh_antex_names(&noms, &n);
	ge_antex t = {.n_receivers = n, .receivers = n ? calloc(n, sizeof *t.receivers) : nullptr};
	m->antenne = antenne;
	m->antenne_dans_table = m->radome_exact = MH_LEVE_OUI;
	if (!t.receivers)
		return;
	for (size_t i = 0; i < n; i++)
		t.receivers[i].model.name = (ge_string){.s = noms[i], .len = strlen(noms[i])};
	mh_leve_antenne_mesurer(&t, antenne, m);
	free(t.receivers); /* noms empruntés */
}

/* Ce qui empêchera déjà d'adopter un levé lancé maintenant : [{"code", "verdict", "fr", "en"}], ou nullptr si la mémoire
 * manque. Les mêmes raisons et les mêmes textes que l'avis du levé calculé. Cadence : seulement si elle est nettement
 * différente de 30 et de 60 s, des mesures perdues donnant une cadence un peu trop longue. */
static json_t *avis_lancement(mh_ctx *c, mh_db *db, const char *mp, bool *echec)
{
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	json_t *l = nullptr;
	PGresult *r = mh_qt(db, SQL_LEVE_LANCEMENT, 1, v, nullptr, t);
	*echec = true;
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		goto fin;
	}
	mh_leve_mesures m = mh_leve_mesures_vides();
	bool la = PQntuples(r) > 0;
	const char *antenne = la && !PQgetisnull(r, 0, 0) ? PQgetvalue(r, 0, 0) : "";
	double s = la && !PQgetisnull(r, 0, 1) ? strtod(PQgetvalue(r, 0, 1), nullptr) : 0.0;
	bool nulle = mh_survey_is_null_antenna(antenne, strlen(antenne));
	antenne_connue(antenne, &m);
	const struct {
		mh_leve_raison raison;
		bool vue;
	} VUES[] = {{MH_LEVE_ANTENNE_ABSENTE, la && nulle},
		    {MH_LEVE_ANTENNE_INCONNUE, la && !nulle && m.antenne_dans_table == MH_LEVE_NON},
		    {MH_LEVE_SANS_RADOME, la && !nulle && m.antenne_dans_table == MH_LEVE_OUI && m.radome_exact == MH_LEVE_NON},
		    {MH_LEVE_CADENCE, (s > 36.0 && s < 56.0) || s > 66.0}};
	l = json_array();
	bool ok = l != nullptr;
	for (size_t i = 0; ok && i < sizeof VUES / sizeof *VUES; i++) {
		if (!VUES[i].vue)
			continue;
		mh_leve_decision d = {.verdict = mh_leve_raison_verdict(VUES[i].raison), .n = 1, .raisons = {VUES[i].raison}};
		mh_buf x[2];
		for (int en = 0; en < 2; en++) {
			mh_buf_init(&x[en], 0);
			mh_leve_texte(&m, &d, en, &x[en]);
		}
		ok = !mh_buf_failed(&x[0]) && !mh_buf_failed(&x[1]) &&
		     json_array_append_new(l, json_pack("{s:s, s:s, s:s, s:s}", "code", mh_leve_raison_code(VUES[i].raison), "verdict",
							mh_leve_verdict_code(d.verdict), "fr", x[0].data, "en", x[1].data)) == 0;
		mh_buf_free(&x[0]);
		mh_buf_free(&x[1]);
	}
	if (!ok) {
		json_decref(l);
		l = nullptr;
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	}
	*echec = !ok;
fin:
	PQclear(r);
	return l;
}

/* POST /api/v1/bases/{mp}/surveys : « warnings », s'il y en a, dit ce qui empêchera d'adopter ce levé. */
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
	const char *sd = getenv("SURVEY_DIR"); /* même règle que mh_survey_dir (survey.c) */
	if (!sd)
		sd = "/var/lib/hub/surveys";
	if (mh_disque_absent(db, MH_DISQUE_LEVES, sd) == 1) {
		mh_api_error(c, MH_E_SANS_DISQUE, nullptr, nullptr, 0);
		goto fields;
	}
	if (!mh_reserve_permet(sd, 0)) {
		mh_api_error(c, MH_E_DISQUE, nullptr, nullptr, 0);
		goto fields;
	}
	if (mh_buf_failed(&ant) || mh_nul_500(c, u.name, u.name_len)) {
		if (mh_buf_failed(&ant))
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	bool echec;
	json_t *avis = avis_lancement(c, db, mp, &echec);
	if (echec)
		goto fields;
	char secs[40];
	mh_f64s(hours * 3600.0, secs);
	const char *v5[5] = {mp, u.name, secs, has_ant ? (ant.data ? ant.data : "") : nullptr, has_arp ? arp : nullptr};
	static const unsigned t5[5] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_TEXT, MH_OID_FLOAT8};
	r = mh_qt(db, SQL_SURVEY_INSERT, 5, v5, nullptr, t5);
	if (!mh_db_ok(r)) {
		json_decref(avis);
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	json_t *o = json_pack("{s:I}", "id", (json_int_t)mh_db_i64(r, 0, 0));
	if (json_array_size(avis))
		json_object_set(o, "warnings", avis);
	json_decref(avis);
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

/* Position (trois nombres) dans une ligne ; faux si elle manque, ou n'est pas sur la Terre (1005 vide d'un récepteur qui
 * démarre). */
static bool sur_terre(const PGresult *r, int i, int col, double p[3])
{
	for (int k = 0; k < 3; k++) {
		if (PQgetisnull(r, i, col + k))
			return false;
		p[k] = strtod(PQgetvalue(r, i, col + k), nullptr);
	}
	double d = hypot(hypot(p[0], p[1]), p[2]);
	return d > 6.3e6 && d < 6.4e6;
}

/* result[repère][point] : tableau d'au moins trois nombres. */
static bool point_du_leve(const json_t *res, const char *frame, const char *point, double p[3])
{
	const json_t *a = json_is_object(res) ? json_object_get(res, !strcmp(frame, "ETRF2000") ? "etrf2000" : "itrf2020") : nullptr;
	a = json_is_object(a) ? json_object_get(a, point) : nullptr;
	return json_is_array(a) && json_array_size(a) >= 3 && as_f64(json_array_get(a, 0), &p[0]) && as_f64(json_array_get(a, 1), &p[1]) &&
	       as_f64(json_array_get(a, 2), &p[2]);
}

/* LE jugement d'un levé, le même pour la liste et pour l'adoption : le résultat enregistré, et la base d'aujourd'hui (ligne
 * `i` de SQL_LEVE_BASE, qui doit vivre aussi longtemps que *q). `point` : l1_pc, arp ou marker. */
static mh_leve_decision juger_leve(const json_t *res, const PGresult *r, int i, const char *point, mh_leve_mesures *q)
{
	*q = mh_leve_lire(res);
	mh_leve_base *b = &q->base;
	b->connue = true;
	b->archivee = mh_db_bool(r, i, 2);
	b->antenne_autre = mh_db_bool(r, i, 3);
	b->repere = !strcmp(point, "marker");
	bool h1 = !PQgetisnull(r, i, 4), h2 = !PQgetisnull(r, i, 5);
	if (h1)
		b->hauteur_leve_m = strtod(PQgetvalue(r, i, 4), nullptr);
	if (h2)
		b->hauteur_base_m = strtod(PQgetvalue(r, i, 5), nullptr);
	b->hauteur_changee = h1 != h2 || (h1 && fabs(b->hauteur_leve_m - b->hauteur_base_m) > 0.0);
	if (!PQgetisnull(r, i, 6)) {
		b->deplacee_le = PQgetvalue(r, i, 6);
		b->remplacee = !strcmp(PQgetvalue(r, i, 7), "antenna_replaced");
	}
	double leve[3], p[3];
	if (point_du_leve(res, mh_ppp_frame_of(PQgetisnull(r, i, 1) ? nullptr : PQgetvalue(r, i, 1)), "arp", leve)) {
		if (sur_terre(r, i, 8, p))
			b->reference_m = hypot(hypot(p[0] - leve[0], p[1] - leve[1]), p[2] - leve[2]);
		if (sur_terre(r, i, 11, p))
			b->annoncee_m = hypot(hypot(p[0] - leve[0], p[1] - leve[1]), p[2] - leve[2]);
	}
	return mh_leve_controler(q);
}

/* Avis d'un levé pour un point, avec ce qu'il faut faire après un refus. */
static json_t *avis_du_point(const json_t *res, const PGresult *r, int i, const char *point)
{
	mh_leve_mesures q;
	mh_leve_decision d = juger_leve(res, r, i, point, &q);
	json_t *a = mh_leve_avis(&q, &d);
	if (a && d.verdict == MH_LEVE_REFUSE &&
	    (json_object_set_new(a, "advice_fr", json_string(mh_leve_conseil(&d, false))) != 0 ||
	     json_object_set_new(a, "advice_en", json_string(mh_leve_conseil(&d, true))) != 0)) {
		json_decref(a);
		return nullptr;
	}
	return a;
}

/* Avis d'adoption de chaque levé calculé, par numéro (propre au hub C, docs/hub-c/adoption-leve.md) : celui de l'ARP, et
 * dans « points » celui des points calculés jugés autrement. nullptr si la mémoire manque. */
static json_t *avis_des_leves(const json_t *leves, const PGresult *r)
{
	static const char *const POINTS[] = {"l1_pc", "arp", "marker"};
	json_t *tous = json_object();
	size_t i;
	const json_t *l;
	json_array_foreach(leves, i, l)
	{
		const char *st = json_string_value(json_object_get(l, "status"));
		const json_t *res = json_object_get(l, "result");
		if (!st || strcmp(st, "done") != 0 || !json_is_object(res))
			continue;
		/* Levé calculé entre les deux lectures : son avis viendra à la lecture suivante, et l'adoption le juge. */
		int k = 0;
		while (k < PQntuples(r) && mh_db_i64(r, k, 0) != json_integer_value(json_object_get(l, "id")))
			k++;
		if (k == PQntuples(r))
			continue;
		char id[32];
		mh_i64s(json_integer_value(json_object_get(l, "id")), id);
		json_t *avis = avis_du_point(res, r, k, "arp"), *points = json_object();
		bool ok = avis && points;
		const char *frame = mh_ppp_frame_of(PQgetisnull(r, k, 1) ? nullptr : PQgetvalue(r, k, 1));
		for (size_t p = 0; ok && p < sizeof POINTS / sizeof *POINTS; p++) {
			double x[3];
			if (!point_du_leve(res, frame, POINTS[p], x))
				continue;
			json_t *autre = avis_du_point(res, r, k, POINTS[p]);
			ok = autre && (json_equal(autre, avis) || json_object_set(points, POINTS[p], autre) == 0);
			json_decref(autre);
		}
		ok = ok && (!json_object_size(points) || json_object_set(avis, "points", points) == 0) && json_object_set(tous, id, avis) == 0;
		json_decref(points);
		json_decref(avis);
		if (!ok) {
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
	const char *vb[2] = {mp, nullptr};
	static const unsigned tb[2] = {MH_OID_TEXT, MH_OID_INT8};
	r = mh_qt(db, SQL_LEVE_BASE, 2, vb, nullptr, tb);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	json_t *avis = avis_des_leves(v, r);
	PQclear(r);
	if (!avis) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	bool echec;
	json_t *lancement = avis_lancement(c, db, mp, &echec);
	if (echec) {
		json_decref(avis);
		goto done;
	}
	json_t *o = json_pack("{s:o,s:s,s:o}", "surveys", v, "frame", fr, "adoption_checks", avis);
	v = nullptr;
	if (json_array_size(lancement))
		json_object_set(o, "launch_checks", lancement);
	json_decref(lancement);
	mh_resp_json(c, 200, o);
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
static void refuser_leve(mh_ctx *c, int64_t id, const char *mp, int64_t compte, bool change, bool repere, const mh_leve_mesures *q,
			 const mh_leve_decision *d)
{
	bool refus = d->verdict == MH_LEVE_REFUSE;
	const char *code = refus ? "survey_unreliable" : change ? "survey_changed" : "survey_confirm_required";
	mh_buf t[2]; /* français, anglais */
	for (int en = 0; en < 2; en++) {
		static const char *const QUOI[2][2] = {{"ce levé", "le repère de la base"}, {"this survey", "the frame of the base"}};
		mh_buf_init(&t[en], 0);
		if (refus)
			mh_buf_puts(&t[en], en ? "this survey cannot become the position of the base: "
					       : "ce levé ne peut pas devenir la position de la base : ");
		else if (change)
			mh_buf_putf(&t[en], en ? "%s has changed since it was displayed%s" : "%s a changé depuis son affichage%s", QUOI[en][repere],
				    !d->n ? "" : en ? ", and the survey must be confirmed: " : ", et le levé doit être confirmé : ");
		else
			mh_buf_puts(&t[en], en ? "this survey must be confirmed before it becomes the position of the base: "
					       : "ce levé doit être confirmé avant de devenir la position de la base : ");
		mh_leve_texte(q, d, en, &t[en]);
		mh_buf_putf(&t[en], ". %s", refus    ? mh_leve_conseil(d, en)
				    : change ? en ? "Read its position and its warnings again on the page of the base before adopting it"
						  : "Relire sa position et ses avertissements dans la page de la base avant de l'adopter"
				    : en     ? "To adopt it anyway, reload the page of the base and confirm (API: \"confirm\": true)"
					     : "Pour l'adopter quand même, recharger la page de la base et confirmer (API : « confirm »: true)");
	}
	json_t *codes = json_array();
	for (size_t i = 0; codes && i < d->n; i++)
		json_array_append_new(codes, json_string(mh_leve_raison_code(d->raisons[i])));
	json_t *plus = nullptr;
	if (mh_buf_failed(&t[0]) || mh_buf_failed(&t[1]) || !codes ||
	    !(plus = json_pack("{s:O, s:s}", "reasons", codes, "error_en", t[1].data))) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	} else {
		mh_warn("adoption du levé %" PRId64 " sur %s par le compte %" PRId64 " non faite (409 %s) : %s", id, mp, compte,
			code, t[0].data);
		mh_station_error_details(c, 409, code, t[0].data, -1, plus);
	}
	json_decref(codes);
	mh_buf_free(&t[0]);
	mh_buf_free(&t[1]);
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
	enum { POINT, CONFIRM, VU_CALCUL, VU_RAISONS, VU_REPERE, NF };
	mh_field f[NF] = {[POINT] = {.name = "point", .type = MH_T_STR},
			  [CONFIRM] = {.name = "confirm", .type = MH_T_OPT_BOOL, .c_seul = true},
			  [VU_CALCUL] = {.name = "expected_computed_at", .type = MH_T_OPT_UTC, .c_seul = true},
			  [VU_RAISONS] = {.name = "expected_reasons", .type = MH_T_OPT_STRVEC, .c_seul = true},
			  [VU_REPERE] = {.name = "expected_frame", .type = MH_T_OPT_STR, .c_seul = true}};
	PGresult *etat = nullptr; /* SQL_LEVE_BASE : le jugement y emprunte ses textes */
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
	const char *vm[2] = {mp, ids};
	static const unsigned tm[2] = {MH_OID_TEXT, MH_OID_INT8};
	etat = mh_qt(db, SQL_LEVE_BASE, 2, vm, nullptr, tm);
	if (!mh_db_ok(etat) || PQntuples(etat) == 0) {
		if (mh_db_ok(etat))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0); /* RowNotFound */
		else
			mh_db_error(c, etat);
		goto fields;
	}
	const char *frame = mh_ppp_frame_of(PQgetisnull(etat, 0, 1) ? nullptr : PQgetvalue(etat, 0, 1));
	const char *point = l1 ? "l1_pc" : arp ? "arp" : "marker";
	double p[3];
	if (!point_du_leve(res, frame, point, p)) {
		mh_buf_putf(&m, "point %s non calculé (antenne ou hauteur d'ARP inconnue)", point);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
		goto fields;
	}
	/* Propre au hub C : un levé douteux ne devient pas la référence sans accord, ou pas du tout. L'accord vaut
	 * pour le résultat, les raisons et le repère qui ont été montrés, pas pour un calcul refait entre-temps. */
	mh_leve_mesures q;
	mh_leve_decision avis = juger_leve(res, etat, 0, point, &q);
	bool repere = f[VU_REPERE].present && (f[VU_REPERE].len != strlen(frame) || memcmp(f[VU_REPERE].s, frame, f[VU_REPERE].len) != 0);
	repere = repere && !change;
	change = change || repere || (f[VU_RAISONS].present && !memes_raisons(&f[VU_RAISONS], &avis));
	if (avis.verdict == MH_LEVE_REFUSE || change ||
	    (avis.verdict == MH_LEVE_A_CONFIRMER && !(f[CONFIRM].present && f[CONFIRM].b))) {
		refuser_leve(c, id, mp, u.id, change, repere, &q, &avis);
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
	/* Propre au hub C : date des coordonnées du levé, écrite après elles (repere_reference.h). */
	r = mh_qt(db, SQL_REPERE_DATER_LEVE, 2, vm, nullptr, tm);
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
	PQclear(etat);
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
