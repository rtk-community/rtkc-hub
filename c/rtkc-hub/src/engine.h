/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Moteur GNSS côté hub (crates/hub/src/api/engine.rs, ppp.rs, ssr.rs, ginan.rs, watch.rs) et levé
 * absolu des bases (api/survey.rs, survey.rs) : outils communs aux routes (routes_engine.c,
 * routes_ssr.c, routes_survey.c), fonctions pures fuzzées (fuzz/fuzz_engine.c).
 *
 * Les calculs eux-mêmes (PPP temps réel, combinaison SSR, levé absolu) sont faits par les services
 * gnss-ppp et gnss-ssr, hors du back-office : les routes lisent et règlent ce qu'ils écrivent en
 * base (docs/hub-c/suivi.md, « Moteur »).
 */
#ifndef MH_ENGINE_H
#define MH_ENGINE_H

#include <jansson.h>
#include <libpq-fe.h>
#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

/* Cellule d'un résultat en valeur JSON selon son type PostgreSQL (bool, entiers, float8 non fini
 * en null comme serde_json, texte) ; NULL en null. */
NODISCARD json_t *mh_eng_cell(const PGresult *r, int row, int col);
/* Réel en valeur JSON : null s'il n'est pas fini (serde_json). */
NODISCARD json_t *mh_eng_f64(double v);

/* ssr::is_reserved_account : `user` réservé pour le caster `host` d'après `reserved` (liste de
 * ssr::reserved_accounts, entrées séparées par des virgules ou des blancs Unicode). */
NODISCARD bool mh_ssr_is_reserved(const char *user, size_t ul, const char *host, size_t hl, const char *reserved,
				  size_t rl);
/* engine::check_auth_env : vide, ou un nom admis (mh_ssr_auth_env_name_ok). */
NODISCARD bool mh_ssr_auth_env_ok(const char *v, size_t n);
/* ssr::auth_env_name_ok : « SSR_AUTH_ » suivi de lettres ASCII, chiffres et soulignés. Une source
 * ne peut nommer aucune autre variable du service (DATABASE_URL…), dont la valeur partirait vers
 * l'hôte de la source (audit de sécurité de décembre 2026, P-09). */
NODISCARD bool mh_ssr_auth_env_name_ok(const char *v, size_t n);

/* ---- sourcetable d'un caster SSR (crate ntrip : parse_str_line, fetch_sourcetable) ---- */

/* Ligne STR analysée : champs (tranches de la ligne coupée, sans fin de ligne). */
typedef struct {
	const char *f[19];
	size_t fl[19];
	size_t nf; /* nombre de champs « ; » (au moins 12) */
} mh_strline;

/* ntrip::parse_str_line(line) (ligne déjà coupée, texte UTF-8 valide) : vrai si c'est une ligne
 * STR d'au moins 12 champs. Les tranches pointent dans `line`. */
NODISCARD bool mh_srctab_parse_str_line(const char *line, size_t n, mh_strline *out);
/* engine::str_category : "ssr", "eph", "obs" ou "autre". */
const char *mh_str_category(const mh_strline *s);

/* Lecture de la sourcetable : flux classés comme engine::ssr_sourcetable (tableau JSON trié). Le
 * corps reçu (texte UTF-8 valide, celui de String::from_utf8_lossy) est découpé comme str::lines. */
NODISCARD json_t *mh_srctab_streams(const char *body, size_t n);

/* Annonces RTCM 3 de la ligne STR du montage exact, dans la table publique complète.
 * Objet avec announced_types (types distincts) et announced_period_ms (périodes explicites
 * et cohérentes, par type), ou null si le montage ou la liste est inconnu ou ambigu. */
NODISCARD json_t *mh_srctab_announcements(const char *body, size_t n, const char *mp, size_t mpl);

/* Corps de la réponse NTRIP déjà analysé (en-tête lu) : modes de lecture du corps. */
typedef struct {
	int status;
	bool chunked;
	bool http11;
	bool has_length;
	size_t content_length;
	bool sourcetable;
} mh_srctab_head;

/* Analyse de la première ligne et des en-têtes (read_head) depuis un tampon complet `buf` (tout ce
 * qui est reçu) ; fonction pure fuzzée. Rend : 1 et `*used` (octets consommés, en-tête complet),
 * 0 (il faut plus d'octets ; `eof` : fin de flux, alors erreur), -1 et le message (NtripError)
 * dans `err`. */
