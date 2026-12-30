/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Date d'un journal RTCM 3 déposé par un rover. Les observations MSM ne portent que l'heure dans la
 * semaine : la semaine vient de la date donnée avec la demande, sinon de ce que le journal en dit
 * (éphémérides 1019, 1042, 1044, 1045, 1046 ; messages datés 1013 et 1029), sinon elle est supposée
 * la dernière écoulée. Propre au hub C (le Rust prend toujours la plus proche d'aujourd'hui).
 */
#ifndef MH_PPK_DATE_H
#define MH_PPK_DATE_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_time.h"

typedef enum { MH_PPK_SUPPOSEE = 0, MH_PPK_JOURNAL, MH_PPK_DEMANDE } mh_ppk_source;

typedef struct {
	double debut_unix;    /* première observation */
	mh_ppk_source source; /* d'où vient la semaine */
	/* Les messages du journal n'admettent que cette semaine, y compris quand la date est aussi demandée. */
	bool confirmee;
	/* Journal enregistré autour du changement de semaine : deux semaines restent possibles, celle-ci et
	 * celle d'avant. */
	bool deux_semaines;
	/* Alors, dates vraiment essayées (première observation), dans l'ordre. */
	double essayees[2];
	size_t n_essayees;
} mh_ppk_date;

/* AAAA-MM-JJ : midi UTC de ce jour ; faux si la date n'existe pas ou n'a pas cette forme (*forme). */
NODISCARD bool mh_date_jour(const char *v, ge_epoch *out, bool *forme);
/* Paramètre « near » d'une demande : AAAA-MM-JJ ou secondes Unix. 0, ou -1 et la raison. */
NODISCARD int mh_ppk_near(const char *v, size_t n, double now_s, double *out, char *err, size_t el);
/* 0, ou -1 et la raison (mémoire ; date demandée contraire au journal). */
NODISCARD int mh_ppk_dater(const uint8_t *b, size_t n, double now_s, bool a_near, double near_s, mh_ppk_date *out,
			   char *err, size_t el);
/* « demande », « journal », « supposée » (résumé du calcul : champ date.source). */
const char *mh_ppk_source_nom(mh_ppk_source s);
/* Jour UTC, AAAA-MM-JJ. */
const char *mh_ppk_jour(double unix_s, char o[16]);
/* Ajoute à une erreur la date retenue, ou les deux dates essayées, et leur source. */
void mh_ppk_dire_date(const mh_ppk_date *d, char *err, size_t el);
/* Faux si les distances mesurées aux satellites ne désignent pas un même point avec les éphémérides de cette
 * date, sur la majorité d'époques prises dans tout le journal ; la distance à la base n'y change rien.
 * `depart` : point de départ du calcul. *vue faux : jamais assez de satellites pour en juger. */
NODISCARD bool mh_ppk_date_plausible(const ge_epoch_obs *e, size_t n, const ge_nav_store *nav, const double depart[3],
				     bool *vue);

#endif
