// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de caster-reprise (docs/reprise.md) : lecture des fichiers de l'ancien caster selon ses
// règles (docs/contrats/auth.md, sourcetable.md, defauts.md), conversion de la blocklist et de
// caster.yaml, comparaisons, et absence de tout secret dans le rapport. Jeux d'essai faits à la
// main d'après les contrats ; mots de passe factices.

#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "acces/auth.h"
#include "acces/blocklist.h"
#include "config/config.h"
#include "config/yaml.h"
#include "harnais.h"
#include "reprise/ancien.h"
#include "reprise/plan.h"
#include "reprise/rapport.h"
#include "table/sourcetable.h"

// Empreinte $6$ de « mdp-factice-6 » (sel « selfactice », openssl passwd -6).
#define EMPREINTE_6 "$6$selfactice$FDhJzwvp010ZiIvsMKw2I08/I4tir4I5EHMUesipvXh2vDSdk.VOiqTfPH9c6GVbCrSy0mXFSVoT14TCnRbTO0"

// Vrai si aucun champ du rapport ne contient `secret`.
[[nodiscard]] static bool sans_secret(const struct reprise_rapport *r, const char *secret)
{
	for (size_t k = 0; k < r->nb; k++) {
		const struct reprise_element *e = &r->elements[k];
		if (strstr(e->rubrique, secret) != nullptr || strstr(e->objet, secret) != nullptr ||
		    strstr(e->detail, secret) != nullptr) {
			fprintf(stderr, "    secret trouvé dans : %s / %s / %s\n", e->rubrique, e->objet, e->detail);
			return false;
		}
	}
	return true;
}

// Élément d'objet `objet` (premier trouvé), ou nullptr.
[[nodiscard]] static const struct reprise_element *element(const struct reprise_rapport *r, const char *objet)
{
	for (size_t k = 0; k < r->nb; k++) {
		if (strcmp(r->elements[k].objet, objet) == 0) {
			return &r->elements[k];
		}
	}
	return nullptr;
}

[[nodiscard]] static int statut(const struct reprise_rapport *r, const char *objet)
{
	const struct reprise_element *e = element(r, objet);
	return e != nullptr ? (int)e->statut : -1;
}

static void essai_echapper(void)
{
	char *e = reprise_echapper("a\tb\\c\x1b[31m\xc3\xa9", 12);
	VERIFIE_CHAINES(e, "a\\x09b\\\\c\\x1b[31m\\xc3\\xa9");
	free(e);
	char long_texte[300];
	memset(long_texte, 'x', sizeof long_texte);
	e = reprise_echapper(long_texte, sizeof long_texte);
	VERIFIE_ENTIERS(strlen(e), 200 + 3); // coupé à 200, « … » ajouté
	free(e);
	VERIFIE(!reprise_statut_ecart(REPRISE_IDENTIQUE));
	VERIFIE(!reprise_statut_ecart(REPRISE_CONVERTI));
	VERIFIE(!reprise_statut_ecart(REPRISE_REMARQUE));
	VERIFIE(reprise_statut_ecart(REPRISE_SANS_EQUIVALENT));
	VERIFIE(reprise_statut_ecart(REPRISE_INCONNU));
	VERIFIE(reprise_statut_ecart(REPRISE_REFUSE));
	VERIFIE(reprise_statut_ecart(REPRISE_DIFFERENT));
	VERIFIE(reprise_statut_ecart(REPRISE_ABSENT));
	VERIFIE(reprise_statut_ecart(REPRISE_EN_PLUS));
}

