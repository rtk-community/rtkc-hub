/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Banc de choix du moteur WebAssembly (docs/extensions/wasm-moteur.md). Lié à un seul moteur
 * (moteur_*.c) ; mesure, pour ce moteur :
 *   - le temps de chargement d'un module (lecture, validation, instance, fonctions trouvées) ;
 *   - le temps par appel (médiane, p99, p99,9, maximum) d'une règle d'accès et d'un filtre RTCM,
 *     copie de l'entrée et lecture de la sortie comprises ;
 *   - la mémoire par instance (mémoire résidente et adresses réservées, sur 256 instances) ;
 *   - le bac à sable : boucle sans fin, mémoire qui grandit, lecture hors bornes, récursion sans
 *     fin, fonction de l'hôte non donnée ; chaque essai dans un processus fils, tué au bout de
 *     10 s : un moteur qui ne s'arrête pas ou qui plante ne fait pas tomber le banc ;
 *   - un fuzz léger : modules filtre.wasm abîmés au hasard (graine fixe), chacun chargé et
 *     appelé dans un fils ; tout plantage du fils est compté.
 *
 *   banc DOSSIER_DES_MODULES [--appels N] [--mutations N]
 *
 * Sortie : lignes « clé : valeur » lisibles, reprises dans la note.
 */
#include "moteur.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { TAILLE_MAX_MODULE = 1 << 20, INSTANCES_MEMOIRE = 256, DELAI_FILS = 10 };

static const struct bornes bornes_banc = {
	.pages_max = 2,
	.pile = 16 * 1024,
#ifdef BORNE_APPELS
	.instructions = BORNE_APPELS,
#else
	.instructions = 1000000,
#endif
};

struct octets {
	uint8_t *p;
	size_t n;
};

[[nodiscard]] static int lire_fichier(const char *dossier, const char *nom, struct octets *o)
{
	char chemin[4096];
	int k = snprintf(chemin, sizeof chemin, "%s/%s", dossier, nom);
	if (k < 0 || (size_t)k >= sizeof chemin)
		return -1;
	FILE *f = fopen(chemin, "rb");
	if (f == NULL) {
		fprintf(stderr, "%s : %s\n", chemin, strerror(errno));
		return -1;
	}
	o->p = malloc(TAILLE_MAX_MODULE);
	o->n = 0;
	if (o->p == NULL) {
		fclose(f);
		return -1;
	}
	for (;;) {
		size_t lu = fread(o->p + o->n, 1, TAILLE_MAX_MODULE - o->n, f);
		size_t total;
		if (ckd_add(&total, o->n, lu) || total > TAILLE_MAX_MODULE)
			break;
		o->n = total;
		if (lu == 0 || o->n == TAILLE_MAX_MODULE)
			break;
	}
	int erreur = ferror(f) || o->n == TAILLE_MAX_MODULE;
	fclose(f);
	if (erreur) {
		fprintf(stderr, "%s : illisible ou plus grand que %d octets\n", chemin, TAILLE_MAX_MODULE);
		free(o->p);
		return -1;
	}
	return 0;
}

[[nodiscard]] static int64_t maintenant_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

[[nodiscard]] static int comparer(const void *a, const void *b)
{
	int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
	return (x > y) - (x < y);
}

/* Rang « au plus proche » : la valeur sous laquelle se trouvent q pour mille des mesures. */
[[nodiscard]] static int64_t rang(const int64_t *v, size_t n, unsigned pour_mille)
{
	size_t k = (n * pour_mille + 999) / 1000;
	return v[k > 0 ? k - 1 : 0];
}

static void afficher_temps(const char *quoi, int64_t *v, size_t n)
{
	qsort(v, n, sizeof *v, comparer);
	printf("%s : médiane %lld ns, p99 %lld ns, p99,9 %lld ns, max %lld ns (%zu appels)\n", quoi,
	       (long long)rang(v, n, 500), (long long)rang(v, n, 990), (long long)rang(v, n, 999),
	       (long long)v[n - 1], n);
}

/* Pseudo-hasard à graine fixe (xorshift64) : le banc est reproductible. */
static uint64_t graine = 0x9E3779B97F4A7C15u;

