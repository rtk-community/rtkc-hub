// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// caster.yaml de l'ancien caster : voir plan.h.

#define _POSIX_C_SOURCE 200809L

#include "reprise/plan.h"

#include <stdckdint.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "commun/nombre.h"

enum sorte_cle {
	S_TEXTE,
	S_SECRET,           // jamais affiché
	S_BOOL,             // booléen : forme de l'ancien ramenée à true/false
	S_PORT_ECOUTE,      // listen.port : 0 valait 2101 chez l'ancien
	S_FICHIER,          // fichier lu par le caster : copié
	S_JOURNAL,          // fichier écrit par le caster : chemin gardé
	S_LISTE,            // correspondance ou séquence de correspondances (`enfants`)
	S_SANS_EQUIVALENT,  // connu de l'ancien, pas encore du nouveau (caster-yaml.md, dernière table)
};

struct cle {
	const char *nom;
	enum sorte_cle sorte;
	const struct cle *enfants;
	enum fichier_genre genre;
};

// Clés de l'ancien caster, d'après docs/contrats/caster-yaml.md (sans les extensions du
// nouveau) ; chaque table finit par un nom nul.
static const struct cle cles_listen[] = {
	{ "ip", S_TEXTE, nullptr, 0 },
	{ "port", S_PORT_ECOUTE, nullptr, 0 },
	{ "tls", S_BOOL, nullptr, 0 },
	{ "tls_full_certificate_chain", S_FICHIER, nullptr, FG_TLS_CERTIFICAT },
	{ "tls_private_key", S_FICHIER, nullptr, FG_TLS_CLE },
	{ "no_adm", S_BOOL, nullptr, 0 },
	{ "proxy_protocol", S_BOOL, nullptr, 0 },
	{ "queue_size", S_TEXTE, nullptr, 0 },
	{},
};

static const struct cle cles_proxy[] = {
	{ "host", S_TEXTE, nullptr, 0 },
	{ "port", S_TEXTE, nullptr, 0 },
	{ "table_refresh_delay", S_TEXTE, nullptr, 0 },
	{ "filter_file", S_FICHIER, nullptr, FG_FILTRE },
	{},
};

static const struct cle cles_vbs[] = {
	{ "host", S_TEXTE, nullptr, 0 },
	{ "port", S_TEXTE, nullptr, 0 },
	{ "vbs_min_km", S_TEXTE, nullptr, 0 },
	{ "vbs_max_km", S_TEXTE, nullptr, 0 },
	{ "hysteresis_m", S_TEXTE, nullptr, 0 },
	{ "vbs_mountpoint", S_TEXTE, nullptr, 0 },
	{},
};

static const struct cle cles_syslog[] = {
	{ "facility", S_TEXTE, nullptr, 0 },
	{ "log_level", S_TEXTE, nullptr, 0 },
	{},
};

static const struct cle cles_graylog[] = {
	{ "host", S_TEXTE, nullptr, 0 },
	{ "port", S_TEXTE, nullptr, 0 },
	{ "uri", S_TEXTE, nullptr, 0 },
	{ "tls", S_BOOL, nullptr, 0 },
	{ "log_level", S_TEXTE, nullptr, 0 },
	{ "retry_delay", S_TEXTE, nullptr, 0 },
	{ "queue_max_size", S_TEXTE, nullptr, 0 },
	{ "drainfile", S_TEXTE, nullptr, 0 },
	{ "bulk_max_size", S_TEXTE, nullptr, 0 },
	{ "authorization", S_SECRET, nullptr, 0 },
	{},
};

static const struct cle cles_convert[] = {
	{ "types", S_TEXTE, nullptr, 0 },
	{ "conversion", S_TEXTE, nullptr, 0 },
	{},
};

static const struct cle cles_rtcm_filter[] = {
	{ "apply", S_TEXTE, nullptr, 0 },
	{ "pass", S_TEXTE, nullptr, 0 },
	{ "convert", S_LISTE, cles_convert, 0 },
	{},
};

