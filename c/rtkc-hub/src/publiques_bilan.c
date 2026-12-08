/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Bilan annuel des pages publiques : relevé dans la base et forme enregistrée. Voir
 * publiques_bilan.h.
 */
#include "publiques_bilan.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#define DATE_MAX INT64_C(253402300799) /* 9999-12-31 23:59:59 UTC */

/* ---------------------------------------------------------------- dates */

/* Jours depuis le 1970-01-01 du jour civil (y, m, d) du calendrier grégorien proleptique. */
static int64_t jours_depuis_civil(int64_t y, unsigned m, unsigned d)
{
	y -= m <= 2;
	int64_t ere = (y >= 0 ? y : y - 399) / 400;
	unsigned yoe = (unsigned)(y - ere * 400);
	unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return ere * 146097 + (int64_t)doe - 719468;
}

/* Année civile du jour `z` (jours depuis le 1970-01-01). */
static int64_t annee_du_jour(int64_t z)
{
	z += 719468;
	int64_t ere = (z >= 0 ? z : z - 146096) / 146097;
	unsigned doe = (unsigned)(z - ere * 146097);
	unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned mp = (5 * doy + 2) / 153;
	unsigned m = mp < 10 ? mp + 3 : mp - 9;
	return (int64_t)yoe + ere * 400 + (m <= 2);
}

/* Année et mois (1 à 12) du jour `z`. */
static void mois_du_jour(int64_t z, int64_t *annee, unsigned *mois)
{
	z += 719468;
	int64_t ere = (z >= 0 ? z : z - 146096) / 146097;
	unsigned doe = (unsigned)(z - ere * 146097);
	unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned mp = (5 * doy + 2) / 153;
	*mois = mp < 10 ? mp + 3 : mp - 9;
	*annee = (int64_t)yoe + ere * 400 + (*mois <= 2);
}

/* Début (1er à 00:00 UTC) du mois (annee, mois) et du mois suivant, en secondes Unix. */
static void bornes_mois(int64_t annee, unsigned mois, int64_t *debut, int64_t *fin)
{
	*debut = jours_depuis_civil(annee, mois, 1) * 86400;
	*fin = mois == 12 ? jours_depuis_civil(annee + 1, 1, 1) * 86400 : jours_depuis_civil(annee, mois + 1, 1) * 86400;
}

void mh_pub_debut_annee(int64_t t, int64_t *debut, int *annee)
{
	if (t < 0)
		t = 0;
	if (t > DATE_MAX)
		t = DATE_MAX;
	int64_t y = annee_du_jour(t / 86400);
	*annee = (int)y;
	*debut = jours_depuis_civil(y, 1, 1) * 86400;
}

/* ---------------------------------------------------------------- règles communes */

static void dire(char *err, size_t errlen, const char *msg)
{
	if (err != nullptr && errlen > 0)
		snprintf(err, errlen, "%s", msg);
}

/* Les règles de la forme enregistrée, sur un bilan en mémoire : nullptr si valide, sinon la raison. */
static const char *invalide(const mh_pub_bilan *b)
{
	if (b->annee < 2000 || b->annee > 9999)
		return "annee : entre 2000 et 9999";
	if ((b->stations.connu && b->stations.v < 0) || (b->comptes.connu && b->comptes.v < 0) ||
	    (b->volume_octets.connu && b->volume_octets.v < 0))
		return "nombre négatif";
	if (b->disponibilite_pct.connu &&
	    (!isfinite(b->disponibilite_pct.v) || b->disponibilite_pct.v < 0.0 || b->disponibilite_pct.v > 100.0))
		return "disponibilite_pct : entre 0 et 100";
	if (b->mesure_debut < 0 || b->mesure_fin < 0 || b->releve_le < 0 || b->mesure_debut > DATE_MAX ||
	    b->mesure_fin > DATE_MAX || b->releve_le > DATE_MAX)
		return "date hors de 1970 à 9999";
	if ((b->mesure_debut == 0) != (b->mesure_fin == 0))
		return "période incomplète : mesure_debut et mesure_fin vont ensemble";
	if (b->mesure_debut != 0 && b->mesure_debut >= b->mesure_fin)
		return "période à l'envers : mesure_debut doit précéder mesure_fin";
	const char *t[4] = {b->couts_fr, b->couts_en, b->soutiens_fr, b->soutiens_en};
	for (int i = 0; i < 4; i++) {
		if (t[i] != nullptr && strlen(t[i]) > MH_PUB_BILAN_TEXTE_MAX)
			return "texte trop long";
	}
	return nullptr;
}

