/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ce qui part chez le fournisseur d'IA (« Demander à l'assistant », POST /api/v1/ai/ask), PROPRE AU
 * HUB C (correctif RGPD par défaut : docs/hub-c/assistant-ia.md).
 *
 * Le hub Rust joignait au résumé de situation la fiche complète de la base visée : adresse IP et
 * port de la source (remote_host, remote_port), adresse du VPN, propriétaire, position précise
 * (lat/lon, coordonnées ECEF de référence, du réseau et du RTK), ligne de table des sources ; et les
 * textes libres (alertes, rapports d'erreur, avis) pouvaient contenir une adresse IP ou un courriel.
 * Avant tout envoi, le contexte est protégé ici, partout dans l'arbre JSON :
 *
 *   - champs vidés (mis à null, la clé reste : le modèle voit que l'information est retirée) :
 *     MH_AI_CHAMPS_RETIRES (adresses, propriétaire, identifiants matériels, coordonnées précises) ;
 *   - « lat » et « lon » réels : arrondis à 0,1° (environ 10 km), comme la position d'un rover en
 *     fin de session ;
 *   - alertes de sécurité, d'appairage et d'alignement sur le réseau (mh_ai_alerte_ecartee) :
 *     retirées de la liste, leur texte désigne des comptes, des adresses ou des personnes ;
 *   - dans toute chaîne (clés comprises) : adresse IPv4 → « [adresse IP] », adresse IPv6 (ou
 *     adresse matérielle) → « [adresse IP] », abrégées comprises (mh_ip_tronquee), courriel →
 *     « [courriel] ».
 *
 * La question de l'opérateur passe par mh_ai_texte_proteger avant l'envoi (la question gardée au
 * journal ai_requests du hub reste celle qui a été tapée).
 */
#ifndef MH_AI_CONTEXTE_H
#define MH_AI_CONTEXTE_H

#include <stddef.h>

#include <jansson.h>

#include "compat.h"

/* Ce qui a été retiré ou arrondi (compté, pour l'aperçu). */
typedef struct {
	unsigned champs_vides, positions_arrondies, adresses_ip, courriels;
} mh_ai_retraits;

/* Arrondi des positions : au dixième de degré. */
#define MH_AI_DIXIEMES 10.0

/* Champs vidés partout dans le contexte (liste terminée par nullptr). */
extern const char *const MH_AI_CHAMPS_RETIRES[];

/* Protège `ctx` sur place (objet ou tableau jansson). 0, ou -1 si la mémoire manque (le contexte
 * ne doit alors pas partir). `r` peut être nul ; sinon il est remis à zéro puis rempli. */
NODISCARD int mh_ai_contexte_proteger(json_t *ctx, mh_ai_retraits *r);

/* Copie protégée de `s` (`n` octets) : adresses IP et courriels remplacés. Chaîne allouée
 * (terminée par 0, longueur dans *out_len si non nul), ou nullptr si la mémoire manque. */
NODISCARD char *mh_ai_texte_proteger(const char *s, size_t n, size_t *out_len, mh_ai_retraits *r);

/* Alerte qui ne sort pas du tout, d'après sa clé (alerts.key). */
bool mh_ai_alerte_ecartee(const char *cle);

/* Réponse JSON d'un compte IA (jeton ai1), appelée par mh_resp_json : même protection, et sans la
 * carte des rovers. 0, ou -1 (la réponse ne doit alors pas partir). */
NODISCARD int mh_agent_proteger(json_t *v);

#endif
