/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Politique de sécurité de contenu (CSP) et en-têtes de protection du navigateur, PROPRES AU HUB C
 * (audit extérieur de novembre 2026, point F-09 ; le hub Rust n'en pose aucun : différence voulue,
 * docs/hub-c/suivi.md). Inventaire des pages et raison de chaque directive : docs/securite/csp-hub-c.md.
 *
 * Principe : rien n'est permis par défaut (default-src 'none'), rien d'externe, jamais
 * 'unsafe-inline' ni 'unsafe-eval' pour les scripts. Les pages ne sont pas modifiées : chaque
 * bloc <script> ou <style> écrit dans une page est permis par son empreinte SHA-256, calculée
 * sur la page telle qu'elle est servie (mh_csp_scan). Un script ajouté à la page par une
 * injection n'a pas d'empreinte connue : il est refusé.
 *
 * Mode : « rapport seulement » par défaut (Content-Security-Policy-Report-Only : le navigateur
 * signale, ne bloque rien) ; « bloquant » (Content-Security-Policy) par MH_CSP_MODE=bloquant.
 * X-Content-Type-Options, X-Frame-Options et Referrer-Policy n'ont pas de mode rapport : ils
 * sont posés dans les deux modes.
 *
 * Rien n'est journalisé par requête, aucune donnée de visiteur n'est lue ni gardée ici.
 */
#ifndef MH_CSP_H
#define MH_CSP_H

#include <stddef.h>

#include "app.h"
#include "buf.h"
#include "compat.h"

/* Profil d'une réponse. Une page a le sien ; tout le reste a MH_CSP_RIEN (rien n'est permis). */
typedef enum {
	MH_CSP_RIEN,       /* réponses qui ne sont pas des pages : API, fichiers, erreurs */
	MH_CSP_BACKOFFICE, /* GET / (index.html) */
	MH_CSP_ROVER,      /* GET /rover (rover.html) */
	MH_CSP_AIDE,       /* GET /aide, GET /help */
	MH_CSP_VIE_PRIVEE, /* GET /vie-privee */
	MH_CSP_SERVICE,    /* GET /rover-sw.js : la politique d'un service worker est celle de son script */
	/* RÉSERVÉ, servi par aucune route : future page de calcul dans le navigateur (WebAssembly dans
	 * un worker, docs/evaluations/mrtklib-webassembly.md). Seul profil avec 'wasm-unsafe-eval'. */
	MH_CSP_PAGE_WASM,
	/* GET /vigie/<page>.html : pages de l'interface Vigie, intégrées au programme (vigie.h). Scripts,
	 * feuille et polices du hub seulement, rien en ligne sauf les attributs style que les scripts
	 * écrivent (balisage des pages). */
	MH_CSP_VIGIE,
	/* GET /rover quand la page Vigie est allumée (routes_publiques.c) : celle des pages Vigie, plus le
	 * manifeste et le service worker de l'application installable, servis par le hub. */
	MH_CSP_VIGIE_ROVER,
	MH_CSP_NPROFILS
} mh_csp_profil;

/* Bornes de ce qu'une page peut porter en ligne. Au-delà : mh_csp_scan le signale (deborde). */
#define MH_CSP_MAX_BLOCS 16
#define MH_CSP_MAX_ATTRS 64
#define MH_CSP_MAX_GEST 8
/* « 'sha256-» + 44 caractères de base64 + « ' » + zéro final. */
#define MH_CSP_SRC_MAX 56

/* Ce qu'une page porte en ligne (résultat de mh_csp_scan). Empreintes : sources CSP complètes
 * (« 'sha256-…' »), sans doublon. */
typedef struct {
	char scripts[MH_CSP_MAX_BLOCS][MH_CSP_SRC_MAX]; /* blocs <script> sans attribut src */
	size_t n_scripts;
	char styles[MH_CSP_MAX_BLOCS][MH_CSP_SRC_MAX]; /* blocs <style> */
	size_t n_styles;
	char attrs[MH_CSP_MAX_ATTRS][MH_CSP_SRC_MAX]; /* attributs style="…" du balisage */
	size_t n_attrs;
	/* Attributs on…= (onclick, oninput…) du balisage : permis un à un par l'empreinte de leur
	 * texte exact, sur les pages au contenu fixe seulement (jamais sur le back-office). */
	char gestionnaires[MH_CSP_MAX_GEST][MH_CSP_SRC_MAX];
	size_t n_gestionnaires;
	size_t gest_refuses; /* gestionnaires sans empreinte sûre, ou au-delà de la borne : refusés */
	/* Un attribut style porte une référence de caractère (« &amp; »…), ou il y a plus de valeurs
	 * différentes que la borne : pas de liste d'empreintes sûre pour les attributs style. */
	bool attr_complexe;
	bool deborde; /* plus de blocs <script> ou <style> que la borne : les suivants seront refusés */
} mh_csp_page;

/* Lit une page HTML (pointeur, longueur : jamais supposée terminée par un zéro) et relève ce
 * qu'elle porte en ligne. Fonction pure, bornée, fuzzée (fuzz/fuzz_csp.c). Ne rend pas d'erreur :
 * une page mal formée donne au pire moins d'empreintes, donc une politique plus stricte. */
void mh_csp_scan(const char *html, size_t n, mh_csp_page *out);

/* Écrit dans `out` la politique du profil pour une page relevée (`page` nul : aucune empreinte).
 * Erreur collante de `out` à vérifier par l'appelant (mh_buf_failed). */
void mh_csp_politique(mh_csp_profil p, const mh_csp_page *page, mh_buf *out);

/* Politique d'une page lue au démarrage : relevé puis politique, chaîne allouée (free), ou nul
 * (mémoire). `avis` reçoit, si non nul, une phrase quand la page porte ce que la politique refuse
 * (gestionnaire en ligne sans empreinte sûre, débordement), ou une chaîne vide. */
NODISCARD char *mh_csp_pour(mh_csp_profil p, const char *html, size_t n, char *avis, size_t na);

/* Adresse (même origine) où les navigateurs envoient leurs rapports de violation. */
#define MH_CSP_RAPPORTS_URI "/api/v1/security/csp-reports"

/* Au démarrage, base ouverte et migrations faites : mode en vigueur = réglage du back-office
 * (table settings, clé « securite:csp ») s'il existe, sinon celui du démarrage (MH_CSP_MODE).
 * Défini dans routes_securite.c. */
void mh_csp_mode_charger(mh_app *app);

/* Nom de l'en-tête de la politique selon le mode. */
const char *mh_csp_entete(bool bloquant);

/* Pose sur la réponse la politique d'une page (une seule fois par réponse). `politique` : chaîne
 * de mh_csp_pour, ou nul (mémoire) : la politique MH_CSP_RIEN est alors posée, la plus stricte. */
void mh_csp_page_entete(mh_ctx *c, const char *politique);

/* Fin de toute réponse (fil de travail et réponses directes du fil réseau) : X-Content-Type-Options,
 * X-Frame-Options, Referrer-Policy, et la politique MH_CSP_RIEN si la route n'a pas posé la sienne.
 * Rien sur un 101 (passage en WebSocket). */
void mh_csp_finir(mh_resp *r, bool bloquant);

#endif
