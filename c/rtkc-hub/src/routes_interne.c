/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Page Vigie « Alertes › À faire » et causes des pannes, PROPRES AU HUB C (routes « c_seul:: » ; le hub Rust répond
 * 404) : docs/hub-c/ia-interne.md. La lecture, le rangement et les causes sont dans interne_lecture.c ; ce fichier
 * écrit les réponses.
 *
 *   GET /api/v1/ia-interne/a-faire   tout compte connecté. Un propriétaire : les alertes de ses bases,
 *       comme /api/v1/alerts. Un compte IA est refusé (garde.c, liste fermée).
 *
 *   GET /api/v1/ia-interne/causes[?mountpoint=BASE]   tout compte connecté ; un propriétaire : ses bases. La cause de
 *       chaque base en panne (Accueil), ou d'une base quel que soit son état (sa fiche). 404 : base inconnue, ou
 *       d'un autre.
 *       {calcule_le, items [{mountpoint, constat, trajet, valable_s, causes}]} (interne_causes.h)
 *
 *   GET /api/v1/agent/brief : `causes` ajoutées à chaque base du résumé (mh_interne_apres).
 *
 * LECTURE SEULE, et prouvée par PostgreSQL : une transaction « READ ONLY », un seul instantané. Rien
 * n'est gardé, rien n'est envoyé. « J'ai vu » passe par POST /api/v1/alerts/{id}/ack, une alerte à la fois.
 *
 * La réponse porte des codes et des nombres ; les phrases, en français et en anglais, sont dans
 * vigie/a-faire.js. Les textes venus d'ailleurs (nom d'une base, message) passent par mh_interne_citer.
 * D'une alerte de sécurité ne sortent que sa sorte, son niveau et son âge : ni clé, ni message, ni adresse.
 *
 *   calcule_le       heure du hub, UTC
 *   suivies          bases actives, dégradées ou en quarantaine de tout le hub (règle de panne de groupe)
 *   mes_bases        celles que ce compte voit
 *   alertes          alertes ouvertes que ce compte voit
 *   suggest_summary (administrateur seulement) réglages du détail encore absents
 *   dossiers_ouverts, a_voir  (pas encore vus)
 *   vus_en_cours     dossiers déjà vus où des rovers sont encore touchés, ou la machine en danger. Sans la sécurité :
 *                    le hub ne ferme jamais ces alertes, elles ne disent pas si l'attaque dure encore
 *   peut_acquitter   opérateur ou administrateur
 *   escalade         null, ou {allumee, delai_min, critiques_seules} pour l'équipe
 *   fiches           fiches d'incident que ce hub sert (GET /manuel/incidents/{fiche})
 *   dossiers         les dossiers montrés, dans l'ordre : {sorte, famille, classe, niveau, devant (« masque » :
 *                    le suivant n'est pas montré), vu, vu_par et vu_s (dernier « J'ai vu » ; null et -1 sans), proche,
 *                    depuis_s, n_alertes, n_non_vues, n_bases, bases [{nom, ident}],
 *                    formes [{forme, n}] (la première donne le titre),
 *                    cause {cause, certitude, precision, preuves, manque} (interne_causes.h),
 *                    alertes [{id, forme, niveau, ouverte_s, vue, deuxieme, base, message, cle}]}
 *     message        sans la cause générale que son auteur y a mise : une seule cause est dite, celle du dossier
 *     deuxieme       message à la deuxième personne (escalade), pour l'équipe : null s'il ne concerne pas cette
 *                    alerte, {fait: vrai, s: parti il y a}, ou {fait: faux, s: dans combien de temps, 0 : en retard}
 *   autres           [{famille, n}] : dossiers ouverts non montrés
 *   sans_alerte      ce que les mesures disent sans qu'aucune alerte soit ouverte : [cause + n_bases], pour l'équipe
 *   proches          null, ou {n, s} : bases tombées ensemble sans faire une panne de groupe
 *   revenus, n_revenus  alertes refermées depuis 24 h, sans la famille « demandes » (une décision, pas une panne)
 *   rien, n_rien
 *   pas_vu           [{code, n, sur}] : ce que cette page n'a pas pu voir
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alertes_escalade_db.h"
#include "comptes.h"
#include "conservation_db.h"
#include "db.h"
#include "interne_lecture.h"
#include "interne_texte.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "statics.h"

