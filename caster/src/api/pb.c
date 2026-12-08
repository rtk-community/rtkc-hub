// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture et écriture des messages de l'API d'administration en Protobuf
// (docs/contrats/admin-protobuf.md § 3). Le lecteur de protobuf-c reçoit un allocateur à
// budget : un message, même construit pour faire allouer beaucoup (champs inconnus, chaînes
// longues), ne prend jamais plus de API_DECODAGE_MAX octets.

#define _POSIX_C_SOURCE 200809L

#include "api/pb.h"

#include <stdckdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "caster_admin.pb-c.h"

// ---------------------------------------------------------------------------------------------
// Allocateur à budget : chaque bloc porte sa taille devant lui.

struct budget {
	size_t pris;
	size_t max;
	bool depasse; // une allocation refusée pour le budget (pas pour la mémoire)
};

enum { TETE = sizeof(max_align_t) };

[[nodiscard]] static void *allouer(void *donnees, size_t taille)
{
	struct budget *b = donnees;
	size_t total;
	size_t apres;
	if (ckd_add(&total, taille, (size_t)TETE) || ckd_add(&apres, b->pris, total) || apres > b->max) {
		b->depasse = true;
		return nullptr;
	}
	unsigned char *p = malloc(total);
	if (p == nullptr) {
		return nullptr;
	}
	memcpy(p, &total, sizeof total);
	b->pris = apres;
	return p + TETE;
}

static void rendre(void *donnees, void *bloc)
{
	if (bloc == nullptr) {
		return;
	}
	struct budget *b = donnees;
	unsigned char *p = (unsigned char *)bloc - TETE;
	size_t total;
	memcpy(&total, p, sizeof total);
	b->pris -= total;
	free(p);
}

// Champ montage d'une quarantaine ou d'un arrêt.
[[nodiscard]] static bool copier_montage(const char *m, struct api_demande *d)
{
	if (m == nullptr) {
		return false;
	}
	size_t n = strnlen(m, API_MONTAGE_MAX + 1);
	if (!api_nom_valide(m, n)) {
		return false;
	}
	memcpy(d->montage, m, n);
	d->montage[n] = '\0';
	return true;
}

[[nodiscard]] enum api_lecture api_pb_lire(const uint8_t *octets, size_t n, struct api_demande *d)
{
	return api_pb_lire_budget(octets, n, API_DECODAGE_MAX, d);
}

[[nodiscard]] enum api_lecture api_pb_lire_budget(const uint8_t *octets, size_t n, size_t budget,
						  struct api_demande *d)
{
	*d = (struct api_demande){};
	if (n > API_REQUETE_MAX) {
		return API_ILLISIBLE;
	}
	static const uint8_t vide[1] = {0};
	struct budget b = {.max = budget};
	ProtobufCAllocator a = {.alloc = allouer, .free = rendre, .allocator_data = &b};
	Caster__Adminpb__V1__Requete *r = caster__adminpb__v1__requete__unpack(&a, n, n > 0 ? octets : vide);
	if (r == nullptr) {
		return b.depasse ? API_BUDGET : API_ILLISIBLE;
	}
	enum api_lecture res = API_LU;
	// Encodage canonique exigé (contrat § 3.2) : réécrit par protobuf-c, le message doit redonner
	// exactement les mêmes octets (taille comparée d'abord : la réécriture tient alors dans
	// API_REQUETE_MAX). Cela refuse un champ inconnu, répété ou hors de l'ordre des numéros, deux
	// membres de l'opération, une valeur par défaut écrite, un entier écrit sur trop d'octets, et
	// une chaîne coupée par un octet nul (protobuf-c la lit jusqu'au nul).
	const ProtobufCMessage *sous = nullptr;
	switch (r->operation_case) {
	case CASTER__ADMINPB__V1__REQUETE__OPERATION_LIRE_ETAT:
		d->operation = API_OP_LIRE_ETAT;
		sous = &r->lire_etat->base;
		break;
	case CASTER__ADMINPB__V1__REQUETE__OPERATION_QUARANTAINE:
		d->operation = API_OP_QUARANTAINE;
		sous = &r->quarantaine->base;
		d->active = r->quarantaine->active != 0;
		if (!copier_montage(r->quarantaine->montage, d)) {
			res = API_NOM_REFUSE;
		}
		break;
	case CASTER__ADMINPB__V1__REQUETE__OPERATION_ARRET_URGENCE:
		d->operation = API_OP_ARRET;
		sous = &r->arret_urgence->base;
		d->active = r->arret_urgence->active != 0;
		if (!copier_montage(r->arret_urgence->montage, d)) {
			res = API_NOM_REFUSE;
		}
		break;
	case CASTER__ADMINPB__V1__REQUETE__OPERATION_APPLIQUER_REVISION:
		d->operation = API_OP_REVISION;
		sous = &r->appliquer_revision->base;
		d->revision_attendue = r->appliquer_revision->revision_attendue;
		d->demarrage_attendu = r->appliquer_revision->demarrage_attendu;
		d->revision_hub = r->appliquer_revision->revision_hub;
		if (d->revision_hub > API_REVISION_HUB_MAX) {
			res = API_REVISION_HUB_REFUSEE;
		}
		break;
	default:
		res = API_SANS_OPERATION;
		break;
	}
	uint8_t reecrit[API_REQUETE_MAX];
	if (r->base.n_unknown_fields != 0 || (sous != nullptr && sous->n_unknown_fields != 0) ||
	    caster__adminpb__v1__requete__get_packed_size(r) != n ||
	    caster__adminpb__v1__requete__pack(r, reecrit) != n || (n > 0 && memcmp(reecrit, octets, n) != 0)) {
		res = API_NON_CANONIQUE;
	}
	caster__adminpb__v1__requete__free_unpacked(r, &a);
	if (res != API_LU) {
		*d = (struct api_demande){};
	}
	return res;
}

