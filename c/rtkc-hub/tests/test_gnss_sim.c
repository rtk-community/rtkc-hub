/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de src/gnss_sim.c, repris de crates/hub/src/bin/gnss_sim.rs (module tests) :
 * options_de_files, files_memes_graines_memes_octets, options_de_network et la partie
 * « reproductible » de network_fichiers_reproductibles_et_coherents. La cohérence physique des
 * fichiers (double différence ionosphérique relue dans les RINEX) et les deux bancs (lignes de
 * base, rover mobile retrouvé par ppk) relèvent du moteur et du banc : ils ne sont pas repris ici ;
 * make compare-gnss-sim montre que les fichiers sont ceux du Rust, octet pour octet.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "buf.h"
#include "gnss_sim.h"
#include "ppp_cli.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

#define DEG (3.14159265358979323846264338327950288 / 180.0)

static char err[MH_CLI_ERR];

static void options_de_files(void)
{
	ge_sim_config cfg, defaut;
	const char *marker;
	ge_sim_config_default(&defaut);
	CHECK(mh_sim_files_config(3600.0, 30.0, 1, 0, nullptr, &cfg, &marker, err, sizeof err) == 0);
	CHECK(!strcmp(marker, "SIM0"));
	CHECK(cfg.marker.lat == defaut.marker.lat);
	CHECK(cfg.receiver_seed == 0);
	char *o[] = {"lat=43.6", "lon=1.48", "h=150", "rcv_seed=2", "marker=SIMB", "arp_h=1.2"};
	CHECK(mh_sim_files_config(7200.0, 30.0, 7, 6, o, &cfg, &marker, err, sizeof err) == 0);
	CHECK(!strcmp(marker, "SIMB"));
	CHECK(fabs(cfg.marker.lat / DEG - 43.6) < 1e-12);
	CHECK(fabs(cfg.marker.lon / DEG - 1.48) < 1e-12);
	CHECK(cfg.marker.h == 150.0);
	CHECK(cfg.seed == 7 && cfg.receiver_seed == 2);
	CHECK(cfg.arp_offset_enu[0] == 0.0 && cfg.arp_offset_enu[1] == 0.0 && cfg.arp_offset_enu[2] == 1.2);
	CHECK(cfg.duration_s == 7200.0);
	char *mauvais[] = {"lat", "lat=abc", "inconnue=1", "h=NaN"};
	for (size_t i = 0; i < 4; i++) {
		err[0] = 0;
		CHECK(mh_sim_files_config(3600.0, 30.0, 1, 1, &mauvais[i], &cfg, &marker, err, sizeof err) < 0);
		CHECK(err[0] != 0);
	}
}

static char racine[] = "/tmp/test-gnss-sim-XXXXXX";

static bool lire(const char *dir, const char *nom, mh_buf *out)
{
	char p[1100];
	snprintf(p, sizeof p, "%s/%s", dir, nom);
	mh_buf_init(out, SIZE_MAX / 2);
	char e[256];
	return mh_cli_read(p, out, e, sizeof e) == 0;
}

static bool memes(const mh_buf *a, const mh_buf *b)
{
	return a->len == b->len && (a->len == 0 || !memcmp(a->data, b->data, a->len));
}

static bool contient(const mh_buf *b, const char *s)
{
	size_t n = strlen(s);
	for (size_t i = 0; i + n <= b->len; i++)
		if (!memcmp(b->data + i, s, n))
			return true;
	return false;
}

