// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais des fonctions pures du générateur de charge (tests/charge_outils.c) : sans elles justes,
// les pertes et latences qu'il compte ne voudraient rien dire.

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "charge_outils.h"
#include "commun/gga.h"
#include "harnais.h"
#include "rtcm/decoupe.h"

// Trame écrite, découpée, relue : marque intacte, CRC juste, longueur exacte.
static void essai_trame_aller_retour(void)
{
	uint8_t t[CHARGE_TRAME_MAX];
	struct charge_marque m = {.source = 0x40000007, .numero = 123456, .heure_ns = 0x0123456789ABCDEFULL};
	size_t n = charge_trame(t, 1077, 420, &m);
	VERIFIE_ENTIERS(n, 426);
	VERIFIE_ENTIERS(t[0], 0xD3);
	size_t lu = 0;
	bool juste = false;
	VERIFIE(charge_decouper(t, n, &lu, &juste) == CHARGE_TRAME);
	VERIFIE_ENTIERS(lu, n);
	VERIFIE(juste);
	uint16_t type = 0;
	struct charge_marque r = {0};
	VERIFIE(charge_lire_marque(t, n, &type, &r));
	VERIFIE_ENTIERS(type, 1077);
	VERIFIE_ENTIERS(r.source, m.source);
	VERIFIE_ENTIERS(r.numero, m.numero);
	VERIFIE(r.heure_ns == m.heure_ns);
	// Bornes de la charge utile.
	VERIFIE_ENTIERS(charge_trame(t, 1005, CHARGE_MARQUE_OCTETS - 1, &m), 0);
	VERIFIE_ENTIERS(charge_trame(t, 1005, 1024, &m), 0);
	VERIFIE_ENTIERS(charge_trame(t, 4096, 100, &m), 0);
	VERIFIE_ENTIERS(charge_trame(t, 1005, 1023, &m), 1029);
	VERIFIE_ENTIERS(charge_trame(t, 1005, CHARGE_MARQUE_OCTETS, &m), CHARGE_MARQUE_OCTETS + 6);
}

// Le lecteur RTCM du caster (src/rtcm/decoupe.c) lit les trames de l'outil comme des trames
// justes, du type annoncé : ce que relaie le caster est bien ce que l'outil compte.
static void essai_trame_lue_par_le_caster(void)
{
	uint8_t t[CHARGE_TRAME_MAX];
	struct charge_marque m = {.source = 3, .numero = 9, .heure_ns = 42};
	size_t n = charge_trame(t, 1127, 330, &m);
	struct rtcm_decoupe d;
	rtcm_decoupe_init(&d);
	size_t consomme = 0;
	struct rtcm_paquet p;
	VERIFIE(rtcm_decoupe_avancer(&d, t, n, &consomme, &p));
	VERIFIE_ENTIERS(consomme, n);
	VERIFIE(p.genre == RTCM_TRAME);
	VERIFIE_ENTIERS(p.longueur, n);
	VERIFIE_ENTIERS(p.type, 1127);
	VERIFIE_ENTIERS(charge_crc24q(t, n - 3), rtcm_crc24q(t, n - 3));
}

// CRC-24Q : trame vide bien connue « D3 00 00 47 EA 4B » ; un octet changé donne un CRC faux.
static void essai_crc(void)
{
	static const uint8_t vide[] = {0xD3, 0x00, 0x00};
	VERIFIE_ENTIERS(charge_crc24q(vide, sizeof vide), 0x47EA4B);
	uint8_t t[CHARGE_TRAME_MAX];
	struct charge_marque m = {.source = 1, .numero = 2, .heure_ns = 3};
	size_t n = charge_trame(t, 1005, 40, &m);
	t[10] ^= 1;
	size_t lu = 0;
	bool juste = true;
	VERIFIE(charge_decouper(t, n, &lu, &juste) == CHARGE_TRAME);
	VERIFIE(!juste);
	VERIFIE_ENTIERS(lu, n);   // aucun 0xD3 dans la trame : jusqu'à sa fin
	// Faux début de trame (0xD3 suivi d'une longueur qui avale la vraie trame) : recalage sur
	// le 0xD3 suivant, la vraie trame est lue entière et juste.
	uint8_t f[2 * CHARGE_TRAME_MAX];
	f[0] = 0xD3;
	f[1] = 0x00;
	f[2] = 0x30;   // 48 octets annoncés
	size_t v = charge_trame(f + 3, 1077, 100, &m);
	VERIFIE(charge_decouper(f, 3 + v, &lu, &juste) == CHARGE_TRAME);
	VERIFIE(!juste);
	VERIFIE_ENTIERS(lu, 3);
	VERIFIE(charge_decouper(f + 3, v, &lu, &juste) == CHARGE_TRAME);
	VERIFIE(juste);
	VERIFIE_ENTIERS(lu, v);
}

