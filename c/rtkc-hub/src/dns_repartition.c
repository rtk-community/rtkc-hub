/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * DNS dynamique, partie pure : voir dns_repartition.h et docs/conception/dns-repartition-secours.md.
 */
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dns_repartition.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ noms et textes */

static const char *const NOM_SANTE[] = {"ok", "degrade", "panne", "sans_mesure"};
static const char *const NOM_ROLE[] = {"principal", "secondaire", "secours"};
static const char *const NOM_SI_TOUS[] = {"garder", "tous"};
static const char *const NOM_MODE[] = {"blanc", "actif"};
static const char *const NOM_REPART[] = {"liste_simple", "pondere"};
static const char *const NOM_DECISION[] = {"rien", "ecrire", "attente", "garde", "suspendu", "sans_donnee"};

const char *mh_dnsr_sante_nom(mh_dnsr_sante s)
{
	return (unsigned)s < 4 ? NOM_SANTE[s] : "?";
}

const char *mh_dnsr_decision_nom(mh_dnsr_decision d)
{
	return (unsigned)d < 6 ? NOM_DECISION[d] : "?";
}

const char *mh_dnsr_repart_nom(mh_dnsr_repart m)
{
	return (unsigned)m < 2 ? NOM_REPART[m] : "?";
}

const char *mh_dnsr_presence_nom(mh_dnsr_presence p)
{
	static const char *const NOM[] = {"absent", "inconnu", "a_retirer", "garde", "suspendu"};
	return (unsigned)p < 5 ? NOM[p] : "?";
}

static int rang_nom(const char *const *tab, size_t n, const char *s)
{
	for (size_t i = 0; i < n; i++)
		if (!strcmp(tab[i], s))
			return (int)i;
	return -1;
}

/* Message avec au plus un « %s » remplacé par `a` (pas de format variable : tout est contrôlé ici). */
static void erreur(char *err, size_t el, const char *msg, const char *a)
{
	if (!err || !el)
		return;
	const char *m = strstr(msg, "%s");
	if (!m) {
		snprintf(err, el, "%s", msg);
		return;
	}
	snprintf(err, el, "%.*s%s%s", (int)(m - msg), msg, a ? a : "", m + 2);
}

/* [a-z0-9][a-z0-9-]{0,31} */
bool mh_dnsr_id_ok(const char *s)
{
	size_t n = s ? strlen(s) : 0;
	if (n == 0 || n > MH_DNSR_ID_MAX || s[0] == '-')
		return false;
	for (size_t i = 0; i < n; i++)
		if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-'))
			return false;
	return true;
}

bool mh_dnsr_adresse_canon(const char *in, char out[MH_DNSR_ADRESSE_MAX])
{
	if (!in || strlen(in) >= MH_DNSR_ADRESSE_MAX)
		return false;
	unsigned char b[16];
	if (inet_pton(AF_INET, in, b) == 1) {
		if (b[0] == 0 || b[0] >= 224) /* « 0.x » (dont 0.0.0.0), multidiffusion, réservé */
			return false;
		return inet_ntop(AF_INET, b, out, MH_DNSR_ADRESSE_MAX) != nullptr;
	}
	if (inet_pton(AF_INET6, in, b) == 1) {
		bool nul = true;
		for (int i = 0; i < 16; i++)
			nul = nul && b[i] == 0;
		if (nul || b[0] == 0xff) /* « :: » et multidiffusion */
			return false;
		return inet_ntop(AF_INET6, b, out, MH_DNSR_ADRESSE_MAX) != nullptr;
	}
	return false;
}

/* Nom complet : étiquettes de 1 à 63 [a-z0-9-] (sans tiret au bord), un point au moins, 253 au plus. */
bool mh_dnsr_nom_dns_ok(const char *s)
{
	size_t n = s ? strlen(s) : 0;
	if (n == 0 || n > MH_DNSR_NOM_DNS_MAX || !memchr(s, '.', n))
		return false;
	size_t a = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && s[i] != '.')
			continue;
		size_t l = i - a;
		if (l == 0 || l > 63 || s[a] == '-' || s[i - 1] == '-')
			return false;
		for (size_t k = a; k < i; k++) {
			char c = s[k];
			if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
				return false;
		}
		a = i + 1;
	}
	return true;
}

bool mh_dnsr_nom_dans_zone(const char *nom, const char *zone)
{
	size_t n = strlen(nom), z = strlen(zone);
	if (z == 0 || n < z)
		return false;
	if (n == z)
		return !memcmp(nom, zone, z);
	return nom[n - z - 1] == '.' && !memcmp(nom + n - z, zone, z);
}

/* ------------------------------------------------------------------ réglages */

void mh_dnsr_groupe_defaut(mh_dnsr_groupe *g)
{
	memset(g, 0, sizeof *g);
	g->degrade_pct = MH_DNSR_DEGRADE_PCT_DEFAUT;
	g->sains_min = MH_DNSR_SAINS_MIN_DEFAUT;
	g->si_tous = MH_DNSR_GARDER;
	g->cycles_retrait = MH_DNSR_CYCLES_RETRAIT_DEFAUT;
	g->cycles_retour = MH_DNSR_CYCLES_RETOUR_DEFAUT;
	g->intervalle_s = MH_DNSR_INTERVALLE_DEFAUT;
	g->ttl_s = MH_DNSR_TTL_DEFAUT;
	g->echeance_s = MH_DNSR_ECHEANCE_DEFAUT;
	g->secours_seul = false;
	g->repartition = MH_DNSR_LISTE_SIMPLE;
	g->alertes = true;
}

