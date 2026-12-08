/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Bilan annuel des pages publiques (/bilan) : relevé des chiffres dans la base, et forme
 * enregistrée du bilan relu par l'administrateur. Fonction nouvelle, sans équivalent Rust ;
 * branchée par routes_publiques.c (relevé, publication, retrait), publiques_donnees.c (lecture
 * par /bilan) et watch_db.c (cumul avant la purge, page allumée ou non).
 *
 * Le circuit prévu, rien n'étant publié sans l'administrateur :
 *   1. mh_pub_bilan_relever lit la base (lecture seule) et propose des chiffres ;
 *   2. l'administrateur les relit, les corrige ou les efface (« non renseigné »), écrit les champs
 *      libres (coûts, soutiens), par l'API (PUT /api/v1/public-pages/reports/{année}) ;
 *   3. le bilan validé est enregistré en JSON (mh_pub_bilan_ecrire_json) dans la table settings,
 *      sous la clé « pages_publiques.bilan.AAAA » ; /bilan ne lit que cette forme validée
 *      (mh_pub_bilan_lire_json).
 *
 * Ce que le relevé compte (définitions proposées au propriétaire) :
 *   - stations : bases du réseau (origin « local ») en service (état « active » ou « degraded ») ;
 *   - comptes : comptes de personnes (kind « human ») non désactivés ;
 *   - volume : octets envoyés aux utilisateurs (traffic.tx_bytes) ;
 *   - disponibilité : part des cycles des sondes de service (rovers de contrôle) jugés « ok » ;
 *     un cycle « degraded » ne compte pas comme disponible (validé par le propriétaire le
 *     06/12/2026, comme le compte des administrateurs parmi les comptes). C'est une part des
 *     cycles de sondes, pas du temps : la page le dit.
 * Le hub ne garde le trafic et les résultats des sondes que RETENTION_DAYS jours (30 par défaut).
 * Pour que le bilan porte sur toute l'année (décision du propriétaire du 06/12/2026), volume et
 * sondes sont cumulés mois par mois dans la table settings, sous la clé
 * « pages_publiques.cumul.AAAA-MM » (mh_pub_cumul_mettre_a_jour, à appeler au moins une fois par
 * jour), et conservés jusqu'au 31 décembre de l'année suivante : au moins un an, et l'année
 * entière reste disponible pour le bilan validé en début d'année suivante. Le relevé additionne
 * ces cumuls ; la période réellement comptée est rendue avec eux (mesure_debut, mesure_fin) pour
 * être écrite sur la page.
 */
#ifndef MH_PUBLIQUES_BILAN_H
#define MH_PUBLIQUES_BILAN_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "db.h"
#include "publiques.h"

#define MH_PUB_BILAN_CLE "pages_publiques.bilan." /* suivi de l'année : bilan validé, publié sur /bilan */
#define MH_PUB_BILAN_JSON_MAX ((size_t)65536) /* au-delà, le JSON est refusé sans être lu */
#define MH_PUB_BILAN_TEXTE_MAX ((size_t)8000) /* champ libre, en octets */

/* Bilan lu, propriétaire de ses textes (b.couts_fr… pointent dans `textes`). */
typedef struct {
	mh_pub_bilan b;
	char *textes[4]; /* couts_fr, couts_en, soutiens_fr, soutiens_en ; nul : non écrit */
} mh_pub_bilan_doc;

void mh_pub_bilan_doc_init(mh_pub_bilan_doc *d);
void mh_pub_bilan_doc_free(mh_pub_bilan_doc *d);

/* Lecture stricte de la forme enregistrée :
 *   {"annee":2026,"stations":42,"comptes":null,"volume_octets":123,"disponibilite_pct":99.5,
 *    "mesure_debut":1793491200,"mesure_fin":1796515200,"releve_le":1796515200,
 *    "couts":{"fr":"…","en":null},"soutiens":null}
 * « annee » est obligatoire (2000 à 9999) ; toute autre clé peut manquer ou valoir null
 * (« non renseigné »). Refusé : JSON illisible ou plus long que MH_PUB_BILAN_JSON_MAX, clé
 * inconnue, type inattendu, nombre négatif, disponibilité hors de 0 à 100, période incomplète ou
 * à l'envers, texte de plus de MH_PUB_BILAN_TEXTE_MAX octets ou contenant un octet nul.
 * 0, ou -1 avec la raison dans `err` (et `out` vide). */