NODISCARD int mh_srctab_head_parse(const char *buf, size_t n, bool eof, mh_srctab_head *h, size_t *used,
				  mh_buf *err);
/* Corps de la sourcetable (read_sourcetable_body) depuis un tampon : 1 (corps complet dans
 * `body`, `*used` octets consommés), 0 (il faut plus d'octets ; jamais avec `eof`), -1 et le
 * message dans `err`. */
NODISCARD int mh_srctab_body_parse(const char *buf, size_t n, bool eof, const mh_srctab_head *h, mh_buf *body,
				  mh_buf *err);
/* Même lecture, incrémentale : appelée à chaque arrivée d'octets sur ce qui reste du tampon (les
 * `*used` premiers octets sont consommés). État initial : {.stage = 1}. */
typedef struct {
	int stage; /* 1 : ligne de taille attendue (ou lignes) ; 2 : données d'un bloc (`left` octets) */
	size_t left, start;
} mh_srctab_body;
NODISCARD int mh_srctab_body_step(const char *buf, size_t n, bool eof, const mh_srctab_head *h, mh_srctab_body *s,
				 mh_buf *body, size_t *used, mh_buf *err);

/* ntrip::fetch_sourcetable (NTRIP 2, connexion interne, sans identifiants) dans un délai global de
 * `outer_s` secondes : 0 et le corps (texte lossy) dans `body` ; 1 si le délai global est
 * dépassé ; -1 et le message de NtripError dans `err`. `tls` : NTRIP sur TLS, autorités du
 * système plus l'autorité de SSR_TLS_CA_FILE. */
NODISCARD int mh_srctab_fetch_sourcetable(const char *host, size_t hl, uint16_t port, bool tls, double outer_s,
					 mh_buf *body, mh_buf *err);
/* La même avec un agent donné (Endpoint::new : « NTRIP RtkcHub/<version> »). */
NODISCARD int mh_srctab_fetch_sourcetable_agent(const char *host, size_t hl, uint16_t port, bool tls, double outer_s,
					       const char *agent, mh_buf *body, mh_buf *err);

/* ---- levé absolu ---- */

/* gnss_engine::frames::RefFrame::parse : 1 ITRF2020, 2 ETRF2000, 0 nom inconnu. */
NODISCARD int mh_ref_frame_parse(const char *s, size_t n);
/* ppp::frame_of(base).name() : repère de la base, sinon REF_FRAME, sinon ETRF2000. */
const char *mh_ppp_frame_of(const char *base);

/* survey::antennas : noms des antennes récepteur (ANTEX de PPP_ANTEX et des autres *.atx de son
 * dossier), chargés une fois. Tableau partagé, ne pas libérer. */
void mh_antex_names(char ***names, size_t *n);
/* Chargement lui-même (ppp::load_antex puis receiver_names), sans cache : 0 et le tableau (à
 * libérer par mh_antex_names_free). `main` : chemin de PPP_ANTEX (nullptr : aucun). */
NODISCARD int mh_antex_load_names(const char *main, char ***names, size_t *n);
void mh_antex_names_free(char **names, size_t n);
/* api::station::antex_names (PUT /station/metadata) : noms des antennes récepteur du seul fichier
 * `path` (HUB_ANTEX, sinon PPP_ANTEX ; pas les autres *.atx du dossier), fins d'espaces ôtées,
 * triés, sans doublon. 1 et la liste (mh_antex_names_free) ; 0 sans fichier lisible ni ANTEX
 * valide (vérification sautée, comme `None`) ; -1 si la mémoire manque. */
NODISCARD int mh_antex_station_load(const char *path, char ***names, size_t *n);
/* Type déclaré connu de l'ANTEX (clé format!("{:<16}{:>4}", t.trim(), r.trim()).trim_end()) ; sinon
 * faux et, dans `msg`, le message du Rust (« « clé » absent de l'ANTEX IGS ; types proches : … »).
 * `t` : type non vide une fois rogné, UTF-8 valide comme `r`. */
NODISCARD bool mh_antex_station_connu(char *const *names, size_t n, const char *t, size_t tl, const char *r, size_t rl,
				      mh_buf *msg);

#endif
