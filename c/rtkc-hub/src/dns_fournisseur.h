/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * DNS dynamique, couche fournisseur (phase 2 de docs/conception/dns-repartition-secours.md), PROPRE
 * AU HUB C : lire les enregistrements A et AAAA d'un nom chez Cloudflare ou OVH, calculer la
 * DIFFÉRENCE avec la liste voulue (créer avant de supprimer, jamais de liste vide), l'appliquer
 * enregistrement par enregistrement, et rétablir l'état d'origine sauvegardé.
 *
 * NON VÉRIFIÉ CONTRE LE VRAI FOURNISSEUR : la forme des requêtes et des réponses vient de la
 * connaissance de l'API Cloudflare v4 (zones, dns_records) et OVH 1.0 (domain/zone/record), sans
 * jamais avoir parlé à l'un ou l'autre. Tout est essayé contre un FAUX fournisseur sur 127.0.0.1
 * (tools/essai_dns_repartition.py). Les accès sont ceux du coffre (dns.h) ; le jeton n'est écrit ni
 * dans un journal ni dans une réponse ; aucun texte du fournisseur n'est rendu (codes fixes).
 *
 * Mêmes règles réseau que dns.c : adresses de base fixes en service (HTTPS, certificat vérifié),
 * aucune redirection suivie, 7 s par requête, réponse de 64 Kio au plus. En plus : une échéance totale
 * (mh_dnsf_acces.echeance_ms) bornant toutes les requêtes d'un groupe, et la résolution du nom du
 * fournisseur faite par la boucle d'événements (evdns, jamais getaddrinfo bloquant) : elle aussi tombe
 * sous le délai de la requête et sous l'échéance.
 */
#ifndef MH_DNS_FOURNISSEUR_H
#define MH_DNS_FOURNISSEUR_H

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>

#include "compat.h"
#include "dns_repartition.h"

/* Au plus 32 enregistrements A/AAAA sous le nom géré. Cloudflare : la liste demandée porte tous les types sous le nom
 * (CNAME compris, pour le refus) ; seuls A et AAAA comptent dans le plafond, la page entière est bornée à 100 (une
 * seconde page : « too_many_records »). OVH : l'API filtre par type (fieldType=A, puis AAAA) : 32 au plus par type,
 * 32 au plus en tout. */
#define MH_DNSF_ENR_MAX 32
/* Marque posée dans la « description » de la réserve (pool) créée par le hub : une réserve de même nom sans cette
 * marque n'est pas la nôtre et n'est jamais reprise (« foreign_pool »). */
#define MH_DNSF_MARQUE_POOL "cree par rtkc-hub (DNS dynamique)"
#define MH_DNSF_OPS_MAX 64

typedef struct {
	char id[64];                       /* identifiant chez le fournisseur */
	char type[8];                      /* « A » ou « AAAA » */
	char contenu[MH_DNSR_ADRESSE_MAX]; /* adresse, forme canonique */
	uint32_t ttl;                      /* secondes ; 1 = « automatique » chez Cloudflare */
} mh_dnsf_enr;

typedef struct {
	mh_dnsf_enr v[MH_DNSF_ENR_MAX];
	size_t n;
} mh_dnsf_liste;

/* Ce que l'on veut publier : adresse et TTL. */
typedef struct {
	char contenu[MH_DNSR_ADRESSE_MAX];
	uint32_t ttl;
} mh_dnsf_voulu;

/* Partage pondéré (Cloudflare : une réserve d'origines pondérées, « pool », et un équilibreur de charge
 * posé sur le nom, « load balancer »). Une origine = un serveur et sa part en pourcents. */
typedef struct {
	char nom[MH_DNSR_ID_MAX + 1];
	char contenu[MH_DNSR_ADRESSE_MAX];
	uint32_t pct; /* 1 à 100 ; somme 100 */
} mh_dnsf_origine;

/* Ce qui existe chez le fournisseur pour ce nom (équilibreur et réserve du hub). */
typedef struct {
	bool pool;
	char pool_id[64];
	mh_dnsf_origine orig[MH_DNSR_SERVEURS_MAX];
	size_t no;
	bool lb;
	char lb_id[64];
	uint32_t lb_ttl;
} mh_dnsf_pondere_etat;