/* ---------------------------------------------------------------- lecture */

void mh_pub_bilan_doc_init(mh_pub_bilan_doc *d)
{
	memset(d, 0, sizeof *d);
}

void mh_pub_bilan_doc_free(mh_pub_bilan_doc *d)
{
	for (int i = 0; i < 4; i++)
		free(d->textes[i]);
	mh_pub_bilan_doc_init(d);
}

static const char *lire_entier(json_t *v, mh_pub_entier *out)
{
	if (json_is_null(v))
		return nullptr;
	if (!json_is_integer(v) || json_integer_value(v) < 0)
		return "nombre entier positif ou null attendu";
	*out = (mh_pub_entier){true, (int64_t)json_integer_value(v)};
	return nullptr;
}

static const char *lire_date(json_t *v, int64_t *out)
{
	if (json_is_null(v))
		return nullptr;
	if (!json_is_integer(v) || json_integer_value(v) <= 0 || json_integer_value(v) > DATE_MAX)
		return "date (secondes Unix, de 1970 à 9999) ou null attendue";
	*out = (int64_t)json_integer_value(v);
	return nullptr;
}

/* {"fr": texte|null, "en": texte|null} ou null. */
static const char *lire_textes(json_t *v, char **fr, char **en)
{
	if (json_is_null(v))
		return nullptr;
	if (!json_is_object(v))
		return "objet {\"fr\", \"en\"} ou null attendu";
	const char *cle;
	json_t *x;
	json_object_foreach (v, cle, x) {
		char **dest = strcmp(cle, "fr") == 0 ? fr : strcmp(cle, "en") == 0 ? en : nullptr;
		if (dest == nullptr)
			return "langue inconnue (fr ou en seulement)";
		if (json_is_null(x))
			continue;
		if (!json_is_string(x))
			return "texte ou null attendu";
		size_t n = json_string_length(x);
		const char *s = json_string_value(x);
		if (n > MH_PUB_BILAN_TEXTE_MAX)
			return "texte trop long";
		if (memchr(s, 0, n) != nullptr)
			return "octet nul dans un texte";
		*dest = malloc(n + 1);
		if (*dest == nullptr)
			return "mémoire";
		memcpy(*dest, s, n + 1);
	}
	return nullptr;
}

