/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Observation par le lecteur QC. Une date reçue ne prouve ni la présence
 * de toutes les cellules ni la précision du positionnement. */
#ifndef MH_TEMOIN_QC_H
#define MH_TEMOIN_QC_H
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	uint32_t recues, repetitions, tardives, futures, inversions, autres, lacunes;
	int64_t intervalle, age;
	bool incertain, repete;
} mh_t_comptes;

/* Types suivis : MSM de 1071 à 1137, puis anciens messages de 1001 à 1012. */
enum { MH_T_MSM = 1137 - 1071 + 1, MH_T_TYPES = MH_T_MSM + 12 };

typedef struct {
	mh_t_comptes c;
	int64_t premier, progression, dernier, dernier_alt;
	unsigned pas, candidat, suite, station, alternative, consecutives, provisoires;
	bool identifie, fragment, reprise;
	uint64_t vus[MH_T_TYPES]; /* satellites déjà reçus à la date en cours, par type */
} mh_temoin;

/* Les pas longs sont en secondes entières. Même à 30 s, un intervalle
 * régulier s'apprend sans déduire une interruption des fenêtres vides. */
static inline unsigned mh_t_pas(int64_t dt)
{
	static const unsigned pas[] = {50, 100, 125, 200, 250, 500, 1000, 2000, 2500, 5000};
	for (size_t i = 0; i < sizeof pas / sizeof pas[0]; i++)
		if (llabs(dt - pas[i]) <= pas[i] / 10)
			return pas[i];
	if (dt >= 3000 && dt <= 30000 && dt % 1000 == 0)
		return (unsigned)dt;
	return 0;
}

/* Ne pas déposer des lacunes qui pourraient être un passage durable à
 * une cadence plus lente. Le retour au pas initial confirme le trou. */
static inline void mh_t_cadence(mh_temoin *a, int64_t dt)
{
	unsigned pas = mh_t_pas(dt);
	if (pas && pas == a->candidat) {
		if (a->suite < 5)
			a->suite++;
	} else {
		a->suite = 1;
		a->candidat = pas;
	}
	if (!a->pas) {
		if (pas && a->suite >= 4)
			a->pas = pas;
		return;
	}
	if (pas == a->pas) {
		a->c.lacunes += a->provisoires;
		a->provisoires = 0;
		return;
	}
	if (pas && a->suite >= 5) {
		a->pas = pas;
		a->provisoires = 0;
		a->c.incertain = true;
		return;
	}
	int64_t n = (dt + a->pas / 2) / a->pas;
	if (n < 1 || n > 12000 || llabs(dt - n * a->pas) > a->pas / 4) {
		a->c.incertain = true;
		a->pas = a->provisoires = 0;
	} else if (pas && pas > a->pas) {
		a->provisoires += (unsigned)(n - 1);
	} else {
		a->c.lacunes += (unsigned)(n - 1);
	}
}

/* À une même date, un type de message peut être coupé en plusieurs, mais il ne
 * porte jamais deux fois le même satellite. Rend vrai si `sats` en contient un
 * déjà reçu, et les retient. */
static inline bool mh_t_revenu(mh_temoin *a, unsigned type, uint64_t sats)
{
	uint64_t *vus = &a->vus[type >= 1071 ? type - 1071 : type - 1001 + MH_T_MSM];
	bool revenu = *vus & sats;
	*vus |= sats;
	return revenu;
}

/* Une première observation non vide établit la date. Les autres trames
 * de cette date (y compris une fin vide) ferment le groupe sans le compter
 * deux fois. Une date nouvelle clôt aussi un groupe dont la fin a été filtrée.
 * `type` : 1001 à 1012 ou 1071 à 1137 ; `sats` : un bit par satellite mesuré. */
