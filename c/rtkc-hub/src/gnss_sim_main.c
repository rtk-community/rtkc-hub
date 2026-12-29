/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-gnss-sim : simulateur pour essais sans matériel, équivalent de crates/hub/src/bin/gnss_sim.rs
 * (fonction main). Commandes portées : `files` et `network` (gnss_sim.c), `source`, `rover` (profils
 * simples), `world`, `f9p`, `mosaic`, `vbsd` et `caster-factice` (gnss_sim_net.c), `flotte` et le
 * rover de métier (sim_flotte.c). Comme le Rust : baux de stockage
 * lus d'abord ; une erreur s'écrit « Error: … » sur la sortie d'erreur, code de sortie 1 ;
 * commande inconnue : l'aide, code 2.
 */
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "gnss_sim.h"
#include "gnss_sim_net.h"
#include "query.h"
#include "sim_flotte.h"
#include "sim_scenarios.h"
#include "log.h"
#include "ppp_cli.h"
#include "storage_lease.h"

static const char USAGE[] =
    "usage : gnss-sim flotte <fichier.toml> [options] | caster-factice <adresse:port> | source <hôte> <port> "
    "<mount> <mdp> [lat lon h] | world <hôte> <port> <mount> <mdp> [clé=valeur…] | files <dossier> [durée "
    "interval seed] [lat= lon= h= rcv_seed= marker= arp_h=] | network <dossier> [durée interval seed] [lat= lon= "
    "h= net= base= rover= iono= iono_bump= iono_wave= iono_rays= tropo= tropo_p= tropo_grad= orbit_errors= noise= "
    "slips= systems=] | rover <hôte> <port> <mount> <lat> <lon> [s] "
    "[statique|pieton|agricole|vehicule|drone|fige|saut|geometre|tracteur|moissonneuse|pulverisateur|voiture|"
    "train|bateau|avion|navire|drone_marin|drone_agricole|helicoptere|engin|metier:<scénario>] | vbsd <port> <hôte caster> <port caster> [min_km max_km "
    "passthrough_s]\n";

/* str::parse::<u16>() avec les messages de ParseIntError. */
static int parse_u16(const char *s, uint16_t *out, char *err, size_t el)
{
	size_t n = strlen(s), i = 0;
	if (n == 0) {
		snprintf(err, el, "cannot parse integer from empty string");
		return -1;
	}
	if ((s[0] == '+' || s[0] == '-') && n > 1)
		i = 1;
	uint32_t v = 0;
	for (; i < n; i++) {
		if (s[i] < '0' || s[i] > '9' || s[0] == '-') {
			snprintf(err, el, "invalid digit found in string");
			return -1;
		}
		/* dépassement signalé dès qu'il arrive, avant les caractères suivants */
		if ((v = v * 10 + (uint32_t)(s[i] - '0')) > 65535) {
			snprintf(err, el, "number too large to fit in target type");
			return -1;
		}
	}
	*out = (uint16_t)v;
	return 0;
}

/* str::parse::<f64>() (message de ParseFloatError). */
static int parse_f64(const char *s, double *out, char *err, size_t el)
{
	const char *e = mh_parse_f64(s, strlen(s), out);
	if (e) {
		snprintf(err, el, "%s", e);
		return -1;
	}
	return 0;
}

/* scenario_metier : « metier:<nom> » ou le nom seul. */
static bool scenario_metier(const char *p)
{
	if (!strncmp(p, "metier:", 7))
		p += 7;
	return mh_scenario_parse(p, strlen(p)) >= 0;
}