[[nodiscard]] static uint32_t hasard(void)
{
	graine ^= graine << 13;
	graine ^= graine >> 7;
	graine ^= graine << 17;
	return (uint32_t)(graine >> 32);
}

[[nodiscard]] static uint32_t crc24q(const uint8_t *p, size_t n)
{
	uint32_t c = 0;
	for (size_t i = 0; i < n; i++) {
		c ^= (uint32_t)p[i] << 16;
		for (int b = 0; b < 8; b++) {
			c <<= 1;
			if (c & 0x1000000u)
				c ^= 0x1864CFBu;
		}
	}
	return c & 0xFFFFFFu;
}

/* Trame RTCM 3 de type « type » et de « contenu » octets (type compris), contenu au hasard,
 * CRC-24Q juste. Rend la longueur totale. */
[[nodiscard]] static size_t trame(uint8_t *t, uint32_t type, size_t contenu)
{
	t[0] = 0xD3;
	t[1] = (uint8_t)((contenu >> 8) & 0x03);
	t[2] = (uint8_t)(contenu & 0xFF);
	for (size_t i = 0; i < contenu; i++)
		t[3 + i] = (uint8_t)hasard();
	t[3] = (uint8_t)(type >> 4);
	t[4] = (uint8_t)(((type & 0x0F) << 4) | (t[4] & 0x0F));
	uint32_t c = crc24q(t, 3 + contenu);
	t[3 + contenu] = (uint8_t)(c >> 16);
	t[4 + contenu] = (uint8_t)(c >> 8);
	t[5 + contenu] = (uint8_t)c;
	return contenu + 6;
}

struct prete {
	struct module *m;
	struct instance *i;
	struct fonction *tampon;
	struct fonction *f;
	uint32_t decalage;
};

[[nodiscard]] static int preparer(const struct octets *o, const char *nom_tampon, const char *nom_f,
				  struct prete *p, char *err, size_t nerr)
{
	memset(p, 0, sizeof *p);
	p->m = module_charger(o->p, o->n, err, nerr);
	if (p->m == NULL)
		return -1;
	p->i = instance_creer(p->m, &bornes_banc, err, nerr);
	if (p->i == NULL) {
		module_liberer(p->m);
		return -2;
	}
	p->f = instance_fonction(p->i, nom_f);
	p->tampon = nom_tampon != NULL ? instance_fonction(p->i, nom_tampon) : NULL;
	if (p->f == NULL || (nom_tampon != NULL && p->tampon == NULL)) {
		snprintf(err, nerr, "fonction exportée introuvable");
		instance_liberer(p->i);
		module_liberer(p->m);
		return -3;
	}
	if (p->tampon != NULL) {
		int32_t d = 0;
		if (instance_appeler(p->i, p->tampon, 0, NULL, &d, err, nerr) != 0) {
			instance_liberer(p->i);
			module_liberer(p->m);
			return -4;
		}
		p->decalage = (uint32_t)d;
	}
	return 0;
}

static void liberer(struct prete *p)
{
	instance_liberer(p->i);
	module_liberer(p->m);
}

/* ---- Règle d'accès ---- */

struct cas_regle {
	const char *compte, *montage, *ip;
	int32_t attendu;
};

static const struct cas_regle cas_regle[] = {
	{ "rover1", "CT01", "192.0.2.10", 1 },
	{ "alice", "PRIVE-LAB", "198.51.100.7", 1 },
	{ "carol", "PRIVE-LAB", "198.51.100.8", 0 },
	{ "revendeur", "CT01", "192.0.2.11", 0 },
	{ "rover2", "CT02", "203.0.113.9", 0 },
	{ "", "CT03", "2001:db8::17", 1 },
};
enum { NB_CAS_REGLE = sizeof cas_regle / sizeof cas_regle[0] };

[[nodiscard]] static int appeler_regle(struct prete *p, const struct cas_regle *c, int32_t *r, char *err,
				       size_t nerr)
{
	size_t lc = strlen(c->compte), lm = strlen(c->montage), li = strlen(c->ip);
	uint8_t *t = instance_adresse(p->i, p->decalage, (uint32_t)(lc + lm + li));
	if (t == NULL) {
		snprintf(err, nerr, "tampon hors de la mémoire du module");
		return -1;
	}
	memcpy(t, c->compte, lc);
	memcpy(t + lc, c->montage, lm);
	memcpy(t + lc + lm, c->ip, li);
	int32_t a[3] = { (int32_t)lc, (int32_t)lm, (int32_t)li };
	return instance_appeler(p->i, p->f, 3, a, r, err, nerr);
}

