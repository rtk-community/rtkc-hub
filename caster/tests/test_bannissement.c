// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du bannissement progressif et du compte des sessions par compte (extensions,
// docs/extensions/acces.md). L'heure est donnée : aucun essai n'attend.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#include "acces/bannissement.h"
#include "acces/sessions.h"
#include "harnais.h"

static const struct ban_reglage DEFAUT = {.echecs = 5, .fenetre = 60, .premiere = 60, .maximum = 3600};

[[nodiscard]] static struct adresse ip(const char *t)
{
	struct adresse a;
	if (!adresse_lire(t, &a)) {
		ECHEC("adresse d'essai illisible");
	}
	return a;
}

// Heures des essais en secondes (MS : en millisecondes, l'unité de l'interface).
#define MS(t) ((int64_t)(t) * 1000)

[[nodiscard]] static int64_t ban_ech(struct bannissement *b, const struct adresse *a, int64_t t_ms)
{
	return ban_echec(b, a, t_ms);
}

// `n` échecs à l'instant t (secondes) ; rend la durée du dernier.
[[nodiscard]] static int64_t echecs(struct bannissement *b, const char *a, int n, int64_t t)
{
	struct adresse x = ip(a);
	int64_t d = 0;
	for (int k = 0; k < n; k++) {
		d = ban_echec(b, &x, MS(t));
	}
	return d;
}

[[nodiscard]] static bool banni(const struct bannissement *b, const char *a, int64_t t)
{
	struct adresse x = ip(a);
	return ban_actif(b, &x, MS(t), nullptr);
}

static void essai_seuil_et_fenetre(void)
{
	struct bannissement b;
	VERIFIE(ban_init(&b, 64, 1000, &DEFAUT));
	int64_t t = 1000;
	// 4 échecs : rien ; le 5ᵉ dans la minute : 60 s.
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.1", 4, t), 0);
	VERIFIE(!banni(&b, "192.0.2.1", t));
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.1", 1, t + 59), 60);
	VERIFIE(banni(&b, "192.0.2.1", t + 59));
	VERIFIE(banni(&b, "192.0.2.1", t + 59 + 59));
	VERIFIE(!banni(&b, "192.0.2.1", t + 59 + 60));
	VERIFIE(!banni(&b, "192.0.2.2", t + 59)); // une autre adresse
	// Fenêtre : 4 échecs, puis le 5ᵉ 60 s après le premier : compté dans une nouvelle fenêtre.
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.3", 4, t), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.3", 1, t + 60), 0);
	VERIFIE(!banni(&b, "192.0.2.3", t + 60));
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.3", 4, t + 61), 60); // 1 + 4 dans la nouvelle fenêtre
	// Échecs pendant un bannissement : sans effet (pas de prolongation).
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.3", 10, t + 62), 0);
	VERIFIE(!banni(&b, "192.0.2.3", t + 61 + 60));
	ban_liberer(&b);
}

// Durée à la milliseconde : un bannissement prononcé à x,9 s dure jusqu'à x,9 + durée, pas
// jusqu'à la seconde entière suivante (une horloge en secondes l'aurait raccourci de 0,9 s).
static void essai_sous_la_seconde(void)
{
	struct ban_reglage r = {.echecs = 1, .fenetre = 60, .premiere = 2, .maximum = 4};
	struct bannissement b;
	VERIFIE(ban_init(&b, 64, 100, &r));
	struct adresse x = ip("192.0.2.50");
	int64_t t0 = 10900; // 10,9 s
	VERIFIE_ENTIERS(ban_echec(&b, &x, t0), 2);
	int64_t fin = 0;
	VERIFIE(ban_actif(&b, &x, t0 + 1100, &fin)); // 12,0 s : encore 0,8 s
	VERIFIE_ENTIERS(fin, t0 + 2000);
	VERIFIE(ban_actif(&b, &x, t0 + 1999, nullptr));
	VERIFIE(!ban_actif(&b, &x, t0 + 2000, nullptr));
	// Fenêtre à la milliseconde aussi : 2 échecs à 59,999 s d'écart comptent ensemble.
	struct ban_reglage deux = {.echecs = 2, .fenetre = 60, .premiere = 2, .maximum = 4};
	ban_regler(&b, &deux);
	struct adresse y = ip("192.0.2.51");
	VERIFIE_ENTIERS(ban_echec(&b, &y, 500), 0);
	VERIFIE_ENTIERS(ban_echec(&b, &y, 500 + 59999), 2);
	struct adresse z = ip("192.0.2.52");
	VERIFIE_ENTIERS(ban_echec(&b, &z, 500), 0);
	VERIFIE_ENTIERS(ban_echec(&b, &z, 500 + 60000), 0); // nouvelle fenêtre
	ban_liberer(&b);
}

