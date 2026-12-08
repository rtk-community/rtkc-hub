// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Écriture du JSON de `GET /adm/api/v1/virtual` (docs/contrats/admin-api.md § 6.2).

#define _POSIX_C_SOURCE 200809L

#include "admin/virtuels.h"

#include <math.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
	RESERVE = 512, // octets gardés pour les totaux et la fin du document
};

struct tampon {
	char *p;
	size_t n;
	size_t cap;
	bool erreur;
};

static void ajouter(struct tampon *t, const char *o, size_t n)
{
	if (t->erreur) {
		return;
	}
	size_t besoin;
	if (ckd_add(&besoin, t->n, n) || ckd_add(&besoin, besoin, (size_t)1)) {
		t->erreur = true;
		return;
	}
	if (besoin > t->cap || t->p == nullptr) {
		size_t cap = t->cap > 0 ? t->cap : 4096;
		while (cap < besoin) {
			if (ckd_mul(&cap, cap, (size_t)2)) {
				t->erreur = true;
				return;
			}
		}
		char *p = realloc(t->p, cap);
		if (p == nullptr) {
			t->erreur = true;
			return;
		}
		t->p = p;
		t->cap = cap;
	}
	memcpy(t->p + t->n, o, n);
	t->n += n;
	t->p[t->n] = '\0';
}

static void texte(struct tampon *t, const char *s)
{
	ajouter(t, s, strlen(s));
}

// Chaîne JSON : octets hors de 0x20-0x7E, « " » et « \ » écrits \u00XX (comme les événements,
// evenements.md § 3) : la sortie est de l'ASCII, toujours valide, et deux noms différents ne
// donnent jamais la même chaîne. nullptr : null.
static void chaine(struct tampon *t, const char *s)
{
	static const char HEX[] = "0123456789abcdef";
	if (s == nullptr) {
		texte(t, "null");
		return;
	}
	ajouter(t, "\"", 1);
	const char *debut = s;
	for (const char *o = s; *o != '\0'; o++) {
		unsigned char c = (unsigned char)*o;
		if (c < 0x20 || c > 0x7e || c == '"' || c == '\\') {
			ajouter(t, debut, (size_t)(o - debut));
			char u[6] = {'\\', 'u', '0', '0', HEX[c >> 4], HEX[c & 15]};
			ajouter(t, u, sizeof u);
			debut = o + 1;
		}
	}
	texte(t, debut);
	ajouter(t, "\"", 1);
}

static void entier(struct tampon *t, uint64_t v)
{
	char b[24];
	int r = snprintf(b, sizeof b, "%llu", (unsigned long long)v);
	if (r > 0 && (size_t)r < sizeof b) {
		ajouter(t, b, (size_t)r);
	}
}

static void booleen(struct tampon *t, bool v)
{
	texte(t, v ? "true" : "false");
}

// « ,"nom": » (le premier champ d'un objet s'écrit sans virgule : `premier`).
static void cle(struct tampon *t, const char *nom, bool premier)
{
	if (!premier) {
		ajouter(t, ",", 1);
	}
	ajouter(t, "\"", 1);
	texte(t, nom);
	ajouter(t, "\":", 2);
}

[[nodiscard]] bool virtuels_heure(int64_t ms, char heure[VIRTUELS_HEURE_TAILLE])
{
	if (ms < 0) {
		return false;
	}
	time_t s = (time_t)(ms / 1000);
	struct tm tm;
	if (gmtime_r(&s, &tm) == nullptr || tm.tm_year + 1900 > 9999) {
		return false;
	}
	int r = snprintf(heure, VIRTUELS_HEURE_TAILLE, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900,
			 tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, (int)(ms % 1000));
	return r == VIRTUELS_HEURE_TAILLE - 1;
}

[[nodiscard]] const char *virtuels_nom_exclusion(enum virtuels_exclusion x)
{
	switch (x) {
	case VIRTUELS_CANDIDATE:
		return nullptr;
	case VIRTUELS_HORS_TABLE:
		return "not_in_sourcetable";
	case VIRTUELS_LIGNE_VIRTUELLE:
		return "virtual_line";
	case VIRTUELS_NO_NEAR:
		return "no_near";
	case VIRTUELS_SSR:
		return "ssr";
	case VIRTUELS_SANS_POSITION:
		return "no_position";
	case VIRTUELS_ARRET_URGENCE:
		return "emergency_stop";
	case VIRTUELS_PPP_RTK:
		return "ppp_rtk";
	}
	return "other";
}

static void types(struct tampon *t, const struct types_rtcm *x)
{
	ajouter(t, "[", 1);
	for (size_t k = 0; k < x->nb; k++) {
		if (k > 0) {
			ajouter(t, ",", 1);
		}
		entier(t, x->types[k]);
	}
	ajouter(t, "]", 1);
}

static void filtre(struct tampon *t, const struct cfg_rtcm_filter *f)
{
	if (f == nullptr) {
		texte(t, "null");
		return;
	}
	texte(t, "{\"pass\":");
	types(t, &f->pass);
	texte(t, ",\"convert\":[");
	for (size_t k = 0; k < f->nb_convert; k++) {
		texte(t, k > 0 ? ",{\"types\":" : "{\"types\":");
		types(t, &f->convert[k].types);
		texte(t, f->convert[k].conversion == CONVERSION_MSM7_3 ? ",\"conversion\":\"msm7_3\"}"
								      : ",\"conversion\":\"msm7_4\"}");
	}
	texte(t, "]}");
}