/* ---- Filtre RTCM ---- */

[[nodiscard]] static int appeler_filtre(struct prete *p, const uint8_t *t, size_t n, uint8_t *sortie,
					int32_t *r, char *err, size_t nerr)
{
	uint8_t *m = instance_adresse(p->i, p->decalage, (uint32_t)n);
	if (m == NULL) {
		snprintf(err, nerr, "tampon hors de la mémoire du module");
		return -1;
	}
	memcpy(m, t, n);
	int32_t a[1] = { (int32_t)n };
	if (instance_appeler(p->i, p->f, 1, a, r, err, nerr) != 0)
		return -1;
	if (*r > 0) {
		/* Comme le caster le fera : la sortie est relue dans les bornes du tampon. */
		uint8_t *s = instance_adresse(p->i, p->decalage, (uint32_t)*r);
		if (s == NULL || *r > 1029) {
			snprintf(err, nerr, "sortie hors bornes");
			return -1;
		}
		memcpy(sortie, s, (size_t)*r);
	}
	return 0;
}

/* La trame rendue doit être une trame RTCM juste (le caster la revérifiera de même). */
[[nodiscard]] static int trame_juste(const uint8_t *t, size_t n)
{
	if (n < 6 || t[0] != 0xD3 || ((size_t)((t[1] & 0x03) << 8 | t[2])) + 6 != n)
		return 0;
	uint32_t c = (uint32_t)t[n - 3] << 16 | (uint32_t)t[n - 2] << 8 | t[n - 1];
	return crc24q(t, n - 3) == c;
}

/* ---- Mémoire ---- */

struct memoire {
	long residente_ko, virtuelle_ko;
};

[[nodiscard]] static struct memoire memoire_processus(void)
{
	struct memoire m = { -1, -1 };
	FILE *f = fopen("/proc/self/statm", "r");
	if (f == NULL)
		return m;
	long taille = 0, res = 0;
	if (fscanf(f, "%ld %ld", &taille, &res) == 2) {
		long page = sysconf(_SC_PAGESIZE) / 1024;
		m.virtuelle_ko = taille * page;
		m.residente_ko = res * page;
	}
	fclose(f);
	return m;
}

/* ---- Mesures ---- */

[[nodiscard]] static int mesurer_chargement(const char *nom, const struct octets *o, const char *f_tampon, const char *f)
{
	enum { REPETITIONS = 300 };
	int64_t complet[REPETITIONS], instance[REPETITIONS];
	char err[256];
	for (int k = 0; k < REPETITIONS; k++) {
		struct prete p;
		int64_t t0 = maintenant_ns();
		if (preparer(o, f_tampon, f, &p, err, sizeof err) != 0) {
			printf("chargement %s : refusé (%s)\n", nom, err);
			return -1;
		}
		complet[k] = maintenant_ns() - t0;
		liberer(&p);
	}
	struct module *m = module_charger(o->p, o->n, err, sizeof err);
	if (m == NULL)
		return -1;
	for (int k = 0; k < REPETITIONS; k++) {
		int64_t t0 = maintenant_ns();
		struct instance *i = instance_creer(m, &bornes_banc, err, sizeof err);
		struct fonction *g = i != NULL ? instance_fonction(i, f) : NULL;
		instance[k] = maintenant_ns() - t0;
		instance_liberer(i);
		if (g == NULL) {
			module_liberer(m);
			return -1;
		}
	}
	module_liberer(m);
	qsort(complet, REPETITIONS, sizeof complet[0], comparer);
	qsort(instance, REPETITIONS, sizeof instance[0], comparer);
	printf("chargement %s (%zu octets) : complet médiane %.1f µs, p99 %.1f µs ; "
	       "instance seule (module déjà lu) médiane %.1f µs\n",
	       nom, o->n, (double)rang(complet, REPETITIONS, 500) / 1000.0,
	       (double)rang(complet, REPETITIONS, 990) / 1000.0, (double)rang(instance, REPETITIONS, 500) / 1000.0);
	return 0;
}