void mh_dnsr_reglage_defaut(mh_dnsr_reglage *r)
{
	memset(r, 0, sizeof *r);
	r->allume = false;
	r->mode = MH_DNSR_BLANC;
	r->journal_jours = MH_DNSR_JOURNAL_JOURS_DEFAUT;
}

bool mh_dnsr_reglage_ok(const mh_dnsr_reglage *r, char *err, size_t el)
{
	if (r->journal_jours < MH_DNSR_JOURNAL_JOURS_MIN || r->journal_jours > MH_DNSR_JOURNAL_JOURS_MAX) {
		erreur(err, el, "journal_jours : de 1 à 182 jours%s", nullptr);
		return false;
	}
	if (r->ng > MH_DNSR_GROUPES_MAX) {
		erreur(err, el, "groupes : 8 au plus%s", nullptr);
		return false;
	}
	for (size_t i = 0; i < r->ng; i++) {
		const mh_dnsr_groupe *g = &r->g[i];
		if (!mh_dnsr_id_ok(g->id)) {
			erreur(err, el, "groupes : identifiant de 1 à 32 caractères [a-z0-9-]%s", nullptr);
			return false;
		}
		for (size_t k = 0; k < i; k++)
			if (!strcmp(r->g[k].id, g->id) || (g->nom_dns[0] && !strcmp(r->g[k].nom_dns, g->nom_dns))) {
				erreur(err, el, "groupes : identifiant ou nom en double (%s)", g->id);
				return false;
			}
		if (g->acces[0] && strlen(g->acces) < 5) {
			erreur(err, el, "groupe %s : accès illisible", g->id);
			return false;
		}
		if (g->nom_dns[0] && !mh_dnsr_nom_dns_ok(g->nom_dns)) {
			erreur(err, el, "groupe %s : nom DNS invalide", g->id);
			return false;
		}
		if (g->n > MH_DNSR_SERVEURS_MAX) {
			erreur(err, el, "groupe %s : 16 serveurs au plus", g->id);
			return false;
		}
		if ((unsigned)g->repartition > MH_DNSR_PONDERE) {
			erreur(err, el, "groupe %s : mode de répartition inconnu", g->id);
			return false;
		}
		if (g->degrade_pct > 100 || g->sains_min < 1 || g->sains_min > MH_DNSR_SERVEURS_MAX ||
		    g->cycles_retrait < MH_DNSR_CYCLES_MIN || g->cycles_retrait > MH_DNSR_CYCLES_MAX ||
		    g->cycles_retour < MH_DNSR_CYCLES_MIN || g->cycles_retour > MH_DNSR_CYCLES_MAX ||
		    g->intervalle_s < MH_DNSR_INTERVALLE_MIN || g->intervalle_s > MH_DNSR_INTERVALLE_MAX ||
		    g->ttl_s < MH_DNSR_TTL_MIN || g->ttl_s > MH_DNSR_TTL_MAX || g->echeance_s < MH_DNSR_ECHEANCE_MIN ||
		    g->echeance_s > MH_DNSR_ECHEANCE_MAX) {
			erreur(err, el, "groupe %s : un réglage est hors de ses bornes", g->id);
			return false;
		}
		if (g->n && g->sains_min > g->n) {
			erreur(err, el, "groupe %s : sains_min dépasse le nombre de serveurs", g->id);
			return false;
		}
		for (size_t s = 0; s < g->n; s++) {
			const mh_dnsr_serveur *a = &g->s[s];
			char canon[MH_DNSR_ADRESSE_MAX];
			if (!mh_dnsr_id_ok(a->nom) || !mh_dnsr_adresse_canon(a->adresse, canon) ||
			    strcmp(canon, a->adresse) != 0 || a->poids > MH_DNSR_POIDS_MAX || a->sonde[0] == 0 ||
			    (unsigned)a->role > MH_DNSR_SECOURS) {
				erreur(err, el, "groupe %s : serveur de travers", g->id);
				return false;
			}
			for (const char *p = a->sonde; *p; p++)
				if ((unsigned char)*p < 0x20 || (unsigned char)*p >= 0x7f) {
					erreur(err, el, "groupe %s : nom de sonde illisible", g->id);
					return false;
				}
			for (size_t t = 0; t < s; t++)
				if (!strcmp(g->s[t].nom, a->nom) || !strcmp(g->s[t].adresse, a->adresse)) {
					erreur(err, el, "groupe %s : serveur en double", g->id);
					return false;
				}
		}
	}
	return true;
}

/* Champ entier borné de l'objet `o` : absent = défaut. false si présent mais de travers. */
static bool lire_u32(const json_t *o, const char *k, uint32_t lo, uint32_t hi, uint32_t *dst, char *err, size_t el)
{
	const json_t *v = json_object_get(o, k);
	if (!v)
		return true;
	if (!json_is_integer(v) || json_integer_value(v) < (json_int_t)lo || json_integer_value(v) > (json_int_t)hi) {
		erreur(err, el, "%s : entier hors bornes ou de travers", k);
		return false;
	}
	*dst = (uint32_t)json_integer_value(v);
	return true;
}

static bool lire_bool(const json_t *o, const char *k, bool *dst, char *err, size_t el)
{
	const json_t *v = json_object_get(o, k);
	if (!v)
		return true;
	if (!json_is_boolean(v)) {
		erreur(err, el, "%s : booléen attendu", k);
		return false;
	}
	*dst = json_is_true(v);
	return true;
}

