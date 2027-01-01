/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pages publiques du hub : /etat, /couverture, /recepteurs, /bilan (transparence publique), /aide,
 * /vie-privee et /rover (application web des rovers, publiques_rover.c).
 *
 * Ce fichier est le CŒUR : il ne lit ni la base ni le réseau. Le gabarit Vigie (en-tête, menu,
 * pied, briques du dessin des pages publiques) est dans publiques_vigie.c ; les routes,
 * le réglage de l'administrateur et la lecture de la base dans routes_publiques.c et
 * publiques_donnees.c. Fonction nouvelle, sans équivalent dans le hub Rust.
 *
 * Ce que le cœur garantit, et que tests/test_publiques.c et fuzz/fuzz_publiques.c vérifient :
 *   - tout est éteint par défaut : une page éteinte répond 404, sans rien calculer ni retenir ;
 *   - aucune donnée personnelle : les structures d'entrée n'ont ni compte, ni adresse IP, ni
 *     adresse de courriel ; une station n'apparaît (nom et position) que si son propriétaire a
 *     donné son accord (`accord_public`, faux par défaut) ; sinon elle n'est que comptée ;
 *   - la position publiée est celle du nœud d'une grille (1 km par défaut) : deux points de la
 *     même case donnent exactement le même texte ;
 *   - rien d'inventé : une valeur absente s'écrit « non renseigné » ;
 *   - pages légères (HTML seul, sans script ni ressource extérieure), en français et en anglais ;
 *   - cache côté serveur et limite de visites par adresse, tous deux de taille fixe.
 *
 * Plusieurs fils : un mh_pub n'est jamais touché sans le verrou de l'appelant, mais la lecture
 * de la base et le calcul d'une page se font sans lui (mh_pub_preparer, mh_pub_calculer,
 * mh_pub_garder) : une page lue en boucle ne bloque ni les autres pages ni l'API.
 */
#ifndef MH_PUBLIQUES_H
#define MH_PUBLIQUES_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

typedef enum { MH_PUB_ETAT = 0, MH_PUB_COUVERTURE, MH_PUB_RECEPTEURS, MH_PUB_BILAN, MH_PUB_AIDE, MH_PUB_VIE_PRIVEE,
	       MH_PUB_ROVER, MH_PUB_NPAGES } mh_pub_page;
typedef enum { MH_PUB_FR = 0, MH_PUB_EN } mh_pub_langue;
typedef enum { MH_PUB_HTML = 0, MH_PUB_GEOJSON } mh_pub_format;

/* ---- Réglages (tous modifiables depuis le back-office ; rien n'est allumé par défaut) ---- */

typedef enum {
	MH_PUB_R_ETAT = 0, /* interrupteurs : mêmes rangs que mh_pub_page */
	MH_PUB_R_COUVERTURE,
	MH_PUB_R_RECEPTEURS,
	MH_PUB_R_BILAN,
	MH_PUB_R_AIDE,
	MH_PUB_R_VIE_PRIVEE,
	MH_PUB_R_ROVER, /* application web des rovers (/rover) */
	MH_PUB_R_ARRONDI_M, /* pas de la grille des positions, en mètres */
	MH_PUB_R_CACHE_S, /* durée de vie d'une page calculée, en secondes */
	MH_PUB_R_VISITES_MIN, /* visites permises par adresse et par minute */
	MH_PUB_NREGLAGES
} mh_pub_reglage;

typedef struct {
	unsigned v[MH_PUB_NREGLAGES];
} mh_pub_reglages;

/* Ce que l'onglet « Pages publiques » affiche pour un réglage : valeur par défaut, bornes, option
 * recommandée et sa raison, dans les deux langues. */
typedef struct {
	const char *cle; /* nom du réglage, par exemple « pages_publiques.etat » */
	bool interrupteur; /* vrai : « on » ou « off » ; faux : nombre entre min et max */
	unsigned defaut, min, max, recommande;
	const char *titre_fr, *titre_en;
	const char *raison_fr, *raison_en; /* pourquoi l'option recommandée */
} mh_pub_reglage_desc;

