/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Adoption PPP d'une position de référence (docs/hub-c/adoption-ppp.md ; critères gelés :
 * docs/hub-c/adoption-ppp-criteres.md).
 *
 *   POST /api/v1/ppp/bases/{mp}/adopt?min_n=&expected_generation=   opérateur
 *        en-tête facultatif Idempotency-Key (1 à 128 caractères ASCII visibles)
 *   GET  /api/v1/ppp/bases/{mp}/adoption        personnel : 20 dernières adoptions de la base
 *   GET  /api/v1/ppp/adoption/settings          personnel : minimum de solutions du serveur
 *   PUT  /api/v1/ppp/adoption/settings          administrateur : {min_n: 1 à 100 000}
 *
 * ÉCART VOULU avec le hub Rust (api/engine.rs ppp_adopt, ppp.rs adopt_reference), qui répond
 * « adopted » même quand l'historique n'est pas écrit et ignore l'échec du caster :
 *   - référence, historique et fiche d'adoption sont écrits dans UNE transaction, la ligne de la
 *     base verrouillée (attente bornée à 2 s : sinon 409) ;
 *   - la réponse dit l'état honnête : « diffusion_en_attente » (ou « aucun_relais ») ; l'état
 *     « diffusee_verifiee » n'est posé que par mh-poller après lecture du flux de chaque relais
 *     (adoption_diffusion.c) ;
 *   - même clé Idempotency-Key rejouée : même adoption, rien de plus écrit ; sans clé, une valeur
 *     déjà en vigueur ne rouvre pas de génération ;
 *   - expected_generation différente de la génération en vigueur : 409 ;
 *   - minimum de solutions tenu par le serveur (réglage « ppp:adoption_min_n », 720 par défaut) :
 *     le min_n du client (60 s'il manque, comme le Rust) ne peut que le relever ;
 *   - la dernière solution doit être fixe, en marche et avoir moins de 10 minutes ; si le client donne
 *     la moyenne qu'il a montrée (expected_x, expected_y, expected_z), elle doit être à moins de
 *     MH_ADOPTION_ECART_VU_M de celle qui serait écrite. Sinon : 409 ;
 *   - une moyenne qui n'est pas au même point que la référence (repère au sol d'un côté, antenne de
 *     l'autre) est refusée (409) : elle serait enregistrée sous un point qui n'est pas le sien
 *     (point_reference.h) ;
 *   - une moyenne calculée avec un autre repère, un autre point, une autre hauteur ou une autre antenne
 *     que ceux de la base est refusée (409), même quand le service PPP est arrêté : ses réglages sont
 *     notés avec elle (table base_ppp_mean_settings, migration 0191) ;
 *   - la mise à jour de la sourcetable (castercfg::sync, gardée comme le Rust) n'est pas une
 *     diffusion de la référence : son échec est journalisé et rendu dans « sourcetable ».
 * Les réponses d'erreur gardent les statuts et les messages du Rust.
 */
#include <inttypes.h>
#include <math.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_journal.h"
#include "castercfg.h"
#include "comptes.h"
#include "db.h"
#include "engine.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "point_reference.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_adoption.h"
#include "sql_rust.h"

#include "mh_common.h"

static double dval(const PGresult *r, int row, int col)
{
	return strtod(PQgetvalue(r, row, col), nullptr);
}

/* Minimum du serveur : 0 et *n (réglage, sinon 720), ou -1 si la base ne répond pas. */
static int min_serveur(mh_db *db, int64_t *n)
{
	*n = MH_ADOPTION_MIN_N_DEFAUT;
	PGresult *r = mh_q(db, SQL_ADOPTION_REGLAGE_LIRE, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
		int64_t v = mh_db_i64(r, 0, 0);
		if (v >= MH_ADOPTION_MIN_N_MIN && v <= MH_ADOPTION_MIN_N_MAX)
			*n = v;
	}
	PQclear(r);
	return 0;
}

/* Clé Idempotency-Key valide (1 à 128 octets ASCII visibles) dans out[129] : vrai ; absente :
 * faux et *mauvaise faux ; présente mais invalide : faux et *mauvaise vrai. */
static bool cle_demande(mh_ctx *c, char out[129], bool *mauvaise)
{
	*mauvaise = false;
	const mh_slice *k = mh_header_str(c, "idempotency-key");
	if (!k)
		return false;
	if (k->n < 1 || k->n > 128) {
		*mauvaise = true;
		return false;
	}
	for (size_t i = 0; i < k->n; i++)
		if (k->p[i] <= 0x20 || k->p[i] >= 0x7f) {
			*mauvaise = true;
			return false;
		}
	memcpy(out, k->p, k->n);
	out[k->n] = 0;
	return true;
}

/* Clé tirée par le hub pour une demande sans Idempotency-Key. */
static int cle_tiree(char out[129])
{
	unsigned char b[12];
	if (RAND_bytes(b, sizeof b) != 1)
		return -1;
	int o = snprintf(out, 129, "hub-");
	for (size_t i = 0; i < sizeof b; i++)
		o += snprintf(out + o, (size_t)(129 - o), "%02x", b[i]);
	return 0;
}

/* Fiche d'adoption en JSON (nullptr si illisible). */
static json_t *fiche(mh_db *db, const char *id)
{
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_INT8};
	PGresult *r = mh_qt(db, SQL_ADOPTION_PAR_ID, 1, v, nullptr, t);
	json_t *j = nullptr;
	if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
		const char *s = PQgetvalue(r, 0, 0);
		j = json_loads(s, JSON_DECODE_ANY, nullptr);
	}
	PQclear(r);
	return j;
}

