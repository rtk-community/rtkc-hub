/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais des réglages du contrôle de bascule (src/bascule.c, propre au hub C) : choix recommandés,
 * lecture stricte, bornes (conservation de 182 jours au plus, jamais 183), texte relu à l'identique, écriture
 * par renommage (droits 0600, lien jamais suivi), date et péremption des relevés à la seconde.
 *
 * Avec le chemin de deploy/bascule/controle-bascule.sh en argument : chaque fichier de réglages
 * de la liste est donné au script et au C, qui doivent l'accepter ou le refuser ensemble, et lire
 * les mêmes valeurs.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "bascule.h"
#include "buf.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

/* 2026-12-04T12:00:00Z */
#define T0 ((int64_t)1796385600)

static int lire_texte(const char *t, mh_bascule *r)
{
	char err[256] = "";
	return mh_basc_analyser(t, strlen(t), r, err, sizeof err);
}

static bool refuse(const char *t)
{
	mh_bascule r;
	return lire_texte(t, &r) != 0;
}

static void essais_lecture(void)
{
	mh_bascule d, r;
	mh_basc_defauts(&d);
	CHECK(!d.actif && d.facteur_docker == 5 && d.facteur_sauvegardes == 2 && d.reserve_mo == 9000);
	CHECK(d.seuil_disque_pct == 90 && d.conservation_jours == 182 && d.lignes_max_empreinte == 0);
	CHECK(!strcmp(d.tables_prevues, "_sqlx_migrations"));
	CHECK(mh_basc_valider(&d) == nullptr);

	CHECK(lire_texte("", &r) == 0 && !memcmp(&r, &d, sizeof r));
	CHECK(lire_texte("# rien\n\n", &r) == 0 && !r.actif);
	CHECK(lire_texte("actif=oui\n", &r) == 0 && r.actif && r.conservation_jours == 182);
	CHECK(lire_texte("actif=oui", &r) == 0 && r.actif); /* sans fin de ligne */
	CHECK(lire_texte("actif=oui\nfacteur_docker=3\nfacteur_sauvegardes=1\nreserve_mo=0\nseuil_disque_pct=95\n"
			 "conservation_jours=30\nlignes_max_empreinte=2000000\ntables_prevues=a,b_2,_c\n",
			 &r) == 0);
	CHECK(r.actif && r.facteur_docker == 3 && r.facteur_sauvegardes == 1 && r.reserve_mo == 0 &&
	      r.seuil_disque_pct == 95 && r.conservation_jours == 30 && r.lignes_max_empreinte == 2000000 &&
	      !strcmp(r.tables_prevues, "a,b_2,_c"));
	CHECK(lire_texte("tables_prevues=\n", &r) == 0 && r.tables_prevues[0] == '\0');
	/* Une clé répétée garde sa dernière valeur (comme le script). */
	CHECK(lire_texte("actif=oui\nactif=non\nreserve_mo=1\nreserve_mo=2\n", &r) == 0 && !r.actif && r.reserve_mo == 2);
	/* Liste répétée, plus courte la seconde fois : rien ne reste de la première (trouvé par le
	 * fuzz : les deux lectures du même réglage différaient après le zéro final). */
	mh_bascule court;
	CHECK(lire_texte("tables_prevues=a,b_2abl\ntables_prevues=a,b_2ab\n", &r) == 0 &&
	      lire_texte("tables_prevues=a,b_2ab\n", &court) == 0 && !memcmp(&r, &court, sizeof r));
	/* Bornes incluses. */
	CHECK(lire_texte("conservation_jours=182\nseuil_disque_pct=99\nfacteur_docker=20\nreserve_mo=1048576\n", &r) == 0);
	CHECK(lire_texte("conservation_jours=1\nseuil_disque_pct=50\nfacteur_docker=1\nlignes_max_empreinte=999999999999\n",
			 &r) == 0);

	/* Refus : le fichier entier est refusé, rien n'est pris à moitié. */
	CHECK(refuse("inconnue=1\n"));
	/* Plafond de 182 jours, borne stricte (décision D1 du 08/12/2026) : 183 est refusé. */
	CHECK(refuse("conservation_jours=183\n"));
	CHECK(refuse("conservation_jours=184\n"));
	CHECK(refuse("actif=oui\nconservation_jours=183\n"));
	CHECK(refuse("actif\n"));
	CHECK(refuse("actif=peut-etre\n"));
	CHECK(refuse("actif=Oui\n"));
	CHECK(refuse(" actif=oui\n"));
	CHECK(refuse("actif=oui \n"));
	CHECK(refuse("actif=oui\r\n"));
	CHECK(refuse("\r\n"));
	CHECK(refuse("conservation_jours=184\n")); /* plus de 6 mois */
	CHECK(refuse("conservation_jours=0\n"));
	CHECK(refuse("conservation_jours=\n"));
	CHECK(refuse("conservation_jours=-1\n"));
	CHECK(refuse("conservation_jours=+30\n"));
	CHECK(refuse("conservation_jours=030\n")); /* zéro de tête : octal pour le script */
	CHECK(refuse("conservation_jours=3 0\n"));
	CHECK(refuse("conservation_jours=30j\n"));
	CHECK(refuse("seuil_disque_pct=49\n"));
	CHECK(refuse("seuil_disque_pct=100\n"));
	CHECK(refuse("facteur_docker=0\n"));
	CHECK(refuse("facteur_docker=21\n"));
	CHECK(refuse("facteur_sauvegardes=0\n"));
	CHECK(refuse("reserve_mo=1048577\n"));
	CHECK(refuse("lignes_max_empreinte=1000000000000\n")); /* 13 chiffres */
	CHECK(refuse("lignes_max_empreinte=99999999999999999999999999\n"));
	CHECK(refuse("tables_prevues=Bases\n"));
	CHECK(refuse("tables_prevues=1a\n"));
	CHECK(refuse("tables_prevues=a,\n"));
	CHECK(refuse("tables_prevues=,a\n"));
	CHECK(refuse("tables_prevues=a,,b\n"));
	CHECK(refuse("tables_prevues=a b\n"));
	CHECK(refuse("tables_prevues=bases;DROP\n"));
	CHECK(refuse("tables_prevues=a\"b\n"));
	char err[64];
	mh_bascule x;
	CHECK(mh_basc_analyser("actif=oui\0\n", 11, &x, err, sizeof err) != 0); /* octet nul */
	/* Un refus laisse les choix recommandés, jamais des valeurs à moitié lues. */
	CHECK(lire_texte("actif=oui\nreserve_mo=5\ninconnue=1\n", &r) != 0);

	/* Nom de table : 63 octets admis, 64 refusés ; 32 noms admis, 33 refusés. */
	char nom[80], ligne[4200];
	memset(nom, 'a', 64);
	nom[63] = '\0';
	snprintf(ligne, sizeof ligne, "tables_prevues=%s\n", nom);
	CHECK(lire_texte(ligne, &r) == 0);
	nom[63] = 'a';
	nom[64] = '\0';
	snprintf(ligne, sizeof ligne, "tables_prevues=%s\n", nom);
	CHECK(refuse(ligne));
	char liste[200] = "";
	for (int i = 0; i < 32; i++)
		snprintf(liste + strlen(liste), sizeof liste - strlen(liste), "%st%d", i ? "," : "", i);
	CHECK(mh_basc_tables_valides(liste, strlen(liste)));
	snprintf(liste + strlen(liste), sizeof liste - strlen(liste), ",t32");
	CHECK(!mh_basc_tables_valides(liste, strlen(liste)));

	/* 4096 octets admis, 4097 refusés. */
	memset(ligne, '#', sizeof ligne);
	CHECK(mh_basc_analyser(ligne, 4096, &x, err, sizeof err) == 0);
	CHECK(mh_basc_analyser(ligne, 4097, &x, err, sizeof err) != 0);

	/* Texte écrit, relu à l'identique. */
	CHECK(lire_texte("actif=oui\nfacteur_docker=7\nreserve_mo=123\ntables_prevues=a,b\nconservation_jours=90\n", &r) == 0);
	mh_buf b;
	mh_buf_init(&b, MH_BASC_FICHIER_MAX);
	CHECK(mh_basc_texte(&r, &b) == 0);
	mh_bascule relu;
	CHECK(mh_basc_analyser(b.data, b.len, &relu, err, sizeof err) == 0 && !memcmp(&relu, &r, sizeof r));
	mh_buf_free(&b);

	/* mh_basc_valider seul (valeurs venues de la route). */
	mh_basc_defauts(&x);
	x.conservation_jours = 184;
	CHECK(mh_basc_valider(&x) && strstr(mh_basc_valider(&x), "6 mois"));
	mh_basc_defauts(&x);
	x.lignes_max_empreinte = -1;
	CHECK(mh_basc_valider(&x) != nullptr);
	mh_basc_defauts(&x);
	memset(x.tables_prevues, 'a', sizeof x.tables_prevues); /* sans zéro final */
	CHECK(mh_basc_valider(&x) != nullptr);
}

