/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* releve : couches.rs (lot D) : projet GeoPackage (OGC 1.4) sur SQLite 3.54.1 (amalgamation de
 * libsqlite3-sys 0.39.1, `rover/tiers/sqlite`, mêmes options que rusqlite « bundled »).
 * Erreurs au format `{e:#}` d'anyhow (contextes puis cause, séparés par « : »), messages de
 * SQLite tels que rusqlite les rend. */
#ifndef RL_COUCHES_H
#define RL_COUCHES_H

#include "rover/rl_releve.h"

typedef enum { RL_POINT, RL_LIGNE, RL_SURFACE } rl_geometrie;
typedef enum { RL_TEXTE, RL_NOMBRE, RL_ENTIER, RL_LISTE, RL_CASE, RL_DATE, RL_PHOTO } rl_type_champ;

typedef struct {
    char *p; /* terminée par un NUL (non compté) ; peut contenir des NUL */
    size_t n;
} rl_str;

typedef struct {
    rl_str nom;
    bool has_titre;
    rl_str titre;
    rl_type_champ type;
    rl_str *valeurs; /* RL_LISTE */
    size_t n_valeurs;
    bool obligatoire;
} rl_champ;

typedef struct {
    rl_str nom;
    bool has_titre;
    rl_str titre;
    rl_geometrie geometrie;
    rl_champ *champs;
    size_t n_champs;
} rl_couche;

typedef struct {
    bool has_point_de_montage;
    rl_str point_de_montage;
    bool has_id;
    uint32_t id;
} rl_base;

/* Champ « date » : `horodate::parse_date(s, "%Y-%m-%d").is_ok()` (années -262143 à 262142). */
[[nodiscard]] bool rl_date_valide(const char *s, size_t n);

/* `serde_json::from_value::<Couche>` : faux et message serde sinon. */
[[nodiscard]] bool rl_couche_from_json(const rj *v, rl_couche *out, ge_ds *e);
void rl_couche_free(rl_couche *c);
/* `serde_json::from_value::<Base>`. */
[[nodiscard]] bool rl_base_from_json(const rj *v, rl_base *out, ge_ds *e);
void rl_base_free(rl_base *b);

typedef struct rl_projet rl_projet;

/* Écart voulu (sécurité, défaut 17 du Rust) : vrai après un refus de sécurité. Géométrie plus
 * courte que son enveloppe ou sans point (le Rust panique), nom de couche lu dans le fichier hors
 * de la règle GeoPackage ou absent de gpkg_contents (le Rust le met tel quel dans le SQL et dans
 * le chemin des photos). L'opération rend une erreur propre. Remis à faux par l'appelant
 * (programme d'essai : jeton « S », l'oracle note de même ces cas). */
extern bool rl_couches_securite;

typedef struct {
    rl_projection projection;
    const char *colonne_e, *colonne_n, *colonne_alt, *colonne_nom, *champ_nom; /* alt, nom : NULL si absents */
    size_t colonne_e_n, colonne_n_n, colonne_alt_n, colonne_nom_n, champ_nom_n;
} rl_import_csv;

/* `Projet::ouvrir` (créé s'il manque). */
[[nodiscard]] bool rl_projet_ouvrir(const char *chemin, size_t n, rl_projet **out, ge_ds *e);
void rl_projet_free(rl_projet *p);
/* `couches()` : tableau JSON (définition et `objets`). */
[[nodiscard]] bool rl_projet_couches(rl_projet *p, rj *out, ge_ds *e);
[[nodiscard]] bool rl_projet_creer(rl_projet *p, const rl_couche *c, ge_ds *e);
/* `ajouter` : attrs est un objet JSON (ou NULL : vide). */
[[nodiscard]] bool rl_projet_ajouter(rl_projet *p, const char *couche, size_t cn, const rl_moyenne *sommets, size_t ns,
                                     const rj *attrs, const rl_base *base, bool accepter_refus, int64_t *fid, ge_ds *e);
[[nodiscard]] bool rl_projet_supprimer(rl_projet *p, const char *couche, size_t cn, int64_t fid, bool *supprime,
                                       ge_ds *e);
[[nodiscard]] bool rl_projet_objets(rl_projet *p, const char *couche, size_t cn, rj *out, ge_ds *e);
/* Exports : texte alloué dans *out. */
[[nodiscard]] bool rl_projet_geojson(rl_projet *p, const char *couche, size_t cn, ge_ds *out, ge_ds *e);
[[nodiscard]] bool rl_projet_csv(rl_projet *p, const char *couche, size_t cn, ge_ds *out, ge_ds *e);
[[nodiscard]] bool rl_projet_kml(rl_projet *p, const char *couche, size_t cn, ge_ds *out, ge_ds *e);
[[nodiscard]] bool rl_projet_dxf(rl_projet *p, const char *couche, size_t cn, ge_ds *out, ge_ds *e);
/* `photos` : tableau JSON [{"nom", "contenu_base64"}]. */
[[nodiscard]] bool rl_projet_photos(rl_projet *p, const char *couche, size_t cn, rj *out, ge_ds *e);
[[nodiscard]] bool rl_projet_importer(rl_projet *p, const char *couche, size_t cn, const char *texte, size_t tn,
                                      const rl_import_csv *imp, size_t *n, ge_ds *e);

#endif