static const struct cle cles_racine[] = {
	{ "listen", S_LISTE, cles_listen, 0 },
	{ "proxy", S_LISTE, cles_proxy, 0 },
	{ "vbs", S_LISTE, cles_vbs, 0 },
	{ "syslog", S_LISTE, cles_syslog, 0 },
	{ "graylog", S_LISTE, cles_graylog, 0 },
	{ "rtcm_filter", S_LISTE, cles_rtcm_filter, 0 },
	{ "trusted_http_proxy", S_TEXTE, nullptr, 0 },
	{ "trusted_http_ip_header", S_TEXTE, nullptr, 0 },
	{ "host_auth_file", S_FICHIER, nullptr, FG_HOST_AUTH },
	{ "blocklist_file", S_FICHIER, nullptr, FG_BLOCKLIST },
	{ "source_auth_file", S_FICHIER, nullptr, FG_SOURCE_AUTH },
	{ "sourcetable_file", S_FICHIER, nullptr, FG_SOURCETABLE },
	{ "access_log", S_JOURNAL, nullptr, 0 },
	{ "log", S_JOURNAL, nullptr, 0 },
	{ "log_level", S_TEXTE, nullptr, 0 },
	{ "hysteresis_m", S_TEXTE, nullptr, 0 },
	{ "backlog_socket", S_TEXTE, nullptr, 0 },
	{ "backlog_evbuffer", S_TEXTE, nullptr, 0 },
	{ "admin_user", S_TEXTE, nullptr, 0 },
	{ "ntripsrv_default_read_timeout", S_TEXTE, nullptr, 0 },
	{ "ntripsrv_default_write_timeout", S_TEXTE, nullptr, 0 },
	{ "ntripcli_default_read_timeout", S_TEXTE, nullptr, 0 },
	{ "ntripcli_default_write_timeout", S_TEXTE, nullptr, 0 },
	{ "source_read_timeout", S_TEXTE, nullptr, 0 },
	{ "idle_max_delay", S_TEXTE, nullptr, 0 },
	{ "http_content_length_max", S_TEXTE, nullptr, 0 },
	{ "http_header_max_size", S_TEXTE, nullptr, 0 },
	// Connues de l'ancien, pas encore lues par le nouveau (synchronisation et fichiers servis,
	// étape 9) : le nouveau les ignore avec un avertissement « clé inconnue ».
	{ "node", S_SANS_EQUIVALENT, nullptr, 0 },
	{ "syncer_auth", S_SANS_EQUIVALENT, nullptr, 0 },
	{ "endpoint", S_SANS_EQUIVALENT, nullptr, 0 },
	{ "webroots", S_SANS_EQUIVALENT, nullptr, 0 },
	{},
};

[[nodiscard]] static const struct cle *chercher_cle(const struct cle *table, const char *nom)
{
	for (const struct cle *c = table; c != nullptr && c->nom != nullptr; c++) {
		if (strcmp(c->nom, nom) == 0) {
			return c;
		}
	}
	return nullptr;
}

enum { CHEMIN_MAX = 256 };

struct lecture {
	struct plan *p;
	size_t cap_fichiers;
	size_t cap_correctifs;
};

[[nodiscard]] static bool ajouter_correctif(struct lecture *l, unsigned long ligne, unsigned long ligne_valeur,
					    const char *cle, const char *valeur, const char *raison)
{
	struct plan *p = l->p;
	if (p->nb_correctifs == l->cap_correctifs) {
		size_t c;
		if (ckd_mul(&c, l->cap_correctifs == 0 ? (size_t)8 : l->cap_correctifs, (size_t)2)) {
			return false;
		}
		struct plan_correctif *nv = realloc(p->correctifs, c * sizeof *nv);
		if (nv == nullptr) {
			return false;
		}
		p->correctifs = nv;
		l->cap_correctifs = c;
	}
	struct plan_correctif c = { .ligne = ligne, .ligne_valeur = ligne_valeur, .cle = strdup(cle), .valeur = strdup(valeur), .raison = strdup(raison) };
	if (c.cle == nullptr || c.valeur == nullptr || c.raison == nullptr) {
		free(c.cle);
		free(c.valeur);
		free(c.raison);
		return false;
	}
	p->correctifs[p->nb_correctifs++] = c;
	return true;
}