static void essai_progression(void)
{
	struct bannissement b;
	VERIFIE(ban_init(&b, 64, 1000, &DEFAUT));
	int64_t t = 5000;
	int64_t attendu[] = {60, 120, 240, 480, 960, 1920, 3600, 3600};
	for (size_t k = 0; k < sizeof attendu / sizeof attendu[0]; k++) {
		int64_t d = echecs(&b, "198.51.100.7", 5, t);
		VERIFIE_ENTIERS(d, attendu[k]);
		VERIFIE(banni(&b, "198.51.100.7", t + d - 1));
		VERIFIE(!banni(&b, "198.51.100.7", t + d));
		t += d + 1;
	}
	// Un jour sans échec après la fin du dernier : retour à la première durée.
	t += BAN_OUBLI_S;
	VERIFIE_ENTIERS(echecs(&b, "198.51.100.7", 5, t), 60);
	ban_liberer(&b);
}

static void essai_ipv6_et_mappee(void)
{
	struct bannissement b;
	VERIFIE(ban_init(&b, 64, 1000, &DEFAUT));
	int64_t t = 100;
	// Une adresse IPv6 compte pour son /64 : changer les 64 bits de fin ne sert à rien.
	struct adresse a[5] = {ip("2001:db8:1:2::1"), ip("2001:db8:1:2::2"), ip("2001:db8:1:2:ffff::3"),
			       ip("2001:db8:1:2:aaaa:bbbb:cccc:dddd"), ip("2001:db8:1:2::5")};
	int64_t d = 0;
	for (size_t k = 0; k < 5; k++) {
		d = ban_echec(&b, &a[k], MS(t));
	}
	VERIFIE_ENTIERS(d, 60);
	VERIFIE(banni(&b, "2001:db8:1:2::99", t));
	VERIFIE(!banni(&b, "2001:db8:1:3::1", t));
	// IPv4 vue en IPv6 : la même que l'IPv4.
	VERIFIE_ENTIERS(echecs(&b, "::ffff:192.0.2.9", 5, t), 60);
	VERIFIE(banni(&b, "192.0.2.9", t));
	VERIFIE(!banni(&b, "192.0.2.10", t));
	ban_liberer(&b);
}

static void essai_desactive_et_reglage(void)
{
	struct ban_reglage aucun = DEFAUT;
	aucun.echecs = 0;
	struct bannissement b;
	VERIFIE(ban_init(&b, 64, 1000, &aucun));
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.1", 100, 10), 0);
	VERIFIE(!banni(&b, "192.0.2.1", 10));
	VERIFIE_ENTIERS(b.nb, 0);
	// Activé au rechargement, puis désactivé : tout est oublié.
	ban_regler(&b, &DEFAUT);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.1", 5, 10), 60);
	VERIFIE(banni(&b, "192.0.2.1", 11));
	struct ban_reglage court = {.echecs = 2, .fenetre = 10, .premiere = 5, .maximum = 8};
	ban_regler(&b, &court); // le bannissement en cours garde sa fin
	VERIFIE(banni(&b, "192.0.2.1", 69));
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.2", 2, 10), 5);
	ban_regler(&b, &aucun);
	VERIFIE(!banni(&b, "192.0.2.1", 11));
	VERIFIE_ENTIERS(b.nb, 0);
	ban_liberer(&b);
}

