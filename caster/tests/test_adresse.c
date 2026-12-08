// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais des adresses, préfixes, ligne PROXY v1 (sondes p22, banc 07) et du compte des
// connexions par adresse (src/net/).

#define _POSIX_C_SOURCE 200809L

#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

#include "harnais.h"
#include "net/adresse.h"
#include "net/quota.h"

static void essai_ecriture(void)
{
	struct adresse a;
	char t[ADRESSE_TEXTE_MAX];
	VERIFIE(adresse_lire("127.0.0.1", &a));
	a.port = 24100;
	adresse_ecrire(&a, t, sizeof t);
	VERIFIE_CHAINES(t, "127.0.0.1:24100");
	// IPv6 : « adresse.port », forme de l'actuel (p22 : « 2001:db8::1.0 »).
	VERIFIE(adresse_lire("2001:db8::1", &a));
	VERIFIE_ENTIERS(a.famille, AF_INET6);
	adresse_ecrire(&a, t, sizeof t);
	VERIFIE_CHAINES(t, "2001:db8::1.0");
	VERIFIE(!adresse_lire("pas-une-adresse", &a));
	VERIFIE(!adresse_lire("127.1", &a));
	VERIFIE(!adresse_lire("", &a));
	struct adresse b;
	VERIFIE(adresse_lire("::", &a));
	VERIFIE(adresse_lire("0::0", &b));
	VERIFIE(adresse_egale(&a, &b));
	VERIFIE(adresse_lire("0.0.0.0", &b));
	VERIFIE(!adresse_egale(&a, &b));
}

static void essai_prefixes(void)
{
	struct prefixe p;
	struct adresse a;
	VERIFIE(prefixe_lire("127.0.0.1", &p));
	VERIFIE_ENTIERS(p.longueur, 32);
	VERIFIE(adresse_lire("127.0.0.1", &a));
	VERIFIE(prefixe_contient(&p, &a));
	VERIFIE(adresse_lire("127.0.0.2", &a));
	VERIFIE(!prefixe_contient(&p, &a));
	VERIFIE(prefixe_lire("172.31.254.0/23", &p));
	VERIFIE(adresse_lire("172.31.255.200", &a));
	VERIFIE(prefixe_contient(&p, &a));
	VERIFIE(adresse_lire("172.31.253.1", &a));
	VERIFIE(!prefixe_contient(&p, &a));
	VERIFIE(adresse_lire("172.31.126.1", &a)); // même 7 bits bas du 3e octet : le masque compte
	VERIFIE(!prefixe_contient(&p, &a));
	VERIFIE(adresse_lire("172.31.254.1", &a));
	VERIFIE(prefixe_contient(&p, &a));
	VERIFIE(prefixe_lire("0.0.0.0/0", &p));
	VERIFIE(prefixe_contient(&p, &a));
	VERIFIE(adresse_lire("::1", &a));
	VERIFIE(!prefixe_contient(&p, &a)); // autre famille
	VERIFIE(prefixe_lire("2001:db8::/32", &p));
	VERIFIE(adresse_lire("2001:db8:1::5", &a));
	VERIFIE(prefixe_contient(&p, &a));
	VERIFIE(!prefixe_lire("127.0.0.5/24", &p)); // bits d'hôte
	VERIFIE(!prefixe_lire("127.0.0.0/33", &p));
	VERIFIE(!prefixe_lire("127.0.0.0/", &p));
	VERIFIE(!prefixe_lire("127.0.0.0/1x", &p));
	VERIFIE(!prefixe_lire("x/8", &p));
	VERIFIE(!prefixe_lire("", &p));
	// « ::ffff:a.b.c.d[/n] » (n ≥ 96) : le préfixe IPv4, comme les adresses ramenées à l'IPv4
	// (relecture de la PR 29 : un mandataire de confiance écrit ainsi ne s'appliquait à rien).
	VERIFIE(prefixe_lire("::ffff:127.0.0.1", &p));
	VERIFIE_ENTIERS(p.famille, AF_INET);
	VERIFIE_ENTIERS(p.longueur, 32);
	VERIFIE(adresse_lire("127.0.0.1", &a));
	VERIFIE(prefixe_contient(&p, &a));
	VERIFIE(prefixe_lire("::ffff:192.0.2.0/120", &p));
	VERIFIE_ENTIERS(p.famille, AF_INET);
	VERIFIE_ENTIERS(p.longueur, 24);
	VERIFIE(adresse_lire("192.0.2.200", &a));
	VERIFIE(prefixe_contient(&p, &a));
	VERIFIE(adresse_lire("192.0.3.1", &a));
	VERIFIE(!prefixe_contient(&p, &a));
	VERIFIE(prefixe_lire("::ffff:0.0.0.0/96", &p)); // toutes les IPv4
	VERIFIE_ENTIERS(p.famille, AF_INET);
	VERIFIE_ENTIERS(p.longueur, 0);
	VERIFIE(prefixe_contient(&p, &a));
	// Plus court que /96 : reste IPv6 et ne couvre pas les IPv4 (comparées en IPv4).
	VERIFIE(prefixe_lire("::/0", &p));
	VERIFIE_ENTIERS(p.famille, AF_INET6);
	VERIFIE(!prefixe_contient(&p, &a));
	VERIFIE(!prefixe_lire("::ffff:127.0.0.1/97", &p)); // bits d'hôte, comme avant
	// Préfixe IPv6 de moins de /96 qui contient ::ffff:0.0.0.0/96 : à dire au chargement.
	static const struct {
		const char *texte;
		bool court;
	} courts[] = {{"::/0", true},		 {"::/8", true},	 {"::/80", true},  {"::fffe:0:0/95", true},
		      {"::ffff:0.0.0.0/96", false}, {"2001:db8::/32", false}, {"::1", false}, {"0.0.0.0/0", false},
		      {"::/95", false}, {"::fffe:0:0/96", false}, {"1::/16", false}};
	for (size_t k = 0; k < sizeof courts / sizeof courts[0]; k++) {
		bool lu = prefixe_lire(courts[k].texte, &p);
		VERIFIE(lu);
		VERIFIE(!lu || prefixe_ipv6_court(p.famille, p.octets, p.longueur) == courts[k].court);
	}
}

