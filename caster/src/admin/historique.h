// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Historique des connexions en CSV (objectif 8 de docs/conception.md ; contrat :
// docs/extensions/historique-gelf.md § 1). Une ligne par session finie (rover servi, source
// acceptée). Ici : forme des champs et des lignes (fonctions pures), nom du fichier du jour,
// effacement des fichiers trop vieux, écriture. Le branchement au service est dans
// src/ntrip/historique.c.

#ifndef CASTER_ADMIN_HISTORIQUE_H
#define CASTER_ADMIN_HISTORIQUE_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "commun/erreur.h"

enum {
	HISTORIQUE_LIGNE_MAX = 8192,     // octets d'une ligne (au-delà : ligne perdue, comptée)
	HISTORIQUE_CHAMP_MAX = 512,      // octets d'un texte après échappement (coupé au-delà)
	HISTORIQUE_HEURE_TAILLE = 30,    // « AAAA-MM-JJTHH:MM:SS.mmm+HH:MM » et l'octet nul
	HISTORIQUE_JOUR_TAILLE = 11,     // « AAAA-MM-JJ » et l'octet nul
	HISTORIQUE_CHEMIN_MAX = 4096,
	HISTORIQUE_RETENTION_MAX = 36500, // jours (cent ans)
	HISTORIQUE_GARDE_JOURS = 2,      // effacement refusé sans fichier daté d'aujourd'hui − 2 ou après
	HISTORIQUE_PLAFOND_MAX = 1048576, // Mio (1 Tio) pour history_max_mb
};

// Première ligne de chaque fichier (fin de ligne comprise).
extern const char HISTORIQUE_ENTETE[];

// Une session finie. Textes : nullptr ou "" donnent un champ vide.
struct historique_ligne {
	int64_t debut_ms;       // heure Unix (ms) du début de la session
	int64_t fin_ms;         // heure Unix (ms) de la fin
	int64_t duree_ms;       // horloge monotone (insensible aux changements d'heure)
	const char *role;       // « rover », « source » ou « relais »
	uint64_t connexion;     // numéro de la connexion, celui des journaux
	const char *montage;    // point de montage demandé (rover) ou alimenté (source)
	const char *base;       // base servie en dernier (rover)
	const char *utilisateur;
	const char *adresse;    // adresse IP, sans port
	uint64_t recus;         // octets reçus du client
	uint64_t envoyes;       // octets confiés à l'envoi vers le client
	const char *raison;     // reason_code (docs/contrats/evenements.md § 4.2, § 4.3)
};

// Un champ CSV (RFC 4180) : entre guillemets s'il contient « , », « " », « \r » ou « \n », ou
// s'il commence par « = », « + », « - », « @ », une tabulation ou « \r » (formule de tableur :
// alors précédé d'une apostrophe, dans les guillemets) ; « " » doublé. `n` octets de `texte`.
// Écrit dans `sortie` (`taille` octets, terminé par un octet nul) ; `*lg` : longueur écrite.
// Faux (sortie vide) si la place manque.
[[nodiscard]] bool historique_champ(const char *texte, size_t n, char *sortie, size_t taille, size_t *lg);

// Heure locale « AAAA-MM-JJTHH:MM:SS.mmm+HH:MM » (ISO 8601, décalage de l'heure locale).
void historique_heure(int64_t unix_ms, char heure[HISTORIQUE_HEURE_TAILLE]);

// Jour local « AAAA-MM-JJ » de l'instant `unix_s`, moins `moins_jours` jours (≥ 0).
void historique_jour(int64_t unix_s, int64_t moins_jours, char jour[HISTORIQUE_JOUR_TAILLE]);

// Ligne entière, fin de ligne comprise, sans octet nul. Les textes passent d'abord par
// journal_echapper (même texte qu'au journal), puis par historique_champ. Faux si `taille` ne
// suffit pas.
[[nodiscard]] bool historique_formater(const struct historique_ligne *l, char *sortie, size_t taille, size_t *n);