// auth.md § 1 : trois champs, « # » en colonne 1 seulement, rien de retiré, première ligne gagne.
static void essai_auth_ancien(void)
{
	const char *t = "# commentaire\r\n"
			"\r\n"
			"M:u: avec espace \r\n"
			" #pas:un:commentaire\n"
			"M:u2:p2\n"
			"VIDE::\n"
			"pa:ss:wo:rd\n"
			"deux:champs\n"
			"DERNIERE:d:sans-fin";
	struct anciens_comptes a;
	VERIFIE(ancien_auth_lire(t, strlen(t), &a));
	VERIFIE_ENTIERS(a.nb, 5);
	VERIFIE_CHAINES(a.c[0].cle, "M");
	VERIFIE_CHAINES(a.c[0].mdp, " avec espace "); // \r de fin de ligne retiré, espaces gardées
	VERIFIE_ENTIERS(a.c[0].ligne, 3);
	VERIFIE_CHAINES(a.c[1].cle, " #pas");
	VERIFIE_ENTIERS(a.c[2].ligne_gagnante, 3); // doublon de M : la ligne 3 l'emporte
	VERIFIE_ENTIERS(a.c[3].longueur_mdp, 0);
	VERIFIE_CHAINES(a.c[4].mdp, "sans-fin");
	VERIFIE_ENTIERS(a.nb_refusees, 2);
	VERIFIE_ENTIERS(a.lignes_refusees[0], 7);
	VERIFIE_ENTIERS(a.lignes_refusees[1], 8);
	anciens_comptes_liberer(&a);
}

static void essai_comparer_comptes(void)
{
	const char *ancien = "BASE1:base1:mdp-factice-1\n"
			     "BASE2:base2:" EMPREINTE_6 "\n"
			     "BASE3:base3:mdp-factice-3\n"
			     "BASE4:base4:mdp-factice-4\n"
			     "BASE6:base6:$2b$05$abcdefghijklmnopqrstuuTb8LRjVGgzOWrhaQNwEPUYX2Hhze1uq\n"
			     "BASE7:base7:$y$j9T$k2XAnEHBqQ1Ct2aMXFKNa/$2Dq1T7igKaadSw/QKOcUxamcl/Ex5ZaBgpZclCHKdq9\n"
			     "BASE1:autre:mdp-factice-doublon\n";
	const char *nouveau = "BASE1:base1:mdp-factice-1\n"
			      "BASE2:base2:" EMPREINTE_6 "\n"
			      "BASE3:base3:mdp-factice-change\n"
			      "BASE5:base5:mdp-factice-5\n"
			      "BASE6:base6:$2b$05$abcdefghijklmnopqrstuuTb8LRjVGgzOWrhaQNwEPUYX2Hhze1uq\n"
			      "BASE7:base7:$y$j9T$k2XAnEHBqQ1Ct2aMXFKNa/$2Dq1T7igKaadSw/QKOcUxamcl/Ex5ZaBgpZclCHKdq9\n";
	struct anciens_comptes a;
	VERIFIE(ancien_auth_lire(ancien, strlen(ancien), &a));
	struct table_auth t;
	struct erreur err;
	VERIFIE(auth_lire_texte(nouveau, strlen(nouveau), &t, &err));
	struct reprise_rapport r = {};
	comparer_comptes(&a, &t, "compte source.auth", &r);
	VERIFIE_ENTIERS(statut(&r, "BASE2"), REPRISE_IDENTIQUE);
	// $2b$ (coût 04 à 11) et $y$ sont lus par le nouveau (xcrypt.c) : recopiés tels quels.
	VERIFIE_ENTIERS(statut(&r, "BASE6"), REPRISE_IDENTIQUE);
	VERIFIE_ENTIERS(statut(&r, "BASE7"), REPRISE_IDENTIQUE);
	VERIFIE_ENTIERS(r.compte[REPRISE_IDENTIQUE], 4);  // BASE1, BASE2, BASE6, BASE7
	VERIFIE_ENTIERS(statut(&r, "BASE3"), REPRISE_DIFFERENT);
	VERIFIE_ENTIERS(statut(&r, "BASE4"), REPRISE_ABSENT);
	VERIFIE_ENTIERS(statut(&r, "BASE5"), REPRISE_EN_PLUS);
	VERIFIE_ENTIERS(r.compte[REPRISE_REMARQUE], 1);   // doublon de BASE1
	const struct reprise_element *base2 = element(&r, "BASE2");
	VERIFIE(base2 != nullptr && strstr(base2->detail, "empreinte") != nullptr);
	VERIFIE(sans_secret(&r, "mdp-factice"));
	VERIFIE(sans_secret(&r, "selfactice"));
	VERIFIE(sans_secret(&r, "FDhJzw"));
	VERIFIE(sans_secret(&r, "Tb8LRj"));
	VERIFIE(sans_secret(&r, "k2XAnE"));
	rapport_liberer(&r);

	// Fichier refusé par le nouveau (empreinte $1$) : chaque ligne refusée nommée, sans contenu.
	const char *refuse = "A:a:$1$abcdefgh$gTBBabcdefghijklmnopq0\nB:b:mdp-factice-b\nC:c:$2b$12$"
			     "abcdefghijklmnopqrstuuabcdefghijklmnopqrstuvwxyz01234\n";
	lignes_refusees(refuse, strlen(refuse), 'a', "source.auth", &r);
	VERIFIE_ENTIERS(r.compte[REPRISE_REFUSE], 2);
	VERIFIE_ENTIERS(statut(&r, "ligne 1"), REPRISE_REFUSE);
	VERIFIE_ENTIERS(statut(&r, "ligne 3"), REPRISE_REFUSE);
	VERIFIE(sans_secret(&r, "abcdefgh"));
	rapport_liberer(&r);
	auth_liberer(&t);
	anciens_comptes_liberer(&a);
}

