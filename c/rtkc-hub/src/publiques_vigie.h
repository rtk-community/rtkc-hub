/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Gabarit Vigie des pages publiques du hub C (décision du propriétaire du 16/12/2026 : « et les
 * pages publiques aussi »). Fonctions pures, sans base ni réseau : le balisage est celui du dessin
 * des pages publiques, mot pour mot, et le contenu vient de l'appelant (D6 : aucune valeur fictive
 * ici).
 *
 * Pages sans script : le thème suit l'appareil (publiques.css), la langue se change par un lien
 * (« ?lang=fr|en »). La feuille et les polices sont servies par le hub (/vigie/publiques.css,
 * /vigie/polices/…). Tout texte venu de la base passe par mh_pub_html (publiques.h).
 */
#ifndef MH_PUBLIQUES_VIGIE_H
#define MH_PUBLIQUES_VIGIE_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "publiques.h"

/* Les sept pages publiques, dans l'ordre du menu. */
typedef enum {
	MH_PUBV_ETAT = 0,
	MH_PUBV_COUVERTURE,
	MH_PUBV_RECEPTEURS,
	MH_PUBV_BILAN,
	MH_PUBV_ROVER,
	MH_PUBV_AIDE,
	MH_PUBV_VIE_PRIVEE,
	MH_PUBV_N
} mh_pubv_page;

/* Teinte d'un mot d'état (pastille, point) : celles du générateur (ok, warn, err, mut). */
/* Polices du dessin (MONO, DISP), écrites dans les attributs style. */
#define MH_PUBV_MONO "'IBM Plex Mono',ui-monospace,monospace"
#define MH_PUBV_DISP "'Bricolage Grotesque','IBM Plex Sans',sans-serif"

typedef enum { MH_PUBV_OK = 0, MH_PUBV_WARN, MH_PUBV_ERR, MH_PUBV_MUT } mh_pubv_ton;

typedef struct {
	mh_pubv_page page;
	mh_pub_langue langue;
	const char *nom;      /* nom du hub (réglage « hub:name », D2) ; nul ou vide : « RTKC Hub » */
	unsigned allumees;    /* bit p : la page p est allumée (liens du menu ; la page courante y est toujours) */
	const char *titre;    /* <title> sans le nom du hub ; nul : nom de la page dans le menu */
	const char *suite;    /* ajouté au lien de l'autre langue (par exemple « &annee=2026 »), ou nul */
	int64_t releve_unix;  /* date du relevé, écrite au pied ; <= 0 : phrase sans date */
	/* HTML déjà sûr écrit après le pied, dans main (partie ajoutée au dessin, précédée du
	 * commentaire <!-- vigie:ajouts -->) ; nul : rien. */
	const char *apres_pied;
	/* Pas de lien « Espace des opérateurs » : le frontal public, par où vient la visite, ne sert pas
	 * l'administration. */
	bool sans_operateurs;
	/* HTML déjà sûr écrit dans <head>, après la feuille (scripts et manifeste de /rover) ; nul : rien. */
	const char *tete;
} mh_pubv_cadre;

/* Adresse de chaque page (« /etat »…), son nom dans le menu (langue donnée). */
NODISCARD const char *mh_pubv_chemin(mh_pubv_page p);
NODISCARD const char *mh_pubv_nom_menu(mh_pubv_page p, mh_pub_langue l);
/* Code de langue « fr » ou « en ». */
NODISCARD const char *mh_pubv_code(mh_pub_langue l);

/* Du <!doctype> jusqu'à l'ouverture de <main class="main wrap" id="contenu"> comprise. */
void mh_pubv_tete(mh_buf *b, const mh_pubv_cadre *c);
/* Le pied de page (date du relevé, liens) et la fermeture de la page. */
void mh_pubv_pied(mh_buf *b, const mh_pubv_cadre *c);

/* ---- briques du dessin (textes de l'appelant, déjà sûrs : chaînes du programme ; les
 * fonctions *_texte échappent un texte venu de la base) ---- */

/* <div class="ph"><div><h1>titre</h1><p>texte</p></div><div …>droite</div></div> ; `droite` est du
 * balisage écrit par le programme (peut être vide). */
void mh_pubv_entete(mh_buf *b, const char *titre, const char *texte, const char *droite);
/* Ouvre un panneau : <section class="p classe"> et sa tête (icône, titre, mention à droite). Le
 * panneau se ferme par « </section> ». `icone` : nom d'une icône du générateur (check, antenna,
 * clock, pin, chip, flux, disk, user, cast, plus). `meta` peut être nul (aucune mention) ; il est
 * échappé. */
void mh_pubv_panneau(mh_buf *b, const char *icone, const char *titre, const char *meta, const char *classe);
/* Pastille (gen.chipc) et point d'état (hub_pages.pill) ; texte échappé. */
void mh_pubv_pastille(mh_buf *b, mh_pubv_ton t, const char *texte);
void mh_pubv_point(mh_buf *b, mh_pubv_ton t, const char *texte);
/* Carte chiffrée (pub.py kpi) ; textes échappés. */
void mh_pubv_kpi(mh_buf *b, const char *libelle, const char *valeur, const char *unite, const char *sous);
/* Tableau qui défile de côté : ouvre jusqu'à <tbody> ; se ferme par mh_pubv_tableau_fin. */
void mh_pubv_tableau(mh_buf *b, const char *legende, const char *const *tetes, size_t n, unsigned min_px);
void mh_pubv_tableau_fin(mh_buf *b);
/* Ligne clé-valeur (gen.kv) ; textes échappés. */
void mh_pubv_kv(mh_buf *b, const char *cle, const char *valeur);
/* Heure locale « HH:MM » d'un instant (secondes Unix) ; rien si l'instant est illisible. Avec
 * `jour` : « le 6 déc. » / « 6 Dec » quand l'instant n'est pas le même jour que `ref_unix`. */
void mh_pubv_heure(mh_buf *b, mh_pub_langue l, int64_t unix, int64_t ref_unix, bool jour);
/* Date locale « 2 déc. 2026 » / « 2 Dec 2026 » ; `repli` si l'instant est illisible. */
void mh_pubv_date(mh_buf *b, mh_pub_langue l, int64_t unix, const char *repli);
/* Période du jour de `debut` au jour de `fin` compris (« du 9 sept. au 8 déc. 2026 », « from 9 Sep
 * to 8 Dec 2026 ») ; l'année n'est écrite qu'une fois si les deux jours sont de la même année. */
void mh_pubv_periode(mh_buf *b, mh_pub_langue l, int64_t debut, int64_t fin);
/* Panneau de l'état vide (« Quand il n'y a rien à montrer » du dessin), avec la phrase de la
 * page (classe du panneau : « c12 » dans une grille, vide sinon). */
void mh_pubv_vide(mh_buf *b, mh_pub_langue l, const char *phrase, const char *classe);

#endif
