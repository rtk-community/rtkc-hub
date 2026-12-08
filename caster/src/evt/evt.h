// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Événements du cœur (docs/contrats/evenements.md) : format JSON, empreintes HMAC des adresses
// et des comptes, preuve de chaque événement, fichier des clés. Fonctions pures, sauf la
// lecture et l'écriture du fichier des clés et la lecture des horloges (evt_heure, evt_jour).
// La prise vers caster-nats est dans evt/prise.h ; le branchement au service dans
// ntrip/evenements.c.

#ifndef CASTER_EVT_EVT_H
#define CASTER_EVT_EVT_H

#include <stddef.h>
#include <stdint.h>

#include <openssl/types.h>

#include "commun/erreur.h"
#include "net/adresse.h"

enum {
	EVT_TAILLE_MAX = 2048,    // octets d'un événement (contrat § 2)
	EVT_NOM_MAX = 32,         // events_name
	EVT_MONTAGE_MAX = 128,    // octets du point de montage (coupé au-delà, contrat § 3)
	EVT_HEX = 64,             // empreinte HMAC-SHA-256 en hexadécimal
	EVT_CLE_OCTETS = 32,
	EVT_FICHIER_CLES_MAX = 255, // octets du fichier des clés (moins de 256, contrat § 5.1)
	EVT_AGE_CLE_JOURS = 182,  // changement de clé (contrat § 5.4)
	EVT_HEURE_TAILLE = 25,    // « AAAA-MM-JJTHH:MM:SS.mmmZ » et l'octet nul
	EVT_GARDES_MAX = 8,       // fichiers_gardes : sourcetable, source.auth, host.auth, blocklist, rover_auth,
	                          // certificat_tls, wasm_regle, wasm_filtre
};

enum evt_type {
	EVT_SOURCE_UP,
	EVT_SOURCE_DOWN,
	EVT_ROVER_CONNECT,
	EVT_ROVER_DISCONNECT,
	EVT_ACCES_REFUS,
	EVT_ACCES_BAN,
	EVT_ACCES_UNBAN,
	EVT_CONFIG_REVISION,
	EVT_ALERTE,
	EVT_ROVERS_TOTAUX,
	EVT_ROVER_BASCULE,
	EVT_RELAIS_REFUS,
	EVT_ADMIN_ACTION, // API d'administration en Protobuf (docs/contrats/admin-protobuf.md § 7)
	EVT_WASM_REGLE,   // erreur du module de règle d'accès (modules-externes.md § 4)
	EVT_WASM_FILTRE,  // erreur d'un module de filtre RTCM
	EVT_NB_TYPES,
};

enum evt_module {
	EVT_MOD_NTRIP,
	EVT_MOD_ACCES,
	EVT_MOD_CONFIG,
	EVT_MOD_EVT,
	EVT_MOD_API,
	EVT_MOD_WASM,
};

// Valeur d'un entier absent.
enum { EVT_ABSENT = -1 };

// Un événement à écrire. Préparer par evt_preparer (tout absent), puis remplir les champs du
// type. Les textes sont copiés à l'écriture ; `adresse` et `compte` sont des empreintes déjà
// calculées (evt_empreinte), jamais une adresse ou un nom en clair.
struct evt {
	enum evt_type type;
	enum evt_module module;
	const char *raison; // reason_code, dans la liste fermée du type (contrat § 4)
	int64_t connexion;
	const char *role;
	const char *montage;
	const char *protocole;
	int chunked; // -1 absent, 0, 1
	const char *adresse;
	const char *compte;
	int64_t duree_ms;
	int64_t octets_recus;
	int64_t octets_envoyes;
	int64_t rovers_coupes;
	int64_t duree_s;
	int64_t echecs;
	const char *fin; // heure UTC, forme de evt_heure
	int64_t revision;
	int64_t jetes;
	const char *fichiers_gardes[EVT_GARDES_MAX];
	size_t nb_fichiers_gardes; // 0 : champ absent
	int64_t montages_ajoutes;
	int64_t montages_retires;
	const char *periode;    // rovers.totaux : début de la période, forme de evt_heure
	int64_t resolution;     // rovers.totaux : 2 (case de 0,01°) ou 1 (0,1°)
	const char *lat;        // rovers.totaux : coin sud-ouest de la case, texte décimal
	const char *lon;
	int64_t nombre;
	int64_t statut;         // relais.refus : statut HTTP rendu par l'amont
	const char *crochet;    // alerte wasm_* : crochet du module (regle_acces, filtre_rtcm)
	const char *cause;      // alerte wasm_* : raison de l'erreur (liste de wasm.regle, wasm.filtre)
	int64_t revision_hub;   // config.revision : révision donnée par le hub, en vigueur
};

void evt_preparer(struct evt *e, enum evt_type type, enum evt_module module, const char *raison);

// Clés d'empreinte (contrat § 5.1). À effacer par evt_cles_effacer.
struct evt_cles {
	char date[9]; // « AAAAMMJJ »
	unsigned char pseudonymes[EVT_CLE_OCTETS];
	unsigned char preuve[EVT_CLE_OCTETS];
};