int mh_pub_bilan_lire_json(const char *json, size_t n, mh_pub_bilan_doc *out, char *err, size_t errlen)
{
	mh_pub_bilan_doc_init(out);
	if (json == nullptr || n > MH_PUB_BILAN_JSON_MAX) {
		dire(err, errlen, "JSON absent ou trop long");
		return -1;
	}
	json_error_t e;
	json_t *j = json_loadb(json, n, JSON_REJECT_DUPLICATES, &e);
	if (j == nullptr || !json_is_object(j)) {
		dire(err, errlen, "JSON illisible ou pas un objet");
		json_decref(j);
		return -1;
	}
	const char *raison = nullptr;
	bool annee = false;
	const char *cle;
	json_t *v;
	json_object_foreach (j, cle, v) {
		mh_pub_bilan *b = &out->b;
		if (strcmp(cle, "annee") == 0) {
			if (!json_is_integer(v) || json_integer_value(v) < 2000 || json_integer_value(v) > 9999)
				raison = "annee : entre 2000 et 9999";
			else
				b->annee = (int)json_integer_value(v);
			annee = true;
		} else if (strcmp(cle, "stations") == 0) {
			raison = lire_entier(v, &b->stations);
		} else if (strcmp(cle, "comptes") == 0) {
			raison = lire_entier(v, &b->comptes);
		} else if (strcmp(cle, "volume_octets") == 0) {
			raison = lire_entier(v, &b->volume_octets);
		} else if (strcmp(cle, "disponibilite_pct") == 0) {
			if (json_is_number(v))
				b->disponibilite_pct = (mh_pub_reel){true, json_number_value(v)};
			else if (!json_is_null(v))
				raison = "disponibilite_pct : nombre ou null attendu";
		} else if (strcmp(cle, "mesure_debut") == 0) {
			raison = lire_date(v, &b->mesure_debut);
		} else if (strcmp(cle, "mesure_fin") == 0) {
			raison = lire_date(v, &b->mesure_fin);
		} else if (strcmp(cle, "releve_le") == 0) {
			raison = lire_date(v, &b->releve_le);
		} else if (strcmp(cle, "couts") == 0) {
			raison = lire_textes(v, &out->textes[0], &out->textes[1]);
		} else if (strcmp(cle, "soutiens") == 0) {
			raison = lire_textes(v, &out->textes[2], &out->textes[3]);
		} else {
			raison = "clé inconnue";
		}
		if (raison != nullptr)
			break;
	}
	json_decref(j);
	out->b.couts_fr = out->textes[0];
	out->b.couts_en = out->textes[1];
	out->b.soutiens_fr = out->textes[2];
	out->b.soutiens_en = out->textes[3];
	if (raison == nullptr && !annee)
		raison = "annee manquante";
	if (raison == nullptr)
		raison = invalide(&out->b);
	if (raison != nullptr) {
		dire(err, errlen, raison);
		mh_pub_bilan_doc_free(out);
		return -1;
	}
	return 0;
}

/* ---------------------------------------------------------------- écriture */

static json_t *entier(mh_pub_entier e)
{
	return e.connu ? json_integer((json_int_t)e.v) : json_null();
}

static json_t *date_json(int64_t t)
{
	return t > 0 ? json_integer((json_int_t)t) : json_null();
}

/* Texte, ou null ; nullptr (échec) si le texte n'est pas de l'UTF-8 valide. */
static json_t *texte(const char *s)
{
	return s != nullptr ? json_string(s) : json_null();
}

static json_t *textes(const char *fr, const char *en)
{
	if (fr == nullptr && en == nullptr)
		return json_null();
	json_t *o = json_object();
	if (o == nullptr || json_object_set_new(o, "fr", texte(fr)) != 0 || json_object_set_new(o, "en", texte(en)) != 0) {
		json_decref(o);
		return nullptr;
	}
	return o;
}

int mh_pub_bilan_ecrire_json(const mh_pub_bilan *b, mh_buf *out)
{
	if (invalide(b) != nullptr)
		return -1;
	json_t *j = json_object();
	if (j == nullptr)
		return -1;
	int r = 0;
	r |= json_object_set_new(j, "annee", json_integer(b->annee));
	r |= json_object_set_new(j, "stations", entier(b->stations));
	r |= json_object_set_new(j, "comptes", entier(b->comptes));
	r |= json_object_set_new(j, "volume_octets", entier(b->volume_octets));
	r |= json_object_set_new(j, "disponibilite_pct",
				 b->disponibilite_pct.connu ? json_real(b->disponibilite_pct.v) : json_null());
	r |= json_object_set_new(j, "mesure_debut", date_json(b->mesure_debut));
	r |= json_object_set_new(j, "mesure_fin", date_json(b->mesure_fin));
	r |= json_object_set_new(j, "releve_le", date_json(b->releve_le));
	r |= json_object_set_new(j, "couts", textes(b->couts_fr, b->couts_en));
	r |= json_object_set_new(j, "soutiens", textes(b->soutiens_fr, b->soutiens_en));
	char *s = r == 0 ? json_dumps(j, JSON_COMPACT | JSON_SORT_KEYS | JSON_REAL_PRECISION(17)) : nullptr;
	json_decref(j);
	if (s == nullptr)
		return -1;
	mh_buf_puts(out, s);
	free(s);
	return mh_buf_failed(out) ? -1 : 0;
}

