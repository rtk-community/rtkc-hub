/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lecteur extérieur pour tools/controle_rtklib_ssr.py : trames RTCM sur l'entrée, décodées par RTKLIB-EX, corrections
 * SSR écrites en texte. Compilé avec les sources de RTKLIB-EX, qui ne sont pas dans ce dépôt ; jamais livré.
 * Arguments : heure GPS approchée (secondes depuis le 6 janvier 1980), fichier de trace (en-têtes des messages).
 */
#include "rtklib.h"

int main(int argc, char **argv)
{
	static rtcm_t r;
	if (argc != 3 || !init_rtcm(&r))
		return 2;
	double t = atof(argv[1]);
	r.time = r.time_s = gpst2time((int)(t / 604800), fmod(t, 604800));
	traceopen(argv[2]);
	tracelevel(4);
	for (int o; (o = getchar()) != EOF;) {
		(void)input_rtcm3(&r, (uint8_t)o);
		for (int s = 0; s < MAXSAT; s++) {
			ssr_t *x = &r.ssr[s];
			/* RTKLIB ne lève pas « update » pour les biais de phase : leur heure le dit. */
			if (!x->update && !x->t0[5].time)
				continue;
			char id[8];
			int semaine;
			satno2id(s + 1, id);
			printf("%s iode=%d repere=%d", id, x->iode, x->refd);
			for (int k = 0; k < 6; k++)
				printf(" t%d=%.0f/%g/%d", k, x->t0[k].time ? time2gpst(x->t0[k], &semaine) : -1.0, x->udi[k], x->iod[k]);
			printf(" o=%.4f,%.4f,%.4f,%.6f,%.6f,%.6f c=%.4f,%.6f,%.8f hr=%.4f ura=%d lacet=%.6f,%.6f", x->deph[0], x->deph[1],
			       x->deph[2], x->ddeph[0], x->ddeph[1], x->ddeph[2], x->dclk[0], x->dclk[1], x->dclk[2], x->hrclk, x->ura,
			       x->yaw_ang, x->yaw_rate);
			for (int k = 1; k <= MAXCODE; k++) {
				if (x->cbias[k - 1] != 0.0)
					printf(" C%s=%.2f", code2obs((uint8_t)k), x->cbias[k - 1]);
				if (x->pbias[k - 1] != 0.0)
					printf(" P%s=%.4f", code2obs((uint8_t)k), x->pbias[k - 1]);
			}
			putchar('\n');
			x->update = 0;
			x->t0[5].time = 0;
		}
	}
	traceclose();
	free_rtcm(&r);
	return 0;
}

/* Fonctions que RTKLIB demande au programme. */
extern int showmsg(const char *format, ...) { (void)format; return 0; }
extern void settspan(gtime_t debut, gtime_t fin) { (void)debut; (void)fin; }
extern void settime(gtime_t t) { (void)t; }
