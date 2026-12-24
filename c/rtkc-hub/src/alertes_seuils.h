/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Seuils d'alerte réglés par l'environnement du hub, réunis pour la page Vigie « Alertes › Seuils et
 * escalade ». PROPRE AU HUB C. Rien n'est inventé ici : ce sont les seuils que le hub applique déjà,
 * avec la variable qui les règle, la valeur d'origine et la valeur en vigueur.
 *
 *   « flux »      ALERT_SILENT_AFTER_S, ALERT_LATENCY_MS, ALERT_POSITION_M (config.c) : la valeur en
 *                 vigueur est celle que le programme a lue à son démarrage.
 *   « controle »  rovers de contrôle, SERVICE_PROBE_* (service_probe.c) : même lecture que là-bas
 *                 (vide : valeur d'origine ; hors bornes : ramené à la borne ; pas un entier :
 *                 illisible, et le service de contrôle refuse alors de démarrer).
 *
 *   sans variable  valeurs fixes du programme (état « fixed ») : flux (CRC, score, écart d'un banc),
 *                 surveillance (hors ligne, désaccord RTK et PPP, saut, position adoptée non diffusée,
 *                 problème commun), serveur (caster, relais, Ginan, copie hors machine, température,
 *                 disque, mémoire, certificat, contrôle qualité arrêté).
 *
 * La liste n'est pas complète : docs/hub-c/alertes-escalade.md dit ce qui n'y est pas.
 *
 * La table recopie ces valeurs : tools/essai_alertes_seuils_table.py relit les sources qui les
 * appliquent et échoue au moindre écart. Les seuils réglables en base ont déjà leurs routes
 * (/api/v1/watch, /api/v1/ppp, /api/v1/caster/settings) : la page les lit et les règle par là.
 */
#ifndef MH_ALERTES_SEUILS_H
#define MH_ALERTES_SEUILS_H

#include <stddef.h>
#include <stdint.h>

#include <jansson.h>

#include "compat.h"

typedef const char *(*mh_seuils_lookup)(void *ctx, const char *key);

typedef enum {
	MH_SEUIL_ORIGINE, /* variable absente, vide ou égale à la valeur d'origine */
	MH_SEUIL_REGLE,   /* variable lue telle quelle, autre que la valeur d'origine */
	MH_SEUIL_BORNE,   /* variable hors bornes : ramenée à la borne */
	MH_SEUIL_ILLISIBLE, /* pas un entier : valeur inconnue */
	MH_SEUIL_FIXE	    /* aucune variable : valeur fixe du programme */
} mh_seuil_etat;

typedef struct {
	const char *groupe;   /* « flux », « controle », « surveillance » ou « serveur » */
	const char *id;	      /* nom stable pour l'interface */
	const char *variable; /* variable d'environnement ; vide : valeur fixe */
	const char *unite;    /* « s », « ms », « m », « satellites », « mesures », « part »… */
	double origine;
	bool borne; /* min et max s'appliquent (rovers de contrôle) */
	double min, max;
} mh_seuil_env;

/* La table (fermée) ; rend le nombre de lignes. */
size_t mh_seuils_env_table(const mh_seuil_env **t);

/* Valeur d'un seuil « controle » d'après le texte de sa variable (nullptr : absente). */
NODISCARD mh_seuil_etat mh_seuil_controle_lire(const mh_seuil_env *s, const char *brut, uint64_t *valeur);

/* Valeurs « flux » déjà lues par le programme (mh_config). */
typedef struct {
	int64_t silent_after_s;
	double latency_warn_ms, position_warn_m;
} mh_seuils_flux;

/* {"items": [{group, id, variable, unit, default, value, state, min?, max?}]} ; value est null quand
 * state vaut « unreadable ». nullptr : mémoire. */
NODISCARD json_t *mh_seuils_env_json(const mh_seuils_flux *flux, mh_seuils_lookup get, void *ctx);

#endif
