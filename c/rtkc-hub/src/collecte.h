/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Collectes de données des pages Vigie, PROPRES AU HUB C (décision du propriétaire du 13/12/2026,
 * « on construit tout » ; le hub Rust ne les connaît pas). Chaque collecte garde quelque chose de
 * neuf en base : elle est ÉTEINTE PAR DÉFAUT et s'allume dans le back-office (Système › Serveur ›
 * Conservation, routes /api/v1/collectes).
 *
 *   - réglage : table `settings`, clé « collecte:<nom> », valeur {"actif": bool, "depuis": date,
 *     "par": numéro du compte} ; absente ou illisible, la collecte est éteinte ;
 *   - l'allumer ou l'éteindre est journalisé (journal du hub, numéro du compte, jamais son nom) ;
 *   - l'éteindre efface tout ce qu'elle a gardé, dans la même transaction que le réglage ;
 *   - ce qu'elle garde part à la purge horaire au plafond de conservation (182 jours au plus,
 *     réglage de Système › Serveur › Conservation), à la seconde près.
 *
 * Écriture sûre face à l'extinction : chaque relevé lit le réglage dans sa propre requête, sous
 * verrou partagé de la ligne (FOR SHARE) ; l'extinction prend la ligne en écriture puis efface.
 * Un relevé commencé avant l'extinction est donc effacé avec le reste ; un relevé commencé après ne
 * voit plus la collecte allumée.
 */
#ifndef MH_COLLECTE_H
#define MH_COLLECTE_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "db.h"

typedef struct {
	const char *nom;      /* « disponibilite »… : [a-z_], la clé est « collecte:<nom> » */
	const char *titre;    /* intitulé du back-office */
	const char *detail;   /* ce qui est gardé, en une phrase */
	bool personnelle;     /* touche une personne (identifiant, même haché) */
} mh_collecte_def;

enum { MH_COLLECTE_VALEUR_MAX = 512 };

/* Collectes connues, dans l'ordre du back-office. */
NODISCARD size_t mh_collectes_nombre(void);
NODISCARD const mh_collecte_def *mh_collecte_n(size_t i);
/* Définition d'un nom (octets quelconques, longueur n) ; nullptr si inconnu. */
NODISCARD const mh_collecte_def *mh_collecte_trouver(const char *nom, size_t n);

/* Valeur du réglage en base (texte JSON, au plus MH_COLLECTE_VALEUR_MAX octets) : vrai si elle se
 * lit, et *actif vaut le booléen « actif » (absent ou non booléen : illisible). Faux sinon
 * (*actif inchangé). */
NODISCARD bool mh_collecte_valeur_lire(const char *txt, size_t n, bool *actif);

/* ---- en base (collecte_base.c) ---- */

/* État d'une collecte : *actif (faux si le réglage manque ou est illisible) et, si allumée, la
 * date où elle l'a été (texte « AAAA-MM-JJTHH:MM:SSZ », vide sinon). 0, ou -1 et l'erreur. */
NODISCARD int mh_collecte_etat(mh_db *db, const mh_collecte_def *d, bool *actif, char depuis[32], char *err,
			       size_t el);
/* Allume ou éteint ; éteindre efface ce qu'elle a gardé (*effaces : lignes effacées), dans une
 * seule transaction. `par` : numéro du compte (journal). 0, ou -1 et l'erreur. */
NODISCARD int mh_collecte_regler(mh_db *db, const mh_collecte_def *d, bool actif, int64_t par, uint64_t *effaces,
				 char *err, size_t el);
/* Purge au plafond de conservation (jours, 1 à 182) : lignes effacées ajoutées à *n. */
NODISCARD int mh_collectes_purger(mh_db *db, int32_t jours, uint64_t *n, char *err, size_t el);

/* ---- relevés ---- */

/* Disponibilité des bases (mh-poller, à chaque relevé des sessions, toutes les 5 s) : une passe de
 * plus pour chaque base en service (états « active » et « degraded ») dans le quart d'heure en
 * cours, et une passe « présente » pour celles qui sont parmi les sources du caster (`sources`,
 * n textes, doublons permis ; n = 0 : caster injoignable, aucune présente). Rien si la collecte est
 * éteinte. 0, ou -1 et l'erreur. */
NODISCARD int mh_collecte_dispo_relever(mh_db *db, char *const *sources, const size_t *lens, size_t n, char *err,
					size_t el);

/* Rovers distincts (collecte « rovers_distincts ») : empreinte de chaque session de rover vue
 * pendant les 2 dernières minutes, pour le jour UTC en cours. Appelé chaque minute par mh-poller ;
 * rien si la collecte est éteinte. 0, ou -1 et l'erreur écrite. */
NODISCARD int mh_collecte_distincts_relever(mh_db *db, char *err, size_t el);

/* Messages RTCM (collecte « rtcm ») : une fenêtre du contrôle qualité d'une base, `comptes` et
 * `octets` en JSON {"type": nombre}, `secondes` sa durée ; ajoutés à l'heure en cours. Appelé par
 * mh-qc ; rien si la collecte est éteinte. 0, ou -1 et l'erreur écrite. */
NODISCARD int mh_collecte_rtcm_relever(mh_db *db, const char *mountpoint, const char *comptes, const char *octets,
				       uint32_t secondes, char *err, size_t el);

/* Écarts des sources SSR au combiné (collecte « ssr_ecarts ») : une ligne par source comparée dans
 * les 2 dernières minutes, à la minute en cours. Appelé par la tâche de la minute de mh-poller ;
 * rien si la collecte est éteinte. 0, ou -1 et l'erreur écrite. */
NODISCARD int mh_collecte_ssr_relever(mh_db *db, char *err, size_t el);

#endif
