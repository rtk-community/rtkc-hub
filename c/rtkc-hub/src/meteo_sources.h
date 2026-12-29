/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Météo GNSS : sources publiques de données météo (socle commun des modules Open-Meteo, plus tard
 * Météo-France et IGN), PROPRE AU HUB C. Note de conception : docs/conception/meteo-sources.md ;
 * guide : docs/guides/fonction-meteo-gnss.md. Partie PURE (sans base de données) : essais dans
 * tests/test_meteo_sources.c, fuzz dans fuzz/fuzz_meteo_openmeteo.c ; routes et base :
 * routes_meteo_sources.c.
 *
 * TOUT EST ÉTEINT PAR DÉFAUT : interrupteur général éteint, aucun module actif, aucun accord de base.
 * L'adresse du serveur Open-Meteo INCLUS dans le hub (service « open-meteo » du docker-compose.yml, réseau
 * interne) est déjà remplie : un seul geste l'allume. Avec cette adresse exacte, la position d'une base n'est
 * envoyée à personne et aucun accord n'est demandé. Avec toute autre adresse, l'accord de chaque propriétaire
 * reste exigé (mh_meteo_source_locale).
 *
 * ---- Un module = un fichier et une ligne ---------------------------------------------------------
 * Un module est une constante `mh_meteo_module` (identifiant, nom, mention de licence, bornes,
 * analyseur de la réponse). Pour en ajouter un (Météo-France, IGN) : un fichier src/meteo_<nom>.c qui
 * définit `const mh_meteo_module mh_meteo_mod_<nom>`, UNE ligne dans MH_METEO_MODULES (meteo_sources.c)
 * et un mk/ qui ajoute le fichier aux sources du hub. Le socle fournit tout le reste : réglages
 * propres à chaque module (adresse, fichier de clé, débit, quota), grille de position, cache, limites,
 * compteur du jour, arrêt au premier refus, purge, table meteo_obs, routes et page d'administration.
 * Un module dont le fichier n'est pas dans le binaire n'apparaît pas dans la liste (symbole faible).
 *
 * ---- Un seul module actif à la fois (décision de conception) -------------------------------------
 * Le réglage « active_modules » est une LISTE ORDONNÉE, mais le socle n'en accepte qu'UN
 * (MH_METEO_ACTIFS_MAX) : deux sources en même temps imposent de décider qui l'emporte, et un
 * mélange silencieux est exactement ce qu'on veut éviter. Chaque ligne de meteo_obs porte SA source ;
 * changer de module efface les données de l'ancien (jamais de valeurs d'une source étiquetées comme
 * d'une autre). Plus tard, la liste pourra donner un ordre de priorité (source principale, source de
 * secours) sans changer l'interface : la source utilisée reste affichée pour chaque valeur.
 *
 * Les formats de réponse des services sont écrits de mémoire : « format non vérifié à la source, à
 * confirmer au premier appel réel » (note de conception, § 9).
 */
#ifndef MH_METEO_SOURCES_H
#define MH_METEO_SOURCES_H

#include <stddef.h>
#include <stdint.h>

#include <jansson.h>

#include "compat.h"
#include "meteo_http.h"

/* Serveur Open-Meteo inclus : module, hôte exact, adresse d'origine. « elevation=nan » : la valeur est celle de
 * la maille du modèle, le serveur n'a pas à lire de relief ailleurs. */
#define MH_METEO_LOCAL_MODULE "open-meteo"
#define MH_METEO_LOCAL_HOTE "open-meteo:8080"
#define MH_METEO_LOCAL_URL_AVANT /* adresse du guide d'avant : remplacée à la lecture par celle d'origine */            \
	"http://" MH_METEO_LOCAL_HOTE "/v1/forecast?latitude={lat}&longitude={lon}"                                   \
	"&hourly=surface_pressure,temperature_2m,relative_humidity_2m&past_hours=3&forecast_hours=1&models=ecmwf_ifs025"
#define MH_METEO_LOCAL_URL MH_METEO_LOCAL_URL_AVANT "&elevation=nan"
/* Limites du serveur inclus, qui remplacent celles du réglage (faites pour un service extérieur) : le premier
 * appel lit les données du modèle sur internet (30 s au pire avant l'échec). */
