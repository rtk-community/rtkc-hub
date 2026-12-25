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
//
// Clé near_respect_rights, avec un contrôle des rovers : un rover n'a parmi elles que celles qu'il
// pourrait demander par leur nom (bases publiques, et celles de son compte). Un index des bases
// publiques, un par groupe et un par compte limité, chacun fait à la première recherche qui en a
// besoin : une recherche coûte toujours de l'ordre de log(n), jamais un parcours des bases.

#define _POSIX_C_SOURCE 200809L

#include <event2/buffer.h>
#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

#include "commun/gga.h"
#include "journal/journal.h"
#include "ntrip/interne.h"

enum { NEAR_RETRAIT_S = 13 }; // near_regler : après le recalcul à la GGA (10 s), avant les 15 s promises

// Bases vivantes nommées par un groupe ou un compte (near_listes), faite à la demande.
struct near_liste {
	bool faite;
	struct near_table table;
};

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

// Les droits limitent-ils le choix ?
[[nodiscard]] static bool droits_suivis(const struct service *s)
{
	return s->cfg.near_respect_rights && s->fichiers.chemin_rover_auth != nullptr;
}

// Ligne STR d'une base que ce rover peut recevoir par NEAR, sinon nullptr.
[[nodiscard]] static const struct str_entree *admise(const struct connexion *c, const struct base_vivante *b)
{
	const struct service *s = c->service;
	const struct str_entree *e = candidate(s, b);
	if (e == nullptr || !droits_suivis(s) || comptes_public(&s->fichiers.rover_auth, b->mountpoint)) {
		return e;
	}
	const struct compte *compte = acces_compte(s, c);
	return compte != nullptr && comptes_droit(&s->fichiers.rover_auth, compte, b->mountpoint) ? e : nullptr;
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
	near_table_liberer(&s->near_publiques);
	s->near_toutes_publiques = false;
	for (size_t k = 0; k < s->near_nb_listes; k++) {
		near_table_liberer(&s->near_listes[k].table);
	}
	free(s->near_listes);
	s->near_listes = nullptr;
	s->near_nb_listes = 0;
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

static void sans_memoire(struct service *s)
{
	journal_ecrire(NIVEAU_ERR, "out of memory for the nearest base table");
	evenements_alerte(s, ALERTE_MEMOIRE, 1);
}

// Index des candidates publiques, et place des listes des groupes et des comptes. Faux si la
// mémoire manque.
[[nodiscard]] static bool indexer_droits(struct service *s)
{
	const struct table_comptes *t = &s->fichiers.rover_auth;
	size_t *publiques = s->near_nb > 0 ? calloc(s->near_nb, sizeof *publiques) : nullptr;
	if (publiques == nullptr && s->near_nb > 0) {
		return false;
	}
	size_t n = 0;
	for (size_t k = 0; k < s->near_nb; k++) {
		const struct base_vivante *b = s->near_candidats[k].base;
		if (comptes_public(t, b->mountpoint)) {
			publiques[n++] = k;
		}
	}
	bool ok = true;
	s->near_toutes_publiques = n == s->near_nb;
	if (!s->near_toutes_publiques) {
		ok = near_table_construire_choix(&s->near_publiques, s->near_candidats, publiques, n);
		size_t nb = t->nb_groupes + t->nb; // bornés par la lecture (COMPTES_GROUPES_MAX, COMPTES_MAX)
		s->near_listes = ok && nb > 0 ? calloc(nb, sizeof *s->near_listes) : nullptr;
		s->near_nb_listes = s->near_listes != nullptr ? nb : 0;
		ok = ok && s->near_nb_listes == nb;
	}
	free(publiques);
	return ok;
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
			sans_memoire(s);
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
	if (!near_table_construire(&s->near_table, s->near_candidats, s->near_nb) ||
	    (droits_suivis(s) && !indexer_droits(s))) {
		sans_memoire(s);
		near_liberer(s);
		return;
	}
	s->near_a_refaire = false;
}

[[nodiscard]] static int par_montage(const void *cle, const void *candidat)
{
	const struct base_vivante *b = ((const struct near_candidat *)candidat)->base;
	return strcmp(cle, b->mountpoint);
}

// Ajoute à `r` les plus proches des bases nommées par `montages` (liste de rang `rang`).
static void chercher_liste(struct service *s, size_t rang, char *const *montages, size_t nb, struct near_position p,
			   struct near_resultat *r)
{
	if (nb == 0 || rang >= s->near_nb_listes) {
		return;
	}
	struct near_liste *l = &s->near_listes[rang];
	if (!l->faite) {
		size_t *indices = calloc(nb, sizeof *indices);
		size_t n = 0;
		for (size_t k = 0; indices != nullptr && k < nb; k++) {
			const struct near_candidat *c =
				bsearch(montages[k], s->near_candidats, s->near_nb, sizeof *c, par_montage);
			if (c != nullptr) {
				indices[n++] = (size_t)(c - s->near_candidats);
			}
		}
		l->faite = indices != nullptr && near_table_construire_choix(&l->table, s->near_candidats, indices, n);
		free(indices);
		if (!l->faite) {
			sans_memoire(s); // rien de cette liste cette fois-ci
			return;
		}
	}
	near_chercher_aussi(&l->table, p, r);
}

// Les deux bases les plus proches parmi celles que ce rover peut recevoir. Vrai si ses droits ont
// écarté, ou pu écarter, des candidates.
[[nodiscard]] static bool chercher(const struct connexion *c, struct near_resultat *r)
{
	struct service *s = c->service;
	indexer(s);
	const struct table_comptes *t = &s->fichiers.rover_auth;
	const struct compte *e = droits_suivis(s) ? acces_compte(s, c) : nullptr;
	if (!droits_suivis(s) || s->near_toutes_publiques || (e != nullptr && e->tous)) {
		near_chercher(&s->near_table, c->near_pos, r);
		return false;
	}
	near_chercher(&s->near_publiques, c->near_pos, r);
	for (size_t k = 0; e != nullptr && k < e->nb_groupes; k++) {
		const struct groupe_comptes *g = &t->groupes[e->groupes[k]];
		chercher_liste(s, e->groupes[k], g->montages, g->nb, c->near_pos, r);
	}
	if (e != nullptr) {
		chercher_liste(s, t->nb_groupes + (size_t)(e - t->comptes), e->montages, e->nb_montages, c->near_pos, r);
	}
	return true;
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
	struct near_resultat r;
	bool limite = chercher(c, &r);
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
	// La fenêtre se juge sur toutes les candidates : aucune n'est servie par là, et un compte qui n'a
	// droit qu'au point de montage VBS y reste servi. Le repli, lui, suit les droits (`r`).
	struct near_resultat fenetre = r;
	if (v != nullptr && limite) {
		near_chercher(&s->near_table, c->near_pos, &fenetre);
	}
	if (v != nullptr && vbs_choisir(c, v, &fenetre)) {
		c->near_arret = false;
		return;
	}
	struct base_vivante *courante = c->abonnement;
	const struct str_entree *e = courante != nullptr && !courante->vbs ? admise(c, courante) : nullptr;
	float d = e != nullptr ? near_distance(c->near_pos, position_str(e)) : 0.0f;
	double h = s->cfg.hysteresis_m > 0 ? s->cfg.hysteresis_m : (double)NEAR_HYSTERESIS_M;
	struct base_vivante *choisie = near_decider(&r, courante, e != nullptr, d, h);
	c->near_arret = choisie == nullptr && (c->near_arret || courante != nullptr || limite);
	if (choisie == courante) {
		return;
	}
	bool quitte_vbs = courante != nullptr && courante->vbs;
	bool sortie = au_vbs && quitte_vbs && raison == nullptr;
	if (sortie) {
		journal_ecrire(NIVEAU_INFO, "%s VBS: leaving (nearest base %.1f km, out of window)", c->prefixe,
			       (double)fenetre.d[0] / 1000);
	}
	if (choisie == nullptr) {
		// Base (ou VBS) à quitter, aucune autre admise : plus rien n'est envoyé, la connexion reste
		// ouverte. Pas une bascule : la raison seule est notée, la bascule sera comptée à la reprise.
		journal_ecrire(NIVEAU_INFO, "%s Leaving virtual source %s: no base allowed for this rover, waiting",
			       c->prefixe, courante->nom);
		base_desabonner(c);
		if (quitte_vbs) {
			vbs_lacher(c);
		}
		c->near_raison = sortie ? "vbs_sortie" : "base_ecartee";
		return;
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
	bool encore = a_base && (c->abonnement->vbs || admise(c, c->abonnement) != nullptr);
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
	// écartée (near_recalcul_du), ni fin du repli. Ou rover à qui aucune base n'est admise : sans
	// cela, une ligne par seconde tant qu'il attend.
	bool seul_changement = c->near_calcule && !echeance &&
			       ((a_base && encore && !(near_distance(c->near_pos, p) > (float)NEAR_DEPLACEMENT_M)) ||
				(!a_base && c->near_arret));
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

// Nouveau choix, depuis leur dernière position, pour les rovers en attente d'une base admise et, si
// `retirer`, pour ceux dont la base ne l'est plus. Rend le nombre de ces derniers. Un choix n'ôte
// jamais une connexion de la liste ; au plus il en ajoute une en tête (VBS).
[[nodiscard]] static size_t reviser(struct service *s, bool retirer)
{
	size_t n = 0;
	for (struct connexion *c = s->connexions; c != nullptr; c = c->suivante) {
		if (!c->virtuel || c->etat != CNX_ROVER || !c->near_calcule) {
			continue;
		}
		const struct base_vivante *b = c->abonnement;
		bool a_quitter = b != nullptr && !b->vbs && admise(c, b) == nullptr;
		n += a_quitter;
		if ((a_quitter && retirer) || (b == nullptr && c->near_arret)) {
			c->near_calcul_ms = service_millisecondes();
			c->near_generation = s->near_generation;
			choisir(c, nullptr, nullptr, !a_quitter);
		}
	}
	return n;
}

static void retrait_cb(evutil_socket_t fd, short quoi, void *arg)
{
	(void)fd;
	(void)quoi;
	(void)reviser(arg, true);
}

void near_regler(struct service *s)
{
	if (reviser(s, s->cfg.near_respect_rights) == 0 || s->cfg.near_respect_rights) {
		return;
	}
	// Délai déjà en cours (rechargements rapprochés) : gardé, il finit avant celui-ci.
	if (s->near_minuterie == nullptr) {
		s->near_minuterie = evtimer_new(s->base, retrait_cb, s);
	}
	const struct timeval delai = {.tv_sec = NEAR_RETRAIT_S};
	if (s->near_minuterie == nullptr ||
	    (!evtimer_pending(s->near_minuterie, nullptr) && evtimer_add(s->near_minuterie, &delai) != 0)) {
		(void)reviser(s, true); // pas de minuterie : tout de suite
	}
}
