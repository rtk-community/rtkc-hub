/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fenêtres de maintenance déclarées (mise à jour du routeur UniFi…), PROPRE AU HUB C : sans base,
 * sur le fichier « $MH_MAINTENANCE_DIR/fenetres.jsonl » que deploy/maintenance-fenetre.sh écrit
 * aussi et que les relevés du banc d'endurance lisent (deploy/endurance/fenetres.py). Une ligne
 * JSON par déclaration ou annulation, jamais réécrite :
 *
 *   {"id": "f-<début>-<4 hex>", "declaree_utc": "…Z", "debut_utc": "…Z", "fin_utc": "…Z",
 *    "type": "routeur_unifi", "portee": "deux", "motif": "…", "par": "backoffice:<compte>"}
 *   {"id": "…", "annulee_utc": "…Z", "par": "…"}
 *
 * Mêmes règles que le script et le relevé : début au plus tôt 10 min avant la déclaration (à
 * l'avance, c'est permis), fin après le début, 12 h au plus ; motif de 200 caractères au plus.
 * Une annulation avant le début retire la fenêtre ; pendant, elle la termine à cet instant ;
 * après, elle ne change rien.
 *
 * Propriété : mh_fenetre possède `motif` et `par` (mh_fenetre_free) ; mh_fenetres possède son
 * tableau et chaque fenêtre (mh_fenetres_free).
 */
#ifndef MH_FENETRES_H
#define MH_FENETRES_H

#include <jansson.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

enum {
	MH_FEN_DELAI_S = 600,       /* DELAI_DECLARATION_S */
	MH_FEN_DUREE_MAX_S = 43200, /* DUREE_MAX_S : 12 h */
	MH_FEN_MOTIF_MAX = 200,     /* caractères (len() de Python) */
	MH_FEN_ID_MAX = 24,         /* « f-99999999999-ffff » et le zéro */
	MH_FEN_HEURE_MAX = 24,      /* « AAAA-MM-JJTHH:MM:SSZ » et le zéro */
	MH_FEN_PAR_MAX = 80,        /* « backoffice:<compte> » (compte de 64 octets au plus) */
};
/* Le fichier, dans le dossier MH_MAINTENANCE_DIR. */
#define MH_FEN_FICHIER "fenetres.jsonl"
/* Fichier relu en entier : 16 Mio au plus (une ligne fait moins de 1 Kio). */
#define MH_FEN_LECTURE_MAX ((size_t)16 * 1024 * 1024)

typedef enum { MH_FEN_A_VENIR, MH_FEN_EN_COURS, MH_FEN_FINIE, MH_FEN_ANNULEE } mh_fen_etat;

typedef struct {
	char id[MH_FEN_ID_MAX];
	int64_t declaree, debut, fin; /* secondes UTC */
	char type[16];                /* routeur_unifi, box_internet, electricite, autre */
	char portee[8];               /* deux, hub, station */
	char *motif;                  /* alloué, UTF-8 */
	char *par;                    /* alloué ; « ? » si absent du fichier, comme le relevé */
	bool annulee;                 /* première annulation lue pour cet id */
	int64_t annulee_a;
} mh_fenetre;

typedef struct {
	mh_fenetre *v; /* triées par début, puis id (comme fenetres.py::lire) */
	size_t n;
} mh_fenetres;

/* nullptr si la fenêtre suit les règles, sinon le message (en français) du refus. `motif` :
 * `motif_len` octets, déjà réduit (mh_fen_motif_normal). Pur. */
NODISCARD const char *mh_fen_valider(int64_t maintenant, int64_t debut, int64_t fin, const char *type,
				     const char *portee, const char *motif, size_t motif_len);
/* Motif réduit comme le script : suites d'espaces en une seule, début et fin retirés. 0, ou -1
 * (erreur collante de `out`). */