// Découpage d'un flux : texte hors trame, trame coupée, deux trames collées.
static void essai_decoupe(void)
{
	uint8_t f[3 * CHARGE_TRAME_MAX];
	struct charge_marque m = {.source = 1, .numero = 1, .heure_ns = 1};
	f[0] = 'a';
	f[1] = 'b';
	f[2] = 'c';
	size_t a = charge_trame(f + 3, 1077, 100, &m);
	m.numero = 2;
	size_t b = charge_trame(f + 3 + a, 1087, 50, &m);
	size_t total = 3 + a + b;
	size_t lu = 0;
	bool juste = false;
	VERIFIE(charge_decouper(f, total, &lu, &juste) == CHARGE_HORS);
	VERIFIE_ENTIERS(lu, 3);
	VERIFIE(charge_decouper(f + 3, 2, &lu, &juste) == CHARGE_BESOIN);
	VERIFIE(charge_decouper(f + 3, a - 1, &lu, &juste) == CHARGE_BESOIN);
	VERIFIE(charge_decouper(f + 3, total - 3, &lu, &juste) == CHARGE_TRAME);
	VERIFIE_ENTIERS(lu, a);
	VERIFIE(juste);
	VERIFIE(charge_decouper(f + 3 + a, b, &lu, &juste) == CHARGE_TRAME);
	VERIFIE_ENTIERS(lu, b);
	VERIFIE(charge_decouper(f, 0, &lu, &juste) == CHARGE_BESOIN);
	// Texte seul, sans 0xD3 : tout est hors trame.
	VERIFIE(charge_decouper((const uint8_t *)"xyz", 3, &lu, &juste) == CHARGE_HORS);
	VERIFIE_ENTIERS(lu, 3);
	// Trame sans marque : lue, mais pas comptée comme marquée.
	uint8_t nue[] = {0xD3, 0x00, 0x02, 0x3E, 0xD0, 0, 0, 0};
	uint16_t type = 0;
	struct charge_marque r;
	VERIFIE(!charge_lire_marque(nue, sizeof nue, &type, &r));
}

// Suivi d'un rover : trous, désordre, bascule, autre base, pertes de fin.
static void essai_suivi(void)
{
	struct charge_suivi s = {0};
	struct charge_bilan b = {0};
	VERIFIE_ENTIERS(charge_pertes_fin(&s, 10), 0);
	static const uint32_t numeros[] = {7, 8, 9, 12, 12, 11, 13};
	for (size_t k = 0; k < sizeof numeros / sizeof numeros[0]; k++) {
		struct charge_marque m = {.source = 4, .numero = numeros[k]};
		charge_suivre(&s, &m, true, &b);
	}
	VERIFIE_ENTIERS(b.trous, 1);       // 10 et 11 manquaient quand 12 est arrivée ; 11 est venue
	VERIFIE_ENTIERS(b.retards, 1);     // 11 : en retard, plus comptée perdue
	VERIFIE_ENTIERS(b.doubles, 1);     // 12 deux fois
	VERIFIE_ENTIERS(b.bascules, 0);
	VERIFIE_ENTIERS(b.autre_base, 0);
	VERIFIE_ENTIERS(charge_pertes_fin(&s, 13), 0);
	VERIFIE_ENTIERS(charge_pertes_fin(&s, 16), 3);
	// Autre source : bascule, comptée « autre base » si elle n'était pas attendue ; sa suite
	// repart de son premier numéro reçu (aucun trou compté entre deux sources).
	struct charge_marque m = {.source = 5, .numero = 1000};
	charge_suivre(&s, &m, false, &b);
	m.numero = 1001;
	charge_suivre(&s, &m, false, &b);
	VERIFIE_ENTIERS(b.bascules, 1);
	VERIFIE_ENTIERS(b.autre_base, 1);
	VERIFIE_ENTIERS(b.trous, 1);
	VERIFIE_ENTIERS(charge_pertes_fin(&s, 1004), 3);
	// Fenêtre de 64 : 1001 + 70 saute 69 trames ; 1002 (69 en arrière) n'est plus suivie : en
	// retard, la perte reste ; 1070 (1 en arrière) : retard, perte retirée ; encore : double.
	m.numero = 1071;
	charge_suivre(&s, &m, false, &b);
	VERIFIE_ENTIERS(b.trous, 70);
	m.numero = 1002;
	charge_suivre(&s, &m, false, &b);
	VERIFIE_ENTIERS(b.retards, 2);
	VERIFIE_ENTIERS(b.trous, 70);
	m.numero = 1070;
	charge_suivre(&s, &m, false, &b);
	VERIFIE_ENTIERS(b.retards, 3);
	VERIFIE_ENTIERS(b.trous, 69);
	charge_suivre(&s, &m, false, &b);
	VERIFIE_ENTIERS(b.doubles, 2);
	VERIFIE_ENTIERS(b.trous, 69);
}