// Ligne où corriger une valeur : la sienne si elle est écrite seule sur une ligne après la clé,
// sinon celle de la clé (valeur vide comprise).
[[nodiscard]] static unsigned long ligne_valeur(const struct yaml_paire *paire)
{
	const struct yaml_noeud *v = paire->valeur;
	return v->genre == YAML_SCALAIRE && v->ligne > paire->ligne ? v->ligne : paire->ligne;
}

[[nodiscard]] static bool ajouter_fichier(struct lecture *l, const struct cle *c, const char *chemin,
					  const struct yaml_paire *paire)
{
	struct plan *p = l->p;
	if (p->nb_fichiers == l->cap_fichiers) {
		size_t n;
		if (ckd_mul(&n, l->cap_fichiers == 0 ? (size_t)8 : l->cap_fichiers, (size_t)2)) {
			return false;
		}
		struct plan_fichier *nv = realloc(p->fichiers, n * sizeof *nv);
		if (nv == nullptr) {
			return false;
		}
		p->fichiers = nv;
		l->cap_fichiers = n;
	}
	struct plan_fichier f = {
		.genre = c->genre,
		.chemin_cle = strdup(chemin),
		.valeur = strdup(paire->valeur->texte),
		.cle = strdup(paire->cle),
		.ligne = paire->ligne,
		.ligne_valeur = ligne_valeur(paire),
	};
	if (f.chemin_cle == nullptr || f.valeur == nullptr || f.cle == nullptr) {
		free(f.chemin_cle);
		free(f.valeur);
		free(f.cle);
		return false;
	}
	p->fichiers[p->nb_fichiers++] = f;
	return true;
}

// Sens d'un booléen pour l'ancien caster (defauts.md § 3) : faux pour false, no, off (toute
// casse) et 0 ; vrai pour toute autre valeur, vide comprise.
[[nodiscard]] static bool ancien_booleen(const struct yaml_noeud *v)
{
	if (v->genre != YAML_SCALAIRE) {
		return true;
	}
	const char *t = v->texte;
	return !(strcasecmp(t, "false") == 0 || strcasecmp(t, "no") == 0 || strcasecmp(t, "off") == 0 ||
		 strcmp(t, "0") == 0);
}

// Forme admise par le nouveau caster (caster-yaml.md) : 1 vrai, 0 faux, -1 refusée.
[[nodiscard]] static int nouveau_booleen(const struct yaml_noeud *v)
{
	if (v->genre != YAML_SCALAIRE) {
		return -1;
	}
	const char *t = v->texte;
	if (strcasecmp(t, "true") == 0 || strcasecmp(t, "yes") == 0 || strcasecmp(t, "on") == 0) {
		return 1;
	}
	if (strcasecmp(t, "false") == 0 || strcasecmp(t, "no") == 0 || strcasecmp(t, "off") == 0) {
		return 0;
	}
	return -1;
}

