// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Décodage « Transfer-Encoding: chunked » du flux d'une source NTRIP 2 (docs/contrats/ntrip.md
// § 3.1), tel que l'actuel le fait (sonde p21) :
// - ligne de taille terminée par « \r\n » exactement (un « \n » seul ne termine rien) ;
// - taille lue comme strtoul(…, 16) : blancs, signe et « 0x » admis, la suite ignorée
//   (« 10;ext » vaut 16), débordement : taille maximale ; sans chiffre : erreur, fin du flux ;
// - après les données d'un morceau, deux octets sont lus comme fin de morceau ; s'ils ne valent
//   pas « \r\n » c'est seulement signalé, et la lecture continue ;
// - morceau de taille 0 puis ses deux octets de fin : fin du flux.
// Écart voulu : ligne de taille bornée à CHUNKED_LIGNE_MAX octets (l'actuel n'a pas de borne).
// Fonctions pures : essais unitaires et fuzzing.

#ifndef CASTER_HTTP_CHUNKED_H
#define CASTER_HTTP_CHUNKED_H

#include <stddef.h>
#include <stdint.h>

enum { CHUNKED_LIGNE_MAX = 1024 };

enum chunked_etat {
	CHUNKED_ETAT_TAILLE,
	CHUNKED_ETAT_DONNEES,
	CHUNKED_ETAT_FIN_MORCEAU,
	CHUNKED_ETAT_TERMINE,
	CHUNKED_ETAT_ERREUR,
};

struct chunked {
	enum chunked_etat etat;
	uint64_t reste;  // octets de données restant dans le morceau courant
	bool dernier;    // morceau de taille 0
	size_t nb_ligne;
	char ligne[CHUNKED_LIGNE_MAX + 2];
	unsigned char fin[2];
	size_t nb_fin;
};

enum chunked_evenement {
	CHUNKED_BESOIN,          // toute l'entrée est consommée, attendre la suite
	CHUNKED_DONNEES,         // `donnees`, `nb_donnees` : octets du corps
	CHUNKED_FIN_INVALIDE,    // fin de morceau autre que « \r\n » (octets dans `fin`) ; on continue
	CHUNKED_TAILLE_INVALIDE, // ligne de taille illisible ou trop longue (`ligne`) ; flux terminé
	CHUNKED_TERMINE,         // fin normale du flux
};

struct chunked_sortie {
	const unsigned char *donnees;
	size_t nb_donnees;
	unsigned char fin[2];
	const char *ligne; // terminée par un octet nul, pour le journal (à échapper)
};

void chunked_init(struct chunked *c);

// Avance sur `entree` (`n` octets) ; `*consomme` reçoit le nombre d'octets lus. Appeler en
// boucle sur le reste tant que le résultat n'est pas CHUNKED_BESOIN, CHUNKED_TERMINE ou
// CHUNKED_TAILLE_INVALIDE.
[[nodiscard]] enum chunked_evenement chunked_avancer(struct chunked *c, const unsigned char *entree, size_t n,
						     size_t *consomme, struct chunked_sortie *s);

// Taille d'une ligne de taille (texte terminé par un octet nul) selon la règle ci-dessus ; faux
// sans chiffre.
[[nodiscard]] bool chunked_lire_taille(const char *ligne, uint64_t *taille);

#endif
