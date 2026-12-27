/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Complément du lecteur QC. Les mesures portent sur les fins d'époque reçues
 * par le client de service du Hub, jamais sur une position calculée. */
#ifndef MH_TEMOIN_QC_H
#define MH_TEMOIN_QC_H
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
	uint32_t recues, repetitions, tardives, inversions, autres, lacunes, incompletes;
	int64_t intervalle;
	bool incertain, repete;
} mh_t_comptes;

typedef struct {
	mh_t_comptes c;
	int64_t premier, progression, dernier, precedent, ouvert;
	unsigned pas, candidat, suite, station;
	bool identifie, vu, fragment, reprise;
} mh_temoin;

static inline unsigned mh_t_pas(int64_t dt)
{
	static const unsigned pas[] = {50, 100, 200, 500, 1000, 2000, 5000};
	for (size_t i = 0; i < sizeof pas / sizeof pas[0]; i++)
		if (llabs(dt - pas[i]) <= pas[i] / 10)
			return pas[i];
	return 0;
}

/* now - retard est un temps absolu commun aux constellations, y compris
 * pendant le passage de semaine. Garder l'identité entre les fenêtres QC. */
static inline void mh_t_epoch(mh_temoin *a, unsigned id, int64_t now, int64_t retard, bool suite)
{
	int64_t t = now - retard;
	if (a->reprise) {
		if (a->identifie && (id != a->station || now - a->progression > 90000 || now < a->progression))
			*a = (mh_temoin){0};
		a->reprise = a->fragment = false;
	}
	if (a->identifie && id != a->station) {
		a->c.autres++;
		return;
	}
	if (a->fragment && t != a->ouvert)
		a->c.incompletes++;
	a->fragment = suite;
	a->ouvert = t;
	if (suite)
		return;
	a->c.repete = a->vu && t == a->precedent;
	if (a->c.repete)
		a->c.repetitions++;
	a->vu = true;
	a->precedent = t;
	if (retard < -250 || retard > 3000) {
		a->c.tardives++;
		return;
	}
	if (!a->identifie) {
		a->station = id;
		a->identifie = true;
		a->premier = now;
	} else {
		int64_t dt = t - a->dernier;
		if (dt <= 0) {
			if (dt < 0)
				a->c.inversions++;
			return;
		}
		int64_t intervalle = now - a->progression;
		if (intervalle > a->c.intervalle)
			a->c.intervalle = intervalle;
		unsigned pas = mh_t_pas(dt);
		if (!a->pas) {
			if (!pas || (a->suite && pas != a->candidat))
				a->c.incertain = true;
			a->suite = pas && pas == a->candidat ? a->suite + 1 : 1;
			a->candidat = pas;
			if (pas && a->suite >= 4)
				a->pas = pas;
		} else {
			int64_t n = (dt + a->pas / 2) / a->pas;
			if (n < 1 || n > 12000 || llabs(dt - n * a->pas) > a->pas / 4) {
				a->c.incertain = true;
				a->pas = a->suite = 0;
			} else {
				a->c.lacunes += (uint32_t)(n - 1);
			}
		}
	}
	a->dernier = t;
	a->progression = now;
	a->c.recues++;
}

enum { MH_T_JSON = 448 };
static inline void mh_t_fermer(mh_temoin *a, int64_t now, uint64_t octets, unsigned crc, char *out)
{
	mh_t_comptes *c = &a->c;
	int64_t seuil = a->pas > 400 ? (int64_t)a->pas * 5 / 2 : 1000;
	/* Une correction de la fenêtre précédente ne suffit pas à valider
	 * celle-ci, même aux cadences lentes. Une acquisition tardive ne
	 * permet pas d'estimer les lacunes du début de la fenêtre de 10 s. */
	bool avance = c->recues && now >= a->progression && now - a->progression <= seuil;
	if (c->recues && a->premier > now - 10000 + seuil)
		c->incertain = true;
	const char *etat = !octets ? "silence"
		: !avance && c->repete ? "fige"
		: !avance && c->tardives ? "retard"
		: !avance && !c->recues ? "invalide"
		: !avance || c->lacunes || c->intervalle > seuil ? "pertes"
		: crc || c->tardives || c->inversions || c->autres || c->incompletes ||
		  c->incertain || !a->pas ? "degrade" : "ok";
	char manque[24] = "null", premier[32] = "null", station[12] = "null";
	if (a->pas && !c->incertain && c->recues)
		snprintf(manque, sizeof manque, "%u", c->lacunes);
	if (a->identifie) {
		snprintf(premier, sizeof premier, "%" PRId64, a->premier);
		snprintf(station, sizeof station, "%u", a->station);
	}
	snprintf(out, MH_T_JSON, "{\"etat\":\"%s\",\"premier_ms\":%s,\"id\":%s,\"pas\":%u,"
		 "\"recues\":%u,\"comparees\":0,\"lacunes\":%s,\"repetitions\":%u,\"inversions\":%u,"
		 "\"intervalle_ms\":%" PRId64 ",\"hors_delai\":%u,\"incompletes\":%u,\"station\":%u,\"crc\":%u}",
		 etat, premier, station, a->pas, c->recues, manque, c->repetitions, c->inversions,
		 c->intervalle, c->tardives, c->incompletes, c->autres, crc);
	*c = (mh_t_comptes){0};
}
#endif
