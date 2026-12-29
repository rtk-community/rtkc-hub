/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * VBS côté hub (crates/hub/src/vbs.rs), partagé par mh-backoffice (routes de api/vbs.rs,
 * castercfg::sync) et mh-poller (boucle de couverture, vbs::spawn_coverage) : bases vues par
 * vbsd et raisons d'exclusion (vbs::bases), fichiers de vbsd (render, sync : base_cache.json et
 * coordinates.json, réécrits seulement s'ils changent à la date près), import du document de
 * coordonnées, appel de `vbsd --decide` et lecture de sa sortie (parse_decide), couverture.
 *
 * Drapeau `vbs_refresh` du Rust (AtomicBool en mémoire, posé par les routes et par la
 * surveillance, relevé par la boucle de couverture) : les deux programmes C sont séparés, le
 * drapeau est le fichier `vbs-refresh` du dossier privé du hub (prive.h, comme `reload-pending`).
 */
#ifndef MH_VBS_H
#define MH_VBS_H

#include <jansson.h>

#include "buf.h"
#include "compat.h"
#include "config.h"
#include "db.h"

/* vbs::BaseView et les champs gardés pour le rendu des fichiers. */
typedef struct {
	json_t *json;	  /* sérialisation serde (sans xyz ni identifier) */
	char *mountpoint; /* textes : alloués */
	char *identifier;
	char *rec, *ant, *fw;
	char *coord_frame; /* nullptr : None */
	char *gps_bands;   /* nullptr : None */
	const char *family;
	bool included, trusted, live, has_xyz;
	double xyz[3];
} mh_vbs_view;

typedef struct {
	mh_vbs_view *v;
	size_t n;
} mh_vbs_views;

void mh_vbs_views_free(mh_vbs_views *v);

/* vbs::bases : 0, ou -1 et le message dans err. */
NODISCARD int mh_vbs_bases(mh_db *db, const mh_config *cfg, mh_vbs_views *out, char *err, size_t el);
/* Tableau JSON des vues (serde_json::to_value(views)) ; nouvelle référence, nullptr si mémoire. */
NODISCARD json_t *mh_vbs_views_json(const mh_vbs_views *v);

/* vbs::sync : 1 si un fichier a été réécrit, 0 sinon (ou VBS coupé), -1 et le message de
 * l'erreur (texte de l'io::Error de Rust : « File exists (os error 17) »…).
 * Propre au hub C : écrit aussi le marqueur « actif.conf » (« actif=1 » ou « actif=0 ») que lit le
 * conteneur de vbsd pour démarrer ou arrêter vbsd ; VBS éteint, il n'est écrit que si le dossier
 * existe (un hub sans VBS n'écrit rien ailleurs). Le marqueur ne compte pas dans le code rendu. */
NODISCARD int mh_vbs_sync(mh_db *db, const mh_config *cfg, char *err, size_t el);

/*
 * Interrupteur du VBS (propre au hub C ; Réseau › VBS de Vigie, PUT /api/v1/vbs/settings).
 * Réglage en base, table settings, clé MH_VBSA_CLE, valeur {"enabled": bool}. Sans réglage (ou
 * réglage illisible), la valeur de départ est celle de VBS_ENABLE (cfg->vbs_enabled) : un hub où
 * VBS_ENABLE=1 reste allumé, un hub neuf est éteint. Une fois réglé dans Vigie, la base prime.
 */
#define MH_VBSA_CLE "vbs:actif"
/* Nom du marqueur écrit dans le dossier des fichiers de vbsd (VBS_CONFIG_DIR). */
#define MH_VBSA_MARQUEUR "actif.conf"
/* Délai du cache : un changement est vu par chaque programme (back-office, mh-poller, mh-qc) au
 * plus tard après ce délai, sans redémarrage. */
#define MH_VBSA_CACHE_MS 10000
/* Lit le réglage enregistré : 1 et *enabled ; 0 sans réglage ; -3 réglage illisible ; -2 base en
 * échec. */
NODISCARD int mh_vbs_reglage_lire(mh_db *db, bool *enabled);
/* Lecture d'une valeur jsonb {"enabled": bool} (fonction pure) : vrai si elle est lisible. */
NODISCARD bool mh_vbs_reglage_texte(const char *s, size_t n, bool *enabled);
/* VBS allumé, pour ce programme : réglage en base relu au plus toutes les MH_VBSA_CACHE_MS ms
 * (db peut être nullptr : dernière valeur lue, ou VBS_ENABLE si rien n'a encore été lu). */
NODISCARD bool mh_vbs_actif(mh_db *db, const mh_config *cfg);
/* Même chose, avec une connexion empruntée au réservoir seulement si le cache est périmé. */
NODISCARD bool mh_vbs_actif_pool(struct mh_db_pool *pool, const mh_config *cfg);
/* Oublie la valeur gardée (après un changement du réglage dans ce programme). */
void mh_vbs_actif_oublier(void);

/*
 * Bloc « vbs: » du caster (propre au hub C). deploy/caster/entrypoint.sh termine le caster.yaml
 * effectif (dossier CASTER_CONFIG_DIR) par ces deux balises ; le hub écrit entre elles le bloc
 * (fragment deploy/caster/caster-vbs.yaml) quand le VBS est allumé, et rien quand il est éteint,
 * puis recharge le caster (castercfg.c). Ainsi, VBS éteint, le caster n'essaie jamais vbsd.
 */
