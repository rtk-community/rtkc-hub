// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// caster-nats, partie sans réseau (docs/extensions/caster-nats.md) : configuration, contrôle
// d'un message reçu du caster et sujet NATS (docs/contrats/evenements.md § 8), file bornée,
// fichier des identifiants. Le programme lui-même (prise, connexion NATS) est
// src/nats/caster_nats.c.

#ifndef CASTER_NATS_RELAIS_H
#define CASTER_NATS_RELAIS_H

#include <stddef.h>
#include <stdint.h>

#include "commun/erreur.h"

enum {
	RELAIS_MESSAGE_MAX = 2048,     // EVT_TAILLE_MAX du caster
	RELAIS_SUJET_MAX = 64,         // « caster. » + nom (32) + « . » + type (16) et l'octet nul
	RELAIS_FILE_DEFAUT = 10000,
	RELAIS_FILE_MAX = 100000,      // au pire 100 000 × 2 Ko ≈ 205 Mo ; en pratique ≈ 0,6 Ko par événement
	RELAIS_IDENTIFIANTS_MAX = 1024, // octets du fichier des identifiants
};

struct relais_config {
	char *socket;           // prise des événements (le events_socket du caster)
	char *name;             // nom attendu (le events_name du caster)
	char *url;              // « tls://hôte:port » ; TLS seulement
	char *ca_file;          // autorités qui signent le certificat du serveur (obligatoire)
	char *credentials_file; // « utilisateur:mot de passe » (facultatif)
	char *cert_file;        // certificat client (facultatif, avec key_file)
	char *key_file;
	int64_t queue_max;      // messages gardés au plus quand NATS est injoignable
};

// Lit la configuration (sous-ensemble YAML de docs/contrats/yaml.md). Toute clé inconnue est
// une erreur (programme nouveau : pas de fichier ancien à ménager). En cas d'échec, `cfg` est
// vide et `err` dit pourquoi, sans recopier de valeur.
[[nodiscard]] bool relais_config_lire_texte(const char *texte, size_t n, struct relais_config *cfg,
					    struct erreur *err);
[[nodiscard]] bool relais_config_lire(const char *chemin, struct relais_config *cfg, struct erreur *err);
void relais_config_liberer(struct relais_config *cfg);

enum relais_verdict {
	RELAIS_OK,
	RELAIS_TROP_GROS,  // plus de RELAIS_MESSAGE_MAX octets
	RELAIS_ILLISIBLE,  // pas un objet JSON
	RELAIS_AUTRE_NOM,  // champ « caster » absent ou autre que le nom attendu
	RELAIS_TYPE,       // champ « type » absent ou hors de la liste du contrat
	RELAIS_NB_VERDICTS,
};

// Contrôle un message reçu et écrit son sujet « caster.<nom>.<type> » dans `sujet`. Le message
// lui-même n'est jamais changé (sa preuve porte sur ses octets).
[[nodiscard]] enum relais_verdict relais_sujet(const char *message, size_t n, const char *nom,
					       char sujet[RELAIS_SUJET_MAX]);

// File bornée de messages : pleine, le plus ancien est jeté (compté) pour faire place.
struct relais_element {
	char sujet[RELAIS_SUJET_MAX];
	size_t n;
	char octets[]; // n octets
};
struct relais_file {
	struct relais_element **cases;
	size_t capacite;
	size_t debut;
	size_t nb;
	uint64_t jetes; // anciens jetés pour faire place, ou mémoire épuisée
};
[[nodiscard]] bool relais_file_init(struct relais_file *f, size_t capacite);
void relais_file_liberer(struct relais_file *f);
// Ajoute une copie du message ; faux s'il n'a pas pu l'être (mémoire : compté dans jetes).
[[nodiscard]] bool relais_file_ajouter(struct relais_file *f, const char *sujet, const char *octets, size_t n);
// Le plus ancien, ou nullptr si la file est vide ; retiré par relais_file_retirer.
[[nodiscard]] const struct relais_element *relais_file_tete(const struct relais_file *f);
void relais_file_retirer(struct relais_file *f);
// Retire le plus ancien et le rend à l'appelant (à libérer par free), ou nullptr si vide.
[[nodiscard]] struct relais_element *relais_file_prendre(struct relais_file *f);
// Remet en tête un élément pris (publication ratée). File pleine entre-temps : il est jeté
// (compté dans jetes, libéré), car c'est alors le plus ancien.
void relais_file_remettre(struct relais_file *f, struct relais_element *e);

// Fichier des identifiants : une ligne « utilisateur:mot de passe » (fin de ligne facultative),
// fichier ordinaire à l'utilisateur effectif, sans droit pour le groupe ni les autres. Les deux
// textes sont à effacer et libérer par relais_identifiants_liberer.
[[nodiscard]] bool relais_identifiants_lire_texte(const char *texte, size_t n, char **utilisateur, char **mdp,
						  struct erreur *err);
[[nodiscard]] bool relais_identifiants_lire(const char *chemin, char **utilisateur, char **mdp, struct erreur *err);
void relais_identifiants_liberer(char *utilisateur, char *mdp);

[[nodiscard]] const char *relais_nom_verdict(enum relais_verdict v);

#endif