// Fin des en-têtes : NTRIP 1 avec ou sans ligne vide, données collées, NTRIP 2 et chunked.
static void essai_entete(void)
{
	size_t fin = 0;
	bool ch = true;
	bool lv = true;
	struct {
		const char *texte;
		size_t n;
		size_t fin;
		enum charge_reponse attendu;
		bool chunked, ligne_vide;
	} cas[] = {
		{"ICY 200 OK\r\n\r\n", 14, 14, CHARGE_REPONSE_OK, false, false},
		{"ICY 200 OK\r\n", 12, 12, CHARGE_REPONSE_OK, false, true},
		{"ICY 200 OK\r\n\xD3\x00\x13", 15 /* octet nul */, 12, CHARGE_REPONSE_OK, false, false},
		{"ICY 200 OK\r\n\r", 13, 0, CHARGE_REPONSE_BESOIN, false, false},
		{"ICY 200 OK\r\n\r\n\r\n", 16, 14, CHARGE_REPONSE_OK, false, false},
		{"ICY 200 O", 9, 0, CHARGE_REPONSE_BESOIN, false, false},
		{"SOURCETABLE 200 OK\r\n", 20, 0, CHARGE_REPONSE_REFUS, false, false},
		{"ERROR - Bad Password\r\n", 22, 0, CHARGE_REPONSE_REFUS, false, false},
		{"HTTP/1.1 404 Not Found\r\n\r\n", 26, 0, CHARGE_REPONSE_REFUS, false, false},
		{"HTTP/1.1 200 OK\r\nServer: x\r\n", 28, 0, CHARGE_REPONSE_BESOIN, false, false},
		{"HTTP/1.1 200 OK\r\nServer: x\r\n\r\n\xD3", 31, 30, CHARGE_REPONSE_OK, false, false},
		{"HTTP/1.1 200 OK\r\nTRANSFER-Encoding:  Chunked\r\n\r\n", 48, 48, CHARGE_REPONSE_OK, true, false},
		{"HTTP/1.0 200 OK\r\nX-Transfer-Encoding: chunked\r\n\r\n", 49, 49, CHARGE_REPONSE_OK, false, false},
	};
	for (size_t k = 0; k < sizeof cas / sizeof cas[0]; k++) {
		if (k != 2) {   // le cas 2 porte un octet nul
			VERIFIE_ENTIERS(strlen(cas[k].texte), cas[k].n);
		}
		enum charge_reponse r = charge_fin_entete((const uint8_t *)cas[k].texte, cas[k].n, &fin, &ch, &lv);
		VERIFIE_ENTIERS(r, cas[k].attendu);
		if (r == CHARGE_REPONSE_OK) {
			VERIFIE_ENTIERS(fin, cas[k].fin);
			VERIFIE(ch == cas[k].chunked);
			VERIFIE(lv == cas[k].ligne_vide);
		}
	}
}

// Décodage chunked : d'un bloc, puis octet par octet (même sortie), fin, erreurs.
static void essai_chunked(void)
{
	static const char flux[] = "5\r\nabcde\r\n3;ext=1\r\nfgh\r\nA\r\n0123456789\r\n0\r\n\r\n";
	uint8_t sortie[64];
	size_t n = 0;
	struct charge_chunk c = {0};
	VERIFIE_ENTIERS(charge_dechunk(&c, (const uint8_t *)flux, sizeof flux - 1, sortie, &n), 1);
	VERIFIE_ENTIERS(n, 18);
	VERIFIE(memcmp(sortie, "abcdefgh0123456789", 18) == 0);
	struct charge_chunk d = {0};
	size_t total = 0;
	int e = 0;
	for (size_t i = 0; i < sizeof flux - 1 && e == 0; i++) {
		size_t k = 0;
		e = charge_dechunk(&d, (const uint8_t *)flux + i, 1, sortie + total, &k);
		total += k;
	}
	VERIFIE_ENTIERS(e, 1);
	VERIFIE_ENTIERS(total, 18);
	VERIFIE(memcmp(sortie, "abcdefgh0123456789", 18) == 0);
	static const char *faux[] = {"zz\r\n", "\r\n", "5\r\nabcdeXY", "5\rX", "1000001\r\n", "-1\r\n"};
	for (size_t k = 0; k < sizeof faux / sizeof faux[0]; k++) {
		struct charge_chunk f = {0};
		VERIFIE_ENTIERS(charge_dechunk(&f, (const uint8_t *)faux[k], strlen(faux[k]), sortie, &n), -1);
	}
	struct charge_chunk g = {0};
	VERIFIE_ENTIERS(charge_dechunk(&g, (const uint8_t *)"1000000\r\n", 9, sortie, &n), 0);   // 2^24 : admis
}