static bool lire_texte(const json_t *o, const char *k, char *dst, size_t cap, bool vide_ok, char *err, size_t el)
{
	const json_t *v = json_object_get(o, k);
	if (!v)
		return true;
	size_t n = json_is_string(v) ? json_string_length(v) : cap;
	if (!json_is_string(v) || n >= cap || (n == 0 && !vide_ok) || strlen(json_string_value(v)) != n) {
		erreur(err, el, "%s : texte absent, trop long ou de travers", k);
		return false;
	}
	memcpy(dst, json_string_value(v), n + 1);
	return true;
}

static bool lire_enum(const json_t *o, const char *k, const char *const *tab, size_t nt, int *dst, char *err,
		      size_t el)
{
	const json_t *v = json_object_get(o, k);
	if (!v)
		return true;
	int r = json_is_string(v) ? rang_nom(tab, nt, json_string_value(v)) : -1;
	if (r < 0) {
		erreur(err, el, "%s : valeur inconnue", k);
		return false;
	}
	*dst = r;
	return true;
}

/* Tout champ de `o` doit être dans `permis` (liste terminée par nullptr). */
static bool champs_permis(const json_t *o, const char *const *permis, char *err, size_t el)
{
	const char *k;
	json_t *v;
	json_object_foreach((json_t *)o, k, v)
	{
		bool ok = false;
		for (size_t i = 0; permis[i] && !ok; i++)
			ok = !strcmp(permis[i], k);
		if (!ok) {
			erreur(err, el, "champ inconnu : %s", k);
			return false;
		}
	}
	return true;
}

static bool serveur_de_json(const json_t *o, mh_dnsr_serveur *s, char *err, size_t el)
{
	static const char *const P[] = {"nom", "adresse", "sonde", "poids", "role", nullptr};
	memset(s, 0, sizeof *s);
	s->poids = MH_DNSR_POIDS_DEFAUT;
	s->role = MH_DNSR_PRINCIPAL;
	char brut[MH_DNSR_ADRESSE_MAX] = "";
	int role = (int)s->role;
	if (!json_is_object(o) || !champs_permis(o, P, err, el) ||
	    !lire_texte(o, "nom", s->nom, sizeof s->nom, false, err, el) ||
	    !lire_texte(o, "adresse", brut, sizeof brut, false, err, el) ||
	    !lire_texte(o, "sonde", s->sonde, sizeof s->sonde, false, err, el) ||
	    !lire_u32(o, "poids", 0, MH_DNSR_POIDS_MAX, &s->poids, err, el) ||
	    !lire_enum(o, "role", NOM_ROLE, 3, &role, err, el)) {
		if (err && el && !err[0])
			erreur(err, el, "serveur de travers%s", nullptr);
		return false;
	}
	s->role = (mh_dnsr_role)role;
	if (!mh_dnsr_id_ok(s->nom) || !s->sonde[0] || !mh_dnsr_adresse_canon(brut, s->adresse)) {
		erreur(err, el, "serveur : nom, sonde ou adresse invalide%s", nullptr);
		return false;
	}
	return true;
}

static bool groupe_de_json(const json_t *o, mh_dnsr_groupe *g, char *err, size_t el)
{
	static const char *const P[] = {"id",         "acces",          "nom",           "serveurs",     "degrade_pct",
					"sains_min",  "si_tous",        "cycles_retrait", "cycles_retour", "intervalle_s",
					"ttl_s",      "secours_seul",   "alertes",       "mode_repartition", "echeance_s", nullptr};
	mh_dnsr_groupe_defaut(g);
	int si = (int)g->si_tous, rp = (int)g->repartition;
	if (!json_is_object(o) || !champs_permis(o, P, err, el) ||
	    !lire_texte(o, "id", g->id, sizeof g->id, false, err, el) ||
	    !lire_texte(o, "acces", g->acces, sizeof g->acces, true, err, el) ||
	    !lire_texte(o, "nom", g->nom_dns, sizeof g->nom_dns, true, err, el) ||
	    !lire_u32(o, "degrade_pct", 0, 100, &g->degrade_pct, err, el) ||
	    !lire_u32(o, "sains_min", 1, MH_DNSR_SERVEURS_MAX, &g->sains_min, err, el) ||
	    !lire_enum(o, "si_tous", NOM_SI_TOUS, 2, &si, err, el) ||
	    !lire_enum(o, "mode_repartition", NOM_REPART, 2, &rp, err, el) ||
	    !lire_u32(o, "cycles_retrait", MH_DNSR_CYCLES_MIN, MH_DNSR_CYCLES_MAX, &g->cycles_retrait, err, el) ||
	    !lire_u32(o, "cycles_retour", MH_DNSR_CYCLES_MIN, MH_DNSR_CYCLES_MAX, &g->cycles_retour, err, el) ||
	    !lire_u32(o, "intervalle_s", MH_DNSR_INTERVALLE_MIN, MH_DNSR_INTERVALLE_MAX, &g->intervalle_s, err, el) ||
	    !lire_u32(o, "ttl_s", MH_DNSR_TTL_MIN, MH_DNSR_TTL_MAX, &g->ttl_s, err, el) ||
	    !lire_u32(o, "echeance_s", MH_DNSR_ECHEANCE_MIN, MH_DNSR_ECHEANCE_MAX, &g->echeance_s, err, el) ||
	    !lire_bool(o, "secours_seul", &g->secours_seul, err, el) || !lire_bool(o, "alertes", &g->alertes, err, el)) {
		if (err && el && !err[0])
			erreur(err, el, "groupe de travers%s", nullptr);
		return false;
	}
	g->si_tous = (mh_dnsr_si_tous)si;
	g->repartition = (mh_dnsr_repart)rp;
	const json_t *sv = json_object_get(o, "serveurs");
	if (sv) {
		if (!json_is_array(sv) || json_array_size(sv) > MH_DNSR_SERVEURS_MAX) {
			erreur(err, el, "serveurs : liste de 16 au plus%s", nullptr);
			return false;
		}
		g->n = json_array_size(sv);
		for (size_t i = 0; i < g->n; i++)
			if (!serveur_de_json(json_array_get(sv, i), &g->s[i], err, el))
				return false;
	}
	return true;
}