[[nodiscard]] static int mesurer_regle(const struct octets *o, size_t appels)
{
	struct prete p;
	char err[256];
	if (preparer(o, "regle_tampon", "acces", &p, err, sizeof err) != 0) {
		printf("règle : refusée (%s)\n", err);
		return -1;
	}
	for (size_t k = 0; k < NB_CAS_REGLE; k++) {
		int32_t r = -1;
		if (appeler_regle(&p, &cas_regle[k], &r, err, sizeof err) != 0 || r != cas_regle[k].attendu) {
			printf("règle : cas %zu faux (rendu %d, attendu %d, %s)\n", k, r, cas_regle[k].attendu, err);
			liberer(&p);
			return -1;
		}
	}
	int64_t *v = malloc(appels * sizeof *v);
	if (v == NULL) {
		liberer(&p);
		return -1;
	}
	for (size_t k = 0; k < appels; k++) {
		int32_t r;
		int64_t t0 = maintenant_ns();
		int e = appeler_regle(&p, &cas_regle[k % NB_CAS_REGLE], &r, err, sizeof err);
		v[k] = maintenant_ns() - t0;
		if (e != 0 || r != cas_regle[k % NB_CAS_REGLE].attendu) {
			printf("règle : appel %zu faux\n", k);
			free(v);
			liberer(&p);
			return -1;
		}
	}
	afficher_temps("règle d'accès, temps par appel", v, appels);
	free(v);
	liberer(&p);
	return 0;
}

[[nodiscard]] static int mesurer_filtre(const struct octets *o, size_t appels)
{
	struct prete p;
	char err[256];
	if (preparer(o, "filtre_tampon", "filtre", &p, err, sizeof err) != 0) {
		printf("filtre : refusé (%s)\n", err);
		return -1;
	}
	static uint8_t msm[1100], station[64], biais[64], sortie[1100];
	size_t n_msm = trame(msm, 1077, 480);     /* MSM7 GPS, taille courante d'une base réelle */
	size_t n_station = trame(station, 1005, 19);
	size_t n_biais = trame(biais, 1230, 6);
	int32_t r = 0;
	/* Vérifications : passe telle quelle, réécrite (station 4000, CRC juste), retirée,
	 * refusée (CRC faux). */
	if (appeler_filtre(&p, msm, n_msm, sortie, &r, err, sizeof err) != 0 || (size_t)r != n_msm ||
	    memcmp(sortie, msm, n_msm) != 0 ||
	    appeler_filtre(&p, station, n_station, sortie, &r, err, sizeof err) != 0 || (size_t)r != n_station ||
	    !trame_juste(sortie, n_station) || (((sortie[4] & 0x0F) << 8) | sortie[5]) != 4000 ||
	    appeler_filtre(&p, biais, n_biais, sortie, &r, err, sizeof err) != 0 || r != 0) {
		printf("filtre : résultat faux (%d, %s)\n", r, err);
		liberer(&p);
		return -1;
	}
	msm[10] ^= 1;
	if (appeler_filtre(&p, msm, n_msm, sortie, &r, err, sizeof err) != 0 || r != -1) {
		printf("filtre : trame abîmée acceptée\n");
		liberer(&p);
		return -1;
	}
	msm[10] ^= 1;
	/* Plus petit plafond qui laisse passer la trame MSM7 (recherche par moitiés) : ordre de
	 * grandeur du réglage à donner au caster. */
	int32_t bas = 1, haut = bornes_banc.instructions;
	while (bas < haut) {
		int32_t milieu = bas + (haut - bas) / 2;
		instance_regler_plafond(p.i, milieu);
		if (appeler_filtre(&p, msm, n_msm, sortie, &r, err, sizeof err) == 0)
			haut = milieu;
		else
			bas = milieu + 1;
	}
	instance_regler_plafond(p.i, bornes_banc.instructions);
	printf("filtre, plus petit plafond par appel qui laisse passer la trame MSM7 : %d\n", bas);
	int64_t *v = malloc(appels * sizeof *v);
	if (v == NULL) {
		liberer(&p);
		return -1;
	}
	for (int passe = 0; passe < 2; passe++) {
		const uint8_t *t = passe == 0 ? msm : station;
		size_t n = passe == 0 ? n_msm : n_station;
		for (size_t k = 0; k < appels; k++) {
			int64_t t0 = maintenant_ns();
			int e = appeler_filtre(&p, t, n, sortie, &r, err, sizeof err);
			v[k] = maintenant_ns() - t0;
			if (e != 0 || (size_t)r != n) {
				printf("filtre : appel %zu faux (%s)\n", k, err);
				free(v);
				liberer(&p);
				return -1;
			}
		}
		afficher_temps(passe == 0 ? "filtre, trame MSM7 de 486 octets, temps par appel" :
					    "filtre, trame 1005 de 25 octets réécrite, temps par appel",
			       v, appels);
	}
	free(v);
	liberer(&p);
	return 0;
}

