// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Relais amont (docs/extensions/relais-amont.md) : ce caster, client NTRIP 1 ou 2 d'un autre
// caster, tire un point de montage et le sert sous un nom local. Ici les fonctions pures, sans
// réseau ni allocation cachée (essais unitaires, fuzzing) : identifiants lus d'un fichier à part,
// requête, phrase GGA envoyée à l'amont, attente avant un nouvel essai, lecture de la réponse.
// Le branchement au service (connexion sortante non bloquante) est dans ntrip/amont.c.

#ifndef CASTER_AMONT_AMONT_H
#define CASTER_AMONT_AMONT_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "commun/erreur.h"

enum {
	AMONT_IDENTIFIANTS_MAX = 1024, // octets du fichier d'identifiants
	AMONT_REQUETE_MAX = 2048,
	AMONT_GGA_MAX = 128,           // phrase GGA, fin de ligne comprise
	AMONT_JETON_TEXTE = 33,        // jeton du caster (32 chiffres hexadécimaux) et l'octet nul
	AMONT_LIGNE_MAX = 1024,        // ligne de la réponse (statut ou en-tête)
	AMONT_LIGNES_MAX = 100,        // en-têtes de la réponse
	AMONT_ENTETES_MAX = 16384,     // octets de la réponse avant le flux
	AMONT_NOM_ICY_MAX = 64,        // après « ICY 200 OK » : au-delà, sans « : », c'est le flux
};

// En-tête que ce caster ajoute à chaque requête vers un amont : le jeton tiré au hasard au
// démarrage. Une requête reçue qui le porte vient de ce caster lui-même (boucle) : refusée.
#define AMONT_ENTETE_JETON "X-Caster-Relais"

// Identifiants d'un relais : « utilisateur:mot de passe » sur une ligne. Secrets : effacés à la
// libération, jamais écrits dans un journal ni un message d'erreur.
struct amont_identifiants {
	char *utilisateur;
	char *mdp;
};

// Lit le texte d'un fichier d'identifiants : une seule ligne « utilisateur:mot de passe » (fin de
// ligne finale facultative ; le mot de passe peut contenir « : », pas l'utilisateur ; aucun
// caractère de contrôle). Les messages d'erreur ne citent jamais le texte.
[[nodiscard]] bool amont_identifiants_lire_texte(const char *texte, size_t n, struct amont_identifiants *id,
						 struct erreur *err);

// Lit le fichier : fichier ordinaire, à l'utilisateur du caster, droits 0600 ou 0400 (aucun accès
// du groupe ni des autres), AMONT_IDENTIFIANTS_MAX octets au plus, lien symbolique refusé.
[[nodiscard]] bool amont_identifiants_lire(const char *chemin, struct amont_identifiants *id, struct erreur *err);

// Efface et libère ; accepte des identifiants vides.
void amont_identifiants_liberer(struct amont_identifiants *id);

// Mêmes identifiants (vides compris) ?
[[nodiscard]] bool amont_identifiants_egaux(const struct amont_identifiants *a, const struct amont_identifiants *b);

struct amont_demande {
	const char *hote;     // nom ou adresse (IPv6 mise entre crochets dans Host)
	uint16_t port;
	const char *montage;  // point de montage amont, sans « / »
	int version;          // 1 : NTRIP 1 (HTTP/1.0) ; 2 : NTRIP 2 (HTTP/1.1, Ntrip-Version)
	const struct amont_identifiants *id; // nullptr ou vides : sans Authorization
	const char *jeton;    // jeton du caster (AMONT_ENTETE_JETON), ou nullptr
};

// Requête complète. Hôte : lettres, chiffres, « . - _ : » ; point de montage : lettres,
// chiffres, « _ - . » (règle de caster.yaml) ; utilisateur et mot de passe sans caractère de
// contrôle. Rend la longueur, 0 si un champ est refusé ou si la place manque (la sortie est alors
// effacée : elle peut porter un secret).
[[nodiscard]] size_t amont_requete(const struct amont_demande *d, char *sortie, size_t n);

// Phrase « $GPGGA,… » à l'heure `t` (UTC), position en degrés (latitude −90 à 90, longitude
// −180 à 180), altitude en mètres, somme de contrôle et « \r\n ». Rend la longueur, 0 si une
// valeur est hors bornes ou si la place manque.
[[nodiscard]] size_t amont_gga(double lat, double lon, double alt, time_t t, char *sortie, size_t n);

// Attente avant l'essai suivant, en secondes, après `echecs` échecs de suite (1 au premier
// échec) : min, puis doublée, au plus max (min ≥ 1, max ≥ min).
[[nodiscard]] int64_t amont_attente_s(unsigned int echecs, int64_t min_s, int64_t max_s);

// Lecture de la réponse de l'amont, octet par octet, bornée.
enum amont_lecture {
	AMONT_ATTENTE,   // il faut d'autres octets
	AMONT_FLUX,      // 200 (ou ICY 200) et en-têtes lus : ce qui suit est le flux
	AMONT_REFUS,     // statut autre que 200 (code dans `code`)
	AMONT_TABLE,     // l'amont a rendu sa sourcetable : point de montage inconnu de lui
	AMONT_ILLISIBLE, // statut ou en-têtes illisibles, ou trop longs
};

struct amont_reponse {
	char ligne[AMONT_LIGNE_MAX];
	size_t n;             // octets de la ligne en cours
	int etape;            // 0 : statut ; 1 : en-têtes HTTP ; 2 : juste après « ICY 200 » ; 3 : en-têtes ICY
	int code;             // statut lu (0 tant qu'il ne l'est pas)
	bool icy;             // réponse NTRIP 1 (« ICY 200 OK »)
	bool chunked;         // Transfer-Encoding: chunked (HTTP seulement)
	bool table;           // Content-Type: gnss/sourcetable
	size_t lignes;
	size_t total;         // octets lus avant le flux
	size_t prefixe;       // après AMONT_FLUX : octets de `ligne` qui sont le début du flux (ICY
	                      // sans en-têtes : lus avant de savoir que ce n'était pas un en-tête)
};

void amont_reponse_init(struct amont_reponse *r);

// Avance sur `octets` ; `*pris` : octets consommés (au plus `n` ; tous tant qu'il rend
// AMONT_ATTENTE). Après AMONT_FLUX, le flux commence par les `prefixe` premiers octets de
// `ligne`, puis les octets non pris.
[[nodiscard]] enum amont_lecture amont_reponse_avancer(struct amont_reponse *r, const unsigned char *octets,
						       size_t n, size_t *pris);

#endif
