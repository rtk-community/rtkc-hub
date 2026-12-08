// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture de `source.auth` et `host.auth` (docs/contrats/auth.md) : une entrée par ligne,
// « CLÉ:utilisateur:mot_de_passe ». Pour source.auth la clé est un point de montage (ou « * »),
// pour host.auth un hôte amont. Le mot de passe est en clair ou sous forme d'empreinte crypt(3)
// SHA-256/SHA-512 (« $5$ », « $6$ »). Les mots de passe sont effacés de la mémoire à la
// libération et n'apparaissent jamais dans un message.

#ifndef CASTER_ACCES_AUTH_H
#define CASTER_ACCES_AUTH_H

#include <stddef.h>

#include "acces/shacrypt.h"
#include "commun/erreur.h"
#include "commun/fichier.h"

enum {
	AUTH_TAILLE_MAX = 4 * 1024 * 1024, // octets du fichier
	AUTH_LIGNE_MAX = 8192,             // octets d'une ligne, fin de ligne non comprise
	AUTH_ENTREES_MAX = 100000,
};

enum auth_forme {
	AUTH_CLAIR,     // mot de passe écrit en clair
	AUTH_EMPREINTE, // empreinte crypt(3) $5$ ou $6$
};

struct auth_entree {
	char *cle;            // point de montage, « * » ou hôte
	char *utilisateur;
	char *mot_de_passe;   // secret : clair, ou texte de l'empreinte
	size_t longueur_mdp;
	enum auth_forme forme;
	struct shacrypt empreinte; // si forme == AUTH_EMPREINTE
	unsigned long numero;      // ligne dans le fichier
};

struct table_auth {
	struct auth_entree *entrees; // dans l'ordre du fichier
	size_t nb;
	struct avertissements avertissements;
	size_t factice; // rang de l'entrée de la forme la plus répandue (calcul factice), si nb > 0
};

// Lit un fichier d'identifiants en mémoire. Échec : `t` est vide, `err` dit pourquoi (ligne et
// nature de la faute, jamais le contenu).
[[nodiscard]] bool auth_lire_texte(const char *texte, size_t taille, struct table_auth *t, struct erreur *err);

// Idem depuis un fichier (au plus AUTH_TAILLE_MAX octets).
[[nodiscard]] bool auth_lire_fichier(const char *chemin, struct table_auth *t, struct erreur *err);

// Libère tout et efface les mots de passe. Accepte une table vide.
void auth_liberer(struct table_auth *t);

// Première entrée de clé `cle` (casse comprise), ou nullptr : en cas de doublon, la première ligne
// compte (comportement observé de l'actuel).
[[nodiscard]] const struct auth_entree *auth_chercher(const struct table_auth *t, const char *cle);

// Vrai si `mdp` (`longueur` octets) est le mot de passe de l'entrée (temps constant pour un
// clair de même longueur ; calcul crypt pour une empreinte).
[[nodiscard]] bool auth_mot_de_passe_correct(const struct auth_entree *e, const char *mdp, size_t longueur);

// Compte nommé par sa clé (le compte d'administration : clé `admin_user` de source.auth) : vrai
// si l'entrée de clé `cle` existe, que `utilisateur` est le sien et `mdp` son mot de passe. Même
// coût que la clé existe ou non : toute la table est parcourue, et sans entrée de cette clé le
// mot de passe est vérifié quand même contre une entrée de la forme la plus répandue du fichier
// (même algorithme et mêmes tours ; résultat ignoré). Table vide : faux, sans calcul.
[[nodiscard]] bool auth_compte_correct(const struct table_auth *t, const char *cle, const char *utilisateur,
				       const char *mdp, size_t longueur);

// Même règle, sans nom d'utilisateur : `Authorization: Bearer <mot de passe du compte>` de l'API
// d'administration (admin-api.md § 1, extension de ce caster). Même coût que la clé existe ou non.
[[nodiscard]] bool auth_compte_jeton_correct(const struct table_auth *t, const char *cle, const char *mdp,
					     size_t longueur);
// Règle observée de l'actuel pour une source (docs/contrats/auth.md) : l'entrée du point de
// montage, si elle existe, décide seule (utilisateur et mot de passe ; utilisateur non vérifié en
// NTRIP 1, `utilisateur` nul) ; sinon l'entrée « * », mot de passe seul.
[[nodiscard]] bool auth_source_autorisee(const struct table_auth *t, const char *mountpoint,
					 const char *utilisateur, const char *mdp, size_t longueur);

#endif
