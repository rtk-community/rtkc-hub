/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Durées de conservation de la base du hub C, PROPRE AU HUB C (audit de conservation, écarts G1,
 * G2 et G10 ; décisions D1 et D3 du propriétaire du 08/12/2026).
 *
 * Plafond dur : 182 jours (jamais 183), pour tout ce que purge mh_db_purge. Le réglage du
 * back-office (table `settings`, clé « conservation:jours », {"jours": N}) ne peut que le baisser :
 * de 1 à 182 jours ; absent ou illisible, le plafond vaut 182.
 *
 *   séries (RETENTION_DAYS = R) et sessions des clients : min(R, plafond)
 *   sessions des sources, alertes résolues, signalements fermés : min(4 × R, plafond)
 *   tables à identifiant : plafond
 *   alertes non résolues : max(plafond, 30) (plancher : décision du propriétaire du 10/12/2026)
 *
 * R inférieur à 1 : séries refusées (0), comme avant ; les tables à identifiant sont purgées
 * quand même. R supérieur à 182 : ramené au plafond, avec un avertissement.
 *
 * Seule exception au plafond (décision du propriétaire du 16/12/2026, « Oui 120 jours minimum ») :
 * les positions journalières des bases (table base_position_daily, une médiane par base et par jour
 * UTC, pour mesurer leur mouvement), réglage à part « conservation:positions_bases »
 * ({"jours": N}) de 120 à 3 650 jours, 1 095 par défaut (3 ans). 120 jours : durée minimale du
 * protocole du mouvement (docs/hub-c/mouvement-bases-protocole.md, § 4). Un jour est gardé tant
 * qu'il est au plus N jours avant le dernier jour UTC terminé (N = 120 : 120 jours d'écart entre le
 * plus ancien et le plus récent, juste ce que demande le protocole). Le détail de base_ppp reste
 * une série (RETENTION_DAYS, 30 jours par défaut).
 *
 * Durée gardée des statistiques (décision du propriétaire du 16/12/2026 : « 182 jours oui max
 * réglable ») : l'administrateur règle R lui-même dans le back-office (clé
 * « conservation:series_jours », {"jours": N}, N de 7 à 182). La valeur en base remplace
 * RETENTION_DAYS, qui reste le défaut ; absente ou illisible, RETENTION_DAYS s'applique. 7 jours au
 * moins : la plus courte période de plusieurs jours des statistiques (pics de chaque jour,
 * disponibilité) ; en dessous, une fausse manœuvre effacerait d'un coup tout l'historique. Pour
 * garder moins longtemps les données à identifiant, c'est le plafond ci-dessus (1 jour au moins).
 *
 * Traces des rovers (table gga_points : un point GGA par minute et par session, avec la position
 * fine du rover) : règle du projet (RGPD par défaut, AGENTS.md § 5) : la position d'un rover sert en
 * direct, puis la session n'en garde qu'un arrondi à 0,1° ; toute conservation plus longue est un
 * réglage de l'administrateur, désactivé par défaut. Durée en heures, de 0 à 8 784 (un an) :
 *   0 (DÉFAUT) : aucune trace gardée ; mh-poller n'écrit aucun point et la purge efface ceux qui
 *     restent (détail d'une session, carte de densité et âge des corrections restent vides) ;
 *   N : chaque point est gardé N heures (le hub Rust : ROVER_TRACK_HOURS, 24 par défaut, 1 au moins).
 * Source : le réglage du back-office (clé « rovers:traces », {"heures": N}) s'il existe ; sinon la
 * variable ROVER_TRACK_HOURS ; sinon 0. Valeur illisible (réglage ou variable) : 0, le plus strict.
 * Passer à une durée plus courte, ou à 0, efface tout de suite ce qui dépasse (routes_traces_rovers.c).
 *
 * Demandes à l'assistant IA (table ai_requests : la question, protégée, et la réponse ;
 * docs/hub-c/assistant-ia.md, « Ce qui est gardé ») : réglage de l'administrateur (clé
 * « ia:demandes_jours », {"jours": N}, N de 1 à 182), 30 jours sans réglage ; jamais plus que le
 * plafond ci-dessus. Au-delà de N jours, le texte d'une demande est effacé : question, réponse,
 * message d'erreur, base visée, compte qui a demandé, empreinte du résumé envoyé. Ses chiffres (date,
 * modèle, fournisseur, jetons, coût, état) restent tant que la demande a moins de 31 jours : le
 * plafond du mois se compte sur ces lignes (ai_reglages.c), et une demande du mois en cours a
 * toujours moins de 31 jours. Passé N jours et 31 jours, la ligne entière est effacée.
 * Une demande restée « en cours » plus de 10 minutes (hub arrêté pendant l'appel : l'appel lui-même
 * est abandonné après 3 minutes) passe en échec et ne compte plus dans le plafond du mois.
 */