void evt_cles_effacer(struct evt_cles *c);

// Lit le texte d'un fichier des clés : « caster-evt-1 AAAAMMJJ <64 hex> <64 hex>\n », rien
// d'autre. En cas d'échec, `c` est effacé et `err` dit pourquoi, sans recopier le contenu.
[[nodiscard]] bool evt_cles_lire_texte(const char *texte, size_t n, struct evt_cles *c, struct erreur *err);

// Lit le fichier des clés : fichier ordinaire, à l'utilisateur effectif, aucun droit pour le
// groupe ni les autres, moins de 256 octets. `absent` (facultatif) est mis à vrai si le fichier
// n'existe pas (rien d'autre n'est alors une erreur).
[[nodiscard]] bool evt_cles_lire(const char *chemin, struct evt_cles *c, bool *absent, struct erreur *err);

// Tire deux clés nouvelles datées `date` (« AAAAMMJJ ») et les écrit d'un coup dans `chemin`
// (fichier temporaire 0600, fsync, rename, fsync du dossier). `c` reçoit les clés. Le fichier
// une fois en place, un fsync du dossier raté ne fait pas échouer (le fichier est là, les clés
// en mémoire sont les siennes) : vrai, avec `err` rempli, que l'appelant dit au journal.
[[nodiscard]] bool evt_cles_creer(const char *chemin, const char *date, struct evt_cles *c, struct erreur *err);

// Jours depuis le 1970-01-01 d'une date « AAAAMMJJ » valide ; faux sinon.
[[nodiscard]] bool evt_jours(const char *date, int64_t *jours);

// Date « AAAAMMJJ » d'un nombre de jours depuis le 1970-01-01 (0 à 2 932 896 : an 9999).
void evt_date(int64_t jours, char date[9]);

// Faut-il changer la clé datée `date` le jour `aujourdhui` (jours depuis 1970) ? Vrai à
// EVT_AGE_CLE_JOURS jours ou plus ; jamais pour une date dans le futur ou illisible.
[[nodiscard]] bool evt_cle_a_changer(const char *date, int64_t aujourdhui);

// Empreinte d'une valeur (contrat § 5.2) : HMAC-SHA-256(clé des pseudonymes,
// étiquette || 0x00 || valeur), 64 chiffres hexadécimaux minuscules et l'octet nul.
void evt_empreinte(const struct evt_cles *c, const char *etiquette, const void *valeur, size_t n,
		   char hex[EVT_HEX + 1]);

// Même calcul, répété avec la même clé : HMAC préparé une fois (algorithme cherché et clé posée
// une seule fois ; chaque empreinte copie ce contexte). À refaire après un changement de clé.
struct evt_hmac {
	EVP_MAC *mac;
	EVP_MAC_CTX *ctx; // posé avec la clé des pseudonymes
};
[[nodiscard]] bool evt_hmac_preparer(struct evt_hmac *h, const struct evt_cles *c);
void evt_hmac_liberer(struct evt_hmac *h);
void evt_empreinte_preparee(const struct evt_hmac *h, const char *etiquette, const void *valeur, size_t n,
			    char hex[EVT_HEX + 1]);

// Texte d'une adresse pour son empreinte : IPv4 pointée, IPv6 forme courte (RFC 5952), IPv4 vue
// en IPv6 écrite en IPv4 ; sans port.
void evt_adresse_texte(const struct adresse *a, char *sortie, size_t n);

// Vrai si `nom` convient à events_name : 1 à 32 caractères a-z, 0-9, « _ », « - ».
[[nodiscard]] bool evt_nom_valide(const char *nom);

// Contexte d'écriture : nom du caster, instance, compteur et clés.
struct evt_contexte {
	char caster[EVT_NOM_MAX + 1];
	char instance[17];
	uint64_t seq; // dernier numéro donné
	struct evt_cles cles;
};

// Écrit l'événement dans `sortie` (`taille` octets, sans octet nul final), champs dans l'ordre
// du contrat (§ 3), avec `heure` (forme de evt_heure). Le numéro `seq` est pris à chaque appel,
// même en cas d'échec (un trou dans seq montre l'événement manquant). Faux si un texte n'est
// pas admis (type, raison hors liste, nom), ou si l'événement dépasse `taille`.
[[nodiscard]] bool evt_ecrire(struct evt_contexte *x, const struct evt *e, const char *heure, char *sortie,
			      size_t taille, size_t *n);

// Nom du type (« rover.connect »…), du module (« ntrip »…).
[[nodiscard]] const char *evt_nom_type(enum evt_type t);
[[nodiscard]] const char *evt_nom_module(enum evt_module m);

// Raison admise pour ce type ? (liste fermée du contrat § 4)
[[nodiscard]] bool evt_raison_admise(enum evt_type t, const char *raison);

// Heure UTC de l'horloge temps réel, décalée de `decalage_ms` (≥ 0), forme
// « AAAA-MM-JJTHH:MM:SS.mmmZ ».
void evt_heure(int64_t decalage_ms, char heure[EVT_HEURE_TAILLE]);

// Jour UTC courant, en jours depuis 1970.
[[nodiscard]] int64_t evt_jour(void);

#endif