#include "mh_common.h"

void mh_h_c_seul_ia_interne_a_faire(mh_ctx *c);
void mh_h_c_seul_ia_interne_causes(mh_ctx *c);
void mh_interne_apres(mh_ctx *c, const mh_route *r);

/* Ce qu'elle montre au plus. « J'ai vu » ne porte que sur les alertes montrées. */
enum { ALERTES_MONTREES = 200, BASES_MONTREES = 30, REVENUS_MONTRES = 20, RIEN_MONTRES = 30 };
/* Une base est nommée en entier (mh_valid_mountpoint : 100 octets au plus), sinon son lien mène ailleurs. */
enum { BASE_MAX = 100, NOM_MAX = 60, MESSAGE_MAX = 240 };
/* Au-delà, une mesure n'est plus d'actualité. */
enum { SURVEILLANCE_S = 600, MACHINE_S = 600 };

static json_t *citer(const char *s, size_t n, size_t max)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	json_t *v = mh_interne_citer(s, n, max, &b) == 0 ? json_stringn(b.data ? b.data : "", b.len) : nullptr;
	mh_buf_free(&b);
	return v;
}

static json_t *cite(const char *s, size_t max)
{
	return citer(s, strlen(s), max);
}

/* Ce que la réponse demande en plus de la lecture : le réglage de la deuxième personne, éteint pour un propriétaire
 * (elle ne le concerne pas), et tout le réseau, d'où viennent les causes. Un propriétaire ne lit que ses alertes ; la
 * cause, elle, se cherche avec toutes : sinon il lirait « Station coupée » là où l'équipe lit « panne de groupe ». */
/* Numéros de session destinés aux liens vers Rovers. */
enum { MOBILES_MONTRES = 6 };
typedef struct {
	size_t n;
	int64_t id[MOBILES_MONTRES];
} mobiles;

static void ajouter_mobile(mobiles *m, int64_t id)
{
	if (m->n < MOBILES_MONTRES)
		m->id[m->n] = id;
	m->n++;
}

static json_t *mobiles_json(const mobiles *m)
{
	json_t *v = json_array();
	for (size_t i = 0; i < m->n && i < MOBILES_MONTRES; i++) {
		char id[32];
		mh_i64s(m->id[i], id);
		json_array_append_new(v, json_string(id));
	}
	return v;
}

typedef struct {
	mh_escalade escalade;
	mobiles total, *par_base;
	int64_t dernier_s;
	const mh_interne_lecture *reseau;
} suite;

/* Comme la fiche de base, une session compte pour le montage servi et le montage virtuel.
 * Le total du caster ne la compte qu’une fois. Ni identité, ni position, ni historique de mobile. */
static bool lire_sessions(mh_db *db, const mh_interne_lecture *l, suite *s)
{
	s->par_base = calloc(l->nb + 1, sizeof *s->par_base);
	if (!s->par_base)
		return false;
	s->dernier_s = -1;
	for (size_t i = 0; i < l->nb; i++)
		if (l->v[i].recues && (s->dernier_s < 0 || l->m[i].reception_s.v < s->dernier_s))
			s->dernier_s = l->m[i].reception_s.v;
	PGresult *r = mh_q(db, "SELECT mountpoint, virtual_mountpoint, id FROM sessions "
			       "WHERE ended_at IS NULL AND kind = 'client' ORDER BY id", 0, nullptr, nullptr);
	bool ok = mh_interne_lue(r, "sessions des dossiers");
	for (int i = 0; ok && i < PQntuples(r); i++) {
		size_t b = mh_interne_lecture_base(l, PQgetvalue(r, i, 0));
		size_t v = mh_interne_lecture_base(l, PQgetvalue(r, i, 1));
		int64_t id = mh_db_i64(r, i, 2);
		ajouter_mobile(&s->total, id);
		if (b < l->nb)
			ajouter_mobile(&s->par_base[b], id);
		if (v != b && v < l->nb)
			ajouter_mobile(&s->par_base[v], id);
	}
	PQclear(r);
	return ok;
}

/* Même instantané que les alertes, mêmes limites d’affichage. Une connexion ouverte ne prouve
 * pas la réception. Le dernier témoin du réseau entier n’est pertinent que pour le caster. */
