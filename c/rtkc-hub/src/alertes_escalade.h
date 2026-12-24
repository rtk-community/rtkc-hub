/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Escalade des alertes, PROPRE AU HUB C et ÉTEINTE D'ORIGINE (docs/hub-c/alertes-escalade.md) :
 * prévenir une deuxième personne quand une alerte reste ouverte et sans accusé de réception au-delà
 * d'un délai. Rien ne change pour les envois existants (notify.c) : l'escalade s'y ajoute.
 *
 * Réglage de l'administrateur (table `settings`, clé MH_ESCALADE_CLE) :
 *   {"enabled": bool, "delay_min": 5 à 1440, "critical_only": bool, "email": "…", "webhook": "…"}
 * Absent ou illisible : éteint. Allumé, il faut au moins un destinataire (courriel ou webhook).
 *
 * Une alerte est due quand elle est ouverte (non résolue), sans accusé de réception, de niveau
 * « critical » (ou « warning » aussi si critical_only est faux ; jamais « info »), ouverte depuis
 * delay_min minutes au moins, et pas encore escaladée. Une alerte qui monte (avertissement devenu
 * critique) repart de là : délai compté depuis ce passage, à acquitter de nouveau, et signalée de
 * nouveau si elle ne l'avait été que comme avertissement (déclencheur alert_level_rise). Un seul message réunit les alertes dues, et
 * il en part un au plus toutes les 5 minutes : une panne générale ne noie pas la deuxième personne.
 * Chaque alerte n'est escaladée qu'une fois par niveau (table alert_escalations, migration 0189).
 * La base ne garde ni l'adresse ni le contenu du message, seulement l'alerte, la date et le canal.
 */
#ifndef MH_ALERTES_ESCALADE_H
#define MH_ALERTES_ESCALADE_H

#include <stddef.h>
#include <stdint.h>

#include <jansson.h>

#include "buf.h"
#include "compat.h"

#define MH_ESCALADE_CLE "alertes:escalade"

enum {
	MH_ESC_DELAI_DEFAUT = 30, /* minutes */
	MH_ESC_DELAI_MIN = 5,
	MH_ESC_DELAI_MAX = 1440,
	MH_ESC_COURRIEL_MAX = 254,
	MH_ESC_WEBHOOK_MAX = 500,
	MH_ESC_PAUSE_MS = 5 * 60 * 1000, /* entre deux messages ; un message réussi est noté en base, il compte aussi après un redémarrage */
	MH_ESC_LOT = 5000,	/* alertes réunies dans un message, au plus ; le reste au message suivant */
	MH_ESC_LIGNES = 10	/* alertes détaillées dans le message ; les autres sont comptées */
};

typedef struct {
	bool enabled;
	int32_t delai_min;
	bool critiques_seules;
	char courriel[MH_ESC_COURRIEL_MAX + 1];
	char webhook[MH_ESC_WEBHOOK_MAX + 1];
} mh_escalade;

typedef enum {
	MH_ESC_OK,
	MH_ESC_REFUS_DELAI,
	MH_ESC_REFUS_COURRIEL,
	MH_ESC_REFUS_WEBHOOK,
	MH_ESC_REFUS_SANS_DESTINATAIRE
} mh_escalade_refus;

/* Éteint, 30 minutes, alertes critiques seulement, aucun destinataire. */
void mh_escalade_defaut(mh_escalade *e);

/* Adresse de courriel que l'envoi saura lire (mh_mailbox_parse, mail.c), seule, sans nom affiché, aucun
 * espace ni caractère de commande, 254 octets au plus. Vide : faux. */
NODISCARD bool mh_escalade_courriel_valide(const char *s);
/* Adresse https:// avec un hôte, sans espace ni caractère de commande, 500 octets au plus. Le texte des
 * alertes ne part pas en clair : http:// n'est accepté que si l'exploitant a permis les adresses de son
 * réseau (`http_permis`, ALERT_WEBHOOK_PRIVE=1). */
NODISCARD bool mh_escalade_webhook_valide(const char *s, bool http_permis);

/* Contrôle d'un réglage (les champs vides sont permis, sauf allumé sans aucun destinataire). */
NODISCARD mh_escalade_refus mh_escalade_valider(const mh_escalade *e, bool http_permis);
/* Phrase du refus, pour la réponse 400. */
const char *mh_escalade_refus_texte(mh_escalade_refus r);

/* Lecture stricte de la valeur en base : faux si illisible ou refusée (*e vaut alors le défaut, éteint). */
NODISCARD bool mh_escalade_lire(const char *txt, size_t n, bool http_permis, mh_escalade *e);
/* Valeur à écrire en base ; nullptr : mémoire. */
NODISCARD json_t *mh_escalade_valeur(const mh_escalade *e);

/* Vrai si l'alerte doit être escaladée maintenant. `age_s` : depuis son ouverture, ou depuis son
 * dernier passage à un niveau plus haut ; `deja` : déjà signalée à ce niveau. */
NODISCARD bool mh_escalade_due(const mh_escalade *e, const char *niveau, bool resolue, bool accusee, bool deja,
			       int64_t age_s);

/* Vrai si un message peut partir à l'instant `maintenant_ms` ; `dernier_ms` : dernier essai d'envoi
 * (0 : aucun). Même horloge monotone pour les deux. */
NODISCARD bool mh_escalade_permis(int64_t dernier_ms, int64_t maintenant_ms);

typedef struct {
	const char *niveau, *source, *base /* nullptr : aucune */, *message;
	int64_t age_s;	  /* depuis l'ouverture */
	int64_t niveau_s; /* depuis le passage à ce niveau (= age_s si elle est née à ce niveau) */
} mh_escalade_alerte;

/* Texte du message pour `n` alertes dues (n ≥ 1), dans l'ordre donné : une ligne d'en-tête,
 * puis MH_ESC_LIGNES alertes au plus, puis le nombre des autres. */
void mh_escalade_texte(const mh_escalade_alerte *v, size_t n, int32_t delai_min, mh_buf *out);

#endif
