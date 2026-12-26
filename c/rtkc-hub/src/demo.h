/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mode démonstration du hub, PROPRE AU HUB C (décision du propriétaire du 21/12/2026) : tant qu'un
 * hub n'a aucune vraie base ni aucun caster public, Vigie montre des bases et des rovers FICTIFS,
 * pour faire voir à quoi ressemble un vrai réseau (carte des bases, carte des rovers, tri par
 * altitude et par vitesse, statistiques).
 *
 * Ce fichier est la partie pure (aucune base de données, aucun réseau) : la liste fixe des bases et
 * des rovers inventés, leur état à un instant donné, et l'ajout de ces objets aux réponses JSON des
 * routes lues par Vigie. Tout est déterministe : une même heure donne toujours les mêmes valeurs
 * (essais stables), et les rovers bougent doucement d'une minute à l'autre.
 *
 * Règles (routes_demo.c les applique) :
 *   - rien n'est écrit en base, rien ne sort du hub : ni sourcetable, ni configuration du caster,
 *     ni caster public, ni Station, ni export CSV ou RINEX ; seulement les réponses lues par Vigie ;
 *   - chaque objet ajouté porte « "demo": true » ;
 *   - positions arrondies comme les vraies (0,001° dans les listes et la carte, 0,0001° dans la trace,
 *     mailles de 0,1° vues par 3 sessions au moins dans les statistiques) ;
 *   - aucune donnée réelle : lieux, noms, adresses IP (plage de documentation 192.0.2.0/24, RFC 5737)
 *     et mesures sont inventés.
 */
#ifndef MH_DEMO_H
#define MH_DEMO_H

#include <stddef.h>
#include <stdint.h>

#include <jansson.h>

#include "compat.h"

/* Taille par défaut du jeu fictif. */
#define MH_DEMO_NB_BASES 12
#define MH_DEMO_VBS_POINT "VBS"
#define MH_DEMO_SSR_POINT "DEMO_SSR0"
#define MH_DEMO_NB_ROVERS 20
/* Taille la plus grande (banc de charge, variable de développement MH_MODE_DEMO_TAILLE). */
#define MH_DEMO_MAX_BASES 20000
#define MH_DEMO_MAX_ROVERS 200000
/* Numéro de session du rover fictif i : MH_DEMO_ID0 + 1 + i (bien au-delà des vraies sessions, et
 * sous 2^53 : Vigie lit les numéros en nombres JavaScript, exacts seulement jusque-là). */
#define MH_DEMO_ID0 ((int64_t)9000000000000000)

typedef struct {
	const char *mp;        /* point de montage, « DEMO01 »… */
	const char *lieu;      /* nom affiché */
	const char *pays;      /* ISO 3166-1 alpha-3 */
	double lat, lon, h;    /* degrés, degrés, hauteur ellipsoïdale (m) */
	const char *etat;      /* « active » ou « degraded » */
	int silence_s;         /* > 0 : muette depuis ce nombre de secondes */
	int score;             /* note de santé (0 à 100) */
	const char *situation; /* situation de l'antenne (bases_situation.h) */
} mh_demo_base;

typedef struct {
	const char *nom;     /* logiciel annoncé (unique) */
	const char *famille; /* logiciel regroupé dans les statistiques */
	const char *kind, *label, *classe, *milieu;
	int base;            /* indice de la base servie */
	double lat, lon;     /* centre du trajet */
	double cap;          /* direction du trajet, degrés */
	double v_kmh;        /* vitesse nominale */
	double alt, agl;     /* altitude au-dessus de la mer, hauteur au-dessus du sol (m) */
	double longueur;     /* > 0 : aller-retour de cette longueur (m) ; < 0 : cercle de ce rayon ; 0 : immobile */
	int qualite;         /* 4 fixé, 5 flottant, 2 DGNSS */
	const char *mer, *mer_en;
} mh_demo_rover;

/* État d'un rover fictif à l'instant t. */
typedef struct {
	double lat, lon, alt, agl, v_kmh, cap, dist_km;
	bool a_cap;
	int qualite, nsats;
	double hdop, age;
	int64_t debut; /* début de la session (s Unix) */
} mh_demo_etat;

/* Les 12 bases et 20 rovers du jeu par défaut (toujours les premiers du jeu). */
extern const mh_demo_base mh_demo_bases[MH_DEMO_NB_BASES];
extern const mh_demo_rover mh_demo_rovers[MH_DEMO_NB_ROVERS];

/* Taille du jeu, pour un banc de charge (aucun bouton dans Vigie) : `bases` et `rovers` bornés entre la
 * taille par défaut et la plus grande. Au-delà des 12 et 20, des bases et des rovers inventés, tirés
 * de leur seul numéro (déterministe), groupés autour de villes (France, Europe de l'Ouest, monde),
 * bateaux au large, avions et drones dans les airs. À appeler au démarrage, avant tout service (rien
 * n'est verrouillé). 0, ou -1 (mémoire : jeu par défaut). */