[[nodiscard]] static int mesurer_memoire(const struct octets *o)
{
	char err[256];
	struct module *m = module_charger(o->p, o->n, err, sizeof err);
	if (m == NULL)
		return -1;
	static struct instance *inst[INSTANCES_MEMOIRE];
	static uint8_t msm[1100], sortie[1100];
	size_t n_msm = trame(msm, 1077, 480);
	struct memoire avant = memoire_processus();
	for (int k = 0; k < INSTANCES_MEMOIRE; k++) {
		inst[k] = instance_creer(m, &bornes_banc, err, sizeof err);
		if (inst[k] == NULL) {
			printf("mémoire : instance %d refusée (%s)\n", k, err);
			return -1;
		}
		/* Chaque instance sert une fois : pages touchées comme en service. */
		struct prete p = { .m = m, .i = inst[k] };
		p.tampon = instance_fonction(inst[k], "filtre_tampon");
		p.f = instance_fonction(inst[k], "filtre");
		int32_t d = 0, r = 0;
		if (p.tampon == NULL || p.f == NULL ||
		    instance_appeler(inst[k], p.tampon, 0, NULL, &d, err, sizeof err) != 0)
			return -1;
		p.decalage = (uint32_t)d;
		if (appeler_filtre(&p, msm, n_msm, sortie, &r, err, sizeof err) != 0)
			return -1;
	}
	struct memoire apres = memoire_processus();
	for (int k = 0; k < INSTANCES_MEMOIRE; k++)
		instance_liberer(inst[k]);
	module_liberer(m);
	printf("mémoire par instance du filtre (sur %d, après un appel chacune) : résidente %.1f Kio, "
	       "adresses réservées %.1f Kio\n",
	       INSTANCES_MEMOIRE, (double)(apres.residente_ko - avant.residente_ko) / INSTANCES_MEMOIRE,
	       (double)(apres.virtuelle_ko - avant.virtuelle_ko) / INSTANCES_MEMOIRE);
	return 0;
}

#ifndef SANS_BAC_A_SABLE
/* ---- Bac à sable : chaque essai dans un fils ---- */

typedef int (*essai_fils)(const struct octets *o, char *texte, size_t ntexte);

/* Rend 1 si l'essai montre un défaut du bac à sable : plantage du fils, ou appel non arrêté
 * par un moteur qui promet de borner le temps (moteur_borne_le_temps). */