#ifndef MH_CONSERVATION_H
#define MH_CONSERVATION_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

enum {
	MH_CONSERVATION_MAX_JOURS = 182,
	MH_CONSERVATION_PLANCHER_ALERTES = 30,
	MH_CONSERVATION_REGLAGE_MAX = 256,
	MH_CONSERVATION_SERIES_MIN_JOURS = 7
};

#define MH_CONSERVATION_CLE "conservation:jours"
#define MH_CONSERVATION_SERIES_CLE "conservation:series_jours"

enum { MH_POSITIONS_BASES_MIN_JOURS = 120, MH_POSITIONS_BASES_MAX_JOURS = 3650, MH_POSITIONS_BASES_DEFAUT_JOURS = 1095 };

#define MH_POSITIONS_BASES_CLE "conservation:positions_bases"

/* Traces des rovers (voir plus haut). */
enum { MH_TRACES_MAX_HEURES = 24 * 366, MH_TRACES_PROPOSEES_HEURES = 24 };

#define MH_TRACES_CLE "rovers:traces"
#define MH_TRACES_ENV "ROVER_TRACK_HOURS"

/* Demandes à l'assistant IA (voir plus haut). MH_IA_DEMANDES_CHIFFRES_JOURS : le plus long mois. */
enum {
	MH_IA_DEMANDES_DEFAUT_JOURS = 30,
	MH_IA_DEMANDES_MIN_JOURS = 1,
	MH_IA_DEMANDES_MAX_JOURS = 182,
	MH_IA_DEMANDES_CHIFFRES_JOURS = 31
};

#define MH_IA_DEMANDES_CLE "ia:demandes_jours"
/* Durée au-delà de laquelle une demande « en cours » est tenue pour abandonnée (intervalle SQL). */
#define MH_IA_EN_COURS_MAX "10 minutes"
/* Condition SQL : la demande de la ligne (alias vide) compte dans le mois. Répondue, en cours, ou en
 * échec alors que le fournisseur l'a traitée (réponse vide, refus du modèle : ses jetons sont écrits) ou a
 * pu la traiter (partie, puis délai dépassé, coupure ou réponse illisible : issue_inconnue). */
#define MH_IA_SQL_COMPTEE \
	"(status IN ('done', 'pending') OR (status = 'failed' AND (input_tokens IS NOT NULL OR issue_inconnue)))"
/* Condition SQL : la demande de la ligne (alias vide) est « en cours » depuis trop longtemps. */
#define MH_IA_SQL_ABANDONNEE "(status = 'pending' AND created_at < now() - interval '" MH_IA_EN_COURS_MAX "')"

/* Origine de la durée des traces en vigueur. */
typedef enum { MH_TRACES_DEFAUT, MH_TRACES_ENVIRONNEMENT, MH_TRACES_REGLAGE } mh_traces_origine;

typedef struct {
	int32_t plafond; /* réglage du back-office, ou 182 */
	int32_t series;  /* min(R, plafond) ; 0 si R < 1 (séries non purgées) */
	int32_t longues; /* min(4 × R, plafond) ; 0 si R < 1 */
	int32_t alertes_ouvertes; /* max(plafond, 30) : alertes non résolues */
	bool r_ramenee;  /* R > 182 : ramené au plafond dur */
	int64_t r;       /* R en vigueur : réglage des statistiques, sinon RETENTION_DAYS */
	bool r_reglage;  /* R vient du réglage des statistiques (mh_db_conservation) */
} mh_conservation;