NODISCARD int mh_demo_taille(int64_t bases, int64_t rovers);
/* Même chose depuis un texte « bases,rovers » (MH_MODE_DEMO_TAILLE) ; -1 si le texte est mal formé
 * (jeu inchangé) ou la mémoire manque. */
NODISCARD int mh_demo_taille_texte(const char *s);
/* Vrai si le mode démonstration montre les objets fictifs à l'auteur de la requête (routes_demo.c ;
 * compte connecté, réglage allumé, aucune vraie base ni caster public, pas un propriétaire). */
struct mh_ctx;
bool mh_demo_actif(struct mh_ctx *c);
/* Lit MH_MODE_DEMO_TAILLE au démarrage du hub (routes_demo.c). */
void mh_demo_demarrer(void);
/* Retour au jeu par défaut (mémoire rendue). */
void mh_demo_liberer(void);
int mh_demo_corrections(json_t *doc);
int mh_demo_nb_bases(void);
int mh_demo_nb_rovers(void);
/* Base ou rover fictif de rang i (0 <= i < mh_demo_nb_bases() ou mh_demo_nb_rovers()). */
const mh_demo_base *mh_demo_base_n(int i);
const mh_demo_rover *mh_demo_rover_n(int i);

void mh_demo_rover_a(int i, int64_t t, mh_demo_etat *e);
/* Indice du rover fictif de ce numéro de session, ou -1. */
int mh_demo_rover_id(int64_t id);
/* Indice de la base fictive de ce point de montage (n octets), ou -1. */
int mh_demo_base_mp(const char *mp, size_t n);
/* Nombre de rovers fictifs servis par la base i. */
int mh_demo_clients(int i);
/* Vrai si la base i diffuse. */
bool mh_demo_diffuse(int i);

/* Localisation d'un point (pays, région, département : bases_lieux.h), ou nullptr (tout à null). */
typedef void (*mh_demo_lieu_fn)(double lat, double lon, json_t **pays, json_t **reg, json_t **dep, char rid[16]);

/* Filtres de GET /api/v1/bases (nullptr ou -1 : absent). */
typedef struct {
	const char *origin, *state, *q;
	size_t q_len;
	int qc;     /* -1 absent, 0 faux, 1 vrai */
	bool bench; /* filtre de banc donné : aucune base fictive n'est sur un banc */
	int64_t limit, offset;
} mh_demo_filtre;

/* Ajouts aux réponses (0, ou -1 : mémoire ou forme inattendue ; le document est alors à jeter). */
NODISCARD int mh_demo_bases_liste(json_t *doc, int64_t t, const mh_demo_filtre *f);
NODISCARD int mh_demo_base_une(json_t **out, int i, int64_t t);
NODISCARD int mh_demo_bases_live(json_t *doc, int64_t t, int live, const char *origin);
NODISCARD int mh_demo_bases_extras(json_t *doc, const char *origin, mh_demo_lieu_fn lieu);
NODISCARD int mh_demo_overview(json_t *doc, int64_t t);
NODISCARD int mh_demo_rovers_liste(json_t *arr, int64_t t);
NODISCARD int mh_demo_rovers_mouvement(json_t *doc, int64_t t);
NODISCARD int mh_demo_rover_fiche(json_t **out, int i, int64_t t);
/* rovers faux : les bases seulement (GET /api/v1/rovers/map?kind=base, propre au hub C). */
NODISCARD int mh_demo_carte(json_t *doc, int64_t t, bool rovers);
/* Objets d'un rover fictif, tels que GET /api/v1/rovers et GET /api/v1/rovers/motion les donnent (à libérer ;
 * nul : mémoire). */
json_t *mh_demo_session_objet(int i, int64_t t);
/* Ce que Vigie tire de ces deux objets (mêmes arrondis), sans les construire : vue « grand réseau ». */
typedef struct {
	double lat, lon, vit, alt, agl, cap; /* cap : NAN sans cap */
	int q;
	double ttff, dist;
	int64_t duree;
	const char *kind, *label, *milieu, *nom, *served;
} mh_demo_vue;
void mh_demo_rover_vue(int i, int64_t t, mh_demo_vue *v);
json_t *mh_demo_mouv_objet(int i, int64_t t);
NODISCARD int mh_demo_sessions(json_t *arr, int64_t t, const char *mp, size_t mp_len, int64_t limit);
NODISCARD int mh_demo_rovers_stats(json_t *doc, int64_t t, double heures);
NODISCARD int mh_demo_reseau(json_t *doc, int64_t t, int64_t heures);
NODISCARD int mh_demo_simultanes(json_t *doc, int64_t t, int64_t heures, int64_t pas_min);
/* Plus fort de chaque jour UTC (mêmes rovers que mh_demo_simultanes) ; rovers différents et heures
 * servies (mêmes sessions que mh_demo_rovers_stats). */
NODISCARD int mh_demo_pics(json_t *doc, int64_t t, int64_t jours);
NODISCARD int mh_demo_distincts(json_t *doc, int64_t t, int64_t jours);

#endif
