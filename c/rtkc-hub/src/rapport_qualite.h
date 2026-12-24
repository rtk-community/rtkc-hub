/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rapport de qualité journalier d'une base, PROPRE AU HUB C et ÉTEINT D'ORIGINE
 * (docs/hub-c/rapport-qualite-jour.md). Partie pure : réglage, règles, verdict, écriture JSON. La
 * lecture en base et le gel du rapport : rapport_qualite_db.c (mh-poller, chaque heure).
 *
 * Un jour UTC terminé, sept critères, et UNIQUEMENT des mesures que le hub écrit déjà : contrôle
 * qualité (stream_qc, une fenêtre toutes les 10 s), ciel et signaux (stream_sky, une par minute),
 * solutions PPP (base_ppp) et alertes de silence (alerts). Aucune mesure nouvelle.
 *
 * Aucune moyenne du jour ne sert à juger :
 *   - flux, latence, trames rejetées, score, position annoncée : MINUTE PAR MINUTE. Une minute est
 *     mauvaise dès qu'UNE de ses fenêtres dépasse le seuil. Le critère échoue à MH_RQ_SUITE_MIN minutes
 *     mauvaises de suite, ou à MH_RQ_TOTAL_MIN dans la journée. Il n'est « réussi » que s'il le serait
 *     encore en comptant mauvaises toutes les minutes non mesurées ;
 *   - qualité des signaux, position calculée : HEURE PAR HEURE. Une seule heure mauvaise suffit.
 * La pire valeur et son heure sont toujours dans le rapport.
 *
 * Seuils : ceux que le hub applique déjà à ses alertes et à la page Signal. Les nombres propres au
 * rapport (MH_RQ_*) sont listés dans la documentation, à valider par le responsable du réseau.
 *
 * Verdict du jour : « échoué » si un critère échoue ; sinon « ne peut pas juger » si un critère manque de
 * données ; sinon « réussi ». Un critère qui n'a pas d'objet (PPP éteint, pas de référence) est « non
 * contrôlé » : il ne change pas le verdict, mais le rapport le dit.
 */
#ifndef MH_RAPPORT_QUALITE_H
#define MH_RAPPORT_QUALITE_H

#include <stddef.h>
#include <stdint.h>

#include <jansson.h>

#include "compat.h"

#define MH_RQ_CLE "bases:rapport_qualite"

enum {
	MH_RQ_VERSION = 1, /* des règles : écrite dans chaque rapport, à augmenter si une règle change */
	MH_RQ_MINUTES = 1440,
	MH_RQ_HEURES = 24,
	/* Propres au rapport (à valider). */
	MH_RQ_SUITE_MIN = 5,	/* minutes mauvaises de suite : échec (même durée qu'une base dite muette) */
	MH_RQ_TOTAL_MIN = 15,	/* minutes mauvaises dans la journée : échec (1 % de 1440, arrondi au-dessus) */
	MH_RQ_COUVERTE_S = 40,	/* secondes contrôlées pour qu'une minute compte comme mesurée */
	MH_RQ_SIGNAL_MIN = 30,	/* minutes mesurées pour juger une heure de signal */
	MH_RQ_RATTRAPAGE_J = 7, /* jours terminés rattrapés au plus après un arrêt du hub */
	/* Déjà employé par la surveillance des bases (watch.h, MH_WI_SOLUTIONS_MIN). */
	MH_RQ_SOLUTIONS_MIN = 3
};
#define MH_RQ_COUVERTURE 0.95 /* part à mesurer pour pouvoir dire « réussi » (à valider) */
#define MH_RQ_PART_MIN 0.8    /* surveillance des bases (MH_WI_PART_MIN) */
#define MH_RQ_CRC_MAX 0.01    /* alerte qc:crc de gnss-qc (qc_main.c) */
#define MH_RQ_SCORE_MIN 50.0  /* alerte qc:score de gnss-qc (qc_main.c) */

typedef enum {
	MH_RQ_FLUX,
	MH_RQ_LATENCE,
	MH_RQ_CRC,
	MH_RQ_SCORE,
	MH_RQ_ANNONCEE,
	MH_RQ_SIGNAL,
	MH_RQ_CALCULEE,
	MH_RQ_N
} mh_rq_critere;

