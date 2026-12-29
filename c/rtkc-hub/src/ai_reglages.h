/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglage de l'assistant IA (page « Assistant IA », propre au hub C) : ligne unique ai_reglages, clé
 * chiffrée, clé posée sur le serveur, limite de dépense, et les deux seuls appels qui sortent (liste
 * des modèles, question).
 *
 * La clé n'est envoyée qu'à l'adresse pour laquelle elle a été saisie : elle est chiffrée avec le
 * fournisseur et l'origine (schéma, hôte, port) comme données liées, et ne se relit pas avec d'autres.
 * La clé du serveur (ANTHROPIC_API_KEY) ne part qu'à ANTHROPIC_API_URL. Aucune fonction ne rend la clé
 * dans un message, un journal ou une réponse.
 */
#ifndef MH_AI_REGLAGES_H
#define MH_AI_REGLAGES_H

#include "ai.h"
#include "ai_adresse.h"
#include "ai_fournisseurs.h"
#include "config.h"
#include "db.h"

/* Comment la dépense se compte. */
typedef enum {
	MH_AI_EUROS,	/* clé du serveur et prix donnés par AI_PRICE_*_EUR_PER_MTOK */
	MH_AI_DOLLARS,	/* prix public connu du hub */
	MH_AI_DEMANDES, /* prix inconnu : nombre de demandes */
	MH_AI_GRATUIT,	/* IA du réseau local : aucun coût, nombre de demandes */
} mh_ai_compte;

typedef struct {
	const mh_ai_fournisseur *f; /* nullptr : aucun choisi */
	mh_ai_adresse adr;
	bool jamais_regle; /* rien n'a encore été réglé sur la page */
	bool actif;
	bool cle_serveur;   /* la clé vient du serveur */
	bool cle_illisible; /* clé enregistrée que le secret du serveur n'ouvre plus */
	char *cle;	    /* en clair ; nullptr : aucune. Effacée par mh_ai_regl_liberer */
	char cle_fin[5];
	char cle_le[64]; /* RFC 3339, vide si inconnue */
	char modele[MH_AI_MODELE_MAX + 1];
	mh_ai_compte compte;
	double prix_in, prix_out; /* par million de jetons, monnaie de `compte` */
	double plafond, par_demande;
	int limite_demandes;
	int64_t revision;
} mh_ai_regl;

/* Lit le réglage en vigueur : 0, ou -1 et la raison dans `err`. */
NODISCARD int mh_ai_regl_lire(mh_db *db, const mh_config *cfg, mh_ai_regl *r, char *err, size_t el);
void mh_ai_regl_liberer(mh_ai_regl *r);
/* Ce qui manque pour pouvoir poser une question : nullptr si rien, sinon « fournisseur », « cle »,
 * « cle_illisible », « adresse » ou « modele ». */
NODISCARD const char *mh_ai_manque(const mh_ai_regl *r);

/* Adresse d'un fournisseur connu (essais : faux serveur local de MH_IA_ESSAI_BASE). */
NODISCARD bool mh_ai_adresse_connue(const mh_ai_fournisseur *f, mh_ai_adresse *out);
/* MH_IA_ESSAI_BASE, réservée aux essais : seulement « http://127.0.0.1:<port> » ; sinon nullptr. */
const char *mh_ai_essai_base(void);

/* 8 à 512 octets ASCII visibles. */
NODISCARD bool mh_ai_cle_valide(const char *s, size_t n);
/* Chiffre la clé pour ce fournisseur et cette adresse ; 0, ou -1. */
NODISCARD int mh_ai_cle_sceller(const char *secret, const char *fournisseur, const char *origine, const char *cle,
				mh_buf *out);
/* L'inverse : clé allouée, ou nullptr si le secret, le fournisseur ou l'adresse n'est plus le même. */
NODISCARD char *mh_ai_cle_ouvrir(const char *secret, const char *fournisseur, const char *origine, const char *scellee);

/* Demandes du mois en cours qui comptent (conservation.h, MH_IA_SQL_COMPTEE ; pas celles restées « en
 * cours » plus de 10 minutes), à toutes les IA ; `demandes_ia` : celles de l'IA réglée dans `r`, les seules
 * que compte une limite en nombre de demandes. */
typedef struct {
	int64_t demandes, demandes_ia, sans_prix, jetons_in, jetons_out;
	double cout; /* dollars, et euros des demandes comptées avec les prix du serveur */
} mh_ai_mois;
NODISCARD int mh_ai_mois_lire(mh_db *db, const mh_ai_regl *r, mh_ai_mois *m, char *err, size_t el);

/* Liste des modèles du fournisseur : aucune donnée du hub ne part. */
NODISCARD mh_ai_essai mh_ai_essayer(const mh_config *cfg, const mh_ai_fournisseur *f, const mh_ai_adresse *a,
				    const char *cle, bool cle_serveur, json_t **modeles, char propose[MH_AI_MODELE_MAX + 1]);

/* Plafond de sortie d'une réponse. */
NODISCARD int mh_ai_max_sortie(const mh_ai_regl *r);
/* Envoie `corps` : 0 et la réponse, ou -1 et la raison (clé masquée) dans `err` ; pour une réponse sans
 * texte, que le fournisseur facture, `a` porte le modèle et les jetons (ai_fournisseurs.h) ; `a->inconnue` :
 * la demande est partie, son résultat n'est pas su. `a->text` et `a->model` sont à libérer dans tous les
 * cas. */
NODISCARD int mh_ai_demander(const mh_config *cfg, const mh_ai_regl *r, const char *corps, size_t n, mh_ai_answer *a,
			     mh_buf *err);
/* Coût d'une demande dans la monnaie de `compte` ; faux si le prix est inconnu. */
NODISCARD bool mh_ai_cout(const mh_ai_regl *r, uint32_t in, uint32_t out, double *cout);

#endif