// auth.md § 4.1 : ce que l'ancien ignore en silence, ou lit autrement.
static void essai_blocklist_ancienne(void)
{
	const char *t = "# règles\n"
			"0.0.0.0/0\t-1\r\n"          // 2
			"   127.0.0.9 0\n"            // 3 : espaces en tête admis
			"pas-une-ip 3\n"              // 4 : sans effet
			"127.1 3\n"                   // 5 : sans effet
			"127.0.0.0/33 3\n"            // 6 : sans effet
			"127.0.0.5/24 0\n"            // 7 : sans effet (bits d'hôte)
			"192.0.2.0/24 abc\n"          // 8 : sans effet
			"198.51.100.0/24 -2\n"        // 9 : sans limite
			"203.0.113.0/24 99999999999\n" // 10 : sans limite
			"10.0.0.0/8 1x\n"             // 11 : 1
			"172.16.0.0/12 1\n"           // 12 : écrasée par 13
			"172.16.0.0/12 3\n"           // 13
			"::ffff:192.168.0.0/112 2\n"  // 14 : IPv4 192.168.0.0/16
			"2001:db8::/32 5";           // 15, sans fin de ligne
	struct ancienne_blocklist b;
	VERIFIE(ancienne_blocklist_lire(t, strlen(t), &b));
	VERIFIE_ENTIERS(b.ligne_refusee, 0);
	VERIFIE_ENTIERS(b.nb, 14);
	int effets[16] = {};
	for (size_t k = 0; k < b.nb; k++) {
		effets[b.r[k].ligne] = (int)b.r[k].effet + 1;
	}
	VERIFIE_ENTIERS(effets[2], REGLE_APPLIQUEE + 1);
	VERIFIE_ENTIERS(effets[3], REGLE_APPLIQUEE + 1);
	for (int l = 4; l <= 8; l++) {
		VERIFIE_ENTIERS(effets[l], REGLE_SANS_EFFET + 1);
	}
	VERIFIE_ENTIERS(effets[9], REGLE_QUOTA_RELU + 1);
	VERIFIE_ENTIERS(effets[10], REGLE_QUOTA_RELU + 1);
	VERIFIE_ENTIERS(effets[11], REGLE_QUOTA_RELU + 1);
	VERIFIE_ENTIERS(b.r[7].quota, -1);
	VERIFIE_ENTIERS(b.r[8].quota, -1);
	VERIFIE_ENTIERS(b.r[9].quota, 1);
	VERIFIE(b.r[10].ecrasee);
	VERIFIE(!b.r[11].ecrasee);
	VERIFIE_ENTIERS(b.r[12].famille, AF_INET);
	VERIFIE_ENTIERS(b.r[12].longueur, 16);
	VERIFIE(b.r[12].ecrite_ffff);
	VERIFIE(!b.r[11].ecrite_ffff);

	// Converti : lu par le nouveau caster, au même sens.
	size_t n = 0;
	char *c = ancienne_blocklist_convertir(t, strlen(t), &b, &n);
	VERIFIE(c != nullptr);
	struct blocklist nb;
	struct erreur err;
	VERIFIE(blocklist_lire_texte(c, n, &nb, &err));
	VERIFIE_ENTIERS(blocklist_quota_texte(&nb, "127.0.0.9"), 0);
	VERIFIE_ENTIERS(blocklist_quota_texte(&nb, "127.0.0.5"), BLOCKLIST_SANS_LIMITE); // règle sans effet
	VERIFIE_ENTIERS(blocklist_quota_texte(&nb, "198.51.100.7"), BLOCKLIST_SANS_LIMITE);
	VERIFIE_ENTIERS(blocklist_quota_texte(&nb, "10.1.2.3"), 1);
	VERIFIE_ENTIERS(blocklist_quota_texte(&nb, "172.16.0.1"), 3);
	VERIFIE_ENTIERS(blocklist_quota_texte(&nb, "192.168.4.4"), 2);
	VERIFIE_ENTIERS(blocklist_quota_texte(&nb, "2001:db8::1"), 5);
	// Le texte d'origine est gardé (en commentaire), la fin de ligne CRLF aussi.
	VERIFIE(strstr(c, "#127.0.0.5/24 0\n") != nullptr);
	VERIFIE(strstr(c, "#198.51.100.0/24 -2\n198.51.100.0/24\t-1\n") != nullptr);
	VERIFIE(strstr(c, "0.0.0.0/0\t-1\r\n") != nullptr);
	VERIFIE(strstr(c, "2001:db8::/32 5") != nullptr);

	struct reprise_rapport r = {};
	comparer_blocklist(&b, &nb, &r);
	VERIFIE_ENTIERS(r.compte[REPRISE_CONVERTI], 5 + 3);
	// Ligne 14 (« ::ffff:192.168.0.0/112 ») : l'ancien ne l'appliquait à aucun client IPv4, le
	// nouveau l'applique à 192.168.0.0/16 : changement de sens, REMARQUE.
	VERIFIE_ENTIERS(r.compte[REPRISE_REMARQUE], 2);
	VERIFIE_ENTIERS(r.compte[REPRISE_IDENTIQUE], 4);
	VERIFIE_ENTIERS(statut(&r, "192.168.0.0/16"), REPRISE_REMARQUE);
	const struct reprise_element *ffff = element(&r, "192.168.0.0/16");
	VERIFIE(ffff != nullptr && strstr(ffff->detail, "changement de sens") != nullptr);
	VERIFIE_ENTIERS(rapport_ecarts(&r), 0);
	rapport_liberer(&r);

	// Formes IPv4 et « ::ffff: » du même préfixe : deux règles dans l'ancien, une dans le nouveau.
	{
		const char *mixte = "10.0.0.0/8 1\n::ffff:10.0.0.0/104 5\n";
		struct ancienne_blocklist bm;
		VERIFIE(ancienne_blocklist_lire(mixte, strlen(mixte), &bm));
		VERIFIE_ENTIERS(bm.nb, 2);
		VERIFIE(bm.nb == 2 && bm.r[0].ecrasee && bm.r[0].ecrasee_sens_change && bm.r[0].ecrasee_par == 2);
		struct blocklist nm;
		VERIFIE(blocklist_lire_texte(mixte, strlen(mixte), &nm, &err));
		VERIFIE_ENTIERS(blocklist_quota_texte(&nm, "10.1.2.3"), 5);
		comparer_blocklist(&bm, &nm, &r);
		VERIFIE_ENTIERS(r.compte[REPRISE_REMARQUE], 2);
		VERIFIE_ENTIERS(rapport_ecarts(&r), 0);
		const struct reprise_element *e = element(&r, "10.0.0.0/8");
		VERIFIE(e != nullptr && strstr(e->detail, "changement de sens") != nullptr);
		rapport_liberer(&r);
		blocklist_liberer(&nm);
		ancienne_blocklist_liberer(&bm);
	}

	// Une règle changée ou retirée dans le nouveau : vue.
	const char *autre = "0.0.0.0/0 -1\n127.0.0.9 1\n10.9.0.0/16 4\n";
	blocklist_liberer(&nb);
	VERIFIE(blocklist_lire_texte(autre, strlen(autre), &nb, &err));
	comparer_blocklist(&b, &nb, &r);
	VERIFIE_ENTIERS(statut(&r, "127.0.0.9/32"), REPRISE_DIFFERENT);
	VERIFIE_ENTIERS(statut(&r, "10.0.0.0/8"), REPRISE_ABSENT);
	VERIFIE_ENTIERS(statut(&r, "10.9.0.0/16"), REPRISE_EN_PLUS);
	rapport_liberer(&r);
	blocklist_liberer(&nb);
	free(c);
	ancienne_blocklist_liberer(&b);

	// Un ou trois champs : l'ancien refuse tout le fichier.
	const char *mauvais = "127.0.0.1\n10.0.0.1 1 # note\n";
	VERIFIE(ancienne_blocklist_lire(mauvais, strlen(mauvais), &b));
	VERIFIE_ENTIERS(b.ligne_refusee, 1);
	comparer_blocklist(&b, nullptr, &r);
	VERIFIE_ENTIERS(r.compte[REPRISE_REFUSE], 1);
	rapport_liberer(&r);
	ancienne_blocklist_liberer(&b);
}