#define MH_METEO_LOCAL_DELAI_S 40u
#define MH_METEO_LOCAL_PAR_MIN 60u
#define MH_METEO_LOCAL_QUOTA 5000u
#define MH_METEO_LOCAL_ATTENTE_MAX_S 600 /* nouvel essai après une panne : dix minutes au plus */

#define MH_METEO_ID_MAX 32
#define MH_METEO_MODULES_MAX 8
#define MH_METEO_ACTIFS_MAX 1

/* ---- Grille de position ---------------------------------------------------------------------- */

#define MH_METEO_GRILLE_CD_MIN 1      /* 0,01° : jamais plus fin */
#define MH_METEO_GRILLE_CD_DEFAUT 10  /* 0,1° (environ 11 km) */
#define MH_METEO_GRILLE_CD_MAX 100    /* 1° */

/* Une cellule : coordonnées en centièmes de degré, multiples EXACTS du pas (entiers : aucun
 * arrondi flottant dans ce qui sort du hub). */
typedef struct {
	int32_t lat_cd, lon_cd; /* centièmes de degré, multiples de pas_cd */
	int32_t pas_cd;
} mh_meteo_cellule;

/* Cellule de la position (degrés) : faux si la position ou le pas sont hors bornes ou non finis.
 * La hauteur n'entre jamais ici. */
NODISCARD bool mh_meteo_cellule_de(double lat, double lon, int pas_cd, mh_meteo_cellule *c);
/* « -1.50 », « 48.80 » : deux décimales, au plus 11 caractères. */
void mh_meteo_cd_texte(int32_t cd, char out[16]);
NODISCARD bool mh_meteo_cellule_egale(const mh_meteo_cellule *a, const mh_meteo_cellule *b);

/* Gabarit d'adresse : http(s) acceptable pour le client, accolades permises {lat} et {lon} (chacune
 * au moins une fois), aucune autre accolade ; aucun paramètre dont le nom ressemble à une clé ou un
 * jeton (la clé se donne par un fichier, jamais dans l'adresse). */
NODISCARD bool mh_meteo_gabarit_ok(const char *g, char *err, size_t el);
/* Adresse de la cellule : 0, ou -1 (trop long). */
NODISCARD int mh_meteo_gabarit_remplir(const char *g, const mh_meteo_cellule *c, char *out, size_t n);
/* Même chose avec l'instant (secondes Unix UTC) : l'accolade {date6} devient « maintenant moins
 * MH_METEO_DATE6_RETARD_S » arrondi vers le bas à un multiple de 6 minutes, « AAAA-MM-JJTHH:MM:00Z ».
 * Sans instant (< 0), un gabarit à {date6} n'est pas rempli (-1). */
NODISCARD int mh_meteo_gabarit_remplir_t(const char *g, const mh_meteo_cellule *c, int64_t maintenant, char *out,
					 size_t n);
/* Vrai si l'adresse ne dépend d'aucune cellule ({date6} sans {lat} ni {lon}) : une seule requête sert
 * alors toutes les cellules du même cycle. */
NODISCARD bool mh_meteo_gabarit_partage(const char *g);
#define MH_METEO_DATE6_RETARD_S 720 /* retard de publication SUPPOSÉ, non vérifié */
#define MH_METEO_PARTAGE_S 360      /* durée de vie de la réponse partagée (un cycle de 6 minutes) */

/* « hôte:port » d'une adresse ou d'un gabarit http(s), sous une forme unique : sert à rattacher une pause à
 * l'hôte qui l'a demandée. Nom en minuscules, point final retiré, port toujours écrit (443 en https, 80 en
 * http quand l'adresse n'en donne pas) : « https://h/ », « https://H.:443/ » et « https://h:0443/ » rendent
 * le même texte. Deux NOMS différents d'une même machine (adresse IP, alias) ne sont pas reconnus. Faux (et
 * `out` vide) si l'adresse n'a pas d'hôte lisible. */
#define MH_METEO_HOTE_MAX 255
NODISCARD bool mh_meteo_url_hote(const char *url, char *out, size_t n);

/* ---- Clé d'API (facultative) ----------------------------------------------------------------- */

typedef enum { MH_CLE_AUCUNE = 0, MH_CLE_ENTETE = 1, MH_CLE_PARAMETRE = 2 } mh_cle_mode;
#define MH_CLE_LONG_MIN 8
#define MH_CLE_LONG_MAX 256

/* Chemin acceptable pour le fichier de secrets : absolu, 512 caractères au plus, ASCII imprimable
 * sans espace, sans « .. ». */
