/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fond de carte OpenFreeMap des cartes de Vigie, PROPRE AU HUB C (réglage allumé d'origine,
 * Système › Données, administrateur). Le navigateur ne contacte jamais un tiers : le style, le
 * TileJSON, les tuiles vectorielles, l'ombrage du relief, les polices (glyphes) et les pictogrammes
 * passent par le hub (GET /carte-fond/{*name}), qui les demande à tiles.openfreemap.org et les garde
 * dans un cache sur disque (plafonné, 30 jours par défaut) : la carte marche hors ligne une fois en
 * cache, et une copie périmée est rendue si l'amont ne répond pas.
 *
 * Liste blanche stricte : un seul hôte (MH_FOND_AMONT, écrit ici et jamais lu d'une requête), et
 * seulement les chemins de la forme que les styles d'OpenFreeMap demandent (mh_fond_chemin) :
 * aucune adresse arbitraire (pas de SSRF), pas de requête (« ? »), corps plafonné, délai borné,
 * aucune redirection suivie (meteo_http.h).
 *
 * Réglages de l'exploitant (variables d'environnement, lues une fois) :
 *   MH_FOND_CARTE_DEFAUT  « 0 » : éteint tant que l'administrateur n'a rien réglé ;
 *   MH_FOND_CARTE_DIR   dossier du cache (chemin absolu) ; défaut /var/lib/hub/fond-carte ; dossier
 *                       absent ou non inscriptible : pas de cache (chaque demande va à l'amont) ;
 *   MH_FOND_CARTE_MO    plafond du cache en mégaoctets (1 à 65 536 ; défaut 512) ;
 *   MH_FOND_CARTE_JOURS durée de garde d'un fichier en jours (1 à 365 ; défaut 30).
 *   MH_FOND_CARTE_AMONT_ESSAI  ESSAIS SEULEMENT : « http://127.0.0.1:PORT » remplace l'hôte (toute
 *                       autre valeur est refusée et ignorée, avec un avertissement).
 */
#ifndef MH_FOND_CARTE_H
#define MH_FOND_CARTE_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

/* Le seul hôte contacté. */
#define MH_FOND_AMONT "https://tiles.openfreemap.org/"
/* Préfixe des adresses réécrites dans le style et le TileJSON (route du hub). */
#define MH_FOND_LOCAL "/carte-fond/"
/* Chemin canonique : 160 octets au plus (zéro compris). */
#define MH_FOND_CHEMIN_MAX 160
/* Plus grosse réponse acceptée de l'amont (une tuile pèse rarement plus de 1 Mio). */
#define MH_FOND_CORPS_MAX ((size_t)4 * 1024 * 1024)
#define MH_FOND_DELAI_S 15
/* Clé du réglage dans la table settings. */
#define MH_FOND_CLE "vigie:fond_carte"

typedef enum {
	MH_FOND_STYLE,   /* styles/<nom> : JSON réécrit */
	MH_FOND_TILEJSON, /* planet : JSON réécrit */
	MH_FOND_TUILE,   /* planet/<version>/<z>/<x>/<y>.pbf */
	MH_FOND_RELIEF,  /* natural_earth/ne2sr/<z>/<x>/<y>.png */
	MH_FOND_GLYPHES, /* fonts/<police>/<début>-<fin>.pbf */
	MH_FOND_SPRITE_JSON,
	MH_FOND_SPRITE_PNG,
} mh_fond_genre;

/* Chemin demandé (décodé, `n` octets, sans « / » de tête) accepté ? Écrit la forme canonique (le
 * même texte) et le genre. Fonction pure. */
NODISCARD bool mh_fond_chemin(const char *p, size_t n, char canon[MH_FOND_CHEMIN_MAX], mh_fond_genre *g);
/* Type MIME servi pour un genre. */
const char *mh_fond_mime(mh_fond_genre g);
/* Adresse de l'amont pour un chemin canonique : `amont` (MH_FOND_AMONT en service) suivi du chemin,
 * espaces écrites %20. 0, ou -1 si `out` est trop petit. */
NODISCARD int mh_fond_url(const char *amont, const char *canon, char *out, size_t n);
/* Copie `in` dans `out` en remplaçant chaque MH_FOND_AMONT par MH_FOND_LOCAL. 0 ou -1 (mémoire). */
NODISCARD int mh_fond_reecrire(const char *in, size_t n, mh_buf *out);
/* Lecture du réglage (valeur JSON de la table settings) : {"enabled": bool}. Faux si illisible. */
NODISCARD bool mh_fond_reglage_lire(const char *txt, size_t n, bool *actif);

/* Récupération à l'amont (mh_meteo_get en service ; remplaçable par les essais). */
typedef int (*mh_fond_recuperer_fn)(const char *url, int delai_s, size_t max_body, int *status, mh_buf *resp);

typedef struct {
	char dir[512];       /* vide : pas de cache */
	uint64_t plafond;    /* octets */
	int64_t duree_s;     /* garde d'un fichier */
	char amont[64];      /* MH_FOND_AMONT, ou l'adresse locale des essais */
	mh_fond_recuperer_fn recuperer;
} mh_fond_cfg;

/* Configuration de service, lue une fois dans l'environnement (voir plus haut). */
const mh_fond_cfg *mh_fond_cfg_service(void);

typedef enum {
	MH_FOND_OK = 0,
	MH_FOND_REFUSE = -1,   /* chemin hors de la liste : 404, rien demandé à l'amont */
	MH_FOND_ABSENT = -2,   /* l'amont répond 404 */
	MH_FOND_INJOIGNABLE = -3, /* amont injoignable, trop gros, ou autre statut, et rien en cache */
} mh_fond_res;

/* Sert un chemin : cache frais, sinon l'amont (réponse rangée dans le cache), sinon une copie
 * périmée du cache. `corps` initialisé par l'appelant ; `*mime` : type servi. `*du_cache` (nullptr
 * permis) : vrai si la réponse vient du cache. */
NODISCARD mh_fond_res mh_fond_servir(const mh_fond_cfg *cfg, const char *p, size_t n, mh_buf *corps, const char **mime,
				     bool *du_cache);
/* Octets du cache comptés en mémoire (essais). */
uint64_t mh_fond_cache_octets(const mh_fond_cfg *cfg);
/* Remise à zéro du compte (essais : dossier vidé entre deux cas). */
void mh_fond_cache_oublier(void);

#endif
