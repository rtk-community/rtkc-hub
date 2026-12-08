/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Commande `files` de gnss-sim (voir gnss_sim.c). */
#ifndef MH_GNSS_SIM_H
#define MH_GNSS_SIM_H
#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "gnss_engine/ge_sim.h"
#include "gnss_engine/ge_simnet.h"

/* `files_config(duration_s, interval_s, seed, options)` : 0 (cfg et *marker, qui pointe dans
 * une option ou sur « SIM0 »), ou -1 et le message de l'erreur anyhow. */
NODISCARD int mh_sim_files_config(double duration_s, double interval_s, uint64_t seed, int n_opt,
				  char *const *opt, ge_sim_config *cfg, const char **marker, char *err, size_t el);
/* `files(dir, duration_s, interval_s, seed, options)` : 0, ou -1 et le message. */
NODISCARD int mh_sim_files(const char *dir, double duration_s, double interval_s, uint64_t seed, int n_opt,
			   char *const *opt, char *err, size_t el);
/* `network_config(duration_s, interval_s, seed, options)` : 0 (cfg ; ses récepteurs dans *rs,
 * tableau alloué, à libérer par mh_sim_network_config_free(*rs, cfg->n_receivers)), ou -1 et le
 * message. */
NODISCARD int mh_sim_network_config(double duration_s, double interval_s, uint64_t seed, int n_opt,
				    char *const *opt, ge_simnet_config *cfg, ge_net_receiver **rs, char *err, size_t el);
void mh_sim_network_config_free(ge_net_receiver *rs, size_t n);
/* `network(dir, duration_s, interval_s, seed, options)` : 0, ou -1 et le message. */
NODISCARD int mh_sim_network(const char *dir, double duration_s, double interval_s, uint64_t seed, int n_opt,
			     char *const *opt, char *err, size_t el);
/* `sim_signals(letters)` : constellations et signaux simulés communs à toutes les doublures
 * (ordre fixe G, E, R, C), dans w->systems et w->signals ; -1 et le message sinon. */
NODISCARD int mh_sim_signals(const char *v, size_t vn, ge_sim_config *w, char *err, size_t el);
/* Lecture des positionnels de main (`a.get(i).and_then(|v| v.parse().ok()).unwrap_or(d)`). */
double mh_sim_arg_f64(int argc, char *const *argv, int i, double d);
/* `x as u64` de Rust (saturé, NaN : 0). */
uint64_t mh_sim_f64_as_u64(double x);

#endif
