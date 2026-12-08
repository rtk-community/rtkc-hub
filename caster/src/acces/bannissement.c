// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "acces/bannissement.h"

#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

enum : int64_t { OUBLI_MS = (int64_t)BAN_OUBLI_S * 1000 };

struct ban_entree {
	struct ban_entree *suivante;    // même case de la table de hachage
	struct ban_entree *ancienne;    // liste par activité (tête : la moins récente)
	struct ban_entree *recente;
	struct adresse cle;    // adresse IPv4, ou préfixe /64 d'une adresse IPv6 (port 0)
	uint32_t echecs;       // échecs dans la fenêtre en cours
	int64_t debut_fenetre; // millisecondes de l'horloge monotone
	int64_t dernier_echec;
	int64_t fin;           // fin du bannissement en cours (0 : aucun)
	uint32_t niveau;       // bannissements déjà prononcés (la durée double à chacun)
};

void ban_cle(const struct adresse *a, struct adresse *cle)
{
	adresse_cle(a, cle); // la même clé que le quota de connexions (net/adresse.h)
}

[[nodiscard]] static size_t case_de(const struct bannissement *b, const struct adresse *cle)
{
	uint64_t h = 1469598103934665603ULL;
	h = (h ^ (uint64_t)(unsigned int)cle->famille) * 1099511628211ULL;
	for (size_t k = 0; k < 16; k++) {
		h = (h ^ cle->octets[k]) * 1099511628211ULL;
	}
	return (size_t)(h % b->nb_cases);
}

[[nodiscard]] static struct ban_entree **chercher(const struct bannissement *b, const struct adresse *cle)
{
	struct ban_entree **p = &b->cases[case_de(b, cle)];
	while (*p != nullptr && !((*p)->cle.famille == cle->famille && memcmp((*p)->cle.octets, cle->octets, 16) == 0)) {
		p = &(*p)->suivante;
	}
	return p;
}

static void liste_retirer(struct bannissement *b, struct ban_entree *e)
{
	if (e->ancienne != nullptr) {
		e->ancienne->recente = e->recente;
	} else {
		b->tete = e->recente;
	}
	if (e->recente != nullptr) {
		e->recente->ancienne = e->ancienne;
	} else {
		b->queue = e->ancienne;
	}
	e->ancienne = e->recente = nullptr;
}

static void liste_en_fin(struct bannissement *b, struct ban_entree *e)
{
	e->ancienne = b->queue;
	e->recente = nullptr;
	if (b->queue != nullptr) {
		b->queue->recente = e;
	} else {
		b->tete = e;
	}
	b->queue = e;
}

// Retire l'entrée de sa case et de la liste, puis la libère.
static void supprimer(struct bannissement *b, struct ban_entree *e)
{
	struct ban_entree **p = chercher(b, &e->cle);
	*p = e->suivante;
	liste_retirer(b, e);
	free(e);
	b->nb--;
}

[[nodiscard]] bool ban_init(struct bannissement *b, size_t nb_cases, size_t max_entrees, const struct ban_reglage *r)
{
	*b = (struct bannissement){.reglage = *r, .max = max_entrees};
	b->cases = calloc(nb_cases, sizeof *b->cases);
	if (b->cases == nullptr) {
		return false;
	}
	b->nb_cases = nb_cases;
	return true;
}

static void vider(struct bannissement *b)
{
	for (size_t k = 0; k < b->nb_cases; k++) {
		struct ban_entree *e = b->cases[k];
		while (e != nullptr) {
			struct ban_entree *s = e->suivante;
			free(e);
			e = s;
		}
		b->cases[k] = nullptr;
	}
	b->nb = 0;
	b->tete = b->queue = nullptr;
}

void ban_liberer(struct bannissement *b)
{
	if (b->cases != nullptr) {
		vider(b);
	}
	free(b->cases);
	*b = (struct bannissement){};
}

void ban_regler(struct bannissement *b, const struct ban_reglage *r)
{
	b->reglage = *r;
	if (r->echecs == 0 && b->cases != nullptr) {
		vider(b);
	}
}

[[nodiscard]] bool ban_actif(const struct bannissement *b, const struct adresse *a, int64_t maintenant, int64_t *fin)
{
	if (b->reglage.echecs == 0 || b->nb == 0) {
		return false;
	}
	struct adresse cle;
	ban_cle(a, &cle);
	const struct ban_entree *e = *chercher(b, &cle);
	if (e == nullptr || e->fin <= maintenant) {
		return false;
	}
	if (fin != nullptr) {
		*fin = e->fin;
	}
	return true;
}

// Rien à retenir : ni bannissement en cours, ni échec dans la fenêtre, ni niveau à garder.
[[nodiscard]] static bool perimee(const struct bannissement *b, const struct ban_entree *e, int64_t maintenant)
{
	if (e->fin > maintenant) {
		return false;
	}
	if (e->niveau > 0) {
		return maintenant - e->dernier_echec >= OUBLI_MS && maintenant - e->fin >= OUBLI_MS;
	}
	return maintenant - e->debut_fenetre >= b->reglage.fenetre * 1000;
}