NODISCARD bool mh_meteo_chemin_ok(const char *p);
/* Lit la clé dans un fichier de secrets hors dépôt : fichier ordinaire de 4 096 octets au plus ;
 * `nom` vide = première ligne non vide, sinon la ligne « NOM=VALEUR » (guillemets simples ou
 * doubles retirés). Valeur de 8 à 256 caractères parmi A-Z a-z 0-9 . _ ~ + / = -. 0 et la clé dans
 * `out`, ou -1 (absente, illisible, mal formée). La clé n'est jamais écrite ailleurs que dans `out`. */
NODISCARD int mh_meteo_cle_lire(const char *fichier, const char *nom, char *out, size_t n);
/* Adresse avec la clé en paramètre : « &nom=clé » (ou « ? »), clé encodée. 0, ou -1. */
NODISCARD int mh_meteo_url_avec_cle(const char *url, const char *param, const char *cle, char *out, size_t n);

/* ---- Observations et modules ------------------------------------------------------------------ */

#define MH_METEO_P_MIN 300.0 /* hPa */
#define MH_METEO_P_MAX 1100.0
#define MH_METEO_T_MIN (-90.0) /* °C */
#define MH_METEO_T_MAX 60.0
#define MH_METEO_H_MIN 0.0 /* % */
#define MH_METEO_H_MAX 100.0
#define MH_METEO_SAUT_HPA_H 15.0 /* saut impossible en 1 h : douteux (ordre de grandeur, non vérifié) */

/* Qualité du choix que fait le module quand la réponse couvre plusieurs points (station voisine) :
 * rangée avec la valeur, jamais mêlée à elle. Rien n'est présent pour un module « par point ». */
typedef struct {
	bool present;
	char station[16];   /* identifiant lu dans la réponse, vide si absent */
	double dist_km;     /* distance du centre de la cellule */
	int64_t age_s;      /* âge de l'observation choisie */
	bool a_ecart_alt;
	double ecart_alt_m; /* altitude de la station moins celle de la base, si les deux sont connues */
	char origine[16];   /* origine de l'altitude de référence : « source » ou vide */
} mh_meteo_choix;

typedef struct {
	int64_t t_valid; /* secondes Unix UTC */
	bool a_p, a_t, a_rh, a_h;
	bool p_derivee; /* la pression est calculée par la source (pression au niveau de la mer + altitude du modèle), non mesurée */
	double p_hpa, t_c, rh_pct, h_ref_m;
	mh_meteo_choix choix;
} mh_meteo_obs;

typedef enum {
	MH_METEO_AN_OK = 0,
	MH_METEO_AN_SANS_DONNEE = 1, /* réponse lisible mais sans la moindre grandeur : pas de donnée */
	MH_METEO_AN_REJETEE = -1,    /* illisible, hors bornes, date impossible : rejetée en bloc */
} mh_meteo_an;

/* Dernière exécution du modèle, lue sur le serveur LOCAL (fichier publié par le serveur, jamais recopié). */
typedef struct {
	int64_t init;       /* heure d'initialisation de l'exécution (secondes Unix UTC) */
	int64_t dispo;      /* heure de mise à disposition de l'exécution */
	int64_t intervalle; /* intervalle normal de publication (s) ; 0 : non donné */
} mh_meteo_execution;

