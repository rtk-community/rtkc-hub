/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pièces internes de la flotte : client NTRIP allégé (client.rs), mesures et rapport
 * (rapport.rs), garde (garde.rs). Voir sim_flotte.h.
 */
#ifndef MH_SIM_FLOTTE_INT_H
#define MH_SIM_FLOTTE_INT_H

#include "compat.h"
#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "sim_flotte.h"

/* ---- client.rs ---- */

#define FL_MAX_ENTETE (8 * 1024)

typedef enum { CH_AUCUN, CH_TAILLE, CH_EXTENSION, CH_DONNEES, CH_FINI } fl_chunk_etat;

typedef struct {
	fl_chunk_etat etat;
	uint64_t val;
	uint8_t chiffres;
	uint8_t retat; /* Rtcm */
	size_t longueur, recu;
	uint8_t tete[24];
	uint32_t crc, crc_recu;
	uint8_t n_crc;
} fl_decodeur;

typedef struct {
	uint16_t type_msg, station;
	bool has_epoque;
	uint32_t epoque_gps_ms;
	bool has_arp;
	double arp[3];
} fl_trame;

typedef void (*fl_vu_cb)(void *arg, const fl_trame *t); /* t == nullptr : CRC faux */

bool fl_sain(const char *s, size_t n);
void fl_decodeur_init(fl_decodeur *d, bool chunked);
bool fl_decodeur_termine(const fl_decodeur *d);
void fl_decodeur_pousser(fl_decodeur *d, const uint8_t *data, size_t n, fl_vu_cb cb, void *arg);
int64_t fl_age_ms(uint32_t epoque_gps_ms, int64_t maintenant_gps_ms);
/* analyser_entete : genre d'erreur (texte statique) ou nullptr, *chunked. */
const char *fl_analyser_entete(const char *entete, size_t n, bool *chunked);
/* Requête (en-tête puis GGA) comme client::ouvrir. */
void fl_requete(const char *hote, size_t hn, const char *montage, size_t mn, const char *util, size_t un,
		const char *mdp, size_t pn, const char *agent, size_t an, const char *gga, size_t gn, bool ntrip1,
		mh_buf *out);

/* ---- rapport.rs ---- */

#define FL_NB_BORNES 32
#define FL_NB_CLASSES (FL_NB_BORNES + 1)
extern const uint32_t FL_BORNES_MS[FL_NB_BORNES];

size_t fl_classe(double ms);

typedef struct {
	uint64_t n;
	bool has_p50, has_p95, has_p99, has_max;
	double p50, p95, p99, max;
} fl_centiles;

fl_centiles fl_centiles_exacts(double *v, size_t n);
fl_centiles fl_centiles_classes(const uint64_t *c);

typedef struct {
	uint32_t connexions;
	bool has_connexion_ms, has_premier_rtcm_ms;
	double connexion_ms, premier_rtcm_ms;
	uint64_t octets;
	uint16_t trames_t[32];
	uint64_t trames_n[32];
	size_t ntrames;
	uint32_t crc_faux;
	uint32_t age[FL_NB_CLASSES]; /* Histo (u32 saturé) */
	double age_somme_ms, age_max_ms;
	bool has_derniere_epoque;
	uint32_t derniere_epoque;
	bool has_station;
	uint16_t station;
	uint16_t stations[16];
	size_t nstations;
	uint32_t changements_base;
	bool has_arp;
	double arp[3];
	uint32_t changements_arp;
	uint32_t reconnexions;
	double reconnexion_ms[64];
	size_t nreconnexion_ms;
	/* Mesure du service indépendante des 64 temps de reconnexion historiques. */
	bool servi, en_coupure;
	int64_t derniere_trame_ns, coupure_max_ns;
	uint64_t coupures_plus_10s;
	const char *erreurs_g[16];
	uint32_t erreurs_n[16];
	size_t nerreurs;
	uint64_t gga;
} fl_stats;

void fl_stats_trame(fl_stats *s, uint16_t t);
void fl_stats_erreur(fl_stats *s, const char *genre);
void fl_stats_station(fl_stats *s, uint16_t id, const double *arp);
void fl_stats_age(fl_stats *s, double ms);
void fl_stats_reconnexion(fl_stats *s, double ms);
void fl_service_trame(fl_stats *s, int64_t instant_ns);
void fl_service_perdu(fl_stats *s);
void fl_service_fin(fl_stats *s, int64_t instant_ns);

/* RoverRapport (champs sérialisés, puis age_classes et reconnexion_ms). */
typedef struct {
	uint32_t id;
	const char *groupe;
	size_t groupe_n;
	const char *scenario;
	const char *montage;
	size_t montage_n;
	uint64_t graine;
	double lat0, lon0, session_s, duree_reelle_s, temps_simule_s, distance_km;
	uint32_t connexions;
	bool has_connexion_ms, has_premier_rtcm_ms;
	double connexion_ms, premier_rtcm_ms;
	uint64_t octets;
	const fl_stats *st; /* trames, stations, erreurs, reconnexions, âges */
	uint32_t crc_faux;
	bool has_age;
	double age_moyen_ms, age_max_ms;
	uint64_t ages;
	uint32_t changements_base, changements_position_base, masques, coupures, coupures_reseau, reconnexions;
	bool has_reco_max;
	double reconnexion_ms_max;
	uint64_t gga_envoyees;
	bool interrompu;
} fl_rover_rapport;