static void essai_purge_et_table_pleine(void)
{
	struct bannissement b;
	VERIFIE(ban_init(&b, 16, 3, &DEFAUT));
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.1", 1, 0), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.2", 5, 0), 60);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.3", 1, 1), 0);
	VERIFIE_ENTIERS(b.nb, 3);
	// Pleine, rien de périmé : une adresse non bannie (ici .1, sans bannissement passé et au
	// dernier échec le plus ancien) est oubliée ; la nouvelle est suivie (pas d'ouverture par
	// défaut quand la table se remplit).
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.4", 5, 10), 60);
	VERIFIE(!ban_plein(&b));
	VERIFIE_ENTIERS(b.nb, 3);
	VERIFIE(banni(&b, "192.0.2.2", 10)); // la bannie n'est jamais oubliée
	VERIFIE(banni(&b, "192.0.2.4", 10));
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.3", 4, 11), 60); // .3 gardée : ses échecs comptent toujours
	// Toutes bannies : un échec de plus n'est pas suivi, et c'est signalé.
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.5", 5, 12), 0);
	VERIFIE(ban_plein(&b));
	VERIFIE(!ban_plein(&b));
	VERIFIE(!banni(&b, "192.0.2.5", 12));
	// Purge : les adresses bannies une fois sont gardées un jour (durée doublée ensuite).
	ban_purger(&b, MS(12 + 3600));
	VERIFIE_ENTIERS(b.nb, 3);
	ban_purger(&b, MS(80 + BAN_OUBLI_S));
	VERIFIE_ENTIERS(b.nb, 0);
	ban_liberer(&b);

	// Âge seul : l'adresse la moins récemment active est oubliée, bannie autrefois ou non.
	VERIFIE(ban_init(&b, 16, 2, &DEFAUT));
	VERIFIE_ENTIERS(echecs(&b, "198.51.100.5", 5, 0), 60);
	VERIFIE_ENTIERS(echecs(&b, "198.51.100.6", 1, 90), 0);
	VERIFIE_ENTIERS(echecs(&b, "198.51.100.7", 1, 100), 0); // .5 (activité la plus ancienne) oubliée
	VERIFIE_ENTIERS(echecs(&b, "198.51.100.6", 4, 101), 60);  // .6 gardée : ses 5 échecs comptent
	VERIFIE_ENTIERS(echecs(&b, "198.51.100.5", 5, 102), 60);  // .5 oubliée : première durée
	ban_liberer(&b);
	// Une adresse bannie n'est jamais oubliée, même la plus ancienne : elle repasse en fin.
	VERIFIE(ban_init(&b, 16, 2, &DEFAUT));
	VERIFIE_ENTIERS(echecs(&b, "198.51.100.8", 5, 0), 60);
	VERIFIE_ENTIERS(echecs(&b, "198.51.100.9", 1, 10), 0);
	VERIFIE_ENTIERS(echecs(&b, "198.51.100.10", 1, 20), 0); // .9 oubliée, pas serveur d’essai (bannie)
	VERIFIE(banni(&b, "198.51.100.8", 20));
	VERIFIE_ENTIERS(echecs(&b, "198.51.100.9", 4, 21), 0); // .9 repartie de zéro
	ban_liberer(&b);
}

// Contournement relevé en relecture : table remplie d'adresses bannies une fois (bannissement
// fini), puis deux adresses d'attaquant qui alternent 4 essais chacune. Avec une éviction qui
// préférait les adresses jamais bannies, elles s'évinçaient l'une l'autre sans fin : 0
// bannissement. Par l'âge, ce sont les anciennes qui partent : l'attaquant est banni.
static void essai_eviction_contournement(void)
{
	struct bannissement b;
	enum { MAX = 4096 };
	VERIFIE(ban_init(&b, 1024, MAX, &DEFAUT));
	int64_t t = MS(1000);
	for (unsigned k = 0; k < MAX - 1; k++) {
		struct adresse x = {.famille = AF_INET, .octets = {10, 0, (unsigned char)(k >> 8), (unsigned char)k}};
		for (int i = 0; i < 5; i++) {
			(void)ban_ech(&b, &x, t);
		}
	}
	VERIFIE_ENTIERS(b.nb, MAX - 1);
	t += MS(61); // leurs bannissements (60 s) sont finis
	struct adresse a = ip("198.51.100.1");
	struct adresse d = ip("198.51.100.2");
	long bans = 0;
	for (int tour = 0; tour < 200; tour++) {
		struct adresse *x = (tour & 1) != 0 ? &d : &a;
		for (int i = 0; i < 4; i++) {
			if (!ban_actif(&b, x, t, nullptr) && ban_ech(&b, x, t) > 0) {
				bans++;
			}
			t += 10;
		}
	}
	VERIFIE(bans >= 2);
	VERIFIE(ban_actif(&b, &a, t, nullptr) && ban_actif(&b, &d, t, nullptr));
	ban_liberer(&b);
}