static inline void mh_t_epoch(mh_temoin *a, unsigned id, unsigned type, uint64_t sats, int64_t now, int64_t retard,
			      bool suite)
{
	int64_t t = now - retard;
	if (a->reprise) {
		if (a->identifie && (id != a->station || now - a->progression > 90000 || now < a->progression))
			*a = (mh_temoin){0};
		a->reprise = a->fragment = false;
	}
	if (a->identifie && id != a->station) {
		a->c.autres++;
		if (!a->consecutives || a->alternative != id || t < a->dernier_alt) {
			a->alternative = id;
			a->consecutives = 1;
		} else if (t > a->dernier_alt && a->consecutives < 4) {
			a->consecutives++;
		}
		a->dernier_alt = t;
		if (a->consecutives < 4 || now - a->progression < (int64_t)a->pas * 2)
			return;
		*a = (mh_temoin){0};
	}
	if (!a->identifie) {
		a->station = id;
		a->identifie = true;
		a->premier = now;
	} else {
		int64_t dt = t - a->dernier;
		if (dt <= 0) {
			/* La suite attendue d'une époque n'est pas une répétition, même en retard. */
			if (dt < 0)
				a->c.inversions++;
			else if (mh_t_revenu(a, type, sats) || !a->fragment) {
				a->c.repetitions++;
				/* Les fragments d'une même époque se suivent de près. */
				a->c.repete = a->c.repete || now - a->progression > 1000;
			}
			if (!dt)
				a->fragment = suite;
			return;
		}
		int64_t intervalle = now - a->progression;
		if (intervalle > a->c.intervalle)
			a->c.intervalle = intervalle;
		mh_t_cadence(a, dt);
	}
	memset(a->vus, 0, sizeof a->vus);
	(void)mh_t_revenu(a, type, sats);
	a->consecutives = 0;
	a->fragment = suite;
	a->dernier = t;
	a->progression = now;
	a->c.repete = false;
	a->c.age = retard;
	a->c.futures += retard < -1500;
	a->c.tardives += retard > 3000;
	a->c.recues++;
}

enum { MH_T_JSON = 448 };
static inline void mh_t_fermer(mh_temoin *a, int64_t now, uint64_t octets, unsigned crc, char *out)
{
	mh_t_comptes *c = &a->c;
	int64_t seuil = a->pas > 400 ? (int64_t)a->pas * 5 / 2 : 1000;
	int64_t age = now - a->progression;
	bool attente = a->identifie && age >= 0 && age <= (a->pas ? seuil : 75000);
	bool partiel = a->premier > now - 10000 + seuil;
	const char *etat;
	if (a->identifie && age < 0)
		etat = "horloge";
	else if (c->repete && (!c->recues || age > seuil) && (a->pas || age > 75000))
		etat = "fige";
	else if (!c->recues) {
		if (crc && octets && !(attente && a->pas))
			etat = "invalide";
		else if (octets && !c->repetitions && (!a->pas || !attente))
			etat = attente ? "mesure" : "inconnu";
		else if (attente)
			etat = a->pas ? "attente" : "mesure";
		else
			etat = octets ? "inconnu" : "silence";
	} else if (c->futures)
		etat = "horloge";
	else if (c->tardives)
		etat = "retard";
	else if (a->provisoires || c->incertain || !a->pas)
		etat = "mesure";
	else if (c->lacunes)
		etat = "pertes";
	else if (crc || c->inversions || c->autres || partiel)
		etat = "degrade";
	else if (age > seuil || c->intervalle > seuil)
		etat = "irregulier";
	else
		etat = "ok";
	char manque[24] = "null", premier[32] = "null", station[12] = "null";
	if (a->pas && !c->incertain && !a->provisoires && c->recues && !partiel)
		snprintf(manque, sizeof manque, "%u", c->lacunes);
	if (a->identifie) {
		snprintf(premier, sizeof premier, "%" PRId64, a->premier);
		snprintf(station, sizeof station, "%u", a->station);
	}
	snprintf(out, MH_T_JSON, "{\"etat\":\"%s\",\"premier_ms\":%s,\"id\":%s,\"pas\":%u,"
		 "\"recues\":%u,\"comparees\":0,\"lacunes\":%s,\"repetitions\":%u,\"inversions\":%u,"
		 "\"intervalle_ms\":%" PRId64 ",\"hors_delai\":%u,\"futures\":%u,\"decalage_ms\":%" PRId64 ","
		 "\"station\":%u,\"crc\":%u}",
		 etat, premier, station, a->pas, c->recues, manque, c->repetitions, c->inversions,
		 c->intervalle, c->tardives, c->futures, c->age, c->autres, crc);
	*c = (mh_t_comptes){0};
}
#endif