[[nodiscard]] static int dans_un_fils(const char *nom, essai_fils essai, const struct octets *o)
{
	int tube[2];
	if (pipe(tube) != 0) {
		printf("%s : tube impossible\n", nom);
		return 1;
	}
	fflush(stdout);
	int64_t t0 = maintenant_ns();
	pid_t pid = fork();
	if (pid < 0) {
		printf("%s : fork impossible\n", nom);
		close(tube[0]);
		close(tube[1]);
		return 1;
	}
	if (pid == 0) {
		close(tube[0]);
		alarm(DELAI_FILS);
		char texte[512] = "";
		int code = essai(o, texte, sizeof texte);
		ssize_t ecrit = write(tube[1], texte, strlen(texte));
		(void)ecrit;
		_exit(code);
	}
	close(tube[1]);
	char texte[512];
	size_t n = 0;
	for (;;) {
		ssize_t lu = read(tube[0], texte + n, sizeof texte - 1 - n);
		if (lu <= 0)
			break;
		n += (size_t)lu;
		if (n == sizeof texte - 1)
			break;
	}
	texte[n] = '\0';
	close(tube[0]);
	int etat = 0;
	while (waitpid(pid, &etat, 0) < 0 && errno == EINTR)
		;
	double ms = (double)(maintenant_ns() - t0) / 1e6;
	if (WIFSIGNALED(etat) && WTERMSIG(etat) == SIGALRM) {
		printf("%s : NON ARRÊTÉ par le moteur, fils tué par l'hôte au bout de %d s%s\n", nom, DELAI_FILS,
		       moteur_borne_le_temps() ? " : ÉCHEC" : " (attendu : ce moteur ne borne pas le temps)");
		return moteur_borne_le_temps();
	}
	if (WIFSIGNALED(etat)) {
		printf("%s : PLANTAGE du fils (signal %d) après %.1f ms : ÉCHEC\n", nom, WTERMSIG(etat), ms);
		return 1;
	}
	printf("%s : %s (%.1f ms)\n", nom, texte, ms);
	return 0;
}

[[nodiscard]] static int essai_appel(const struct octets *o, const char *f, int nargs, int32_t arg, char *texte,
				     size_t nt)
{
	struct prete p;
	char err[256] = "";
	int e = preparer(o, NULL, f, &p, err, sizeof err);
	if (e != 0) {
		snprintf(texte, nt, "refusé avant l'appel (%s)", err);
		return 0;
	}
	int32_t r = 0;
	int64_t t0 = maintenant_ns();
	int a = instance_appeler(p.i, p.f, nargs, &arg, &r, err, sizeof err);
	double ms = (double)(maintenant_ns() - t0) / 1e6;
	if (a != 0)
		snprintf(texte, nt, "arrêté par le moteur au bout de %.2f ms (« %s »)", ms, err);
	else
		snprintf(texte, nt, "terminé en %.2f ms, rendu %d", ms, r);
	liberer(&p);
	return 0;
}

[[nodiscard]] static int essai_boucle(const struct octets *o, char *t, size_t nt)
{
	return essai_appel(o, "boucle", 1, 1, t, nt);
}

[[nodiscard]] static int essai_boucle_appels(const struct octets *o, char *t, size_t nt)
{
	return essai_appel(o, "boucle_appels", 1, 1, t, nt);
}

[[nodiscard]] static int essai_profond(const struct octets *o, char *t, size_t nt)
{
	return essai_appel(o, "profond", 1, 0, t, nt);
}

[[nodiscard]] static int essai_lire(const struct octets *o, char *t, size_t nt)
{
	return essai_appel(o, "lire", 1, (int32_t)0x7FFFFFF0, t, nt);
}

[[nodiscard]] static int essai_grandir(const struct octets *o, char *t, size_t nt)
{
	struct prete p;
	char err[256] = "";
	if (preparer(o, NULL, "grandir", &p, err, sizeof err) != 0) {
		snprintf(t, nt, "refusé avant l'appel (%s)", err);
		return 0;
	}
	struct memoire avant = memoire_processus();
	int32_t arg = 1000, r = 0;
	if (instance_appeler(p.i, p.f, 1, &arg, &r, err, sizeof err) != 0) {
		snprintf(t, nt, "arrêté par le moteur en écrivant le dernier octet des pages obtenues (« %s »)", err);
		liberer(&p);
		return 0;
	}
	/* Les pages « obtenues » sont-elles vraiment là ? Dernier octet de la dernière page. */
	uint32_t fin = (1u + (uint32_t)r) * 65536u - 1u;
	uint8_t *dernier = instance_adresse(p.i, fin, 1);
	struct memoire apres = memoire_processus();
	snprintf(t, nt,
		 "1000 pages demandées, %d obtenues (plafond %u pages en tout, 1 au départ) ; dernier octet "
		 "annoncé %s ; adresses réservées +%ld Kio",
		 r, bornes_banc.pages_max, dernier != NULL ? "accessible" : "HORS de la mémoire réelle",
		 apres.virtuelle_ko - avant.virtuelle_ko);
	liberer(&p);
	return 0;
}

static const struct octets *evasion;

