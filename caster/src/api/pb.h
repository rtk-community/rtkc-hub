// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Messages de l'API d'administration en Protobuf (proto/caster_admin.proto ;
// docs/contrats/admin-protobuf.md § 3) : lecture bornée d'une requête, écriture d'une réponse.
// Fonctions pures (protobuf-c, sans réseau) : essais unitaires et fuzzing. Le code généré par
// protoc-c n'est vu que par pb.c.

#ifndef CASTER_API_PB_H
#define CASTER_API_PB_H

#include <stddef.h>
#include <stdint.h>

#include "api/etat.h"

enum {
	API_REQUETE_MAX = 4096,        // octets du corps d'une requête (au-delà : 413)
	API_DECODAGE_MAX = 64 * 1024,  // mémoire que protobuf-c peut prendre pour la lire
};

enum api_operation {
	API_OP_LIRE_ETAT,
	API_OP_QUARANTAINE,
	API_OP_ARRET,
	API_OP_REVISION,
};

// Requête lue et vérifiée.
struct api_demande {
	enum api_operation operation;
	char montage[API_MONTAGE_MAX + 1]; // quarantaine, arrêt : nom admis par api_nom_valide
	bool active;                       // quarantaine, arrêt : poser (vrai) ou lever (faux)
	uint64_t revision_attendue;        // appliquer_revision
	uint64_t demarrage_attendu;        // appliquer_revision
	uint64_t revision_hub;             // appliquer_revision : révision du hub (0 : absente)
};

// Plus grand numéro de révision du hub admis par appliquer_revision : 2⁵³ − 1, le plus grand
// entier qu'un événement porte (evenements.md § 3) et qu'un nombre à virgule (métriques, JSON)
// garde exact. Au-delà : refusé à la lecture (400), rien n'est contrôlé ni changé.
enum : uint64_t { API_REVISION_HUB_MAX = (UINT64_C(1) << 53) - 1 };

enum api_lecture {
	API_LU,
	API_ILLISIBLE,    // pas un message Requete (protobuf-c refuse), ou mémoire épuisée
	API_BUDGET,       // la lecture demandait plus que le budget de mémoire (API_DECODAGE_MAX)
	API_NON_CANONIQUE, // champ inconnu, champ en double, valeur par défaut écrite, encodage non minimal
	API_SANS_OPERATION,
	API_NOM_REFUSE,   // montage absent, trop long, ou octet refusé
	API_REVISION_HUB_REFUSEE, // revision_hub au-delà de API_REVISION_HUB_MAX
};

// Lit `n` octets (au plus API_REQUETE_MAX). La mémoire prise par protobuf-c est bornée par
// API_DECODAGE_MAX ; tout est rendu avant le retour.
[[nodiscard]] enum api_lecture api_pb_lire(const uint8_t *octets, size_t n, struct api_demande *d);
// La même avec un autre budget (essais : un message admis dont la lecture dépasse un petit budget).
[[nodiscard]] enum api_lecture api_pb_lire_budget(const uint8_t *octets, size_t n, size_t budget,
						  struct api_demande *d);

enum api_statut {
	API_STATUT_OK = 1,
	API_STATUT_DEJA_FAIT = 2,
	API_STATUT_REVISION_PERIMEE = 3,
	API_STATUT_RECHARGEMENT_REFUSE = 4,
	API_STATUT_PLEIN = 5,
	API_STATUT_ETAT_NON_ECRIT = 6,
	API_STATUT_MONTAGE_VIRTUEL = 7,
	API_STATUT_REVISION_INCOHERENTE = 8,
};

struct api_reponse {
	enum api_statut statut;
	uint64_t revision;
	uint64_t demarrage; // identifiant de ce démarrage (jamais 0)
	uint32_t rovers_coupes;
	bool avec_resultat;
	enum api_resultat resultat;
	uint64_t revision_hub; // révision du hub en vigueur (0 : aucune, champ non écrit)
	struct api_refus refus; // révision du hub refusée ou non adoptée : fichiers en défaut
	// lire_etat : état et journal donnés (sinon nullptr).
	const struct api_etat *etat;
	const struct api_journal *journal;
};

// Corps de la réponse (alloué, à libérer par free ; `*n` peut valoir 0 avec un tampon non nul).
// Faux si la mémoire manque.
[[nodiscard]] bool api_pb_ecrire(const struct api_reponse *r, uint8_t **octets, size_t *n);

#endif