static void ecrire_fichier(const char *chemin, const char *texte)
{
	FILE *f = fopen(chemin, "w");
	CHECK(f != nullptr);
	if (f) {
		fputs(texte, f);
		fclose(f);
	}
}

static void essais_fichier(const char *base)
{
	char dir[512], p[600], tmp[600], victime[600], err[256] = "";
	snprintf(dir, sizeof dir, "%s/b", base);
	snprintf(p, sizeof p, "%s/reglages.conf", dir);
	snprintf(tmp, sizeof tmp, "%s/reglages.conf.tmp", dir);
	snprintf(victime, sizeof victime, "%s/victime", base);
	mh_bascule r, relu;

	/* Dossier absent : choix recommandés, rien n'est créé par la lecture. */
	CHECK(mh_basc_lire(dir, &r, err, sizeof err) == 0 && !r.actif);
	struct stat st;
	CHECK(stat(dir, &st) != 0 && errno == ENOENT);
	CHECK(mh_basc_inscriptible(dir));

	r.actif = true;
	r.conservation_jours = 60;
	umask(0);
	CHECK(mh_basc_enregistrer(dir, &r, err, sizeof err) == 0);
	umask(022);
	CHECK(stat(dir, &st) == 0 && (st.st_mode & 0777) == 0700);
	CHECK(stat(p, &st) == 0 && (st.st_mode & 0777) == 0600);
	CHECK(stat(tmp, &st) != 0 && errno == ENOENT);
	CHECK(mh_basc_lire(dir, &relu, err, sizeof err) == 0 && !memcmp(&relu, &r, sizeof r));
	CHECK(mh_basc_inscriptible(dir));

	/* Valeur hors bornes : refusée, le fichier en place reste. */
	mh_bascule mauvais = r;
	mauvais.conservation_jours = 184;
	CHECK(mh_basc_enregistrer(dir, &mauvais, err, sizeof err) != 0 && strstr(err, "6 mois"));
	CHECK(mh_basc_lire(dir, &relu, err, sizeof err) == 0 && relu.conservation_jours == 60);

	/* Un lien posé à la place du fichier provisoire n'est pas suivi. */
	ecrire_fichier(victime, "intact");
	CHECK(symlink(victime, tmp) == 0);
	r.reserve_mo = 4242;
	CHECK(mh_basc_enregistrer(dir, &r, err, sizeof err) == 0);
	char lu[16] = "";
	FILE *f = fopen(victime, "r");
	CHECK(f && fgets(lu, sizeof lu, f) && !strcmp(lu, "intact"));
	if (f)
		fclose(f);
	CHECK(lstat(p, &st) == 0 && S_ISREG(st.st_mode));
	CHECK(mh_basc_lire(dir, &relu, err, sizeof err) == 0 && relu.reserve_mo == 4242);

	/* Fichier abîmé : refusé avec un message, les choix recommandés sont rendus. */
	ecrire_fichier(p, "actif=oui\nconservation_jours=999\n");
	CHECK(mh_basc_lire(dir, &relu, err, sizeof err) != 0 && !relu.actif && relu.conservation_jours == 182);
	/* Trop gros. */
	f = fopen(p, "w");
	CHECK(f != nullptr);
	if (f) {
		for (int i = 0; i < 4097; i++)
			fputc('#', f);
		fclose(f);
	}
	CHECK(mh_basc_lire(dir, &relu, err, sizeof err) != 0);
	/* Lien, puis tube nommé, à la place du fichier : refusés, sans blocage. */
	CHECK(unlink(p) == 0 && symlink(victime, p) == 0);
	CHECK(mh_basc_lire(dir, &relu, err, sizeof err) != 0);
	CHECK(unlink(p) == 0 && mkfifo(p, 0600) == 0);
	CHECK(mh_basc_lire(dir, &relu, err, sizeof err) != 0);
	CHECK(unlink(p) == 0);
}