void ban_purger(struct bannissement *b, int64_t maintenant)
{
	if (b->nb == 0) {
		return;
	}
	for (size_t k = 0; k < b->nb_cases; k++) {
		struct ban_entree **p = &b->cases[k];
		while (*p != nullptr) {
			if (perimee(b, *p, maintenant)) {
				struct ban_entree *e = *p;
				*p = e->suivante;
				liste_retirer(b, e);
				free(e);
				b->nb--;
			} else {
				p = &(*p)->suivante;
			}
		}
	}
}

// Oublie l'adresse la moins récemment active. Une adresse bannie n'est jamais oubliée : sa fin
// de bannissement compte comme une activité à venir, elle repasse en fin de liste. Au plus
// BAN_EVICTION_ESSAIS adresses vues ; sans effet si toutes celles-là sont bannies.
static void evincer(struct bannissement *b, int64_t maintenant)
{
	for (int k = 0; k < BAN_EVICTION_ESSAIS && b->tete != nullptr; k++) {
		struct ban_entree *e = b->tete;
		if (e->fin > maintenant) {
			liste_retirer(b, e);
			liste_en_fin(b, e);
			continue;
		}
		if (e->echecs > 0 && maintenant - e->debut_fenetre < b->reglage.fenetre * 1000) {
			b->evince_actif = true; // des échecs récents sont perdus : à signaler
		}
		supprimer(b, e);
		return;
	}
}

[[nodiscard]] int64_t ban_echec(struct bannissement *b, const struct adresse *a, int64_t maintenant)
{
	const struct ban_reglage *r = &b->reglage;
	if (r->echecs == 0) {
		return 0;
	}
	struct adresse cle;
	ban_cle(a, &cle);
	struct ban_entree **p = chercher(b, &cle);
	if (*p == nullptr) {
		if (b->nb >= b->max) {
			if (maintenant - b->derniere_purge_pleine >= 1000) {
				b->derniere_purge_pleine = maintenant; // purge complète : une par seconde au plus
				b->nb_purges_pleines++;
				ban_purger(b, maintenant);
			}
			if (b->nb >= b->max) {
				evincer(b, maintenant);
			}
			p = chercher(b, &cle); // l'entrée oubliée pouvait précéder la place cherchée
		}
		if (b->nb >= b->max) {
			b->plein = true;
			return 0;
		}
		struct ban_entree *e = calloc(1, sizeof *e);
		if (e == nullptr) {
			b->plein = true;
			return 0;
		}
		e->cle = cle;
		e->debut_fenetre = maintenant;
		*p = e;
		liste_en_fin(b, e);
		b->nb++;
	}
	struct ban_entree *e = *p;
	liste_retirer(b, e); // activité : en fin de liste
	liste_en_fin(b, e);
	if (e->fin > maintenant) {
		return 0; // déjà bannie (connexion ouverte avant le bannissement) : rien de plus
	}
	if (e->niveau > 0 && maintenant - e->dernier_echec >= OUBLI_MS && maintenant - e->fin >= OUBLI_MS) {
		e->niveau = 0; // un jour sans échec : la durée revient à la première
	}
	e->dernier_echec = maintenant;
	if (maintenant - e->debut_fenetre >= r->fenetre * 1000) {
		e->debut_fenetre = maintenant;
		e->echecs = 0;
	}
	e->echecs++;
	if (e->echecs < r->echecs) {
		return 0;
	}
	int64_t duree = r->premiere;
	for (uint32_t k = 0; k < e->niveau && duree < r->maximum; k++) {
		duree *= 2;
	}
	if (duree > r->maximum) {
		duree = r->maximum;
	}
	if (e->niveau < UINT32_MAX) {
		e->niveau++;
	}
	e->echecs = 0;
	e->debut_fenetre = maintenant;
	e->fin = maintenant + duree * 1000;
	return duree;
}

[[nodiscard]] bool ban_coherente(const struct bannissement *b)
{
	size_t n = 0;
	const struct ban_entree *avant = nullptr;
	for (const struct ban_entree *e = b->tete; e != nullptr; e = e->recente) {
		if (e->ancienne != avant || ++n > b->nb || *chercher(b, &e->cle) != e) {
			return false;
		}
		avant = e;
	}
	if (b->queue != avant || n != b->nb || b->nb > b->max) {
		return false;
	}
	size_t m = 0;
	for (size_t k = 0; k < b->nb_cases; k++) {
		for (const struct ban_entree *e = b->cases[k]; e != nullptr; e = e->suivante) {
			m++;
		}
	}
	return m == b->nb;
}

[[nodiscard]] bool ban_evince_actif(struct bannissement *b)
{
	bool v = b->evince_actif;
	b->evince_actif = false;
	return v;
}

[[nodiscard]] bool ban_plein(struct bannissement *b)
{
	bool p = b->plein;
	b->plein = false;
	return p;
}