typedef struct {
	const char *id;      /* identifiant stable (réglages, table meteo_obs) : [a-z0-9-], 32 au plus */
	const char *nom;     /* nom affiché */
	const char *licence; /* mention à afficher avec chaque valeur */
	const char *kind;    /* « obs », « analyse » ou « prevision » : jamais mélangés */
	const char *aide_adresse; /* TEXTE D'AIDE (jamais utilisé comme valeur) : forme d'adresse attendue */
	size_t max_reponse;  /* octets de réponse acceptés */
	/* Analyse la réponse (UNE observation). `maintenant` : secondes Unix UTC. Motif court dans err,
	 * sans rien recopier de la réponse. */
	mh_meteo_an (*analyser)(const char *corps, size_t n, int64_t maintenant, mh_meteo_obs *obs, char *err,
				size_t el);
	/* FACULTATIF : quand il est présent, le socle l'appelle À LA PLACE de `analyser` et lui donne la
	 * cellule demandée (réponse qui couvre plusieurs points : le module choisit le sien). */
	mh_meteo_an (*analyser_cellule)(const char *corps, size_t n, int64_t maintenant, const mh_meteo_cellule *c,
					mh_meteo_obs *obs, char *err, size_t el);
	/* FACULTATIFS, TEXTES D'AFFICHAGE seulement (jamais utilisés comme valeur ni comme réglage) : limites
	 * publiées par la source, et ce qui a été vérifié par un appel réel (date comprise) ou non. */
	const char *limites_publiees;
	const char *verification;
	/* FACULTATIFS : heure de la dernière exécution du modèle, sur un SERVEUR LOCAL seulement (réglage
	 * « local_run_check », éteint par défaut). `exec_adresse` donne, depuis le gabarit, l'adresse à lire
	 * (même hôte) et le nom du modèle, ou faux et le motif ; `exec_analyser` lit la réponse (motif court
	 * dans err, sans rien recopier). */
	bool (*exec_adresse)(const char *gabarit, char *url, size_t n, char *modele, size_t mn, char *err, size_t el);
	bool (*exec_analyser)(const char *corps, size_t n, int64_t maintenant, mh_meteo_execution *x, char *err, size_t el);
	size_t exec_max_reponse;
} mh_meteo_module;

/* Modules présents dans ce binaire, dans l'ordre de MH_METEO_MODULES. */
const mh_meteo_module *const *mh_meteo_registre(size_t *n);
const mh_meteo_module *mh_meteo_module_trouver(const char *id);
/* Rang du module dans le registre (indice des réglages), -1 si absent. */
int mh_meteo_module_rang(const char *id);

/* Contrôles communs : valeurs dans les bornes plausibles (hors bornes : faux, jamais « corrigé »). */
NODISCARD bool mh_meteo_bornes_ok(const mh_meteo_obs *o, char *err, size_t el);
/* « AAAA-MM-JJTHH:MM[:SS][Z] » (UTC) → secondes Unix ; faux si illisible. */
NODISCARD bool mh_meteo_temps_iso(const char *s, size_t n, int64_t *t);
/* Saut de pression impossible entre deux observations (plus de 15 hPa par heure) : vrai si douteux. */
NODISCARD bool mh_meteo_saut(double p_avant, int64_t t_avant, double p, int64_t t);

/* ---- Réglages -------------------------------------------------------------------------------- */

typedef struct {
	char url[1025];        /* gabarit d'adresse ; vide par défaut, sauf Open-Meteo : le serveur inclus */
	char cle_fichier[513]; /* fichier de secrets hors dépôt ; vide = pas de clé (offre gratuite) */
	char cle_nom[65];      /* variable du fichier ; vide = première ligne */
	mh_cle_mode cle_mode;  /* aucune, en-tête ou paramètre d'adresse : réglage, pas du code */
	char cle_champ[65];    /* nom de l'en-tête ou du paramètre */
	char cle_prefixe[17];  /* avant la clé dans l'en-tête (« Bearer ») ; vide permis */
	uint32_t par_min;      /* requêtes par minute au plus */
	uint32_t quota_jour;   /* requêtes par jour au plus (jour UTC) */
	bool exec_lire;        /* serveur local : lire l'heure de la dernière exécution du modèle ; ÉTEINT par défaut */
	uint32_t exec_age_max_s; /* alerte au-delà (s) ; 0 : automatique, 2 × l'intervalle publié par le modèle */
} mh_meteo_reglage_module;

typedef struct {
	bool actif;
	char module[MH_METEO_ID_MAX + 1]; /* « » = aucun ; un seul (MH_METEO_ACTIFS_MAX) */
	int32_t grille_cd;
	uint32_t refresh_s, age_max_s, conservation_j, delai_s, alerte_pct;
	mh_meteo_reglage_module m[MH_METEO_MODULES_MAX]; /* par rang du registre */
} mh_meteo_reglage;

#define MH_METEO_DEBIT_DEFAUT 1u    /* par minute : le plus bas */
#define MH_METEO_QUOTA_DEFAUT 24u   /* par jour : le plus bas */
#define MH_METEO_PAR_MIN_MAX 600u
#define MH_METEO_QUOTA_MAX 1000000u
#define MH_METEO_EXEC_AGE_MIN 1800u    /* seuil d'alerte réglé : de 30 minutes… */
#define MH_METEO_EXEC_AGE_MAX 1209600u /* … à 14 jours (0 : automatique) */