[[nodiscard]] static bool feuille(struct lecture *l, const struct cle *c, const struct yaml_paire *paire,
				  const char *chemin)
{
	const struct yaml_noeud *v = paire->valeur;
	char raison[512];
	if (c->sorte == S_BOOL) {
		bool a = ancien_booleen(v);
		int n = nouveau_booleen(v);
		if (n == (a ? 1 : 0)) {
			return true;
		}
		if (v->genre == YAML_NUL) {
			snprintf(raison, sizeof raison,
				 "valeur vide : l'ancien caster la lisait « vrai » (defauts.md § 3) ; écrite true pour "
				 "garder le même comportement (à vérifier : c'était peut-être un oubli)");
		} else if (v->genre == YAML_SCALAIRE) {
			char *e = reprise_echapper(v->texte, v->longueur);
			if (e == nullptr) {
				return false;
			}
			snprintf(raison, sizeof raison,
				 "« %s » : l'ancien caster lisait %s (faux seulement pour false, no, off et 0, "
				 "defauts.md § 3) ; le nouveau n'admet que true/false, yes/no, on/off : écrit %s",
				 e, a ? "vrai" : "faux", a ? "true" : "false");
			free(e);
		} else {
			return true; // liste à la place d'un booléen : le chargement du nouveau le dira
		}
		return ajouter_correctif(l, paire->ligne, ligne_valeur(paire), paire->cle, a ? "true" : "false", raison);
	}
	if (c->sorte == S_PORT_ECOUTE && v->genre == YAML_SCALAIRE) {
		int64_t port;
		if (nombre_lire_entier(v->texte, &port) == NOMBRE_OK && port == 0) {
			return ajouter_correctif(l, paire->ligne, ligne_valeur(paire), paire->cle, "2101",
						 "« 0 » : l'ancien caster écoutait alors sur 2101 (defauts.md § 1) ; le "
						 "nouveau refuse 0 : écrit 2101");
		}
		return true;
	}
	if (c->sorte == S_FICHIER && v->genre == YAML_SCALAIRE && v->longueur > 0) {
		return ajouter_fichier(l, c, chemin, paire);
	}
	return true;
}

[[nodiscard]] static bool visiter(struct lecture *l, const struct yaml_noeud *n, const struct cle *table,
				  const char *chemin)
{
	char sous[CHEMIN_MAX];
	if (n->genre == YAML_SEQUENCE) {
		for (size_t k = 0; k < n->nb_elements; k++) {
			snprintf(sous, sizeof sous, "%s[%zu]", chemin, k);
			if (!visiter(l, n->elements[k], table, sous)) {
				return false;
			}
		}
		return true;
	}
	if (n->genre != YAML_CORRESPONDANCE) {
		return true;
	}
	for (size_t k = 0; k < n->nb_paires; k++) {
		const struct yaml_paire *paire = &n->paires[k];
		const struct cle *c = chercher_cle(table, paire->cle);
		if (c == nullptr || c->sorte == S_SANS_EQUIVALENT) {
			continue;
		}
		snprintf(sous, sizeof sous, "%s%s%s", chemin, chemin[0] != '\0' ? "." : "", paire->cle);
		bool ok = c->sorte == S_LISTE ? visiter(l, paire->valeur, c->enfants, sous) : feuille(l, c, paire, sous);
		if (!ok) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool plan_lire(const char *texte, size_t n, struct plan *p, struct erreur *err)
{
	*p = (struct plan){};
	erreur_effacer(err);
	p->arbre = yaml_lire(texte, n, err);
	if (p->arbre == nullptr) {
		return false;
	}
	struct lecture l = { .p = p };
	if (!visiter(&l, p->arbre, cles_racine, "")) {
		plan_liberer(p);
		erreur_fixer(err, 0, "mémoire épuisée");
		return false;
	}
	return true;
}

[[nodiscard]] bool plan_nommer(struct plan *p, size_t k, const char *nouveau_nom)
{
	const struct plan_fichier *f = &p->fichiers[k];
	if (strcmp(f->valeur, nouveau_nom) == 0) {
		return true;
	}
	struct lecture l = { .p = p, .cap_fichiers = p->nb_fichiers, .cap_correctifs = p->nb_correctifs };
	return ajouter_correctif(&l, f->ligne, f->ligne_valeur, f->cle, nouveau_nom,
				 "chemin ramené au nouveau dossier : le fichier y est copié sous ce nom");
}

// Valeur à écrire dans le texte : telle quelle si elle ne demande pas de guillemets, sinon entre
// guillemets doubles (« " » et « \ » échappés).
[[nodiscard]] static bool forme_simple(const char *v)
{
	if (v[0] == '\0') {
		return false;
	}
	unsigned char c0 = (unsigned char)v[0];
	if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') || (c0 >= '0' && c0 <= '9') || c0 == '_' ||
	      c0 == '.' || c0 == '/')) {
		return false;
	}
	for (const char *s = v; *s != '\0'; s++) {
		unsigned char c = (unsigned char)*s;
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
		      c == '/' || c == '-' || c == '+')) {
			return false;
		}
	}
	return true;
}

