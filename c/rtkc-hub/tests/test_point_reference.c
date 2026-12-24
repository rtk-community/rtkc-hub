/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du point de la position de référence (src/point_reference.c) et de la 1005/1006 qui en sort
 * (src/transform.c) : repère au sol ramené à l'ARP, refus sans hauteur sûre, hauteur écrite dans la
 * 1006, moyenne PPP au même point que la référence.
 *
 * Les positions attendues viennent d'un calcul indépendant du hub : latitude géodésique du repère
 * trouvée par bissection, puis coordonnées ECEF recalculées à la hauteur ellipsoïdale h + H (GRS80,
 * double précision, Python). Aucune formule du hub n'y sert.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "point_reference.h"
#include "transform.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_station.h"

#include "mh_common.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

static const struct {
	double repere[3], hauteur, arp[3];
} CAS[] = {
	{{4442456.3338, 376947.8792, 4546058.9565}, 1.5000, {4442457.37674, 376947.96769, 4546060.03095}},
	{{3376392.8537, 4912682.0864, -2261076.7019}, 2.0083, {3376393.91637, 4912683.63259, -2261077.41834}},
	{{6378147.0, 0.0, 0.0}, 1.0, {6378148.0, 0.0, 0.0}},
	{{-5584.7004, -9672.9849, 6356747.5671}, 1.5000, {-5584.70171, -9672.98717, 6356749.06710}},
	{{1760423.9266, -4998994.6920, -3537552.1077}, 10.0, {1760426.68358, -4999002.52086, -3537557.68515}},
};

static bool proche(const double a[3], const double b[3], double tol)
{
	return fabs(a[0] - b[0]) < tol && fabs(a[1] - b[1]) < tol && fabs(a[2] - b[2]) < tol;
}

/* Hauteur renseignée au hub, rien de déclaré par la Station. */
static mh_hauteur_arp hub(double m)
{
	return (mh_hauteur_arp){.a_hub = true, .hub_m = m};
}

static void signe_et_axe(void)
{
	char e[300];
	for (size_t i = 0; i < sizeof CAS / sizeof CAS[0]; i++) {
		mh_position_antenne p;
		CHECK(mh_position_antenne_de(CAS[i].repere, "marker", nullptr, hub(CAS[i].hauteur), &p, e, sizeof e));
		CHECK(p.ramenee && p.point == MH_RP_ARP && p.hauteur_m == CAS[i].hauteur);
		CHECK(proche(p.pos, CAS[i].arp, 2e-5));
		/* vers le haut : plus loin du centre de la Terre */
		CHECK(hypot(hypot(p.pos[0], p.pos[1]), p.pos[2]) >
		      hypot(hypot(CAS[i].repere[0], CAS[i].repere[1]), CAS[i].repere[2]));
	}
}

static void refus_sans_hauteur_sure(void)
{
	mh_position_antenne p;
	char e[300] = "";
	const double *m = CAS[0].repere;
	CHECK(!mh_position_antenne_de(m, "marker", nullptr, (mh_hauteur_arp){0}, &p, e, sizeof e));
	CHECK(strstr(e, "repère au sol") && strstr(e, "hauteur d'antenne inconnue"));
	const double douteuses[] = {NAN, INFINITY, -INFINITY, -0.01, 100.01};
	for (size_t i = 0; i < sizeof douteuses / sizeof douteuses[0]; i++) {
		e[0] = '\0';
		CHECK(!mh_position_antenne_de(m, " MARKER ", "ADVNULLANTENNA", hub(douteuses[i]), &p, e, sizeof e));
		CHECK(strstr(e, "incertaine") != nullptr);
	}
	/* 0 m déclaré : l'antenne est sur le repère */
	CHECK(mh_position_antenne_de(m, "marker", nullptr, hub(0.0), &p, e, sizeof e) && proche(p.pos, m, 1e-9));
	/* Les autres points ne bougent pas, hauteur ou non */
	const struct {
		const char *stocke, *annoncee;
		mh_ref_point point;
	} autres[] = {{"arp", nullptr, MH_RP_ARP},
		      {nullptr, nullptr, MH_RP_ARP},
		      {nullptr, "TRM57971.00     NONE", MH_RP_ARP},
		      {nullptr, "ADVNULLANTENNA", MH_RP_APC_L1},
		      {"apc_l1", nullptr, MH_RP_APC_L1}};
	for (size_t i = 0; i < sizeof autres / sizeof autres[0]; i++)
		for (int h = 0; h < 2; h++) {
			CHECK(mh_position_antenne_de(m, autres[i].stocke, autres[i].annoncee, h ? hub(1.5) : (mh_hauteur_arp){0}, &p, e,
						     sizeof e));
			CHECK(!p.ramenee && p.point == autres[i].point && !memcmp(p.pos, m, sizeof p.pos));
		}
}