static void files_memes_graines_memes_octets(void)
{
	char *o[] = {"lat=43.5746", "lon=1.3751", "h=158", "rcv_seed=2", "marker=SIMB", "arp_h=0.8"};
	static const char *const noms[7] = {"sim.obs", "sim.nav", "sim.sp3", "sim.clk", "sim.bia", "sim.rtcm",
					    "truth.json"};
	mh_buf premier[7], autre[7];
	char d[600];
	snprintf(d, sizeof d, "%s/files-a", racine);
	CHECK(mh_sim_files(d, 600.0, 30.0, 1, 6, o, err, sizeof err) == 0);
	for (size_t i = 0; i < 7; i++) {
		CHECK(lire(d, noms[i], &premier[i]));
		CHECK(premier[i].len > 0);
	}
	for (int k = 0; k < 4; k++) {
		snprintf(d, sizeof d, "%s/files-b%d", racine, k);
		CHECK(mh_sim_files(d, 600.0, 30.0, 1, 6, o, err, sizeof err) == 0);
		for (size_t i = 0; i < 7; i++) {
			CHECK(lire(d, noms[i], &autre[i]));
			CHECK(memes(&premier[i], &autre[i]));
			mh_buf_free(&autre[i]);
		}
	}
	/* Date de création : le début de la simulation (31/10/2026 10:00 UTC), dans les deux RINEX. */
	CHECK(contient(&premier[0], "20261031 100000 UTC"));
	CHECK(contient(&premier[1], "20261031 100000 UTC"));
	/* Une autre graine de récepteur change les mesures, pas les orbites. */
	char *o3[] = {"lat=43.5746", "lon=1.3751", "h=158", "rcv_seed=3", "marker=SIMB", "arp_h=0.8"};
	snprintf(d, sizeof d, "%s/files-c", racine);
	CHECK(mh_sim_files(d, 600.0, 30.0, 1, 6, o3, err, sizeof err) == 0);
	CHECK(lire(d, "sim.obs", &autre[0]) && !memes(&autre[0], &premier[0]));
	CHECK(lire(d, "sim.sp3", &autre[2]) && memes(&autre[2], &premier[2]));
	mh_buf_free(&autre[0]);
	mh_buf_free(&autre[2]);
	for (size_t i = 0; i < 7; i++)
		mh_buf_free(&premier[i]);
}

static bool nom_est(const ge_net_receiver *r, const char *n)
{
	return r->name.len == strlen(n) && !memcmp(r->name.s, n, r->name.len);
}

static bool proche(const ge_atmosphere *a, const ge_net_receiver *r, double e, double n)
{
	double pe, pn;
	ge_atmosphere_plane_km(a, r->marker.lat, r->marker.lon, &pe, &pn);
	return fabs(pe - e) < 1e-9 && fabs(pn - n) < 1e-9;
}