/* ---------------------------------------------------------------- cumul mensuel */

static const char *cumul_invalide(const mh_pub_cumul *c)
{
	if (c->annee < 1970 || c->annee > 9999 || c->mois < 1 || c->mois > 12)
		return "annee (1970 à 9999) ou mois (1 à 12) hors bornes";
	int64_t d, f;
	bornes_mois(c->annee, (unsigned)c->mois, &d, &f);
	if (c->debut < d || c->fin > f || c->debut >= c->fin)
		return "période vide, à l'envers ou hors du mois";
	if (c->volume_octets < 0 || c->sondes_ok < 0 || c->sondes < 0)
		return "nombre négatif";
	if (c->sondes_ok > c->sondes)
		return "plus de cycles « ok » que de cycles";
	return nullptr;
}

static const char *cumul_depuis_objet(json_t *j, mh_pub_cumul *out)
{
	*out = (mh_pub_cumul){0};
	if (!json_is_object(j))
		return "objet attendu";
	static const char *const cles[7] = {"annee", "mois", "debut", "fin", "volume_octets", "sondes_ok", "sondes"};
	int64_t v[7];
	if (json_object_size(j) != 7)
		return "clé inconnue ou manquante (7 clés attendues)";
	for (int i = 0; i < 7; i++) {
		json_t *x = json_object_get(j, cles[i]);
		if (x == nullptr)
			return "clé manquante";
		if (!json_is_integer(x) || json_integer_value(x) < 0)
			return "nombre entier positif attendu";
		v[i] = (int64_t)json_integer_value(x);
	}
	if (v[0] > 9999 || v[1] > 12)
		return "annee (1970 à 9999) ou mois (1 à 12) hors bornes";
	*out = (mh_pub_cumul){(int)v[0], (int)v[1], v[2], v[3], v[4], v[5], v[6]};
	const char *raison = cumul_invalide(out);
	if (raison != nullptr)
		*out = (mh_pub_cumul){0};
	return raison;
}

int mh_pub_cumul_lire_json(const char *json, size_t n, mh_pub_cumul *out, char *err, size_t errlen)
{
	*out = (mh_pub_cumul){0};
	if (json == nullptr || n > MH_PUB_CUMUL_JSON_MAX) {
		dire(err, errlen, "JSON absent ou trop long");
		return -1;
	}
	json_error_t e;
	json_t *j = json_loadb(json, n, JSON_REJECT_DUPLICATES, &e);
	if (j == nullptr) {
		dire(err, errlen, "JSON illisible");
		return -1;
	}
	const char *raison = cumul_depuis_objet(j, out);
	json_decref(j);
	if (raison != nullptr) {
		dire(err, errlen, raison);
		return -1;
	}
	return 0;
}

int mh_pub_cumul_ecrire_json(const mh_pub_cumul *c, mh_buf *out)
{
	if (cumul_invalide(c) != nullptr)
		return -1;
	mh_buf_putf(out,
		      "{\"annee\":%d,\"debut\":%" PRId64 ",\"fin\":%" PRId64 ",\"mois\":%d,\"sondes\":%" PRId64
		      ",\"sondes_ok\":%" PRId64 ",\"volume_octets\":%" PRId64 "}",
		      c->annee, c->debut, c->fin, c->mois, c->sondes, c->sondes_ok, c->volume_octets);
	return mh_buf_failed(out) ? -1 : 0;
}

