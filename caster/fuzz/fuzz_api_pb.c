// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : entrées nouvelles de l'API d'administration en Protobuf
// (docs/contrats/admin-protobuf.md).
//   1. le corps d'une requête (réseau) : lu par protobuf-c avec l'allocateur à budget ; une
//      requête acceptée a une opération connue et, pour une quarantaine ou un arrêt, un nom
//      admis ; ré-encodée par protobuf-c, elle redonne exactement les mêmes octets (encodage
//      canonique) ;
//   2. le fichier d'état (disque) : lecture stricte ; un état accepté se réécrit, et ce texte se
//      relit à l'identique.
// Premier octet : choix de l'essai.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "api/etat.h"
#include "api/pb.h"
#include "caster_admin.pb-c.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

static void essai_requete(const uint8_t *o, size_t n)
{
	struct api_demande d;
	enum api_lecture l = api_pb_lire(o, n, &d);
	if (l != API_LU) {
		// Champ par champ (le remplissage de la structure n'a pas de valeur fixée).
		if (d.operation != API_OP_LIRE_ETAT || d.active || d.revision_attendue != 0 || d.demarrage_attendu != 0 ||
		    d.revision_hub != 0) {
			abort(); // rien n'est rendu d'une requête refusée
		}
		for (size_t k = 0; k < sizeof d.montage; k++) {
			if (d.montage[k] != '\0') {
				abort();
			}
		}
		return;
	}
	if (n > API_REQUETE_MAX || d.revision_hub > API_REVISION_HUB_MAX) {
		abort(); // une requête admise ne porte jamais plus de 2⁵³ − 1 en révision du hub
	}
	// Ré-encodée à partir de ce qui a été compris : mêmes octets.
	Caster__Adminpb__V1__Requete r = CASTER__ADMINPB__V1__REQUETE__INIT;
	Caster__Adminpb__V1__LireEtat le = CASTER__ADMINPB__V1__LIRE_ETAT__INIT;
	// Fonctions d'initialisation plutôt que les macros *__INIT, qui ôtent un const (-Wcast-qual).
	Caster__Adminpb__V1__Quarantaine q;
	caster__adminpb__v1__quarantaine__init(&q);
	Caster__Adminpb__V1__ArretUrgence a;
	caster__adminpb__v1__arret_urgence__init(&a);
	Caster__Adminpb__V1__AppliquerRevision v = CASTER__ADMINPB__V1__APPLIQUER_REVISION__INIT;
	switch (d.operation) {
	case API_OP_LIRE_ETAT:
		r.operation_case = CASTER__ADMINPB__V1__REQUETE__OPERATION_LIRE_ETAT;
		r.lire_etat = &le;
		break;
	case API_OP_QUARANTAINE:
		if (!api_nom_valide(d.montage, strlen(d.montage))) {
			abort();
		}
		q.montage = d.montage;
		q.active = d.active;
		r.operation_case = CASTER__ADMINPB__V1__REQUETE__OPERATION_QUARANTAINE;
		r.quarantaine = &q;
		break;
	case API_OP_ARRET:
		if (!api_nom_valide(d.montage, strlen(d.montage))) {
			abort();
		}
		a.montage = d.montage;
		a.active = d.active;
		r.operation_case = CASTER__ADMINPB__V1__REQUETE__OPERATION_ARRET_URGENCE;
		r.arret_urgence = &a;
		break;
	case API_OP_REVISION:
		v.revision_attendue = d.revision_attendue;
		v.demarrage_attendu = d.demarrage_attendu;
		v.revision_hub = d.revision_hub;
		r.operation_case = CASTER__ADMINPB__V1__REQUETE__OPERATION_APPLIQUER_REVISION;
		r.appliquer_revision = &v;
		break;
	default:
		abort();
	}
	uint8_t sortie[API_REQUETE_MAX];
	if (caster__adminpb__v1__requete__get_packed_size(&r) != n) {
		abort();
	}
	size_t m = caster__adminpb__v1__requete__pack(&r, sortie);
	if (m != n || memcmp(sortie, o, n) != 0) {
		abort();
	}
}

static void essai_etat(const uint8_t *o, size_t n)
{
	struct api_etat e;
	struct erreur err;
	if (!api_etat_lire_texte((const char *)o, n, &e, &err)) {
		if (e.listes[0].nb != 0 || e.listes[1].nb != 0 || e.listes[0].noms != nullptr || e.listes[1].noms != nullptr ||
		    e.revision_hub != 0 || e.modifie_localement) {
			abort();
		}
		return;
	}
	char *t;
	size_t l;
	if (!api_etat_ecrire_texte(&e, &t, &l)) {
		abort();
	}
	// Le texte lu peut ne pas être rangé : seule la réécriture du relu doit être identique.
	struct api_etat relu;
	if (!api_etat_lire_texte(t, l, &relu, &err)) {
		abort();
	}
	// Révision du hub et drapeau gardés ; jamais de drapeau sans révision.
	if (relu.revision_hub != e.revision_hub || relu.modifie_localement != e.modifie_localement ||
	    (e.modifie_localement && e.revision_hub == 0)) {
		abort();
	}
	char *t2;
	size_t l2;
	if (!api_etat_ecrire_texte(&relu, &t2, &l2) || l2 != l || memcmp(t, t2, l) != 0) {
		abort();
	}
	free(t);
	free(t2);
	api_etat_liberer(&relu);
	api_etat_liberer(&e);
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille == 0) {
		return 0;
	}
	if (donnees[0] & 1) {
		essai_etat(donnees + 1, taille - 1);
	} else {
		essai_requete(donnees + 1, taille - 1);
	}
	return 0;
}