/* La hauteur déclarée par la Station peut contredire celle du hub ; elle ne la remplace jamais. */
static void hauteur_contredite_par_la_station(void)
{
	mh_position_antenne p;
	char e[300] = "";
	const double *m = CAS[0].repere;
	mh_hauteur_arp h = {.a_hub = true, .hub_m = 1.5, .a_station = true, .station_m = 1.509};
	CHECK(mh_position_antenne_de(m, "marker", nullptr, h, &p, e, sizeof e) && p.hauteur_m == 1.5);
	CHECK(proche(p.pos, CAS[0].arp, 2e-5));
	const double contraires[] = {1.511, 1.489, 0.0, -1.5, NAN};
	for (size_t i = 0; i < sizeof contraires / sizeof contraires[0]; i++) {
		h.station_m = contraires[i];
		e[0] = '\0';
		CHECK(!mh_position_antenne_de(m, "marker", nullptr, h, &p, e, sizeof e));
		CHECK(strstr(e, "incertaine") && strstr(e, "1.5000 m au hub"));
		CHECK(mh_position_antenne_de(m, "arp", nullptr, h, &p, e, sizeof e) && !p.ramenee);
	}
	h = (mh_hauteur_arp){.a_station = true, .station_m = 1.5};
	CHECK(!mh_position_antenne_de(m, "marker", nullptr, h, &p, e, sizeof e) && strstr(e, "inconnue"));
}

/* Fait passer une 1005 (hs < 0) ou une 1006 de hauteur hs dans le relais et décode la sortie. */
static gc_station_position relayer(const mh_position_antenne *a, double hs, bool avec_hauteur)
{
	gc_station_position s = {.msg_type = hs < 0 ? 1005 : 1006, .station_id = 7, .gps = true, .x = 4442400.0,
				 .y = 376900.0, .z = 4546000.0, .has_antenna_height = hs >= 0, .antenna_height = hs};
	uint8_t pay[32], tr[GC_MAX_FRAME];
	size_t pl = 0, tl = 0;
	CHECK(gc_encode_1005(&s, pay, sizeof pay, &pl) == GC_OK && gc_encode_frame(pay, pl, tr, sizeof tr, &tl) == GC_OK);
	mh_rules r;
	mh_buf e, o;
	mh_buf_init(&e, 0);
	mh_buf_init(&o, 0);
	const char *j = "{\"position_from_reference\":true}";
	CHECK(mh_rules_parse(j, strlen(j), &r, &e) == 0);
	mh_transformer t;
	CHECK(mh_transformer_init(&t, &r, a->pos) == 0);
	if (avec_hauteur)
		mh_transformer_hauteur(&t, a->hauteur_m);
	CHECK(mh_transformer_apply(&t, tr, tl, 0, &o) && t.rewritten == 1);
	gc_station_position d = {0};
	size_t off, n;
	gc_frame_payload((const uint8_t *)o.data, o.len, &off, &n);
	CHECK(gc_decode_1005((const uint8_t *)o.data + off, n, &d) == GC_OK);
	mh_transformer_free(&t);
	mh_rules_free(&r);
	mh_buf_free(&e);
	mh_buf_free(&o);
	return d;
}