bool mh_dnsr_reglage_de_json(const json_t *j, mh_dnsr_reglage *r, char *err, size_t el)
{
	static const char *const P[] = {"allume", "mode", "journal_jours", "groupes", nullptr};
	mh_dnsr_reglage_defaut(r);
	if (err && el)
		err[0] = 0;
	int mode = (int)r->mode;
	if (!json_is_object(j) || !champs_permis(j, P, err, el) || !lire_bool(j, "allume", &r->allume, err, el) ||
	    !lire_enum(j, "mode", NOM_MODE, 2, &mode, err, el) ||
	    !lire_u32(j, "journal_jours", MH_DNSR_JOURNAL_JOURS_MIN, MH_DNSR_JOURNAL_JOURS_MAX, &r->journal_jours, err,
		      el)) {
		if (err && el && !err[0])
			erreur(err, el, "réglage de travers%s", nullptr);
		return false;
	}
	r->mode = (mh_dnsr_mode)mode;
	const json_t *gs = json_object_get(j, "groupes");
	if (gs) {
		if (!json_is_array(gs) || json_array_size(gs) > MH_DNSR_GROUPES_MAX) {
			erreur(err, el, "groupes : liste de 8 au plus%s", nullptr);
			return false;
		}
		r->ng = json_array_size(gs);
		for (size_t i = 0; i < r->ng; i++)
			if (!groupe_de_json(json_array_get(gs, i), &r->g[i], err, el))
				return false;
	}
	return mh_dnsr_reglage_ok(r, err, el);
}

json_t *mh_dnsr_reglage_vers_json(const mh_dnsr_reglage *r)
{
	json_t *gs = json_array();
	if (!gs)
		return nullptr;
	for (size_t i = 0; i < r->ng; i++) {
		const mh_dnsr_groupe *g = &r->g[i];
		json_t *sv = json_array();
		for (size_t k = 0; sv && k < g->n; k++) {
			const mh_dnsr_serveur *s = &g->s[k];
			json_t *o = json_pack("{s:s, s:s, s:s, s:i, s:s}", "nom", s->nom, "adresse", s->adresse, "sonde",
					      s->sonde, "poids", (json_int_t)s->poids, "role", NOM_ROLE[s->role]);
			if (!o || json_array_append_new(sv, o) != 0) {
				json_decref(sv);
				sv = nullptr;
			}
		}
		json_t *go = sv ? json_pack("{s:s, s:s, s:s, s:o, s:i, s:i, s:s, s:i, s:i, s:i, s:i, s:i, s:b, s:s, s:b}", "id", g->id,
					    "acces", g->acces, "nom", g->nom_dns, "serveurs", sv, "degrade_pct",
					    (json_int_t)g->degrade_pct, "sains_min", (json_int_t)g->sains_min, "si_tous",
					    NOM_SI_TOUS[g->si_tous], "cycles_retrait", (json_int_t)g->cycles_retrait,
					    "cycles_retour", (json_int_t)g->cycles_retour, "intervalle_s",
					    (json_int_t)g->intervalle_s, "ttl_s", (json_int_t)g->ttl_s, "echeance_s",
					    (json_int_t)g->echeance_s, "secours_seul",
					    g->secours_seul, "mode_repartition", NOM_REPART[g->repartition], "alertes",
					    g->alertes)
				: nullptr;
		if (!go || json_array_append_new(gs, go) != 0) {
			json_decref(gs);
			return nullptr;
		}
	}
	return json_pack("{s:b, s:s, s:i, s:o}", "allume", r->allume, "mode", NOM_MODE[r->mode], "journal_jours",
			 (json_int_t)r->journal_jours, "groupes", gs);
}

bool mh_dnsr_defaut_champ(mh_dnsr_reglage *r, const char *groupe, const char *champ)
{
	if (!champ)
		return false;
	if (!groupe) {
		if (!strcmp(champ, "allume"))
			r->allume = false;
		else if (!strcmp(champ, "mode"))
			r->mode = MH_DNSR_BLANC;
		else if (!strcmp(champ, "journal_jours"))
			r->journal_jours = MH_DNSR_JOURNAL_JOURS_DEFAUT;
		else
			return false;
		return true;
	}
	mh_dnsr_groupe *g = nullptr;
	for (size_t i = 0; i < r->ng; i++)
		if (!strcmp(r->g[i].id, groupe))
			g = &r->g[i];
	if (!g)
		return false;
	mh_dnsr_groupe d;
	mh_dnsr_groupe_defaut(&d);
	if (!strcmp(champ, "degrade_pct"))
		g->degrade_pct = d.degrade_pct;
	else if (!strcmp(champ, "sains_min"))
		g->sains_min = d.sains_min;
	else if (!strcmp(champ, "si_tous"))
		g->si_tous = d.si_tous;
	else if (!strcmp(champ, "cycles_retrait"))
		g->cycles_retrait = d.cycles_retrait;
	else if (!strcmp(champ, "cycles_retour"))
		g->cycles_retour = d.cycles_retour;
	else if (!strcmp(champ, "intervalle_s"))
		g->intervalle_s = d.intervalle_s;
	else if (!strcmp(champ, "ttl_s"))
		g->ttl_s = d.ttl_s;
	else if (!strcmp(champ, "echeance_s"))
		g->echeance_s = d.echeance_s;
	else if (!strcmp(champ, "secours_seul"))
		g->secours_seul = d.secours_seul;
	else if (!strcmp(champ, "mode_repartition"))
		g->repartition = d.repartition;
	else if (!strcmp(champ, "alertes"))
		g->alertes = d.alertes;
	else
		return false;
	return true;
}