/* Réponse 200 : champs du Rust (adopted, ecef, n) puis la fiche et les indications du passage. */
static void repondre(mh_ctx *c, json_t *f, bool rejeu, bool deja, json_t *sourcetable)
{
	json_t *e = f ? json_object_get(f, "ecef") : nullptr;
	json_t *n = f ? json_object_get(f, "n") : nullptr;
	json_t *etat = f ? json_object_get(f, "etat") : nullptr;
	const char *et = json_is_string(etat) ? json_string_value(etat) : "";
	const char *texte = !strcmp(et, "diffusee_verifiee")	  ? "diffusée et vérifiée"
			    : !strcmp(et, "aucun_relais")	  ? "enregistrée ; aucun relais ne diffuse cette référence"
			    : !strcmp(et, "remplacee")		  ? "enregistrée, puis remplacée"
			    : !strcmp(et, "diffusion_en_attente") ? "enregistrée, diffusion en attente"
								  : "état illisible";
	json_t *doc = json_pack("{s:b, s:O?, s:O?, s:o?, s:s, s:b, s:b, s:o}", "adopted", true, "ecef", e, "n", n,
				"adoption", f, "etat_texte", texte, "rejeu", rejeu, "deja_en_vigueur", deja, "sourcetable",
				sourcetable ? sourcetable : json_null());
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* Erreur de la base pendant la transaction : annulée, journalisée, 500. */
static void echec(mh_ctx *c, mh_db *db, const char *mp, const char *etape, PGresult *r)
{
	mh_warn("adoption PPP de %s : %s refusée par la base (%s) : rien n'est changé", mp, etape,
		r ? PQresultErrorMessage(r) : "base injoignable");
	mh_db_rollback(db);
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

static void pas_assez(mh_ctx *c, const char *mp, size_t mpl, int64_t min_n)
{
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_putf(&m, "pas assez de solutions fixées moyennées (minimum %" PRId64 ") pour ", min_n);
	mh_buf_put(&m, mp, mpl);
	mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_buf_failed(&m) ? "" : m.data, 0);
	mh_buf_free(&m);
}

/* POST /api/v1/ppp/bases/{mp}/adopt */
void mh_h_engine_ppp_adopt(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[] = {{.name = "min_n", .type = MH_Q_I64},
			 {.name = "expected_generation", .type = MH_Q_I64},
			 {.name = "expected_x", .type = MH_Q_F64},
			 {.name = "expected_y", .type = MH_Q_F64},
			 {.name = "expected_z", .type = MH_Q_F64}};
	const size_t nq = sizeof q / sizeof q[0];
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_query(c, q, nq) != 0)
		goto done;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	if (q[2].present != q[3].present || q[2].present != q[4].present) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "les trois coordonnées de la moyenne sont requises", 0);
		goto done;
	}
	int64_t min_client = q[0].present ? q[0].i : 60;
	if (min_client < 1)
		min_client = 1;
	if (mh_nul_500(c, mp, mpl))
		goto done;
	char cle[129];
	bool mauvaise;
	bool avec_cle = cle_demande(c, cle, &mauvaise);
	if (mauvaise) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "en-tête Idempotency-Key : 1 à 128 caractères ASCII visibles", 0);
		goto done;
	}
	if (!avec_cle && cle_tiree(cle) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	int64_t min_srv;
	if (min_serveur(db, &min_srv) != 0) {
		mh_warn("adoption PPP de %s : réglage du minimum illisible (base)", mp);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	int64_t min_n = min_client > min_srv ? min_client : min_srv;

	if (mh_db_begin(db) != 0) {
		echec(c, db, mp, "ouverture de la transaction", nullptr);
		goto done;
	}
	PGresult *r = mh_q(db, SQL_ADOPTION_DELAI_VERROU, 0, nullptr, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (!ok) {
		echec(c, db, mp, "délai du verrou", nullptr);
		goto done;
	}
	const char *v1[1] = {mp};
	static const unsigned t1[1] = {MH_OID_TEXT};
	r = mh_qt(db, SQL_ADOPTION_BASE, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		if (!strcmp(mh_db_state(r), "55P03")) {
			PQclear(r);
			mh_db_rollback(db);
			mh_warn("adoption PPP de %s : refusée (409), une autre écriture de la référence est en cours", mp);
			mh_api_error(c, MH_E_CONFLICT, nullptr,
				     "une autre écriture de la référence de cette base est en cours : relisez puis réessayez",
				     0);
		} else {
			echec(c, db, mp, "lecture de la base", r);
			PQclear(r);
		}
		goto done;
	}
	bool base = PQntuples(r) == 1;
	bool a_ref = base && !PQgetisnull(r, 0, 0) && !PQgetisnull(r, 0, 1) && !PQgetisnull(r, 0, 2);
	double old[3] = {0};
	if (a_ref)
		for (int k = 0; k < 3; k++)
			old[k] = dval(r, 0, k);
	char old_src[64] = "", frame[64] = "", point[64] = "", annoncee[256] = "";
	bool src_null = !base || PQgetisnull(r, 0, 3), frame_null = !base || PQgetisnull(r, 0, 4),
	     point_null = !base || PQgetisnull(r, 0, 5);
	if (!src_null)
		snprintf(old_src, sizeof old_src, "%s", PQgetvalue(r, 0, 3));
	if (!frame_null)
		snprintf(frame, sizeof frame, "%s", PQgetvalue(r, 0, 4));
	if (!point_null)
		snprintf(point, sizeof point, "%s", PQgetvalue(r, 0, 5));
	if (base && !PQgetisnull(r, 0, 6))
		snprintf(annoncee, sizeof annoncee, "%s", PQgetvalue(r, 0, 6));
	PQclear(r);
	/* Génération relue par une requête à part, APRÈS le verrou : en READ COMMITTED, une requête
	 * qui a attendu le verrou garde l'instantané pris avant d'attendre pour ses sous-requêtes, et
	 * ne verrait pas la génération ouverte par l'adoption concurrente qui vient d'être validée
	 * (essai S4 de tools/essai_adoption_ppp.py). */
	int64_t gen_avant = 0;
	if (base) {
		r = mh_qt(db, SQL_ADOPTION_GENERATION, 1, v1, nullptr, t1);
		if (!mh_db_ok(r) || PQntuples(r) != 1) {
			echec(c, db, mp, "lecture de la génération", r);
			PQclear(r);
			goto done;
		}
		gen_avant = mh_db_i64(r, 0, 0);
		PQclear(r);
	}

	/* Même clé rejouée : la même adoption, rien de plus. */
	if (base && avec_cle) {
		const char *v2[2] = {mp, cle};
		r = mh_q(db, SQL_ADOPTION_PAR_CLE, 2, v2, nullptr);
		if (!mh_db_ok(r)) {
			echec(c, db, mp, "lecture des adoptions", r);
			PQclear(r);
			goto done;
		}
		if (PQntuples(r) == 1) {
			char id[32];
			snprintf(id, sizeof id, "%s", PQgetvalue(r, 0, 0));
			PQclear(r);
			mh_db_rollback(db);
			mh_info("adoption PPP de %s : demande rejouée (clé déjà vue), adoption n° %s rendue telle quelle", mp,
				id);
			repondre(c, fiche(db, id), true, false, nullptr);
			goto done;
		}
		PQclear(r);
	}

	r = mh_qt(db, SQL_ADOPTION_MOYENNE, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		echec(c, db, mp, "lecture de la moyenne PPP", r);
		PQclear(r);
		goto done;
	}
	ok = base && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) && !PQgetisnull(r, 0, 1) && !PQgetisnull(r, 0, 2) &&
	     !PQgetisnull(r, 0, 3) && mh_db_i64(r, 0, 3) >= min_n;
	double x = 0, y = 0, z = 0;
	int64_t n = 0;
	char epoque[64] = "";
	bool epoque_null = true;
	if (ok) {
		x = dval(r, 0, 0);
		y = dval(r, 0, 1);
		z = dval(r, 0, 2);
		n = mh_db_i64(r, 0, 3);
		if (!PQgetisnull(r, 0, 4)) {
			snprintf(epoque, sizeof epoque, "%s", PQgetvalue(r, 0, 4));
			epoque_null = false;
		}
	}
	char refus[700] = "";
	/* La génération protège la référence, mais le calcul peut aussi avoir changé
	 * depuis la confirmation. Comparer la moyenne montrée à celle de la ligne qui va
	 * servir à l'écriture. Les coordonnées du client ne servent jamais de référence. */
	bool valable = ok && mh_db_bool(r, 0, 8);
	bool meme_moyenne = !q[2].present || hypot(hypot(q[2].f - x, q[3].f - y), q[4].f - z) <= MH_ADOPTION_ECART_VU_M;
	bool meme_point = ok && mh_moyenne_au_point(point_null ? nullptr : point, *annoncee ? annoncee : nullptr,
						    PQgetisnull(r, 0, 5) ? nullptr : PQgetvalue(r, 0, 5), refus,
						    sizeof refus) &&
			  mh_moyenne_reglages(mh_db_bool(r, 0, 6), mh_db_bool(r, 0, 7), refus, sizeof refus);
	PQclear(r);
	if (!ok) {
		mh_db_rollback(db);
		pas_assez(c, mp, mpl, min_n);
		goto done;
	}
	if (q[1].present && q[1].i != gen_avant) {
		mh_db_rollback(db);
		mh_warn("adoption PPP de %s : refusée (409), génération de référence %" PRId64 " attendue, %" PRId64
			" en vigueur",
			mp, q[1].i, gen_avant);
		char m[200];
		snprintf(m, sizeof m,
			 "la référence de cette base a changé (génération %" PRId64 " en vigueur, %" PRId64
			 " attendue) : relisez puis réessayez",
			 gen_avant, q[1].i);
		mh_api_error(c, MH_E_CONFLICT, nullptr, m, 0);
		goto done;
	}
	if (!valable || !meme_moyenne) {
		mh_db_rollback(db);
		mh_warn("adoption PPP de %s : refusée (409), %s", mp,
			valable ? "moyenne changée depuis l'affichage" : "solution non fixe, arrêtée ou trop vieille");
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     valable ? "la moyenne PPP a changé depuis l'affichage : relisez la position"
				     : "la dernière solution PPP n'est pas fixe, est arrêtée ou a plus de 10 minutes",
			     0);
		goto done;
	}
	if (!meme_point) {
		mh_db_rollback(db);
		mh_warn("adoption PPP de %s : refusée (409), %s", mp, refus);
		mh_api_error(c, MH_E_CONFLICT, nullptr, refus, 0);
		goto done;
	}
	/* Sans clé, même valeur déjà adoptée : rien à faire (pas de nouvelle génération). */
	if (!avec_cle && a_ref && !strcmp(old_src, "ppp") && old[0] == x && old[1] == y && old[2] == z) {
		mh_db_rollback(db);
		mh_info("adoption PPP de %s : moyenne déjà en vigueur, rien de changé", mp);
		json_t *f = json_pack("{s:[f,f,f], s:I, s:s}", "ecef", x, y, z, "n", (json_int_t)n, "etat", "");
		/* Dernière fiche de la base, si elle existe, pour dire où en est la diffusion. */
		r = mh_qt(db, "SELECT max(id)::text FROM base_reference_adoptions WHERE mountpoint = $1", 1, v1, nullptr,
			  t1);
		if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
			json_t *g = fiche(db, PQgetvalue(r, 0, 0));
			if (g) {
				json_decref(f);
				f = g;
			}
		}
		PQclear(r);
		repondre(c, f, false, true, nullptr);
		goto done;
	}

	char sx[40], sy[40], sz[40];
	mh_f64s(x, sx);
	mh_f64s(y, sy);
	mh_f64s(z, sz);
	const char *v4[4] = {mp, sx, sy, sz};
	static const unsigned t4[4] = {MH_OID_TEXT, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8};
	r = mh_qt(db, SQL_ENG_PPP_ADOPT, 4, v4, nullptr, t4);
	if (!mh_db_ok(r)) {
		echec(c, db, mp, "écriture de la référence", r);
		PQclear(r);
		goto done;
	}
	PQclear(r);
	r = mh_qt(db, SQL_ENG_PPP_POSITION, 4, v4, nullptr, t4);
	if (!mh_db_ok(r)) {
		echec(c, db, mp, "écriture de l'historique", r);
		PQclear(r);
		goto done;
	}
	PQclear(r);
	r = mh_qt(db, SQL_ADOPTION_GENERATION, 1, v1, nullptr, t1);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		echec(c, db, mp, "lecture de la génération", r);
		PQclear(r);
		goto done;
	}
	char gen[32];
	snprintf(gen, sizeof gen, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	/* Relais qui diffusent cette référence : leur flux sera relu par mh-poller. */
	r = mh_qt(db, SQL_ADOPTION_RELAIS, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		echec(c, db, mp, "lecture des relais", r);
		PQclear(r);
		goto done;
	}
	json_t *relais = json_array();
	for (int i = 0; relais && i < PQntuples(r); i++)
		if (json_array_append_new(relais, json_pack("{s:s, s:s}", "cible", PQgetvalue(r, i, 0), "etat",
							    "en_attente")) != 0) {
			json_decref(relais);
			relais = nullptr;
		}
	PQclear(r);
	char *rtxt = relais ? json_dumps(relais, JSON_COMPACT) : nullptr;
	bool sans_relais = relais && json_array_size(relais) == 0;
	json_decref(relais);
	if (!rtxt) {
		echec(c, db, mp, "liste des relais (mémoire)", nullptr);
		goto done;
	}
	r = mh_qt(db, SQL_ADOPTION_REMPLACER, 1, v1, nullptr, t1);
	if (!mh_db_ok(r)) {
		free(rtxt);
		echec(c, db, mp, "fiches précédentes", r);
		PQclear(r);
		goto done;
	}
	PQclear(r);
	char ox[40], oy[40], oz[40], ns[32], mins[32], acteur[32];
	mh_f64s(old[0], ox);
	mh_f64s(old[1], oy);
	mh_f64s(old[2], oz);
	mh_i64s(n, ns);
	mh_i64s(min_n, mins);
	mh_i64s(u.id, acteur);
	const char *v18[18] = {mp,
			       cle,
			       sx,
			       sy,
			       sz,
			       a_ref ? ox : nullptr,
			       a_ref ? oy : nullptr,
			       a_ref ? oz : nullptr,
			       src_null ? nullptr : old_src,
			       frame_null ? mh_ppp_frame_of(nullptr) : frame,
			       point_null ? nullptr : point,
			       epoque_null ? nullptr : epoque,
			       ns,
			       mins,
			       gen,
			       acteur,
			       sans_relais ? "aucun_relais" : "diffusion_en_attente",
			       rtxt};
	static const unsigned t18[18] = {MH_OID_TEXT,  MH_OID_TEXT,  MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8,
					 MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_FLOAT8, MH_OID_TEXT,   MH_OID_TEXT,
					 MH_OID_TEXT,  MH_OID_TEXT,  MH_OID_INT8,   MH_OID_INT8,   MH_OID_INT8,
					 MH_OID_INT8,  MH_OID_TEXT,  MH_OID_TEXT};
	r = mh_qt(db, SQL_ADOPTION_INSERER, 18, v18, nullptr, t18);
	free(rtxt);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		echec(c, db, mp, "écriture de la fiche d'adoption", r);
		PQclear(r);
		goto done;
	}
	char id[32];
	snprintf(id, sizeof id, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	mh_buf key;
	mh_buf_init(&key, 0);
	mh_buf_puts(&key, "ppp:offset:");
	mh_buf_put(&key, mp, mpl);
	if (!mh_buf_failed(&key))
		(void)mh_alert_resolve(db, key.data);
	mh_buf_free(&key);
	if (mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_warn("adoption PPP de %s : validation (COMMIT) refusée par la base : rien n'est changé", mp);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	mh_info("adoption PPP de %s : enregistrée (adoption n° %s, génération %s, %" PRId64 " solutions, minimum %" PRId64
		") ; %s",
		mp, id, gen, n, min_n,
		sans_relais ? "aucun relais ne diffuse cette référence" : "diffusion en attente de vérification");
	/* Sourcetable (castercfg::sync, comme le Rust) : la référence n'y figure pas ; un échec est
	 * dit, journalisé et noté, mais n'est pas une diffusion. */
	char err[256] = "";
	json_t *st;
	if (mh_caster_sync(db, &c->app->cfg, err, sizeof err) < 0) {
		mh_warn("adoption PPP de %s : mise à jour de la sourcetable en échec : %s", mp, err);
		const char *v2[2] = {id, err};
		static const unsigned t2[2] = {MH_OID_INT8, MH_OID_TEXT};
		PGresult *rs = mh_qt(db, SQL_ADOPTION_SOURCETABLE, 2, v2, nullptr, t2);
		if (!mh_db_ok(rs))
			mh_warn("adoption PPP de %s : échec de la sourcetable non noté dans la fiche", mp);
		PQclear(rs);
		st = json_pack("{s:b, s:s}", "ok", false, "erreur", err);
	} else {
		st = json_pack("{s:b}", "ok", true);
	}
	json_t *f = fiche(db, id);
	repondre(c, f, false, false, st);
	/* Journal des bases (propre au hub C, désactivé par défaut). */
	mh_base_journal_noter(db, mp, mpl, "reference_adopted", u.id, "moyenne PPP adoptée comme position de référence",
			      json_pack("{s:s, s:[f,f,f], s:I, s:s}", "source", "ppp", "ecef", x, y, z, "n",
					(json_int_t)n, "adoption", id));
done:
	mh_qfields_free(q, nq);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/ppp/bases/{mp}/adoption */
void mh_h_c_seul_ppp_adoption(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || !mh_staff(c, &u) || mh_nul_500(c, mp, mpl))
		goto done;
	int64_t min_srv;
	if (min_serveur(db, &min_srv) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[1] = {mp};
	static const unsigned t[1] = {MH_OID_TEXT};
	json_t *liste = mh_json_cell(c, mh_qt(db, SQL_ADOPTION_LISTE, 1, v, nullptr, t));
	if (!liste)
		goto done;
	PGresult *r = mh_qt(db, SQL_ADOPTION_GENERATION, 1, v, nullptr, t);
	json_t *g = mh_db_ok(r) && PQntuples(r) == 1 ? json_integer(mh_db_i64(r, 0, 0)) : json_null();
	PQclear(r);
	json_t *doc = json_pack("{s:s, s:o, s:I, s:o}", "mountpoint", mp, "adoptions", liste, "min_n_serveur",
				(json_int_t)min_srv, "generation", g);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

static void reglage_repondre(mh_ctx *c, mh_db *db)
{
	int64_t n;
	if (min_serveur(db, &n) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:I, s:i, s:i, s:i}", "min_n", (json_int_t)n, "defaut", MH_ADOPTION_MIN_N_DEFAUT,
				"min", MH_ADOPTION_MIN_N_MIN, "max", MH_ADOPTION_MIN_N_MAX);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/ppp/adoption/settings */
void mh_h_c_seul_ppp_adoption_reglage_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		if (mh_staff(c, &u))
			reglage_repondre(c, db);
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/ppp/adoption/settings : {min_n} */
void mh_h_c_seul_ppp_adoption_reglage_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	enum { MIN_N, NF };
	mh_field f[NF] = {[MIN_N] = {.name = "min_n", .type = MH_T_I64}};
	if (mh_body_deny(c, "PppAdoptionSettings", f, NF) != 0)
		goto done;
	if (f[MIN_N].i < MH_ADOPTION_MIN_N_MIN || f[MIN_N].i > MH_ADOPTION_MIN_N_MAX) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "minimum de solutions moyennées : de 1 à 100000", 0);
	} else {
		char s[32];
		mh_i64s(f[MIN_N].i, s);
		const char *v[1] = {s};
		static const unsigned t[1] = {MH_OID_INT8};
		PGresult *r = mh_qt(db, SQL_ADOPTION_REGLAGE_ECRIRE, 1, v, nullptr, t);
		bool ok = mh_db_ok(r);
		PQclear(r);
		if (ok) {
			mh_info("adoption PPP : minimum de solutions moyennées réglé à %s par le compte n° %" PRId64, s,
				u.id);
			reglage_repondre(c, db);
		} else {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		}
	}
	mh_fields_free(f, NF);
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