static int64_t somme_plafonnee(int64_t a, int64_t b)
{
	int64_t s;
	return ckd_add(&s, a, b) ? INT64_MAX : s;
}

#define CUMUL_PREFIXE "pages_publiques.cumul."
/* Verrou consultatif propre au cumul (constante arbitraire, écrite ici seulement). */
#define CUMUL_VERROU "7270756275636d31"

static void dire_db(char *err, size_t errlen, const char *quoi, const PGresult *r)
{
	if (err != nullptr && errlen > 0)
		snprintf(err, errlen, "%s : %s", quoi, r != nullptr ? PQresultErrorMessage(r) : "pas de réponse");
}

static void cle_du_mois(char *cle, size_t n, int64_t annee, unsigned mois)
{
	snprintf(cle, n, CUMUL_PREFIXE "%04" PRId64 "-%02u", annee, mois);
}

/* Lit le cumul enregistré sous `cle` dans la transaction. 1 : trouvé ; 0 : absent ; -1 : erreur. */
static int cumul_charger(mh_db *db, const char *cle, mh_pub_cumul *c, char *err, size_t errlen)
{
	const char *v[1] = {cle};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		dire_db(err, errlen, "lecture du cumul", r);
		PQclear(r);
		return -1;
	}
	int trouve = PQntuples(r) == 1;
	if (trouve && mh_pub_cumul_lire_json(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), c, err, errlen) != 0)
		trouve = -1;
	PQclear(r);
	char attendue[64];
	if (trouve == 1) {
		cle_du_mois(attendue, sizeof attendue, c->annee, (unsigned)c->mois);
		if (strcmp(attendue, cle) != 0) {
			dire(err, errlen, "cumul rangé sous la clé d'un autre mois");
			trouve = -1;
		}
	}
	return trouve;
}

/* Compte le trafic et les sondes de [d, f) et les ajoute au cumul du mois, qui reprend à zéro s'il
 * ne finit pas exactement en d (trou). */
static int cumul_ajouter(mh_db *db, int64_t d, int64_t f, char *err, size_t errlen)
{
	int64_t annee;
	unsigned mois;
	mois_du_jour(d / 86400, &annee, &mois);
	char cle[64], p1[24], p2[24];
	cle_du_mois(cle, sizeof cle, annee, mois);
	snprintf(p1, sizeof p1, "%" PRId64, d);
	snprintf(p2, sizeof p2, "%" PRId64, f);
	const char *v[2] = {p1, p2};
	PGresult *r = mh_q(db,
			   "SELECT (SELECT LEAST(coalesce(sum(tx_bytes), 0), 9223372036854775807)::bigint FROM traffic"
			   "   WHERE minute >= to_timestamp($1::bigint) AND minute < to_timestamp($2::bigint)),"
			   " (SELECT count(*) FILTER (WHERE state = 'ok') FROM service_probe_results"
			   "   WHERE at >= to_timestamp($1::bigint) AND at < to_timestamp($2::bigint)),"
			   " (SELECT count(*) FROM service_probe_results"
			   "   WHERE at >= to_timestamp($1::bigint) AND at < to_timestamp($2::bigint))",
			   2, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1 || PQnfields(r) != 3) {
		dire_db(err, errlen, "comptage du trafic et des sondes", r);
		PQclear(r);
		return -1;
	}
	int64_t vol = mh_db_i64(r, 0, 0), ok = mh_db_i64(r, 0, 1), tous = mh_db_i64(r, 0, 2);
	PQclear(r);
	mh_pub_cumul c;
	int t = cumul_charger(db, cle, &c, err, errlen);
	if (t < 0)
		return -1;
	if (t == 0 || c.fin != d) /* nouveau mois, ou reprise après un trou : la période recommence */
		c = (mh_pub_cumul){(int)annee, (int)mois, d, d, 0, 0, 0};
	c.fin = f;
	c.volume_octets = somme_plafonnee(c.volume_octets, vol);
	c.sondes_ok = somme_plafonnee(c.sondes_ok, ok);
	c.sondes = somme_plafonnee(c.sondes, tous);
	if (c.sondes_ok > c.sondes) /* seulement si les deux sont plafonnés : jamais en pratique */
		c.sondes_ok = c.sondes;
	mh_buf j;
	mh_buf_init(&j, 0);
	if (mh_pub_cumul_ecrire_json(&c, &j) != 0) {
		mh_buf_free(&j);
		dire(err, errlen, "cumul invalide");
		return -1;
	}
	const char *w[2] = {cle, j.data};
	r = mh_q(db,
		 "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
		 " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
		 2, w, nullptr);
	mh_buf_free(&j);
	if (!mh_db_ok(r)) {
		dire_db(err, errlen, "écriture du cumul", r);
		PQclear(r);
		return -1;
	}
	PQclear(r);
	return 0;
}