const mh_pub_reglage_desc *mh_pub_reglages_desc(size_t *n);
void mh_pub_reglages_defaut(mh_pub_reglages *r);
/* Pose un réglage lu en texte (« on »/« off » ou nombre). Faux, sans rien changer, si la clé est
 * inconnue ou la valeur illisible ou hors bornes. */
NODISCARD bool mh_pub_reglage_poser(mh_pub_reglages *r, const char *cle, const char *valeur);

/* ---- Demande d'un visiteur ---- */

typedef struct {
	mh_pub_page page;
	mh_pub_format format;
	mh_pub_langue langue;
	int annee; /* /bilan seulement ; 0 : la dernière année connue */
	int chapitre; /* /aide seulement : rang du chapitre (MH_PUB_AIDE_CHAPITRES), 0 par défaut */
	bool sans_operateurs; /* visite venue par le frontal public : pas de lien vers l'administration */
} mh_pub_requete;

/* Lit le chemin, la chaîne de requête et l'en-tête Accept-Language (chacun peut être absent :
 * pointeur nul et longueur 0). Faux si le chemin n'est pas celui d'une page publique. Seuls
 * « lang=fr|en », pour /bilan « annee=AAAA » et pour /aide « chapitre=nom » sont lus ; tout le reste est ignoré, si bien que
 * deux adresses qui ne diffèrent que par des paramètres inconnus donnent la même demande. */
NODISCARD bool mh_pub_route(const char *chemin, size_t nc, const char *requete, size_t nr, const char *langues,
			    size_t nl, mh_pub_requete *out);

/* Langue demandée pour une page qui existe en français et en anglais, avec les mêmes règles que les
 * pages publiques : « lang=fr|en » de la chaîne de requête d'abord, sinon la langue préférée de
 * l'en-tête Accept-Language parmi le français et l'anglais, sinon le français. Sert au manuel des
 * opérateurs (/manuel), propre au hub C. */
NODISCARD mh_pub_langue mh_pub_langue_demandee(const char *requete, size_t nr, const char *langues, size_t nl);

/* ---- Données d'une page (fournies par l'appelant ; aucune n'est personnelle) ---- */

/* Station. Volontairement sans propriétaire, sans adresse et sans compte. */
typedef struct {
	const char *nom; /* nom du point de montage */
	bool accord_public; /* accord du propriétaire pour paraître ; faux par défaut */
	bool position_connue;
	double lat, lon; /* position exacte, en degrés : jamais publiée telle quelle */
	bool en_ligne;
	int64_t vu_unix; /* dernière réception, secondes Unix ; 0 : jamais vue ou inconnue */
} mh_pub_station;

typedef enum { MH_PUB_S_OK = 0, MH_PUB_S_DEGRADE, MH_PUB_S_PANNE, MH_PUB_S_INCONNU } mh_pub_etat_service;

typedef struct {
	const char *nom_fr, *nom_en;
	mh_pub_etat_service etat;
	/* Remarque (facultative), écrite par le hub d'après sa mesure ; « depuis HH:MM » y est ajouté
	 * quand `depuis_unix` est connu (> 0). */
	const char *note_fr, *note_en;
	int64_t depuis_unix;
	bool corrections; /* le service des corrections RTK (caster) : titre de /etat */
} mh_pub_service;

typedef enum { MH_PUB_C_COMPATIBLE = 0, MH_PUB_C_PARTIEL, MH_PUB_C_NON } mh_pub_compat;

typedef struct {
	const char *marque, *modele;
	mh_pub_compat compat;
	const char *note_fr, *note_en; /* facultatives */
} mh_pub_recepteur;

/* Une ligne de l'historique de la liste des récepteurs : la date et ce qui a changé, sans le nom
 * de la personne qui a fait le changement. */
typedef struct {
	int64_t quand_unix;
	const char *texte_fr, *texte_en;
} mh_pub_histo;

typedef struct {
	bool connu;
	int64_t v;
} mh_pub_entier;
typedef struct {
	bool connu;
	double v;
} mh_pub_reel;