static void toucher(const char *dir, const char *nom)
{
	char p[700];
	snprintf(p, sizeof p, "%s/%s", dir, nom);
	ecrire_fichier(p, "releve-bascule 1\n");
}

static void essais_releves(const char *base)
{
	int64_t t;
	CHECK(mh_basc_date_releve("releve-20261204T120000Z-avant.txt", &t) && t == T0);
	CHECK(mh_basc_date_releve("releve-19700101T000000Z-x.txt", &t) && t == 0);
	CHECK(mh_basc_date_releve("releve-20240229T235959Z-a-b-2.txt", &t) && t == 1709251199);
	/* Avant 1970 : date négative, donc périmé pour le hub comme pour le script (trouvé par le fuzz). */
	CHECK(mh_basc_date_releve("releve-10130602T120000Z-avant.txt", &t) && t < 0);
	CHECK(!mh_basc_date_releve("releve-20261204T120000Z-.txt", &t));
	CHECK(!mh_basc_date_releve("releve-20261204T120000Z-Avant.txt", &t));
	CHECK(!mh_basc_date_releve("releve-20261204T120000Z-avant.txt.tmp", &t));
	CHECK(!mh_basc_date_releve("releve-2026120xT120000Z-avant.txt", &t));
	CHECK(!mh_basc_date_releve("releve-20261304T120000Z-avant.txt", &t));
	CHECK(!mh_basc_date_releve("releve-20261204T250000Z-avant.txt", &t));
	CHECK(!mh_basc_date_releve("notes.txt", &t));
	CHECK(!mh_basc_date_releve("", &t));
	CHECK(!mh_basc_date_releve("releve-20261204T120000Z-../../etc.txt", &t));

	char dir[512], rel[600], err[256] = "";
	snprintf(dir, sizeof dir, "%s/r", base);
	snprintf(rel, sizeof rel, "%s/releves", dir);
	mh_basc_releve v[4];
	size_t n = 9, total = 9, perimes = 9;
	/* Dossier absent : aucun relevé, pas d'erreur. */
	CHECK(mh_basc_releves(dir, T0, 182, v, 4, &n, &total, &perimes, err, sizeof err) == 0 && n == 0 && total == 0 &&
	      perimes == 0);
	CHECK(mkdir(dir, 0700) == 0 && mkdir(rel, 0700) == 0);
	/* Maintenant = T0 + 182 jours : le relevé de T0 a exactement 182 jours (gardé), celui d'une
	 * seconde plus tôt les dépasse (périmé). */
	int64_t maintenant = T0 + (int64_t)182 * 86400;
	toucher(rel, "releve-20261204T120000Z-limite.txt");
	toucher(rel, "releve-20261204T115959Z-depasse.txt");
	toucher(rel, "releve-20270301T080000Z-recent.txt");
	toucher(rel, "releve-20270101T080000Z-milieu.txt");
	toucher(rel, "releve-20260101T080000Z-vieux.txt");
	toucher(rel, "notes.txt");
	toucher(rel, "releve-20270301T080000Z-recent.txt.tmp");
	CHECK(mh_basc_releves(dir, maintenant, 182, v, 4, &n, &total, &perimes, err, sizeof err) == 0);
	CHECK(n == 4 && total == 5 && perimes == 2);
	CHECK(!strcmp(v[0].nom, "releve-20270301T080000Z-recent.txt") && !v[0].perime);
	CHECK(!strcmp(v[1].nom, "releve-20270101T080000Z-milieu.txt") && !v[1].perime);
	CHECK(!strcmp(v[2].nom, "releve-20261204T120000Z-limite.txt") && !v[2].perime && v[2].cree == T0);
	CHECK(!strcmp(v[3].nom, "releve-20261204T115959Z-depasse.txt") && v[3].perime);
	/* Conservation plus courte : le relevé « milieu » (154 jours) devient périmé à 120 jours, le
	 * « recent » (95 jours) non ; à 30 jours tous le sont. Rien n'est supprimé par le hub. */
	CHECK(mh_basc_releves(dir, maintenant, 120, v, 4, &n, &total, &perimes, err, sizeof err) == 0 && total == 5 &&
	      perimes == 4 && !v[0].perime && v[1].perime);
	CHECK(mh_basc_releves(dir, maintenant, 30, v, 4, &n, &total, &perimes, err, sizeof err) == 0 && total == 5 &&
	      perimes == 5);
	CHECK(mh_basc_releves(dir, maintenant, 182, v, 0, &n, &total, &perimes, err, sizeof err) == 0 && n == 0 &&
	      total == 5);
	struct stat st;
	char p[700];
	snprintf(p, sizeof p, "%s/releve-20260101T080000Z-vieux.txt", rel);
	CHECK(stat(p, &st) == 0);
}