[[nodiscard]] static int essai_evasion(const struct octets *o, char *t, size_t nt)
{
	(void)o;
	return essai_appel(evasion, "evasion", 0, 0, t, nt);
}

[[nodiscard]] static int essai_malforme(const struct octets *o, char *t, size_t nt)
{
	char err[256] = "";
	struct octets tronque = { o->p, o->n / 2 };
	struct module *m = module_charger(tronque.p, tronque.n, err, sizeof err);
	if (m != NULL) {
		module_liberer(m);
		snprintf(t, nt, "module tronqué ACCEPTÉ");
	} else {
		snprintf(t, nt, "module tronqué refusé (« %s »)", err);
	}
	return 0;
}

/* ---- Fuzz léger ---- */

static const struct octets *a_muter;
static size_t mutation_courante;

[[nodiscard]] static int essai_mutation(const struct octets *o, char *t, size_t nt)
{
	(void)o;
	(void)t;
	(void)nt;
	uint8_t *copie = malloc(a_muter->n);
	if (copie == NULL)
		return 20;
	memcpy(copie, a_muter->p, a_muter->n);
	graine = 0x2545F4914F6CDD1Du ^ (mutation_courante * 0x9E3779B97F4A7C15u);
	(void)hasard();
	int changes = 1 + (int)(hasard() % 4);
	for (int k = 0; k < changes; k++)
		copie[hasard() % a_muter->n] = (uint8_t)hasard();
	struct octets m = { copie, a_muter->n };
	struct prete p;
	char err[256];
	int e = preparer(&m, "filtre_tampon", "filtre", &p, err, sizeof err);
	if (e == -1)
		return 10;
	if (e == -2)
		return 11;
	if (e == -3)
		return 12;
	if (e != 0)
		return 14;
	static uint8_t msm[1100], sortie[1100];
	size_t n_msm = trame(msm, 1077, 480);
	int32_t r = 0;
	int code = appeler_filtre(&p, msm, n_msm, sortie, &r, err, sizeof err) != 0 ? 13 : 0;
	liberer(&p);
	free(copie);
	return code;
}

/* Rend 1 sur un plantage, ou sur un fils non arrêté par un moteur qui borne le temps. */
[[nodiscard]] static int fuzz(const struct octets *filtre, size_t mutations)
{
	/* 0 appel fini, 1 refus à la lecture, 2 refus à l'instance, 3 fonction introuvable ou non
	 * compilable, 4 piège dans le filtre, 5 plantage, 6 piège dans filtre_tampon, 7 autre */
	size_t compte[8] = { 0 };
	size_t delai = 0;
	a_muter = filtre;
	int64_t t0 = maintenant_ns();
	for (size_t k = 0; k < mutations; k++) {
		mutation_courante = k;
		fflush(stdout);
		pid_t pid = fork();
		if (pid < 0)
			break;
		if (pid == 0) {
			alarm(DELAI_FILS);
			char t[8];
			_exit(essai_mutation(NULL, t, sizeof t));
		}
		int etat = 0;
		while (waitpid(pid, &etat, 0) < 0 && errno == EINTR)
			;
		if (WIFSIGNALED(etat)) {
			if (WTERMSIG(etat) == SIGALRM)
				delai++;
			else
				compte[5]++;
			printf("fuzz : mutation %zu : fils arrêté par le signal %d\n", k, WTERMSIG(etat));
			continue;
		}
		int c = WEXITSTATUS(etat);
		compte[c == 0 ? 0 : c == 10 ? 1 : c == 11 ? 2 : c == 12 ? 3 : c == 13 ? 4 : c == 14 ? 6 : 7]++;
	}
	printf("fuzz léger (%zu mutations de filtre.wasm, %.1f s) : %zu refusées à la lecture, %zu refusées à "
	       "l'instance, %zu fonction introuvable ou refusée à la compilation, %zu pièges (tampon), %zu "
	       "pièges (filtre), %zu appels finis, %zu autres, %zu PLANTAGES, %zu NON ARRÊTÉES\n",
	       mutations, (double)(maintenant_ns() - t0) / 1e9, compte[1], compte[2], compte[3], compte[6],
	       compte[4], compte[0], compte[7], compte[5], delai);
	return compte[5] > 0 || (delai > 0 && moteur_borne_le_temps());
}
#endif