// ---------------------------------------------------------------------------------------------
// Réponse.

[[nodiscard]] static Caster__Adminpb__V1__Resultat resultat_pb(enum api_resultat r)
{
	switch (r) {
	case API_RESULTAT_COMPLET:
		return CASTER__ADMINPB__V1__RESULTAT__RESULTAT_COMPLET;
	case API_RESULTAT_PARTIEL:
		return CASTER__ADMINPB__V1__RESULTAT__RESULTAT_PARTIEL;
	case API_RESULTAT_REFUSE:
		return CASTER__ADMINPB__V1__RESULTAT__RESULTAT_REFUSE;
	}
	return CASTER__ADMINPB__V1__RESULTAT__RESULTAT_INCONNU;
}

[[nodiscard]] static Caster__Adminpb__V1__Origine origine_pb(enum api_origine o)
{
	switch (o) {
	case API_ORIGINE_SIGNAL:
		return CASTER__ADMINPB__V1__ORIGINE__ORIGINE_SIGNAL;
	case API_ORIGINE_API:
		return CASTER__ADMINPB__V1__ORIGINE__ORIGINE_API;
	case API_ORIGINE_API_JSON:
		return CASTER__ADMINPB__V1__ORIGINE__ORIGINE_API_JSON;
	}
	return CASTER__ADMINPB__V1__ORIGINE__ORIGINE_INCONNUE;
}

// Ce que le message de l'état montre du journal : copies (les champs de protobuf-c ne sont pas
// const), libérées après l'écriture.
struct copie_journal {
	Caster__Adminpb__V1__EntreeRevision entrees[API_JOURNAL_MAX];
	Caster__Adminpb__V1__EntreeRevision *pointeurs[API_JOURNAL_MAX];
	char gardes[API_JOURNAL_MAX][API_GARDES_MAX][16];
	char *pointeurs_gardes[API_JOURNAL_MAX][API_GARDES_MAX];
};