typedef struct {
	int annee;
	mh_pub_entier stations, comptes, volume_octets;
	mh_pub_reel disponibilite_pct; /* 0 à 100 */
	const char *couts_fr, *couts_en; /* champs libres écrits par l'administrateur */
	const char *soutiens_fr, *soutiens_en;
	/* Période sur laquelle la disponibilité et le volume ont été mesurés, en secondes Unix (fin
	 * exclue). Le hub ne garde le trafic et les résultats des sondes que RETENTION_DAYS jours :
	 * la page dit donc toujours sur quoi portent ces deux chiffres. 0 et 0 : non écrite. */
	int64_t mesure_debut, mesure_fin;
	int64_t releve_le; /* date du relevé des nombres de stations et de comptes ; 0 : non écrite */
} mh_pub_bilan;

/* /aide : ce que les chapitres citent, lu dans la configuration du hub et les mentions légales ; nul ou 0 : non réglé (la
 * page le dit, sans rien inventer). */
#define MH_PUB_AIDE_CHAPITRES 4
typedef struct {
	const char *caster_hote; /* adresse publique du caster (HUB_PUBLIC_CASTER_HOST) */
	unsigned caster_port; /* son port public (HUB_PUBLIC_CASTER_PORT) */
	const char *point_proche; /* point de montage de la base la plus proche (NEAR, servi par le caster du hub) */
	const char *contact; /* contact de l'opérateur (case « contact » des mentions légales) */
} mh_pub_aide;

/* /vie-privee : responsable du traitement et mentions légales (textes légaux écrits et publiés par
 * l'administrateur), durées de conservation en vigueur dans ce hub. Nul ou 0 : non disponible (la
 * page le dit, avec la raison). */
typedef struct {
	const char *organisation, *contact, *dpo; /* cases des mentions légales ; dpo nul : non désigné */
	/* Mentions légales publiées dans la langue de la page, déjà rendues en HTML et vérifiées
	 * (legal.h, mh_legal_html_refus) ; nul : pas publiées. */
	const char *mentions_html;
	unsigned trace_h; /* trace des positions d'une session (traces des rovers), en heures ; 0 : non lue */
	bool trace_aucune; /* vrai : aucune trace gardée (réglage à 0, conservation.h) ; trace_h est ignoré */
	unsigned journal_j; /* journal des connexions (conservation des séries), en jours ; 0 : non purgé */
	const char *detail; /* journal détaillé du caster (castreg_reglages.h, log_detail) : « always » (gardé en
			     * permanence), ou la date de fin des 24 h ; nul : éteint */
} mh_pub_vie_privee;

/* Exploitant par défaut, nommé dans le badge des coûts de /bilan (« écrit par … ») tant que
 * l'administrateur n'a pas réglé son nom (réglage « pages_publiques.exploitant »). */
#define MH_PUB_EXPLOITANT_FR "l’administrateur"
#define MH_PUB_EXPLOITANT_EN "the administrator"

typedef struct {
	const char *nom_reseau; /* nom du hub (réglage « hub:name », D2), titre des pages ; nul : « RTKC Hub » */
	/* qui tient le réseau (réglage de l'administrateur, nom d'un service ou d'une association,
	 * jamais traduit) ; nul ou vide : MH_PUB_EXPLOITANT_FR / _EN */
	const char *exploitant;
	int64_t maintenant_unix; /* date du relevé, écrite en pied de page */
	const mh_pub_service *services; /* /etat */
	size_t n_services;
	const mh_pub_station *stations; /* /etat (comptes seulement) et /couverture */
	size_t n_stations;
	const mh_pub_recepteur *recepteurs; /* /recepteurs */
	size_t n_recepteurs;
	const mh_pub_histo *histo;
	size_t n_histo;
	const mh_pub_bilan *bilan; /* /bilan ; nul : aucun bilan */
	const int *annees; /* /bilan : années dont un bilan est publié, dans l'ordre croissant */
	size_t n_annees;
	const mh_pub_aide *aide; /* /aide ; nul : rien de réglé */
	const mh_pub_vie_privee *vie_privee; /* /vie-privee ; nul : rien de lu */
	/* /rover : durée de la trace des positions d'une session gardée par le hub (conservation.h),
	 * en heures, dite à côté des corrections ; 0 : non lue (la page le dit). */
	unsigned rover_trace_h;
	bool rover_trace_aucune; /* vrai : aucune trace gardée (réglage à 0) ; rover_trace_h est ignoré */
	const char *rover_detail; /* journal détaillé du caster, comme mh_pub_vie_privee.detail */
	/* /rover : vrai si l'espace libre-service des comptes NTRIP est éteint (réglage de
	 * l'administrateur « rovers:comptes:libre_service », éteint par défaut) : « Voir mon compte » et
	 * « Changer le mot de passe » sont alors désactivés, avec la raison. Faux (valeur nulle) : allumés. */
	bool rover_demandes;
	bool rover_libre_eteint;
} mh_pub_donnees;