static void options_de_network(void)
{
	ge_simnet_config cfg;
	ge_net_receiver *rs;
	ge_sim_config defaut;
	ge_sim_config_default(&defaut);
	CHECK(mh_sim_network_config(3600.0, 30.0, 1, 0, nullptr, &cfg, &rs, err, sizeof err) == 0);
	CHECK(cfg.n_receivers == 4);
	if (cfg.n_receivers == 4) {
		CHECK(nom_est(&rs[0], "B001") && nom_est(&rs[1], "B002") && nom_est(&rs[2], "B003") &&
		      nom_est(&rs[3], "ROV1"));
		CHECK(rs[3].role == GE_ROLE_ROVER && rs[3].motion.kind == GE_MOTION_STATIC);
		double d = ge_simnet_distance_km(&rs[0].marker, &rs[1].marker);
		CHECK(fabs(d - 50.0) < 0.3);
	}
	CHECK(cfg.atmosphere.origin.lat == defaut.marker.lat && cfg.atmosphere.origin.lon == defaut.marker.lon &&
	      cfg.atmosphere.origin.h == defaut.marker.h);
	CHECK(ge_epoch_diff(cfg.atmosphere.t0, cfg.world.start) == 0.0);
	ge_iono_field id;
	ge_tropo_field td;
	ge_iono_field_default(&id);
	ge_tropo_field_default(&td);
	CHECK(cfg.atmosphere.iono.vtec_tecu == id.vtec_tecu && cfg.atmosphere.iono.grad_east == id.grad_east &&
	      cfg.atmosphere.iono.has_bump == id.has_bump && cfg.atmosphere.iono.has_wave == id.has_wave &&
	      cfg.atmosphere.iono.rays == id.rays);
	CHECK(cfg.atmosphere.tropo.zwd_m == td.zwd_m && cfg.atmosphere.tropo.pressure_hpa == td.pressure_hpa);
	CHECK(cfg.world.ssr_offsets && cfg.world.noise_code > 0.0);
	mh_sim_network_config_free(rs, cfg.n_receivers);

	char *o[] = {"net=grid:2x2:40",
		     "base=TEMO:5,-3,420:arp_h=1.2",
		     "base=LOIN@44.0,1.5",
		     "rover=TRAC:-10,-8:line:8:60:5",
		     "rover=DRON:5,5,400:circle:200:120:arp_h=0.3",
		     "rover=TOUT:0,0:arp_h=2:line:3:270",
		     "lat=43.6",
		     "lon=1.4",
		     "h=150",
		     "iono=20:2:-3:0.5",
		     "iono_bump=4:-60,0:30:120,-10",
		     "iono_wave=0.4:150:15:135",
		     "iono_rays=parallel",
		     "tropo=0.2:10:-4:0.01:3600",
		     "tropo_p=-5:1:0.5",
		     "tropo_grad=1:-0.5",
		     "orbit_errors=0",
		     "noise=0",
		     "slips=120",
		     "systems=GEC"};
	CHECK(mh_sim_network_config(600.0, 1.0, 9, 20, o, &cfg, &rs, err, sizeof err) == 0);
	const ge_atmosphere *a = &cfg.atmosphere;
	CHECK(fabs(a->origin.lat / DEG - 43.6) < 1e-12 && a->origin.h == 150.0);
	static const char *const noms[] = {"B001", "B002", "B003", "B004", "TEMO", "LOIN", "TRAC", "DRON", "TOUT"};
	CHECK(cfg.n_receivers == 9);
	if (cfg.n_receivers == 9) {
		for (size_t i = 0; i < 9; i++)
			CHECK(nom_est(&rs[i], noms[i]));
		CHECK(proche(a, &rs[0], -20.0, -20.0) && proche(a, &rs[3], 20.0, 20.0));
		CHECK(rs[0].marker.h == 150.0);
		CHECK(proche(a, &rs[4], 5.0, -3.0));
		CHECK(rs[4].marker.h == 420.0 && rs[4].arp_h == 1.2 && rs[4].role == GE_ROLE_BASE);
		CHECK(fabs(rs[5].marker.lat / DEG - 44.0) < 1e-12);
		CHECK(fabs(rs[5].marker.lon / DEG - 1.5) < 1e-12 && rs[5].marker.h == 150.0);
		CHECK(rs[6].motion.kind == GE_MOTION_LINE && rs[6].motion.speed_mps == 8.0 &&
		      rs[6].motion.azimuth == 60.0 * DEG && rs[6].motion.length_m == 5000.0);
		CHECK(rs[7].motion.kind == GE_MOTION_CIRCLE && rs[7].motion.radius_m == 200.0 &&
		      rs[7].motion.period_s == 120.0);
		CHECK(rs[7].arp_h == 0.3 && rs[7].marker.h == 400.0);
		CHECK(rs[8].motion.kind == GE_MOTION_LINE && rs[8].motion.speed_mps == 3.0 &&
		      rs[8].motion.azimuth == 270.0 * DEG && rs[8].motion.length_m == 0.0);
		CHECK(rs[8].arp_h == 2.0);
	}
	const ge_iono_field *i = &a->iono;
	CHECK(i->vtec_tecu == 20.0 && i->grad_east == 2.0 && i->grad_north == -3.0 && i->drift_tecu_h == 0.5 &&
	      i->rays == GE_IONO_RAYS_PARALLEL);
	CHECK(i->has_bump && i->bump.amplitude_tecu == 4.0 && i->bump.east_km == -60.0 && i->bump.north_km == 0.0 &&
	      i->bump.radius_km == 30.0);
	CHECK(i->bump.speed_east_kmh == 120.0 && i->bump.speed_north_kmh == -10.0);
	CHECK(i->has_wave && i->wave.amplitude_tecu == 0.4 && i->wave.wavelength_km == 150.0 &&
	      i->wave.period_s == 900.0 && i->wave.azimuth_deg == 135.0);
	const ge_tropo_field *t = &a->tropo;
	CHECK(t->zwd_m == 0.2 && t->grad_east == 0.01 && t->grad_north == -0.004);
	CHECK(t->zwd_amplitude == 0.01 && t->zwd_period_s == 3600.0);
	CHECK(t->pressure_hpa == -5.0 && t->pressure_east == 1.0 && t->pressure_north == 0.5);
	CHECK(t->gradient_north_m == 0.001 && t->gradient_east_m == -0.0005);
	const ge_sim_config *w = &cfg.world;
	CHECK(w->duration_s == 600.0 && w->interval_s == 1.0 && w->seed == 9);
	CHECK(!w->ssr_offsets);
	CHECK(w->noise_code == 0.0 && w->noise_phase == 0.0);
	CHECK(w->has_slip_every && w->slip_every_s == 120.0);
	CHECK(w->n_systems == 3);
	mh_sim_network_config_free(rs, cfg.n_receivers);

	/* Maillage à trous : treize bases sur seize, les mêmes pour la même graine. */
	char *trou[] = {"net=sparse:4x4:35"};
	ge_simnet_config c1, c1b, c2;
	ge_net_receiver *r1, *r1b, *r2;
	CHECK(mh_sim_network_config(60.0, 30.0, 1, 1, trou, &c1, &r1, err, sizeof err) == 0);
	CHECK(mh_sim_network_config(60.0, 30.0, 1, 1, trou, &c1b, &r1b, err, sizeof err) == 0);
	CHECK(mh_sim_network_config(60.0, 30.0, 2, 1, trou, &c2, &r2, err, sizeof err) == 0);
	CHECK(c1.n_receivers == 13);
	bool pareil = c1.n_receivers == c1b.n_receivers, pareil2 = c1.n_receivers == c2.n_receivers;
	for (size_t k = 0; pareil && k < c1.n_receivers; k++)
		pareil = r1[k].marker.lat == r1b[k].marker.lat && r1[k].marker.lon == r1b[k].marker.lon;
	for (size_t k = 0; pareil2 && k < c1.n_receivers; k++)
		pareil2 = r1[k].marker.lat == r2[k].marker.lat && r1[k].marker.lon == r2[k].marker.lon;
	CHECK(pareil && !pareil2);
	mh_sim_network_config_free(r1, c1.n_receivers);
	mh_sim_network_config_free(r1b, c1b.n_receivers);
	mh_sim_network_config_free(r2, c2.n_receivers);
	char *bruit[] = {"noise=0.5:0.003"};
	CHECK(mh_sim_network_config(60.0, 30.0, 1, 1, bruit, &cfg, &rs, err, sizeof err) == 0);
	CHECK(cfg.world.noise_phase == 0.003);
	mh_sim_network_config_free(rs, cfg.n_receivers);

	char *mauvais[] = {"base",
			   "base=AA",
			   "base=../A:1,2",
			   "base=TROPLONGNOM:1,2",
			   "base=A:1",
			   "base=A:1,2:line:3:4",
			   "base=A@95,2",
			   "rover=R:1,2:line:3",
			   "rover=R:1,2:circle:10:0",
			   "rover=R:1,2:vole",
			   "net=grid:3:40",
			   "net=grid:0x3:40",
			   "net=triangle:0",
			   "net=cercle:10",
			   "iono=1:2",
			   "iono=abc",
			   "iono_bump=4:0,0:0",
			   "iono_wave=1:0:10:90",
			   "iono_rays=plan",
			   "tropo=0.1:2",
			   "tropo_grad=1",
			   "orbit_errors=oui",
			   "noise=1",
			   "lat=89.5",
			   "inconnue=1"};
	for (size_t k = 0; k < sizeof mauvais / sizeof *mauvais; k++) {
		err[0] = 0;
		CHECK(mh_sim_network_config(600.0, 30.0, 1, 1, &mauvais[k], &cfg, &rs, err, sizeof err) < 0);
		CHECK(err[0] != 0);
	}
	char *double_nom[] = {"base=A:1,2", "rover=A:3,4"};
	CHECK(mh_sim_network_config(600.0, 30.0, 1, 2, double_nom, &cfg, &rs, err, sizeof err) < 0);
	CHECK(mh_sim_network_config(0.0, 30.0, 1, 0, nullptr, &cfg, &rs, err, sizeof err) < 0);
	CHECK(mh_sim_network_config(600.0, 0.0, 1, 0, nullptr, &cfg, &rs, err, sizeof err) < 0);
}