static void essai_table_ancienne(void)
{
	const char *t = "CAS;h;2101;X;Y;0;FRA;1;2;0.0.0.0;0;http://h/\r\n"
			"# commentaire\n"
			"   \n"
			"NET;N;x;B;N;http://n;http://n;n@n.invalid;none\n"
			"STR;BASE1;Paris;RTCM 3.3;;2;GPS;E;FRA;48.85;2.35;0;0;E;none;B;N;0;\n"
			"STR;B\xc3\xa9;UTF-8;RTCM 3.3;;2;GPS;E;FRA;45;4;0;0;E;none;B;N;0;\n"
			"STR;NEAR;n;RTCM 3.3;;2;GPS;E;FRA;46;2;1;0;g;none;B;N;0;no-near\n";
	struct ancienne_table a;
	VERIFIE(ancienne_table_lire(t, strlen(t), &a));
	VERIFIE_ENTIERS(a.ligne_refusee, 0);
	VERIFIE_ENTIERS(a.nb_entete, 3);
	VERIFIE_ENTIERS(a.nb_str, 3);
	struct sourcetable st;
	struct erreur err;
	VERIFIE(sourcetable_lire_texte(t, strlen(t), &st, &err));
	struct reprise_rapport r = {};
	comparer_table(&a, &st, &r);
	VERIFIE_ENTIERS(rapport_ecarts(&r), 0);
	VERIFIE_ENTIERS(r.compte[REPRISE_IDENTIQUE], 4); // en-têtes + 3 points de montage
	VERIFIE(element(&r, "B\\xc3\\xa9") != nullptr);  // nom échappé dans le rapport
	rapport_liberer(&r);
	sourcetable_liberer(&st);
	ancienne_table_liberer(&a);

	const char *doublon = "STR;D;premier;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\n"
			      "STR;COURT;c;RTCM 3\n"
			      "STR;D;second;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\n";
	VERIFIE(ancienne_table_lire(doublon, strlen(doublon), &a));
	VERIFIE_ENTIERS(a.ligne_refusee, 2);
	ancienne_table_liberer(&a);

	// Lignes que le nouveau refuse une par une (latitude « 48.85x », champ 12 « x »).
	const char *refus = "STR;A;a;RTCM;;2;GPS;N;FRA;48.85x;2;0;0;g;none;B;N;0;\n"
			    "STR;B;b;RTCM;;2;GPS;N;FRA;46;2;x;0;g;none;B;N;0;\n"
			    "STR;C;c;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\n";
	lignes_refusees(refus, strlen(refus), 's', "sourcetable", &r);
	VERIFIE_ENTIERS(r.compte[REPRISE_REFUSE], 2);
	rapport_liberer(&r);
}