static void essai_proxy_v1(void)
{
	struct adresse a;
	char t[ADRESSE_TEXTE_MAX];
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY TCP4 192.0.2.10 127.0.0.1 40000 2101", &a), PROXY_ADRESSE);
	adresse_ecrire(&a, t, sizeof t);
	VERIFIE_CHAINES(t, "192.0.2.10:0"); // banc 07 x1 : port 0
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY TCP6 2001:db8::1 ::1 40000 2101", &a), PROXY_ADRESSE);
	VERIFIE_ENTIERS(a.famille, AF_INET6);
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY TCP4 192.0.2.10 127.0.0.1 abc 2101", &a), PROXY_ADRESSE); // p22
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY UNKNOWN", &a), PROXY_INCONNU);
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY UNKNOWN ffff::1 ffff::2 1 2", &a), PROXY_INCONNU);
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY TCP4 pas-une-adresse 127.0.0.1 1 2", &a), PROXY_INVALIDE);
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY TCP4 192.0.2.10 127.0.0.1 40000", &a), PROXY_INVALIDE);
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY TCP4 192.0.2.10 127.0.0.1 1 2 3", &a), PROXY_INVALIDE);
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY TCP6 192.0.2.10 ::1 1 2", &a), PROXY_INVALIDE);
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY UDP4 192.0.2.10 127.0.0.1 1 2", &a), PROXY_INVALIDE);
	VERIFIE_ENTIERS(proxy_v1_lire("PROXY UNKNOWNX", &a), PROXY_INVALIDE);
	VERIFIE_ENTIERS(proxy_v1_lire("proxy TCP4 192.0.2.10 127.0.0.1 1 2", &a), PROXY_ABSENTE);
	VERIFIE_ENTIERS(proxy_v1_lire("GET / HTTP/1.0", &a), PROXY_ABSENTE);
	VERIFIE_ENTIERS(proxy_v1_lire("", &a), PROXY_ABSENTE);
	char long_[300];
	memset(long_, 'x', sizeof long_ - 1);
	memcpy(long_, "PROXY TCP4 ", 11);
	long_[sizeof long_ - 1] = '\0';
	VERIFIE_ENTIERS(proxy_v1_lire(long_, &a), PROXY_INVALIDE);
}

static void essai_quotas(void)
{
	struct quotas q;
	VERIFIE(quotas_init(&q, 7));
	struct adresse a;
	struct adresse b;
	VERIFIE(adresse_lire("192.0.2.5", &a));
	VERIFIE(adresse_lire("2001:db8::5", &b));
	uint32_t n = 0;
	a.port = 1000;
	VERIFIE(quotas_ajouter(&q, &a, &n));
	VERIFIE_ENTIERS(n, 1);
	a.port = 2000; // le port ne compte pas
	VERIFIE(quotas_ajouter(&q, &a, &n));
	VERIFIE_ENTIERS(n, 2);
	VERIFIE(quotas_ajouter(&q, &b, &n));
	VERIFIE_ENTIERS(n, 1);
	VERIFIE_ENTIERS(quotas_compte(&q, &a), 2);
	quotas_retirer(&q, &a);
	VERIFIE_ENTIERS(quotas_compte(&q, &a), 1);
	quotas_retirer(&q, &a);
	VERIFIE_ENTIERS(quotas_compte(&q, &a), 0);
	VERIFIE_ENTIERS(q.nb_entrees, 1);
	quotas_retirer(&q, &a); // sans effet
	for (int k = 0; k < 300; k++) {
		struct adresse c = {.famille = AF_INET, .octets = {10, 0, (unsigned char)(k >> 8), (unsigned char)k}};
		VERIFIE(quotas_ajouter(&q, &c, &n));
	}
	VERIFIE_ENTIERS(q.nb_entrees, 301);
	quotas_liberer(&q);
	VERIFIE(q.cases == nullptr);
	VERIFIE(!quotas_ajouter(&q, &a, &n)); // table non initialisée
}