static json_t *continuite_json(const mh_interne_lecture *l, const suite *s, const mh_interne_dossier *d)
{
	if (l->owner || d->sorte == MH_ITN_S_SECURITE)
		return json_null();
	json_t *v = json_array();
	for (size_t i = 0; i < d->n_bases && i < BASES_MONTREES; i++) {
		size_t b = mh_interne_lecture_base(l, d->bases[i]);
		if (b >= l->nb)
			continue;
		mh_interne_nombre age = l->m[b].reception_s;
		json_array_append_new(v, json_pack("{s:o, s:I, s:I, s:I, s:b, s:o}", "nom", cite(l->b[b].nom, BASE_MAX),
						   "sessions", (json_int_t)s->par_base[b].n, "vue_s", (json_int_t)l->b[b].vue_s,
						   "mesure_s", (json_int_t)(age.la ? age.v : -1), "recues", l->v[b].recues,
						   "mobiles", mobiles_json(&s->par_base[b])));
	}
	bool caster = d->sorte == MH_ITN_S_CASTER;
	for (size_t j = 0; j < d->n_alertes && !caster; j++) {
		const char *cle = l->a[d->alertes[j]].cle;
		caster = !strcmp(cle, "host:container:caster") || !strcmp(cle, "hub:poller");
	}
	return json_pack("{s:o, s:i, s:I, s:I, s:o}", "bases", v, "frais_s", MH_ITN_FRAIS_S,
			 "sessions", caster ? (json_int_t)s->total.n : (json_int_t)-1,
			 "reseau_s", (json_int_t)(caster ? s->dernier_s : -1), "mobiles", caster ? mobiles_json(&s->total) : json_array());
}

/* ---- la réponse ---- */

static json_t *base_json(const mh_interne_lecture *l, const char *nom)
{
	size_t b = mh_interne_lecture_base(l, nom);
	return json_pack("{s:o, s:o}", "nom", cite(nom, BASE_MAX), "ident", cite(b < l->nb ? l->v[b].ident : "", NOM_MAX));
}

static json_t *bases_json(const mh_interne_lecture *l, const mh_interne_dossier *d)
{
	json_t *out = json_array();
	for (size_t i = 0; i < d->n_bases && i < BASES_MONTREES; i++)
		json_array_append_new(out, base_json(l, d->bases[i]));
	return out;
}

/* Une ligne de la liste d'un dossier. */
typedef struct {
	const mh_interne_alerte *a;
	const mh_interne_regle *r;
	size_t rang;
	mh_interne_niveau niveau;
} ligne;

/* Pas encore vue, puis la plus grave, puis la plus ancienne : ce qui n'est pas montré est ce qui presse le moins. */
static int par_urgence(const void *pa, const void *pb)
{
	const ligne *a = pa, *b = pb;
	if (a->a->vue != b->a->vue)
		return a->a->vue ? 1 : -1;
	if (a->niveau != b->niveau)
		return a->niveau > b->niveau ? -1 : 1;
	if (a->a->ouverte_s != b->a->ouverte_s)
		return a->a->ouverte_s > b->a->ouverte_s ? -1 : 1;
	return (a->a->id > b->a->id) - (a->a->id < b->a->id);
}

typedef struct {
	const mh_interne_regle *r;
	mh_interne_classe classe;
	mh_interne_niveau niveau;
	size_t n;
} forme;

/* La forme qui donne son titre au dossier d'abord : la plus urgente, puis l'ordre de la table des règles. */
static int par_poids(const void *pa, const void *pb)
{
	const forme *a = pa, *b = pb;
	if (a->classe != b->classe)
		return a->classe < b->classe ? -1 : 1;
	if (a->niveau != b->niveau)
		return a->niveau > b->niveau ? -1 : 1;
	bool ca = mh_interne_regle_connue(a->r), cb = mh_interne_regle_connue(b->r);
	if (ca != cb)
		return ca ? -1 : 1;
	return ca ? (a->r > b->r) - (a->r < b->r) : 0;
}