int main(int argc, char **argv) /* nodiscard: non, point d'entrée du programme */
{
	size_t appels = 200000, mutations = 2000, bac_a_sable = 1;
	if (argc < 2) {
		fprintf(stderr, "utilisation : %s DOSSIER_DES_MODULES [--appels N] [--mutations N] [--bac-a-sable 0|1]\n",
			argv[0]);
		return 2;
	}
	for (int k = 2; k + 1 < argc; k += 2) {
		char *fin;
		unsigned long long v = strtoull(argv[k + 1], &fin, 10);
		if (*fin != '\0' || v > 100000000)
			return 2;
		if (strcmp(argv[k], "--bac-a-sable") == 0 && v <= 1)
			bac_a_sable = (size_t)v;
		else if (v == 0)
			return 2;
		else if (strcmp(argv[k], "--appels") == 0)
			appels = (size_t)v;
		else if (strcmp(argv[k], "--mutations") == 0)
			mutations = (size_t)v;
		else
			return 2;
	}
	struct octets regle, filtre, hostile, evas;
	if (lire_fichier(argv[1], "regle.wasm", &regle) != 0 || lire_fichier(argv[1], "filtre.wasm", &filtre) != 0 ||
	    lire_fichier(argv[1], "hostile.wasm", &hostile) != 0 || lire_fichier(argv[1], "evasion.wasm", &evas) != 0)
		return 1;
#ifndef SANS_BAC_A_SABLE
	evasion = &evas;
#endif
	if (moteur_demarrer() != 0) {
		fprintf(stderr, "moteur : démarrage impossible\n");
		return 1;
	}
	printf("== moteur : %s\n", moteur_nom());
	printf("plafond de temps par appel : %s ; bornes du banc : %u pages, pile %u octets, plafond %d\n",
	       moteur_plafond(), bornes_banc.pages_max, bornes_banc.pile, bornes_banc.instructions);
	int64_t t[1000];
	for (int k = 0; k < 1000; k++) {
		int64_t t0 = maintenant_ns();
		t[k] = maintenant_ns() - t0;
	}
	qsort(t, 1000, sizeof t[0], comparer);
	printf("coût de la mesure elle-même (deux lectures d'horloge) : médiane %lld ns\n", (long long)t[500]);
	int echec = 0;
	echec |= mesurer_chargement("regle.wasm", &regle, "regle_tampon", "acces") != 0;
	echec |= mesurer_chargement("filtre.wasm", &filtre, "filtre_tampon", "filtre") != 0;
	echec |= mesurer_regle(&regle, appels) != 0;
	echec |= mesurer_filtre(&filtre, appels) != 0;
	echec |= mesurer_memoire(&filtre) != 0;
#ifndef SANS_BAC_A_SABLE
	if (bac_a_sable) {
		int defaut = 0;
		defaut |= dans_un_fils("bac à sable, boucle sans fin sans appel", essai_boucle, &hostile);
		defaut |= dans_un_fils("bac à sable, boucle sans fin avec appels", essai_boucle_appels, &hostile);
		defaut |= dans_un_fils("bac à sable, récursion sans fin", essai_profond, &hostile);
		defaut |= dans_un_fils("bac à sable, lecture hors de la mémoire du module", essai_lire, &hostile);
		defaut |= dans_un_fils("bac à sable, mémoire qui grandit", essai_grandir, &hostile);
		defaut |= dans_un_fils("bac à sable, fonction de l'hôte non donnée (env.ouvrir)", essai_evasion,
				       &hostile);
		defaut |= dans_un_fils("bac à sable, module tronqué", essai_malforme, &filtre);
		defaut |= fuzz(&filtre, mutations);
		if (defaut)
			printf("ÉCHEC : défaut du bac à sable (voir plus haut)\n");
		echec |= defaut;
	}
#else
	(void)mutations;
	(void)bac_a_sable;
#endif
	moteur_arreter();
	free(regle.p);
	free(filtre.p);
	free(hostile.p);
	free(evas.p);
	if (echec)
		printf("ÉCHEC (voir plus haut)\n");
	return echec ? 1 : 0;
}
