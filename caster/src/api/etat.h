// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// État de l'API d'administration en Protobuf (docs/contrats/admin-protobuf.md) : quarantaines et
// arrêts d'urgence (listes de points de montage, bornées), révision donnée par le hub, leur
// fichier d'état (écrit d'un coup, relu au démarrage), et le journal des révisions de
// configuration (en mémoire, borné). Fonctions pures, sauf la lecture et l'écriture du fichier
// d'état.

#ifndef CASTER_API_ETAT_H
#define CASTER_API_ETAT_H

#include <stddef.h>
#include <stdint.h>

#include "commun/erreur.h"
#include "evt/evt.h"

enum {
	API_MONTAGE_MAX = 100,   // octets d'un nom de point de montage (règle du hub, comme le joker)
	API_NOMS_MAX = 1024,     // noms par liste (quarantaines, arrêts d'urgence)
	API_JOURNAL_MAX = 64,    // révisions gardées dans le journal (les plus récentes)
	// Fichiers gardés d'un rechargement partiel : sourcetable, source.auth, host.auth, blocklist,
	// rover_auth, certificat_tls, wasm_regle, wasm_filtre ; autant que les événements, pour que le
	// journal n'en coupe aucun.
	API_GARDES_MAX = (int)EVT_GARDES_MAX,
	// Révision refusée : les fichiers gardés possibles, plus caster.yaml.
	API_REFUSES_MAX = API_GARDES_MAX + 1,
	// Fichier d'état : en-tête, lignes de la révision du hub (« revision_hub » + espace + 20
	// chiffres au plus + fin de ligne : 34 octets ; « modifie_localement » + fin de ligne : 19),
	// puis au plus API_NOMS_MAX lignes par liste (« quarantaine » + espace + nom + fin de ligne).
	API_FICHIER_MAX = 32 + 56 + 2 * API_NOMS_MAX * (12 + API_MONTAGE_MAX + 1),
};

enum api_liste {
	API_QUARANTAINE,
	API_ARRET,
	API_LISTES,
};

// Une liste de noms, rangée (ordre des octets), sans doublon. Chaque nom : 1 à API_MONTAGE_MAX
// octets admis par api_nom_valide.
struct api_noms {
	char **noms;
	size_t nb;
};

struct api_etat {
	struct api_noms listes[API_LISTES];
	// Révision donnée par le hub (appliquer_revision avec revision_hub), 0 : aucune. Avec elle,
	// `modifie_localement` : un rechargement est venu d'ailleurs que du hub depuis (toujours faux
	// sans révision du hub).
	uint64_t revision_hub;
	bool modifie_localement;
};

// Fichiers en défaut d'une révision du hub refusée ou non adoptée : noms des fichiers gardés, plus
// « caster.yaml » (textes constants, chacun une fois).
struct api_refus {
	const char *noms[API_REFUSES_MAX];
	size_t nb;
};
// Ajoute `nom` (s'il n'y est pas déjà, et s'il reste de la place).
void api_refus_noter(struct api_refus *r, const char *nom);

// Nom admis : 1 à API_MONTAGE_MAX octets, chacun de 0x21 à 0x7E, sauf « / », « ? » et « ; »
// (séparateurs d'une adresse et de la sourcetable). Jamais d'espace ni de fin de ligne : une
// ligne du fichier d'état ne peut pas en porter deux.
[[nodiscard]] bool api_nom_valide(const char *nom, size_t n);

[[nodiscard]] bool api_etat_contient(const struct api_etat *e, enum api_liste l, const char *nom);

enum api_changement {
	API_CHANGE,  // fait
	API_DEJA,    // déjà dans l'état demandé : rien fait
	API_PLEIN,   // API_NOMS_MAX atteint : rien fait
	API_MEMOIRE, // mémoire épuisée : rien fait
	API_NOM,     // nom refusé par api_nom_valide : rien fait
};

// Ajoute (`present` vrai) ou retire `nom` de la liste `l`.
[[nodiscard]] enum api_changement api_etat_changer(struct api_etat *e, enum api_liste l, const char *nom, bool present);