static void network_fichiers_reproductibles(void)
{
	char *o[] = {"lat=43.6",	"lon=1.4", "h=150", "net=triangle:40", "rover=MOBI:-5,-4,180:line:20:45:3:arp_h=1.8",
		     "iono_bump=3:10,0:40:60,0", "noise=0", "iono=25"};
	static const char *const noms[7] = {"B001.obs", "B002.obs",   "B003.obs",	"MOBI.obs",
					    "brdc.nav", "truth.json", "coordonnees.csv"};
	mh_buf premier[7], autre[7];
	char d[600];
	snprintf(d, sizeof d, "%s/net-a", racine);
	CHECK(mh_sim_network(d, 300.0, 30.0, 4, 7, o, err, sizeof err) == 0);
	for (size_t i = 0; i < 7; i++) {
		CHECK(lire(d, noms[i], &premier[i]));
		CHECK(premier[i].len > 0);
	}
	for (int k = 0; k < 3; k++) {
		snprintf(d, sizeof d, "%s/net-b%d", racine, k);
		CHECK(mh_sim_network(d, 300.0, 30.0, 4, 7, o, err, sizeof err) == 0);
		for (size_t i = 0; i < 7; i++) {
			CHECK(lire(d, noms[i], &autre[i]));
			CHECK(memes(&premier[i], &autre[i]));
			mh_buf_free(&autre[i]);
		}
	}
	/* Autre atmosphère : autres mesures, mêmes éphémérides. */
	snprintf(d, sizeof d, "%s/net-c", racine);
	CHECK(mh_sim_network(d, 300.0, 30.0, 4, 8, o, err, sizeof err) == 0);
	CHECK(lire(d, "B001.obs", &autre[0]) && !memes(&autre[0], &premier[0]));
	CHECK(lire(d, "brdc.nav", &autre[4]) && memes(&autre[4], &premier[4]));
	mh_buf_free(&autre[0]);
	mh_buf_free(&autre[4]);
	/* Coordonnées « publiées » : les récepteurs fixes seulement. */
	size_t lignes = 0;
	for (size_t i = 0; i < premier[6].len; i++)
		lignes += premier[6].data[i] == '\n';
	CHECK(lignes == 4);
	CHECK(premier[6].len > 14 && !memcmp(premier[6].data, "station,x,y,z\n", 14));
	CHECK(!contient(&premier[6], "MOBI"));
	CHECK(contient(&premier[5], "\"nav\":\"brdc.nav\""));
	CHECK(contient(&premier[0], "20261031 100000 UTC"));
	CHECK(contient(&premier[3], "MOBI"));
	for (size_t i = 0; i < 7; i++)
		mh_buf_free(&premier[i]);
}

int main(void)
{
	if (!mkdtemp(racine)) {
		perror("mkdtemp");
		return 1;
	}
	options_de_files();
	files_memes_graines_memes_octets();
	options_de_network();
	network_fichiers_reproductibles();
	char cmd[128];
	snprintf(cmd, sizeof cmd, "rm -rf -- '%s'", racine);
	if (system(cmd) != 0)
		fprintf(stderr, "nettoyage de %s impossible\n", racine);
	printf("test_gnss_sim : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