/* ------------------------------------------------------------------ état et calcul */

void mh_dnsr_etat_init(mh_dnsr_etat *e)
{
	memset(e, 0, sizeof *e);
	for (size_t i = 0; i < MH_DNSR_SERVEURS_MAX; i++)
		e->s[i].retenu = MH_DNSR_PANNE;
}

/* Rang de gravité : OK < DEGRADE < PANNE. */
static int gravite(mh_dnsr_sante s)
{
	return s == MH_DNSR_OK ? 0 : s == MH_DNSR_DEGRADE ? 1 : 2;
}

/* Hystérésis d'un serveur : l'état retenu ne change qu'après le nombre réglé de cycles concordants. */
static void observer(const mh_dnsr_groupe *g, mh_dnsr_srv_etat *s, mh_dnsr_sante obs)
{
	if (obs == MH_DNSR_SANS_MESURE || (unsigned)obs > MH_DNSR_PANNE)
		return;
	if (!s->connu) {
		s->connu = true;
		s->retenu = obs;
		s->pire = s->mieux = 0;
		return;
	}
	int c = gravite(obs), r = gravite(s->retenu);
	if (c == r) {
		s->pire = s->mieux = 0;
	} else if (c > r) {
		s->mieux = 0;
		if (s->pire < UINT32_MAX)
			s->pire++;
		if (s->pire >= g->cycles_retrait) {
			s->retenu = obs;
			s->pire = s->mieux = 0;
		}
	} else {
		s->pire = 0;
		if (s->mieux < UINT32_MAX)
			s->mieux++;
		if (s->mieux >= g->cycles_retour) {
			s->retenu = obs;
			s->pire = s->mieux = 0;
		}
	}
}

uint32_t mh_dnsr_poids_effectif(const mh_dnsr_groupe *g, size_t i, mh_dnsr_sante s)
{
	if (i >= g->n || s == MH_DNSR_PANNE || s == MH_DNSR_SANS_MESURE)
		return 0;
	uint32_t p = g->s[i].poids;
	if (s == MH_DNSR_DEGRADE) {
		uint32_t q = (uint32_t)(((uint64_t)p * g->degrade_pct) / 100u);
		if (q == 0 && p > 0 && g->degrade_pct > 0)
			q = 1; /* réduit sans le retirer */
		return q;
	}
	return p;
}

bool mh_dnsr_parts(const uint32_t *poids, size_t n, uint8_t *pct)
{
	if (!poids || !pct || n == 0 || n > 100)
		return false;
	uint64_t total = 0;
	for (size_t i = 0; i < n; i++)
		total += poids[i] ? poids[i] : 1u;
	uint32_t reste[100];
	uint32_t somme = 0;
	for (size_t i = 0; i < n; i++) {
		uint64_t w = (poids[i] ? poids[i] : 1u) * 100ull;
		pct[i] = (uint8_t)(w / total);
		reste[i] = (uint32_t)(w % total); /* même dénominateur (total) : comparaison exacte */
		somme += pct[i];
	}
	/* plus fort reste d'abord (à égalité, le premier : alors les poids sont égaux) */
	while (somme < 100) {
		size_t b = 0;
		for (size_t i = 1; i < n; i++)
			if (reste[i] > reste[b])
				b = i;
		pct[b]++;
		reste[b] = 0;
		somme++;
	}
	/* jamais 0 % pour un serveur retenu : un point pris sur la plus grande part (à égalité, celle de plus petit poids) */
	for (size_t i = 0; i < n; i++)
		if (pct[i] == 0) {
			size_t g = 0;
			for (size_t k = 1; k < n; k++)
				if (pct[k] > pct[g] || (pct[k] == pct[g] && (poids[k] ? poids[k] : 1u) < (poids[g] ? poids[g] : 1u)))
					g = k;
			if (pct[g] < 2)
				return false;
			pct[g]--;
			pct[i] = 1;
		}
	return true;
}

static void ajouter(mh_dnsr_liste *l, size_t i, uint32_t poids)
{
	if (l->n >= MH_DNSR_SERVEURS_MAX)
		return;
	l->idx[l->n] = (uint8_t)i;
	l->poids[l->n] = poids ? poids : 1;
	l->n++;
}

static bool dans(const mh_dnsr_liste *l, size_t i)
{
	for (size_t k = 0; k < l->n; k++)
		if (l->idx[k] == i)
			return true;
	return false;
}

/* Remet la liste dans l'ordre du groupe (déterministe, comparable). */
static void trier(mh_dnsr_liste *l)
{
	for (size_t a = 1; a < l->n; a++) {
		uint8_t i = l->idx[a];
		uint32_t p = l->poids[a];
		size_t b = a;
		while (b > 0 && l->idx[b - 1] > i) {
			l->idx[b] = l->idx[b - 1];
			l->poids[b] = l->poids[b - 1];
			b--;
		}
		l->idx[b] = i;
		l->poids[b] = p;
	}
}

