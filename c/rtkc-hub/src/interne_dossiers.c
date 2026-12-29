/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne du hub : alertes rangées en dossiers et ordre des dossiers (interne_dossiers.h). Les règles
 * sont numérotées comme dans l'en-tête.
 */
#include <stdlib.h>
#include <string.h>

#include "fleet.h" /* MH_FLEET_COMMON_RATIO */
#include "interne_dossiers.h"

#include "mh_common.h"

#define SANS SIZE_MAX
#define AGE_MAX ((int64_t)100 * 365 * 86400) /* au-delà, un âge n'a pas de sens : évite tout débordement */

typedef struct {
	const mh_interne_regle *r;
	mh_interne_niveau niveau;
	size_t base;	      /* rang dans `noms`, SANS si l'alerte n'en a pas */
	int64_t ouv, ferm;    /* âges bornés ; ferm vaut 0 pour une alerte ouverte */
	int64_t debut;	      /* le fait dure depuis : plus grand, plus ancien */
	bool ouverte, rien, pris;
} piece;

typedef struct {
	int64_t t;
	size_t base, i;
	const char *cle;
	int64_t id;
} element;

/* Ce qui a déjà été vu d'une base, ou d'une sorte sans base (`repete`), dans le dossier en cours. */
typedef struct {
	bool vue;
	mh_interne_niveau niveau; /* le plus haut */
	mh_interne_classe classe; /* la plus urgente */
	int64_t vue_s;		  /* le dernier « J'ai vu » */
} deja;

typedef struct {
	const mh_interne_alerte *a;
	size_t n;
	const mh_interne_hub *hub;
	piece *p;
	size_t *pere;		    /* dossiers en cours : union d'ensembles, rang du père */
	mh_interne_sorte *sorte;    /* de chaque racine */
	const char **noms;	    /* bases nommées, triées, sans double */
	size_t nb;
	const mh_interne_base **fait; /* par base, nullptr si le hub n'en dit rien */
	size_t *deb, *liste;	    /* alertes de la base b : liste[deb[b]] à liste[deb[b + 1] - 1] */
	size_t *ancre;		    /* par base, [0] flux et matériel, [1] position : sa plus ancienne alerte ouverte
				     * prise par une panne plus large, ou SANS */
	size_t *compte;		    /* par base ou par racine, à zéro entre deux emplois */
	element *e;
	bool *marque;
	deja *vus;		    /* par base, puis par règle ; à zéro entre deux dossiers */
} rangement;

/* ---- outils ---- */

static int64_t age(int64_t s)
{
	return s < 0 ? 0 : s > AGE_MAX ? AGE_MAX : s;
}

static size_t racine(rangement *g, size_t i)
{
	while (g->pere[i] != i) {
		g->pere[i] = g->pere[g->pere[i]];
		i = g->pere[i];
	}
	return i;
}

static void unir(rangement *g, size_t i, size_t j)
{
	size_t x = racine(g, i), y = racine(g, j);
	if (x == y)
		return;
	g->pere[y] = x;
	if (g->sorte[y] > g->sorte[x])
		g->sorte[x] = g->sorte[y];
}

static void marquer(rangement *g, size_t i, mh_interne_sorte s)
{
	size_t x = racine(g, i);
	if (s > g->sorte[x])
		g->sorte[x] = s;
}

