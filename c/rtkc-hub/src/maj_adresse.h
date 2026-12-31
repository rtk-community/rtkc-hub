/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Analyse d'une adresse de source de mises à jour (propre au hub C ; étape 1 de
 * docs/conception/adresses-liaison-et-mises-a-jour.md). Fonction seule : aucune connexion n'est
 * ouverte, aucun nom n'est résolu. Employée aussi pour l'adresse du code source (HUB_SOURCE_URL,
 * config.c).
 *
 * Forme acceptée, et aucune autre :
 *
 *     https://<hôte>[:<port>][/<chemin>]
 *
 *   - schéma « https » seulement (casse indifférente), jamais « http » ;
 *   - ni identifiant ni mot de passe (« @ »), ni paramètres (« ? »), ni fragment (« # ») ;
 *   - octets imprimables ASCII seulement : ni espace, ni caractère de contrôle, ni octet ≥ 0x80
 *     (un nom international s'écrit sous sa forme « xn-- »), ni « \ », ni « % » ;
 *   - hôte : nom DNS complet (au moins deux étiquettes de 1 à 63 lettres, chiffres ou tirets, pas
 *     de tiret au bord, 253 octets au plus, dernière étiquette commençant par une lettre), ou
 *     adresse IPv4
 *     décimale à quatre nombres, ou adresse IPv6 entre crochets (sans zone) ;
 *   - port : 1 à 65535, en chiffres, sans zéro de tête ;
 *   - chemin : segments de lettres, chiffres, « - », « . », « _ », « ~ » ; ni segment vide, ni
 *     « . », ni « .. ».
 *
 * Adresses refusées quelle que soit l'option : « localhost » et ses sous-noms, 0.0.0.0/8,
 * 169.254.0.0/16, 224.0.0.0/3 (multidiffusion, réservé, diffusion), « :: », fe80::/10, ff00::/8,
 * et les formes IPv6 qui cachent une IPv4 (::a.b.c.d, ::ffff:a.b.c.d, 64:ff9b::/96).
 * Refusées par défaut, admises avec une option :
 *   - boucle locale (127.0.0.0/8, ::1) : MH_MAJ_ADR_BOUCLE_LOCALE, pour les essais seulement ;
 *   - adresses privées (10/8, 172.16/12, 192.168/16, 100.64/10, fc00::/7) :
 *     MH_MAJ_ADR_RESEAU_PRIVE, pour un miroir ou un serveur interne.
 * Un NOM qui désigne une adresse privée ne se voit pas ici : ce contrôle se fait à la connexion
 * (étape 4 de la note).
 *
 * Forme unique rendue : schéma et hôte en minuscules, port 443 omis, IPv6 en écriture courte
 * (RFC 5952), chemin terminé par « / ». Analyser la forme unique rend la même forme unique.
 */
#ifndef MH_MAJ_ADRESSE_H
#define MH_MAJ_ADRESSE_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

/* Longueur maximale de l'adresse donnée et de sa forme unique, en octets. */
#define MH_MAJ_ADR_MAX 1024

/* Options (à combiner par « | »). */
#define MH_MAJ_ADR_BOUCLE_LOCALE 1u /* admet 127.0.0.0/8 et ::1 (essais sur 127.0.0.1) */
#define MH_MAJ_ADR_RESEAU_PRIVE 2u  /* admet les adresses privées (miroir, serveur interne) */

enum mh_maj_adr_code {
	MH_MAJ_ADR_OK = 0,
	MH_MAJ_ADR_VIDE,	 /* adresse vide : la fonction est éteinte, ce n'est pas une faute */
	MH_MAJ_ADR_LONGUEUR,	 /* l'adresse, ou sa forme unique, dépasse MH_MAJ_ADR_MAX octets */
	MH_MAJ_ADR_CARACTERE,	 /* espace, contrôle, octet ≥ 0x80, « \ » ou « % » */
	MH_MAJ_ADR_SCHEMA,	 /* autre chose que https:// */
	MH_MAJ_ADR_IDENTIFIANT,	 /* « @ » : identifiant ou mot de passe dans l'adresse */
	MH_MAJ_ADR_PARAMETRES,	 /* « ? » */
	MH_MAJ_ADR_FRAGMENT,	 /* « # » */
	MH_MAJ_ADR_HOTE,	 /* hôte absent ou mal formé */
	MH_MAJ_ADR_PORT,	 /* port vide, nul, trop grand, ou avec un zéro de tête */
	MH_MAJ_ADR_CHEMIN,	 /* segment vide, « . », « .. » ou caractère non admis */
	MH_MAJ_ADR_HOTE_INTERDIT, /* adresse jamais admise (non routable, multidiffusion, IPv4 cachée…) */
	MH_MAJ_ADR_BOUCLE,	 /* boucle locale sans MH_MAJ_ADR_BOUCLE_LOCALE */
	MH_MAJ_ADR_PRIVE,	 /* adresse privée sans MH_MAJ_ADR_RESEAU_PRIVE */
	MH_MAJ_ADR_NB_CODES
};

enum mh_maj_adr_genre { MH_MAJ_ADR_NOM = 1, MH_MAJ_ADR_IPV4, MH_MAJ_ADR_IPV6 };

struct mh_maj_adresse {
	enum mh_maj_adr_genre genre;
	uint16_t port;		       /* 443 si l'adresse n'en donne pas */
	char hote[256];		       /* minuscules ; IPv6 SANS crochets (pour la connexion, les journaux) */
	char chemin[MH_MAJ_ADR_MAX];   /* commence et finit par « / » */
	char norme[MH_MAJ_ADR_MAX + 8]; /* forme unique complète */
};

/* Analyse les `n` octets de `s` (pas forcément terminés par un zéro). MH_MAJ_ADR_OK : *out est
 * rempli. Tout autre code : *out est remis à zéro, rien n'est à moitié rempli. Ne lit jamais
 * au-delà de `n`, n'alloue rien, n'écrit nulle part ailleurs que dans *out. */
NODISCARD enum mh_maj_adr_code mh_maj_adresse_analyser(const char *s, size_t n, unsigned options,
						       struct mh_maj_adresse *out);

/* Phrase courte en français pour l'aperçu du back-office. Ne reprend jamais l'adresse refusée
 * (elle pourrait contenir un mot de passe). Jamais nullptr. */
const char *mh_maj_adresse_raison(enum mh_maj_adr_code code);

#endif