/* Sortes des alertes `v`, avec leur nombre. */
static json_t *formes_json(const ligne *v, size_t n)
{
	size_t total, k = 0;
	(void)mh_interne_regles(&total);
	forme *f = calloc(total + 2, sizeof *f); /* + les deux règles de repli */
	if (!f)
		return nullptr;
	for (size_t i = 0; i < n; i++) {
		size_t j = 0;
		while (j < k && f[j].r != v[i].r)
			j++;
		if (j == k)
			f[k++] = (forme){.r = v[i].r, .classe = MH_ITN_CLASSES, .niveau = MH_ITN_N_INFO};
		mh_interne_classe classe = mh_interne_classe_de(v[i].r, v[i].niveau);
		if (classe < f[j].classe)
			f[j].classe = classe;
		if (v[i].niveau > f[j].niveau)
			f[j].niveau = v[i].niveau;
		f[j].n++;
	}
	if (k)
		qsort(f, k, sizeof *f, par_poids);
	json_t *out = json_array();
	for (size_t j = 0; j < k; j++)
		json_array_append_new(out, json_pack("{s:s, s:I}", "forme", f[j].r->forme, "n", (json_int_t)f[j].n));
	free(f);
	return out;
}

/* Le message à la deuxième personne : parti, encore à venir, ou sans objet. Un message parti ne se rattrape pas ;
 * celui à venir ne partira pas si l'alerte est acquittée avant. */
static json_t *deuxieme_json(const mh_interne_lecture *l, const suite *s, const ligne *x)
{
	int rang = (int)x->rang;
	if (l->owner || x->a->fermee_s != MH_ITN_ABSENT)
		return json_null();
	if (!PQgetisnull(l->ra, rang, MH_ITN_COL_DEUXIEME))
		return json_pack("{s:b, s:I}", "fait", true, "s", (json_int_t)mh_interne_age(l->ra, rang, MH_ITN_COL_DEUXIEME));
	if (!mh_escalade_due(&s->escalade, x->a->niveau, false, x->a->vue, false, INT64_MAX))
		return json_null();
	int64_t reste = (int64_t)s->escalade.delai_min * 60 - mh_interne_age(l->ra, rang, MH_ITN_COL_NIVEAU_S);
	return json_pack("{s:b, s:I}", "fait", false, "s", (json_int_t)(reste > 0 ? reste : 0));
}

static json_t *alerte_json(const mh_interne_lecture *l, const suite *s, const ligne *x)
{
	json_t *o = json_pack("{s:I, s:s, s:s, s:I, s:b, s:o}", "id", (json_int_t)x->a->id, "forme", x->r->forme, "niveau",
			      mh_interne_niveau_str(x->niveau), "ouverte_s", (json_int_t)x->a->ouverte_s, "vue", x->a->vue,
			      "deuxieme", deuxieme_json(l, s, x));
	if (!o || x->r->famille == MH_ITN_F_SECURITE)
		return o;
	/* La clé n'apprend rien quand la sorte est connue ; sinon, c'est tout ce qu'on a. */
	const char *m = l->messages[x->rang];
	if (json_object_set_new(o, "base", cite(x->a->base ? x->a->base : "", BASE_MAX)) != 0 ||
	    json_object_set_new(o, "message", citer(m, mh_interne_sans_cause(x->r, m), MESSAGE_MAX)) != 0 ||
	    (!mh_interne_regle_connue(x->r) && json_object_set_new(o, "cle", cite(x->a->cle, NOM_MAX)) != 0)) {
		json_decref(o);
		return nullptr;
	}
	return o;
}

/* Les alertes d'un dossier : les ouvertes, ou toutes s'il est revenu. Rend leur nombre. */
static size_t lignes_de(const mh_interne_lecture *l, const mh_interne_dossier *d, ligne *v)
{
	size_t n = 0;
	for (size_t i = 0; i < d->n_alertes; i++) {
		size_t rang = d->alertes[i];
		const mh_interne_alerte *a = &l->a[rang];
		if (!d->revenu && a->fermee_s != MH_ITN_ABSENT)
			continue;
		v[n++] = (ligne){.a = a, .r = mh_interne_regle_de(a->cle), .rang = rang, .niveau = mh_interne_niveau_de(a->niveau)};
	}
	return n;
}