static int par_texte(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static int par_nom(const void *a, const void *b)
{
	return strcmp((*(const mh_interne_base *const *)a)->nom, (*(const mh_interne_base *const *)b)->nom);
}

/* Rien ne dépend de l'ordre d'arrivée des alertes : le numéro départage. */
static int par_temps(const void *a, const void *b)
{
	const element *x = a, *y = b;
	if (x->t != y->t)
		return x->t < y->t ? -1 : 1;
	return x->id != y->id ? (x->id < y->id ? -1 : 1) : 0;
}

static int par_cle(const void *a, const void *b)
{
	const element *x = a, *y = b;
	int c = strcmp(x->cle, y->cle);
	return c ? c : par_temps(a, b);
}

static size_t rang(const rangement *g, const char *nom)
{
	if (!g->nb)
		return SANS;
	const char **x = bsearch(&nom, g->noms, g->nb, sizeof *g->noms, par_texte);
	return x ? (size_t)(x - g->noms) : SANS;
}

static void ajouter(rangement *g, size_t *ne, size_t i, int64_t t)
{
	g->e[(*ne)++] = (element){.t = t, .base = g->p[i].base, .i = i, .cle = g->a[i].cle, .id = g->a[i].id};
}

/* Bases nommées par une alerte fleet:, nullptr si aucune. */
static const json_t *flotte(const rangement *g, size_t i)
{
	const json_t *v = g->p[i].r->lien == MH_ITN_L_COMMUNE ? json_object_get(g->a[i].donnees, "mountpoints") : nullptr;
	return json_is_array(v) ? v : nullptr;
}

/* Texte JSON utilisable tel quel : pas vide, sans octet nul au milieu. */
static const char *texte(const json_t *v)
{
	const char *s = json_string_value(v);
	return s && *s && strlen(s) == json_string_length(v) ? s : nullptr;
}

/* Qui parle, dans une panne commune (fleet.c, « sources »). */
typedef enum {
	DES_STATIONS, /* le hub n'a rien mesuré */
	MELEE,	      /* le hub sur une base au moins, des Stations sur d'autres : sans dire lesquelles */
	DU_HUB
} origine;

static origine origine_de(const rangement *g, size_t i)
{
	const json_t *s = json_object_get(g->a[i].donnees, "sources"), *x;
	size_t k;
	bool hub = false, autre = false;
	json_array_foreach(s, k, x) {
		const char *t = json_string_value(x);
		hub = hub || (t && !strcmp(t, "hub"));
		autre = autre || (t && strcmp(t, "hub") != 0);
	}
	return !hub ? DES_STATIONS : autre ? MELEE : DU_HUB;
}

/* Le hub a mesuré lui-même ce défaut, au moins sur une base. */
static bool mesuree(const rangement *g, size_t i)
{
	return origine_de(g, i) != DES_STATIONS;
}

static bool suivie(const mh_interne_base *b)
{
	return !b || b->etat == MH_ITN_E_INCONNU || b->etat == MH_ITN_E_ACTIVE || b->etat == MH_ITN_E_DEGRADEE ||
	       b->etat == MH_ITN_E_QUARANTAINE;
}

bool mh_interne_commune(size_t bases, size_t total)
{
	return bases >= 2 && total >= 2 && (double)bases >= MH_FLEET_COMMON_RATIO * (double)total;
}

size_t mh_interne_locales(const mh_interne_hub *hub)
{
	return hub->bases_suivies > hub->relayees ? hub->bases_suivies - hub->relayees : 0;
}

/* ---- préparation ---- */

static void liberer(rangement *g)
{
	free(g->p);
	free(g->pere);
	free(g->sorte);
	free(g->noms);
	free(g->fait);
	free(g->deb);
	free(g->liste);
	free(g->ancre);
	free(g->compte);
	free(g->e);
	free(g->marque);
	free(g->vus);
}

/* Noms triés sans double : ceux des alertes et ceux des pannes communes. */
static int nommer(rangement *g)
{
	size_t cap = g->n, k = 0, i;
	const json_t *x;
	for (i = 0; i < g->n; i++)
		if (ckd_add(&cap, cap, json_array_size(flotte(g, i))))
			return -1;
	g->noms = calloc(cap + 1, sizeof *g->noms);
	if (!g->noms)
		return -1;
	for (i = 0; i < g->n; i++) {
		if (g->a[i].base && *g->a[i].base)
			g->noms[k++] = g->a[i].base;
		size_t j;
		json_array_foreach(flotte(g, i), j, x)
			if (texte(x))
				g->noms[k++] = texte(x);
	}
	if (k)
		qsort(g->noms, k, sizeof *g->noms, par_texte);
	for (i = 0; i < k; i++)
		if (!g->nb || strcmp(g->noms[g->nb - 1], g->noms[i]) != 0)
			g->noms[g->nb++] = g->noms[i];
	return 0;
}

static int decrire(rangement *g, const mh_interne_base *bases, size_t nb)
{
	const mh_interne_base **tri = calloc(nb + 1, sizeof *tri);
	if (!tri)
		return -1;
	for (size_t i = 0; i < nb; i++)
		tri[i] = &bases[i];
	if (nb)
		qsort(tri, nb, sizeof *tri, par_nom);
	for (size_t b = 0, i = 0; b < g->nb && i < nb;) {
		int c = strcmp(g->noms[b], tri[i]->nom);
		if (c == 0)
			g->fait[b] = tri[i];
		if (c <= 0)
			b++;
		else
			i++;
	}
	free(tri);
	return 0;
}

/* Depuis quand la base est muette : sa dernière présence au caster, si elle est d'avant l'alerte ; sinon,
 * l'âge de l'alerte et ce que le hub attend avant de l'ouvrir. */
static void dater(rangement *g)
{
	for (size_t i = 0; i < g->n; i++)
		g->p[i].debut = g->p[i].ouv + g->p[i].r->retard_s;
	for (size_t b = 0; b < g->nb; b++) {
		int64_t ouv = -1, debut = -1;
		for (size_t k = g->deb[b]; k < g->deb[b + 1]; k++) {
			const piece *p = &g->p[g->liste[k]];
			if (!p->ouverte || p->r->lien != MH_ITN_L_SILENCE)
				continue;
			ouv = p->ouv > ouv ? p->ouv : ouv;
			debut = p->debut > debut ? p->debut : debut;
		}
		if (g->fait[b] && g->fait[b]->vue_s >= ouv)
			debut = age(g->fait[b]->vue_s);
		for (size_t k = g->deb[b]; ouv >= 0 && k < g->deb[b + 1]; k++) {
			piece *p = &g->p[g->liste[k]];
			if (p->ouverte && p->r->lien == MH_ITN_L_SILENCE)
				p->debut = debut;
		}
	}
}

static int preparer(rangement *g, const mh_interne_base *bases, size_t nb)
{
	size_t n = g->n;
	g->p = calloc(n + 1, sizeof *g->p);
	if (!g->p)
		return -1;
	for (size_t i = 0; i < n; i++) {
		const mh_interne_alerte *a = &g->a[i];
		g->p[i] = (piece){.r = mh_interne_regle_de(a->cle),
				  .niveau = mh_interne_niveau_de(a->niveau),
				  .base = SANS,
				  .ouv = age(a->ouverte_s),
				  .ouverte = a->fermee_s == MH_ITN_ABSENT};
		int64_t f = g->p[i].ouverte ? 0 : age(a->fermee_s);
		g->p[i].ferm = f < g->p[i].ouv ? f : g->p[i].ouv;
	}
	if (nommer(g) != 0)
		return -1;
	size_t m = (n > g->nb ? n : g->nb) + 1, regles;
	(void)mh_interne_regles(&regles);
	g->pere = calloc(n + 1, sizeof *g->pere);
	g->sorte = calloc(n + 1, sizeof *g->sorte);
	g->fait = calloc(g->nb + 1, sizeof *g->fait);
	g->deb = calloc(g->nb + 2, sizeof *g->deb);
	g->liste = calloc(n + 1, sizeof *g->liste);
	g->ancre = calloc(2 * (g->nb + 1), sizeof *g->ancre);
	g->compte = calloc(m, sizeof *g->compte);
	g->e = calloc(n + 1, sizeof *g->e);
	g->marque = calloc(m, sizeof *g->marque);
	g->vus = calloc(g->nb + regles, sizeof *g->vus);
	if (!g->pere || !g->sorte || !g->fait || !g->deb || !g->liste || !g->ancre || !g->compte || !g->e || !g->marque ||
	    !g->vus || decrire(g, bases, nb) != 0)
		return -1;
	for (size_t i = 0; i < n; i++) {
		piece *p = &g->p[i];
		g->pere[i] = i;
		if (p->r->lien == MH_ITN_L_COMMUNE) {
			/* Mêlée : une annonce, tant que les bases jugées par le hub ne suffisent pas (reunir_commune).
			 * Seul le hub sait qu'une base se tait : pas de doute pour fleet:hub.silent. */
			origine o = origine_de(g, i);
			g->sorte[i] = o == DU_HUB || (o == MELEE && p->r->cible == MH_ITN_L_SILENCE) ? MH_ITN_S_COMMUNE
												     : MH_ITN_S_ANNONCE;
		}
		else if (p->r->lien == MH_ITN_L_SECURITE)
			g->sorte[i] = MH_ITN_S_SECURITE;
		else if (!mh_interne_regle_connue(p->r))
			g->sorte[i] = MH_ITN_S_INCONNUE;
		if (g->a[i].base && *g->a[i].base) {
			p->base = rang(g, g->a[i].base);
			g->deb[p->base + 1]++;
		}
	}
	for (size_t b = 0; b < g->nb; b++) {
		g->deb[b + 1] += g->deb[b];
		g->ancre[2 * b] = g->ancre[2 * b + 1] = SANS;
	}
	for (size_t i = 0; i < n; i++)
		if (g->p[i].base != SANS)
			g->liste[g->deb[g->p[i].base] + g->compte[g->p[i].base]++] = i;
	memset(g->compte, 0, m * sizeof *g->compte);
	dater(g);
	return 0;
}

/* 1 : le flux, 2 : le matériel, 3 : la position, 4 : la mise à jour du récepteur ; 0 : rien de cela. */
static int domaine(const piece *p)
{
	switch (p->r->lien) {
	case MH_ITN_L_SILENCE:
	case MH_ITN_L_FLUX:
		return 1;
	case MH_ITN_L_MATERIEL:
		return 2;
	case MH_ITN_L_POSITION:
		return 3;
	case MH_ITN_L_RECEPTEUR:
		return 4;
	default:
		return 0;
	}
}

/* L'alerte i rejoint le dossier de j : une panne plus large que sa base. */
static void prendre(rangement *g, size_t i, size_t j)
{
	unir(g, j, i);
	g->p[i].pris = true;
	size_t b = g->p[i].base;
	int dom = domaine(&g->p[i]);
	if (b == SANS || !g->p[i].ouverte || !dom || dom == 4)
		return;
	size_t *x = &g->ancre[2 * b + (dom == 3)];
	if (*x == SANS || g->p[*x].debut < g->p[i].debut || (g->p[*x].debut == g->p[i].debut && g->a[i].id < g->a[*x].id))
		*x = i;
}

/* ---- 1. rien à faire ---- */

static void ecarter(rangement *g)
{
	for (size_t i = 0; i < g->n; i++) {
		piece *p = &g->p[i];
		const mh_interne_base *b = p->base == SANS ? nullptr : g->fait[p->base];
		if (p->r->lien == MH_ITN_L_JOURNAL)
			p->rien = true;
		else if (b && p->r->perime == MH_ITN_P_VALIDEE)
			p->rien = b->etat != MH_ITN_E_VALIDATION && b->etat != MH_ITN_E_INCONNU;
		else if (b && p->r->perime == MH_ITN_P_RETABLIE)
			p->rien = b->etat == MH_ITN_E_ACTIVE;
		else if (b && p->r->perime == MH_ITN_P_POSITION)
			p->rien = b->position_bonne && p->ouv >= MH_ITN_POSITION_S;
		p->pris = p->rien;
	}
	/* Une base dont une autre alerte de position est encore ouverte : la sienne n'est pas réglée. */
	for (size_t b = 0; b < g->nb; b++) {
		bool autre = false;
		for (size_t k = g->deb[b]; k < g->deb[b + 1]; k++) {
			const piece *p = &g->p[g->liste[k]];
			autre = autre || (p->ouverte && !p->rien && p->r->lien == MH_ITN_L_POSITION);
		}
		for (size_t k = g->deb[b]; autre && k < g->deb[b + 1]; k++) {
			piece *p = &g->p[g->liste[k]];
			if (p->r->perime == MH_ITN_P_POSITION)
				p->rien = p->pris = false;
		}
	}
}

/* ---- 2. sécurité ---- */

static void prendre_securite(rangement *g)
{
	size_t premiere = SANS;
	for (size_t i = 0; i < g->n; i++) {
		if (g->p[i].r->lien != MH_ITN_L_SECURITE)
			continue;
		premiere = premiere == SANS ? i : premiere;
		prendre(g, i, premiere);
	}
}

/* ---- 3. caster ---- */

static void prendre_caster(rangement *g)
{
	size_t premiere = SANS, ouverte = SANS, nc = 0;
	for (size_t i = 0; i < g->n; i++) {
		if (g->p[i].r->lien != MH_ITN_L_CASTER)
			continue;
		premiere = premiere == SANS ? i : premiere;
		prendre(g, i, premiere);
		marquer(g, i, MH_ITN_S_CASTER);
		if (g->p[i].ouverte && (ouverte == SANS || g->p[i].ouv > g->p[ouverte].ouv))
			ouverte = i;
		ajouter(g, &nc, i, g->p[i].ouv);
	}
	for (size_t i = 0; nc && i < g->n; i++) {
		const piece *p = &g->p[i];
		if (p->pris)
			continue;
		bool suite = false;
		if (ouverte != SANS) {
			int64_t depuis = g->p[ouverte].ouv + MH_ITN_CASTER_S;
			suite = p->r->lien == MH_ITN_L_SILENCE ? p->debut <= depuis
							       : p->r->suit_caster && p->ouverte && p->ouv <= depuis;
			suite = suite && (p->r->lien != MH_ITN_L_COMMUNE || mesuree(g, i));
		}
		for (size_t k = 0; !suite && p->r->lien == MH_ITN_L_SILENCE && k < nc; k++) {
			const piece *c = &g->p[g->e[k].i];
			suite = !c->ouverte && (!p->ouverte || c->ferm < MH_ITN_REPRISE_S) &&
				p->debut <= c->ouv + MH_ITN_CASTER_S && p->debut >= c->ferm;
		}
		if (suite)
			prendre(g, i, premiere);
	}
}

/* ---- 4. démarrage du hub ---- */

static void prendre_demarrage(rangement *g)
{
	int64_t h = g->hub->demarre_s;
	if (h < 0 || h >= MH_ITN_DEMARRAGE_S)
		return;
	size_t premiere = SANS;
	for (size_t i = 0; i < g->n; i++) {
		piece *p = &g->p[i];
		if (p->pris || (p->r->lien != MH_ITN_L_SILENCE && !p->r->demarrage))
			continue;
		int64_t ouv = p->ouv;	/* la plus ancienne alerte « muette » ouverte de cette base */
		for (size_t k = p->base == SANS ? 0 : g->deb[p->base]; p->base != SANS && k < g->deb[p->base + 1]; k++) {
			const piece *q = &g->p[g->liste[k]];
			if (q->ouverte && q->r->lien == MH_ITN_L_SILENCE && q->ouv > ouv)
				ouv = q->ouv;
		}
		if (ouv > h || ouv < h - MH_ITN_AU_DEMARRAGE_S)
			continue;
		premiere = premiere == SANS ? i : premiere;
		prendre(g, i, premiere);
		marquer(g, i, MH_ITN_S_DEMARRAGE);
	}
}

/* ---- 5. panne de groupe ---- */

/* Plus grand nombre de bases différentes dans une même fenêtre de 10 minutes de e[0..ne), triés par
 * temps ; rend les bornes de cette fenêtre. */
static size_t fenetre(rangement *g, size_t ne, size_t *de, size_t *a)
{
	size_t l = 0, bases = 0, mieux = 0;
	*de = *a = 0;
	for (size_t r = 0; r < ne; r++) {
		bases += g->compte[g->e[r].base]++ == 0;
		for (; g->e[r].t - g->e[l].t > MH_ITN_ENSEMBLE_S; l++)
			bases -= --g->compte[g->e[l].base] == 0;
		if (bases > mieux) {
			mieux = bases;
			*de = l;
			*a = r + 1;
		}
	}
	for (; l < ne; l++)
		g->compte[g->e[l].base] = 0;
	while (*a < ne && g->e[*a].t - g->e[*de].t <= MH_ITN_ENSEMBLE_S)
		(*a)++;
	return mieux;
}

/* Alertes « muette » pas encore prises, de bases suivies que le hub a déjà vues, et qui se branchent à lui. */
static size_t muettes(rangement *g, bool ouvertes_seules)
{
	size_t ne = 0;
	for (size_t i = 0; i < g->n; i++) {
		const piece *p = &g->p[i];
		if (p->pris || p->base == SANS || p->r->lien != MH_ITN_L_SILENCE || (ouvertes_seules && !p->ouverte))
			continue;
		const mh_interne_base *b = g->fait[p->base];
		if (suivie(b) && (!b || (b->vue_s != MH_ITN_JAMAIS && !b->relayee)))
			ajouter(g, &ne, i, p->debut);
	}
	if (ne)
		qsort(g->e, ne, sizeof *g->e, par_temps);
	return ne;
}

static void prendre_groupes(rangement *g)
{
	size_t ne = muettes(g, false), de, a;
	bool revoir = false;
	for (;;) {
		if (!ne || !mh_interne_commune(fenetre(g, ne, &de, &a), mh_interne_locales(g->hub))) {
			/* Deux fenêtres peuvent se chevaucher. Un silence isolé parmi les retours
			 * de la première peut encore appartenir à un groupe de silences ouverts. */
			if (!revoir)
				break;
			ne = muettes(g, true);
			revoir = false;
			continue;
		}
		/* Une ancienne coupure résolue ne doit plus entraîner dans son dossier
		 * la seule base qui n'a toujours pas repris. Garder les groupes historiques. */
		size_t seule = SANS;
		int64_t retour = INT64_MAX;
		bool plusieurs = false;
		for (size_t k = de; k < a; k++) {
			const piece *p = &g->p[g->e[k].i];
			if (p->ouverte) {
				plusieurs |= seule != SANS && seule != p->base;
				seule = p->base;
			} else if (p->ferm < retour)
				retour = p->ferm;
		}
		if (!plusieurs && seule != SANS && retour >= MH_ITN_ENSEMBLE_S && retour < INT64_MAX &&
		    g->fait[seule] && g->fait[seule]->vue_s >= retour) {
			size_t j = de;
			for (size_t k = de; k < a; k++)
				if (!g->p[g->e[k].i].ouverte)
					g->e[j++] = g->e[k];
			memmove(g->e + j, g->e + a, (ne - a) * sizeof *g->e);
			ne -= a - j;
			revoir = true;
			continue;
		}
		for (size_t k = de; k < a; k++) {
			prendre(g, g->e[k].i, g->e[de].i);
			marquer(g, g->e[k].i, MH_ITN_S_GROUPE);
		}
		memmove(g->e + de, g->e + a, (ne - a) * sizeof *g->e);
		ne -= a - de;
	}
}

/* ---- 6. pannes communes dites par le hub ---- */

/* L'alerte j d'une base fait-elle partie de la panne commune i ? `nommee` : i cite sa base. La liste des
 * bases n'est écrite qu'à l'ouverture : une base touchée ensuite n'y est pas. */
static bool dans_commune(const rangement *g, size_t i, size_t j, bool nommee)
{
	const piece *c = &g->p[i], *p = &g->p[j];
	if (c->ouverte ? !p->ouverte && p->ferm > c->ouv : p->ouverte || p->ouv < c->ferm || p->ferm > c->ouv)
		return false;	/* pas en même temps */
	if (nommee)
		return p->ouv <= c->ouv + MH_ITN_COMMUNE_S;
	return p->ouv <= c->ouv && p->ouv >= c->ouv - MH_ITN_COMMUNE_S;
}

/* Alertes de la même nature que la panne commune i : réunies si deux bases au moins ont la leur. Annonce
 * mêlée : une Station peut y avoir ajouté n'importe quelle base ; seules comptent, et sont réunies, celles que
 * le hub a jugées lui-même, si elles font sans elle une panne commune. */
static void reunir_commune(rangement *g, size_t i, bool melee)
{
	mh_interne_lien cible = g->p[i].r->cible;
	const json_t *noms = flotte(g, i), *x;
	size_t k, bases = 0, ne = 0;
	json_array_foreach(noms, k, x)
		if (texte(x))
			g->compte[rang(g, texte(x))] |= 1;
	for (size_t j = 0; j < g->n; j++) {
		const piece *p = &g->p[j];
		if (p->pris || p->base == SANS || p->r->lien != cible || (melee && !p->r->verdict) ||
		    !dans_commune(g, i, j, g->compte[p->base] & 1))
			continue;
		bases += !(g->compte[p->base] & 2);
		g->compte[p->base] |= 2;
		ajouter(g, &ne, j, p->ouv);
	}
	bool assez = melee ? mh_interne_commune(bases, g->hub->bases_suivies) : bases >= 2;
	for (k = 0; assez && k < ne; k++) {
		unir(g, i, g->e[k].i);
		g->marque[g->e[k].i] = true;
	}
	if (assez)
		marquer(g, i, MH_ITN_S_COMMUNE);
	memset(g->compte, 0, g->nb * sizeof *g->compte);
}

static void prendre_communes(rangement *g)
{
	for (size_t i = 0; i < g->n; i++) {
		const piece *p = &g->p[i];
		if (!p->pris && p->r->lien == MH_ITN_L_COMMUNE && p->r->cible != MH_ITN_L_SEULE &&
		    p->r->cible != MH_ITN_L_SILENCE && mesuree(g, i))
			reunir_commune(g, i, origine_de(g, i) == MELEE);
	}
	/* Marquées après coup : deux pannes communes peuvent toucher la même alerte. */
	for (size_t i = 0; i < g->n; i++)
		if (g->marque[i]) {
			g->marque[i] = false;
			prendre(g, i, i);
		}
	/* near:antennes : NEAR ne croit pas aux antennes jugées déplacées à ce moment-là. */
	for (size_t i = 0; i < g->n; i++)
		for (size_t j = 0; g->p[i].r->lien == MH_ITN_L_ANTENNES && j < g->n; j++)
			if (!strcmp(g->p[j].r->forme, "watch:moved:*") && g->p[j].ouv >= g->p[i].ferm &&
			    g->p[j].ferm <= g->p[i].ouv && llabs(g->p[j].ouv - g->p[i].ouv) <= MH_ITN_COMMUNE_S)
				unir(g, i, j);
}

/* fleet:hub.silent : le hub y compte des bases muettes sans regarder si elles sont tombées ensemble. Elle
 * va au dossier d'une panne plus large si elle en cite les bases, sinon à la base tombée en dernier, dont
 * la chute l'a ouverte. */
static void rattacher_silence(rangement *g)
{
	for (size_t i = 0; i < g->n; i++) {
		if (g->p[i].pris || g->p[i].r->lien != MH_ITN_L_COMMUNE || g->p[i].r->cible != MH_ITN_L_SILENCE || !mesuree(g, i))
			continue;
		size_t mieux = SANS, k;
		const json_t *x;
		json_array_foreach(flotte(g, i), k, x) {
			size_t b = texte(x) ? rang(g, texte(x)) : SANS;
			for (size_t m = b == SANS ? 0 : g->deb[b]; b != SANS && m < g->deb[b + 1]; m++) {
				size_t j = g->liste[m];
				const piece *p = &g->p[j];
				if (p->rien || p->r->lien != MH_ITN_L_SILENCE || p->ouverte != g->p[i].ouverte)
					continue;
				if (mieux == SANS) {
					mieux = j;
					continue;
				}
				const piece *q = &g->p[mieux];
				mh_interne_sorte sj = g->sorte[racine(g, j)], sm = g->sorte[racine(g, mieux)];
				if (sj != sm ? sj > sm
					     : p->debut != q->debut ? p->debut < q->debut : g->a[j].id < g->a[mieux].id)
					mieux = j;
			}
		}
		if (mieux != SANS) {
			/* Le dossier garde sa sorte : une base seule ne devient pas une panne commune. */
			mh_interne_sorte s = g->sorte[racine(g, mieux)];
			unir(g, mieux, i);
			g->sorte[racine(g, mieux)] = s;
		}
		g->p[i].pris = true;
	}
}

/* ---- 7. même base ---- */

/* Vraies en même temps, ne serait-ce qu'un moment. */
static bool chevauche(const piece *p, const piece *q)
{
	return p->debut >= q->ferm && q->debut >= p->ferm;
}

/* q s'est ouverte alors que la base était déjà muette : la suite de ce silence, même des jours après. */
static bool suite_silence(const piece *p, const piece *q)
{
	return p->r->lien == MH_ITN_L_SILENCE && (q->r->lien == MH_ITN_L_SILENCE || q->debut <= p->debut);
}

static bool meme_panne(const piece *p, const piece *q)
{
	int dp = domaine(p), dq = domaine(q);
	if (!dp || !dq || (dp != dq && dp + dq != 3))
		return false;
	if (p->ouverte && q->ouverte && (dp >= 3 || suite_silence(p, q) || suite_silence(q, p)))
		return true;
	int64_t ecart = p->debut > q->debut ? p->debut - q->debut : q->debut - p->debut;
	if ((p->ouverte && q->ouverte) || dp == dq)
		return ecart <= MH_ITN_EPISODE_S;
	/* Un flux revenu et un défaut du matériel : la même panne s'ils se sont chevauchés. */
	return chevauche(p, q);
}

static void reunir_bases(rangement *g)
{
	for (size_t b = 0; b < g->nb; b++) {
		size_t muette = SANS;
		for (size_t k = g->deb[b]; k < g->deb[b + 1]; k++) {
			size_t i = g->liste[k];
			if (g->p[i].ouverte && g->p[i].r->lien == MH_ITN_L_SILENCE)
				muette = i;
		}
		for (size_t k = g->deb[b]; k < g->deb[b + 1]; k++) {
			size_t i = g->liste[k];
			piece *p = &g->p[i];
			int dom = domaine(p);
			size_t d = dom && dom != 4 ? g->ancre[2 * b + (dom == 3)] : SANS;
			if (p->pris)
				continue;
			/* Ouverte pendant une panne plus large que la base : une suite. */
			if (d != SANS && p->ouverte && p->debut <= g->p[d].debut + MH_ITN_CASTER_S && meme_panne(&g->p[d], p)) {
				unir(g, d, i);
				p->pris = true;
				continue;
			}
			/* Plus de calcul PPP parce que la base se tait. */
			if (muette != SANS && p->ouverte && !strcmp(p->r->forme, "ppp:silent:*") &&
			    g->p[muette].debut >= p->ouv) {
				unir(g, muette, i);
				p->pris = true;
				continue;
			}
			for (size_t m = g->deb[b]; m < k; m++)
				if (!g->p[g->liste[m]].pris && meme_panne(p, &g->p[g->liste[m]]))
					unir(g, i, g->liste[m]);
		}
	}
	/* Le même récepteur sous deux noms : l'autre base est dans les données de l'alerte. */
	for (size_t i = 0; i < g->n; i++) {
		if (g->p[i].r->lien != MH_ITN_L_DOUBLON)
			continue;
		const char *autre = texte(json_object_get(g->a[i].donnees, "other"));
		size_t b = autre ? rang(g, autre) : SANS;
		for (size_t k = b == SANS ? 0 : g->deb[b]; b != SANS && k < g->deb[b + 1]; k++)
			if (g->p[g->liste[k]].r->lien == MH_ITN_L_DOUBLON)
				unir(g, i, g->liste[k]);
	}
}

/* ---- 8. services, corrections, DNS, jumelles ---- */

static void enchainer(rangement *g, mh_interne_lien lien)
{
	size_t ne = 0;
	for (size_t i = 0; i < g->n; i++)
		if (!g->p[i].pris && g->p[i].r->lien == lien)
			ajouter(g, &ne, i, g->p[i].debut);
	if (ne)
		qsort(g->e, ne, sizeof *g->e, lien == MH_ITN_L_DNS ? par_cle : par_temps);
	for (size_t k = 1; k < ne; k++) {
		const element *x = &g->e[k - 1], *y = &g->e[k];
		if (lien != MH_ITN_L_DNS) {
			if (y->t - x->t <= MH_ITN_ENSEMBLE_S)
				unir(g, x->i, y->i);
			continue;
		}
		/* « dns-repartition:<groupe>:<serveur> » : le même groupe, deux-points compris. */
		const char *fin = strchr(strchr(x->cle, ':') + 1, ':');
		if (fin && !strncmp(x->cle, y->cle, (size_t)(fin - x->cle) + 1))
			unir(g, x->i, y->i);
	}
}

static void jumeler(rangement *g)
{
	for (size_t i = 0; i < g->n; i++)
		for (size_t j = 0; g->p[i].r->jumelle && j < g->n; j++)
			if (!strcmp(g->a[j].cle, g->p[i].r->jumelle) && chevauche(&g->p[i], &g->p[j]))
				unir(g, i, j);
}

/* ---- réponse ---- */

static mh_interne_classe classe(const rangement *g, size_t i)
{
	const piece *p = &g->p[i];
	mh_interne_classe c = mh_interne_classe_de(p->r, p->niveau);
	const mh_interne_base *b = p->base == SANS ? nullptr : g->fait[p->base];
	if (p->r->lien != MH_ITN_L_SILENCE || !b)
		return c;
	if (!suivie(b) || b->vue_s == MH_ITN_JAMAIS)
		return MH_ITN_C_ADMIN;	/* pas encore, ou plus, en service : aucun rover ne la perd */
	/* Présente au caster : elle est revenue, ou seul le contrôle qualité ne la lit plus. */
	return b->vue_s >= 0 && b->vue_s < MH_ITN_CASTER_S && p->ouv > b->vue_s ? MH_ITN_C_DEGRADE : c;
}

/* Où est noté ce qui a déjà été vu et qui ressemble à cette alerte ; nullptr si rien ne peut l'être. Une alerte
 * de sécurité ne ressemble jamais à une autre parce qu'elle cite la même base. */
static deja *deja_de(const rangement *g, const piece *p)
{
	size_t regles;
	if (p->base != SANS && p->r->lien != MH_ITN_L_SECURITE)
		return &g->vus[p->base];
	return p->r->repete ? &g->vus[g->nb + (size_t)(p->r - mh_interne_regles(&regles))] : nullptr;
}

/* La classe de l'alerte quand elle a été vue : une base que le caster a encore reçue après ce « J'ai vu »
 * n'avait privé aucun rover. */
static mh_interne_classe classe_vue(const rangement *g, size_t i)
{
	const piece *p = &g->p[i];
	const mh_interne_base *b = p->base == SANS ? nullptr : g->fait[p->base];
	mh_interne_classe c = classe(g, i);
	bool emettait = p->r->lien == MH_ITN_L_SILENCE && b && b->vue_s >= 0 && b->vue_s < age(g->a[i].vue_s);
	return emettait && c < MH_ITN_C_DEGRADE ? MH_ITN_C_DEGRADE : c;
}

/* Un passage pour noter ce qui a été vu, un pour y comparer le reste, un pour tout effacer. */
static bool deja_vu(rangement *g, const mh_interne_dossier *d)
{
	size_t de_plus = 0;
	bool vu = d->n_ouvertes > 0;
	for (size_t k = 0; k < d->n_alertes; k++) {
		size_t i = d->alertes[k];
		const piece *p = &g->p[i];
		deja *x = p->ouverte && g->a[i].vue ? deja_de(g, p) : nullptr;
		if (!x)
			continue;
		mh_interne_classe c = classe_vue(g, i);
		int64_t vue_s = age(g->a[i].vue_s);
		if (!x->vue || p->niveau > x->niveau)
			x->niveau = p->niveau;
		if (!x->vue || c < x->classe)
			x->classe = c;
		if (!x->vue || vue_s < x->vue_s)
			x->vue_s = vue_s;
		x->vue = true;
	}
	for (size_t k = 0; vu && k < d->n_alertes; k++) {
		size_t i = d->alertes[k];
		const piece *p = &g->p[i];
		if (!p->ouverte || g->a[i].vue)
			continue;
		const deja *x = deja_de(g, p);
		de_plus += p->r->repete;
		vu = x && x->vue && p->ouv < x->vue_s && p->niveau <= x->niveau && classe(g, i) >= x->classe &&
		     de_plus <= MH_ITN_REPETE_MAX;
	}
	for (size_t k = 0; k < d->n_alertes; k++) {
		deja *x = deja_de(g, &g->p[d->alertes[k]]);
		if (x)
			*x = (deja){0};
	}
	return vu;
}

static mh_interne_devant comparer(const mh_interne_dossier *x, const mh_interne_dossier *y)
{
	if (x->vu != y->vu)
		return MH_ITN_D_VU;
	if (x->classe != y->classe)
		return MH_ITN_D_CLASSE;
	if (x->niveau != y->niveau)
		return MH_ITN_D_NIVEAU;
	return x->n_bases != y->n_bases ? MH_ITN_D_BASES : MH_ITN_D_AGE;
}

/* qsort n'a pas de contexte : le numéro de la plus ancienne alerte, déjà en place, départage. */
typedef struct {
	mh_interne_dossier d;
	int64_t id;
} casier;

static int par_urgence(const void *a, const void *b)
{
	const casier *cx = a, *cy = b;
	const mh_interne_dossier *x = &cx->d, *y = &cy->d;
	if (x->revenu != y->revenu)
		return x->revenu ? 1 : -1;
	switch (comparer(x, y)) {
	case MH_ITN_D_VU:
		return x->vu ? 1 : -1;
	case MH_ITN_D_CLASSE:
		return x->classe < y->classe ? -1 : 1;
	case MH_ITN_D_NIVEAU:
		return x->niveau > y->niveau ? -1 : 1;
	case MH_ITN_D_BASES:
		return x->n_bases > y->n_bases ? -1 : 1;
	default:
		if (x->depuis_s != y->depuis_s)
			return x->depuis_s > y->depuis_s ? -1 : 1;
		return cx->id != cy->id ? (cx->id < cy->id ? -1 : 1) : 0;
	}
}

/* Bases des alertes du dossier. Une panne commune cite aussi des bases rangées ailleurs, ou guéries depuis :
 * elles ne comptent que si le dossier n'a aucune base à lui. */
static size_t lister_bases(rangement *g, const mh_interne_dossier *d, const char **out)
{
	size_t nb = 0, j;
	bool a_lui = false;
	const json_t *x;
	/* Une seule alerte, le cas courant : pas besoin de relire toutes les bases du réseau. */
	if (d->n_alertes == 1 && !flotte(g, d->alertes[0])) {
		size_t b = g->p[d->alertes[0]].base;
		if (b != SANS)
			out[0] = g->noms[b];
		return b != SANS;
	}
	for (size_t k = 0; k < d->n_alertes; k++)
		if (g->p[d->alertes[k]].base != SANS)
			a_lui = g->marque[g->p[d->alertes[k]].base] = true;
	for (size_t k = 0; !a_lui && k < d->n_alertes; k++)
		json_array_foreach(flotte(g, d->alertes[k]), j, x)
			if (texte(x))
				g->marque[rang(g, texte(x))] = true;
	for (size_t b = 0; b < g->nb; b++)
		if (g->marque[b]) {
			g->marque[b] = false;
			out[nb++] = g->noms[b];
		}
	return nb;
}

/* Bases tombées ensemble sans atteindre la part d'une panne de groupe. */
static void dire_proches(rangement *g, mh_interne_dossiers *out)
{
	size_t ne = muettes(g, true), de, a, bases = fenetre(g, ne, &de, &a);
	if (bases < 2)
		return;
	out->proches = bases;
	out->proches_s = g->e[a - 1].t - g->e[de].t;
	for (size_t i = de; i < a; i++)
		g->marque[racine(g, g->e[i].i)] = true;
}

static int rendre(rangement *g, mh_interne_dossiers *out)
{
	size_t nd = 0, k = 0, nt = 0, cap = 0;
	int rc = -1;
	casier *c = nullptr;
	for (size_t i = 0; i < g->n; i++) {
		nd += !g->p[i].rien && racine(g, i) == i;
		if (ckd_add(&cap, cap, json_array_size(flotte(g, i)) + 1))
			return -1;
	}
	c = calloc(nd + 1, sizeof *c);
	out->v = calloc(nd + 1, sizeof *out->v);
	out->rangs = calloc(g->n + 1, sizeof *out->rangs);
	out->textes = calloc(cap + 1, sizeof *out->textes);
	if (!c || !out->v || !out->rangs || !out->textes)
		goto fin;
	dire_proches(g, out);
	/* Une place par alerte, dossier après dossier. compte[racine] : nombre d'alertes, puis rang du casier + 1. */
	for (size_t i = 0; i < g->n; i++)
		if (!g->p[i].rien)
			g->compte[racine(g, i)]++;
	size_t pos = 0;
	for (size_t i = 0; i < g->n; i++)
		if (!g->p[i].rien && racine(g, i) == i) {
			c[k].d = (mh_interne_dossier){.sorte = g->sorte[i], .alertes = out->rangs + pos, .revenu = true,
						      .classe = MH_ITN_C_ADMIN, .proche = g->marque[i]};
			g->marque[i] = false;
			pos += g->compte[i];
			g->compte[i] = ++k;
		}
	size_t ne = 0;	/* de la plus ancienne à la plus récente */
	for (size_t i = 0; i < g->n; i++)
		ajouter(g, &ne, i, -g->p[i].ouv);
	if (ne)
		qsort(g->e, ne, sizeof *g->e, par_temps);
	out->rien = out->rangs + pos;
	for (size_t m = 0; m < ne; m++) {
		size_t i = g->e[m].i;
		if (g->p[i].rien) {
			out->rangs[pos + out->n_rien++] = i;
			continue;
		}
		mh_interne_dossier *d = &c[g->compte[racine(g, i)] - 1].d;
		out->rangs[(size_t)(d->alertes - out->rangs) + d->n_alertes++] = i;
		d->n_ouvertes += g->p[i].ouverte;
		d->n_non_vues += g->p[i].ouverte && !g->a[i].vue;
	}
	memset(g->compte, 0, g->n * sizeof *g->compte);
	for (k = 0; k < nd; k++) {
		mh_interne_dossier *d = &c[k].d;
		d->revenu = !d->n_ouvertes;
		bool premiere = true;
		for (size_t m = 0; m < d->n_alertes; m++) {
			const piece *p = &g->p[d->alertes[m]];
			if (p->ouverte == d->revenu)
				continue;
			if (premiere) {
				d->famille = p->r->famille;
				c[k].id = g->a[d->alertes[m]].id;
			}
			premiere = false;
			d->niveau = p->niveau > d->niveau ? p->niveau : d->niveau;
			d->depuis_s = p->debut > d->depuis_s ? p->debut : d->depuis_s;
			mh_interne_classe x = classe(g, d->alertes[m]);
			d->classe = x < d->classe ? x : d->classe;
		}
		/* Au démarrage, le hub n'a pas fini de retrouver les bases ; une annonce des seules Stations
		 * n'est pas mesurée par lui : ni l'un ni l'autre ne passe devant une base vraiment muette. */
		if (d->sorte == MH_ITN_S_DEMARRAGE && d->classe < MH_ITN_C_RISQUE)
			d->classe = MH_ITN_C_RISQUE;
		if (d->sorte == MH_ITN_S_ANNONCE && d->classe < MH_ITN_C_DEGRADE)
			d->classe = MH_ITN_C_DEGRADE;
		d->bases = out->textes + nt;
		d->n_bases = lister_bases(g, d, out->textes + nt);
		nt += d->n_bases;
		d->vu = deja_vu(g, d);
	}
	if (nd)
		qsort(c, nd, sizeof *c, par_urgence);
	size_t montres[MH_ITN_FAMILLES] = {0};
	for (k = 0; k < nd; k++) {
		mh_interne_dossier *d = &out->v[k];
		*d = c[k].d;
		if (d->revenu)
			continue;
		out->n_ouverts++;
		d->montre = montres[d->famille]++ < MH_ITN_MONTRES;
		out->autres[d->famille] += !d->montre;
		if (k + 1 < nd && !c[k + 1].d.revenu)
			d->devant = comparer(d, &c[k + 1].d);
	}
	out->n = nd;
	rc = 0;
fin:
	free(c);
	return rc;
}

int mh_interne_ranger(const mh_interne_alerte *a, size_t n, const mh_interne_base *bases, size_t nb,
		      const mh_interne_hub *hub, mh_interne_dossiers *out)
{
	*out = (mh_interne_dossiers){0};
	rangement g = {.a = a, .n = n, .hub = hub};
	int rc = preparer(&g, bases, nb);
	if (rc == 0) {
		ecarter(&g);
		prendre_securite(&g);
		prendre_caster(&g);
		prendre_demarrage(&g);
		prendre_groupes(&g);
		prendre_communes(&g);
		rattacher_silence(&g);
		reunir_bases(&g);
		enchainer(&g, MH_ITN_L_SERVICE);
		enchainer(&g, MH_ITN_L_CORRECTIONS);
		enchainer(&g, MH_ITN_L_DNS);
		jumeler(&g);
		rc = rendre(&g, out);
	}
	liberer(&g);
	if (rc != 0)
		mh_interne_dossiers_free(out);
	return rc;
}

void mh_interne_dossiers_free(mh_interne_dossiers *d)
{
	free(d->v);
	free(d->rangs);
	free(d->textes);
	*d = (mh_interne_dossiers){0};
}

mh_interne_etat mh_interne_etat_de(const char *etat)
{
	static const char *const T[] = {[MH_ITN_E_VALIDATION] = "validation",
					[MH_ITN_E_ACTIVE] = "active",
					[MH_ITN_E_DEGRADEE] = "degraded",
					[MH_ITN_E_QUARANTAINE] = "quarantine",
					[MH_ITN_E_ARCHIVEE] = "archived"};
	for (size_t i = MH_ITN_E_VALIDATION; etat && i < sizeof T / sizeof *T; i++)
		if (!strcmp(etat, T[i]))
			return (mh_interne_etat)i;
	return MH_ITN_E_INCONNU;
}

const char *mh_interne_sorte_str(mh_interne_sorte s)
{
	static const char *const T[MH_ITN_SORTES] = {"simple",	"inconnue", "securite",	 "annonce",
						     "commune", "groupe",   "demarrage", "caster"};
	return (unsigned)s < MH_ITN_SORTES ? T[s] : "?";
}

const char *mh_interne_devant_str(mh_interne_devant d)
{
	static const char *const T[MH_ITN_DEVANTS] = {"dernier", "vu", "classe", "niveau", "bases", "age"};
	return (unsigned)d < MH_ITN_DEVANTS ? T[d] : "?";
}