static void montage(struct tampon *t, const struct virtuels_montage *m)
{
	ajouter(t, "{", 1);
	cle(t, "name", true);
	chaine(t, m->nom);
	cle(t, "type", false);
	texte(t, m->genre == VIRTUELS_VBS ? "\"vbs\"" : "\"near\"");
	cle(t, "in_sourcetable", false);
	booleen(t, m->dans_table);
	cle(t, "rtcm_filter", false);
	filtre(t, m->filtre);
	cle(t, "rovers", false);
	entier(t, m->rovers);
	cle(t, "rovers_previous_filter", false);
	entier(t, m->rovers_filtre_ancien);
	ajouter(t, "}", 1);
}

static void rover(struct tampon *t, const struct virtuels_rover *r)
{
	ajouter(t, "{", 1);
	cle(t, "id", true);
	entier(t, r->id);
	cle(t, "mountpoint", false);
	chaine(t, r->montage);
	cle(t, "served_by", false);
	texte(t, r->service == VIRTUELS_BASE ? "\"base\"" : (r->service == VIRTUELS_PAR_VBS ? "\"vbs\"" : "\"none\""));
	cle(t, "base", false);
	chaine(t, r->service == VIRTUELS_BASE ? r->base : nullptr);
	cle(t, "distance_km", false);
	if (r->service == VIRTUELS_BASE && isfinite(r->distance_m) && r->distance_m >= 0 && r->distance_m < 1e8) {
		char d[32];
		int k = snprintf(d, sizeof d, "%.1f", r->distance_m / 1000.0);
		if (k > 0 && (size_t)k < sizeof d) {
			ajouter(t, d, (size_t)k);
		} else {
			texte(t, "null");
		}
	} else {
		texte(t, "null");
	}
	cle(t, "choice_time", false);
	char h[VIRTUELS_HEURE_TAILLE];
	if (r->choix_unix_ms > 0 && virtuels_heure(r->choix_unix_ms, h)) {
		chaine(t, h);
	} else {
		texte(t, "null");
	}
	cle(t, "switches", false);
	entier(t, r->bascules);
	cle(t, "last_reason", false);
	chaine(t, r->raison);
	cle(t, "user", false);
	chaine(t, r->compte);
	ajouter(t, "}", 1);
}

static void base(struct tampon *t, const struct virtuels_base *b)
{
	ajouter(t, "{", 1);
	cle(t, "mountpoint", true);
	chaine(t, b->nom);
	cle(t, "near_candidate", false);
	booleen(t, b->exclusion == VIRTUELS_CANDIDATE);
	cle(t, "exclusion", false);
	chaine(t, virtuels_nom_exclusion(b->exclusion));
	cle(t, "rovers", false);
	entier(t, b->rovers);
	cle(t, "virtual_rovers", false);
	entier(t, b->rovers_virtuels);
	ajouter(t, "}", 1);
}

// Une entrée de plus si elle tient (borne du corps) ; sinon retirée, et `*coupe` passe à vrai.
// Rend faux quand il ne faut plus rien ajouter.
[[nodiscard]] static bool tenir(struct tampon *t, size_t avant, bool *coupe)
{
	if (t->erreur) {
		return false;
	}
	if (t->n + RESERVE > VIRTUELS_CORPS_MAX) {
		t->n = avant;
		t->p[t->n] = '\0';
		*coupe = true;
		return false;
	}
	return true;
}

[[nodiscard]] bool virtuels_ecrire(const struct virtuels_etat *e, char **corps, size_t *n)
{
	*corps = nullptr;
	*n = 0;
	struct tampon t = {0};
	bool coupe = false;
	texte(&t, "{\"mountpoints\":[");
	size_t m = e->nb_montages < VIRTUELS_MONTAGES_MAX ? e->nb_montages : VIRTUELS_MONTAGES_MAX;
	bool coupe_montages = m < e->total_montages;
	for (size_t k = 0; k < m && !coupe; k++) {
		size_t avant = t.n;
		if (k > 0) {
			ajouter(&t, ",", 1);
		}
		montage(&t, &e->montages[k]);
		if (!tenir(&t, avant, &coupe)) {
			break;
		}
	}
	texte(&t, "],\"mountpoints_total\":");
	entier(&t, e->total_montages);
	texte(&t, ",\"rovers\":[");
	size_t r = e->nb_rovers < VIRTUELS_ROVERS_MAX ? e->nb_rovers : VIRTUELS_ROVERS_MAX;
	bool coupe_rovers = r < e->total_rovers;
	for (size_t k = 0; k < r && !coupe; k++) {
		size_t avant = t.n;
		if (k > 0) {
			ajouter(&t, ",", 1);
		}
		rover(&t, &e->rovers[k]);
		if (!tenir(&t, avant, &coupe)) {
			break;
		}
	}
	texte(&t, "],\"rovers_total\":");
	entier(&t, e->total_rovers);
	texte(&t, ",\"bases\":[");
	size_t b = e->nb_bases < VIRTUELS_BASES_MAX ? e->nb_bases : VIRTUELS_BASES_MAX;
	bool coupe_bases = b < e->total_bases;
	for (size_t k = 0; k < b && !coupe; k++) {
		size_t avant = t.n;
		if (k > 0) {
			ajouter(&t, ",", 1);
		}
		base(&t, &e->bases[k]);
		if (!tenir(&t, avant, &coupe)) {
			break;
		}
	}
	texte(&t, "],\"bases_total\":");
	entier(&t, e->total_bases);
	texte(&t, ",\"truncated\":");
	booleen(&t, coupe || coupe_montages || coupe_rovers || coupe_bases);
	texte(&t, "}\n");
	if (t.erreur) {
		free(t.p);
		return false;
	}
	// Capacité ramenée à la taille (doublée en écrivant, elle irait jusqu'au double du corps) ;
	// si realloc échoue, le tampon d'origine reste bon.
	char *juste = realloc(t.p, t.n + 1);
	*corps = juste != nullptr ? juste : t.p;
	*n = t.n;
	return true;
}