struct sortie {
	char *d;
	size_t n;
	size_t cap;
	bool echec;
};

static void ecrire(struct sortie *s, const char *d, size_t n)
{
	if (s->echec) {
		return;
	}
	size_t besoin;
	if (ckd_add(&besoin, s->n, n) || ckd_add(&besoin, besoin, (size_t)1)) {
		s->echec = true;
		return;
	}
	if (s->d == nullptr || besoin > s->cap) {
		size_t c = s->cap == 0 ? 4096 : s->cap;
		while (c < besoin) {
			if (ckd_mul(&c, c, (size_t)2)) {
				s->echec = true;
				return;
			}
		}
		char *nv = realloc(s->d, c);
		if (nv == nullptr) {
			s->echec = true;
			return;
		}
		s->d = nv;
		s->cap = c;
	}
	memcpy(s->d + s->n, d, n);
	s->n += n;
	s->d[s->n] = '\0';
}

static void ecrire_valeur(struct sortie *s, const char *v)
{
	if (forme_simple(v)) {
		ecrire(s, v, strlen(v));
		return;
	}
	ecrire(s, "\"", 1);
	for (const char *c = v; *c != '\0'; c++) {
		if (*c == '"' || *c == '\\') {
			ecrire(s, "\\", 1);
		}
		ecrire(s, c, 1);
	}
	ecrire(s, "\"", 1);
}

[[nodiscard]] static bool blanc(char c)
{
	return c == ' ' || c == '\t';
}

// Corrige une ligne (`d`, `n` octets, fin de ligne non comprise, « \r » final compris s'il y en
// a un) : la valeur de `cle` devient `valeur`. Faux si la clé n'est pas trouvée à sa place.
[[nodiscard]] static bool corriger_ligne(struct sortie *s, const char *d, size_t n, const struct plan_correctif *c)
{
	size_t i = 0;
	if (n >= 3 && memcmp(d, "\xEF\xBB\xBF", 3) == 0) {
		i = 3; // marque d'ordre (ligne 1)
	}
	for (;;) {
		while (i < n && d[i] == ' ') {
			i++;
		}
		if (i < n && d[i] == '-' && (i + 1 == n || blanc(d[i + 1]))) {
			i++;
			while (i < n && blanc(d[i])) {
				i++;
			}
			continue;
		}
		break;
	}
	size_t lc = strlen(c->cle);
	size_t deux_points;
	size_t debut;
	if (c->ligne_valeur != c->ligne) {
		// Valeur seule sur sa ligne, après des espaces.
		deux_points = 0;
		debut = i;
	} else {
		if (n - i < lc + 1 || memcmp(d + i, c->cle, lc) != 0 || d[i + lc] != ':') {
			return false;
		}
		deux_points = i + lc;
		debut = deux_points + 1;
	}
	while (debut < n && blanc(d[debut])) {
		debut++;
	}
	size_t fin_contenu = n;
	if (fin_contenu > 0 && d[fin_contenu - 1] == '\r') {
		fin_contenu--;
	}
	size_t fin = debut;
	if (debut < fin_contenu && (d[debut] == '\'' || d[debut] == '"')) {
		char q = d[debut];
		size_t j = debut + 1;
		while (j < fin_contenu) {
			if (q == '"' && d[j] == '\\' && j + 1 < fin_contenu) {
				j += 2;
				continue;
			}
			if (d[j] == q) {
				if (q == '\'' && j + 1 < fin_contenu && d[j + 1] == '\'') {
					j += 2;
					continue;
				}
				break;
			}
			j++;
		}
		if (j >= fin_contenu) {
			return false;
		}
		fin = j + 1;
	} else if (debut < fin_contenu && d[debut] != '#') {
		size_t j = debut;
		while (j < fin_contenu && !(d[j] == '#' && blanc(d[j - 1]))) {
			j++;
		}
		while (j > debut && blanc(d[j - 1])) {
			j--;
		}
		fin = j;
	}
	if (fin == debut && c->ligne_valeur != c->ligne) {
		return false;
	}
	if (fin == debut) {
		// Valeur vide : « clé: valeur » écrit juste après les deux-points.
		ecrire(s, d, deux_points + 1);
		ecrire(s, " ", 1);
		ecrire_valeur(s, c->valeur);
		ecrire(s, d + deux_points + 1, n - deux_points - 1);
		return true;
	}
	ecrire(s, d, debut);
	ecrire_valeur(s, c->valeur);
	ecrire(s, d + fin, n - fin);
	return true;
}