// Plan de caster.yaml : booléens, port 0, chemins ; reste recopié octet pour octet.
static void essai_plan(void)
{
	const char *t = "\xEF\xBB\xBF# essai\r\n"
			"listen:\r\n"
			"  - port:\t0\t# port d'origine\r\n"
			"    ip: 127.0.0.1\r\n"
			"    no_adm: n\r\n"
			"    tls: \"no\"   # entre guillemets\r\n"
			"  - ip: 127.0.0.2\r\n"
			"    no_adm:\r\n"
			"    proxy_protocol: 0\r\n"
			"  - ip: 127.0.0.3\r\n"
			"    no_adm: TRUE\r\n"
			"    proxy_protocol: ~\r\n"
			"    tls: Off\r\n"
			"source_auth_file: /etc/ancien/source.auth\r\n"
			"sourcetable_file: 'table #1.dat'\r\n"
			"blocklist_file: blocklist\r\n"
			"graylog:\r\n"
			"  - host: 127.0.0.1\r\n"
			"    port: 12201\r\n"
			"    authorization: \"Basic jeton-factice\"\r\n"
			"node:\r\n"
			"  - host: 127.0.0.1\r\n"
			"    authorization: jeton-factice-noeud\r\n"
			"cle_inconnue: valeur-factice\r\n";
	struct plan p;
	struct erreur err;
	VERIFIE(plan_lire(t, strlen(t), &p, &err));
	VERIFIE_ENTIERS(p.nb_fichiers, 3);
	VERIFIE_CHAINES(p.fichiers[0].chemin_cle, "source_auth_file");
	VERIFIE_ENTIERS(p.fichiers[0].genre, FG_SOURCE_AUTH);
	VERIFIE_CHAINES(p.fichiers[1].valeur, "table #1.dat");
	VERIFIE(plan_nommer(&p, 0, "source.auth"));
	VERIFIE(plan_nommer(&p, 1, "table#1.dat"));
	VERIFIE(plan_nommer(&p, 2, "blocklist")); // même nom : rien à corriger
	// port 0, no_adm n, no_adm vide, proxy_protocol 0, proxy_protocol ~, deux chemins.
	VERIFIE_ENTIERS(p.nb_correctifs, 7);
	size_t n = 0;
	char *c = plan_appliquer(&p, t, strlen(t), &n, &err);
	VERIFIE(c != nullptr);
	if (c == nullptr) {
		plan_liberer(&p);
		return;
	}
	VERIFIE(memcmp(c, "\xEF\xBB\xBF# essai\r\n", 12) == 0);
	VERIFIE(strstr(c, "  - port:\t2101\t# port d'origine\r\n") != nullptr);
	VERIFIE(strstr(c, "    no_adm: true\r\n    tls: \"no\"   # entre guillemets\r\n") != nullptr);
	VERIFIE(strstr(c, "    no_adm: true\r\n    proxy_protocol: false\r\n") != nullptr);
	VERIFIE(strstr(c, "    no_adm: TRUE\r\n    proxy_protocol: true\r\n    tls: Off\r\n") != nullptr);
	VERIFIE(strstr(c, "source_auth_file: source.auth\r\n") != nullptr);
	VERIFIE(strstr(c, "sourcetable_file: \"table#1.dat\"\r\n") != nullptr);
	VERIFIE(strstr(c, "jeton-factice-noeud") != nullptr); // sans équivalent : gardé

	// Le nouveau texte relu : chaque valeur au même sens ; rapport sans aucun secret.
	struct yaml_noeud *nv = yaml_lire(c, n, &err);
	VERIFIE(nv != nullptr);
	struct reprise_rapport r = {};
	plan_comparer(&p, nv, &r);
	VERIFIE_ENTIERS(statut(&r, "listen[0].port"), REPRISE_CONVERTI);
	VERIFIE_ENTIERS(statut(&r, "listen[0].ip"), REPRISE_IDENTIQUE);
	VERIFIE_ENTIERS(statut(&r, "listen[0].tls"), REPRISE_IDENTIQUE);
	VERIFIE_ENTIERS(statut(&r, "listen[1].no_adm"), REPRISE_CONVERTI);
	VERIFIE_ENTIERS(statut(&r, "listen[2].no_adm"), REPRISE_IDENTIQUE);
	VERIFIE_ENTIERS(statut(&r, "listen[2].tls"), REPRISE_IDENTIQUE);
	VERIFIE_ENTIERS(statut(&r, "sourcetable_file"), REPRISE_CONVERTI);
	VERIFIE_ENTIERS(statut(&r, "blocklist_file"), REPRISE_IDENTIQUE);
	VERIFIE_ENTIERS(statut(&r, "graylog[0].authorization"), REPRISE_IDENTIQUE);
	VERIFIE_ENTIERS(statut(&r, "node"), REPRISE_SANS_EQUIVALENT);
	VERIFIE_ENTIERS(statut(&r, "cle_inconnue"), REPRISE_INCONNU);
	VERIFIE_ENTIERS(r.compte[REPRISE_CONVERTI], 7);
	VERIFIE_ENTIERS(rapport_ecarts(&r), 2);
	VERIFIE(sans_secret(&r, "factice"));
	rapport_liberer(&r);
	yaml_liberer(nv);

	// Le nouveau caster lit les booléens convertis (un seul refus attendu : aucun).
	struct caster_config cfg;
	VERIFIE(config_lire_texte(c, n, &cfg, &err));
	VERIFIE_ENTIERS(cfg.nb_listen, 3);
	VERIFIE_ENTIERS(cfg.listen[0].port, 2101);
	VERIFIE(cfg.listen[0].no_adm);
	VERIFIE(!cfg.listen[0].tls);
	VERIFIE(cfg.listen[1].no_adm);
	VERIFIE(!cfg.listen[1].proxy_protocol);
	VERIFIE(cfg.listen[2].proxy_protocol);
	config_liberer(&cfg);

	// Changé à la main dans le nouveau : vu, sans recopier un secret.
	const char *change = "listen:\n  - port: 2101\n    ip: 127.0.0.9\n";
	nv = yaml_lire(change, strlen(change), &err);
	VERIFIE(nv != nullptr);
	plan_comparer(&p, nv, &r);
	VERIFIE_ENTIERS(statut(&r, "listen[0].ip"), REPRISE_DIFFERENT);
	VERIFIE_ENTIERS(statut(&r, "listen[0].no_adm"), REPRISE_ABSENT);
	VERIFIE_ENTIERS(statut(&r, "listen[1]"), REPRISE_ABSENT);
	VERIFIE_ENTIERS(statut(&r, "graylog"), REPRISE_ABSENT);
	VERIFIE_ENTIERS(statut(&r, "node"), REPRISE_DIFFERENT);
	VERIFIE(sans_secret(&r, "factice"));
	rapport_liberer(&r);
	yaml_liberer(nv);

	free(c);
	plan_liberer(&p);
}