#define MH_VBS_BLOC_DEBUT "# début : bloc VBS géré par le hub"
#define MH_VBS_BLOC_FIN "# fin : bloc VBS géré par le hub"
/* Chemin du fragment, lu par le back-office (variable CASTER_VBS_YAML, essais seulement). */
#define MH_VBS_BLOC_FRAGMENT "/etc/rtkc/caster-vbs.yaml"
/* Fonction pure : réécrit dans `out` le caster.yaml `yaml` avec, entre les balises, le fragment
 * `frag` (nullptr : bloc vide), sa ligne « vbs_mountpoint: » portant `mountpoint` (comme le sed de
 * l'entrypoint). 0 : `out` rempli ; 1 : balises absentes, en double ou dans le désordre (rien
 * n'est rempli : le fichier reste tel quel) ; -1 : fragment ou point de montage refusé (balise
 * dans le fragment, point de montage hors [A-Za-z0-9_.-], 1 à 100 caractères), ou mémoire. */
NODISCARD int mh_vbs_bloc_caster(const char *yaml, size_t n, const char *frag, size_t fn, const char *mountpoint,
				 mh_buf *out);

/* vbs::import_coordinates : 0 et (appliquées, inconnues, refusées) ; -1 et le message (celui
 * d'anyhow, rendu en 400 par la route). `unknown` et `refused` : tableaux JSON de textes. */
NODISCARD int mh_vbs_import(mh_db *db, const json_t *doc, const char *name, size_t name_len, int64_t by, int64_t *applied,
			    json_t *unknown, json_t *refused, char *err, size_t el);

/* Une entrée de « sources » : vrai si appliquée (x, y, z lus par Value::as_f64, rayon de
 * 6 300 à 6 400 km, qualité autre que EXPLORATORY_GLOBAL_BASELINE), avec la qualité et le
 * repère (textes de `m`, nullptr si absents ou pas des chaînes). Fonction pure (fuzz_vbs). */
NODISCARD bool mh_vbs_source_ok(const json_t *m, double *x, double *y, double *z, const char **qs, size_t *ql,
				const char **fs, size_t *fl);

/* vbs::Decision */
typedef struct {
	char *tile, *rule, *reason, *raw;
	bool has_staid, has_clat, has_clon, has_h, served, has_nearest, has_naux, has_longest, has_hull,
	    inside_hull, has_extra, has_leverage, has_master_km;
	int64_t staid, naux;
	bool has_distances;
	char selected_family[16];
	double rover_base_km, rover_family_km, rover_virtual_km, cluster_radius_km;
	double centre_lat, centre_lon, h, nearest_km, longest_km, extrapolation_km, leverage, master_km;
	char *master, *recipe, *backup, *test; /* nullptr : None */
	json_t *bases;			       /* tableau de {mp, frame, rec, role} */
} mh_vbs_decision;

void mh_vbs_decision_free(mh_vbs_decision *d);
/* Propre au hub C : copie du fichier de zones en service (« zones-en-service.txt » dans
 * VBS_ETAT_DIR, sinon à côté de VBSD_BIN, déposée par le conteneur de vbsd) ; vrai si c'est un fichier ordinaire. Passée alors
 * à `vbsd --decide` par --zones (vbs_zones.h). */
NODISCARD bool mh_vbs_zones_en_service(const mh_config *cfg, char *chemin, size_t n);
/* vbs::parse_decide (sortie de vbsd en UTF-8 valide) : 0, ou -1 (mémoire). */
NODISCARD int mh_vbs_parse_decide(const char *out, size_t n, mh_vbs_decision *d);
/* serde_json::to_value(decision) ; nouvelle référence, nullptr si mémoire. */
NODISCARD json_t *mh_vbs_decision_json(const mh_vbs_decision *d);
/* vbs::decide : 0 et la décision, ou -1 et le message de l'erreur Rust. */
NODISCARD int mh_vbs_decide(const mh_config *cfg, double lat, double lon, mh_vbs_decision *d, char *err,
			    size_t el);
/* VBSD_BIN donné et présent (Path::exists). */
NODISCARD bool mh_vbs_bin_ok(const mh_config *cfg);

/* vbs::family */
const char *mh_vbs_family(const char *rec, size_t n);
/* vbs::receiver_from_generator : récepteur et firmware ajoutés à rec et fw. */
void mh_vbs_receiver_from_generator(const char *gen, size_t n, mh_buf *rec, mh_buf *fw);
/* Les bases restent à l'appelant. Le banc fournit une décision en mémoire. */
NODISCARD int mh_vbs_calculer(mh_db *db, const mh_config *cfg, const mh_vbs_views *bases,
		    int (*decider)(const mh_config *, double, double, mh_vbs_decision *, char *, size_t),
		    size_t *nt, size_t *ns, char *err, size_t el);

/* vbs::coverage_grid : points (lat, lon) ; *out alloué (2 réels par point). 0, ou -1. */
NODISCARD int mh_vbs_coverage_grid(const double *pts, size_t npts, double step_km, double margin_km, double **out,
				   size_t *nout);

/* Drapeau vbs_refresh : posé (routes, surveillance), relevé et effacé (boucle de couverture). */
void mh_vbs_refresh_set(const mh_config *cfg);
NODISCARD bool mh_vbs_refresh_take(const mh_config *cfg);

/* Boucle de couverture (vbs::spawn_coverage) : un tour toutes les 30 s ; état gardé d'un tour
 * à l'autre. Rend vrai si la couverture a été recalculée à ce tour. */
typedef struct {
	char *last_sig;
	bool ran;
	int64_t last_run_ms; /* horloge monotone */
} mh_vbs_loop;
void mh_vbs_loop_free(mh_vbs_loop *l);
/* Arrêt demandé : un calcul de couverture en cours s'interrompt avant l'appel suivant de vbsd. */
void mh_vbs_abort(void);
bool mh_vbs_coverage_tick(mh_vbs_loop *l, struct mh_db_pool *pool, const mh_config *cfg, int64_t now_ms);

#endif