/* Vrai si 1 ≤ j ≤ 182. */
bool mh_conservation_jours_valides(int64_t j);

/* `reglage` : jours du back-office, 0 s'il est absent ; hors de 1..182, il est ignoré. */
void mh_conservation_calculer(int64_t retention_days, int64_t reglage, mh_conservation *out);

/* Vrai si 7 ≤ j ≤ 182 (durée gardée des statistiques). */
bool mh_conservation_series_valides(int64_t j);

/* R en vigueur : `reglage_series` s'il est de 7 à 182, sinon `retention_days` (RETENTION_DAYS). */
int64_t mh_conservation_r(int64_t retention_days, int64_t reglage_series);

/* Valeur de la clé « conservation:series_jours » : {"jours": N}, N entier de 7 à 182. Faux sinon
 * (*jours inchangé). */
NODISCARD bool mh_conservation_series_lire(const char *txt, size_t n, int32_t *jours);

/* Valeur de la clé en base (texte JSON, au plus MH_CONSERVATION_REGLAGE_MAX octets) :
 * {"jours": N}, N entier de 1 à 182. Faux sinon (*jours inchangé). */
NODISCARD bool mh_conservation_reglage_lire(const char *txt, size_t n, int32_t *jours);

/* Positions journalières des bases : vrai si 120 ≤ j ≤ 3 650. */
bool mh_positions_bases_jours_valides(int64_t j);

/* Valeur de la clé « conservation:positions_bases » (au plus MH_CONSERVATION_REGLAGE_MAX octets) :
 * {"jours": N}, N entier de 120 à 3 650. Faux sinon (*jours inchangé). */
NODISCARD bool mh_positions_bases_reglage_lire(const char *txt, size_t n, int32_t *jours);

/* Demandes à l'assistant IA : vrai si 1 ≤ j ≤ 182. */
bool mh_ia_demandes_jours_valides(int64_t j);

/* Durée gardée du texte des demandes : `reglage` (0 : absent) s'il est valable, sinon 30 ; puis au
 * plus `plafond`. */
int32_t mh_ia_demandes_jours(int64_t reglage, int32_t plafond);

/* Âge auquel la ligne entière d'une demande est effacée : `jours` (durée du texte), et jamais moins
 * de 31 jours (les chiffres du mois en cours restent). */
int32_t mh_ia_demandes_ligne_jours(int32_t jours);

/* Valeur de la clé « ia:demandes_jours » (au plus MH_CONSERVATION_REGLAGE_MAX octets) :
 * {"jours": N}, N entier de 1 à 182. Faux sinon (*jours inchangé). */
NODISCARD bool mh_ia_demandes_reglage_lire(const char *txt, size_t n, int32_t *jours);

/* Traces des rovers : vrai si 0 ≤ h ≤ 8 784. */
bool mh_traces_heures_valides(int64_t h);

/* Valeur de la clé « rovers:traces » (au plus MH_CONSERVATION_REGLAGE_MAX octets) : {"heures": N},
 * N entier de 0 à 8 784. Faux sinon (*heures inchangé). */
NODISCARD bool mh_traces_reglage_lire(const char *txt, size_t n, int32_t *heures);

/* ROVER_TRACK_HOURS (`s`, nul si la variable est absente) : absente ou vide → 0 (*lue faux) ;
 * chiffres décimaux, précédés au plus d'un « + » (lecture du hub Rust) → la valeur, ramenée à
 * 8 784 au plus (*lue vrai) ; autre chose (signe « - », blancs, lettres…) → 0, *lue vrai et
 * *illisible vrai. Jamais de valeur négative. */
int32_t mh_traces_env(const char *s, bool *lue, bool *illisible);

/* Durée en vigueur : le réglage s'il est présent (`reglage_present` ; illisible → 0), sinon la
 * variable si elle est donnée, sinon 0. `*origine` dit d'où elle vient. */
int32_t mh_traces_resoudre(bool reglage_present, bool reglage_lisible, int32_t reglage, bool env_lue, int32_t env,
			   mh_traces_origine *origine);

#endif