[[nodiscard]] char *plan_appliquer(const struct plan *p, const char *texte, size_t n, size_t *taille,
				   struct erreur *err)
{
	erreur_effacer(err);
	struct sortie s = {};
	ecrire(&s, "", 0);
	const char *q = texte;
	const char *fin = texte + n;
	unsigned long numero = 0;
	while (q < fin) {
		const char *nl = memchr(q, '\n', (size_t)(fin - q));
		const char *fin_ligne = nl != nullptr ? nl : fin;
		numero++;
		const struct plan_correctif *c = nullptr;
		for (size_t k = 0; k < p->nb_correctifs; k++) {
			if (p->correctifs[k].ligne_valeur == numero) {
				c = &p->correctifs[k];
			}
		}
		if (c == nullptr) {
			ecrire(&s, q, (size_t)(fin_ligne - q));
		} else if (!corriger_ligne(&s, q, (size_t)(fin_ligne - q), c)) {
			free(s.d);
			erreur_fixer(err, numero, "valeur de « %s » introuvable sur sa ligne : correction impossible", c->cle);
			return nullptr;
		}
		if (nl != nullptr) {
			ecrire(&s, "\n", 1);
		}
		q = nl != nullptr ? nl + 1 : fin;
	}
	if (s.echec) {
		free(s.d);
		erreur_fixer(err, 0, "mémoire épuisée");
		return nullptr;
	}
	*taille = s.n;
	return s.d;
}

// --- comparaison ---------------------------------------------------------------------------------

[[nodiscard]] static bool memes_arbres(const struct yaml_noeud *a, const struct yaml_noeud *b)
{
	if (a->genre != b->genre) {
		return false;
	}
	switch (a->genre) {
	case YAML_NUL:
		return true;
	case YAML_SCALAIRE:
		return a->longueur == b->longueur && memcmp(a->texte, b->texte, a->longueur) == 0;
	case YAML_SEQUENCE:
		if (a->nb_elements != b->nb_elements) {
			return false;
		}
		for (size_t k = 0; k < a->nb_elements; k++) {
			if (!memes_arbres(a->elements[k], b->elements[k])) {
				return false;
			}
		}
		return true;
	case YAML_CORRESPONDANCE:
		if (a->nb_paires != b->nb_paires) {
			return false;
		}
		for (size_t k = 0; k < a->nb_paires; k++) {
			if (strcmp(a->paires[k].cle, b->paires[k].cle) != 0 ||
			    !memes_arbres(a->paires[k].valeur, b->paires[k].valeur)) {
				return false;
			}
		}
		return true;
	}
	return false;
}

[[nodiscard]] static const struct plan_correctif *correctif(const struct plan *p, unsigned long ligne, const char *cle)
{
	const struct plan_correctif *t = nullptr;
	for (size_t k = 0; k < p->nb_correctifs; k++) {
		if (p->correctifs[k].ligne == ligne && strcmp(p->correctifs[k].cle, cle) == 0) {
			t = &p->correctifs[k];
		}
	}
	return t;
}

// Texte échappé d'une valeur pour le rapport (« (vide) » pour une valeur nulle).
[[nodiscard]] static char *montrer(const struct yaml_noeud *v)
{
	if (v->genre == YAML_NUL) {
		return strdup("(vide)");
	}
	if (v->genre != YAML_SCALAIRE) {
		return strdup("(liste)");
	}
	return reprise_echapper(v->texte, v->longueur);
}