// L'adresse oubliée est dans la même case que la nouvelle (une seule case) : la place de la
// nouvelle doit être recherchée après l'oubli (sinon écriture dans une entrée libérée).
static void essai_eviction_meme_case(void)
{
	struct bannissement b;
	// La chaîne de la case est .1 puis .2 ; .1 redevient active : .2, la dernière de la chaîne, est
	// oubliée, et la place de .3 (au bout de la chaîne) doit être recherchée de nouveau.
	VERIFIE(ban_init(&b, 1, 2, &DEFAUT));
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.1", 1, 0), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.2", 1, 1), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.1", 1, 2), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.3", 5, 3), 60); // .2 oubliée, .3 suivie
	VERIFIE(banni(&b, "192.0.2.3", 4));
	VERIFIE_ENTIERS(b.nb, 2);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.1", 3, 4), 60); // .1 toujours suivie : 2 + 3 = 5 échecs
	ban_liberer(&b);
	// L'activité compte : une adresse créée tôt mais qui échoue encore reste, une adresse plus
	// récente mais inactive depuis part.
	VERIFIE(ban_init(&b, 16, 2, &DEFAUT));
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.11", 1, 0), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.12", 1, 1), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.11", 1, 50), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.13", 1, 55), 0);  // .12 oubliée
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.11", 3, 56), 60); // .11 gardée : 2 + 3 = 5 échecs
	ban_liberer(&b);
}

// Coût borné quand la table est pleine : une purge complète au plus par seconde, puis au plus
// BAN_EVICTION_ESSAIS adresses vues par oubli (avant : deux parcours complets par échec).
static void essai_eviction_cout(void)
{
	struct bannissement b;
	VERIFIE(ban_init(&b, 4096, BAN_ENTREES_MAX, &DEFAUT));
	int64_t t = MS(10);
	for (unsigned k = 0; k < BAN_ENTREES_MAX; k++) {
		struct adresse x = {.famille = AF_INET, .octets = {10, (unsigned char)(k >> 16), (unsigned char)(k >> 8),
								 (unsigned char)k}};
		(void)ban_ech(&b, &x, t);
	}
	struct timespec t0;
	struct timespec t1;
	VERIFIE(clock_gettime(CLOCK_MONOTONIC, &t0) == 0);
	for (unsigned k = 0; k < 2000; k++) {
		struct adresse x = {.famille = AF_INET, .octets = {11, 0, (unsigned char)(k >> 8), (unsigned char)k}};
		(void)ban_ech(&b, &x, t + 20);
	}
	VERIFIE(clock_gettime(CLOCK_MONOTONIC, &t1) == 0);
	double ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
	// 2 000 échecs : quelques ms ici, quelques centaines sous valgrind ; avant la correction,
	// plus de 7 s (3,7 ms par échec, deux parcours de 65 536 adresses).
	if (ms >= 1500.0) {
		fprintf(stderr, "    2000 échecs, table pleine : %.0f ms\n", ms);
	}
	VERIFIE(ms < 1500.0);
	VERIFIE_ENTIERS(b.nb, BAN_ENTREES_MAX);
	// Des adresses avec des échecs dans leur fenêtre ont été oubliées : signalé.
	VERIFIE(ban_evince_actif(&b));
	VERIFIE(!ban_evince_actif(&b));
	ban_liberer(&b);
}

// Retraits (purge, désactivation) suivis d'une nouvelle activité ou d'un oubli : la liste par
// activité reste exacte (sinon : entrées libérées encore chaînées).
static void essai_liste_apres_retraits(void)
{
	struct bannissement b;
	VERIFIE(ban_init(&b, 4, 3, &DEFAUT));
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.1", 1, 0), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.2", 1, 1), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.3", 1, 100), 0);
	ban_purger(&b, MS(100)); // .1 et .2 périmées (fenêtre finie)
	VERIFIE_ENTIERS(b.nb, 1);
	VERIFIE(ban_coherente(&b));
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.4", 1, 101), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.5", 1, 102), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.6", 5, 103), 60); // pleine : la moins active (.3) oubliée
	VERIFIE(ban_coherente(&b));
	// Désactivé puis réactivé : tout est oublié, la liste aussi.
	struct ban_reglage aucun = DEFAUT;
	aucun.echecs = 0;
	ban_regler(&b, &aucun);
	VERIFIE_ENTIERS(b.nb, 0);
	VERIFIE(ban_coherente(&b));
	ban_regler(&b, &DEFAUT);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.7", 5, 200), 60);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.8", 1, 200), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.9", 1, 200), 0);
	VERIFIE_ENTIERS(echecs(&b, "192.0.2.10", 1, 201), 0);
	VERIFIE(ban_coherente(&b));
	ban_liberer(&b);
}