/* serde_json::to_string(&RoverRapport) */
void fl_rover_json(const fl_rover_rapport *r, mh_buf *out);

typedef struct {
	char *cle;
	uint64_t n;
} fl_cle_n;

typedef struct {
	uint64_t rovers, connectes, sans_rtcm, interrompus;
	double *connexion_ms, *premier_rtcm_ms, *reconnexion_ms;
	size_t nconnexion, cconnexion, npremier, cpremier, nreco, creco;
	uint64_t age[FL_NB_CLASSES];
	bool age_init;
	double age_max_ms;
	uint64_t octets;
	uint16_t *tt; /* types de trames, triés */
	uint64_t *tn;
	size_t ntr, ctr;
	uint64_t crc_faux, changements_base, changements_position_base, masques, coupures, coupures_reseau,
	    reconnexions, gga;
	double distance_km, temps_simule_s;
	fl_cle_n *erreurs;
	size_t nerreurs, cerreurs;
	bool oom;
} fl_agregat;

void fl_agregat_init(fl_agregat *a);
void fl_agregat_free(fl_agregat *a);
void fl_agregat_ajouter(fl_agregat *a, const fl_rover_rapport *r);

typedef struct {
	uint64_t cible, lances, connectes;
	double duree_s;
	fl_centiles connexion_ms, premier_rtcm_ms, age_correction_ms;
	uint64_t erreurs;
	double octets_par_s;
	bool has_cpu, has_mem, has_rss;
	double cpu_machine_pct, mem_disponible_pct, rss_simulateur_mo;
} fl_palier_rapport;

typedef struct {
	char *nom;
	fl_agregat *a;
} fl_scenario_agregat;

typedef struct {
	char *caster;
	char debut[64];
	double duree_s, echelle_temps;
	char *fin;
	bool arret_securite;
	uint64_t rovers_prevus, rovers_lances, connectes_max, connectes_a_l_arret;
	uint64_t d_souple_avant, d_souple, d_dur, d_besoin;
	bool has_rss_fin, has_rss_max, has_cpu_s, has_cpu_moyen, has_kio;
	double rss_fin_mo, rss_max_mo, cpu_s, cpu_moyen_pct, kio_par_rover;
	fl_agregat *global;
	fl_scenario_agregat *scenarios; /* triés par nom */
	size_t nscenarios;
	fl_palier_rapport *paliers;
	size_t npaliers;
} fl_rapport;

/* serde_json::to_string_pretty(&Rapport) et Rapport::markdown(). Les agrégats sont triés
 * (Centiles::exacts) au passage. */
NODISCARD int fl_rapport_json(fl_rapport *r, mh_buf *out);
void fl_rapport_markdown(fl_rapport *r, mh_buf *out);
/* verifier_descripteurs : relève la limite souple si besoin ; 0, ou -1 et le message. */
NODISCARD int fl_verifier_descripteurs(uint64_t besoin, fl_rapport *r, mh_buf *err);

/* ---- garde.rs ---- */

typedef struct {
	uint64_t total, inactif;
} fl_cpu_stat;

NODISCARD bool fl_lire_proc_stat(const char *t, fl_cpu_stat *out);
NODISCARD bool fl_lire_meminfo(const char *t, uint64_t *total, uint64_t *dispo);
NODISCARD bool fl_lire_pid_stat(const char *t, uint64_t *tics);
NODISCARD bool fl_lire_champ_kio(const char *t, const char *nom, uint64_t *kio);

typedef struct {
	double t_s;
	char *stat, *meminfo, *cible_stat, *cible_status; /* nullptr si illisible */
} fl_lecture;

typedef struct {
	fl_garde cfg;
	double tics_par_s;
	bool has_cpu_prec;
	fl_cpu_stat cpu_prec;
	bool has_cpu_haut;
	double cpu_haut_depuis;
	bool has_cible_prec;
	double cible_prec_t;
	uint64_t cible_prec_tics;
	bool has_cible_haut;
	double cible_haut_depuis;
	double *hist_t, *hist_p;
	size_t hdeb, hn, hcap; /* file circulaire */
	bool has_cpu_pct, has_mem, has_rss, has_cible_cpu;
	double cpu_pct, mem_disponible_pct, cible_rss_mo, cible_cpu_pct;
} fl_garde_etat;

void fl_garde_new(fl_garde_etat *g, const fl_garde *cfg, double tics_par_s);
void fl_garde_free(fl_garde_etat *g);
NODISCARD bool fl_garde_cpu_moyen(const fl_garde_etat *g, double *out);
/* observer : true et la raison dans `raison` si la garde demande l'arrêt. */
NODISCARD bool fl_garde_observer(fl_garde_etat *g, const fl_lecture *l, mh_buf *raison);
void fl_lire_proc(double t_s, bool has_pid, uint32_t pid, fl_lecture *l);
void fl_lecture_free(fl_lecture *l);
NODISCARD bool fl_chercher_pid(const char *nom, size_t n, uint32_t *pid);
double fl_tics_par_s(void);

#endif