// Copie profonde (pour préparer un changement sans toucher l'état servi). Faux si la mémoire
// manque (`dst` est alors vide).
[[nodiscard]] bool api_etat_copier(const struct api_etat *src, struct api_etat *dst);
void api_etat_liberer(struct api_etat *e);

// Texte du fichier d'état :
//   caster-api-etat-1\n
//   revision_hub N\n       (seulement avec une révision du hub : décimal, 1 à 2⁶⁴ − 1, sans zéro
//                           de tête ni signe)
//   modifie_localement\n   (seulement après la ligne revision_hub, si le drapeau est levé)
//   quarantaine NOM\n      (autant que de quarantaines, rangées)
//   arret NOM\n            (autant que d'arrêts d'urgence, rangés)
// Sans révision du hub, le texte est celui d'avant, octet pour octet.
// Lecture stricte : en-tête exact, fins de ligne « \n » (la dernière comprise), aucune ligne vide,
// aucun autre mot, lignes de la révision à leur place seulement, aucun doublon, bornes
// respectées. Sinon faux, `e` vide, `err` dit pourquoi (numéro de ligne, sans recopier le
// contenu).
[[nodiscard]] bool api_etat_lire_texte(const char *t, size_t n, struct api_etat *e, struct erreur *err);
// Texte alloué (à libérer par free), `*n` octets. Faux si la mémoire manque.
[[nodiscard]] bool api_etat_ecrire_texte(const struct api_etat *e, char **t, size_t *n);

// Lit le fichier d'état. Absent : état vide, vrai (`*absent` mis à vrai), si son dossier existe
// (sinon faux : chemin faux ou disque non monté). Présent, il doit être un
// fichier ordinaire à l'utilisateur effectif, sans droit pour le groupe ni les autres, de moins
// de API_FICHIER_MAX octets, et lisible par api_etat_lire_texte ; faux sinon (`err`).
[[nodiscard]] bool api_etat_lire(const char *chemin, struct api_etat *e, bool *absent, struct erreur *err);
// Écrit le fichier d'un coup : fichier temporaire « chemin.tmp » créé 0600 (O_EXCL), fsync,
// rename, fsync du dossier. Faux si le fichier n'a pas été remplacé (l'ancien reste) ; vrai avec
// `err` rempli si seul le fsync du dossier a échoué (à dire au journal).
[[nodiscard]] bool api_etat_ecrire(const char *chemin, const struct api_etat *e, struct erreur *err);

// Journal des révisions de configuration : les API_JOURNAL_MAX derniers rechargements, en
// mémoire. Aucun secret : ni mot de passe, ni empreinte, ni contenu de fichier.
enum api_origine {
	API_ORIGINE_SIGNAL,   // SIGHUP
	API_ORIGINE_API,      // API Protobuf : appliquer_revision
	API_ORIGINE_API_JSON, // API JSON : POST /adm/api/v1/reload (admin-api.md § 2.4)
};
enum api_resultat {
	API_RESULTAT_COMPLET,
	API_RESULTAT_PARTIEL,
	API_RESULTAT_REFUSE,
};
struct api_revision {
	uint64_t revision;
	int64_t heure_ms; // UTC, ms depuis 1970
	enum api_origine origine;
	enum api_resultat resultat;
	uint32_t ajoutes;
	uint32_t retires;
	const char *gardes[API_GARDES_MAX]; // textes constants (noms de fichiers du contrat)
	size_t nb_gardes;
	uint64_t revision_hub; // révision du hub en vigueur après ce rechargement (0 : aucune)
};
struct api_journal {
	struct api_revision entrees[API_JOURNAL_MAX];
	size_t debut; // plus ancienne
	size_t nb;
};
// Ajoute une entrée (la plus ancienne est oubliée au-delà de API_JOURNAL_MAX).
void api_journal_noter(struct api_journal *j, const struct api_revision *r);
// k-ième entrée, de la plus ancienne (0) à la plus récente (nb - 1) ; nullptr au-delà.
[[nodiscard]] const struct api_revision *api_journal_entree(const struct api_journal *j, size_t k);

#endif