// Pire cas de l'oubli : 70 adresses bannies en tête de liste. Un oubli voit 64 adresses au
// plus : la première nouvelle adresse n'est pas suivie (signalé), les bannies vues repassent en
// fin ; la suivante trouve une adresse non bannie à oublier.
static void essai_eviction_bannies_en_tete(void)
{
	struct bannissement b;
	VERIFIE(ban_init(&b, 64, 100, &DEFAUT));
	char t[32];
	for (int k = 0; k < 70; k++) {
		snprintf(t, sizeof t, "10.1.0.%d", k);
		VERIFIE_ENTIERS(echecs(&b, t, 5, 0), 60);
	}
	for (int k = 0; k < 30; k++) {
		snprintf(t, sizeof t, "10.2.0.%d", k);
		VERIFIE_ENTIERS(echecs(&b, t, 1, 1), 0);
	}
	VERIFIE_ENTIERS(b.nb, 100);
	VERIFIE_ENTIERS(echecs(&b, "10.3.0.1", 1, 2), 0);
	VERIFIE(ban_plein(&b)); // 64 bannies vues, aucune à oublier
	VERIFIE(ban_coherente(&b));
	VERIFIE_ENTIERS(echecs(&b, "10.3.0.2", 5, 3), 60); // suivie : une non bannie oubliée
	VERIFIE(!ban_plein(&b));
	VERIFIE_ENTIERS(b.nb, 100);
	for (int k = 0; k < 70; k++) {
		snprintf(t, sizeof t, "10.1.0.%d", k);
		VERIFIE(banni(&b, t, 3)); // aucune bannie oubliée
	}
	VERIFIE(ban_coherente(&b));
	ban_liberer(&b);
}

// Exactement BAN_EVICTION_ESSAIS - 1 bannies en tête, puis des non bannies : la 64ᵉ adresse vue
// est non bannie, l'oubli la trouve (avec 63 adresses vues au plus, il ne la trouverait pas).
static void essai_eviction_64_vues(void)
{
	struct bannissement b;
	VERIFIE(ban_init(&b, 64, 80, &DEFAUT));
	char t[32];
	for (int k = 0; k < BAN_EVICTION_ESSAIS - 1; k++) {
		snprintf(t, sizeof t, "10.7.0.%d", k);
		VERIFIE_ENTIERS(echecs(&b, t, 5, 0), 60);
	}
	for (int k = 0; k < 80 - (BAN_EVICTION_ESSAIS - 1); k++) {
		snprintf(t, sizeof t, "10.8.0.%d", k);
		VERIFIE_ENTIERS(echecs(&b, t, 1, 1), 0);
	}
	VERIFIE_ENTIERS(b.nb, 80);
	VERIFIE_ENTIERS(echecs(&b, "10.9.0.1", 5, 2), 60); // suivie : la 64ᵉ vue est oubliée
	VERIFIE(!ban_plein(&b));
	VERIFIE(ban_coherente(&b));
	ban_liberer(&b);
}

// Table pleine : une purge complète par seconde au plus, quel que soit le nombre d'échecs.
static void essai_purge_par_seconde(void)
{
	struct bannissement b;
	VERIFIE(ban_init(&b, 64, 50, &DEFAUT));
	char t[32];
	for (int k = 0; k < 50; k++) {
		snprintf(t, sizeof t, "10.4.0.%d", k);
		VERIFIE_ENTIERS(echecs(&b, t, 1, 0), 0);
	}
	VERIFIE_ENTIERS(b.nb_purges_pleines, 0);
	for (int k = 0; k < 100; k++) {
		snprintf(t, sizeof t, "10.5.0.%d", k);
		struct adresse x = ip(t);
		(void)ban_ech(&b, &x, MS(10) + k); // 100 échecs en moins d'une seconde
	}
	VERIFIE_ENTIERS(b.nb_purges_pleines, 1);
	struct adresse y = ip("10.6.0.1");
	(void)ban_ech(&b, &y, MS(11) + 100);
	VERIFIE_ENTIERS(b.nb_purges_pleines, 2);
	VERIFIE(ban_coherente(&b));
	ban_liberer(&b);
}