// Nom du fichier du jour `jour` : « nom.AAAA-MM-JJ.csv » si `chemin` finit par « .csv », sinon
// « chemin.AAAA-MM-JJ ». Faux si `taille` ne suffit pas.
[[nodiscard]] bool historique_nom_jour(const char *chemin, const char *jour, char *sortie, size_t taille);

// Efface, dans le dossier de `chemin`, les fichiers ordinaires nommés exactement comme
// historique_nom_jour les nomme (date de chiffres) et datés d'avant `limite` (« AAAA-MM-JJ »,
// gardée). Rien d'autre n'est touché (liens, dossiers, autres noms). Rend le nombre de fichiers
// effacés ; `*echecs` : effacements refusés.
[[nodiscard]] size_t historique_purger(const char *chemin, const char *limite, size_t *echecs);

// Effacement avec garde contre une horloge qui a sauté en avant : si aucun fichier daté (ordinaire)
// n'est daté d'aujourd'hui − HISTORIQUE_GARDE_JOURS ou après (jours locaux de `maintenant_s`),
// rien n'est effacé et `*horloge_douteuse` est mis à vrai ; sinon, historique_purger avec pour
// limite aujourd'hui − (`retention` − 2) jours, aujourd'hui au plus tard : aucune ligne ne dépasse
// `retention` jours, le fichier du jour n'est jamais effacé. `retention` ≤ 0 : rien. Rend le
// nombre d'effacés.
[[nodiscard]] size_t historique_effacer(const char *chemin, int64_t maintenant_s, int64_t retention, size_t *echecs,
					bool *horloge_douteuse);

// Plafond de taille : si la taille des fichiers datés (ordinaires), plus celle du fichier `chemin`
// lui-même s'il existe (fichier unique), dépasse `plafond` octets, efface les fichiers datés les
// plus vieux d'abord jusqu'à passer dessous. Jamais le fichier daté `courant` (« AAAA-MM-JJ », ou
// nul) ni le fichier unique, qui comptent pourtant. Indépendant de l'horloge. `plafond` ≤ 0 : rien.
// Rend le nombre d'effacés ; `*echecs` : effacements refusés (ou mémoire manquante).
[[nodiscard]] size_t historique_plafonner(const char *chemin, const char *courant, int64_t plafond, size_t *echecs);

// Ramène le fichier `fd` à `taille` octets (écriture incomplète retirée). Faux si refusé.
[[nodiscard]] bool historique_annuler(int fd, off_t taille);

// Fichier de l'historique : un par jour local (`retention` > 0), ou un seul (`retention` = 0).
struct historique {
	char *chemin;            // chemin de la clé, déjà résolu
	int64_t retention;       // âge maximal d'une ligne, en jours ; 0 : un seul fichier, jamais effacé
	int fd;                  // -1 : pas ouvert
	char jour[HISTORIQUE_JOUR_TAILLE]; // jour du fichier ouvert (retention > 0)
};

// Copie le chemin ; rien n'est ouvert. Faux si la mémoire manque.
[[nodiscard]] bool historique_init(struct historique *h, const char *chemin, int64_t retention);

// Écrit une ligne déjà formée (un seul write(2), en ajout) dans le fichier du jour `jour`
// (ouvert ou créé s'il le faut, en 0640, sans suivre de lien : O_NOFOLLOW ; l'en-tête écrit dans
// un fichier vide). Faux avec `err` si l'ouverture ou l'écriture échoue (le fichier est alors
// refermé et rouvert à la ligne suivante) ; une écriture incomplète est retirée (ftruncate à la
// taille d'avant), jamais une demi-ligne.
[[nodiscard]] bool historique_ecrire(struct historique *h, const char *ligne, size_t n, const char *jour,
				     struct erreur *err);

// Ferme le fichier ouvert (il sera rouvert à la ligne suivante).
void historique_clore(struct historique *h);

// Ferme et libère.
void historique_fermer(struct historique *h);

#endif