typedef enum {
	MH_DNSF_CREER,
	MH_DNSF_TTL,
	MH_DNSF_SUPPRIMER,
	/* partage pondéré seulement (Cloudflare) */
	MH_DNSF_POOL_CREER,
	MH_DNSF_POOL_MAJ,
	MH_DNSF_POOL_SUPPRIMER,
	MH_DNSF_LB_CREER,
	MH_DNSF_LB_TTL,
	MH_DNSF_LB_SUPPRIMER
} mh_dnsf_op_type;
typedef struct {
	mh_dnsf_op_type t;
	/* CREER : type, contenu, ttl ; TTL : id et nouveau ttl ; SUPPRIMER : id ; POOL_MAJ, POOL_SUPPRIMER,
	 * LB_TTL (ttl), LB_SUPPRIMER : id ; LB_CREER : id = réserve existante (vide : celle qui vient d'être créée), ttl */
	mh_dnsf_enr enr;
} mh_dnsf_op;
typedef struct {
	mh_dnsf_op v[MH_DNSF_OPS_MAX];
	size_t n;
	mh_dnsf_origine orig[MH_DNSR_SERVEURS_MAX]; /* origines voulues (POOL_CREER, POOL_MAJ) */
	size_t no;
	bool rafraichir; /* OVH : rafraîchir la zone même si le plan est vide (un rafraîchissement précédent a échoué) */
} mh_dnsf_plan;

typedef struct {
	const char *fournisseur; /* « cloudflare » ou « ovh » */
	const char *zone;
	const char *base;        /* adresse de base : NULL = celle du fournisseur ; essais : faux serveur local */
	const json_t *cred;      /* identifiants du coffre, ouverts */
	int64_t echeance_ms;     /* échéance TOTALE (horloge monotone, mh_dnsf_horloge_ms) ; 0 = aucune. Vérifiée avant
	                          * chaque requête et pendant chacune (résolution du nom comprise) : « deadline_exceeded » */
	const char *resolveur;   /* serveur DNS « ip:port » (essais seulement) ; NULL = ceux du système (resolv.conf) */
} mh_dnsf_acces;

/* Horloge monotone en millisecondes (échéances). */
int64_t mh_dnsf_horloge_ms(void);

/* ------------------------------------------------------------------ parties pures (essais, fuzz) */

/* Sous-domaine du nom dans la zone (« ntrip » pour ntrip.exemple.org ; vide pour la zone elle-même). */
NODISCARD bool mh_dnsf_sous_domaine(const char *nom, const char *zone, char *out, size_t cap);
/* Réponse « liste » de Cloudflare (result[], result_info) pour `nom` : nullptr, ou le code d'échec
 * (« invalid_response », « proxied_record », « cname_present », « too_many_records »). Les
 * enregistrements autres que A et AAAA sont ignorés. */
const char *mh_dnsf_cloudflare_liste(const json_t *rep, const char *nom, mh_dnsf_liste *out);
/* Un enregistrement OVH (domain/zone/record/{id}) : nullptr ou « invalid_response ». `sous` : le
 * sous-domaine demandé ; `type` : A ou AAAA attendu. */
const char *mh_dnsf_ovh_enr(const json_t *rep, const char *sous, const char *type, mh_dnsf_enr *out);
/* Liste d'identifiants OVH ([123, 456]) : nullptr ou code ; au plus MH_DNSF_ENR_MAX. */
const char *mh_dnsf_ovh_ids(const json_t *rep, int64_t *ids, size_t *n);
/* Différence : créer d'abord, changer le TTL, supprimer en dernier. `vide_ok` faux : une liste
 * voulue vide est refusée (« empty_list »). nullptr, ou « plan_too_large », « empty_list »,
 * « invalid_address ». */
const char *mh_dnsf_plan_calculer(const mh_dnsf_liste *courant, const mh_dnsf_voulu *voulu, size_t nv, bool vide_ok,
				  mh_dnsf_plan *out);
/* ---- partage pondéré (Cloudflare seulement ; OVH : « weighted_unsupported ») ---- */