/* Réglage d'origine : éteint, aucun module choisi, adresse du serveur inclus déjà remplie. */
void mh_meteo_reglage_defaut(mh_meteo_reglage *g);
/* Module Open-Meteo sans adresse, ou avec celle du guide d'avant : adresse du serveur inclus. */
void mh_meteo_reglage_completer(mh_meteo_reglage *g);
/* La source choisie est-elle le serveur inclus ? Vrai seulement pour le module Open-Meteo et
 * l'adresse d'origine, à l'identique (MH_METEO_LOCAL_URL). Ni autre paramètre, ni localhost, ni adresse privée,
 * ni service en ligne. C'est la SEULE condition qui dispense de l'accord des propriétaires. */
NODISCARD bool mh_meteo_source_locale(const mh_meteo_reglage *g);
/* Même question pour un module donné, choisi ou non : ce que l'allumer interrogerait. */
NODISCARD bool mh_meteo_module_local(const mh_meteo_reglage *g, int rang);
/* Limites réellement appliquées à un module : celles du réglage, ou celles du serveur inclus. */
uint32_t mh_meteo_delai(const mh_meteo_reglage *g, int rang);
uint32_t mh_meteo_par_min(const mh_meteo_reglage *g, int rang);
uint32_t mh_meteo_quota_jour(const mh_meteo_reglage *g, int rang);
void mh_meteo_reglage_module_defaut(mh_meteo_reglage_module *m);
/* Valide les réglages d'un module (adresse, fichier, champ, bornes) : vrai, ou faux et le motif. */
NODISCARD bool mh_meteo_reglage_module_ok(const mh_meteo_reglage_module *m, char *err, size_t el);
/* Valide les réglages généraux (bornes) ; le module actif doit être au registre. */
NODISCARD bool mh_meteo_reglage_ok(const mh_meteo_reglage *g, char *err, size_t el);
/* Forme gardée en base : lecture STRICTE (un champ de trop ou de travers rend tout illisible → faux,
 * et l'appelant garde TOUT éteint). Les modules inconnus de ce binaire sont ignorés. `j` peut être nul
 * (réglage absent : défaut). Un réglage gardé éteint RESTE éteint, avec ou sans adresse : seule l'adresse
 * manquante d'Open-Meteo est complétée par celle du serveur inclus. */
NODISCARD bool mh_meteo_reglage_de_json(const json_t *j, mh_meteo_reglage *g);
/* Forme gardée en base ; `ancien` (nullable) donne les modules inconnus de ce binaire, repris tels
 * quels. Ne contient JAMAIS de clé : seulement le chemin du fichier de secrets. */
NODISCARD json_t *mh_meteo_reglage_vers_json(const mh_meteo_reglage *g, const json_t *ancien);

/* ---- Limites, compteur du jour, arrêts ----------------------------------------------------------- */