static bool ipv6(const mh_dnsr_serveur *s)
{
	return strchr(s->adresse, ':') != nullptr;
}

/* Jamais une famille d'adresses publiée (IPv4, IPv6) vidée, ni réduite à des serveurs en panne alors qu'un autre est
 * sain. Quand la liste ne porte plus, dans la famille, que des serveurs en panne ou aucun : les sains publiés y restent ;
 * à défaut le premier sain du groupe y entre, même « secours seulement » ou de poids 0 ; à défaut les publiés y
 * restent. Une adresse publiée qui n'est celle d'aucun serveur compte comme publiée, et reste s'il n'y a pas mieux.
 * Une famille où le groupe n'a aucun serveur n'est pas la sienne : ses adresses sortent, comme le groupe le demande. */
static bool garder_famille(const mh_dnsr_groupe *g, const mh_dnsr_etat *e, bool v6, mh_dnsr_liste *l, bool *autres)
{
	bool publie = false, membre = false, sain_publie = false, present = false;
	size_t reserve = g->n;
	for (size_t i = 0; i < g->n; i++) {
		if (ipv6(&g->s[i]) != v6)
			continue;
		membre = true;
		const bool panne = e->s[i].connu && e->s[i].retenu == MH_DNSR_PANNE;
		if (dans(l, i)) {
			if (!panne)
				return false;
			present = true;
		}
		publie = publie || e->s[i].publie;
		if (e->s[i].connu && !panne) {
			sain_publie = sain_publie || e->s[i].publie;
			if (reserve == g->n)
				reserve = i;
		}
	}
	if (!membre || (!publie && !e->autres[v6]))
		return false;
	if (reserve < g->n && !sain_publie) {
		ajouter(l, reserve, mh_dnsr_poids_effectif(g, reserve, e->s[reserve].retenu));
		return true;
	}
	*autres = !sain_publie && e->autres[v6];
	if (present && !sain_publie)
		return false; /* seulement des serveurs en panne, déjà gardés */
	bool garde = false;
	for (size_t i = 0; i < g->n; i++)
		if (ipv6(&g->s[i]) == v6 && e->s[i].publie && (!sain_publie || (e->s[i].connu && e->s[i].retenu != MH_DNSR_PANNE))) {
			ajouter(l, i, g->s[i].poids);
			garde = true;
		}
	return garde;
}

/* Un serveur publié sortirait-il de la réponse à cause de sa santé ? (pas : secours ou poids 0 dont on n'a plus besoin) */
static bool sorti_par_sante(const mh_dnsr_groupe *g, const mh_dnsr_etat *e, size_t i)
{
	const mh_dnsr_srv_etat *s = &e->s[i];
	if (!s->connu || s->retenu == MH_DNSR_PANNE)
		return true;
	return s->retenu == MH_DNSR_DEGRADE && g->s[i].poids > 0 && mh_dnsr_poids_effectif(g, i, s->retenu) == 0 &&
	       !(g->secours_seul && g->s[i].role == MH_DNSR_SECOURS);
}

int mh_dnsr_pas(const mh_dnsr_groupe *g, const mh_dnsr_sante *obs, int64_t now, mh_dnsr_etat *e, mh_dnsr_resultat *r)
{
	if (!g || !e || !r || (!obs && g->n) || g->n > MH_DNSR_SERVEURS_MAX)
		return -1;
	for (size_t i = 0; i < g->n; i++)
		observer(g, &e->s[i], obs[i]);
	return mh_dnsr_calculer(g, obs, now, e, r);
}