static int cumul_transaction(mh_db *db, int64_t maintenant, int64_t conservation_s, char *err, size_t errlen)
{
	PGresult *r = mh_q(db, "SELECT pg_advisory_xact_lock(x'" CUMUL_VERROU "'::bigint)", 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		dire_db(err, errlen, "verrou du cumul", r);
		PQclear(r);
		return -1;
	}
	PQclear(r);
	/* fin du dernier cumul enregistré : la clé la plus grande (AAAA-MM se trie comme les dates) */
	const char *v[1] = {CUMUL_PREFIXE};
	r = mh_q(db,
		 "SELECT key FROM settings WHERE starts_with(key, $1) ORDER BY key DESC LIMIT 1", 1, v,
		 nullptr);
	if (!mh_db_ok(r)) {
		dire_db(err, errlen, "recherche du dernier cumul", r);
		PQclear(r);
		return -1;
	}
	int64_t bas = 0;
	if (PQntuples(r) == 1) {
		char cle[64];
		snprintf(cle, sizeof cle, "%s", PQgetvalue(r, 0, 0));
		PQclear(r);
		mh_pub_cumul c;
		if (cumul_charger(db, cle, &c, err, errlen) != 1)
			return -1;
		bas = c.fin;
	} else {
		PQclear(r);
	}
	/* plus ancien moment sûrement encore en base : la purge efface ce qui a plus de
	 * conservation_s ; une heure de marge pour le temps qu'elle met à passer */
	int64_t sur = maintenant - conservation_s + 3600;
	sur += (60 - sur % 60) % 60;
	if (bas < sur)
		bas = sur;
	int64_t haut = maintenant - MH_PUB_CUMUL_MARGE_S;
	haut -= haut % 60;
	while (bas < haut) {
		int64_t annee, d, f;
		unsigned mois;
		mois_du_jour(bas / 86400, &annee, &mois);
		bornes_mois(annee, mois, &d, &f);
		if (f > haut)
			f = haut;
		if (cumul_ajouter(db, bas, f, err, errlen) != 0)
			return -1;
		bas = f;
	}
	/* conservation : l'année en cours et la précédente */
	int64_t a0;
	int annee;
	mh_pub_debut_annee(maintenant, &a0, &annee);
	char limite[64];
	snprintf(limite, sizeof limite, CUMUL_PREFIXE "%04d-01", annee - 1);
	const char *w[2] = {CUMUL_PREFIXE, limite};
	r = mh_q(db, "DELETE FROM settings WHERE starts_with(key, $1) AND key < $2", 2, w, nullptr);
	if (!mh_db_ok(r)) {
		dire_db(err, errlen, "effacement des vieux cumuls", r);
		PQclear(r);
		return -1;
	}
	PQclear(r);
	return 0;
}