static void comparer_feuille(const struct plan *p, const struct cle *c, const struct yaml_paire *ancienne,
			     const struct yaml_noeud *a, const struct yaml_noeud *n, const char *chemin,
			     struct reprise_rapport *r)
{
	const char *rub = "réglage";
	bool secret = c != nullptr && c->sorte == S_SECRET;
	const struct plan_correctif *k = ancienne != nullptr ? correctif(p, ancienne->ligne, ancienne->cle) : nullptr;
	bool egal;
	if (k != nullptr) {
		egal = n->genre == YAML_SCALAIRE && strcmp(n->texte, k->valeur) == 0;
	} else {
		egal = memes_arbres(a, n);
	}
	char *va = secret ? strdup("(secret, non affiché)") : montrer(a);
	char *vn = secret ? strdup("(secret, non affiché)") : montrer(n);
	if (va == nullptr || vn == nullptr) {
		free(va);
		free(vn);
		r->memoire_epuisee = true;
		return;
	}
	unsigned long ligne = ancienne != nullptr ? ancienne->ligne : a->ligne;
	if (!egal) {
		rapport_ajouter(r, REPRISE_DIFFERENT, rub, chemin, "ligne %lu : « %s » dans l'ancien, « %s » dans le nouveau%s",
				ligne, va, vn, k != nullptr ? " (correction attendue non retrouvée)" : "");
	} else if (k != nullptr) {
		rapport_ajouter(r, REPRISE_CONVERTI, rub, chemin, "ligne %lu : %s", ligne, k->raison);
	} else if (secret) {
		rapport_ajouter(r, REPRISE_IDENTIQUE, rub, chemin, "ligne %lu : valeur secrète identique (non affichée)", ligne);
	} else {
		rapport_ajouter(r, REPRISE_IDENTIQUE, rub, chemin, "ligne %lu : « %s »", ligne, va);
	}
	if (c != nullptr && c->sorte == S_JOURNAL && a->genre == YAML_SCALAIRE && egal) {
		rapport_ajouter(r, REPRISE_REMARQUE, "journal", chemin, "%s",
				a->texte[0] == '/'
					? "chemin absolu : le nouveau caster écrit dans le même fichier que l'ancien ; il le fait "
					  "tourner chaque jour et efface les fichiers datés « nom.AAAA-MM-JJ » pour qu'aucune ligne "
					  "ne dépasse log_retention_days jours (182 par défaut ; 0 : comme l'ancien)"
					: "chemin relatif : le nouveau journal sera dans le nouveau dossier ; les anciens "
					  "journaux restent dans l'ancien dossier (non repris)");
	}
	free(va);
	free(vn);
}

static void comparer_noeuds(const struct plan *p, const struct yaml_noeud *a, const struct yaml_noeud *n,
			    const struct cle *table, const struct cle *c, const struct yaml_paire *ancienne,
			    const char *chemin, struct reprise_rapport *r);