/* Lance « sh script --dossier dir reglages », sortie dans `out`. Code de sortie, ou -1. */
static int script(const char *chemin, const char *dir, char *out, size_t max)
{
	int tube[2];
	if (pipe(tube) != 0)
		return -1;
	pid_t pid = fork();
	if (pid < 0)
		return -1;
	if (pid == 0) {
		dup2(tube[1], 1);
		int nul = open("/dev/null", O_WRONLY);
		if (nul >= 0)
			dup2(nul, 2);
		close(tube[0]);
		close(tube[1]);
		execlp("sh", "sh", chemin, "--dossier", dir, "reglages", (char *)nullptr);
		_exit(127);
	}
	close(tube[1]);
	size_t n = 0;
	for (;;) {
		ssize_t k = read(tube[0], out + n, max - 1 - n);
		if (k <= 0)
			break;
		n += (size_t)k;
	}
	out[n] = '\0';
	close(tube[0]);
	int etat = 0;
	if (waitpid(pid, &etat, 0) != pid || !WIFEXITED(etat))
		return -1;
	return WEXITSTATUS(etat);
}

/* Valeur de la ligne « clé   valeur… » de la sortie du script. */
static bool valeur(const char *sortie, const char *cle, char *out, size_t max)
{
	size_t lc = strlen(cle);
	for (const char *l = sortie; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : nullptr) {
		if (strncmp(l, cle, lc) != 0 || l[lc] != ' ')
			continue;
		const char *v = l + lc + strspn(l + lc, " ");
		size_t n = strcspn(v, " \n");
		if (n >= max)
			return false;
		memcpy(out, v, n);
		out[n] = '\0';
		return true;
	}
	return false;
}