int mh_dnsr_calculer(const mh_dnsr_groupe *g, const mh_dnsr_sante *obs, int64_t now, const mh_dnsr_etat *e,
		     mh_dnsr_resultat *r)
{
	if (!g || !e || !r || (!obs && g->n) || g->n > MH_DNSR_SERVEURS_MAX)
		return -1;
	memset(r, 0, sizeof *r);
	r->d = MH_DNSR_SANS_DONNEE;
	size_t connus = 0;
	for (size_t i = 0; i < g->n; i++)
		connus += e->s[i].connu ? 1 : 0;
	if (g->n == 0 || connus == 0)
		return 0;
	/* membres normaux, puis réserve (poids 0 ou « secours seulement ») */
	mh_dnsr_liste l = {0};
	size_t reserve[MH_DNSR_SERVEURS_MAX], nr = 0;
	for (size_t i = 0; i < g->n; i++) {
		const mh_dnsr_srv_etat *s = &e->s[i];
		if (!s->connu || s->retenu == MH_DNSR_PANNE)
			continue;
		uint32_t p = mh_dnsr_poids_effectif(g, i, s->retenu);
		if (p > 0 && !(g->secours_seul && g->s[i].role == MH_DNSR_SECOURS))
			ajouter(&l, i, p);
		else
			reserve[nr++] = i;
	}
	for (size_t k = 0; k < nr && l.n < g->sains_min; k++)
		ajouter(&l, reserve[k], mh_dnsr_poids_effectif(g, reserve[k], e->s[reserve[k]].retenu));
	if (l.n == 0) {
		/* tous en panne */
		r->tous_en_panne = true;
		if (g->si_tous == MH_DNSR_TOUS) {
			for (size_t i = 0; i < g->n; i++)
				ajouter(&l, i, g->s[i].poids);
		} else {
			r->d = MH_DNSR_GARDE;
			if (!e->a_publie)
				r->d = MH_DNSR_SANS_DONNEE; /* rien de connu à garder */
			return 0;
		}
	} else {
		/* jamais de retrait sans mesure valable : un serveur publié et non mesuré à ce cycle reste publié */
		for (size_t i = 0; i < g->n; i++)
			if (obs[i] == MH_DNSR_SANS_MESURE && e->s[i].publie && !dans(&l, i) && sorti_par_sante(g, e, i)) {
				ajouter(&l, i, g->s[i].poids);
				r->sans_mesure_gardes++;
			}
		/* jamais moins que le minimum : on garde des serveurs en panne déjà publiés */
		for (size_t i = 0; i < g->n && l.n < g->sains_min; i++)
			if (e->s[i].publie && !dans(&l, i)) {
				ajouter(&l, i, g->s[i].poids);
				r->minimum_applique = true;
			}
	}
	const bool v4 = garder_famille(g, e, false, &l, &r->autres_gardees[0]), v6 = garder_famille(g, e, true, &l, &r->autres_gardees[1]);
	r->famille_gardee = v4 || v6;
	trier(&l);
	if (g->repartition == MH_DNSR_PONDERE && !mh_dnsr_parts(l.poids, l.n, l.pct))
		return -1;
	r->voulue = l;
	/* comparaison avec la liste publiée */
	const bool pondere = g->repartition == MH_DNSR_PONDERE;
	/* après une écriture ratée ou coupée, la liste publiée n'est plus sûre : jamais « rien à changer » sans relire */
	bool pareil = e->a_publie && !e->a_relire && e->pondere_publie == pondere;
	for (size_t i = 0; i < g->n; i++) {
		const bool veut = dans(&l, i);
		if (e->s[i].publie != veut) {
			pareil = false;
			if (e->s[i].publie)
				r->retires++;
			else
				r->revenus++;
		} else if (veut && pondere) {
			for (size_t k = 0; k < l.n; k++)
				if (l.idx[k] == i && l.pct[k] != e->s[i].pct)
					pareil = false;
		}
	}
	if (pareil) {
		r->d = MH_DNSR_RIEN;
		r->retires = r->revenus = 0;
	} else if (e->suspendu) {
		r->d = MH_DNSR_SUSPENDU;
	} else if (e->dernier_changement > 0 && now >= e->dernier_changement &&
		   now - e->dernier_changement < (int64_t)g->intervalle_s) {
		r->d = MH_DNSR_ATTENTE;
		r->reste_s = (int64_t)g->intervalle_s - (now - e->dernier_changement);
	} else {
		r->d = MH_DNSR_ECRIRE;
	}
	return 0;
}

void mh_dnsr_valider(const mh_dnsr_groupe *g, mh_dnsr_etat *e, const mh_dnsr_liste *l, int64_t now)
{
	for (size_t i = 0; i < MH_DNSR_SERVEURS_MAX; i++) {
		e->s[i].publie = i < g->n && dans(l, i);
		e->s[i].pct = 0;
	}
	if (g->repartition == MH_DNSR_PONDERE)
		for (size_t k = 0; k < l->n; k++)
			if (l->idx[k] < MH_DNSR_SERVEURS_MAX)
				e->s[l->idx[k]].pct = l->pct[k];
	e->pondere_publie = g->repartition == MH_DNSR_PONDERE;
	e->a_publie = l->n > 0;
	e->a_relire = false;
	e->dernier_changement = now > 0 ? now : 1;
}

void mh_dnsr_echec(mh_dnsr_etat *e, int64_t now)
{
	e->a_relire = true;
	e->dernier_changement = now > 0 ? now : 1;
}

void mh_dnsr_constater(const mh_dnsr_groupe *g, mh_dnsr_etat *e, const char *adresse)
{
	bool du_groupe = false;
	for (size_t i = 0; i < g->n && i < MH_DNSR_SERVEURS_MAX; i++) {
		if (!adresse)
			e->s[i].publie = false;
		else if (!strcmp(g->s[i].adresse, adresse))
			e->s[i].publie = du_groupe = true;
	}
	if (!adresse)
		e->autres[0] = e->autres[1] = false;
	else if (!du_groupe)
		e->autres[strchr(adresse, ':') != nullptr] = true;
}

mh_dnsr_presence mh_dnsr_presence_panne(const mh_dnsr_groupe *g, const mh_dnsr_sante *obs, const mh_dnsr_etat *e, size_t i)
{
	bool un = false;
	for (size_t k = 0; k < g->n; k++)
		un = un || e->s[k].publie;
	if (e->a_relire) /* écriture ratée ou coupée : ni « présent » ni « absent » n'est sûr */
		return MH_DNSR_INCONNU;
	if (i >= g->n || !e->s[i].publie)
		return i < g->n && (e->suspendu || un) ? MH_DNSR_ABSENT : MH_DNSR_INCONNU;
	if (e->suspendu)
		return MH_DNSR_PRESENT_SUSPENDU;
	/* ce que décideraient assez de cycles concordants sur les mesures d'aujourd'hui */
	mh_dnsr_etat f = *e;
	mh_dnsr_resultat r;
	for (size_t k = 0; k < g->n; k++)
		if (obs[k] != MH_DNSR_SANS_MESURE) {
			f.s[k].connu = true;
			f.s[k].retenu = obs[k];
		}
	f.s[i].connu = true;
	f.s[i].retenu = MH_DNSR_PANNE;
	if (mh_dnsr_calculer(g, obs, 0, &f, &r) != 0)
		return MH_DNSR_PRESENT_A_RETIRER;
	return r.voulue.n == 0 || dans(&r.voulue, i) ? MH_DNSR_PRESENT_GARDE : MH_DNSR_PRESENT_A_RETIRER;
}

