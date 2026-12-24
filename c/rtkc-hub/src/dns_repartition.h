/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * DNS dynamique : répartition de charge qui sert aussi de secours (phase 1 de
 * docs/conception/dns-repartition-secours.md), PROPRE AU HUB C. Partie PURE : aucune entrée-sortie,
 * aucune horloge (l'heure est donnée), aucune mémoire allouée par le calcul.
 *
 *   - réglages (tout est paramétrable, bornes à la saisie, TOUT ÉTEINT par défaut : fonction éteinte,
 *     mode « à blanc ») : lecture stricte du JSON gardé en base, écriture, retour au défaut par champ ;
 *   - état gardé entre deux cycles (hystérésis par serveur, dernière liste publiée, dernier
 *     changement) ;
 *   - calcul de la liste voulue à partir de l'état des serveurs (ok / dégradé / en panne) : serveurs
 *     sains minimum, « tous en panne » = garder le dernier état (ou tous), un changement au plus par
 *     intervalle, rôle « secours seulement ».
 *
 * Propriétés (essayées par tests/test_dns_repartition.c, fuzz/fuzz_dns_repartition.c) : une écriture
 * n'est jamais décidée sur une liste vide ; un serveur ne change d'état retenu qu'après N cycles
 * concordants ; deux écritures sont toujours espacées d'au moins l'intervalle ; un serveur de poids 0
 * ou « secours seulement » n'entre que si les autres ne suffisent pas.
 *
 * Deux façons de répartir, au choix de l'administrateur par groupe (« mode_repartition ») :
 *   - liste simple (défaut) : un enregistrement DNS simple (A, AAAA) n'a pas de poids. Le poids décide de
 *     l'entrée dans la liste ; il ne règle pas la part de trafic ;
 *   - partage pondéré : la liste voulue porte en plus une part en pourcents par serveur (entiers, somme
 *     exactement 100, au moins 1 % pour chaque serveur retenu). Les serveurs hors service n'y figurent pas
 *     (part 0). Même hystérésis, même minimum de serveurs sains, même « jamais de liste vide ».
 */
#ifndef MH_DNS_REPARTITION_H
#define MH_DNS_REPARTITION_H

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>

#include "compat.h"

#define MH_DNSR_SERVEURS_MAX 16
#define MH_DNSR_GROUPES_MAX 8
#define MH_DNSR_ID_MAX 32
#define MH_DNSR_ADRESSE_MAX 46
#define MH_DNSR_SONDE_MAX 64
#define MH_DNSR_ACCES_MAX 40
#define MH_DNSR_NOM_DNS_MAX 253

/* Bornes et défauts des réglages (une seule source de vérité : l'API les rend aussi). */
#define MH_DNSR_POIDS_MAX 1000u
#define MH_DNSR_POIDS_DEFAUT 100u
#define MH_DNSR_DEGRADE_PCT_DEFAUT 25u
#define MH_DNSR_SAINS_MIN_DEFAUT 1u
#define MH_DNSR_CYCLES_MIN 1u
#define MH_DNSR_CYCLES_MAX 20u
#define MH_DNSR_CYCLES_RETRAIT_DEFAUT 3u /* raise_after du rover de contrôle */
#define MH_DNSR_CYCLES_RETOUR_DEFAUT 2u  /* resolve_after du rover de contrôle */
#define MH_DNSR_INTERVALLE_MIN 30u
#define MH_DNSR_INTERVALLE_MAX 86400u
#define MH_DNSR_INTERVALLE_DEFAUT 120u
#define MH_DNSR_TTL_MIN 30u
#define MH_DNSR_TTL_MAX 86400u
#define MH_DNSR_TTL_DEFAUT 60u
#define MH_DNSR_ECHEANCE_MIN 5u      /* échéance totale des appels au fournisseur, par groupe et par cycle */
#define MH_DNSR_ECHEANCE_MAX 600u
#define MH_DNSR_ECHEANCE_DEFAUT 60u
#define MH_DNSR_JOURNAL_JOURS_MIN 1u
#define MH_DNSR_JOURNAL_JOURS_MAX 182u
#define MH_DNSR_JOURNAL_JOURS_DEFAUT 90u /* comme l'historique des envois d'alertes */

typedef enum { MH_DNSR_OK, MH_DNSR_DEGRADE, MH_DNSR_PANNE, MH_DNSR_SANS_MESURE } mh_dnsr_sante;
typedef enum { MH_DNSR_PRINCIPAL, MH_DNSR_SECONDAIRE, MH_DNSR_SECOURS } mh_dnsr_role;
typedef enum { MH_DNSR_GARDER, MH_DNSR_TOUS } mh_dnsr_si_tous;
typedef enum { MH_DNSR_BLANC, MH_DNSR_ACTIF } mh_dnsr_mode;
/* Façon de répartir (réglage de chaque groupe, au choix de l'administrateur) :
 *   LISTE_SIMPLE : enregistrements A/AAAA ordinaires ; le hub garde les serveurs sains et retire les autres
 *                  (le poids décide de l'entrée dans la liste, pas de la part de trafic) ;
 *   PONDERE      : chaque serveur retenu reçoit une part précise du trafic (pourcentages entiers, somme 100),
 *                  tirée des poids ; demande un fournisseur qui sait pondérer (Cloudflare : équilibreur de charge). */
typedef enum { MH_DNSR_LISTE_SIMPLE, MH_DNSR_PONDERE } mh_dnsr_repart;

typedef struct {
	char nom[MH_DNSR_ID_MAX + 1];
	char adresse[MH_DNSR_ADRESSE_MAX]; /* littérale, forme canonique (inet_ntop) */
	char sonde[MH_DNSR_SONDE_MAX + 1]; /* nom du rover de contrôle (service_probes.name) */
	uint32_t poids;                    /* 0 = ne reçoit que si les autres sont en panne */
	mh_dnsr_role role;
} mh_dnsr_serveur;

typedef struct {
	char id[MH_DNSR_ID_MAX + 1];
	char acces[MH_DNSR_ACCES_MAX + 1];       /* identifiant de l'accès du coffre (« dns_… ») ; vide = aucun */
	char nom_dns[MH_DNSR_NOM_DNS_MAX + 1];   /* l'enregistrement géré (nom complet) ; vide = aucun */
	size_t n;
	mh_dnsr_serveur s[MH_DNSR_SERVEURS_MAX];
	uint32_t degrade_pct;     /* part du poids gardée par un serveur dégradé, 0 à 100 */
	uint32_t sains_min;       /* serveurs sains minimum dans la réponse */
	mh_dnsr_si_tous si_tous;  /* si tous sont en panne */
	uint32_t cycles_retrait;  /* cycles concordants avant de dégrader ou retirer */
	uint32_t cycles_retour;   /* cycles concordants avant de reprendre ou rétablir */
	uint32_t intervalle_s;    /* intervalle minimal entre deux changements */
	uint32_t ttl_s;           /* TTL posé pendant que la fonction est allumée */
	uint32_t echeance_s;      /* échéance totale des appels au fournisseur pour ce groupe, par cycle ou retour arrière */
	bool secours_seul;        /* un serveur « secours » n'entre que si les autres ne suffisent pas */
	mh_dnsr_repart repartition; /* « mode_repartition » : liste simple (défaut) ou partage pondéré */
	bool alertes;             /* retrait, retour, blocage : événement d'alerte au journal */
} mh_dnsr_groupe;

typedef struct {
	bool allume;
	mh_dnsr_mode mode;
	uint32_t journal_jours;
	size_t ng;
	mh_dnsr_groupe g[MH_DNSR_GROUPES_MAX];
} mh_dnsr_reglage;

/* Défauts : éteint, à blanc, aucun groupe. */
void mh_dnsr_reglage_defaut(mh_dnsr_reglage *r);
/* Défauts d'un groupe (id, serveurs, accès et nom vides). */
void mh_dnsr_groupe_defaut(mh_dnsr_groupe *g);
/* Lecture stricte (champ inconnu, type faux, hors bornes, doublon, adresse illisible : refus). Les
 * champs absents prennent leur défaut. true, ou false et le motif dans err. */
NODISCARD bool mh_dnsr_reglage_de_json(const json_t *j, mh_dnsr_reglage *r, char *err, size_t el);
/* Écriture : l'inverse de la lecture (à libérer). */
json_t *mh_dnsr_reglage_vers_json(const mh_dnsr_reglage *r);
/* Contrôle croisé d'un réglage complet (appelé par la lecture). */
NODISCARD bool mh_dnsr_reglage_ok(const mh_dnsr_reglage *r, char *err, size_t el);
/* « Revenir au défaut » : `groupe` = nullptr pour un champ général (allume, mode, journal_jours), sinon
 * l'identifiant du groupe et un champ du groupe (degrade_pct, sains_min, si_tous, cycles_retrait,
 * cycles_retour, intervalle_s, ttl_s, echeance_s, secours_seul, mode_repartition, alertes). false si le champ est
 * inconnu. */
NODISCARD bool mh_dnsr_defaut_champ(mh_dnsr_reglage *r, const char *groupe, const char *champ);
/* Texte d'un identifiant, d'une adresse, d'un nom : contrôles et forme canonique. */
NODISCARD bool mh_dnsr_id_ok(const char *s);
NODISCARD bool mh_dnsr_adresse_canon(const char *in, char out[MH_DNSR_ADRESSE_MAX]);
NODISCARD bool mh_dnsr_nom_dns_ok(const char *s);
/* Le nom est la zone ou en dépend (….zone) ; zone déjà contrôlée par mh_dns_valid_zone. */
NODISCARD bool mh_dnsr_nom_dans_zone(const char *nom, const char *zone);

/* ------------------------------------------------------------------ état gardé et calcul */

typedef struct {
	bool connu;          /* au moins une mesure reçue */
	mh_dnsr_sante retenu; /* état confirmé par l'hystérésis (OK, DEGRADE ou PANNE) */
	uint32_t pire, mieux; /* cycles concordants vers pire / vers mieux */
	bool publie;         /* dans la dernière liste publiée */
	uint8_t pct;         /* sa part publiée en mode pondéré (0 sinon) */
} mh_dnsr_srv_etat;

typedef struct {
	mh_dnsr_srv_etat s[MH_DNSR_SERVEURS_MAX]; /* même ordre que les serveurs du groupe */
	bool a_publie;               /* une liste a été publiée (ou « à blanc » simulée) */
	int64_t dernier_changement;  /* secondes Unix du dernier changement ou essai ; 0 = jamais */
	bool suspendu;               /* retour arrière fait : plus d'écriture sans « reprendre » */
	bool pondere_publie;         /* la dernière publication était un partage pondéré (à défaire en revenant en liste simple) */
	bool pondere_touche;         /* une écriture pondérée (réserve, équilibreur) a été tentée chez le fournisseur et pas encore
	                              * défaite : même interrompue, elle a pu laisser une réserve ou un équilibreur du hub. Le
	                              * retour arrière et le retour à la liste simple les cherchent et les suppriment tant qu'il est
	                              * levé (absent d'un état ancien : vaut pondere_publie). */
	bool rafraichir_du;          /* OVH : des opérations ont été envoyées sans que le rafraîchissement de la zone ait réussi ;
	                              * il est refait (même sur un plan vide) jusqu'à ce qu'il réussisse */
	bool a_relire;               /* une écriture a raté ou a pu être coupée : ce qui est publié n'est pas sûr. « Rien à
	                              * changer » est interdit tant que le fournisseur n'a pas été relu (absent d'un état
	                              * ancien : faux) */
	bool autres[2];              /* lu chez le fournisseur : une adresse IPv4 [0] ou IPv6 [1] qui n'est celle d'aucun serveur
	                              * du groupe (mh_dnsr_constater ; jamais gardé en base) */
} mh_dnsr_etat;

void mh_dnsr_etat_init(mh_dnsr_etat *e);

typedef struct {
	uint8_t idx[MH_DNSR_SERVEURS_MAX];     /* indices de serveurs, dans l'ordre du groupe */
	uint32_t poids[MH_DNSR_SERVEURS_MAX];  /* poids effectif (≥ 1) */
	uint8_t pct[MH_DNSR_SERVEURS_MAX];     /* part en pourcents (mode pondéré seulement : somme 100, chacune ≥ 1) */
	size_t n;
} mh_dnsr_liste;

/* Répartit 100 % selon `poids` (n ≥ 1, chaque poids ≥ 1) : plus fort reste, puis chaque part ≥ 1 (prise sur
 * la plus grande). Somme exactement 100 ; false si n est 0 ou plus de 100. */
NODISCARD bool mh_dnsr_parts(const uint32_t *poids, size_t n, uint8_t *pct);

typedef enum {
	MH_DNSR_RIEN,      /* la liste voulue est déjà celle qui est publiée */
	MH_DNSR_ECRIRE,    /* publier `voulue` (jamais vide) */
	MH_DNSR_ATTENTE,   /* changement voulu mais intervalle minimal pas écoulé */
	MH_DNSR_GARDE,     /* tous en panne, on garde le dernier état connu : alerte */
	MH_DNSR_SUSPENDU,  /* retour arrière fait : rien ne s'écrit */
	MH_DNSR_SANS_DONNEE /* aucune mesure, ou rien à garder : rien ne s'écrit */
} mh_dnsr_decision;

typedef struct {
	mh_dnsr_decision d;
	mh_dnsr_liste voulue;     /* liste calculée (vide pour GARDE, SANS_DONNEE) */
	bool tous_en_panne;
	bool minimum_applique;    /* des serveurs en panne sont gardés pour tenir le minimum */
	bool famille_gardee;      /* des serveurs sont gardés, ou un sain de réserve ajouté : sinon plus aucune adresse IPv4
	                           * (ou IPv6) en service */
	bool autres_gardees[2];   /* IPv4 [0], IPv6 [1] : le groupe a des serveurs de cette famille, aucun en service ; ne pas retirer
	                           * les adresses publiées qui ne sont celles d'aucun serveur */
	uint32_t sans_mesure_gardes; /* serveurs publiés gardés faute de mesure valable à ce cycle */
	int64_t reste_s;          /* ATTENTE : secondes avant le prochain changement permis */
	uint32_t retires, revenus; /* serveurs sortis / rentrés de la liste publiée par ce calcul */
} mh_dnsr_resultat;

/* Un cycle : `obs` donne la mesure de chaque serveur du groupe (SANS_MESURE : pas d'observation).
 * Met à jour l'hystérésis dans `e`, calcule la liste voulue et décide. Ne change NI la liste publiée
 * NI le dernier changement : l'appelant le fait par mh_dnsr_valider (écriture faite ou simulée) ou
 * mh_dnsr_echec (écriture ratée). 0, ou -1 (arguments faux). */
NODISCARD int mh_dnsr_pas(const mh_dnsr_groupe *g, const mh_dnsr_sante *obs, int64_t now, mh_dnsr_etat *e,
			  mh_dnsr_resultat *r);
/* Le même calcul sans nouvelle observation (`e` inchangé) : refait après la lecture du fournisseur, quand la liste
 * vraiment publiée est connue. */
NODISCARD int mh_dnsr_calculer(const mh_dnsr_groupe *g, const mh_dnsr_sante *obs, int64_t now, const mh_dnsr_etat *e,
			       mh_dnsr_resultat *r);
/* Note ce qui est lu chez le fournisseur : `adresse` = nullptr efface la liste publiée, puis un appel par adresse lue. */
void mh_dnsr_constater(const mh_dnsr_groupe *g, mh_dnsr_etat *e, const char *adresse);
/* La liste est publiée à `now` (ou le serait, en mode à blanc). */
void mh_dnsr_valider(const mh_dnsr_groupe *g, mh_dnsr_etat *e, const mh_dnsr_liste *l, int64_t now);
/* L'écriture a raté à `now` : même attente avant un nouvel essai ; le fournisseur sera relu (a_relire). */
void mh_dnsr_echec(mh_dnsr_etat *e, int64_t now);
/* Retour arrière : plus d'écriture avant « reprendre ». */
void mh_dnsr_suspendre(mh_dnsr_etat *e, bool oui);

/* Un serveur en panne est-il encore dans le DNS, d'après ce que le hub en sait ? (texte des alertes, état rendu à la page) */
typedef enum {
	MH_DNSR_ABSENT,             /* pas dans la réponse publiée */
	MH_DNSR_INCONNU,            /* le hub n'a rien lu ni écrit, ou n'est plus sûr */
	MH_DNSR_PRESENT_A_RETIRER,  /* présent : il faut lancer le cycle */
	MH_DNSR_PRESENT_GARDE,      /* présent, et un cycle le garderait (minimum, famille d'adresses, aucun sain) */
	MH_DNSR_PRESENT_SUSPENDU    /* présent, groupe suspendu par un retour arrière */
} mh_dnsr_presence;
const char *mh_dnsr_presence_nom(mh_dnsr_presence p);
mh_dnsr_presence mh_dnsr_presence_panne(const mh_dnsr_groupe *g, const mh_dnsr_sante *obs, const mh_dnsr_etat *e, size_t i);

/* Poids effectif d'un serveur dans un état retenu (0 si hors liste). */
uint32_t mh_dnsr_poids_effectif(const mh_dnsr_groupe *g, size_t i, mh_dnsr_sante s);

/* État gardé en base (texte JSON) : lecture stricte, écriture. Les serveurs sont rangés par nom, donc
 * un réglage modifié garde l'état de ceux qui restent. */
NODISCARD bool mh_dnsr_etat_de_json(const json_t *j, const mh_dnsr_groupe *g, mh_dnsr_etat *e);
json_t *mh_dnsr_etat_vers_json(const mh_dnsr_groupe *g, const mh_dnsr_etat *e);

const char *mh_dnsr_sante_nom(mh_dnsr_sante s);
const char *mh_dnsr_decision_nom(mh_dnsr_decision d);
const char *mh_dnsr_repart_nom(mh_dnsr_repart m);

#endif
