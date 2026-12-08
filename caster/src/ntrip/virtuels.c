// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// État des points de montage virtuels pour le back-office du hub : `GET /adm/api/v1/virtual`
// (docs/contrats/admin-api.md § 6). Aiguillage, clé `virtual_api` et contrôle d'accès (compte
// d'administration, comme la page des métriques) : src/ntrip/admin.c.
//
// Tout est relevé à la demande dans l'état que le service tient déjà (connexions, bases,
// sourcetable, configuration) ; seul l'abonnement d'un rover virtuel note en plus l'heure du
// choix, un compteur de bascules et la raison (virtuels_noter_choix) : rien par octet ni par GGA.
// Le JSON est écrit par src/admin/virtuels.c, à partir d'un état sans position ni adresse.

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ntrip/interne.h"

void virtuels_noter_choix(struct connexion *c, const char *raison)
{
	struct timespec t;
	if (clock_gettime(CLOCK_REALTIME, &t) != 0) {
		t = (struct timespec){.tv_sec = time(nullptr)};
	}
	c->near_choix_unix_ms = (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
	if (c->near_choisi) {
		if (c->near_bascules < UINT64_MAX) {
			c->near_bascules++;
		}
		c->near_raison = raison;
		// Métriques : même module des événements éteint, premier choix non compté.
		metriques_bascule(&c->service->metriques, raison);
	}
	c->near_choisi = true;
}

[[nodiscard]] static int par_nom_montage(const void *a, const void *b)
{
	return strcmp(((const struct virtuels_montage *)a)->nom, ((const struct virtuels_montage *)b)->nom);
}

[[nodiscard]] static int par_nom_base(const void *a, const void *b)
{
	return strcmp(((const struct virtuels_base *)a)->nom, ((const struct virtuels_base *)b)->nom);
}

[[nodiscard]] static int par_id(const void *a, const void *b)
{
	uint64_t x = ((const struct virtuels_rover *)a)->id;
	uint64_t y = ((const struct virtuels_rover *)b)->id;
	return (x > y) - (x < y);
}

// Élément `rtcm_filter` qui s'applique à ce point de montage, ou nullptr.
[[nodiscard]] static const struct cfg_rtcm_filter *filtre_de(const struct service *s, const char *nom)
{
	for (size_t k = 0; k < s->cfg.nb_rtcm_filter; k++) {
		if (strcmp(s->cfg.rtcm_filter[k].apply, nom) == 0) {
			return &s->cfg.rtcm_filter[k];
		}
	}
	return nullptr;
}

// Le rover suit-il le filtre de la configuration en service ? Un rover garde au rechargement le
// filtre de son arrivée (rtcm-filtre.md) ; même règles (ou aucun filtre des deux côtés) : oui.
[[nodiscard]] static bool filtre_actuel(const struct service *s, const struct connexion *c, const char *nom)
{
	const struct rtcm_filtre *f = nullptr;
	for (size_t k = 0; k < s->nb_filtres && f == nullptr; k++) {
		if (strcmp(s->filtres[k]->apply, nom) == 0) {
			f = s->filtres[k];
		}
	}
	if (c->filtre == f) {
		return true;
	}
	return c->filtre != nullptr && f != nullptr && memcmp(c->filtre->action, f->action, sizeof f->action) == 0;
}

[[nodiscard]] static bool rover_virtuel(const struct connexion *c)
{
	return c->virtuel && c->etat == CNX_ROVER && c->montage_virtuel != nullptr;
}

// Points de montage virtuels : lignes STR virtuelles, puis `vbs_mountpoint` (avec ou sans ligne
// STR), sans doublon, triés par nom.
[[nodiscard]] static bool relever_montages(const struct service *s, struct virtuels_montage **sortie, size_t *nb)
{
	const struct sourcetable *st = &s->fichiers.sourcetable;
	size_t n = s->cfg.nb_vbs;
	for (size_t k = 0; k < st->nb_str; k++) {
		n += st->str[k].virtuel;
	}
	*sortie = nullptr;
	*nb = 0;
	if (n == 0) {
		return true;
	}
	struct virtuels_montage *m = calloc(n, sizeof *m);
	if (m == nullptr) {
		return false;
	}
	size_t i = 0;
	for (size_t k = 0; k < st->nb_str && i < n; k++) {
		if (st->str[k].virtuel) {
			m[i++] = (struct virtuels_montage){.nom = st->str[k].mountpoint, .genre = VIRTUELS_NEAR, .dans_table = true};
		}
	}
	for (size_t k = 0; k < s->cfg.nb_vbs && i < n; k++) {
		const char *nom = s->cfg.vbs[k].vbs_mountpoint;
		bool vu = false;
		for (size_t j = 0; j < i; j++) {
			if (strcmp(m[j].nom, nom) == 0) {
				m[j].genre = VIRTUELS_VBS; // la configuration VBS l'emporte (connexion.c)
				vu = true;
				break;
			}
		}
		if (!vu) {
			m[i++] = (struct virtuels_montage){
				.nom = nom,
				.genre = VIRTUELS_VBS,
				.dans_table = sourcetable_chercher(st, nom) != nullptr,
			};
		}
	}
	for (size_t j = 0; j < i; j++) {
		m[j].filtre = filtre_de(s, m[j].nom);
	}
	if (i > 1) {
		qsort(m, i, sizeof *m, par_nom_montage);
	}
	*sortie = m;
	*nb = i;
	return true;
}

// Distance (m) du rover à sa base servie, d'après la position de son dernier calcul ; négative
// si elle n'est pas connue. La position elle-même ne sort pas d'ici.
[[nodiscard]] static double distance(const struct service *s, const struct connexion *c)
{
	const struct str_entree *e;
	(void)near_exclusion(s, c->abonnement, &e);
	if (!c->near_calcule || e == nullptr || !isfinite(e->lat) || !isfinite(e->lon) || fabs(e->lat) > 90 ||
	    fabs(e->lon) > 360) {
		return -1.0;
	}
	return (double)near_distance(c->near_pos, (struct near_position){(float)e->lat, (float)e->lon});
}

[[nodiscard]] static bool relever_rovers(const struct service *s, struct virtuels_montage *m, size_t nb_m,
					 struct virtuels_rover **sortie, size_t *nb)
{
	size_t n = 0;
	for (const struct connexion *c = s->connexions; c != nullptr; c = c->suivante) {
		n += rover_virtuel(c);
	}
	*sortie = nullptr;
	*nb = 0;
	if (n == 0) {
		return true;
	}
	struct virtuels_rover *r = calloc(n, sizeof *r);
	if (r == nullptr) {
		return false;
	}
	size_t i = 0;
	for (const struct connexion *c = s->connexions; c != nullptr && i < n; c = c->suivante) {
		if (!rover_virtuel(c)) {
			continue;
		}
		struct virtuels_montage cle = {.nom = c->montage_virtuel};
		struct virtuels_montage *t = nb_m > 0 ? bsearch(&cle, m, nb_m, sizeof *m, par_nom_montage) : nullptr;
		if (t != nullptr) {
			t->rovers++;
			t->rovers_filtre_ancien += !filtre_actuel(s, c, c->montage_virtuel);
		}
		struct virtuels_rover *v = &r[i++];
		*v = (struct virtuels_rover){
			.id = c->id,
			.montage = c->montage_virtuel,
			.service = VIRTUELS_AUCUNE,
			.distance_m = -1.0,
			.choix_unix_ms = c->near_choisi ? c->near_choix_unix_ms : 0,
			.bascules = c->near_bascules,
			.raison = c->near_raison,
			.compte = c->compte,
		};
		if (c->vbs_sortante != nullptr) {
			v->service = VIRTUELS_PAR_VBS;
		} else if (c->abonnement != nullptr && !c->abonnement->vbs) {
			v->service = VIRTUELS_BASE;
			v->base = c->abonnement->mountpoint;
			v->distance_m = distance(s, c);
		}
	}
	if (i > 1) {
		qsort(r, i, sizeof *r, par_id);
	}
	*sortie = r;
	*nb = i;
	return true;
}

[[nodiscard]] static bool relever_bases(const struct service *s, struct virtuels_base **sortie, size_t *nb)
{
	*sortie = nullptr;
	*nb = 0;
	if (s->nb_bases == 0) {
		return true;
	}
	struct virtuels_base *b = calloc(s->nb_bases, sizeof *b);
	if (b == nullptr) {
		return false;
	}
	size_t i = 0;
	for (size_t k = 0; k < s->nb_cases_bases; k++) {
		for (const struct base_vivante *v = s->bases[k]; v != nullptr && i < s->nb_bases; v = v->suivante_hachage) {
			const struct str_entree *e;
			size_t virtuels = 0;
			for (const struct connexion *r = v->abonnes; r != nullptr; r = r->abo_suivante) {
				virtuels += r->virtuel;
			}
			b[i++] = (struct virtuels_base){
				.nom = v->mountpoint,
				.exclusion = near_exclusion(s, v, &e),
				.rovers = v->nb_abonnes,
				.rovers_virtuels = virtuels,
			};
		}
	}
	if (i > 1) {
		qsort(b, i, sizeof *b, par_nom_base);
	}
	*sortie = b;
	*nb = i;
	return true;
}

[[nodiscard]] bool virtuels_page(struct service *s, char **corps, size_t *n)
{
	*corps = nullptr;
	*n = 0;
	struct virtuels_montage *m = nullptr;
	struct virtuels_rover *r = nullptr;
	struct virtuels_base *b = nullptr;
	size_t nm = 0;
	size_t nr = 0;
	size_t nb = 0;
	bool ok = relever_montages(s, &m, &nm) && relever_rovers(s, m, nm, &r, &nr) && relever_bases(s, &b, &nb);
	if (ok) {
		struct virtuels_etat e = {
			.montages = m,
			.nb_montages = nm,
			.total_montages = nm,
			.rovers = r,
			.nb_rovers = nr,
			.total_rovers = nr,
			.bases = b,
			.nb_bases = nb,
			.total_bases = nb,
		};
		ok = virtuels_ecrire(&e, corps, n);
	}
	free(m);
	free(r);
	free(b);
	return ok;
}