void mh_dnsr_suspendre(mh_dnsr_etat *e, bool oui)
{
	e->suspendu = oui;
}

/* ------------------------------------------------------------------ état en JSON */

json_t *mh_dnsr_etat_vers_json(const mh_dnsr_groupe *g, const mh_dnsr_etat *e)
{
	json_t *sv = json_array();
	for (size_t i = 0; sv && i < g->n; i++) {
		const mh_dnsr_srv_etat *s = &e->s[i];
		json_t *o = json_pack("{s:s, s:b, s:s, s:i, s:i, s:b, s:i}", "nom", g->s[i].nom, "connu", s->connu,
				      "retenu", NOM_SANTE[s->retenu], "pire", (json_int_t)s->pire, "mieux",
				      (json_int_t)s->mieux, "publie", s->publie, "pct", (json_int_t)s->pct);
		if (!o || json_array_append_new(sv, o) != 0) {
			json_decref(sv);
			sv = nullptr;
		}
	}
	if (!sv)
		return nullptr;
	return json_pack("{s:o, s:b, s:I, s:b, s:b, s:b, s:b, s:b}", "serveurs", sv, "a_publie", e->a_publie, "dernier_changement",
			 (json_int_t)e->dernier_changement, "suspendu", e->suspendu, "pondere_publie", e->pondere_publie,
			 "pondere_touche", e->pondere_touche, "rafraichir_du", e->rafraichir_du, "a_relire", e->a_relire);
}

bool mh_dnsr_etat_de_json(const json_t *j, const mh_dnsr_groupe *g, mh_dnsr_etat *e)
{
	mh_dnsr_etat_init(e);
	const json_t *sv = json_is_object(j) ? json_object_get(j, "serveurs") : nullptr;
	const json_t *ap = json_is_object(j) ? json_object_get(j, "a_publie") : nullptr;
	const json_t *dc = json_is_object(j) ? json_object_get(j, "dernier_changement") : nullptr;
	const json_t *su = json_is_object(j) ? json_object_get(j, "suspendu") : nullptr;
	if (!json_is_array(sv) || !json_is_boolean(ap) || !json_is_integer(dc) || !json_is_boolean(su) ||
	    json_integer_value(dc) < 0 || json_array_size(sv) > MH_DNSR_SERVEURS_MAX)
		return false;
	e->a_publie = json_is_true(ap);
	e->dernier_changement = (int64_t)json_integer_value(dc);
	e->suspendu = json_is_true(su);
	const json_t *pp = json_object_get(j, "pondere_publie"); /* absent des états anciens : faux */
	if (pp && !json_is_boolean(pp))
		return false;
	e->pondere_publie = json_is_true(pp);
	const json_t *pt = json_object_get(j, "pondere_touche"); /* absent des états anciens : pondere_publie */
	if (pt && !json_is_boolean(pt))
		return false;
	e->pondere_touche = pt ? json_is_true(pt) : e->pondere_publie;
	const json_t *rd = json_object_get(j, "rafraichir_du"); /* absent des états anciens : faux */
	if (rd && !json_is_boolean(rd))
		return false;
	e->rafraichir_du = json_is_true(rd);
	const json_t *ar = json_object_get(j, "a_relire"); /* absent des états anciens : faux */
	if (ar && !json_is_boolean(ar))
		return false;
	e->a_relire = json_is_true(ar);
	for (size_t k = 0; k < json_array_size(sv); k++) {
		const json_t *o = json_array_get(sv, k);
		const json_t *nm = json_is_object(o) ? json_object_get(o, "nom") : nullptr;
		const json_t *cn = json_is_object(o) ? json_object_get(o, "connu") : nullptr;
		const json_t *re = json_is_object(o) ? json_object_get(o, "retenu") : nullptr;
		const json_t *pi = json_is_object(o) ? json_object_get(o, "pire") : nullptr;
		const json_t *mi = json_is_object(o) ? json_object_get(o, "mieux") : nullptr;
		const json_t *pu = json_is_object(o) ? json_object_get(o, "publie") : nullptr;
		const json_t *pc = json_object_get(o, "pct");
		if (pc && (!json_is_integer(pc) || json_integer_value(pc) < 0 || json_integer_value(pc) > 100))
			return false;
		if (!json_is_string(nm) || !json_is_boolean(cn) || !json_is_string(re) || !json_is_integer(pi) ||
		    !json_is_integer(mi) || !json_is_boolean(pu) || json_integer_value(pi) < 0 ||
		    json_integer_value(mi) < 0 || json_integer_value(pi) > (json_int_t)UINT32_MAX ||
		    json_integer_value(mi) > (json_int_t)UINT32_MAX)
			return false;
		int rs = rang_nom(NOM_SANTE, 3, json_string_value(re));
		if (rs < 0)
			return false;
		for (size_t i = 0; i < g->n; i++)
			if (!strcmp(g->s[i].nom, json_string_value(nm))) {
				e->s[i] = (mh_dnsr_srv_etat){.connu = json_is_true(cn),
							     .retenu = (mh_dnsr_sante)rs,
							     .pire = (uint32_t)json_integer_value(pi),
							     .mieux = (uint32_t)json_integer_value(mi),
							     .publie = json_is_true(pu),
							     .pct = pc ? (uint8_t)json_integer_value(pc) : 0};
			}
	}
	return true;
}