/* La cause du dossier qui contient l'alerte la plus ancienne de celui-ci, cherchée dans tout le réseau. */
static json_t *cause_json(const mh_interne_lecture *l, const suite *s, const mh_interne_dossier *d)
{
	const mh_interne_cause *c = l == s->reseau ? &l->c.dossiers[d - l->d.v]
						   : mh_interne_cause_alerte(s->reseau, l->a[d->alertes[0]].id);
	return mh_interne_cause_json(c ? c : &l->c.dossiers[d - l->d.v], l->owner != nullptr);
}

/* `devant` compare au dossier suivant ; s'il n'est pas montré, la page le dit au lieu de comparer. */
static json_t *dossier_json(const mh_interne_lecture *l, const suite *s, const mh_interne_dossier *d, ligne *v, bool suivant_masque)
{
	size_t n = lignes_de(l, d, v);
	json_t *formes = formes_json(v, n), *alertes = json_array();
	if (n)
		qsort(v, n, sizeof *v, par_urgence);
	const ligne *dernier = nullptr; /* « J'ai vu » le plus récent */
	for (size_t i = 0; i < n; i++) {
		if (i < ALERTES_MONTREES)
			json_array_append_new(alertes, alerte_json(l, s, &v[i]));
		if (v[i].a->vue && (!dernier || v[i].a->vue_s < dernier->a->vue_s))
			dernier = &v[i];
	}
	json_t *par = dernier ? cite(PQgetvalue(l->ra, (int)dernier->rang, MH_ITN_COL_PAR), NOM_MAX) : json_null();
	return json_pack("{s:s, s:s, s:s, s:s, s:s, s:b, s:o, s:I, s:b, s:I, s:I, s:I, s:I, s:o, s:o, s:o, s:o, s:o}", "sorte",
			 mh_interne_sorte_str(d->sorte), "famille", mh_interne_famille_str(d->famille), "classe",
			 mh_interne_classe_str(d->classe), "niveau", mh_interne_niveau_str(d->niveau), "devant",
			 suivant_masque ? "masque" : mh_interne_devant_str(d->devant), "vu", d->vu, "vu_par", par, "vu_s",
			 (json_int_t)(dernier ? dernier->a->vue_s : -1), "proche", d->proche, "depuis_s",
			 (json_int_t)d->depuis_s, "n_alertes", (json_int_t)n, "n_non_vues", (json_int_t)d->n_non_vues, "n_bases",
			 (json_int_t)d->n_bases, "bases", bases_json(l, d), "formes", formes, "alertes", alertes, "cause",
			 cause_json(l, s, d), "continuite", continuite_json(l, s, d));
}

static json_t *revenu_json(const mh_interne_lecture *l, const suite *s, const mh_interne_dossier *d, ligne *v)
{
	size_t n = lignes_de(l, d, v);
	int64_t ferme = MH_ITN_ABSENT;
	for (size_t i = 0; i < n; i++)
		if (ferme == MH_ITN_ABSENT || v[i].a->fermee_s < ferme)
			ferme = v[i].a->fermee_s;
	return json_pack("{s:s, s:I, s:I, s:o, s:o, s:o}", "sorte", mh_interne_sorte_str(d->sorte), "ferme_s", (json_int_t)ferme,
			 "n_bases", (json_int_t)d->n_bases, "bases", bases_json(l, d), "formes", formes_json(v, n), "cause",
			 cause_json(l, s, d));
}

/* `n` et `sur` valent -1 quand ils n'ont pas de sens. */
static void pas_vu(json_t *l, const char *code, int64_t n, int64_t sur)
{
	json_array_append_new(l, json_pack("{s:s, s:I, s:I}", "code", code, "n", (json_int_t)n, "sur", (json_int_t)sur));
}