static uint32_t graine = 12345;

// Générateur congruentiel (reproductible, sans dépendre de rand()).
[[nodiscard]] static unsigned hasard(void)
{
	graine = graine * 1103515245U + 12345U;
	return (graine >> 16) & 0x7FFF;
}

// Opérations au hasard (harnais du relecteur de la PR 6) : la cohérence tient après chacune.
static void essai_hasard(void)
{
	bool ok = true;
	for (int tour = 0; tour < 100 && ok; tour++) {
		struct ban_reglage r = {.maximum = 8};
		r.echecs = 1 + hasard() % 4;
		r.fenetre = 1 + hasard() % 5;
		r.premiere = 1 + hasard() % 3;
		struct bannissement b;
		size_t cases = 1 + hasard() % 4;
		size_t max = 1 + hasard() % 8;
		VERIFIE(ban_init(&b, cases, max, &r));
		int64_t t = hasard() % 3000;
		for (int i = 0; i < 2000 && ok; i++) {
			unsigned op = hasard() % 100;
			t += hasard() % 700;
			struct adresse a = {.famille = AF_INET, .octets = {10, 0, 0, (unsigned char)(hasard() % 12)}};
			if (op < 80) {
				(void)ban_ech(&b, &a, t);
			} else if (op < 88) {
				ban_purger(&b, t);
			} else if (op < 93) {
				(void)ban_actif(&b, &a, t, nullptr);
			} else if (op < 96) {
				struct ban_reglage r2 = r;
				r2.echecs = hasard() % 3;
				ban_regler(&b, &r2);
				ban_regler(&b, &r);
			} else {
				(void)ban_plein(&b);
				(void)ban_evince_actif(&b);
			}
			ok = ban_coherente(&b);
		}
		ban_liberer(&b);
	}
	VERIFIE(ok);
}

static void essai_sessions(void)
{
	struct sessions s;
	VERIFIE(sessions_init(&s, 8));
	VERIFIE_ENTIERS(sessions_nombre(&s, "alice"), 0);
	VERIFIE(sessions_ajouter(&s, "alice"));
	VERIFIE(sessions_ajouter(&s, "alice"));
	VERIFIE(sessions_ajouter(&s, "bob"));
	VERIFIE_ENTIERS(sessions_nombre(&s, "alice"), 2);
	VERIFIE_ENTIERS(sessions_nombre(&s, "bob"), 1);
	VERIFIE_ENTIERS(sessions_nombre(&s, "Alice"), 0);
	VERIFIE_ENTIERS(s.nb, 2);
	sessions_retirer(&s, "alice");
	sessions_retirer(&s, "bob");
	sessions_retirer(&s, "bob");    // sans effet
	sessions_retirer(&s, "carole"); // sans effet
	VERIFIE_ENTIERS(sessions_nombre(&s, "alice"), 1);
	VERIFIE_ENTIERS(sessions_nombre(&s, "bob"), 0);
	VERIFIE_ENTIERS(s.nb, 1);
	char nom[32];
	for (int k = 0; k < 100; k++) {
		snprintf(nom, sizeof nom, "compte-%d", k);
		VERIFIE(sessions_ajouter(&s, nom));
	}
	VERIFIE_ENTIERS(s.nb, 101);
	VERIFIE_ENTIERS(sessions_nombre(&s, "compte-57"), 1);
	sessions_liberer(&s);
	sessions_liberer(&s);
}

int main(void) // nodiscard: non, point d'entrée du programme d'essai
{
	ESSAI(essai_seuil_et_fenetre);
	ESSAI(essai_sous_la_seconde);
	ESSAI(essai_progression);
	ESSAI(essai_ipv6_et_mappee);
	ESSAI(essai_desactive_et_reglage);
	ESSAI(essai_purge_et_table_pleine);
	ESSAI(essai_eviction_contournement);
	ESSAI(essai_eviction_meme_case);
	ESSAI(essai_eviction_cout);
	ESSAI(essai_liste_apres_retraits);
	ESSAI(essai_eviction_bannies_en_tete);
	ESSAI(essai_eviction_64_vues);
	ESSAI(essai_purge_par_seconde);
	ESSAI(essai_hasard);
	ESSAI(essai_sessions);
	return harnais_bilan();
}