typedef struct {
	int64_t jour;            /* jour UTC du compteur (secondes / 86 400) */
	uint32_t appels_jour;    /* requêtes ENVOYÉES aujourd'hui (le compteur est le nôtre) */
	uint32_t refus_jour;     /* refus reçus aujourd'hui (401, 403, 429) */
	int64_t dernier_appel;   /* 0 : jamais */
	int64_t attente_jusqu;   /* pas d'appel avant cet instant (attente croissante, Retry-After) */
	int64_t attente_s;       /* dernière attente d'échec (doublée : 60 s à 3 600 s) */
	/* Pause DEMANDÉE PAR LA SOURCE (réponse 429) : pas d'appel à cet hôte avant cet instant. Elle survit à
	 * l'extinction, au changement de réglage et à « Reprendre » ; elle ne vaut que pour l'hôte qui l'a
	 * demandée (un autre hôte n'est pas retenu ; revenir au premier la retrouve). Jamais plus de 24 h
	 * devant l'heure courante (mh_meteo_limite_borner). Une seule place : si un autre hôte demande une pause
	 * pendant la première, la plus longue des deux est gardée, pour tout hôte. 0 : aucune. */
	int64_t limite_jusqu;
	char limite_hote[MH_METEO_HOTE_MAX + 1]; /* « hôte:port » (mh_meteo_url_hote) ; vide : tout hôte */
	uint32_t echecs;         /* échecs consécutifs */
	bool suspendue;          /* premier refus (401, 403) : arrêt jusqu'à une action de l'administrateur */
	int64_t derniere_ok;     /* dernière réponse lue avec une valeur ; 0 : jamais */
	int64_t derniere_reponse;
	int32_t dernier_statut;  /* dernier code HTTP reçu (0 : aucun) */
	uint32_t rejets;         /* réponses rejetées (illisibles, hors bornes), cumul */
	uint32_t sans_donnee;    /* réponses lisibles sans valeur, cumul */
	uint32_t rejets_source;  /* réponses 400 (réglage, modèle, variable ou position refusés par la source), cumul */
	char motif[96];          /* dernier motif d'échec, sans rien de la réponse ni de l'adresse */
	/* Dernière indication de quota donnée PAR LA SOURCE (en-têtes X-RateLimit-*), si elle en donne ; la
	 * source qui n'en donne pas laisse tout à zéro : le compteur du jour reste le nôtre. */
	int64_t rl_vu;           /* instant de cette indication ; 0 : jamais vue */
	int64_t rl_limite;       /* requêtes permises par fenêtre, 0 : inconnu */
	int64_t rl_restant;      /* requêtes restantes dans la fenêtre, -1 : inconnu */
	int64_t rl_reset;        /* fin de la fenêtre (secondes Unix), 0 : inconnue */
	/* Dernière exécution du modèle (réglage « local_run_check ») ; tout à zéro tant que rien n'est lu. */
	int64_t exec_lu;         /* dernière tentative de lecture ; 0 : jamais */
	int64_t exec_vu;         /* dernière lecture correcte ; 0 : jamais */
	int32_t exec_statut;     /* dernière tentative : 200 lue, 0 injoignable, -1 illisible, sinon code HTTP */
	mh_meteo_execution exec; /* dernière exécution lue correctement */
} mh_meteo_etat;

typedef struct {
	uint32_t par_min, quota_jour, alerte_pct;
	const char *hote; /* hôte de l'adresse réglée (mh_meteo_url_hote) ; nul : toute pause s'applique */
} mh_meteo_limites;

typedef enum {
	MH_METEO_PEUT = 0,
	MH_METEO_ATTENTE_DEBIT,
	MH_METEO_ATTENTE_ECHEC,
	MH_METEO_QUOTA,    /* compteur du jour à la limite réglée : arrêt jusqu'à 00:00 UTC */
	MH_METEO_SUSPENDUE, /* premier refus : arrêt jusqu'à une action de l'administrateur */
	MH_METEO_LIMITE     /* pause demandée par la source (429) : arrêt jusqu'à l'instant qu'elle a donné */
} mh_meteo_decision;

typedef enum {
	MH_METEO_ISSUE_OK,
	MH_METEO_ISSUE_SANS_DONNEE,
	MH_METEO_ISSUE_REJETEE,
	MH_METEO_ISSUE_HTTP, /* réponse HTTP autre que 200 */
	MH_METEO_ISSUE_RESEAU /* injoignable, délai, réponse trop grosse */
} mh_meteo_issue;

/* Un appel est-il permis à l'instant `now` ? Sinon, dans combien de secondes au plus tôt (0 : pas
 * d'échéance, arrêt jusqu'à l'administrateur). */
mh_meteo_decision mh_meteo_peut_appeler(mh_meteo_etat *e, const mh_meteo_limites *l, int64_t now, int64_t *dans_s);
/* Lecture de l'exécution du modèle à faire maintenant ? (jamais lue, ou plus vieille que `relire_s`,
 * ou horloge reculée) */
NODISCARD bool mh_meteo_exec_due(const mh_meteo_etat *e, int64_t now, uint32_t relire_s);
/* Résultat d'une lecture : `statut` 200 avec `x` lue, 0 injoignable, -1 illisible, sinon code HTTP. Aucune
 * attente de panne : la lecture de l'exécution ne retarde jamais les valeurs. */
void mh_meteo_note_exec(mh_meteo_etat *e, int64_t now, int statut, const mh_meteo_execution *x);
/* Seuil d'alerte (s) : le réglage, sinon 2 × l'intervalle publié ; 0 : inconnu (pas d'alerte d'âge). */
NODISCARD int64_t mh_meteo_exec_seuil(const mh_meteo_reglage_module *m, const mh_meteo_etat *e);
/* Alerte : exécution plus vieille que le seuil (comptée depuis sa mise à disposition), ou dernière lecture
 * en échec, ou jamais lue alors que la lecture a été tentée. */