NODISCARD int mh_pub_bilan_lire_json(const char *json, size_t n, mh_pub_bilan_doc *out, char *err, size_t errlen);

/* Forme enregistrée d'un bilan (clés triées, compacte) ; ce que mh_pub_bilan_lire_json relit à
 * l'identique. 0, ou -1 si le bilan n'est pas valide (mêmes règles) ou si la mémoire manque. */
NODISCARD int mh_pub_bilan_ecrire_json(const mh_pub_bilan *b, mh_buf *out);

/* ---- Cumul mensuel ---- */

/* Cumul d'un mois civil (UTC). La période comptée [debut, fin) est d'un seul tenant et tient dans
 * le mois ; elle commence après le 1er du mois si le cumul a commencé (ou repris après un trou)
 * en cours de mois. */
typedef struct {
	int annee, mois; /* 1970 à 9999 ; 1 à 12 */
	int64_t debut, fin; /* secondes Unix, fin exclue */
	int64_t volume_octets; /* octets envoyés aux utilisateurs (traffic.tx_bytes), plafonné */
	int64_t sondes_ok, sondes; /* cycles de sondes de service jugés « ok », et tous les cycles */
} mh_pub_cumul;

#define MH_PUB_CUMUL_JSON_MAX ((size_t)4096)
/* Le cumul s'arrête à la minute entière qui précède `maintenant` de cette marge : une minute de
 * trafic n'est comptée qu'une fois close, et un résultat de sonde une fois écrit. */
#define MH_PUB_CUMUL_MARGE_S 300

/* Forme enregistrée :
 *   {"annee":2026,"mois":12,"debut":1796083200,"fin":1796515200,"volume_octets":55,
 *    "sondes_ok":3,"sondes":5}
 * Toutes les clés sont obligatoires. Refusé : JSON illisible ou trop long, clé inconnue ou
 * manquante, type inattendu, nombre négatif, période vide ou hors du mois, plus de « ok » que de
 * cycles. 0, ou -1 avec la raison dans `err`. */
NODISCARD int mh_pub_cumul_lire_json(const char *json, size_t n, mh_pub_cumul *out, char *err, size_t errlen);
NODISCARD int mh_pub_cumul_ecrire_json(const mh_pub_cumul *c, mh_buf *out);

/* Ajoute aux cumuls ce qui s'est passé depuis la fin du dernier cumul, jusqu'à `maintenant` moins
 * MH_PUB_CUMUL_MARGE_S, puis efface les cumuls d'avant l'année précédente. Une seule transaction,
 * sous un verrou consultatif : deux appels simultanés ne comptent jamais deux fois la même minute.
 * `conservation_s` : durée de conservation du trafic et des sondes (RETENTION_DAYS × 86400). Si
 * le dernier cumul est plus ancien que ce que la base garde encore (hub arrêté, appel oublié), le
 * cumul reprend au plus ancien moment sûr : le trou n'est pas compté, et le relevé ne le cache
 * pas (voir mh_pub_bilan_relever). Un cumul enregistré illisible arrête tout, sans rien écrire.
 * 0, ou -1 avec la raison dans `err`. */
NODISCARD int mh_pub_cumul_mettre_a_jour(mh_db *db, int64_t maintenant, int64_t conservation_s, char *err,
					 size_t errlen);

/* ---- Relevé ---- */

/* Relevé de l'année `annee` à `maintenant` (secondes Unix), en lecture seule et en une seule
 * requête. Nombres de stations et de comptes : ceux du moment (releve_le = maintenant). Volume et
 * disponibilité : somme des cumuls mensuels de l'année ; s'il y a un trou entre deux cumuls, seule
 * la dernière période d'un seul tenant est comptée, et c'est elle que donnent mesure_debut et
 * mesure_fin (jamais une période plus longue que ce qui a été compté). Pas de cumul : non
 * renseignés. Les champs libres restent nuls. 0, ou -1 si l'année est hors de 2000 à l'année de
 * `maintenant`, ou si la base répond mal ou contient un cumul illisible. Appeler
 * mh_pub_cumul_mettre_a_jour juste avant pour compter jusqu'à maintenant. */
NODISCARD int mh_pub_bilan_relever(mh_db *db, int annee, int64_t maintenant, mh_pub_bilan *out);

/* 1er janvier 00:00 UTC de l'année qui contient `t` (secondes Unix ≥ 0), et cette année. */
void mh_pub_debut_annee(int64_t t, int64_t *debut, int *annee);

#endif