static int reseau(int na, char **a, const char *cmd, bool *fait, char *err, size_t el)
{
	*fait = true;
	uint16_t port, port2;
	if (!strcmp(cmd, "source") && na >= 5) {
		if (parse_u16(a[2], &port, err, el) < 0)
			return -1;
		return mh_sim_source(a[1], port, a[3], a[4], mh_sim_arg_f64(na, a, 5, 43.949'317),
				     mh_sim_arg_f64(na, a, 6, 4.805'528), mh_sim_arg_f64(na, a, 7, 87.3), err, el);
	}
	if (!strcmp(cmd, "world") && na >= 5) {
		if (parse_u16(a[2], &port, err, el) < 0)
			return -1;
		return mh_sim_world(a[1], port, a[3], a[4], na - 5, a + 5, err, el);
	}
	if ((!strcmp(cmd, "f9p") || !strcmp(cmd, "mosaic")) && na >= 2)
		return mh_sim_raw_receiver(a[1], na - 2, a + 2, !strcmp(cmd, "mosaic"), err, el);
	if (!strcmp(cmd, "caster-factice") && na >= 2)
		return mh_sim_caster_factice(a[1], err, el);
	if (!strcmp(cmd, "vbsd") && na >= 4) {
		if (parse_u16(a[1], &port, err, el) < 0 || parse_u16(a[3], &port2, err, el) < 0)
			return -1;
		return mh_sim_vbsd(port, a[2], port2, mh_sim_arg_f64(na, a, 4, 13.0), mh_sim_arg_f64(na, a, 5, 60.0),
				   mh_sim_f64_as_u64(mh_sim_arg_f64(na, a, 6, 20.0)), err, el);
	}
	if (!strcmp(cmd, "rover") && na >= 6 &&
	    !(na >= 8 && mh_sim_profil_parse(a[7]) < 0 && scenario_metier(a[7]))) {
		double lat, lon;
		if (parse_u16(a[2], &port, err, el) < 0 || parse_f64(a[4], &lat, err, el) < 0 ||
		    parse_f64(a[5], &lon, err, el) < 0)
			return -1;
		uint64_t secs = mh_sim_f64_as_u64(mh_sim_arg_f64(na, a, 6, 30.0));
		int p = MH_PROFIL_STATIQUE;
		if (na >= 8 && (p = mh_sim_profil_parse(a[7])) < 0) {
			snprintf(err, el, "profil inconnu : %s", a[7]);
			return -1;
		}
		return mh_sim_rover(a[1], port, a[3], lat, lon, secs, (mh_sim_profil)p, err, el);
	}
	*fait = false;
	return 0;
}

int main(int argc, char **argv)
{
	if (!setlocale(LC_CTYPE, "C.UTF-8"))
		setlocale(LC_CTYPE, "");
	signal(SIGPIPE, SIG_IGN);
	mh_log_off();
	char err[MH_CLI_ERR] = "";
	mh_leases leases;
	if (mh_leases_from_env(&leases, err, sizeof err) < 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	/* a = argv[1..] comme dans le Rust. */
	int na = argc - 1;
	char **a = argv + 1;
	const char *cmd = na > 0 ? a[0] : "";
	int rc;
	bool files = !strcmp(cmd, "files");
	if ((files || !strcmp(cmd, "network")) && na >= 2) {
		/* Positionnels (durée, intervalle, graine) puis options clé=valeur, dans cet ordre. */
		int n_pos = 0;
		while (2 + n_pos < na && !strchr(a[2 + n_pos], '='))
			n_pos++;
		if (n_pos > 3)
			n_pos = 3;
		double duree = mh_sim_arg_f64(na, a, 2, 3600.0), intervalle = mh_sim_arg_f64(na, a, 3, 30.0);
		uint64_t graine = mh_sim_f64_as_u64(mh_sim_arg_f64(na, a, 4, 1.0));
		rc = files ? mh_sim_files(a[1], duree, intervalle, graine, na - 2 - n_pos, a + 2 + n_pos, err, sizeof err)
			   : mh_sim_network(a[1], duree, intervalle, graine, na - 2 - n_pos, a + 2 + n_pos, err,
					    sizeof err);
	} else {
		bool fait = false;
		rc = reseau(na, a, cmd, &fait, err, sizeof err);
		if (fait) {
			mh_leases_release(&leases);
			if (rc != 0) {
				fprintf(stderr, "Error: %s\n", err);
				return 1;
			}
			return 0;
		}
		/* sim_flotte : flotte et rover de métier */
		if (!strcmp(cmd, "flotte") ||
		    (!strcmp(cmd, "rover") && na >= 8 && mh_sim_profil_parse(a[7]) < 0 && scenario_metier(a[7]))) {
			mh_buf e;
			mh_buf_init(&e, 0);
			int code = 0;
			if (!strcmp(cmd, "flotte")) {
				rc = mh_sim_flotte(na - 1, a + 1, &code, &e);
			} else {
				const char *sc = !strncmp(a[7], "metier:", 7) ? a[7] + 7 : a[7];
				int s = mh_scenario_parse(sc, strlen(sc));
				uint16_t port;
				double lat, lon;
				char m[256];
				rc = parse_u16(a[2], &port, m, sizeof m) < 0 || parse_f64(a[4], &lat, m, sizeof m) < 0 ||
					     parse_f64(a[5], &lon, m, sizeof m) < 0
					 ? -1
					 : 0;
				if (rc)
					mh_buf_puts(&e, m);
				else
					rc = mh_sim_rover_seul(a[1], port, a[3], lat, lon, mh_sim_arg_f64(na, a, 6, 30.0), s,
							       &e);
			}
			mh_leases_release(&leases);
			if (rc != 0) {
				fputs("Error: ", stderr);
				fwrite(e.data ? e.data : "", 1, e.len, stderr);
				fputc('\n', stderr);
				mh_buf_free(&e);
				return 1;
			}
			mh_buf_free(&e);
			return code;
		}
		fputs(USAGE, stderr);
		mh_leases_release(&leases);
		return 2;
	}
	mh_leases_release(&leases);
	if (rc != 0) {
		fprintf(stderr, "Error: %s\n", err);
		return 1;
	}
	return 0;
}
