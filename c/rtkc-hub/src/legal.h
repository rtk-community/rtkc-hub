/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Textes légaux (page Système › Textes légaux), PROPRE AU HUB C : modèles en français et en
 * anglais, cases à remplir, brouillon et version publiée (routes_legal.c). Fonctions pures, sans
 * base ni réseau (fuzzées par fuzz/fuzz_legal.c).
 *
 * Une « case » est écrite {{cle}} dans un texte (cle : [a-z_], 1 à 40 caractères). Sa valeur est
 * saisie une seule fois et sert aux deux langues ; une case « à choix » garde le code du choix et
 * s'écrit dans la langue du texte ; une case « automatique » est remplie par le hub (durée de
 * conservation, nom du hub). Un texte ne se publie que si toutes ses cases sont remplies.
 *
 * Sûreté du rendu : le texte est du Markdown (markdown.c, comme le hub Rust) ; le HTML brut y est
 * refusé (aucun « < »), les valeurs des cases sont protégées (ponctuation ASCII précédée d'une
 * barre oblique inverse), et le HTML produit ne doit contenir ni image ni lien autre que https://,
 * http://, mailto: ou une ancre (« # »).
 */
#ifndef MH_LEGAL_H
#define MH_LEGAL_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"

/* Seul cookie du hub, cité par le modèle « Cookies » : même nom que MH_SESSION_COOKIE (comptes.h),
 * vérifié par tests/test_legal.c. */
#define MH_LEGAL_COOKIE "rtkc_hub_session"

enum {
	MH_LEGAL_CLE_MAX = 40,                    /* octets d'une clé de case */
	MH_LEGAL_VALEUR_MAX = 300,                /* octets d'une valeur saisie */
	MH_LEGAL_TEXTE_MAX = 64 * 1024,           /* octets d'un brouillon */
	MH_LEGAL_CASES_MAX = 64,                  /* cases distinctes signalées pour un texte */
};

typedef enum { MH_LEGAL_LIBRE, MH_LEGAL_CHOIX, MH_LEGAL_AUTO } mh_legal_type;

typedef struct {
	const char *code, *fr, *en;
} mh_legal_option;

typedef struct {
	const char *cle;
	const char *libelle, *label; /* français, anglais */
	const char *aide, *aide_en;  /* précision sous la case, ou nullptr */
	mh_legal_type type;
	const mh_legal_option *options; /* MH_LEGAL_CHOIX : terminé par {nullptr} */
	/* Case facultative : texte écrit quand elle est vide (français, anglais), sans qu'elle soit
	 * notée manquante ; nullptr : case obligatoire. */
	const char *vide_fr, *vide_en;
} mh_legal_case;

typedef struct {
	const char *genre; /* mentions, conditions, confidentialite, licence, cookies */
	const char *titre, *title;
	const char *modele_fr, *modele_en;
} mh_legal_doc;

extern const mh_legal_case mh_legal_cases[];
extern const size_t mh_legal_cases_n;
extern const mh_legal_doc mh_legal_docs[];
extern const size_t mh_legal_docs_n;

NODISCARD const mh_legal_case *mh_legal_case_trouver(const char *cle, size_t n);
NODISCARD const mh_legal_doc *mh_legal_doc_trouver(const char *genre, size_t n);
/* Modèle du document dans la langue (« fr » ou « en ») ; nullptr si la langue est inconnue. */
NODISCARD const char *mh_legal_modele(const mh_legal_doc *d, const char *langue);

/* Valeurs connues des cases (saisies et automatiques), pour le remplissage. `valeur` rend la
 * valeur de la case `cle` (nullptr ou vide : non remplie). */
typedef const char *(*mh_legal_valeur_fn)(void *ctx, const mh_legal_case *c);

/* Résultat d'un remplissage : cases non remplies et clés inconnues (dans l'ordre d'apparition,
 * sans doublon ; MH_LEGAL_CASES_MAX au plus chacune, le reste compté). */
typedef struct {
	char manquantes[MH_LEGAL_CASES_MAX][MH_LEGAL_CLE_MAX + 1];
	size_t n_manquantes;
	char inconnues[MH_LEGAL_CASES_MAX][MH_LEGAL_CLE_MAX + 1];
	size_t n_inconnues;
	size_t en_trop; /* clés distinctes non gardées faute de place */
} mh_legal_bilan;

/* Remplace chaque {{cle}} de md[0..n) : case remplie → valeur protégée (choix : libellé dans la
 * langue) ; case facultative vide → son texte « vide » (vide_fr ou vide_en), protégé ; autre case
 * vide → « [libellé] » (marque visible dans l'aperçu) et notée manquante ; clé
 * inconnue → laissée telle quelle et notée. Tout autre texte est recopié. 0, ou -1 (erreur
 * collante de `out`). */
NODISCARD int mh_legal_remplir(const char *md, size_t n, const char *langue, mh_legal_valeur_fn valeur, void *ctx,
			       mh_buf *out, mh_legal_bilan *bilan);

/* Brouillon recevable : UTF-8 valide, MH_LEGAL_TEXTE_MAX octets au plus, sans « < », sans octet de
 * contrôle hors tabulation et fin de ligne. nullptr, ou le motif du refus (en français). */
NODISCARD const char *mh_legal_texte_refus(const char *s, size_t n);
/* Valeur de case recevable : UTF-8 valide, MH_LEGAL_VALEUR_MAX octets au plus, une ligne, sans
 * « < » ni octet de contrôle, sans « {{ ». Pour une case à choix : un des codes. nullptr, ou le
 * motif du refus. */
NODISCARD const char *mh_legal_valeur_refus(const mh_legal_case *c, const char *s, size_t n);
/* HTML produit par markdown.c pour un texte légal : nullptr s'il ne contient ni image ni lien
 * hors https://, http://, mailto: et « # », sinon le motif du refus. */
NODISCARD const char *mh_legal_html_refus(const char *html, size_t n);

#endif