static void remplir_journal(const struct api_journal *j, struct copie_journal *c, Caster__Adminpb__V1__Etat *e)
{
	size_t nb = 0;
	for (size_t k = 0; k < API_JOURNAL_MAX; k++) {
		const struct api_revision *r = api_journal_entree(j, k);
		if (r == nullptr) {
			break;
		}
		Caster__Adminpb__V1__EntreeRevision *x = &c->entrees[nb];
		*x = (Caster__Adminpb__V1__EntreeRevision)CASTER__ADMINPB__V1__ENTREE_REVISION__INIT;
		x->revision = r->revision;
		x->heure_ms = r->heure_ms;
		x->origine = origine_pb(r->origine);
		x->resultat = resultat_pb(r->resultat);
		x->montages_ajoutes = r->ajoutes;
		x->montages_retires = r->retires;
		x->revision_hub = r->revision_hub;
		size_t ng = r->nb_gardes < API_GARDES_MAX ? r->nb_gardes : API_GARDES_MAX;
		for (size_t g = 0; g < ng; g++) {
			const char *t = r->gardes[g] != nullptr ? r->gardes[g] : "";
			size_t l = strnlen(t, sizeof c->gardes[nb][g] - 1);
			memcpy(c->gardes[nb][g], t, l);
			c->gardes[nb][g][l] = '\0';
			c->pointeurs_gardes[nb][g] = c->gardes[nb][g];
		}
		x->n_fichiers_gardes = ng;
		x->fichiers_gardes = ng > 0 ? c->pointeurs_gardes[nb] : nullptr;
		c->pointeurs[nb] = x;
		nb++;
	}
	e->n_journal = nb;
	e->journal = nb > 0 ? c->pointeurs : nullptr;
}

[[nodiscard]] bool api_pb_ecrire(const struct api_reponse *r, uint8_t **octets, size_t *n)
{
	*octets = nullptr;
	*n = 0;
	Caster__Adminpb__V1__Reponse m = CASTER__ADMINPB__V1__REPONSE__INIT;
	m.statut = (Caster__Adminpb__V1__Statut)r->statut;
	m.revision = r->revision;
	m.demarrage = r->demarrage;
	m.rovers_coupes = r->rovers_coupes;
	if (r->avec_resultat) {
		m.resultat = resultat_pb(r->resultat);
	}
	m.revision_hub = r->revision_hub;
	// Copies : les champs de protobuf-c ne sont pas const. Noms du contrat, 15 octets au plus.
	char refuses[API_REFUSES_MAX][16];
	char *pointeurs_refuses[API_REFUSES_MAX];
	size_t nr = r->refus.nb < API_REFUSES_MAX ? r->refus.nb : API_REFUSES_MAX;
	for (size_t k = 0; k < nr; k++) {
		const char *t = r->refus.noms[k] != nullptr ? r->refus.noms[k] : "";
		size_t l = strnlen(t, sizeof refuses[k] - 1);
		memcpy(refuses[k], t, l);
		refuses[k][l] = '\0';
		pointeurs_refuses[k] = refuses[k];
	}
	m.n_fichiers_refuses = nr;
	m.fichiers_refuses = nr > 0 ? pointeurs_refuses : nullptr;
	Caster__Adminpb__V1__Etat e = CASTER__ADMINPB__V1__ETAT__INIT;
	struct copie_journal *c = nullptr;
	if (r->etat != nullptr) {
		e.revision = r->revision;
		e.n_quarantaines = r->etat->listes[API_QUARANTAINE].nb;
		e.quarantaines = r->etat->listes[API_QUARANTAINE].noms;
		e.n_arrets_urgence = r->etat->listes[API_ARRET].nb;
		e.arrets_urgence = r->etat->listes[API_ARRET].noms;
		e.revision_hub = r->etat->revision_hub;
		e.modifie_localement = r->etat->modifie_localement;
		if (r->journal != nullptr) {
			c = calloc(1, sizeof *c);
			if (c == nullptr) {
				return false;
			}
			remplir_journal(r->journal, c, &e);
		}
		m.etat = &e;
	}
	size_t taille = caster__adminpb__v1__reponse__get_packed_size(&m);
	// Un octet de plus : malloc(0) peut rendre nullptr, ce qui ne doit pas passer pour un échec.
	uint8_t *t = malloc(taille + 1);
	if (t == nullptr) {
		free(c);
		return false;
	}
	size_t ecrit = caster__adminpb__v1__reponse__pack(&m, t);
	free(c);
	if (ecrit != taille) {
		free(t);
		return false;
	}
	*octets = t;
	*n = ecrit;
	return true;
}
