/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * DNS dynamique : répartition de charge qui sert aussi de secours (note de conception :
 * docs/conception/dns-repartition-secours.md), PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ;
 * le hub Rust répond 404). Parties pures : dns_repartition.h ; fournisseur : dns_fournisseur.h.
 *
 * TOUT EST ÉTEINT PAR DÉFAUT : fonction éteinte, mode « à blanc » (calcule et journalise, n'écrit RIEN,
 * ne contacte JAMAIS le fournisseur). Le mode « actif » exige une confirmation explicite ET un accès
 * du coffre vérifié en lecture seule (dns_credentials.check_result) pour chaque groupe. Fonction
 * éteinte : aucune requête, ni au fournisseur ni aux sondes.
 *
 *   GET  /api/v1/dns/repartition/settings            personnel : réglages, défauts, bornes, accès disponibles
 *   PUT  /api/v1/dns/repartition/settings            administrateur : réglage partiel, « defauts » (retour au défaut)
 *   GET  /api/v1/dns/repartition/status              personnel : état de chaque groupe et de chaque serveur
 *   POST /api/v1/dns/repartition/cycle               administrateur : UN cycle maintenant ({groupe} facultatif)
 *   POST /api/v1/dns/repartition/groups/{id}/revert  administrateur : retour à l'enregistrement d'origine
 *   POST /api/v1/dns/repartition/groups/{id}/resume  administrateur : lève la suspension laissée par le retour
 *   GET  /api/v1/dns/repartition/journal?limit=      administrateur : qui, quand, ancienne et nouvelle valeur
 *
 * Réglage gardé dans settings (clé « dns:repartition », jamais de secret : les accès restent dans le
 * coffre). État et état d'origine par groupe : dns_repartition_etat ; journal : dns_repartition_journal
 * (migration 0161). Un cycle à la fois (verrou jamais attendu : 409 « cycle en cours »), jamais de transaction ouverte
 * pendant un appel réseau ; les appels au fournisseur d'un groupe sont bornés par son échéance (« echeance_s »).
 * La connexion à la base reste tenue pendant le cycle : un seul cycle à la fois, borné par l'échéance, et la réserve
 * de connexions (MH_DB_POOL, 10) dépasse le nombre de fils (MH_WORKERS, 8) : aucune requête n'en manque.
 *
 * Pas de cycle automatique encore : le cycle se lance par la route (phase 3 de la note : tâche
 * périodique, avec l'accord du propriétaire). Les formes d'API Cloudflare et OVH ne sont PAS vérifiées
 * contre le vrai fournisseur.
 */
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "db.h"
#include "dns.h"
#include "dns_fournisseur.h"
#include "dns_repartition.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"

#include "mh_common.h"

#define CLE "dns:repartition"
#define CONFIRMATION_ACTIF "ecrire chez le fournisseur"
#define CONFIRMATION_RETOUR "revenir a l'enregistrement d'origine"

/* Un cycle, un retour arrière, une reprise ou un changement de réglage à la fois. JAMAIS attendu : une route qui le
 * trouve pris répond tout de suite 409 « cycle en cours » (un cycle peut durer jusqu'à son échéance : attendre
 * bloquerait un fil du serveur et une connexion à la base par requête, jusqu'à figer toute l'API). */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

static bool verrou_prendre(mh_ctx *c)
{
	if (pthread_mutex_trylock(&g_mu) == 0)
		return true;
	mh_api_error(c, MH_E_CONFLICT, nullptr,
		     "cycle en cours : un cycle, un retour arrière ou un réglage du DNS dynamique est déjà en marche ; "
		     "réessayer dans un moment",
		     0);
	return false;
}

/* ------------------------------------------------------------------ accès, réglage, état */

static mh_db *entree(mh_ctx *c, mh_user *u, bool admin)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (!(admin ? mh_require(c, u, MH_ROLE_ADMIN) : mh_staff(c, u))) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* 0 (g rempli ; `illisible` si le texte gardé est de travers : tout reste éteint), ou -1 (base en échec). */
static int reglage_lire(mh_db *db, mh_dnsr_reglage *g, bool *illisible)
{
	const char *v[1] = {CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	bool present = PQntuples(r) == 1 && !PQgetisnull(r, 0, 0);
	json_t *j = present ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : nullptr;
	PQclear(r);
	char err[200];
	*illisible = false;
	if (present && (!j || !mh_dnsr_reglage_de_json(j, g, err, sizeof err))) {
		mh_dnsr_reglage_defaut(g);
		*illisible = true;
	} else if (!present) {
		mh_dnsr_reglage_defaut(g);
	}
	json_decref(j);
	return 0;
}

static bool journaliser(mh_db *db, const char *groupe, int64_t acteur, const char *genre, const json_t *ancien,
			const json_t *nouveau, const char *detail)
{
	char ids[32];
	snprintf(ids, sizeof ids, "%" PRId64, acteur);
	char *a = ancien ? json_dumps(ancien, JSON_COMPACT) : nullptr;
	char *n = nouveau ? json_dumps(nouveau, JSON_COMPACT) : nullptr;
	char det[201] = "";
	if (detail)
		snprintf(det, sizeof det, "%s", detail);
	const char *v[6] = {groupe, acteur ? ids : nullptr, genre, a, n, detail ? det : nullptr};
	PGresult *r = mh_q(db,
			   "INSERT INTO dns_repartition_journal (groupe, acteur, genre, ancien, nouveau, detail)"
			   " VALUES ($1, $2::bigint, $3, $4::jsonb, $5::jsonb, $6)",
			   6, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	free(a);
	free(n);
	return ok;
}

static bool purger(mh_db *db, uint32_t jours)
{
	char v0[16];
	snprintf(v0, sizeof v0, "%u", jours);
	const char *v[1] = {v0};
	PGresult *r = mh_q(db, "DELETE FROM dns_repartition_journal WHERE at < now() - make_interval(days => $1::int)", 1,
			   v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

typedef struct {
	char id[MH_DNSR_ACCES_MAX + 1], provider[16], zone[256];
	char *sealed; /* alloué */
	bool verifie; /* accès vérifié en lecture seule */
} acces_t;

static void acces_free(acces_t *a)
{
	if (a->sealed) {
		mh_wipe(a->sealed, strlen(a->sealed));
		free(a->sealed);
	}
	a->sealed = nullptr;
}

/* 1 trouvé, 0 absent, -1 base en échec. */
static int acces_lire(mh_db *db, const char *id, acces_t *a)
{
	memset(a, 0, sizeof *a);
	if (!id || !*id)
		return 0;
	const char *v[1] = {id};
	PGresult *r = mh_q(db, "SELECT provider, zone, sealed, COALESCE(check_result = 'read_access_verified', false)"
			       " FROM dns_credentials WHERE id = $1",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int rc = 0;
	if (PQntuples(r) == 1) {
		snprintf(a->id, sizeof a->id, "%s", id);
		snprintf(a->provider, sizeof a->provider, "%s", PQgetvalue(r, 0, 0));
		snprintf(a->zone, sizeof a->zone, "%s", PQgetvalue(r, 0, 1));
		a->sealed = strdup(PQgetvalue(r, 0, 2));
		a->verifie = mh_db_bool(r, 0, 3);
		rc = a->sealed ? 1 : -1;
	}
	PQclear(r);
	return rc;
}

/* État d'un groupe : 0 (lu ou neuf), -1 (base en échec). `orig` : l'état d'origine sauvegardé (à libérer) ou nullptr. */
static int etat_lire(mh_db *db, const mh_dnsr_groupe *g, mh_dnsr_etat *e, json_t **orig)
{
	mh_dnsr_etat_init(e);
	if (orig)
		*orig = nullptr;
	const char *v[1] = {g->id};
	PGresult *r = mh_q(db, "SELECT etat::text, original::text FROM dns_repartition_etat WHERE groupe = $1", 1, v,
			   nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) == 1) {
		json_t *j = json_loads(PQgetvalue(r, 0, 0), 0, nullptr);
		if (!j || !mh_dnsr_etat_de_json(j, g, e))
			mh_dnsr_etat_init(e); /* illisible : on repart de zéro, la différence avec le fournisseur reste sûre */
		json_decref(j);
		if (orig && !PQgetisnull(r, 0, 1))
			*orig = json_loads(PQgetvalue(r, 0, 1), 0, nullptr);
	}
	PQclear(r);
	return 0;
}

static bool etat_ecrire(mh_db *db, const mh_dnsr_groupe *g, const mh_dnsr_etat *e)
{
	json_t *j = mh_dnsr_etat_vers_json(g, e);
	char *txt = j ? json_dumps(j, JSON_COMPACT) : nullptr;
	json_decref(j);
	if (!txt)
		return false;
	const char *v[2] = {g->id, txt};
	PGresult *r = mh_q(db,
			   "INSERT INTO dns_repartition_etat (groupe, etat) VALUES ($1, $2::jsonb)"
			   " ON CONFLICT (groupe) DO UPDATE SET etat = EXCLUDED.etat, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	free(txt);
	return ok;
}

static bool original_ecrire(mh_db *db, const mh_dnsr_groupe *g, const json_t *orig)
{
	char *txt = orig ? json_dumps(orig, JSON_COMPACT) : nullptr;
	const char *v[2] = {g->id, txt};
	PGresult *r = mh_q(db,
			   "UPDATE dns_repartition_etat SET original = $2::jsonb,"
			   " original_at = CASE WHEN $2::jsonb IS NULL THEN NULL ELSE now() END WHERE groupe = $1",
			   2, v, nullptr);
	bool ok = mh_db_ok(r) && !strcmp(PQcmdTuples(r), "1");
	PQclear(r);
	free(txt);
	return ok;
}

/* ------------------------------------------------------------------ vues */

static json_t *vue_liste(const mh_dnsr_groupe *g, const mh_dnsr_liste *l)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < l->n && l->idx[i] < g->n; i++) {
		const mh_dnsr_serveur *s = &g->s[l->idx[i]];
		json_t *o = json_pack("{s:s, s:s, s:i}", "serveur", s->nom, "adresse", s->adresse, "poids",
				      (json_int_t)l->poids[i]);
		if (o && g->repartition == MH_DNSR_PONDERE)
			json_object_set_new(o, "pct", json_integer(l->pct[i]));
		if (!o || json_array_append_new(a, o) != 0) {
			json_decref(a);
			return nullptr;
		}
	}
	return a;
}

static json_t *vue_publie(const mh_dnsr_groupe *g, const mh_dnsr_etat *e)
{
	mh_dnsr_liste l = {0};
	for (size_t i = 0; i < g->n; i++)
		if (e->s[i].publie) {
			l.idx[l.n] = (uint8_t)i;
			l.pct[l.n] = e->s[i].pct;
			l.poids[l.n++] = mh_dnsr_poids_effectif(g, i, e->s[i].retenu) ? mh_dnsr_poids_effectif(g, i, e->s[i].retenu) : 1;
		}
	return vue_liste(g, &l);
}

static json_t *vue_bornes_base(void)
{
	return json_pack("{s:[i,i], s:[i,i], s:[i,i], s:[i,i], s:[i,i], s:[i,i], s:[i,i], s:[i,i], s:[i,i], s:i, s:i}",
			 "echeance_s", (int)MH_DNSR_ECHEANCE_MIN, (int)MH_DNSR_ECHEANCE_MAX, "poids", 0,
			 (int)MH_DNSR_POIDS_MAX, "degrade_pct", 0, 100, "sains_min", 1, (int)MH_DNSR_SERVEURS_MAX,
			 "cycles_retrait", (int)MH_DNSR_CYCLES_MIN, (int)MH_DNSR_CYCLES_MAX, "cycles_retour",
			 (int)MH_DNSR_CYCLES_MIN, (int)MH_DNSR_CYCLES_MAX, "intervalle_s", (int)MH_DNSR_INTERVALLE_MIN,
			 (int)MH_DNSR_INTERVALLE_MAX, "ttl_s", (int)MH_DNSR_TTL_MIN, (int)MH_DNSR_TTL_MAX, "journal_jours",
			 (int)MH_DNSR_JOURNAL_JOURS_MIN, (int)MH_DNSR_JOURNAL_JOURS_MAX, "serveurs_max",
			 (int)MH_DNSR_SERVEURS_MAX, "groupes_max", (int)MH_DNSR_GROUPES_MAX);
}

/* Les deux façons de répartir, au choix de l'administrateur : valeurs, libellés, fournisseurs concernés. */
static json_t *vue_modes_repartition(void)
{
	return json_pack("[{s:s, s:s, s:s}, {s:s, s:s, s:s}]", "valeur", "liste_simple", "libelle", "Liste simple",
			 "explication",
			 "Enregistrements A/AAAA ordinaires : le hub garde les serveurs sains et retire les autres. "
			 "Le poids décide de l'entrée dans la liste, pas de la part de trafic. Tous les fournisseurs.",
			 "valeur", "pondere", "libelle", "Partage pondéré",
			 "explication",
			 "Chaque serveur reçoit une part précise du trafic (exemple 70 % / 30 %, somme 100 %), tirée des poids ; "
			 "un serveur dégradé garde une part réduite, un serveur en panne passe à 0 %. Demande un fournisseur qui "
			 "sait pondérer : Cloudflare (équilibreur de charge, option payante). Refusé avec OVH : non pris en "
			 "charge par ce fournisseur.");
}

static json_t *vue_bornes(void)
{
	json_t *b = vue_bornes_base();
	if (b)
		json_object_set_new(b, "modes_repartition", vue_modes_repartition());
	return b;
}

static json_t *vue_defauts(void)
{
	mh_dnsr_groupe d;
	mh_dnsr_groupe_defaut(&d);
	json_t *v = json_pack("{s:b, s:s, s:i, s:i, s:i, s:s, s:i, s:i, s:i, s:i, s:b, s:b}", "allume", 0, "mode", "blanc",
			 "journal_jours", (int)MH_DNSR_JOURNAL_JOURS_DEFAUT, "poids", (int)MH_DNSR_POIDS_DEFAUT, "degrade_pct",
			 (int)d.degrade_pct, "si_tous", "garder", "sains_min", (int)d.sains_min, "cycles_retrait",
			 (int)d.cycles_retrait, "cycles_retour", (int)d.cycles_retour, "intervalle_s", (int)d.intervalle_s,
			 "secours_seul", 0, "alertes", 1);
	if (v) {
		json_object_set_new(v, "mode_repartition", json_string(mh_dnsr_repart_nom(d.repartition)));
		json_object_set_new(v, "echeance_s", json_integer(d.echeance_s));
	}
	return v;
}

/* Aide en une phrase et effet annoncé de chaque réglage (affichés par la page d'administration). */
static json_t *vue_aide(void)
{
	json_t *v = json_pack(
		"{s:s, s:s, s:s, s:s, s:s, s:s, s:s, s:s, s:s, s:s, s:s}", "allume",
		"Interrupteur général. Éteint : rien ne se passe, aucune requête. [n'écrit rien]", "mode",
		"« blanc » calcule et journalise sans rien écrire ; « actif » écrit chez le fournisseur. [actif : écrit chez le fournisseur]",
		"poids", "Part du serveur parmi les sains ; 0 = ne reçoit que si les autres sont en panne.", "degrade_pct",
		"Part du poids gardée par un serveur dégradé (0 : sort comme en panne, sauf s'il faut atteindre le minimum).",
		"sains_min", "Nombre minimal de serveurs dans la réponse DNS.", "si_tous",
		"Si tous sont en panne : « garder » le dernier état publié, ou remettre « tous » les serveurs.",
		"cycles_retrait", "Cycles concordants avant de dégrader ou retirer un serveur.", "cycles_retour",
		"Cycles concordants avant de reprendre ou rétablir un serveur.", "intervalle_s",
		"Intervalle minimal entre deux changements chez le fournisseur.", "ttl_s",
		"Durée de mémorisation côté DNS pendant que la fonction est allumée.", "secours_seul",
		"Un serveur de rôle « secours » n'entre dans la réponse que si les autres ne suffisent pas.");
	if (v)
		json_object_set_new(v, "echeance_s",
				    json_string("Durée maximale, pour ce groupe, de tous les appels au fournisseur d'un cycle ou d'un "
						"retour arrière (résolution du nom comprise) ; passée, le cycle s'arrête sur « deadline_exceeded » "
						"et reprend au suivant."));
	if (v)
		json_object_set_new(v, "mode_repartition",
				    json_string("Façon de répartir, par groupe : « liste_simple » (enregistrements A/AAAA, le hub retire "
						"les serveurs en panne) ou « pondere » (chaque serveur reçoit une part précise, somme 100 %, "
						"Cloudflare seulement ; refusé avec OVH). [actif : change ce qui est publié chez le fournisseur]"));
	return v;
}

static json_t *vue_acces(mh_db *db)
{
	PGresult *r = mh_q(db,
			   "SELECT id, provider, zone, COALESCE(check_result = 'read_access_verified', false)"
			   " FROM dns_credentials ORDER BY provider, zone LIMIT 64",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return nullptr;
	}
	json_t *a = json_array();
	for (int i = 0; a && i < PQntuples(r); i++) {
		json_t *o = json_pack("{s:s, s:s, s:s, s:b}", "id", PQgetvalue(r, i, 0), "provider", PQgetvalue(r, i, 1), "zone",
				      PQgetvalue(r, i, 2), "read_access_verified", mh_db_bool(r, i, 3));
		if (!o || json_array_append_new(a, o) != 0) { /* jamais un accès omis en silence : erreur 500 */
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	return a;
}

static void repondre_reglage(mh_ctx *c, mh_db *db)
{
	mh_dnsr_reglage g;
	bool ill;
	if (reglage_lire(db, &g, &ill) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *s = mh_dnsr_reglage_vers_json(&g), *acc = vue_acces(db);
	json_t *doc = s && acc ? json_pack("{s:o, s:b, s:o, s:o, s:o, s:o, s:s, s:s}", "settings", s, "unreadable", ill,
					   "defaults", vue_defauts(), "bounds", vue_bornes(), "help", vue_aide(), "credentials",
					   acc, "confirm_active", CONFIRMATION_ACTIF, "note",
					   "Tout est éteint par défaut. Mode « blanc » : calcule et journalise, n'écrit RIEN et ne "
					   "contacte jamais le fournisseur. Formes d'API Cloudflare et OVH NON vérifiées contre le vrai "
					   "fournisseur. En « liste simple », un enregistrement DNS n'a pas de poids : il décide de l'entrée, pas de la part de trafic ; "
					   "le « partage pondéré » (Cloudflare) donne à chaque serveur une part précise. Le partage pondéré n'est pas pris en charge par OVH.")
			       : nullptr;
	if (!doc) {
		json_decref(s);
		json_decref(acc);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	mh_resp_json(c, 200, doc);
}

/* GET /api/v1/dns/repartition/settings */
void mh_h_c_seul_dns_repartition_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre_reglage(c, db);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ PUT réglages */

/* Journalise les champs qui diffèrent entre deux objets JSON (un niveau). */
static bool diff_objet(mh_db *db, const char *groupe, int64_t acteur, const char *genre, const json_t *a, const json_t *n,
		       bool *change)
{
	const char *k;
	json_t *v;
	json_object_foreach((json_t *)n, k, v)
	{
		if (!groupe && !strcmp(k, "groupes"))
			continue; /* les groupes se journalisent un par un */
		const json_t *o = json_object_get(a, k);
		if (o && json_equal(o, v))
			continue;
		json_t *ao = o ? json_pack("{s:O}", k, (json_t *)o) : nullptr, *no = json_pack("{s:O}", k, v);
		bool ok = no && journaliser(db, groupe, acteur, genre, ao, no, nullptr);
		json_decref(ao);
		json_decref(no);
		if (!ok)
			return false;
		*change = true;
	}
	return true;
}

/* L'objet JSON du groupe `id` dans une liste de groupes, ou nullptr. */
static json_t *groupe_json(const json_t *groupes, const char *id)
{
	for (size_t k = 0; k < json_array_size(groupes); k++) {
		json_t *o = json_array_get(groupes, k);
		const char *oid = json_string_value(json_object_get(o, "id"));
		if (oid && !strcmp(oid, id))
			return o;
	}
	return nullptr;
}

static const mh_dnsr_groupe *groupe_trouve(const mh_dnsr_reglage *r, const char *id)
{
	for (size_t i = 0; i < r->ng; i++)
		if (!strcmp(r->g[i].id, id))
			return &r->g[i];
	return nullptr;
}

/* Contrôles de l'API sur un réglage complet : accès connus, nom dans la zone, sondes connues. Renvoie le
 * message de l'erreur 400, ou nullptr ; -1 dans *echec_base si la base a échoué. */
static const char *controler(mh_db *db, const mh_dnsr_reglage *r, bool *echec_base, char *buf, size_t bl)
{
	*echec_base = false;
	for (size_t i = 0; i < r->ng; i++) {
		const mh_dnsr_groupe *g = &r->g[i];
		if (g->acces[0]) {
			acces_t a;
			int rc = acces_lire(db, g->acces, &a);
			if (rc < 0) {
				*echec_base = true;
				return nullptr;
			}
			bool dans = rc == 1 && (!g->nom_dns[0] || mh_dnsr_nom_dans_zone(g->nom_dns, a.zone));
			bool pondere_ko = rc == 1 && g->repartition == MH_DNSR_PONDERE && !mh_dnsf_pondere_possible(a.provider);
			bool racine_ovh = rc == 1 && !strcmp(a.provider, "ovh") && g->nom_dns[0] && !strcmp(g->nom_dns, a.zone);
			acces_free(&a);
			if (racine_ovh) {
				snprintf(buf, bl, "groupe %s : OVH, la racine de la zone (nom égal à la zone) n'est pas prise en charge ; "
						  "choisir un sous-domaine", g->id);
				return buf;
			}
			if (pondere_ko) {
				snprintf(buf, bl, "groupe %s : le partage pondéré n'est pas pris en charge par ce fournisseur "
						  "(Cloudflare seulement) ; choisir « liste_simple »", g->id);
				return buf;
			}
			if (rc == 0) {
				snprintf(buf, bl, "groupe %s : accès DNS inconnu", g->id);
				return buf;
			}
			if (!dans) {
				snprintf(buf, bl, "groupe %s : le nom n'est pas dans la zone de l'accès", g->id);
				return buf;
			}
		}
		for (size_t k = 0; k < g->n; k++) {
			const char *v[1] = {g->s[k].sonde};
			PGresult *q = mh_q(db, "SELECT 1 FROM service_probes WHERE name = $1", 1, v, nullptr);
			if (!mh_db_ok(q)) {
				PQclear(q);
				*echec_base = true;
				return nullptr;
			}
			bool ok = PQntuples(q) == 1;
			PQclear(q);
			if (!ok) {
				snprintf(buf, bl, "groupe %s : rover de contrôle inconnu pour le serveur %s", g->id, g->s[k].nom);
				return buf;
			}
		}
	}
	return nullptr;
}

/* Le mode « actif » n'est offert que si chaque groupe a son accès vérifié en lecture seule. */
static const char *actif_permis(mh_db *db, const mh_dnsr_reglage *r, bool *echec_base, char *buf, size_t bl)
{
	*echec_base = false;
	if (r->ng == 0)
		return "mode actif : aucun groupe réglé";
	for (size_t i = 0; i < r->ng; i++) {
		const mh_dnsr_groupe *g = &r->g[i];
		acces_t a;
		int rc = g->acces[0] && g->nom_dns[0] && g->n ? acces_lire(db, g->acces, &a) : 0;
		if (rc < 0) {
			*echec_base = true;
			return nullptr;
		}
		bool ok = rc == 1 && a.verifie;
		if (rc == 1)
			acces_free(&a);
		if (!ok) {
			snprintf(buf, bl, "mode actif : le groupe %s n'a pas d'accès vérifié en lecture seule (accès, nom et serveurs requis)",
				 g->id);
			return buf;
		}
	}
	return nullptr;
}

/* PUT /api/v1/dns/repartition/settings */
void mh_h_c_seul_dns_repartition_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, MODE, JRN, GRP, CONF, DEF, NF };
	mh_field f[NF] = {[EN] = {.name = "allume", .type = MH_T_OPT_BOOL},
			  [MODE] = {.name = "mode", .type = MH_T_OPT_STR},
			  [JRN] = {.name = "journal_jours", .type = MH_T_OPT_I64},
			  [GRP] = {.name = "groupes", .type = MH_T_OPT_VALUEVEC},
			  [CONF] = {.name = "confirmation", .type = MH_T_OPT_STR},
			  [DEF] = {.name = "defauts", .type = MH_T_OPT_VALUEVEC}};
	if (mh_body_deny(c, "DnsRepartitionSettings", f, NF) != 0) {
		mh_user_free(&u);
		mh_db_release(c->app->db, db);
		return;
	}
	mh_dnsr_reglage ancien, g;
	bool ill, tx = false, verrou = false, base_ko;
	json_t *vanc = nullptr, *vdef = nullptr, *vnew = nullptr;
	char *txt = nullptr, err[320] = "";
	/* le réglage est lu et contrôlé (origine sauvegardée, accès) SOUS le verrou : rien ne change entre le contrôle
	 * et l'écriture */
	if (!verrou_prendre(c))
		goto out;
	verrou = true;
	if (reglage_lire(db, &ancien, &ill) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	g = ancien;
	/* 1. retours au défaut demandés */
	if (f[DEF].present) {
		const json_t *l = f[DEF].j;
		for (size_t i = 0; json_is_array(l) && i < json_array_size(l); i++) {
			const json_t *o = json_array_get(l, i), *ch = json_is_object(o) ? json_object_get(o, "champ") : nullptr,
				     *gr = json_is_object(o) ? json_object_get(o, "groupe") : nullptr;
			if (!json_is_object(o) || json_object_size(o) != (gr ? 2u : 1u) || !json_is_string(ch) ||
			    (gr && !json_is_string(gr)) ||
			    !mh_dnsr_defaut_champ(&g, gr ? json_string_value(gr) : nullptr, json_string_value(ch))) {
				mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
					     "defauts : [{champ, groupe (sauf allume, mode, journal_jours)}] avec un champ connu", 0);
				goto out;
			}
		}
		if (!json_is_array(l)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "defauts : liste attendue", 0);
			goto out;
		}
	}
	vdef = mh_dnsr_reglage_vers_json(&g);
	/* 2. valeurs données : on passe par le JSON pour garder une seule lecture, stricte */
	vnew = mh_dnsr_reglage_vers_json(&g);
	if (!vdef || !vnew) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (f[EN].present)
		json_object_set_new(vnew, "allume", json_boolean(f[EN].b));
	if (f[MODE].present)
		json_object_set_new(vnew, "mode", json_string(f[MODE].s));
	if (f[JRN].present)
		json_object_set_new(vnew, "journal_jours", json_integer(f[JRN].i));
	if (f[GRP].present)
		json_object_set(vnew, "groupes", f[GRP].j);
	if (!mh_dnsr_reglage_de_json(vnew, &g, err, sizeof err)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, err[0] ? err : "réglage invalide", 0);
		goto out;
	}
	base_ko = false;
	const char *ce = controler(db, &g, &base_ko, err, sizeof err);
	if (ce) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, ce, 0);
		goto out;
	}
	if (base_ko) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	/* un groupe qui a un état d'origine sauvegardé ne disparaît pas, et ne change ni de nom ni d'accès (donc ni de
	 * fournisseur ni de zone) : l'origine sauvegardée est celle de CE nom chez CE fournisseur ; le retour arrière
	 * la remettrait sinon sur un autre nom. D'abord le retour arrière. */
	for (size_t i = 0; i < ancien.ng; i++) {
		const mh_dnsr_groupe *gn = groupe_trouve(&g, ancien.g[i].id);
		if (gn && !strcmp(gn->nom_dns, ancien.g[i].nom_dns) && !strcmp(gn->acces, ancien.g[i].acces))
			continue;
		const char *v[1] = {ancien.g[i].id};
		PGresult *q = mh_q(db, "SELECT original IS NOT NULL FROM dns_repartition_etat WHERE groupe = $1", 1, v, nullptr);
		bool lu = mh_db_ok(q);
		bool garde = lu && PQntuples(q) == 1 && mh_db_bool(q, 0, 0);
		PQclear(q);
		if (!lu) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
		if (garde) {
			snprintf(err, sizeof err,
				 "groupe %s : l'enregistrement d'origine est sauvegardé ; le groupe ne se retire et ne change de nom, "
				 "d'accès ou de fournisseur qu'après son retour arrière (retour arrière d'abord)",
				 ancien.g[i].id);
			mh_api_error(c, MH_E_CONFLICT, nullptr, err, 0);
			goto out;
		}
	}
	/* le mode « actif » : confirmation explicite ET accès vérifié, à chaque passage vers « actif » */
	if (g.mode == MH_DNSR_ACTIF && (ancien.mode != MH_DNSR_ACTIF || (g.allume && !ancien.allume))) {
		if (!f[CONF].present || strcmp(f[CONF].s, CONFIRMATION_ACTIF) != 0 || f[CONF].len != strlen(CONFIRMATION_ACTIF)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "mode actif : confirmation explicite requise (champ « confirmation », texte donné par la page) ", 0);
			goto out;
		}
	}
	if (g.mode == MH_DNSR_ACTIF) {
		const char *e = actif_permis(db, &g, &base_ko, err, sizeof err);
		if (base_ko) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
		if (e && (ancien.mode != MH_DNSR_ACTIF || g.allume != ancien.allume || f[GRP].present)) {
			mh_api_error(c, MH_E_CONFLICT, nullptr, e, 0);
			goto out;
		}
	}
	json_t *vfin = mh_dnsr_reglage_vers_json(&g);
	txt = vfin ? json_dumps(vfin, JSON_COMPACT) : nullptr;
	vanc = mh_dnsr_reglage_vers_json(&ancien);
	if (!txt || !vanc) {
		json_decref(vfin);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (mh_db_begin(db) != 0) {
		json_decref(vfin);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	tx = true;
	bool ok = true, change = false;
	/* journal : les retours au défaut d'abord, puis le reste (chacun avec son ancienne et sa nouvelle valeur) */
	if (f[DEF].present) {
		ok = diff_objet(db, nullptr, u.id, "defaut", vanc, vdef, &change);
		for (size_t i = 0; ok && i < g.ng; i++) {
			json_t *ga = groupe_json(json_object_get(vanc, "groupes"), g.g[i].id);
			json_t *gn = groupe_json(json_object_get(vdef, "groupes"), g.g[i].id);
			if (ga && gn)
				ok = diff_objet(db, g.g[i].id, u.id, "defaut", ga, gn, &change);
		}
	}
	/* reste : général, puis groupe par groupe (par rapport à ce qui vient d'être réglé) */
	if (ok) {
		json_t *base = f[DEF].present ? vdef : vanc;
		ok = diff_objet(db, nullptr, u.id, "reglage", base, vfin, &change);
		json_t *gs = json_object_get(vfin, "groupes");
		json_t *gb = json_object_get(base, "groupes");
		for (size_t i = 0; ok && i < json_array_size(gs); i++) {
			json_t *gn = json_array_get(gs, i);
			const char *id = json_string_value(json_object_get(gn, "id"));
			json_t *ga = groupe_json(gb, id);
			if (ga)
				ok = diff_objet(db, id, u.id, "reglage", ga, gn, &change);
			else
				ok = journaliser(db, id, u.id, "reglage", nullptr, gn, "groupe créé");
		}
		for (size_t k = 0; ok && k < json_array_size(gb); k++) {
			json_t *ga = json_array_get(gb, k);
			if (!groupe_trouve(&g, json_string_value(json_object_get(ga, "id"))))
				ok = journaliser(db, json_string_value(json_object_get(ga, "id")), u.id, "reglage", ga, nullptr,
						 "groupe retiré");
		}
	}
	json_t *vfin2 = vfin;
	if (ok) {
		const char *v[2] = {CLE, txt};
		PGresult *r = mh_q(db,
				   "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
				   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
				   2, v, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (ok && change) {
		char ids[32];
		snprintf(ids, sizeof ids, "%" PRId64, u.id);
		const char *v[1] = {ids};
		PGresult *r = mh_q(db,
				   "INSERT INTO moderation_log (actor, action, target, details)"
				   " VALUES (NULLIF($1::bigint, 0), 'dns_repartition', 'reglage', '{}'::jsonb)",
				   1, v, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	/* éteindre : tout reste, mais l'état d'hystérésis repart de zéro ; l'original sauvegardé est gardé */
	if (ok && ancien.allume && !g.allume) {
		PGresult *r = mh_q(db, "UPDATE dns_repartition_etat SET etat = jsonb_set(jsonb_set(etat, '{serveurs}', '[]'::jsonb), '{a_publie}', 'false'::jsonb),"
				   " updated_at = now()", 0, nullptr, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	/* changement de mode (« blanc » <-> « actif ») : la liste retenue comme publiée ne vaut plus rien. À blanc, elle
	 * n'a été que simulée : la garder ferait croire qu'elle est chez le fournisseur, et le premier cycle actif ne
	 * le contacterait pas (ni lecture, ni sauvegarde de l'origine, ni écriture). Elle est vidée pour tous les
	 * groupes ; l'hystérésis, la suspension, l'origine sauvegardée et « pondere_publie » (qui fait défaire un équilibreur en
	 * revenant à la liste simple) sont gardés. */
	if (ok && ancien.mode != g.mode) {
		PGresult *r = mh_q(db,
				   "UPDATE dns_repartition_etat SET etat = jsonb_set(jsonb_set(etat, '{a_publie}', 'false'::jsonb),"
				   " '{serveurs}', COALESCE((SELECT jsonb_agg(s || '{\"publie\": false, \"pct\": 0}'::jsonb)"
				   " FROM jsonb_array_elements(etat->'serveurs') s), '[]'::jsonb)), updated_at = now()",
				   0, nullptr, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	/* un groupe dont un réglage change est recalculé et rediffé au prochain cycle (le TTL, par exemple, ne se
	 * pose que sur une différence) ; l'intervalle minimal entre deux changements reste dû */
	if (ok) {
		json_t *gnew = json_object_get(vfin2, "groupes"), *gold = json_object_get(vanc, "groupes");
		for (size_t i = 0; ok && i < json_array_size(gnew); i++) {
			json_t *gn = json_array_get(gnew, i);
			const char *id = json_string_value(json_object_get(gn, "id"));
			json_t *ga = id ? groupe_json(gold, id) : nullptr;
			if (!ga || json_equal(ga, gn))
				continue;
			const char *v[1] = {id};
			PGresult *r = mh_q(db,
					   "UPDATE dns_repartition_etat SET etat = jsonb_set(etat, '{a_publie}', 'false'::jsonb),"
					   " updated_at = now() WHERE groupe = $1",
					   1, v, nullptr);
			ok = mh_db_ok(r);
			PQclear(r);
		}
	}
	if (ok)
		ok = purger(db, g.journal_jours);
	json_decref(vfin2);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		tx = false;
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	tx = false;
	mh_info("dns dynamique : réglage modifié (%s, mode %s)", g.allume ? "allumé" : "éteint",
		g.mode == MH_DNSR_ACTIF ? "actif" : "à blanc");
	repondre_reglage(c, db);
out:
	if (tx)
		mh_db_rollback(db);
	if (verrou)
		pthread_mutex_unlock(&g_mu);
	free(txt);
	json_decref(vanc);
	json_decref(vdef);
	json_decref(vnew);
	mh_fields_free(f, NF);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ cycle */

/* Mesure d'un serveur d'après son rover de contrôle ; périmée ou absente : pas d'observation. */
static mh_dnsr_sante mesure(mh_db *db, const mh_dnsr_serveur *s, bool *perimee)
{
	*perimee = false;
	const char *v[1] = {s->sonde};
	PGresult *r = mh_q(db,
			   "SELECT state, COALESCE(EXTRACT(EPOCH FROM (now() - last_at))::bigint, -1), interval_s"
			   " FROM service_probes WHERE name = $1 AND enabled",
			   1, v, nullptr);
	mh_dnsr_sante o = MH_DNSR_SANS_MESURE;
	if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
		int64_t age = mh_db_i64(r, 0, 1), iv = mh_db_i64(r, 0, 2);
		const char *st = PQgetvalue(r, 0, 0);
		if (age < 0 || age > 3 * iv + 60)
			*perimee = true;
		else if (!strcmp(st, "ok"))
			o = MH_DNSR_OK;
		else if (!strcmp(st, "degraded"))
			o = MH_DNSR_DEGRADE;
		else if (!strcmp(st, "down"))
			o = MH_DNSR_PANNE;
	}
	PQclear(r);
	return o;
}

/* Adresse de base du fournisseur : jamais réglable en service ; seulement dans le binaire d'essai. */
static const char *base_essai(void)
{
#ifdef MH_DNS_ESSAI
	const char *b = getenv("MH_DNS_ESSAI_BASE");
	return b && *b ? b : nullptr;
#else
	return nullptr;
#endif
}

/* Serveur DNS du fournisseur : jamais réglable en service ; seulement dans le binaire d'essai (faux serveur DNS local,
 * pour prouver que la résolution du nom tombe sous l'échéance). */
static const char *resolveur_essai(void)
{
#ifdef MH_DNS_ESSAI
	const char *r = getenv("MH_DNS_ESSAI_RESOLVEUR");
	return r && *r ? r : nullptr;
#else
	return nullptr;
#endif
}

/* Échéance totale des appels au fournisseur pour un groupe : maintenant + echeance_s. */
static int64_t echeance_de(const mh_dnsr_groupe *g)
{
	return mh_dnsf_horloge_ms() + (int64_t)g->echeance_s * 1000;
}

/* Ouvre l'accès du coffre ; nullptr et le code d'échec dans *code. */
static json_t *coffre_ouvrir(mh_ctx *c, const acces_t *a, const char **code)
{
	mh_buf ident, plain;
	mh_buf_init(&ident, 0);
	mh_buf_init(&plain, 0);
	json_t *cred = nullptr;
	mh_buf_putf(&ident, "%s:%s:%s", a->id, a->provider, a->zone);
	if (mh_buf_failed(&ident) || mh_dns_open(c->app->cfg.jwt_secret, ident.data, a->sealed, strlen(a->sealed), &plain) != 0)
		*code = "vault_unavailable";
	else if (!(cred = mh_json_parse_serde(plain.data ? plain.data : "", plain.len)))
		*code = "invalid_credentials";
	if (plain.data)
		mh_wipe(plain.data, plain.len);
	mh_buf_free(&plain);
	mh_buf_free(&ident);
	return cred;
}

/* Origines du partage pondéré : un serveur, sa part. */
static void origines_de(const mh_dnsr_groupe *g, const mh_dnsr_liste *l, mh_dnsf_origine *o)
{
	for (size_t i = 0; i < l->n; i++) {
		snprintf(o[i].nom, sizeof o[i].nom, "%s", g->s[l->idx[i]].nom);
		snprintf(o[i].contenu, sizeof o[i].contenu, "%s", g->s[l->idx[i]].adresse);
		o[i].pct = l->pct[i];
	}
}

/* Texte rendu pour un code du fournisseur qui demande une explication à l'administrateur. */
static const char *explication_code(const char *code)
{
	if (!strcmp(code, "weighted_unsupported"))
		return "non pris en charge par ce fournisseur";
	if (!strcmp(code, "foreign_load_balancer"))
		return "un équilibreur de ce nom existe déjà et n'est pas celui du hub : rien n'est écrit";
	if (!strcmp(code, "apex_unsupported"))
		return "OVH : la racine de la zone n'est pas prise en charge (choisir un sous-domaine) : rien n'est écrit";
	if (!strcmp(code, "foreign_pool"))
		return "une réserve d'origines de ce nom existe déjà et n'a pas été créée par le hub : rien n'est écrit";
	return nullptr;
}

static void voulus_de(const mh_dnsr_groupe *g, const mh_dnsr_liste *l, mh_dnsf_voulu *v)
{
	for (size_t i = 0; i < l->n; i++) {
		snprintf(v[i].contenu, sizeof v[i].contenu, "%s", g->s[l->idx[i]].adresse);
		v[i].ttl = g->ttl_s;
	}
}

static void alerter(mh_db *db, const mh_dnsr_groupe *g, const mh_dnsr_etat *av, const mh_dnsr_etat *ap,
		    const mh_dnsr_resultat *r)
{
	if (!g->alertes)
		return;
	for (size_t i = 0; i < g->n; i++) {
		if (!av->s[i].connu || av->s[i].retenu == ap->s[i].retenu)
			continue;
		char cle[128], msg[200];
		snprintf(cle, sizeof cle, "dns-repartition:%s:%s", g->id, g->s[i].nom);
		if (ap->s[i].retenu == MH_DNSR_OK) {
			(void)mh_alert_resolve(db, cle);
			snprintf(msg, sizeof msg, "DNS %s : le serveur %s est rétabli", g->id, g->s[i].nom);
		} else {
			snprintf(msg, sizeof msg, "DNS %s : le serveur %s est %s", g->id, g->s[i].nom,
				 ap->s[i].retenu == MH_DNSR_PANNE ? "en panne (retiré de la réponse)" : "dégradé (poids réduit)");
			(void)mh_alert_raise(db, cle, ap->s[i].retenu == MH_DNSR_PANNE ? "critical" : "warning",
					     "dns_repartition", msg);
		}
		json_t *o = json_pack("{s:s, s:s}", "serveur", g->s[i].nom, "etat", mh_dnsr_sante_nom(av->s[i].retenu));
		json_t *n = json_pack("{s:s, s:s}", "serveur", g->s[i].nom, "etat", mh_dnsr_sante_nom(ap->s[i].retenu));
		(void)journaliser(db, g->id, 0, "alerte", o, n, msg);
		json_decref(o);
		json_decref(n);
	}
	char cle[128];
	snprintf(cle, sizeof cle, "dns-repartition:%s:tous-en-panne", g->id);
	if (r->tous_en_panne) {
		char msg[200];
		snprintf(msg, sizeof msg, "DNS %s : tous les serveurs sont en panne (%s)", g->id,
			 g->si_tous == MH_DNSR_TOUS ? "tous remis dans la réponse" : "dernier état gardé");
		if (mh_alert_raise(db, cle, "critical", "dns_repartition", msg))
			(void)journaliser(db, g->id, 0, "alerte", nullptr, nullptr, msg);
	} else {
		(void)mh_alert_resolve(db, cle);
	}
}

/* Un cycle pour un groupe ; rend le compte rendu (jamais nullptr). */
static json_t *cycle_groupe(mh_ctx *c, mh_db *db, const mh_dnsr_reglage *rg, const mh_dnsr_groupe *g, int64_t acteur)
{
	mh_dnsr_etat e, avant;
	json_t *orig = nullptr;
	if (etat_lire(db, g, &e, &orig) != 0)
		return json_pack("{s:s, s:s}", "groupe", g->id, "erreur", "base");
	avant = e;
	if (g->repartition == MH_DNSR_PONDERE && g->acces[0]) {
		/* défense en plus du refus à la saisie : l'accès a pu changer ; lecture en base seulement */
		acces_t a0;
		int rc0 = acces_lire(db, g->acces, &a0);
		bool ko = rc0 == 1 && !mh_dnsf_pondere_possible(a0.provider);
		if (rc0 == 1)
			acces_free(&a0);
		if (ko) {
			json_decref(orig);
			return json_pack("{s:s, s:s, s:s, s:b}", "groupe", g->id, "erreur", "weighted_unsupported", "message",
					 "non pris en charge par ce fournisseur", "ecrit", 0);
		}
	}
	mh_dnsr_sante obs[MH_DNSR_SERVEURS_MAX];
	size_t perimees = 0;
	for (size_t i = 0; i < g->n; i++) {
		bool p;
		obs[i] = mesure(db, &g->s[i], &p);
		perimees += p ? 1 : 0;
	}
	int64_t now = (int64_t)time(nullptr);
	mh_dnsr_resultat r;
	if (mh_dnsr_pas(g, obs, now, &e, &r) != 0) {
		json_decref(orig);
		return json_pack("{s:s, s:s}", "groupe", g->id, "erreur", "calcul");
	}
	json_t *rep = json_pack("{s:s, s:s, s:s, s:b, s:i, s:s}", "groupe", g->id, "mode",
				rg->mode == MH_DNSR_ACTIF ? "actif" : "blanc", "decision", mh_dnsr_decision_nom(r.d),
				"tous_en_panne", r.tous_en_panne, "mesures_perimees", (int)perimees, "mode_repartition",
				mh_dnsr_repart_nom(g->repartition));
	json_object_set_new(rep, "voulue", vue_liste(g, &r.voulue));
	json_object_set_new(rep, "ecrit", json_false());
	if (r.d == MH_DNSR_ATTENTE)
		json_object_set_new(rep, "reste_s", json_integer(r.reste_s));
	/* alertes de santé (avant l'écriture : un blocage de l'écriture ne les empêche pas) */
	alerter(db, g, &avant, &e, &r);
	if (r.d == MH_DNSR_ECRIRE) {
		json_t *pub = vue_publie(g, &e);
		json_t *vou = json_pack("{s:o}", "serveurs", vue_liste(g, &r.voulue));
		json_t *anc = json_pack("{s:o}", "serveurs", pub ? json_incref(pub) : json_array());
		if (rg->mode != MH_DNSR_ACTIF) {
			/* à blanc : on journalise ce que l'on ferait, on n'écrit rien, on ne contacte personne */
			(void)journaliser(db, g->id, acteur, "blanc", anc, vou, "à blanc : rien n'est écrit");
			mh_dnsr_valider(g, &e, &r.voulue, now);
		} else {
			const char *code = nullptr;
			acces_t a;
			int rc = acces_lire(db, g->acces, &a);
			json_t *cred = nullptr;
			if (rc < 0) {
				code = "base";
			} else if (rc == 0 || !a.verifie || !g->nom_dns[0] || !mh_dnsr_nom_dans_zone(g->nom_dns, a.zone)) {
				code = "acces_non_verifie";
			} else {
				cred = coffre_ouvrir(c, &a, &code);
			}
			/* échéance totale de ce groupe pour ce cycle : toutes les requêtes au fournisseur (lecture, écriture,
			 * rafraîchissement) s'arrêtent à « deadline_exceeded » une fois passée */
			mh_dnsf_acces ac = {.fournisseur = a.provider, .zone = a.zone, .base = base_essai(), .cred = cred,
					    .echeance_ms = echeance_de(g), .resolveur = resolveur_essai()};
			mh_dnsf_liste cur = {.n = 0};
			mh_dnsf_plan plan = {.n = 0};
			mh_dnsf_pondere_etat pe = {0};
			size_t faites = 0;
			const bool pondere = g->repartition == MH_DNSR_PONDERE;
			if (!code && cred) {
				/* 1. état d'origine : lu et sauvegardé AVANT le premier changement (sinon aucune écriture) */
				code = mh_dnsf_lire(&ac, g->nom_dns, &cur);
				/* partage pondéré, ou retour à la liste simple après une écriture pondérée (même interrompue :
				 * une réserve ou un équilibreur du hub a pu rester) : l'équilibreur et la réserve du hub sont lus
				 * aussi (jamais en liste simple ordinaire : aucune requête de plus) */
				const bool nettoyer = !pondere && (avant.pondere_publie || avant.pondere_touche) &&
						      mh_dnsf_pondere_possible(a.provider);
				if (!code && (pondere || nettoyer))
					code = mh_dnsf_lire_pondere(&ac, g->nom_dns, &pe);
				if (!code && !orig) {
					json_t *oj = mh_dnsf_liste_vers_json(&cur);
					if (!oj || !etat_ecrire(db, g, &avant) || !original_ecrire(db, g, oj))
						code = "sauvegarde_origine";
					else {
						orig = oj;
						oj = nullptr;
					}
					json_decref(oj);
				}
				/* 2. différence seulement */
				if (!code && pondere) {
					mh_dnsf_origine og[MH_DNSR_SERVEURS_MAX];
					origines_de(g, &r.voulue, og);
					code = mh_dnsf_plan_pondere(&cur, &pe, og, r.voulue.n, g->ttl_s, &plan);
				} else if (!code) {
					mh_dnsf_voulu vo[MH_DNSR_SERVEURS_MAX];
					voulus_de(g, &r.voulue, vo);
					code = mh_dnsf_plan_calculer(&cur, vo, r.voulue.n, false, &plan);
					if (!code && nettoyer)
						code = mh_dnsf_plan_nettoyage(&pe, &plan);
				}
				/* une écriture pondérée va être tentée : la trace est gardée AVANT (une coupure peut laisser une
				 * réserve ou un équilibreur du hub, que le retour arrière ou la liste simple devront supprimer) */
				bool op_pondere = false;
				for (size_t k = 0; k < plan.n; k++)
					op_pondere = op_pondere || plan.v[k].t >= MH_DNSF_POOL_CREER;
				/* OVH : une opération envoyée doit être suivie d'un rafraîchissement réussi ; s'il échoue, il
				 * est refait aux cycles suivants même quand il n'y a plus rien à changer */
				const bool ovh = !strcmp(a.provider, "ovh");
				bool trace = (op_pondere && !e.pondere_touche) || (ovh && plan.n && !e.rafraichir_du);
				e.pondere_touche = e.pondere_touche || op_pondere;
				e.rafraichir_du = e.rafraichir_du || (ovh && plan.n);
				plan.rafraichir = ovh && e.rafraichir_du;
				if (!code && trace && !etat_ecrire(db, g, &e))
					code = "base";
				if (!code && (plan.n || plan.rafraichir))
					code = mh_dnsf_appliquer(&ac, g->nom_dns, &plan, &faites);
				/* liste simple écrite avec le nettoyage : plus rien de pondéré chez le fournisseur */
				if (!code && nettoyer)
					e.pondere_touche = false;
				if (!code)
					e.rafraichir_du = false;
			}
			mh_dnsf_cred_effacer(cred);
			json_decref(cred);
			if (!code) {
				mh_dnsr_valider(g, &e, &r.voulue, now);
				json_object_set_new(rep, "ecrit", json_boolean(plan.n > 0));
				json_object_set_new(rep, "operations", mh_dnsf_plan_vers_json(&plan));
				if (plan.n) {
					char det[64];
					snprintf(det, sizeof det, "écrit : %zu opération(s)", plan.n);
					json_t *cj = mh_dnsf_liste_vers_json(&cur);
					json_t *anc2 = json_pack("{s:o, s:o}", "serveurs", pub ? json_incref(pub) : json_array(), "enregistrements",
								 cj ? cj : json_array());
					(void)journaliser(db, g->id, acteur, "ecriture", anc2, vou, det);
					json_decref(anc2);
				}
			} else {
				mh_dnsr_echec(&e, now);
				char det[200];
				const char *ex = explication_code(code);
				snprintf(det, sizeof det, "échec : %s%s%s%s (%zu/%zu opération(s) faites)", code, ex ? " (" : "",
					 ex ? ex : "", ex ? ")" : "", faites, plan.n);
				(void)journaliser(db, g->id, acteur, "ecriture", anc, vou, det);
				json_object_set_new(rep, "erreur", json_string(code));
				if (explication_code(code))
					json_object_set_new(rep, "message", json_string(explication_code(code)));
				if (g->alertes) {
					char cle[128];
					snprintf(cle, sizeof cle, "dns-repartition:%s:ecriture", g->id);
					(void)mh_alert_raise(db, cle, "warning", "dns_repartition", det);
				}
			}
			if (!code && g->alertes) {
				char cle[128];
				snprintf(cle, sizeof cle, "dns-repartition:%s:ecriture", g->id);
				(void)mh_alert_resolve(db, cle);
			}
			acces_free(&a);
		}
		json_decref(pub);
		json_decref(vou);
		json_decref(anc);
	} else if (r.d == MH_DNSR_GARDE || r.d == MH_DNSR_SUSPENDU) {
		/* rien à écrire ; l'alerte « tous en panne » a déjà été levée par alerter() */
	}
	if (!etat_ecrire(db, g, &e))
		json_object_set_new(rep, "erreur", json_string("base"));
	json_decref(orig);
	return rep;
}

/* POST /api/v1/dns/repartition/cycle */
void mh_h_c_seul_dns_repartition_cycle(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	mh_field f[1] = {{.name = "groupe", .type = MH_T_OPT_STR}};
	if (mh_body_deny(c, "DnsRepartitionCycle", f, 1) != 0) {
		mh_user_free(&u);
		mh_db_release(c->app->db, db);
		return;
	}
	mh_dnsr_reglage g;
	bool ill, verrou = false;
	if (!verrou_prendre(c))
		goto out;
	verrou = true;
	if (reglage_lire(db, &g, &ill) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (!g.allume) {
		/* éteint : rien ne part, ni vers le fournisseur ni vers les sondes */
		mh_resp_json(c, 200, json_pack("{s:b, s:b, s:[]}", "allume", 0, "unreadable", ill, "groupes"));
		goto out;
	}
	if (f[0].present && !groupe_trouve(&g, f[0].s)) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, "groupe inconnu", 0);
		goto out;
	}
	json_t *liste = json_array();
	for (size_t i = 0; liste && i < g.ng; i++)
		if (!f[0].present || !strcmp(g.g[i].id, f[0].s))
			json_array_append_new(liste, cycle_groupe(c, db, &g, &g.g[i], u.id));
	(void)purger(db, g.journal_jours);
	mh_resp_json(c, 200, json_pack("{s:b, s:s, s:o}", "allume", 1, "mode", g.mode == MH_DNSR_ACTIF ? "actif" : "blanc",
				       "groupes", liste ? liste : json_array()));
out:
	if (verrou)
		pthread_mutex_unlock(&g_mu);
	mh_fields_free(f, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ retour arrière, reprise */

/* POST /api/v1/dns/repartition/groups/{id}/revert {confirmation} */
void mh_h_c_seul_dns_repartition_retour(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	mh_field f[1] = {{.name = "confirmation", .type = MH_T_STR}};
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || mh_body_deny(c, "DnsRepartitionRetour", f, 1) != 0 || mh_nul_500(c, id, idl)) {
		mh_user_free(&u);
		mh_fields_free(f, 1);
		mh_db_release(c->app->db, db);
		return;
	}
	mh_dnsr_reglage rg;
	bool ill, verrou = false;
	json_t *orig = nullptr, *cred = nullptr;
	acces_t a = {0};
	mh_dnsr_etat e;
	const mh_dnsr_groupe *g;
	if (strcmp(f[0].s, CONFIRMATION_RETOUR) != 0 || f[0].len != strlen(CONFIRMATION_RETOUR)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "confirmation explicite requise", 0);
		goto out;
	}
	if (!verrou_prendre(c))
		goto out;
	verrou = true;
	if (reglage_lire(db, &rg, &ill) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	g = groupe_trouve(&rg, id);
	if (!g) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, "groupe inconnu", 0);
		goto out;
	}
	if (etat_lire(db, g, &e, &orig) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_dnsf_liste voulu;
	if (!orig || !mh_dnsf_liste_de_json(orig, &voulu)) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "aucun enregistrement d'origine sauvegardé : rien à rétablir", 0);
		goto out;
	}
	int rc = acces_lire(db, g->acces, &a);
	const char *code = nullptr;
	if (rc < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (rc == 0 || !g->nom_dns[0])
		code = "acces_inconnu";
	else
		cred = coffre_ouvrir(c, &a, &code);
	/* suspendre d'abord : le cycle ne doit pas défaire le retour */
	mh_dnsr_suspendre(&e, true);
	if (!etat_ecrire(db, g, &e)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_dnsf_liste cur = {.n = 0};
	mh_dnsf_plan plan = {.n = 0};
	size_t faites = 0;
	mh_dnsf_acces ac = {.fournisseur = a.provider, .zone = a.zone, .base = base_essai(), .cred = cred,
			    .echeance_ms = echeance_de(g), .resolveur = resolveur_essai()};
	if (!code) {
		code = mh_dnsf_lire(&ac, g->nom_dns, &cur);
		if (!code) {
			mh_dnsf_voulu vo[MH_DNSF_ENR_MAX];
			for (size_t i = 0; i < voulu.n; i++) {
				snprintf(vo[i].contenu, sizeof vo[i].contenu, "%s", voulu.v[i].contenu);
				vo[i].ttl = voulu.v[i].ttl;
			}
			code = mh_dnsf_plan_calculer(&cur, vo, voulu.n, true, &plan);
		}
		/* une écriture pondérée avait été faite ou tentée (même interrompue : réserve créée, équilibreur pas
		 * encore, ou l'inverse) : les enregistrements d'origine d'abord, puis l'équilibreur et la réserve du hub,
		 * relus chez le fournisseur, sont supprimés s'ils existent */
		if (!code && (e.pondere_publie || e.pondere_touche) && mh_dnsf_pondere_possible(a.provider)) {
			mh_dnsf_pondere_etat pe = {0};
			code = mh_dnsf_lire_pondere(&ac, g->nom_dns, &pe);
			if (!code)
				code = mh_dnsf_plan_nettoyage(&pe, &plan);
		}
		/* OVH : rafraîchissement à refaire (échec précédent) ou dû après ces opérations, gardé AVANT l'envoi */
		if (!code && !strcmp(a.provider, "ovh")) {
			bool trace = plan.n && !e.rafraichir_du;
			e.rafraichir_du = e.rafraichir_du || plan.n;
			plan.rafraichir = e.rafraichir_du;
			if (trace && !etat_ecrire(db, g, &e))
				code = "base";
		}
		if (!code && (plan.n || plan.rafraichir))
			code = mh_dnsf_appliquer(&ac, g->nom_dns, &plan, &faites);
	}
	json_t *ancj = mh_dnsf_liste_vers_json(&cur);
	json_t *anc = json_pack("{s:o}", "enregistrements", ancj ? ancj : json_array());
	json_t *nouv = json_pack("{s:O}", "enregistrements", orig);
	char det[120];
	if (code)
		snprintf(det, sizeof det, "retour arrière : échec : %s (%zu/%zu opération(s) faites) ; groupe suspendu", code, faites, plan.n);
	else
		snprintf(det, sizeof det, "retour arrière fait : %zu opération(s) ; groupe suspendu", plan.n);
	(void)journaliser(db, g->id, u.id, "retour", anc, nouv, det);
	json_decref(anc);
	json_decref(nouv);
	if (!code) {
		/* rétabli : l'original n'a plus lieu d'être gardé, l'état de publication est oublié */
		mh_dnsr_etat n;
		mh_dnsr_etat_init(&n);
		mh_dnsr_suspendre(&n, true);
		(void)etat_ecrire(db, g, &n);
		(void)original_ecrire(db, g, nullptr);
		mh_resp_json(c, 200, json_pack("{s:b, s:b, s:i}", "reverted", 1, "suspended", 1, "operations", (int)plan.n));
	} else {
		mh_resp_json(c, 502, json_pack("{s:b, s:b, s:s}", "reverted", 0, "suspended", 1, "error", code));
	}
out:
	if (verrou)
		pthread_mutex_unlock(&g_mu);
	mh_dnsf_cred_effacer(cred);
	json_decref(cred);
	json_decref(orig);
	acces_free(&a);
	mh_fields_free(f, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/dns/repartition/groups/{id}/resume */
void mh_h_c_seul_dns_repartition_reprise(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	mh_dnsr_reglage rg;
	bool ill, verrou = false;
	const mh_dnsr_groupe *g;
	if (!id || mh_nul_500(c, id, idl))
		goto out;
	if (!verrou_prendre(c))
		goto out;
	verrou = true;
	int rl = reglage_lire(db, &rg, &ill);
	if (rl != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (!(g = groupe_trouve(&rg, id))) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, "groupe inconnu", 0);
		goto out;
	}
	mh_dnsr_etat e;
	int rc = etat_lire(db, g, &e, nullptr);
	if (rc == 0 && e.suspendu) {
		mh_dnsr_suspendre(&e, false);
		(void)etat_ecrire(db, g, &e);
		(void)journaliser(db, g->id, u.id, "reprise", nullptr, nullptr, "suspension levée");
	}
	if (rc != 0)
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	else
		mh_resp_json(c, 200, json_pack("{s:b}", "suspended", 0));
out:
	if (verrou)
		pthread_mutex_unlock(&g_mu);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------------------------------ état et journal */

/* GET /api/v1/dns/repartition/status */
void mh_h_c_seul_dns_repartition_etat(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	mh_dnsr_reglage rg;
	bool ill;
	if (reglage_lire(db, &rg, &ill) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	json_t *gs = json_array();
	int64_t now = (int64_t)time(nullptr);
	for (size_t i = 0; gs && i < rg.ng; i++) {
		const mh_dnsr_groupe *g = &rg.g[i];
		mh_dnsr_etat e;
		json_t *orig = nullptr;
		if (etat_lire(db, g, &e, &orig) != 0) {
			json_decref(gs);
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
		json_t *sv = json_array();
		for (size_t k = 0; sv && k < g->n; k++)
			json_array_append_new(sv, json_pack("{s:s, s:s, s:s, s:b, s:s, s:I, s:I, s:b, s:i}", "nom", g->s[k].nom,
							    "adresse", g->s[k].adresse, "retenu",
							    e.s[k].connu ? mh_dnsr_sante_nom(e.s[k].retenu) : "sans_mesure", "connu",
							    e.s[k].connu, "role",
							    g->s[k].role == MH_DNSR_PRINCIPAL    ? "principal"
							    : g->s[k].role == MH_DNSR_SECONDAIRE ? "secondaire"
												 : "secours",
							    "pire", (json_int_t)e.s[k].pire, "mieux", (json_int_t)e.s[k].mieux, "publie", e.s[k].publie,
							    "poids_effectif", (int)(e.s[k].connu ? mh_dnsr_poids_effectif(g, k, e.s[k].retenu) : 0)));
		for (size_t k = 0; sv && g->repartition == MH_DNSR_PONDERE && k < json_array_size(sv); k++)
			json_object_set_new(json_array_get(sv, k), "pct", json_integer(e.s[k].publie ? e.s[k].pct : 0));
		int64_t reste = e.dernier_changement > 0 ? (int64_t)g->intervalle_s - (now - e.dernier_changement) : 0;
		json_t *go = json_pack("{s:s, s:o, s:o, s:b, s:b, s:I, s:I, s:b}", "id", g->id, "serveurs", sv ? sv : json_array(),
				       "publie", vue_publie(g, &e), "a_publie", e.a_publie, "suspendu", e.suspendu,
				       "dernier_changement", (json_int_t)e.dernier_changement, "prochain_changement_dans_s",
				       (json_int_t)(reste > 0 ? reste : 0), "origine_sauvegardee", orig != nullptr);
		if (go) {
			json_object_set_new(go, "mode_repartition", json_string(mh_dnsr_repart_nom(g->repartition)));
			json_object_set_new(go, "pondere_publie", json_boolean(e.pondere_publie));
		}
		json_decref(orig);
		if (!go || json_array_append_new(gs, go) != 0) {
			json_decref(gs);
			gs = nullptr;
		}
	}
	if (!gs)
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	else
		mh_resp_json(c, 200, json_pack("{s:b, s:s, s:b, s:o}", "allume", rg.allume, "mode",
					       rg.mode == MH_DNSR_ACTIF ? "actif" : "blanc", "unreadable", ill, "groupes", gs));
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/dns/repartition/journal?limit=1..500 */
void mh_h_c_seul_dns_repartition_journal(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "limit", .type = MH_Q_I64}};
	if (mh_query(c, q, 1) != 0)
		goto out;
	int64_t lim = q[0].present ? q[0].i : 100;
	if (lim < 1 || lim > 500) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "limit : de 1 à 500", 0);
		goto out;
	}
	char l[32];
	mh_i64s(lim, l);
	const char *v[1] = {l};
	PGresult *r = mh_q(db,
			   "SELECT COALESCE(jsonb_agg(to_jsonb(t) ORDER BY t.id DESC), '[]'::jsonb) FROM ("
			   " SELECT id, to_char(at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS at, groupe,"
			   " acteur, genre, ancien, nouveau, detail FROM dns_repartition_journal ORDER BY id DESC LIMIT $1::bigint) t",
			   1, v, nullptr);
	json_t *j = mh_json_cell(c, r);
	if (j)
		mh_resp_json(c, 200, json_pack("{s:o}", "journal", j));
out:
	mh_qfields_free(q, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
