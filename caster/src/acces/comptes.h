// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Comptes des rovers (extension de ce caster, absente de l'actuel : docs/extensions/acces.md).
// Fichier nommé par la clé `rover_auth_file` de caster.yaml, une entrée par ligne, champs séparés
// par « : » comme source.auth :
//
//   group:NOM:POINT1,POINT2,…
//   user:NOM:EMPREINTE:SESSIONS:DROITS
//
// EMPREINTE : crypt(3) « $5$ » ou « $6$ » seulement (jamais de mot de passe en clair) ; SESSIONS :
// sessions simultanées au plus (-1 : sans limite, 0 : compte désactivé) ; DROITS : liste séparée
// par « , » de points de montage, de groupes « @NOM » ou « * » (tous). Toute ligne fautive refuse
// le fichier entier (au rechargement, l'ancien est gardé). Les messages ne recopient jamais le
// contenu lu.

#ifndef CASTER_ACCES_COMPTES_H
#define CASTER_ACCES_COMPTES_H

#include <stddef.h>
#include <stdint.h>

#include "acces/shacrypt.h"
#include "commun/erreur.h"
#include "commun/fichier.h"

enum {
	COMPTES_TAILLE_MAX = 4 * 1024 * 1024, // octets du fichier
	COMPTES_LIGNE_MAX = 8192,             // octets d'une ligne, fin de ligne non comprise
	COMPTES_MAX = 100000,                 // comptes
	COMPTES_GROUPES_MAX = 10000,
	COMPTES_NOM_MAX = 128,                // octets d'un nom de compte ou de groupe
	COMPTES_MONTAGE_MAX = 100,            // octets d'un nom de point de montage
	COMPTES_SESSIONS_MAX = 1000000,
	COMPTES_SANS_LIMITE = -1,
};

struct groupe_comptes {
	char *nom;
	char **montages; // triés (recherche par dichotomie)
	size_t nb;
	unsigned long numero;
};

struct compte {
	char *nom;
	struct shacrypt empreinte;
	int32_t sessions_max; // COMPTES_SANS_LIMITE, 0 (désactivé) ou maximum
	bool tous;            // droit « * »
	char **montages;      // droits directs, triés
	size_t nb_montages;
	size_t *groupes;      // indices dans table_comptes.groupes
	size_t nb_groupes;
	unsigned long numero;
};

struct table_comptes {
	struct compte *comptes; // triés par nom
	size_t nb;
	struct groupe_comptes *groupes; // triés par nom
	size_t nb_groupes;
	// Empreinte calculée pour un nom inconnu (réglages les plus répandus du fichier) : même
	// durée qu'un compte existant, pas d'indice sur l'existence d'un nom.
	struct shacrypt factice;
	bool factice_present;
	struct avertissements avertissements;
};

// Lit un fichier de comptes en mémoire. Échec : `t` est vide, `err` dit pourquoi (ligne et nature
// de la faute, jamais le contenu).
[[nodiscard]] bool comptes_lire_texte(const char *texte, size_t taille, struct table_comptes *t, struct erreur *err);

[[nodiscard]] bool comptes_lire_fichier(const char *chemin, struct table_comptes *t, struct erreur *err);

// Libère tout et efface les empreintes. Accepte une table vide.
void comptes_liberer(struct table_comptes *t);

[[nodiscard]] const struct compte *comptes_chercher(const struct table_comptes *t, const char *nom);

// Le compte a-t-il droit au point de montage `montage` (sans « / ») ?
[[nodiscard]] bool comptes_droit(const struct table_comptes *t, const struct compte *c, const char *montage);

enum comptes_verdict {
	COMPTES_ACCEPTE,   // mot de passe juste, compte actif, droit sur le point de montage
	COMPTES_REFUSE,    // nom inconnu ou mot de passe faux (indiscernables)
	COMPTES_SANS_DROIT, // mot de passe juste, mais pas de droit sur ce point de montage
	COMPTES_DESACTIVE, // mot de passe juste, compte désactivé (SESSIONS 0)
};

// Vérifie un rover. Fait toujours exactement un calcul d'empreinte quand la table a au moins un
// compte (empreinte factice pour un nom inconnu) : la durée ne dit pas si le nom existe. Le
// compte trouvé (accepté, sans droit, désactivé) est rendu dans `*compte`, sinon nullptr.
[[nodiscard]] enum comptes_verdict comptes_verifier(const struct table_comptes *t, const char *nom, const char *mdp,
						    size_t longueur, const char *montage, const struct compte **compte);

#endif