/* Ce que cette page n'a pas pu voir. Les deux derniers sont toujours vrais. */
static json_t *pas_vu_json(const mh_interne_lecture *l, bool equipe, int64_t mes_bases)
{
	json_t *p = json_array();
	int64_t total = l->alertes_ouvertes, lues = 0, sans_position = 0, sans_qualite = 0, sans_station = 0;
	bool qc_arrete = false;
	for (size_t i = 0; i < l->n; i++) {
		if (l->a[i].fermee_s != MH_ITN_ABSENT)
			continue;
		lues++;
		qc_arrete |= !strcmp(l->a[i].cle, "hub:qc_stalled") || !strcmp(l->a[i].cle, "host:container:qc");
	}
	for (size_t i = 0; i < l->nb; i++) {
		if (!l->v[i].suivie)
			continue;
		sans_position += !l->v[i].position_mesuree;
		sans_qualite += !l->v[i].qualite;
		sans_station += !l->v[i].station;
	}
	if (total > lues)
		pas_vu(p, "alertes_coupees", total - lues, total);
	if (!equipe)
		pas_vu(p, "reseau", -1, -1);
	int64_t surv = l->surveillance_s, machine = l->machine_s, demarre_s = l->demarre_s, suivies = l->hub.bases_suivies;
	if (equipe && !l->mh.surveillance)
		pas_vu(p, "surveillance_eteinte", -1, -1);
	else if (equipe && suivies > 0 && (surv == MH_ITN_ABSENT || surv > SURVEILLANCE_S) &&
		 (demarre_s == MH_ITN_ABSENT || demarre_s > SURVEILLANCE_S))
		pas_vu(p, "surveillance_arretee", -1, -1);
	if (qc_arrete)
		pas_vu(p, "qualite_arretee", -1, -1);
	if (sans_qualite)
		pas_vu(p, "qualite", sans_qualite, mes_bases);
	if (sans_position)
		pas_vu(p, "position", sans_position, mes_bases);
	if (sans_station)
		pas_vu(p, "stations", sans_station, mes_bases);
	if (equipe && (machine == MH_ITN_ABSENT || machine > MACHINE_S))
		pas_vu(p, "machine", -1, -1);
	pas_vu(p, "sans_alerte", -1, -1);
	pas_vu(p, "panne_totale", -1, -1);
	return p;
}

static json_t *repondre(const mh_interne_lecture *l, const suite *s, const mh_user *u, json_t *escalade)
{
	const mh_interne_dossiers *d = &l->d;
	ligne *v = calloc(l->n + 1, sizeof *v);
	json_t *dossiers = json_array(), *autres = json_array(), *revenus = json_array(), *rien = json_array();
	size_t a_voir = 0, vus_en_cours = 0, n_revenus = 0;
	int64_t mes_bases = 0;
	for (size_t i = 0; v && i < d->n; i++) {
		const mh_interne_dossier *x = &d->v[i];
		a_voir += !x->revenu && !x->vu;
		vus_en_cours += !x->revenu && x->vu && x->classe <= MH_ITN_C_RISQUE && x->famille != MH_ITN_F_SECURITE;
		if (x->montre)
			json_array_append_new(dossiers, dossier_json(l, s, x, v, i + 1 < d->n_ouverts && !d->v[i + 1].montre));
		else if (x->revenu && x->famille != MH_ITN_F_DEMANDES && n_revenus++ < REVENUS_MONTRES)
			json_array_append_new(revenus, revenu_json(l, s, x, v));
	}
	bool ok = v != nullptr;
	free(v);
	for (size_t i = 0; i < l->nb; i++)
		mes_bases += l->v[i].suivie;
	for (int f = 0; f < MH_ITN_FAMILLES; f++)
		if (d->autres[f])
			json_array_append_new(autres, json_pack("{s:s, s:I}", "famille", mh_interne_famille_str((mh_interne_famille)f),
								"n", (json_int_t)d->autres[f]));
	for (size_t i = 0; i < d->n_rien && i < RIEN_MONTRES; i++) {
		const mh_interne_alerte *a = &l->a[d->rien[i]];
		json_array_append_new(rien, json_pack("{s:s, s:o}", "forme", mh_interne_regle_de(a->cle)->forme, "base",
						      cite(a->base ? a->base : "", BASE_MAX)));
	}
	bool equipe = u->role != MH_ROLE_OWNER;
	json_t *doc = json_pack(
		"{s:s, s:I, s:I, s:I, s:I, s:I, s:I, s:b, s:o, s:o, s:o, s:o, s:o, s:I, s:o, s:I, s:o}", "calcule_le",
		l->calcule_le, "suivies", (json_int_t)l->hub.bases_suivies, "mes_bases", (json_int_t)mes_bases,
		"alertes", (json_int_t)l->alertes_ouvertes, "dossiers_ouverts", (json_int_t)d->n_ouverts, "a_voir",
		(json_int_t)a_voir, "vus_en_cours", (json_int_t)vus_en_cours, "peut_acquitter", u->role >= MH_ROLE_OPERATOR, "escalade", escalade, "fiches",
		mh_fiches_json(), "dossiers", dossiers, "autres", autres, "revenus", revenus, "n_revenus",
		(json_int_t)n_revenus, "rien", rien, "n_rien", (json_int_t)d->n_rien, "pas_vu",
		pas_vu_json(l, equipe, mes_bases));
	json_t *proches = d->proches ? json_pack("{s:I, s:I}", "n", (json_int_t)d->proches, "s", (json_int_t)d->proches_s)
				     : json_null();
	if (!doc) {
		json_decref(proches);
		return nullptr;
	}
	/* Vrai sans aucune alerte : pour l'équipe, cela parle de tout le réseau. */
	json_t *sans_alerte = json_array();
	for (size_t i = 0; equipe && i < l->c.n_sans_alerte; i++) {
		json_t *x = mh_interne_cause_json(&l->c.sans_alerte[i].cause, false);
		json_object_set_new(x, "n_bases", json_integer((json_int_t)l->c.sans_alerte[i].bases));
		json_array_append_new(sans_alerte, x);
	}
	if (json_object_set_new(doc, "proches", proches) != 0 || json_object_set_new(doc, "sans_alerte", sans_alerte) != 0 || !ok) {
		json_decref(doc);
		return nullptr;
	}
	return doc;
}