#define MH_PUB_ARRONDI_DEFAUT_M 1000u
#define MH_PUB_PAGE_MAX ((size_t)4 * 1024 * 1024) /* taille maximale d'une page calculée */

/* Nœud de grille le plus proche de (lat, lon), pour un pas donné en mètres. Faux si la position
 * n'est pas un point de la Terre (non finie ou hors bornes). */
NODISCARD bool mh_pub_arrondir(double lat, double lon, unsigned pas_m, double *olat, double *olon);

/* Texte quelconque écrit dans une page HTML : signes actifs remplacés, caractères de commande
 * retirés, octets hors UTF-8 remplacés par U+FFFD, au plus `max` octets lus. `lignes` : retours à la
 * ligne gardés (<br>). */
void mh_pub_html(mh_buf *b, const char *s, size_t max, bool lignes);

/* Écrit la page dans `out` (initialisé par l'appelant). 0, ou -1 si la page ne tient pas ou si la
 * mémoire manque. `r` donne le pas d'arrondi et les pages allumées (liens du menu). */
NODISCARD int mh_pub_rendre(const mh_pub_requete *q, const mh_pub_reglages *r, const mh_pub_donnees *d, mh_buf *out);

/* Page « fonction éteinte » (gabarit de la page éteinte, avec la feuille des pages
 * publiques), servie avec le statut 404 à la place d'une page éteinte : en-tête et menu des pages
 * allumées, panneau qui dit que l'administrateur n'a pas publié cette page, pied sans lien vers une
 * page éteinte. `nom` : nom du hub (nul : « RTKC Hub »). Rien n'est lu
 * dans la base. 0, ou -1 si la mémoire manque. */
NODISCARD int mh_pub_rendre_eteinte(mh_pub_page page, mh_pub_langue l, const mh_pub_reglages *r, const char *nom,
				    mh_buf *out);
/* La même, sans le lien « Espace des opérateurs » si `sans_operateurs` (visite venue par le frontal public). */
NODISCARD int mh_pub_rendre_eteinte_pour(mh_pub_page page, mh_pub_langue l, const mh_pub_reglages *r, const char *nom,
				       bool sans_operateurs, mh_buf *out);
/* Page « fonction éteinte » de /rover (réponse 404 quand la page est éteinte) : gabarit des pages
 * publiques, menu des pages allumées selon `r`, nom du hub (nul : « RTKC Hub »). 0, ou -1 si la
 * mémoire manque. */
NODISCARD int mh_pub_rendre_rover_eteinte(mh_pub_langue langue, const mh_pub_reglages *r, const char *nom, mh_buf *out);

/* ---- Service complet : interrupteur, limite par adresse, cache, calcul ---- */

typedef struct mh_pub mh_pub;

/* Rend les données d'une demande, appelée seulement quand le cache n'a pas la page. Résultat :
 * 0 (données prêtes, valables jusqu'au retour de mh_pub_servir), 1 (rien à montrer : 404) ou
 * -1 (panne : 503). */
typedef int mh_pub_source(void *ctx, const mh_pub_requete *q, mh_pub_donnees *d);