static void contenu_de_la_1005_et_de_la_1006(void)
{
	mh_position_antenne p;
	char e[300];
	CHECK(mh_position_antenne_de(CAS[0].repere, "marker", nullptr, hub(1.5), &p, e, sizeof e));
	gc_station_position d = relayer(&p, -1, true);
	CHECK(!d.has_antenna_height && d.station_id == 7 && d.gps);
	CHECK(proche((const double[3]){d.x, d.y, d.z}, CAS[0].arp, 1.5e-4));
	/* 1006 de la source : sa hauteur (0,2 m) est remplacée par celle qui a servi au calcul */
	d = relayer(&p, 0.2, true);
	CHECK(d.has_antenna_height && fabs(d.antenna_height - 1.5) < 1e-6 && d.station_id == 7);
	CHECK(proche((const double[3]){d.x, d.y, d.z}, CAS[0].arp, 1.5e-4));
	/* Position moins hauteur : le lecteur d'une 1006 retrouve le repère au sol */
	double repere[3];
	mh_ppp_shift_enu((const double[3]){d.x, d.y, d.z}, (const double[3]){0, 0, -d.antenna_height}, repere);
	CHECK(proche(repere, CAS[0].repere, 2e-4));
	/* 10 m ne tient pas dans une 1006 (6,5535 m au plus) : 1005, jamais une hauteur tronquée */
	CHECK(mh_position_antenne_de(CAS[4].repere, "marker", nullptr, hub(10.0), &p, e, sizeof e));
	d = relayer(&p, 0.2, true);
	CHECK(!d.has_antenna_height && proche((const double[3]){d.x, d.y, d.z}, CAS[4].arp, 1.5e-4));
	/* Référence à l'ARP : 1006 comme avant, hauteur de la source gardée */
	CHECK(mh_position_antenne_de(CAS[0].arp, "arp", nullptr, hub(1.5), &p, e, sizeof e));
	d = relayer(&p, 0.2, false);
	CHECK(d.has_antenna_height && fabs(d.antenna_height - 0.2) < 1e-6);
}

static void moyenne_ppp_au_meme_point(void)
{
	char e[700] = "";
	const char *au_repere = "solutions exprimées au repère au sol de la référence";
	const char *a_l_arp = "solutions exprimées au ARP de la référence ; radôme NONE";
	const char *sans_modele = "antenne sans modèle ANTEX : solutions au centre de phase, référence au repère au sol "
				  "(écart vertical de quelques cm possible)";
	CHECK(mh_moyenne_au_point("marker", nullptr, au_repere, e, sizeof e));
	CHECK(!mh_moyenne_au_point("marker", nullptr, sans_modele, e, sizeof e));
	CHECK(strstr(e, "toute la hauteur d'antenne") && strstr(e, "sans modèle ANTEX"));
	/* Le conseil ne fait pas passer des coordonnées au sol pour celles de l'antenne */
	CHECK(strstr(e, "adopter l'ARP d'un levé") && strstr(e, "changent ensemble"));
	CHECK(!mh_moyenne_au_point("marker", nullptr, a_l_arp, e, sizeof e));
	CHECK(!mh_moyenne_au_point("marker", nullptr, nullptr, e, sizeof e));
	CHECK(strstr(e, "point de la moyenne inconnu") != nullptr);
	CHECK(!mh_moyenne_au_point("arp", nullptr, au_repere, e, sizeof e));
	CHECK(!mh_moyenne_au_point(nullptr, "ADVNULLANTENNA", au_repere, e, sizeof e));
	/* Admis : l'écart est celui de l'antenne au centre de phase (limite écrite dans la documentation) */
	CHECK(mh_moyenne_au_point("arp", nullptr, a_l_arp, e, sizeof e));
	CHECK(mh_moyenne_au_point("arp", nullptr, nullptr, e, sizeof e));
	CHECK(mh_moyenne_au_point(nullptr, "ADVNULLANTENNA", nullptr, e, sizeof e));
	CHECK(mh_moyenne_au_point("apc_l1", nullptr, a_l_arp, e, sizeof e));
}

int main(void)
{
	signe_et_axe();
	refus_sans_hauteur_sure();
	hauteur_contredite_par_la_station();
	contenu_de_la_1005_et_de_la_1006();
	moyenne_ppp_au_meme_point();
	printf("point de référence : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