// Chemin d'une requête VBS (forme écrite par le caster, docs/contrats/ntrip.md § 6).
static void essai_chemin_vbs(void)
{
	double lat = 0;
	double lon = 0;
	static const char req[] = "GET /46.099998/-4.840000/147.0?c=3.1 HTTP/1.1\r\n";
	VERIFIE(charge_chemin_vbs((const uint8_t *)req, sizeof req - 1, &lat, &lon));
	VERIFIE(fabs(lat - 46.099998) < 1e-9 && fabs(lon + 4.84) < 1e-9);
	VERIFIE(!charge_chemin_vbs((const uint8_t *)"GET /VBS HTTP/1.1", 17, &lat, &lon));
	VERIFIE(!charge_chemin_vbs((const uint8_t *)"GET /46.1/", 10, &lat, &lon));
	VERIFIE(!charge_chemin_vbs((const uint8_t *)"POST /1/2/3", 11, &lat, &lon));
	VERIFIE(!charge_chemin_vbs((const uint8_t *)"GET /99/2/3", 11, &lat, &lon));
}

// Histogramme : cases contiguës, quantiles à moins de 1,6 % près, jamais au-delà du maximum.
static void essai_histo(void)
{
	VERIFIE_ENTIERS(charge_histo_case(0), 0);
	VERIFIE_ENTIERS(charge_histo_case(127), 127);
	VERIFIE_ENTIERS(charge_histo_case(128), 128);
	VERIFIE_ENTIERS(charge_histo_case(129), 128);
	VERIFIE_ENTIERS(charge_histo_case(130), 129);
	VERIFIE_ENTIERS(charge_histo_case(255), 191);
	VERIFIE_ENTIERS(charge_histo_case(256), 192);
	VERIFIE_ENTIERS(charge_histo_case(UINT64_MAX), CHARGE_HISTO_CASES - 1);
	size_t avant = 0;
	for (uint64_t v = 0; v < (1ULL << 41); v = v < 1000 ? v + 1 : v + v / 200) {
		size_t k = charge_histo_case(v);
		VERIFIE(k == avant || k == avant + 1);
		avant = k;
	}
	struct charge_histo *h = calloc(1, sizeof *h);
	struct charge_histo *g = calloc(1, sizeof *g);
	VERIFIE(h != nullptr && g != nullptr);
	if (h == nullptr || g == nullptr) {
		free(h);
		free(g);
		return;
	}
	VERIFIE_ENTIERS(charge_histo_quantile(h, 0.99), 0);
	for (uint64_t v = 1; v <= 100000; v++) {
		charge_histo_ajouter(v % 2 == 0 ? h : g, v);
	}
	charge_histo_fusionner(h, g);
	VERIFIE_ENTIERS(h->n, 100000);
	VERIFIE_ENTIERS(h->max, 100000);
	static const double q[] = {0.5, 0.9, 0.99, 0.999};
	for (size_t k = 0; k < sizeof q / sizeof q[0]; k++) {
		double vrai = q[k] * 100000;
		double lu = (double)charge_histo_quantile(h, q[k]);
		VERIFIE(lu >= vrai && lu <= vrai * 1.016);
	}
	VERIFIE_ENTIERS(charge_histo_quantile(h, 1.0), 100000);
	VERIFIE_ENTIERS(charge_histo_quantile(h, 0.0), 1);
	free(h);
	free(g);
}

