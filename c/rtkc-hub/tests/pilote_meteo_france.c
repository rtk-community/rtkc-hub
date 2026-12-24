/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pilote d'essai du module Météo-France (src/meteo_france.c) : refait, avec les MÊMES fonctions du
 * socle, la suite d'un appel du hub (limites, clé lue dans un fichier, requête GET avec l'en-tête
 * « apikey », analyse, état) sans base de données. Commandé par tools/essai_meteo_france.py, qui
 * joue le FAUX serveur sur 127.0.0.1 : jamais d'appel réel. Ne sert qu'aux essais.
 *
 * Commandes (une par ligne sur l'entrée standard) :
 *   reglage PAR_MIN QUOTA_JOUR
 *   appel DECALAGE_S PORT FICHIER_CLE FORMAT   (DECALAGE_S : secondes ajoutées à l'heure pour le
 *                                              suivi des limites, sans toucher à l'âge des données)
 *   reset                                      (état remis à zéro : action de l'administrateur)
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "meteo_france.h"
#include "meteo_http.h"

#include "mh_common.h"

#define MF_MAX ((size_t)24 * 1024 * 1024)

static void date6(int64_t now, char out[24])
{
	int64_t t = now - MH_MF_DATE_RETARD_S;
	t -= t % 360;
	time_t tt = (time_t)t;
	struct tm g;
	gmtime_r(&tt, &g);
	strftime(out, 24, "%Y-%m-%dT%H:%M:00Z", &g);
}

int main(void)
{
	mh_meteo_etat e;
	(void)mh_meteo_etat_de_json(nullptr, &e);
	mh_meteo_limites lim = {.par_min = 1, .quota_jour = 24, .alerte_pct = 80};
	const mh_meteo_cellule cel = {.lat_cd = 4880, .lon_cd = 230, .pas_cd = 10};
	char ligne[600];
	setvbuf(stdout, nullptr, _IOLBF, 0);
	while (fgets(ligne, sizeof ligne, stdin)) {
		unsigned a, b;
		int dec, port;
		char cle_f[400], fmt[16];
		if (sscanf(ligne, "reglage %u %u", &a, &b) == 2) {
			lim.par_min = a;
			lim.quota_jour = b;
			puts("ok");
		} else if (!strncmp(ligne, "reset", 5)) {
			e = (mh_meteo_etat){0};
			puts("ok");
		} else if (sscanf(ligne, "appel %d %d %399s %15s", &dec, &port, cle_f, fmt) == 4) {
			int64_t reel = (int64_t)time(nullptr), now = reel + dec;
			int64_t dans = 0;
			mh_meteo_decision d = mh_meteo_peut_appeler(&e, &lim, now, &dans);
			if (d != MH_METEO_PEUT) {
				static const char *nom[] = {"peut", "debit", "echec", "quota", "suspendue", "limite"};
				printf("decision=%s dans=%" PRId64 " appels=%u\n", nom[d], dans, e.appels_jour);
				continue;
			}
			char cle[MH_CLE_LONG_MAX + 1], ds[24], url[600];
			if (mh_meteo_cle_lire(cle_f, "", cle, sizeof cle) != 0) {
				puts("res=cle_illisible envoye=0");
				continue;
			}
			date6(reel, ds);
			/* l'adresse (ce que « {date6} » donnera dans le socle) : aucune position envoyée */
			snprintf(url, sizeof url, "http://127.0.0.1:%d/public/DPPaquetObs/v2/paquet/stations/infrahoraire-6m?date=%s&format=%s",
				 port, ds, fmt);
			mh_meteo_note_appel(&e, now);
			mh_buf corps;
			mh_buf_init(&corps, MF_MAX);
			int status = 0, retry = -1;
			mh_meteo_issue issue;
			const char *res;
			mh_meteo_obs o = {0};
			char err[96] = "";
			if (mh_meteo_get_ex(url, "apikey", cle, 10, MF_MAX, &status, &retry, &corps) != 0) {
				issue = MH_METEO_ISSUE_RESEAU;
				res = "echec";
			} else if (status != 200) {
				issue = MH_METEO_ISSUE_HTTP;
				res = status == 401 || status == 403 ? "refus" : "echec";
			} else {
				mh_meteo_an an = mh_meteo_france_analyser_cellule(corps.data ? corps.data : "", corps.len, reel, &cel, &o, err,
										 sizeof err);
				issue = an == MH_METEO_AN_OK ? MH_METEO_ISSUE_OK
					: an == MH_METEO_AN_SANS_DONNEE ? MH_METEO_ISSUE_SANS_DONNEE : MH_METEO_ISSUE_REJETEE;
				res = an == MH_METEO_AN_OK ? "ok" : an == MH_METEO_AN_SANS_DONNEE ? "sans_donnee" : "rejetee";
			}
			mh_buf_free(&corps);
			mh_meteo_note_issue(&e, now, issue, status, retry);
			const mh_meteo_module *m = mh_meteo_module_trouver("meteo-france");
			printf("res=%s http=%d p=%s t=%s rh=%s h=%s t_valid=%" PRId64 " licence=%d suspendue=%d attente=%" PRId64 " appels=%u refus=%u\n",
			       res, status, o.a_p ? "1" : "-", o.a_t ? "1" : "-", o.a_rh ? "1" : "-", o.a_h ? "1" : "-", o.t_valid,
			       m && strstr(m->licence, "Météo-France") != nullptr, e.suspendue, e.attente_jusqu > now ? e.attente_jusqu - now : 0,
			       e.appels_jour, e.refus_jour);
			if (o.a_p)
				printf("valeurs p=%.4f t=%.4f rh=%.2f h=%.1f\n", o.p_hpa, o.a_t ? o.t_c : 0.0, o.a_rh ? o.rh_pct : 0.0,
				       o.a_h ? o.h_ref_m : 0.0);
		} else {
			puts("commande inconnue");
		}
	}
	return 0;
}