typedef struct {
	int statut; /* 200, 404, 429 ou 503 */
	const char *type; /* Content-Type, si statut 200 */
	/* Valable jusqu'au prochain appel de mh_pub_servir, mh_pub_regler, mh_pub_vider_cache ou
	 * mh_pub_liberer sur le même mh_pub : l'appelant le copie ou l'envoie avant de rendre la main
	 * à la boucle d'événements. */
	const char *corps;
	size_t n;
	unsigned max_age_s; /* Cache-Control: public, max-age=…, si statut 200 */
	unsigned reessayer_s; /* Retry-After, si statut 429 */
	mh_pub_langue langue; /* Content-Language */
	bool du_cache;
	/* statut 404 d'une page publique éteinte (adresse connue) : l'appelant sert la page « fonction
	 * éteinte » (mh_pub_rendre_eteinte) de `page` ; faux pour une adresse inconnue */
	bool eteinte;
	mh_pub_page page;
} mh_pub_reponse;

NODISCARD mh_pub *mh_pub_creer(void);
void mh_pub_liberer(mh_pub *p);
/* Nouveaux réglages (copiés) : le cache est vidé, l'effet est immédiat. */
void mh_pub_regler(mh_pub *p, const mh_pub_reglages *r);
/* À appeler quand une donnée publiée change par une action de l'administrateur ou d'un
 * propriétaire (accord retiré, liste des récepteurs, bilan) : l'effet est immédiat. */
void mh_pub_vider_cache(mh_pub *p);

/* Sert une visite. `ip` : adresse du visiteur (4 ou 16 octets), employée seulement pour la limite
 * de visites, jamais écrite ni publiée ; une adresse IPv6 compte par préfixe /64. `ms` : horloge
 * monotone en millisecondes. Une page éteinte ou inconnue rend 404 avant tout autre calcul. */
void mh_pub_servir(mh_pub *p, const char *chemin, size_t nc, const char *requete, size_t nr, const char *langues,
		   size_t nl, const unsigned char *ip, size_t nip, int64_t ms, mh_pub_source *source, void *ctx,
		   mh_pub_reponse *out);

/* mh_pub_servir en trois temps, pour un appelant à plusieurs fils qui ne garde pas son verrou
 * pendant la lecture de la base :
 *   1. mh_pub_preparer, verrou tenu : route, interrupteur, limite de visites, cache. Si `k->calculer`
 *      est faux, `out` est la réponse (corps valable comme pour mh_pub_servir, à copier avant de
 *      rendre le verrou) ; sinon la page est à calculer (out->statut vaut 503 d'ici là) ;
 *   2. mh_pub_calculer, SANS le verrou : la source (lecture de la base) et le calcul de la page dans
 *      `page`, avec les réglages relevés en 1. 0 : page prête ; 1 : rien à montrer (404) ; -1 : panne
 *      ou mémoire (503) ;
 *   3. mh_pub_garder, verrou tenu : la page calculée entre au cache, sauf si les réglages ou les
 *      données publiées ont changé entre-temps (cache vidé depuis 1) : elle n'est alors servie qu'une
 *      fois. */
typedef struct {
	bool calculer;
	mh_pub_requete q;
	mh_pub_reglages r;
	int64_t ms;
	uint64_t generation;
} mh_pub_calcul;
void mh_pub_preparer(mh_pub *p, const char *chemin, size_t nc, const char *requete, size_t nr, const char *langues,
		     size_t nl, const unsigned char *ip, size_t nip, int64_t ms, mh_pub_reponse *out, mh_pub_calcul *k);
/* La même, pour une visite dont le pied ne porte pas le lien « Espace des opérateurs » (`sans_operateurs`). */
void mh_pub_preparer_pour(mh_pub *p, const char *chemin, size_t nc, const char *requete, size_t nr, const char *langues,
			  size_t nl, const unsigned char *ip, size_t nip, int64_t ms, bool sans_operateurs, mh_pub_reponse *out,
			  mh_pub_calcul *k);
NODISCARD int mh_pub_calculer(const mh_pub_calcul *k, mh_pub_source *source, void *ctx, mh_buf *page);
void mh_pub_garder(mh_pub *p, const mh_pub_calcul *k, const char *corps, size_t n);

#endif