// GGA : lue par le lecteur du caster (src/commun/gga.c), à la position écrite.
static void essai_gga(void)
{
	char t[128];
	static const double pos[][2] = {{46.01, 2.35}, {-33.9, -70.65}, {59.999999999, 179.9999999}, {0, 0}};
	for (size_t k = 0; k < sizeof pos / sizeof pos[0]; k++) {
		size_t n = charge_gga(t, sizeof t, pos[k][0], pos[k][1], 100.0);
		VERIFIE(n > 0 && n == strlen(t));
		struct gga g;
		VERIFIE(gga_lire(t, n, &g));
		double lat = (double)g.lat / (double)GGA_PAR_DEGRE;
		double lon = (double)g.lon / (double)GGA_PAR_DEGRE;
		VERIFIE(fabs(lat - pos[k][0]) < 1e-8 && fabs(lon - pos[k][1]) < 1e-8);
		VERIFIE(g.altitude_lue && g.altitude == 100.0 && g.qualite == 4);
	}
	VERIFIE_ENTIERS(charge_gga(t, 20, 46, 2, 100), 0);
	VERIFIE_ENTIERS(charge_gga(t, sizeof t, 91, 2, 100), 0);
	VERIFIE_ENTIERS(charge_gga(t, sizeof t, NAN, 2, 100), 0);
}

// Grille des bases : bornes, et écart minimal qui garde NEAR et VBS justes jusqu'à 10 000 bases.
static void essai_positions(void)
{
	static const uint32_t tailles[] = {1, 2, 20, 1000, 10000};
	for (size_t k = 0; k < sizeof tailles / sizeof tailles[0]; k++) {
		uint32_t n = tailles[k];
		double dlat_min = 1e9;
		for (uint32_t i = 0; i < n; i++) {
			double la, lo;
			charge_position_base(i, n, &la, &lo);
			VERIFIE(la > 36 && la < 60 && lo > -10 && lo < 30);
			if (i + 1 < n) {
				double lb, lob;
				charge_position_base(i + 1, n, &lb, &lob);
				if (lb != la) {
					dlat_min = fmin(dlat_min, fabs(lb - la));
				}
			}
		}
		VERIFIE(dlat_min > 0.2399);
	}
}

static void essai_boucle(void)
{
	VERIFIE(charge_adresse_boucle("127.0.0.1"));
	VERIFIE(charge_adresse_boucle("127.255.1.2"));
	VERIFIE(charge_adresse_boucle("::1"));
	VERIFIE(charge_adresse_boucle("::ffff:127.0.0.1"));
	VERIFIE(!charge_adresse_boucle("128.0.0.1"));
	VERIFIE(!charge_adresse_boucle("192.168.1.7"));
	VERIFIE(!charge_adresse_boucle("::2"));
	VERIFIE(!charge_adresse_boucle("::ffff:10.0.0.1"));
	VERIFIE(!charge_adresse_boucle("localhost"));
	VERIFIE(!charge_adresse_boucle(""));
}

static void essai_proc(void)
{
	uint64_t tops = 0;
	VERIFIE(charge_stat_cpu("1234 (cas ter) S 1 2 3 4 5 6 7 8 9 10 250 50 0 0 20 0 1\n", &tops));
	VERIFIE_ENTIERS(tops, 300);
	VERIFIE(charge_stat_cpu("1 (a) b) R 1 2 3 4 5 6 7 8 9 10 7 8 0\n", &tops));
	VERIFIE_ENTIERS(tops, 15);
	VERIFIE(!charge_stat_cpu("1 (a) S 1 2 3\n", &tops));
	VERIFIE(!charge_stat_cpu("pas de parenthèse", &tops));
	uint64_t kio = 0;
	const char *status = "Name:\tcaster\nVmHWM:\t   9000 kB\nVmRSS:\t   8000 kB\n";
	VERIFIE(charge_status_kio(status, "VmRSS", &kio));
	VERIFIE_ENTIERS(kio, 8000);
	VERIFIE(charge_status_kio(status, "VmHWM", &kio));
	VERIFIE_ENTIERS(kio, 9000);
	VERIFIE(!charge_status_kio(status, "VmSwap", &kio));
	VERIFIE(!charge_status_kio(status, "VmRS", &kio));
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_trame_aller_retour);
	ESSAI(essai_trame_lue_par_le_caster);
	ESSAI(essai_crc);
	ESSAI(essai_decoupe);
	ESSAI(essai_suivi);
	ESSAI(essai_entete);
	ESSAI(essai_chunked);
	ESSAI(essai_chemin_vbs);
	ESSAI(essai_histo);
	ESSAI(essai_gga);
	ESSAI(essai_positions);
	ESSAI(essai_boucle);
	ESSAI(essai_proc);
	return harnais_bilan();
}
