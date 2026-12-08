// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Point de montage virtuel (NEAR) : branchement du choix de base (src/near/) au service.
// Comportement et lignes de journal : docs/contrats/ntrip.md § 2.3, journaux.md (banc 03, 11 ;
// sondes p3, p13, p15).
//
// Candidates : bases vivantes hors de ppp_rtk_mountpoints, dont la ligne STR existe, est réelle
// (champ 12 = 0), sans « no-near » (champ 19), sans « SSR » dans le format (champ 4, casse
// indifférente), avec une position lisible (latitude dans ±90°). Position : celle de la
// sourcetable. Les candidates sont rangées par point de montage (ordre des octets) : à distance
// égale, la première l'emporte.

#define _POSIX_C_SOURCE 200809L

#include <event2/buffer.h>
#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

#include "commun/gga.h"
#include "journal/journal.h"
#include "ntrip/interne.h"

[[nodiscard]] static bool contient_ssr(const char *t)
{
	for (; t != nullptr && *t != '\0'; t++) {
		if ((t[0] == 'S' || t[0] == 's') && (t[1] == 'S' || t[1] == 's') && (t[2] == 'R' || t[2] == 'r')) {
			return true;
		}
	}
	return false;
}

// Vrai si la base est dans ppp_rtk_mountpoints (nom exact, casse comprise).
[[nodiscard]] bool near_ppp_rtk(const struct service *s, const struct base_vivante *b)
{
	for (size_t k = 0; k < s->cfg.nb_ppp_rtk_mountpoints; k++) {
		if (strcmp(s->cfg.ppp_rtk_mountpoints[k], b->mountpoint) == 0) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] enum virtuels_exclusion near_exclusion(const struct service *s, const struct base_vivante *b,
						     const struct str_entree **ligne)
{
	const struct str_entree *e = sourcetable_chercher(&s->fichiers.sourcetable, b->mountpoint);
	*ligne = e;
	if (b->arret_urgence) {
		return VIRTUELS_ARRET_URGENCE; // API Protobuf : jamais servie aux rovers
	}
	if (near_ppp_rtk(s, b)) {
		return VIRTUELS_PPP_RTK; // ppp_rtk_mountpoints : quelle que soit sa ligne STR
	}
	if (e == nullptr) {
		return VIRTUELS_HORS_TABLE;
	}
	if (e->virtuel) {
		return VIRTUELS_LIGNE_VIRTUELLE;
	}
	if (e->no_near) {
		return VIRTUELS_NO_NEAR;
	}
	if (contient_ssr(e->format)) {
		return VIRTUELS_SSR;
	}
	if (!isfinite(e->lat) || !isfinite(e->lon) || fabs(e->lat) > 90 || fabs(e->lon) > 360) {
		return VIRTUELS_SANS_POSITION;
	}
	return VIRTUELS_CANDIDATE;
}

// Ligne STR d'une base si elle est candidate, sinon nullptr (raison : near_exclusion).
[[nodiscard]] static const struct str_entree *candidate(const struct service *s, const struct base_vivante *b)
{
	const struct str_entree *e;
	return near_exclusion(s, b, &e) == VIRTUELS_CANDIDATE ? e : nullptr;
}

[[nodiscard]] static struct near_position position_str(const struct str_entree *e)
{
	return (struct near_position){(float)e->lat, (float)e->lon};
}

void near_invalider(struct service *s)
{
	s->near_a_refaire = true;
	s->near_generation++;
}

void near_liberer(struct service *s)
{
	near_table_liberer(&s->near_table);
	free(s->near_candidats);
	s->near_candidats = nullptr;
	s->near_nb = 0;
}

[[nodiscard]] static int par_nom(const void *a, const void *b)
{
	const struct base_vivante *x = ((const struct near_candidat *)a)->base;
	const struct base_vivante *y = ((const struct near_candidat *)b)->base;
	return strcmp(x->mountpoint, y->mountpoint);
}

// Refait candidats et index si besoin. Mémoire épuisée : aucune candidate (journal ERR), et un
// nouvel essai à la recherche suivante.
static void indexer(struct service *s)
{
	if (!s->near_a_refaire) {
		return;
	}
	near_liberer(s);
	size_t n = 0;
	for (size_t k = 0; k < s->nb_cases_bases; k++) {
		for (const struct base_vivante *b = s->bases[k]; b != nullptr; b = b->suivante_hachage) {
			n += candidate(s, b) != nullptr;
		}
	}
	if (n > 0) {
		size_t octets;
		s->near_candidats = ckd_mul(&octets, n, sizeof *s->near_candidats) ? nullptr : malloc(octets);
		if (s->near_candidats == nullptr) {
			journal_ecrire(NIVEAU_ERR, "out of memory for the nearest base table");
			evenements_alerte(s, ALERTE_MEMOIRE, 1);
			return;
		}
	}
	for (size_t k = 0; n > 0 && k < s->nb_cases_bases; k++) {
		for (struct base_vivante *b = s->bases[k]; b != nullptr && s->near_nb < n; b = b->suivante_hachage) {
			const struct str_entree *e = candidate(s, b);
			if (e != nullptr) {
				s->near_candidats[s->near_nb++] = (struct near_candidat){position_str(e), b->nom, b};
			}
		}
	}
	if (s->near_nb > 1) {
		qsort(s->near_candidats, s->near_nb, sizeof *s->near_candidats, par_nom);
	}
	if (!near_table_construire(&s->near_table, s->near_candidats, s->near_nb)) {
		journal_ecrire(NIVEAU_ERR, "out of memory for the nearest base table");
		evenements_alerte(s, ALERTE_MEMOIRE, 1);
		near_liberer(s);
		return;
	}
	s->near_a_refaire = false;
}

// Abonne le rover à `b` ; la dernière trame de position de la base part en premier, telle que
// le filtre WebAssembly de la base l'a rendue (rien s'il l'a retirée ; diffusion.c).
// Trame périmée (relecture de la PR 78) : si elle a été gardée sous un autre état des modules
// (rechargement, filtre ajouté, retiré ou mis de côté depuis), elle n'est pas envoyée ; le rover
// reçoit la trame de position suivante de la base, par le flux, passée par le filtre du moment.
// Le filtre n'est pas rappelé ici : il verrait la trame hors de l'ordre du flux. Sans filtre
// avant ni maintenant (cas d'un caster sans clé wasm_*), rien ne change.
static void abonner(struct connexion *c, struct base_vivante *b)
{
	base_abonner(b, c);
	journal_ecrire(NIVEAU_INFO, "%s subscription done to %s", c->prefixe, b->nom);
	bool filtree = wasm_base_filtree(c->service, b);
	if ((filtree || b->rovers_filtree) &&
	    (filtree != b->rovers_filtree || b->rovers_generation != c->service->wasm_generation)) {
		b->longueur_rovers = 0;
	}
	if (b->longueur_rovers > 0) {
		if (evbuffer_add(bufferevent_get_output(c->bev), b->trame_rovers, b->longueur_rovers) != 0) {
			journal_ecrire(NIVEAU_ERR, "%s out of memory", c->prefixe);
			evenements_alerte(c->service, ALERTE_MEMOIRE, 1);
		} else {
			c->octets += b->longueur_rovers;
			c->dernier_envoi = service_secondes();
		}
	}
}

// Empreinte (FNV-1a sur 64 bits) des bases nommées par une ligne « dist_table » : nombre, puis
// noms. Deux résultats qui nomment les mêmes bases ont la même ; une collision ne fait que
// taire une ligne.
[[nodiscard]] static uint64_t empreinte(const struct near_resultat *r)
{
	uint64_t h = 14695981039346656037u;
	h = (h ^ (uint64_t)r->nb) * 1099511628211u;
	for (size_t k = 0; k < r->nb; k++) {
		for (const char *o = r->c[k]->nom;; o++) {
			h = (h ^ (unsigned char)*o) * 1099511628211u;
			if (*o == '\0') {
				break;
			}
		}
	}
	return h;
}

// Recherche, journal « dist_table », puis changement de base s'il y a lieu. `partie` : nom de la
// base qui vient de partir (le rover n'en a plus), pour le journal. `seul_changement` : calcul dû
// seulement à des candidates qui ont changé (rover immobile, base courante encore candidate) ;
// la ligne « dist_table » n'est alors écrite que si elle nomme d'autres bases que la précédente
// (sans cela, l'arrivée ou le départ d'une base, ou un rechargement, faisait écrire une ligne
// par rover NEAR : jusqu'à 1 000 lignes par seconde pour 10 000 rovers).
static void choisir(struct connexion *c, const char *raison, const char *partie, bool seul_changement)
{
	struct service *s = c->service;
	indexer(s);
	struct near_resultat r;
	near_chercher(&s->near_table, c->near_pos, &r);
	uint64_t e_r = empreinte(&r);
	// Ligne de l'actuel, à l'identique (« (null):0 » compris) : la position du rover n'est écrite
	// que là, au niveau INFO (journaux.md).
	if (!seul_changement || e_r != c->near_empreinte) {
		journal_ecrire(NIVEAU_INFO,
			       "%s dist_table from (%f, %f) (null):0, closest bases %s dist %.2f, %s dist %.2f", c->prefixe,
			       (double)c->near_pos.lat, (double)c->near_pos.lon, r.nb > 0 ? r.c[0]->nom : "-",
			       r.nb > 0 ? (double)r.d[0] : -1.0, r.nb > 1 ? r.c[1]->nom : "-",
			       r.nb > 1 ? (double)r.d[1] : -1.0);
	}
	c->near_empreinte = e_r;
	// Point de montage VBS : servi par le caster VBS quand la base la plus proche est dans la
	// fenêtre (vbs.c) ; sinon la règle NEAR, qui quitte le VBS s'il le servait.
	const struct cfg_vbs *v = vbs_config(s, c);
	// Servi par le VBS de ce point de montage : si vbs_choisir le lui retire, c'est que la base la
	// plus proche est sortie de la fenêtre élargie (raison vbs_sortie, evenements.md § 4.3). Un
	// repli (refus, échec) passe par near_base_partie, connexion VBS déjà oubliée.
	bool au_vbs = v != nullptr && c->vbs_sortante != nullptr;
	if (v != nullptr && vbs_choisir(c, v, &r)) {
		return;
	}
	struct base_vivante *courante = c->abonnement;
	const struct str_entree *e = courante != nullptr && !courante->vbs ? candidate(s, courante) : nullptr;
	float d = e != nullptr ? near_distance(c->near_pos, position_str(e)) : 0.0f;
	double h = s->cfg.hysteresis_m > 0 ? s->cfg.hysteresis_m : (double)NEAR_HYSTERESIS_M;
	struct base_vivante *choisie = near_decider(&r, courante, e != nullptr, d, h);
	if (choisie == nullptr || choisie == courante) {
		return;
	}
	bool quitte_vbs = courante != nullptr && courante->vbs;
	bool sortie = au_vbs && quitte_vbs && raison == nullptr;
	if (sortie) {
		journal_ecrire(NIVEAU_INFO, "%s VBS: leaving (nearest base %.1f km, out of window)", c->prefixe,
			       (double)r.d[0] / 1000);
	}
	journal_ecrire(NIVEAU_INFO, "%s Switching virtual source from %s to %s", c->prefixe,
		       courante != nullptr ? courante->nom : (partie != nullptr ? partie : "(null)"), choisie->nom);
	base_desabonner(c);
	abonner(c, choisie);
	if (quitte_vbs) {
		vbs_lacher(c);
	}
	const char *pourquoi = raison != nullptr ? raison : (e == nullptr ? "base_ecartee" : "base_plus_proche");
	if (sortie) {
		pourquoi = "vbs_sortie";
	}
	virtuels_noter_choix(c, pourquoi);
	if (!c->evt_rover) {
		evenements_rover_connect(c, c->montage_virtuel, c->ntrip2);
	} else {
		evenements_rover_bascule(c, pourquoi);
	}
}

void near_gga(struct connexion *c, const char *ligne, size_t n)
{
	if (!c->virtuel || c->etat != CNX_ROVER) {
		return;
	}
	struct gga g;
	struct near_position p;
	if (!gga_lire(ligne, n, &g) || !near_position_gga(&g, &p)) {
		return; // GGA fausse : ignorée sans un mot (banc 03 r4)
	}
	// Rover servi par le VBS : chaque GGA valide lui est relayée (la première est dans le chemin).
	vbs_relayer_gga(c, ligne, n);
	struct service *s = c->service;
	int64_t maintenant = service_millisecondes();
	bool a_base = c->abonnement != nullptr;
	bool encore = a_base && (c->abonnement->vbs || candidate(s, c->abonnement) != nullptr);
	bool changees = c->near_generation != s->near_generation;
	// Fin du repli sans VBS (`vbs.retry_delay`, ntrip.md § 6.1) : nouveau calcul à cette GGA, même
	// sans déplacement ni autre raison, pour que le VBS soit réessayé (une seule fois : remis à 0).
	bool echeance = c->vbs_repli_ms != 0 && maintenant >= c->vbs_repli_ms;
	if (echeance) {
		c->vbs_repli_ms = 0;
	}
	if (c->near_calcule && !echeance &&
	    !near_recalcul_du(a_base, encore, changees, maintenant, c->near_calcul_ms, c->near_pos, p)) {
		return;
	}
	// Recalcul dû seulement aux candidates : ni déplacement de plus de 10 m, ni base courante
	// écartée (near_recalcul_du), ni fin du repli.
	bool seul_changement = c->near_calcule && a_base && encore && !echeance &&
			       !(near_distance(c->near_pos, p) > (float)NEAR_DEPLACEMENT_M);
	c->near_gga = g;
	c->near_pos = p;
	c->near_calcul_ms = maintenant;
	c->near_calcule = true;
	c->near_generation = s->near_generation;
	choisir(c, nullptr, nullptr, seul_changement);
}

void near_base_partie(struct connexion *c, const char *ancienne)
{
	// Il avait une base : sa position du dernier calcul est connue.
	const char *raison = "base_ecartee";
	if (c->vbs_sortante != nullptr) {
		vbs_repli(c); // c'était son VBS : refus, échec ou fin du caster VBS
		raison = "vbs_repli";
	}
	c->near_calcul_ms = service_millisecondes();
	c->near_calcule = true;
	c->near_generation = c->service->near_generation;
	choisir(c, raison, ancienne, false);
}

void near_regler_ppp(struct service *s)
{
	if (s->cfg.nb_ppp_rtk_mountpoints == 0) {
		return;
	}
	// Rovers à déplacer, de toutes les bases PPP-RTK, mis de côté d'abord : leur nouveau choix
	// abonne à d'autres bases, jamais pendant le parcours de la table.
	struct connexion *attente = nullptr;
	for (size_t k = 0; k < s->nb_cases_bases; k++) {
		for (struct base_vivante *b = s->bases[k]; b != nullptr; b = b->suivante_hachage) {
			if (!near_ppp_rtk(s, b)) {
				continue;
			}
			size_t deplaces = 0;
			struct connexion *r = b->abonnes;
			while (r != nullptr) {
				struct connexion *suivant = r->abo_suivante;
				if (r->virtuel) {
					base_desabonner(r);
					r->near_attente = attente;
					r->near_ppp = b->nom;
					attente = r;
					deplaces++;
				}
				r = suivant;
			}
			if (deplaces > 0) {
				journal_ecrire(NIVEAU_INFO,
					       "%s is in ppp_rtk_mountpoints: %zu NEAR or VBS rover(s) detached, new choice made",
					       b->nom, deplaces);
			}
		}
	}
	while (attente != nullptr) {
		struct connexion *r = attente;
		attente = r->near_attente;
		r->near_attente = nullptr;
		const char *ancienne = r->near_ppp;
		r->near_ppp = nullptr;
		near_base_partie(r, ancienne);
	}
}
