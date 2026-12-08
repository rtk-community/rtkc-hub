/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Flotte de rovers simulés (`gnss-sim flotte <fichier>`) et rover de métier seul (`gnss-sim rover
 * … <scénario>`) : port de crates/hub/src/sim_flotte (mod.rs, client.rs, garde.rs, rapport.rs).
 *   sim_flotte_cfg.c   fichier de flotte (TOML ou JSON), contrôle, options, plan des rovers
 *   sim_flotte.c       exécution (une boucle epoll, un automate par rover), garde, rapport
 * Le Rust (tokio) lance une tâche par rover ; ici une seule boucle d'événements tient la même
 * flotte (jusqu'à 100 000 rovers) sans fil d'exécution par rover.
 */
#ifndef MH_SIM_FLOTTE_H
#define MH_SIM_FLOTTE_H

#include "compat.h"
#include <stddef.h>
#include <stdint.h>

#include "buf.h"

#define FL_MAX_ROVERS 100000u
#define FL_MAX_ROVERS_SANS_ACCORD 50u
#define FL_CODE_ARRET_SECURITE 3

/* Texte lu (UTF-8, peut contenir \0). */
typedef struct {
	char *p;
	size_t n;
} fl_str;

typedef struct {
	fl_str hote;
	uint16_t port;
	fl_str utilisateur, mot_de_passe;
	bool ntrip1;
	bool has_agent;
	fl_str agent;
} fl_caster;

typedef struct {
	uint64_t graine;
	double echelle_temps;
	bool has_duree_max;
	double duree_max_s;
	double connexions_par_s;
	bool has_concurrence;
	uint64_t concurrence_max;
	uint64_t *paliers;
	size_t npaliers;
	double palier_duree_s;
	bool has_rapport, has_detail;
	fl_str rapport, detail;
	double reconnexion_s, silence_s, delai_connexion_s;
} fl_reglages;

typedef struct {
	bool actif;
	double max_cpu_pct, fenetre_cpu_s, min_mem_disponible_pct;
	bool has_cible_pid;
	uint32_t cible_pid;
	bool has_cible_nom;
	fl_str cible_nom;
	bool has_rss_max, has_cpu_max;
	double cible_rss_max_mo, cible_cpu_max_pct;
	double periode_s;
} fl_garde;

typedef struct {
	bool has_nom;
	fl_str nom;
	fl_str scenario;
	uint64_t nombre;
	double centre[2];
	double rayon_km;
	fl_str montage;
	bool has_utilisateur, has_mot_de_passe;
	fl_str utilisateur, mot_de_passe;
	bool has_graine;
	uint64_t graine;
	double decalage_s, etalement_s;
	bool has_gga_hz;
	double gga_hz;
	double sol_m;
} fl_groupe;

typedef struct {
	fl_caster caster;
	fl_reglages flotte;
	fl_garde garde;
	fl_groupe *groupes;
	size_t ngroupes, capg;
} fl_fichier;

/* Plan d'un rover (planifier). */
typedef struct {
	uint32_t id;
	size_t groupe;
	int scenario;
	double lat0, lon0;
	uint64_t graine;
	double depart_s;
} fl_plan;

/* Valeurs par défaut (Default de ReglagesFlotte et de GardeCfg). */
void fl_fichier_init(fl_fichier *f);
void fl_fichier_free(fl_fichier *f);
/* FichierFlotte::depuis_toml / depuis_json : 0, ou -1 et le message d'anyhow ({:?}). */
NODISCARD int fl_depuis_toml(const char *s, size_t n, fl_fichier *f, mh_buf *err);
NODISCARD int fl_depuis_json(const char *s, size_t n, fl_fichier *f, mh_buf *err);
/* FichierFlotte::lire. */
NODISCARD int fl_lire(const char *chemin, fl_fichier *f, mh_buf *err);
uint64_t fl_nombre_rovers(const fl_fichier *f);
NODISCARD int fl_valider(const fl_fichier *f, bool accord, mh_buf *err);
/* appliquer_options : 0 (accord dans *accord), ou -1 et le message. */
NODISCARD int fl_appliquer_options(fl_fichier *f, int na, char **a, bool *accord, mh_buf *err);
bool fl_hote_local(const char *h, size_t n);
bool fl_hote_interdit(const char *h, size_t n);
/* planifier : tableau trié (à libérer), *n rovers ; nullptr si la mémoire manque. */
fl_plan *fl_planifier(const fl_fichier *f, size_t *n);
/* Debug de f64 (Rust). */
void fl_f64_debug(double v, mh_buf *out);
/* Debug de &str (guillemets compris). */
void fl_str_debug(const char *p, size_t n, mh_buf *out);

/* `gnss-sim flotte <fichier> [options]` : 0 et le code de sortie dans *code, ou -1 et le
 * message (« Error: » à ajouter). */
NODISCARD int mh_sim_flotte(int na, char **a, int *code, mh_buf *err);
/* `gnss-sim rover <hôte> <port> <montage> <lat> <lon> [s] <scénario>` (scénario de métier). */
NODISCARD int mh_sim_rover_seul(const char *hote, uint16_t port, const char *montage, double lat, double lon,
				double secs, int scenario, mh_buf *err);

#endif