static void comparer_correspondances(const struct plan *p, const struct yaml_noeud *a, const struct yaml_noeud *n,
				     const struct cle *table, const char *chemin, struct reprise_rapport *r)
{
	char sous[CHEMIN_MAX];
	for (size_t k = 0; k < a->nb_paires; k++) {
		const struct yaml_paire *pa = &a->paires[k];
		const struct yaml_paire *pn = yaml_chercher(n, pa->cle);
		const struct cle *c = chercher_cle(table, pa->cle);
		snprintf(sous, sizeof sous, "%s%s%s", chemin, chemin[0] != '\0' ? "." : "", pa->cle);
		if (c == nullptr || c->sorte == S_SANS_EQUIVALENT) {
			enum reprise_statut s = c == nullptr ? REPRISE_INCONNU : REPRISE_SANS_EQUIVALENT;
			const char *quoi =
				c == nullptr ? "clé inconnue de l'ancien caster (il refusait de démarrer avec), gardée telle "
					       "quelle ; valeur non affichée"
					     : "BLOQUANT : réglage de l'ancien caster que le nouveau ne fait pas encore "
					       "(synchronisation de nœuds, fichiers servis) ; la bascule attend l'étape 9. Gardé "
					       "dans le fichier, le nouveau l'ignore avec un avertissement ; valeur non affichée";
			if (pn == nullptr || !memes_arbres(pa->valeur, pn->valeur)) {
				rapport_ajouter(r, REPRISE_DIFFERENT, "réglage", sous, "ligne %lu : %s ; absent ou changé dans le nouveau",
						pa->ligne, quoi);
			} else {
				rapport_ajouter(r, s, "réglage", sous, "ligne %lu : %s", pa->ligne, quoi);
			}
			continue;
		}
		if (pn == nullptr) {
			rapport_ajouter(r, REPRISE_ABSENT, "réglage", sous, "ligne %lu : absent du nouveau caster.yaml", pa->ligne);
			continue;
		}
		comparer_noeuds(p, pa->valeur, pn->valeur, c->sorte == S_LISTE ? c->enfants : nullptr, c, pa, sous, r);
	}
	for (size_t k = 0; k < n->nb_paires; k++) {
		if (yaml_chercher(a, n->paires[k].cle) == nullptr) {
			snprintf(sous, sizeof sous, "%s%s%s", chemin, chemin[0] != '\0' ? "." : "", n->paires[k].cle);
			rapport_ajouter(r, REPRISE_EN_PLUS, "réglage", sous, "ligne %lu du nouveau caster.yaml : absent de l'ancien",
					n->paires[k].ligne);
		}
	}
}

static void comparer_noeuds(const struct plan *p, const struct yaml_noeud *a, const struct yaml_noeud *n,
			    const struct cle *table, const struct cle *c, const struct yaml_paire *ancienne,
			    const char *chemin, struct reprise_rapport *r)
{
	if (a->genre == YAML_CORRESPONDANCE && n->genre == YAML_CORRESPONDANCE) {
		comparer_correspondances(p, a, n, table, chemin, r);
		return;
	}
	if (a->genre == YAML_SEQUENCE && n->genre == YAML_SEQUENCE) {
		for (size_t k = 0; k < a->nb_elements || k < n->nb_elements; k++) {
			char sous[CHEMIN_MAX];
			snprintf(sous, sizeof sous, "%s[%zu]", chemin, k);
			if (k >= n->nb_elements) {
				rapport_ajouter(r, REPRISE_ABSENT, "réglage", sous, "ligne %lu : élément absent du nouveau",
						a->elements[k]->ligne);
			} else if (k >= a->nb_elements) {
				rapport_ajouter(r, REPRISE_EN_PLUS, "réglage", sous, "ligne %lu du nouveau : élément en plus",
						n->elements[k]->ligne);
			} else {
				// Élément d'une séquence de scalaires : pas de correctif (valeur tenue par la ligne
				// de l'élément).
				comparer_noeuds(p, a->elements[k], n->elements[k], table, c,
						a->elements[k]->genre == YAML_CORRESPONDANCE ? ancienne : nullptr, sous, r);
			}
		}
		return;
	}
	comparer_feuille(p, c, ancienne, a, n, chemin, r);
}

void plan_comparer(const struct plan *p, const struct yaml_noeud *nouveau, struct reprise_rapport *r)
{
	if (p->arbre->genre == YAML_NUL && nouveau->genre == YAML_NUL) {
		return;
	}
	comparer_noeuds(p, p->arbre, nouveau, cles_racine, nullptr, nullptr, "", r);
}

void plan_liberer(struct plan *p)
{
	yaml_liberer(p->arbre);
	for (size_t k = 0; k < p->nb_fichiers; k++) {
		free(p->fichiers[k].chemin_cle);
		free(p->fichiers[k].valeur);
		free(p->fichiers[k].cle);
	}
	free(p->fichiers);
	for (size_t k = 0; k < p->nb_correctifs; k++) {
		free(p->correctifs[k].cle);
		free(p->correctifs[k].valeur);
		free(p->correctifs[k].raison);
	}
	free(p->correctifs);
	*p = (struct plan){};
}