// Adresse IPv4 écrite en IPv6 ramenée à l'IPv4 ; clé de compte d'un client (quota, bannissement).
static void essai_normalisation(void)
{
	static const unsigned char zeros[12] = {};
	struct adresse a;
	struct adresse b;
	char t[ADRESSE_TEXTE_MAX];
	VERIFIE(adresse_lire("::ffff:192.0.2.9", &a));
	VERIFIE_ENTIERS(a.famille, AF_INET6);
	a.port = 4000;
	adresse_normaliser(&a);
	VERIFIE_ENTIERS(a.famille, AF_INET);
	VERIFIE(memcmp(a.octets + 4, zeros, sizeof zeros) == 0);
	adresse_ecrire(&a, t, sizeof t);
	VERIFIE_CHAINES(t, "192.0.2.9:4000"); // port gardé
	VERIFIE(adresse_lire("192.0.2.9", &b));
	VERIFIE(adresse_egale(&a, &b));
	VERIFIE(adresse_lire("0:0:0:0:0:ffff:c000:209", &a)); // la même, écrite autrement
	adresse_normaliser(&a);
	VERIFIE(adresse_egale(&a, &b));
	// Sans effet : IPv4, IPv6 ordinaire, formes voisines qui ne sont pas « ::ffff:a.b.c.d ».
	static const char *const inchangees[] = {"192.0.2.9", "2001:db8::1", "::1", "::", "::192.0.2.9",
						 "::fffe:192.0.2.9", "::1:ffff:192.0.2.9", "ffff::192.0.2.9"};
	for (size_t k = 0; k < sizeof inchangees / sizeof inchangees[0]; k++) {
		VERIFIE(adresse_lire(inchangees[k], &a));
		b = a;
		adresse_normaliser(&a);
		VERIFIE(a.famille == b.famille && memcmp(a.octets, b.octets, sizeof a.octets) == 0);
	}
	// Clé : IPv6 par /64 ; IPv4 entière ; « ::ffff:a.b.c.d » comme l'IPv4 ; port 0.
	struct adresse c1;
	struct adresse c2;
	VERIFIE(adresse_lire("2001:db8:1:2:3:4:5:6", &a));
	a.port = 77;
	adresse_cle(&a, &c1);
	VERIFIE_ENTIERS(c1.port, 0);
	VERIFIE_ENTIERS(c1.famille, AF_INET6);
	VERIFIE(memcmp(c1.octets + 8, zeros, 8) == 0);
	VERIFIE(adresse_lire("2001:db8:1:2::1", &b));
	adresse_cle(&b, &c2);
	VERIFIE(adresse_egale(&c1, &c2)); // même /64
	VERIFIE(adresse_lire("2001:db8:1:3::1", &b));
	adresse_cle(&b, &c2);
	VERIFIE(!adresse_egale(&c1, &c2)); // /64 voisin
	VERIFIE(adresse_lire("192.0.2.9", &a));
	adresse_cle(&a, &c1);
	VERIFIE(adresse_lire("192.0.2.10", &b));
	adresse_cle(&b, &c2);
	VERIFIE(!adresse_egale(&c1, &c2)); // IPv4 : adresse entière
	VERIFIE(adresse_lire("::ffff:192.0.2.9", &b));
	adresse_cle(&b, &c2);
	VERIFIE(adresse_egale(&c1, &c2));
	VERIFIE_ENTIERS(c2.famille, AF_INET);
	// Quota compté sous la clé : deux adresses d'un même /64 comptent ensemble.
	struct quotas q;
	uint32_t n = 0;
	VERIFIE(quotas_init(&q, 7));
	VERIFIE(adresse_lire("2001:db8:1:2::1", &a));
	adresse_cle(&a, &c1);
	VERIFIE(quotas_ajouter(&q, &c1, &n));
	VERIFIE(adresse_lire("2001:db8:1:2::2", &a));
	adresse_cle(&a, &c1);
	VERIFIE(quotas_ajouter(&q, &c1, &n));
	VERIFIE_ENTIERS(n, 2);
	VERIFIE_ENTIERS(q.nb_entrees, 1);
	quotas_liberer(&q);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_ecriture);
	ESSAI(essai_prefixes);
	ESSAI(essai_proxy_v1);
	ESSAI(essai_quotas);
	ESSAI(essai_normalisation);
	return harnais_bilan();
}