NODISCARD int mh_fen_motif_normal(const char *s, size_t n, mh_buf *out);
/* « AAAA-MM-JJTHH:MM:SSZ » ; faux hors des années 0 à 9999. */
NODISCARD bool mh_fen_heure(int64_t s, char out[MH_FEN_HEURE_MAX]);
/* Lecture stricte de « AAAA-MM-JJTHH:MM:SSZ » (date et heure vérifiées, comme strptime). */
NODISCARD bool mh_fen_lire_heure(const char *s, size_t n, int64_t *out);
/* « f-[0-9]{9,11}-[0-9a-f]{4} » */
NODISCARD bool mh_fen_id_valide(const char *s, size_t n);
/* « f-<début>-<4 hex> », aléa de RAND_bytes ; 0 ou -1. */
NODISCARD int mh_fen_nouvel_id(int64_t debut, char out[MH_FEN_ID_MAX]);
/* « backoffice:<compte> » si le compte est fait de [A-Za-z0-9._-] (1 à 64 octets, comme le
 * script n'admet que [A-Za-z0-9:._-]), sinon « backoffice ». */
void mh_fen_par(const char *compte, size_t n, char out[MH_FEN_PAR_MAX]);

/* Lignes au format du script (clés dans cet ordre, « ", " » et « ": " », UTF-8 tel quel),
 * fin de ligne comprise, ajoutées à `out`. 0 ou -1. */
NODISCARD int mh_fen_ligne_declaration(const mh_fenetre *f, mh_buf *out);
NODISCARD int mh_fen_ligne_annulation(const char *id, int64_t quand, const char *par, mh_buf *out);

/* Contenu du fichier → fenêtres valides (règles revérifiées, lignes invalides ignorées, première
 * déclaration d'un id gardée, première annulation retenue). 0, ou -1 (mémoire). */
NODISCARD int mh_fen_analyser(const char *texte, size_t n, mh_fenetres *out);
/* Lit `dir`/fenetres.jsonl ; fichier ou dossier absent : 0 et aucune fenêtre. -1 et le message
 * dans `err` sinon. */
NODISCARD int mh_fen_lire(const char *dir, mh_fenetres *out, char *err, size_t el);
/* Vrai si une ligne pourrait être ajoutée : fichier inscriptible, ou dossier (ou le premier
 * parent existant, pour un dossier à créer) inscriptible. */
NODISCARD bool mh_fen_inscriptible(const char *dir);

/* Ajoute une ligne entière : dossier créé (0755) s'il manque, fichier ouvert en
 * O_WRONLY|O_APPEND|O_CREAT|O_CLOEXEC|O_NOFOLLOW (0644), flock(LOCK_EX) (10 s d'attente au
 * plus, comme flock -w 10 du script), écriture, fsync. 0, ou -1 et le message dans `err`. */
NODISCARD int mh_fen_ajouter(const char *dir, const char *ligne, size_t n, char *err, size_t el);

/* Déclare `f` (declaree, debut, fin, type, portee, motif, par remplis) : règles revérifiées
 * (1 et le refus dans `err`), puis, sous le verrou, id tiré au hasard et absent du fichier
 * (écrit dans f->id) et ligne ajoutée. 0, 1, ou -1 (fichier : message dans `err`). */
NODISCARD int mh_fen_declarer(const char *dir, mh_fenetre *f, char *err, size_t el);

enum { MH_FEN_INCONNUE = 1, MH_FEN_DEJA_ANNULEE = 2 };
/* Annule `id` sous le verrou : fenêtre valide du fichier, pas encore annulée. 0 et la fenêtre
 * annulée dans `out` (à libérer : mh_fenetre_free), MH_FEN_INCONNUE, MH_FEN_DEJA_ANNULEE, ou -1
 * (fichier : message dans `err`). */
NODISCARD int mh_fen_annuler(const char *dir, const char *id, int64_t maintenant, const char *par,
			     mh_fenetre *out, char *err, size_t el);

/* Fin effective : l'annulation si elle tombe pendant la fenêtre, sinon la fin déclarée. */
int64_t mh_fen_fin_effective(const mh_fenetre *f);
mh_fen_etat mh_fen_etat_a(const mh_fenetre *f, int64_t maintenant);
/* « a_venir », « en_cours », « finie », « annulee ». */
const char *mh_fen_etat_nom(mh_fen_etat e);
const mh_fenetre *mh_fen_trouver(const mh_fenetres *l, const char *id);
/* {id, declared_at, start, end, kind, scope, reason, by, cancelled_at|null, state} ; nullptr si
 * la mémoire manque. */
NODISCARD json_t *mh_fen_json(const mh_fenetre *f, int64_t maintenant);

void mh_fenetre_free(mh_fenetre *f);
void mh_fenetres_free(mh_fenetres *l);

#endif