int mh_pub_cumul_mettre_a_jour(mh_db *db, int64_t maintenant, int64_t conservation_s, char *err, size_t errlen)
{
	/* une date de l'an 2000 au moins (avant, pas d'horloge sérieuse), et une conservation d'une
	 * heure (la marge) à cent ans */
	if (db == nullptr || maintenant < INT64_C(946684800) || maintenant > DATE_MAX - 86400 ||
	    conservation_s <= 3600 || conservation_s > INT64_C(3155760000)) {
		dire(err, errlen, "base absente, horloge ou durée de conservation hors bornes");
		return -1;
	}
	if (mh_db_begin(db) != 0) {
		dire(err, errlen, "début de transaction refusé");
		return -1;
	}
	if (cumul_transaction(db, maintenant, conservation_s, err, errlen) != 0) {
		mh_db_rollback(db);
		return -1;
	}
	if (mh_db_commit(db) != 0) {
		dire(err, errlen, "fin de transaction refusée");
		mh_db_rollback(db);
		return -1;
	}
	return 0;
}

/* ---------------------------------------------------------------- relevé */

int mh_pub_bilan_relever(mh_db *db, int annee, int64_t maintenant, mh_pub_bilan *out)
{
	*out = (mh_pub_bilan){0};
	if (db == nullptr || maintenant <= 0 || maintenant > DATE_MAX)
		return -1;
	int64_t debut;
	int courante;
	mh_pub_debut_annee(maintenant, &debut, &courante);
	if (annee < 2000 || annee > courante)
		return -1;
	char prefixe[64];
	snprintf(prefixe, sizeof prefixe, CUMUL_PREFIXE "%04d-", annee);
	const char *v[1] = {prefixe};
	/* une seule requête, donc un seul instantané de la base */
	PGresult *r = mh_q(db,
			   "SELECT (SELECT count(*) FROM bases WHERE origin = 'local' AND state IN ('active', 'degraded')),"
			   " (SELECT count(*) FROM users WHERE kind = 'human' AND NOT disabled),"
			   " (SELECT coalesce(json_agg(value ORDER BY key), '[]'::json)::text FROM settings"
			   "   WHERE starts_with(key, $1))",
			   1, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1 || PQnfields(r) != 3) {
		PQclear(r);
		return -1;
	}
	out->annee = annee;
	out->releve_le = maintenant;
	out->stations = (mh_pub_entier){true, mh_db_i64(r, 0, 0)};
	out->comptes = (mh_pub_entier){true, mh_db_i64(r, 0, 1)};
	json_error_t e;
	json_t *liste = json_loadb(PQgetvalue(r, 0, 2), (size_t)PQgetlength(r, 0, 2), JSON_REJECT_DUPLICATES, &e);
	PQclear(r);
	if (!json_is_array(liste)) {
		json_decref(liste);
		return -1;
	}
	/* de la fin vers le début, tant que chaque cumul commence là où finit le précédent */
	size_t n = json_array_size(liste);
	int64_t vol = 0, ok = 0, tous = 0, d = 0, f = 0;
	int rc = 0;
	for (size_t i = n; i-- > 0;) {
		mh_pub_cumul c;
		if (cumul_depuis_objet(json_array_get(liste, i), &c) != nullptr || c.annee != annee) {
			rc = -1;
			break;
		}
		if (f != 0 && c.fin != d)
			break; /* trou : on s'arrête à la dernière période d'un seul tenant */
		if (f == 0)
			f = c.fin;
		d = c.debut;
		vol = somme_plafonnee(vol, c.volume_octets);
		ok = somme_plafonnee(ok, c.sondes_ok);
		tous = somme_plafonnee(tous, c.sondes);
	}
	json_decref(liste);
	if (rc != 0) {
		*out = (mh_pub_bilan){0};
		return -1;
	}
	if (f != 0) {
		out->mesure_debut = d;
		out->mesure_fin = f;
		out->volume_octets = (mh_pub_entier){true, vol};
		if (tous > 0 && ok <= tous)
			out->disponibilite_pct = (mh_pub_reel){true, 100.0 * (double)ok / (double)tous};
	}
	return invalide(out) == nullptr ? 0 : -1;
}