/* Le script et le C lisent le même fichier : même verdict, mêmes valeurs. */
static void essais_croises(const char *chemin_script, const char *base)
{
	static const char *const CAS[] = {
	    "",
	    "actif=oui\n",
	    "actif=non",
	    ("# commentaire\n\nactif=oui\nfacteur_docker=3\nfacteur_sauvegardes=4\nreserve_mo=0\nseuil_disque_pct=50\n"
	     "conservation_jours=182\nlignes_max_empreinte=999999999999\ntables_prevues=a,b_2,_c\n"),
	    "tables_prevues=\n",
	    "conservation_jours=182\n",
	    "conservation_jours=183\n",
	    "actif=oui\nactif=non\nreserve_mo=7\nreserve_mo=8\n",
	    "conservation_jours=1\nseuil_disque_pct=99\nfacteur_docker=20\nreserve_mo=1048576\n",
	    "inconnue=1\n",
	    "actif\n",
	    "actif=Oui\n",
	    " actif=oui\n",
	    "actif=oui \n",
	    "actif=oui\r\n",
	    "conservation_jours=184\n",
	    "conservation_jours=0\n",
	    "conservation_jours=\n",
	    "conservation_jours=-1\n",
	    "conservation_jours=+30\n",
	    "conservation_jours=030\n",
	    "conservation_jours=30j\n",
	    "seuil_disque_pct=49\n",
	    "seuil_disque_pct=100\n",
	    "facteur_docker=0\n",
	    "facteur_docker=21\n",
	    "reserve_mo=1048577\n",
	    "lignes_max_empreinte=1000000000000\n",
	    "tables_prevues=Bases\n",
	    "tables_prevues=1a\n",
	    "tables_prevues=a,\n",
	    "tables_prevues=,a\n",
	    "tables_prevues=a,,b\n",
	    "tables_prevues=bases;DROP\n",
	    "tables_prevues=a b\n",
	    "tables_prevues=$(id)\n",
	    "tables_prevues=*\n",
	    "=oui\n",
	    "actif=oui=non\n",
	    "#actif=oui\nreserve_mo=12\n",
	};
	char dir[512], p[600];
	snprintf(dir, sizeof dir, "%s/x", base);
	snprintf(p, sizeof p, "%s/reglages.conf", dir);
	CHECK(mkdir(dir, 0700) == 0);
	for (size_t i = 0; i < sizeof CAS / sizeof CAS[0]; i++) {
		ecrire_fichier(p, CAS[i]);
		mh_bascule r;
		char err[256] = "", sortie[4096], v[MH_BASC_TABLES_MAX], attendu[64];
		int c = mh_basc_lire(dir, &r, err, sizeof err);
		int s = script(chemin_script, dir, sortie, sizeof sortie);
		bool accord = (c == 0 && s == 0) || (c != 0 && s == 2);
		CHECK(accord);
		if (!accord)
			fprintf(stderr, "  cas %zu : C %d (%s), script %d\n", i, c, err, s);
		if (c != 0 || s != 0)
			continue;
		CHECK(valeur(sortie, "actif", v, sizeof v) && !strcmp(v, r.actif ? "oui" : "non"));
		static const struct {
			const char *cle;
			size_t champ;
		} N[] = {
		    {"facteur_docker", offsetof(mh_bascule, facteur_docker)},
		    {"facteur_sauvegardes", offsetof(mh_bascule, facteur_sauvegardes)},
		    {"reserve_mo", offsetof(mh_bascule, reserve_mo)},
		    {"seuil_disque_pct", offsetof(mh_bascule, seuil_disque_pct)},
		    {"conservation_jours", offsetof(mh_bascule, conservation_jours)},
		    {"lignes_max_empreinte", offsetof(mh_bascule, lignes_max_empreinte)},
		};
		for (size_t k = 0; k < sizeof N / sizeof N[0]; k++) {
			int64_t x;
			memcpy(&x, (const char *)&r + N[k].champ, sizeof x);
			snprintf(attendu, sizeof attendu, "%lld", (long long)x);
			CHECK(valeur(sortie, N[k].cle, v, sizeof v) && !strcmp(v, attendu));
		}
		CHECK(valeur(sortie, "tables_prevues", v, sizeof v) && !strcmp(v, r.tables_prevues));
	}
	/* Ce que le hub écrit, le script le relit. */
	mh_bascule r;
	mh_basc_defauts(&r);
	r.actif = true;
	r.conservation_jours = 45;
	snprintf(r.tables_prevues, sizeof r.tables_prevues, "_sqlx_migrations,sessions");
	char err[256] = "", sortie[4096], v[128];
	CHECK(mh_basc_enregistrer(dir, &r, err, sizeof err) == 0);
	CHECK(script(chemin_script, dir, sortie, sizeof sortie) == 0);
	CHECK(valeur(sortie, "actif", v, sizeof v) && !strcmp(v, "oui"));
	CHECK(valeur(sortie, "conservation_jours", v, sizeof v) && !strcmp(v, "45"));
	CHECK(valeur(sortie, "tables_prevues", v, sizeof v) && !strcmp(v, "_sqlx_migrations,sessions"));
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage : test_bascule chemin/de/controle-bascule.sh\n");
		return 2;
	}
	char base[] = "/tmp/test-bascule.XXXXXX";
	if (!mkdtemp(base)) {
		perror("mkdtemp");
		return 1;
	}
	essais_lecture();
	essais_fichier(base);
	essais_releves(base);
	essais_croises(argv[1], base);
	char cmd[128];
	snprintf(cmd, sizeof cmd, "rm -rf %s", base);
	if (system(cmd) != 0)
		failures++;
	printf("test_bascule : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