NODISCARD bool mh_meteo_exec_alerte(const mh_meteo_reglage_module *m, const mh_meteo_etat *e, int64_t now);
/* À appeler AVANT d'envoyer la requête : le compteur ne sous-compte jamais. */
void mh_meteo_note_appel(mh_meteo_etat *e, int64_t now);
/* Issue de la requête. `statut` : code HTTP (ISSUE_HTTP), `retry_after` : secondes ou -1 (au-delà de
 * 86 400 : compté comme 86 400). Un 429 pose la pause demandée par la source (`limite_jusqu`). */
void mh_meteo_note_issue(mh_meteo_etat *e, int64_t now, mh_meteo_issue i, int statut, int retry_after);
/* Même chose, avec l'hôte interrogé (nul ou vide : inconnu) : la pause d'un 429 lui est rattachée. Pour le
 * serveur inclus, l'attente après une panne est plafonnée à dix minutes, et une réponse sans valeur est une
 * panne (le modèle couvre le monde entier : il n'a pas pu lire ses données). */
void mh_meteo_note_issue_h(mh_meteo_etat *e, int64_t now, mh_meteo_issue i, int statut, int retry_after,
			   const char *hote);
/* La pause demandée par la source vaut-elle à l'instant `now` pour cet hôte (nul : tout hôte) ? */
NODISCARD bool mh_meteo_limite_active(const mh_meteo_etat *e, const char *hote, int64_t now);
/* Range la pause demandée par la source : finie, elle est retirée (l'état reprend sa forme sans pause) ;
 * à plus de 24 h de `now` (horloge en avance au moment du 429, état abîmé), elle est ramenée à `now` + 24 h,
 * et l'attente de panne (`attente_jusqu`) de même. Vrai si l'état a changé : à ranger alors, sinon la borne repartirait de zéro à chaque lecture. Appelée
 * aussi par mh_meteo_peut_appeler. */
bool mh_meteo_limite_borner(mh_meteo_etat *e, int64_t now);
/* Extinction, changement de module ou de grille : ne garde que le compteur du jour (jour, appels, refus),
 * la pause demandée par la source et la suspension ; tout le reste revient à zéro. */
void mh_meteo_etat_garder_compteurs(mh_meteo_etat *e);
/* « Reprendre », ou changement d'un réglage du module : lève la suspension (401, 403) et l'attente de
 * panne. Ne touche JAMAIS au compteur du jour ni à la pause demandée par la source. */
void mh_meteo_etat_reprendre(mh_meteo_etat *e);
/* Prend en compte les en-têtes de quota de la source (à appeler APRÈS mh_meteo_note_issue), s'il y en a :
 *  - un appel qui « coûte » plus de 1 (Open-Meteo : plus de 10 variables ou 2 semaines) ajoute la différence au
 *    compteur du jour : le compteur ne sous-compte pas ;
 *  - limite, restant et fin de fenêtre sont gardés pour l'affichage ;
 *  - plus rien de restant avant la fin de la fenêtre : pause jusqu'à cette fin (une heure au plus). Cette
 *    pause-là est une attente ordinaire (`attente_jusqu`), pas la pause d'un 429. */
void mh_meteo_note_quota(mh_meteo_etat *e, int64_t now, const mh_meteo_quota *q);
/* Alerte lisible « quota presque atteint » : compteur du jour au seuil réglé (sans rien couper). */
NODISCARD bool mh_meteo_alerte_quota(const mh_meteo_etat *e, const mh_meteo_limites *l);
/* Secondes jusqu'à la prochaine remise à zéro (00:00 UTC). */
int64_t mh_meteo_remise_a_zero_s(int64_t now);

/* Forme gardée en base (un réglage par module) et lecture stricte (faux : tout remis à zéro). */
NODISCARD json_t *mh_meteo_etat_vers_json(const mh_meteo_etat *e);
NODISCARD bool mh_meteo_etat_de_json(const json_t *j, mh_meteo_etat *e);
/* État ILLISIBLE par la lecture stricte (abîmé, ou écrit par une autre version) : ce qui peut encore être
 * sauvé avant une reprise. Rend le compteur du jour (jour, appels, refus) et la pause demandée par la source
 * quand ces champs-là sont lisibles ; tout le reste à zéro. Faux (tout à zéro) si le compteur du jour lui-même
 * est illisible. */
NODISCARD bool mh_meteo_etat_sauver_compteurs(const json_t *j, mh_meteo_etat *e);

#endif