/* Réglage de « prévenir une deuxième personne », pour dire ce que « J'ai vu » arrête. */
static bool lire_escalade(mh_db *db, mh_escalade *e)
{
	bool illisible;
	char err[256];
	if (mh_db_escalade_reglage(db, e, &illisible, err, sizeof err) == 0)
		return true;
	mh_warn("page « À faire », deuxième personne : %s", err);
	return false;
}

/* GET /api/v1/ia-interne/a-faire */
/* Un choix déjà fait, même zéro, a priorité. Ne pas proposer deux jours
 * de détail si la durée totale ne le permet pas. Ce conseil n'est pas une alerte. */
static void proposer_resume(mh_db *db, int64_t jours, json_t *doc)
{
	const char *qc = getenv("QC_DETAIL_DAYS"), *sky = getenv("SKY_DETAIL_DAYS");
	if (qc && *qc && sky && *sky)
		return;
	mh_conservation cons;
	int32_t reglage;
	bool illisible;
	char err[256];
	if (mh_db_conservation(db, jours, &cons, &reglage, &illisible, err, sizeof err) != 0 ||
	    illisible || cons.series <= 2)
		return;
	json_t *liste = json_array();
	if (!qc || !*qc)
		json_array_append_new(liste, json_string("QC_DETAIL_DAYS"));
	if (!sky || !*sky)
		json_array_append_new(liste, json_string("SKY_DETAIL_DAYS"));
	json_object_set_new(doc, "suggest_summary", liste);
}

void mh_h_c_seul_ia_interne_a_faire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	char owner[32];
	mh_i64s(u.id, owner);
	bool equipe = u.role != MH_ROLE_OWNER;
	int64_t demarre_s = mh_interne_demarre(c->app);
	mh_interne_lecture l = {.owner = equipe ? nullptr : owner, .demarre_s = demarre_s};
	mh_interne_lecture tout = {.sans_securite = true, .demarre_s = demarre_s}; /* lu pour un propriétaire seulement */
	suite s = {.reseau = equipe ? &l : &tout};
	json_t *doc = nullptr;
	mh_escalade_defaut(&s.escalade);
	if (mh_interne_ouvrir(db) && (!equipe || lire_escalade(db, &s.escalade)) && mh_interne_lire(db, &l) &&
	    (equipe ? (!l.d.n_ouverts || lire_sessions(db, &l, &s)) : mh_interne_lire(db, &tout))) {
		json_t *escalade = equipe ? json_pack("{s:b, s:I, s:b}", "allumee", s.escalade.enabled, "delai_min",
						      (json_int_t)s.escalade.delai_min, "critiques_seules",
						      s.escalade.critiques_seules)
					  : json_null();
		if (escalade)
			doc = repondre(&l, &s, &u, escalade);
		if (doc && u.role == MH_ROLE_ADMIN)
			proposer_resume(db, c->app->cfg.retention_days, doc);
	}
	free(s.par_base);
	mh_db_rollback(db); /* rien à écrire */
	if (doc)
		mh_resp_json(c, 200, doc);
	else {
		mh_warn("page « À faire » : lecture ou rangement impossible");
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	}
	mh_interne_lecture_free(&l);
	mh_interne_lecture_free(&tout);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* ---- la cause, pour les autres pages ---- */