// Un secret mal comparé ne doit jamais être recopié, même quand il diffère.
static void essai_plan_secret_different(void)
{
	const char *t = "graylog:\n  - host: h\n    port: 1\n    authorization: ancien-jeton-factice\n";
	const char *u = "graylog:\n  - host: h\n    port: 1\n    authorization: nouveau-jeton-factice\n";
	struct plan p;
	struct erreur err;
	VERIFIE(plan_lire(t, strlen(t), &p, &err));
	struct yaml_noeud *nv = yaml_lire(u, strlen(u), &err);
	struct reprise_rapport r = {};
	plan_comparer(&p, nv, &r);
	VERIFIE_ENTIERS(statut(&r, "graylog[0].authorization"), REPRISE_DIFFERENT);
	VERIFIE(sans_secret(&r, "jeton"));
	rapport_liberer(&r);
	yaml_liberer(nv);
	plan_liberer(&p);
}

// Valeur écrite seule sur la ligne après sa clé (admis par le sous-ensemble YAML) : corrigée sur
// sa propre ligne (cas trouvé par fuzz_reprise).
static void essai_plan_valeur_ligne_suivante(void)
{
	const char *t = "source_auth_file:\n    /etc/ancien/source.auth   # note\nlisten:\n  - ip: 127.0.0.1\n    no_adm:\n"
			"      nope\n";
	struct plan p;
	struct erreur err;
	VERIFIE(plan_lire(t, strlen(t), &p, &err));
	VERIFIE_ENTIERS(p.nb_fichiers, 1);
	VERIFIE(plan_nommer(&p, 0, "source.auth"));
	size_t n = 0;
	char *c = plan_appliquer(&p, t, strlen(t), &n, &err);
	VERIFIE(c != nullptr);
	VERIFIE_CHAINES(c, "source_auth_file:\n    source.auth   # note\nlisten:\n  - ip: 127.0.0.1\n    no_adm:\n"
			   "      true\n");
	struct yaml_noeud *nv = yaml_lire(c, n, &err);
	VERIFIE(nv != nullptr);
	struct reprise_rapport r = {};
	plan_comparer(&p, nv, &r);
	VERIFIE_ENTIERS(statut(&r, "source_auth_file"), REPRISE_CONVERTI);
	VERIFIE_ENTIERS(statut(&r, "listen[0].no_adm"), REPRISE_CONVERTI);
	VERIFIE_ENTIERS(rapport_ecarts(&r), 0);
	rapport_liberer(&r);
	yaml_liberer(nv);
	free(c);
	plan_liberer(&p);
}

static void essai_plan_refus(void)
{
	struct plan p;
	struct erreur err;
	const char *ancre = "listen: &a\n  - ip: 127.0.0.1\n";
	VERIFIE(!plan_lire(ancre, strlen(ancre), &p, &err));
	VERIFIE_ENTIERS(err.ligne, 1);
	// Vide : rien à reprendre, rien à comparer.
	VERIFIE(plan_lire("", 0, &p, &err));
	VERIFIE_ENTIERS(p.nb_fichiers, 0);
	size_t n = 1;
	char *c = plan_appliquer(&p, "", 0, &n, &err);
	VERIFIE(c != nullptr);
	VERIFIE_ENTIERS(n, 0);
	free(c);
	plan_liberer(&p);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_echapper);
	ESSAI(essai_auth_ancien);
	ESSAI(essai_comparer_comptes);
	ESSAI(essai_blocklist_ancienne);
	ESSAI(essai_table_ancienne);
	ESSAI(essai_plan);
	ESSAI(essai_plan_secret_different);
	ESSAI(essai_plan_valeur_ligne_suivante);
	ESSAI(essai_plan_refus);
	return harnais_bilan();
}