typedef enum { MH_RQ_REUSSI, MH_RQ_ECHOUE, MH_RQ_INCONNU, MH_RQ_SANS_OBJET } mh_rq_etat;

/* « stream », « latency », « crc », « score », « announced_position », « signal », « computed_position ». */
const char *mh_rq_critere_nom(mh_rq_critere c);
/* « passed », « failed », « unknown », « not_checked ». */
const char *mh_rq_etat_nom(mh_rq_etat e);

/* Seuils en vigueur au moment du calcul, recopiés dans le rapport. */
typedef struct {
	double latence_ms;	/* ALERT_LATENCY_MS */
	double annoncee_m;	/* ALERT_POSITION_M */
	double deplacement_m; /* surveillance des bases : watch_config.move_warn_m */
} mh_rq_seuils;

/* Une minute : pires valeurs de ses fenêtres (NAN : pas de mesure). */
typedef struct {
	uint16_t couvert_s; /* secondes contrôlées */
	uint16_t muet_s;	/* dont fenêtres sans aucune trame */
	bool hors_ligne;	/* silence prouvé par une alerte ouverte, hub en marche */
	bool hors_cause;	/* le silence ne vient pas forcément de la base : il ne compte pas contre elle */
	double latence_ms, crc, score, ecart_m;
} mh_rq_minute;

/* Une heure de signaux (GNSS) : sommes de l'heure, et le pire système pour le multitrajet. */
typedef struct {
	double minutes; /* minutes mesurées */
	double multitrajet_m, sauts, phases, observees, attendues;
} mh_rq_signal;

/* Une heure de solutions PPP fixées et précises : écarts médians à la référence. */
typedef struct {
	int32_t n;
	double horizontal_m, vertical_m;
	double part; /* part des solutions au-delà du seuil de déplacement */
} mh_rq_ppp;

typedef struct {
	bool reference;	/* la base a une position de référence */
	bool ppp_actif; /* calcul PPP allumé pour cette base */
	bool resume;	/* détail déjà remplacé par le résumé horaire (QC_DETAIL_DAYS) */
	mh_rq_minute m[MH_RQ_MINUTES];
	mh_rq_signal s[MH_RQ_HEURES];
	mh_rq_ppp p[MH_RQ_HEURES];
} mh_rq_jour;

typedef struct {
	mh_rq_etat etat;
	const char *raison; /* code, nullptr si réussi */
	double seuil;	/* NAN : pas de seuil unique */
	int32_t mauvaises, suite, suite_a; /* en minutes, ou en heures (critères horaires) */
	double pire;	/* NAN : aucune valeur */
	int32_t pire_a; /* minute (ou heure) de la pire valeur ; -1 : aucune */
	int32_t mesurees, attendues; /* minutes ou heures */
	int32_t indecises; /* heures dont on ne peut rien conclure */
} mh_rq_resultat;

typedef struct {
	mh_rq_etat verdict; /* jamais MH_RQ_SANS_OBJET */
	mh_rq_resultat c[MH_RQ_N];
	/* Détail des signaux : pire heure de chacune des trois mesures (NAN, -1 : aucune). */
	double multitrajet_m, sauts_1000, completude;
	int32_t multitrajet_a, sauts_a, completude_a;
} mh_rq_rapport;

/* Journée vide : aucune mesure. */
void mh_rq_jour_vide(mh_rq_jour *j);
/* Applique les règles ci-dessus. */
void mh_rq_juger(const mh_rq_jour *j, const mh_rq_seuils *s, mh_rq_rapport *r);
/* Rapport écrit en base et rendu par l'API ; nullptr : mémoire. */
NODISCARD json_t *mh_rq_json(const mh_rq_rapport *r);

/* Réglage : {"enabled": bool, "since": "AAAA-MM-JJ"} (jour UTC de l'allumage). */
typedef struct {
	bool enabled;
	char depuis[11];
} mh_rq_reglage;
/* Date « AAAA-MM-JJ » qui existe (années 2000 à 9999). */
NODISCARD bool mh_rq_date_valide(const char *s, size_t n);
/* Faux si illisible ; *r vaut alors éteint. */
NODISCARD bool mh_rq_reglage_lire(const char *txt, size_t n, mh_rq_reglage *r);

#endif