/* Vrai si ce compte peut lire cette base. */
static bool permise(const mh_interne_lecture *l, size_t b, const mh_user *u)
{
	return u->role != MH_ROLE_OWNER || l->v[b].owner == u->id;
}

/* GET /api/v1/ia-interne/causes */
void mh_h_c_seul_ia_interne_causes(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q = {.name = "mountpoint", .type = MH_Q_STR};
	mh_interne_lecture l = {.sans_securite = true, .demarre_s = mh_interne_demarre(c->app)};
	if (mh_auth_user(c, db, &u) != 0)
		goto sortie;
	if (mh_query(c, &q, 1) != 0 || (q.present && mh_nul_500(c, q.s, q.len)))
		goto fin;
	bool lu = mh_interne_ouvrir(db) && mh_interne_lire(db, &l);
	mh_db_rollback(db); /* rien à écrire */
	if (!lu) {
		mh_warn("causes des pannes : lecture ou rangement impossible");
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fin;
	}
	mh_interne_entree e = mh_interne_lecture_entree(&l);
	json_t *items = json_array();
	size_t b = q.present ? mh_interne_lecture_base(&l, q.s) : 0, fin = q.present ? b + 1 : l.nb;
	if (q.present && (b == l.nb || !permise(&l, b, &u))) {
		json_decref(items);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto fin;
	}
	for (; b < fin; b++) {
		const mh_interne_cause *une;
		if (q.present || (permise(&l, b, &u) && mh_interne_causes_de_base(&e, &l.c, b, &une, 1)))
			json_array_append_new(items, mh_interne_base_json(&e, &l.c, b, u.role == MH_ROLE_OWNER));
	}
	mh_resp_json(c, 200, json_pack("{s:s, s:o}", "calcule_le", l.calcule_le, "items", items));
fin:
	mh_qfields_free(&q, 1);
	mh_user_free(&u);
sortie:
	mh_interne_lecture_free(&l);
	mh_db_release(c->app->db, db);
}

/* Dans le résumé pour les agents (GET /api/v1/agent/brief, routes_agent.c) : `causes` de chaque base, les mêmes que
 * sur les pages ; liste vide si rien n'est à expliquer, null si la lecture a échoué. Équipe et comptes IA seulement :
 * aucun nombre à taire. Appelée par le routeur après chaque route. */
void mh_interne_apres(mh_ctx *c, const mh_route *r)
{
	if (!r || !r->rust || strcmp(r->rust, "agent::brief") != 0 || c->resp.status != 200)
		return;
	json_t *doc = mh_json_parse_serde(c->resp.body.data, c->resp.body.len), *base;
	mh_db *db = doc ? mh_db_acquire(c->app->db, 10000) : nullptr;
	mh_interne_lecture l = {.sans_securite = true, .demarre_s = mh_interne_demarre(c->app)};
	bool lu = false;
	if (db) {
		lu = mh_interne_ouvrir(db) && mh_interne_lire(db, &l);
		mh_db_rollback(db);
		mh_db_release(c->app->db, db);
	}
	mh_interne_entree e = mh_interne_lecture_entree(&l);
	size_t i;
	json_array_foreach(json_object_get(doc, "bases"), i, base) {
		const char *nom = json_string_value(json_object_get(base, "mountpoint"));
		size_t b = lu && nom ? mh_interne_lecture_base(&l, nom) : l.nb;
		const mh_interne_cause *v[MH_ITN_CAUSES_BASE];
		size_t n = b < l.nb ? mh_interne_causes_de_base(&e, &l.c, b, v, MH_ITN_CAUSES_BASE) : 0;
		json_t *causes = b < l.nb ? json_array() : json_null();
		for (size_t k = 0; k < n; k++)
			json_array_append_new(causes, mh_interne_cause_json(v[k], false));
		json_object_set_new(base, "causes", causes);
	}
	if (doc)
		mh_resp_json(c, 200, doc);
	mh_interne_lecture_free(&l);
}