/* Ce fournisseur sait-il pondérer ? (« cloudflare » seulement) */
bool mh_dnsf_pondere_possible(const char *fournisseur);
/* Nom de la réserve du hub pour ce nom DNS (« mh-ntrip-exemple-org »). */
NODISCARD bool mh_dnsf_nom_pool(const char *nom, char *out, size_t cap);
/* Réponse « liste des réserves » de Cloudflare : retrouve celle qui porte `nom_pool`. nullptr, ou
 * « invalid_response », « too_many_records », « foreign_pool » (réserve de ce nom sans la marque du hub). Remplit
 * pool, pool_id, orig, no. */
const char *mh_dnsf_cloudflare_pools(const json_t *rep, const char *nom_pool, mh_dnsf_pondere_etat *st);
/* Réponse « liste des équilibreurs de la zone » : retrouve celui qui porte `nom`. Un équilibreur qui n'est
 * pas branché sur la seule réserve du hub est refusé (« foreign_load_balancer »). */
const char *mh_dnsf_cloudflare_lbs(const json_t *rep, const char *nom, mh_dnsf_pondere_etat *st);
/* Différence pour publier `orig` (n ≥ 1, parts de somme 100) : réserve créée ou mise à jour, équilibreur créé
 * ou TTL corrigé, PUIS suppression des enregistrements A/AAAA qui occupaient le nom. nullptr, ou
 * « empty_list », « invalid_weights », « invalid_address », « plan_too_large ». */
const char *mh_dnsf_plan_pondere(const mh_dnsf_liste *courant, const mh_dnsf_pondere_etat *st,
				 const mh_dnsf_origine *orig, size_t no, uint32_t ttl, mh_dnsf_plan *out);
/* Ajoute au plan la suppression de l'équilibreur puis de la réserve du hub (retour à la liste simple ou
 * retour arrière ; à placer APRÈS la création des enregistrements). */
const char *mh_dnsf_plan_nettoyage(const mh_dnsf_pondere_etat *st, mh_dnsf_plan *p);

/* Efface (en place, avant json_decref) toutes les chaînes des identifiants ouverts du coffre : jeton, clés,
 * secret, à tout niveau. L'objet reste valide (chaînes remplies de zéros). */
void mh_dnsf_cred_effacer(json_t *cred);

/* Copie sauvegardée de l'état d'origine (JSON) et lecture stricte. */
json_t *mh_dnsf_liste_vers_json(const mh_dnsf_liste *l);
NODISCARD bool mh_dnsf_liste_de_json(const json_t *j, mh_dnsf_liste *out);
json_t *mh_dnsf_pondere_vers_json(const mh_dnsf_pondere_etat *st);
json_t *mh_dnsf_plan_vers_json(const mh_dnsf_plan *p);

/* ------------------------------------------------------------------ appels (réseau) */

/* Lit les A/AAAA du nom. nullptr, ou le code d'échec (« invalid_provider », « invalid_name », « apex_unsupported »
 * (OVH : nom égal à la zone, refusé sans requête),
 * « invalid_credentials », « transport_failed », « provider_refused », « response_too_large »,
 * « invalid_response », « deadline_exceeded », et ceux de mh_dnsf_cloudflare_liste). */
const char *mh_dnsf_lire(const mh_dnsf_acces *a, const char *nom, mh_dnsf_liste *out);
/* Lit l'équilibreur et la réserve du hub pour ce nom. nullptr, ou un code : « weighted_unsupported »
 * (fournisseur sans poids : OVH), « foreign_load_balancer », et ceux de mh_dnsf_lire. */
const char *mh_dnsf_lire_pondere(const mh_dnsf_acces *a, const char *nom, mh_dnsf_pondere_etat *st);
/* Applique le plan dans l'ordre ; s'arrête à la première erreur. `faites` : opérations réussies. OVH : la zone est
 * rafraîchie (POST …/refresh) après les opérations, ou seule si `p->rafraichir` ; un rafraîchissement refusé rend
 * « refresh_failed » (les opérations, elles, sont faites : l'appelant garde de quoi le refaire). */
const char *mh_dnsf_appliquer(const mh_dnsf_acces *a, const char *nom, const mh_dnsf_plan *p, size_t *faites);

#endif
