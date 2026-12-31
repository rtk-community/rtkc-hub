/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include "versions_hub.h"

#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "host.h"
#include "versions_etiquette.h"

typedef enum { E_INCONNUE, E_INSTALLEE, E_DISPONIBLE, E_DIVERGENTE } etat;

typedef struct {
	const char *tag;
	const char *date; /* telle que reçue, contrôlée */
	mh_vh_rang rang;
	int64_t publiee;
	int gravite; /* 0 normale, 1 défaut grave, 2 sécurité */
	int jour[MH_VH_PALIERS_MAX], part[MH_VH_PALIERS_MAX], paliers;
	bool suspendue, gardee;
	etat etat;
	const json_t *fr, *en;
} version;

static const char *const GRAVITES[] = {"normale", "defaut-grave", "securite"};

static const char *texte(const json_t *o, const char *k)
{
	const json_t *v = json_object_get(o, k);
	const char *s = json_string_value(v);
	return s && strlen(s) == json_string_length(v) ? s : nullptr;
}

static bool date(const char *s, int64_t *t)
{
	int32_t ns;
	return s && strlen(s) == 20 && s[19] == 'Z' && mh_rfc3339_strict(s, 20, t, &ns);
}

const char *mh_vh_installee(const json_t *releve, const char *programme, int64_t maintenant)
{
	const char *tag = texte(releve, "installed_tag");
	size_t p = strlen(programme);
	mh_vh_rang r;
	int64_t lu;
	if (!date(texte(releve, "tried_at"), &lu) || maintenant - lu > MH_VH_INSTALLEE_S || lu - maintenant > MH_VH_INSTALLEE_S ||
	    !tag || !mh_vh_etiquette(tag, strlen(tag), &r) || r.n[3] != 0 || strncmp(tag + 1, programme, p) != 0 || tag[1 + p] != '-')
		return programme;
	return tag + 1;
}

unsigned mh_vh_tirage(const char *instance, const char *etiquette)
{
	char b[160];
	unsigned char h[EVP_MAX_MD_SIZE];
	unsigned n = 0;
	int l = snprintf(b, sizeof b, "%s|%s", instance ? instance : "", etiquette);
	if (l < 0 || (size_t)l >= sizeof b || EVP_Digest(b, (size_t)l, h, &n, EVP_sha256(), nullptr) != 1 || n < 8)
		return 9999; /* au dernier palier : jamais en avance */
	uint64_t v = 0;
	for (int i = 0; i < 8; i++)
		v = v << 8 | h[i];
	return (unsigned)(v % 10000);
}

/* Étalement reçu, ou celui d'origine (10 % au jour 0, 50 % au jour 3, tous au jour 7). */
static void paliers(const json_t *r, version *v)
{
	size_t n = json_array_size(r);
	json_int_t jour = -1, part = -1;
	bool bon = json_is_array(r) && n >= 1 && n <= MH_VH_PALIERS_MAX;
	for (size_t i = 0; bon && i < n; i++) {
		const json_t *p = json_array_get(r, i), *a = json_array_get(p, 0), *b = json_array_get(p, 1);
		bon = json_array_size(p) == 2 && json_is_integer(a) && json_is_integer(b) && json_integer_value(a) > jour &&
		      json_integer_value(a) <= 365 && json_integer_value(b) > part && json_integer_value(b) <= 100;
		if (bon) {
			v->jour[i] = (int)(jour = json_integer_value(a));
			v->part[i] = (int)(part = json_integer_value(b));
		}
	}
	v->paliers = (int)n;
	if (!bon || part != 100) {
		static const int J[] = {0, 3, 7}, P[] = {10, 50, 100};
		memcpy(v->jour, J, sizeof J);
		memcpy(v->part, P, sizeof P);
		v->paliers = 3;
	}
}

/* Une entrée du relevé ; faux si elle est inutilisable. */
static bool lire(const json_t *e, version *v)
{
	*v = (version){.tag = texte(e, "tag"), .date = texte(e, "published_at")};
	if (!v->tag || !mh_vh_etiquette(v->tag, strlen(v->tag), &v->rang) || !date(v->date, &v->publiee))
		return false;
	const char *g = texte(e, "severity"), *s = texte(e, "state");
	for (int k = 1; g && k < 3; k++)
		if (!strcmp(g, GRAVITES[k]))
			v->gravite = k;
	v->etat = !s ? E_INCONNUE : !strcmp(s, "installee") ? E_INSTALLEE : !strcmp(s, "disponible") ? E_DISPONIBLE
		  : !strcmp(s, "divergente")		      ? E_DIVERGENTE
							      : E_INCONNUE;
	v->suspendue = !json_is_false(json_object_get(e, "suspended"));
	paliers(json_object_get(e, "rollout"), v);
	v->fr = json_object_get(e, "fr");
	v->en = json_object_get(e, "en");
	return true;
}

