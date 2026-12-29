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
 *     fin de session ; moyennes, hauteurs, ciel et positions écrites dans un texte : ai_positions.h ;
 *   - alertes de sécurité, d'appairage et d'alignement sur le réseau (mh_ai_alerte_ecartee) :
 *     retirées de la liste, leur texte désigne des comptes, des adresses ou des personnes ;
 *   - dans toute chaîne (clés comprises) : adresse IPv4 → « [adresse IP] », adresse IPv6 (ou
 *     adresse matérielle) → « [adresse IP] », abrégées comprises (mh_ip_tronquee), courriel →
 *     « [courriel] ».
 *
 * La question de l'opérateur passe par mh_ai_texte_proteger avant l'envoi, et c'est cette question
 * protégée que garde le journal ai_requests du hub, jamais celle qui a été tapée (routes_agent.c).
 *
 * Textes venus de l'extérieur du hub (docs/hub-c/assistant-ia.md, « Textes venus de l'extérieur ») :
 * dans le résumé joint à une question de l'assistant et dans celui que lit un compte IA
 * (GET /api/v1/agent/brief avec un jeton ai1), et là seulement,
 *
 *   - un texte que quelqu'un d'extérieur a pu écrire (message d'alerte, nom et champs libres d'une
 *     base, télémétrie et diagnostics d'une Station, texte d'état relayé d'un caster amont :
 *     MH_AI_CHAMPS_EXTERIEURS) est rangé sous la clé « texte_exterieur » de son objet, et chaque
 *     texte y est coupé à 300 caractères ; de même la clé d'une alerte (« key ») quand elle porte un mot
 *     choisi par une Station (« fleet:<famille> ») : seul ce qui précède « : » reste à sa place ;
 *   - un rapport d'erreur ne donne que son code (texte extérieur lui aussi) et son nombre ;
 *   - une alerte née d'une proposition d'IA ne sort pas (mh_ai_alerte_ecartee : pour l'assistant
 *     comme pour un compte IA) ;
 *   - si le résumé dépasse sa taille, il est réduit par éléments entiers (mh_ai_resume_couper) : le
 *     texte JSON reste valide, la fiche de la base visée est servie en premier.
 *
 * C'est une mise en forme, pas une défense prouvée : elle borne et étiquette ce qu'une IA lit, elle
 * ne garantit pas qu'une IA n'obéira pas à un texte piégé.
 */
#ifndef MH_AI_CONTEXTE_H
#define MH_AI_CONTEXTE_H

#include <stddef.h>
#include <stdint.h>

#include <jansson.h>

#include "compat.h"

/* Ce qui a été retiré ou arrondi (compté, pour l'aperçu). */
typedef struct {
	unsigned champs_vides, positions_arrondies, adresses_ip, courriels;
} mh_ai_retraits;

/* Version des règles de protection : à augmenter quand elles changent. Un aperçu n'est envoyé qu'avec les
 * règles sous lesquelles il a été préparé (routes_agent.c). */
#define MH_AI_PROTECTION_VERSION 5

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

/* Question de l'opérateur : protégée EN ENTIER, puis coupée à `max` caractères (jamais l'inverse : un
 * courriel ou une adresse tranchés par la coupe ne se reconnaîtraient plus et partiraient), sans trancher un
 * remplacement ni laisser de blanc à la fin. `coupee` (peut être nul) dit si quelque chose a été retiré.
 * Mêmes retours que mh_ai_texte_proteger. */
NODISCARD char *mh_ai_question_proteger(const char *s, size_t n, size_t max, size_t *out_len, mh_ai_retraits *r, bool *coupee);

/* Débuts de clé et sources des alertes qui ne sortent pas (listes finies par nullptr). */
extern const char *const MH_AI_ALERTES_CLES[];
extern const char *const MH_AI_ALERTES_SOURCES[];

/* Alerte qui ne sort pas du tout, d'après sa clé (alerts.key) ou sa source (alerts.source). */
bool mh_ai_alerte_ecartee(const char *cle, const char *source);

/* Réponse JSON d'un compte IA (jeton ai1), appelée par mh_resp_json : même protection, et sans la
 * carte des rovers. 0, ou -1 (la réponse ne doit alors pas partir). */
NODISCARD int mh_agent_proteger(json_t *v);

/* ---- Textes venus de l'extérieur : résumé de l'assistant et des comptes IA seulement ---- */

/* Clé sous laquelle les textes venus de l'extérieur sont rangés, et leur longueur (caractères). */
#define MH_AI_CLE_EXTERIEUR "texte_exterieur"
#define MH_AI_EXTERIEUR_MAX 300u
/* Clé du résumé qui dit ce qui a été retiré faute de place (mh_ai_resume_couper). */
#define MH_AI_CLE_COUPE "resume_coupe"

/* Champs dont le texte vient de l'extérieur du hub (liste terminée par nullptr). */
extern const char *const MH_AI_CHAMPS_EXTERIEURS[];

/* Ce qui a été rangé ou coupé (compté, pour les essais). */
typedef struct {
	unsigned champs_ranges, textes_coupes, rapports;
} mh_ai_marques;

/* Marque le résumé `ctx` sur place, APRÈS mh_ai_contexte_proteger (une adresse coupée en deux ne se
 * reconnaîtrait plus) et une seule fois :
 *   - dans tout objet, chaque champ de MH_AI_CHAMPS_EXTERIEURS non nul passe dans le sous-objet
 *     « texte_exterieur » de cet objet, sous son nom ; ses textes (valeurs et clés, à toute
 *     profondeur) sont coupés à MH_AI_EXTERIEUR_MAX caractères, sans couper un caractère UTF-8 ;
 *   - une clé d'alerte (« key ») que le hub n'a pas écrite en entier y passe aussi ; son début reste ;
 *   - « error_reports_24h » : chaque rapport réduit à {"count_24h", "texte_exterieur": {"code"}},
 *     les rapports de même code réunis, rangés par nombre décroissant puis par code.
 * 0, ou -1 (mémoire, arbre trop profond : le résumé ne doit alors pas partir). `m` peut être nul. */
NODISCARD int mh_ai_resume_marquer(json_t *ctx, mh_ai_marques *m);

/* Taille, en caractères, du texte JSON de `v` tel qu'il partira ; SIZE_MAX s'il ne s'écrit pas. */
typedef size_t (*mh_ai_taille_fn)(const json_t *v);

/* Réduit le résumé `ctx` sur place pour que son texte tienne en `max` caractères, par éléments
 * entiers (le texte reste du JSON valide) ; rien ne change s'il tient déjà. Dans l'ordre :
 *   1. la ligne de la base visée (« base.mountpoint ») passe en tête de « bases » ;
 *   2. tant qu'il le faut, le dernier élément de la plus longue des listes « bases »,
 *      « alerts_open », « error_reports_24h », « internal_agents.stations » et
 *      « internal_agents.events » est retiré ;
 *   3. en dernier recours, des rubriques entières sont retirées, la plus longue d'abord, et la
 *      fiche de la base visée (« base ») seulement à la fin, champ par champ.
 * Ce qui a été retiré est dit dans le résumé, sous la clé « resume_coupe » ({"liste": {"gardes",
 * "total"}}, « retires »). 0 ; -1 si la mémoire manque ou si rien ne tient en `max` caractères (le
 * résumé ne doit alors pas partir). */
NODISCARD int mh_ai_resume_couper(json_t *ctx, size_t max, mh_ai_taille_fn taille);

#endif