/* Premier palier qui atteint ce hub : secondes Unix de l'annonce. */
static int64_t echeance(const version *v, const char *instance)
{
	if (v->gravite)
		return INT64_MIN; /* faille ou défaut grave : tous, tout de suite */
	unsigned t = mh_vh_tirage(instance, v->tag);
	int k = 0;
	while (k < v->paliers - 1 && t >= (unsigned)v->part[k] * 100)
		k++;
	return v->publiee + (int64_t)v->jour[k] * 86400;
}

/* Résumé en texte simple : sans caractère de contrôle ni de sens d'écriture, borné ; null si vide. */
static json_t *resume(const json_t *t)
{
	char out[MH_VH_RESUME_MAX * 4 + 1];
	const unsigned char *s = (const unsigned char *)json_string_value(t);
	size_t n = s ? json_string_length(t) : 0, m = 0, car = 0;
	for (size_t i = 0; i < n && car < MH_VH_RESUME_MAX;) {
		size_t l = s[i] < 0x80 ? 1 : s[i] < 0xE0 ? 2 : s[i] < 0xF0 ? 3 : 4;
		if (l > n - i)
			break;
		unsigned c = l == 1 ? s[i] : l == 2 ? (s[i] & 0x1Fu) : l == 3 ? (s[i] & 0x0Fu) : (s[i] & 0x07u);
		for (size_t k = 1; k < l; k++)
			c = c << 6 | (s[i + k] & 0x3Fu);
		bool non = c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0x61C || (c >= 0x200B && c <= 0x200F) ||
			   (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF;
		if (!non) {
			memcpy(out + m, s + i, l);
			m += l;
			car++;
		}
		i += l;
	}
	return m ? json_stringn(out, m) : json_null();
}

/* La plus haute gravité des versions gardées qui manquent ici, jusqu'à `v` comprise. */
static const char *gravite(const version *t, size_t n, const version *v)
{
	int g = v->gravite;
	for (size_t i = 0; i < n; i++)
		if (t[i].gardee && t[i].etat != E_INSTALLEE && mh_vh_comparer(&t[i].rang, &v->rang) < 0 && t[i].gravite > g)
			g = t[i].gravite;
	return GRAVITES[g];
}

static bool contient(const json_t *vues, const char *tag)
{
	size_t i;
	const json_t *x;
	json_array_foreach(vues, i, x)
		if (json_is_string(x) && !strcmp(json_string_value(x), tag))
			return true;
	return false;
}

static json_t *ou_null(const char *s)
{
	return s ? json_string(s) : json_null();
}

/* Date UTC, ou null si elle n'a pas de sens. */
static json_t *date_json(int64_t s)
{
	char b[32];
	time_t t = (time_t)s;
	struct tm tm;
	return gmtime_r(&t, &tm) && strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%SZ", &tm) > 0 ? json_string(b) : json_null();
}

json_t *mh_vh_decider(const json_t *releve, const char *instance, bool candidates, const json_t *vues, int64_t maintenant)
{
	version *t = calloc(MH_VH_ENTREES_MAX, sizeof *t);
	if (!t)
		return nullptr;
	size_t n = 0, i;
	const json_t *e, *items = json_object_get(releve, "items");
	bool present = json_is_object(releve) && json_integer_value(json_object_get(releve, "v")) == 1 && json_is_array(items);
	bool partiel = present && json_integer_value(json_object_get(releve, "ignored")) != 0;
	json_array_foreach(present ? items : nullptr, i, e) {
		if (n < MH_VH_ENTREES_MAX && lire(e, &t[n]))
			n++;
		else
			partiel = true;
	}
	const char *installee = present ? texte(releve, "installed_tag") : nullptr;
	mh_vh_rang ri = {0};
	if (installee && !mh_vh_etiquette(installee, strlen(installee), &ri))
		installee = nullptr;
	bool rc = candidates || (installee && ri.n[3] == 0);
	/* Plus haute version déjà contenue : zéro partout si aucune, plus bas que toute étiquette. */
	mh_vh_rang plancher = installee ? ri : (mh_vh_rang){0};
	for (size_t k = 0; k < n; k++)
		if (t[k].etat == E_INSTALLEE && mh_vh_comparer(&t[k].rang, &plancher) > 0)
			plancher = t[k].rang;

	const version *haute = nullptr, *annoncee = nullptr, *vue = nullptr, *reprise = nullptr;
	bool attente = false, installee_suspendue = false;
	int cachees = 0;
	for (size_t k = 0; k < n; k++) {
		version *v = &t[k];
		if (v->suspendue && installee && !strcmp(installee, v->tag))
			installee_suspendue = true;
		v->gardee = !v->suspendue && (rc || v->rang.n[3] == 1);
		bool nouvelle = mh_vh_comparer(&v->rang, &plancher) > 0;
		if (!v->gardee) {
			cachees += !v->suspendue && nouvelle;
			continue;
		}
		if (!haute || mh_vh_comparer(&v->rang, &haute->rang) > 0)
			haute = v;
		if (nouvelle && v->etat == E_DIVERGENTE && echeance(v, instance) <= maintenant &&
		    (!reprise || mh_vh_comparer(&v->rang, &reprise->rang) > 0))
			reprise = v;
		if (!nouvelle || v->etat != E_DISPONIBLE)
			continue;
		if (echeance(v, instance) <= maintenant) {
			if (!annoncee || mh_vh_comparer(&v->rang, &annoncee->rang) > 0)
				annoncee = v;
		} else {
			attente = true;
		}
		if (contient(vues, v->tag) && (!vue || mh_vh_comparer(&v->rang, &vue->rang) > 0))
			vue = v;
	}
	if (annoncee && (!vue || mh_vh_comparer(&annoncee->rang, &vue->rang) > 0))
		vue = annoncee;
	/* À reprendre à la main : seulement une correction grave, et si rien n'est installable ici. */
	if (reprise && (vue || gravite(t, n, reprise) == GRAVITES[0]))
		reprise = nullptr;

	const char *lue = present ? texte(releve, "checked_at") : nullptr, *essayee = present ? texte(releve, "tried_at") : nullptr;
	int64_t tl = 0, te = 0;
	lue = date(lue, &tl) ? lue : nullptr;
	essayee = date(essayee, &te) ? essayee : nullptr;
	bool reussie = present && lue && json_is_true(json_object_get(releve, "ok"));
	bool inachevee = present && !json_is_false(json_object_get(releve, "unfinished"));

	const char *st = "non_verifiable", *raison = nullptr;
	if (!present)
		raison = "no_report";
	else if (!reussie)
		raison = "failed";
	else if (maintenant - tl > MH_VH_PERIME_S || tl - maintenant > MH_VH_PERIME_S)
		raison = "stale";
	else if (vue)
		st = "disponible";
	else if (inachevee)
		raison = "unfinished";
	else if (partiel)
		raison = "partial";
	else if (n == 0)
		st = "aucune_publiee";
	else if (!haute)
		st = "aucune_proposee";
	else if (haute->etat == E_INCONNUE && mh_vh_comparer(&haute->rang, &plancher) > 0)
		raison = "history";
	else if (haute->etat == E_DIVERGENTE && mh_vh_comparer(&haute->rang, &plancher) > 0)
		st = "divergente";
	else
		st = attente ? "non_annoncee" : "a_jour";

	json_t *jv = json_null(), *jm = json_null(), *jb = json_null();
	if (vue) {
		bool dite = vue == annoncee || echeance(vue, instance) <= maintenant;
		jv = json_pack("{s:s, s:s, s:s, s:o, s:o, s:b, s:o}", "tag", vue->tag, "published_at", vue->date, "severity",
			       gravite(t, n, vue), "fr", resume(vue->fr), "en", resume(vue->en), "announced", dite, "due_at",
			       dite ? json_null() : date_json(echeance(vue, instance)));
	}
	if (reprise)
		jm = json_pack("{s:s, s:s, s:s, s:o, s:o}", "tag", reprise->tag, "published_at", reprise->date, "severity",
			       gravite(t, n, reprise), "fr", resume(reprise->fr), "en", resume(reprise->en));
	const version *b = annoncee ? annoncee : reprise;
	if (b)
		jb = json_pack("{s:s, s:s, s:o, s:o, s:b}", "tag", b->tag, "severity", gravite(t, n, b), "fr", resume(b->fr),
			       "en", resume(b->en), "manual", b == reprise);
	free(t);
	return json_pack("{s:s, s:o, s:o, s:o, s:b, s:b, s:o, s:b, s:i, s:o, s:o, s:o}", "state", st, "reason", ou_null(raison),
			 "checked_at", ou_null(lue), "tried_at", ou_null(essayee), "last_ok", reussie, "unfinished", inachevee,
			 "installed_tag", ou_null(installee), "installed_suspended", installee_suspendue,
			 "hidden_candidates", cachees, "version", jv, "manual", jm, "banner", jb);
}
