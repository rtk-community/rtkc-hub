/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rendu Markdown → HTML, octet pour octet comme le hub Rust :
 * pulldown_cmark::html::push_html(&mut s, Parser::new_ext(md, Options::ENABLE_TABLES))
 * de pulldown-cmark 0.12.2 (Cargo.lock racine), sans la fonctionnalité simd.
 *
 * CommonMark et tables GFM seulement (les autres extensions de pulldown-cmark ne sont pas activées
 * par le hub). Le code suit pas à pas celui de pulldown-cmark (premier passage qui construit
 * l'arbre des blocs, puis résolution paresseuse des éléments en ligne au fil des événements),
 * y compris ses garde-fous contre les entrées pathologiques. Preuve d'équivalence :
 * tools/compare_markdown.py (oracle-markdown/, différentiel sur des documents aléatoires).
 *
 * Entrée : n'importe quels octets (le Rust n'accepte que de l'UTF-8 valide : pour une entrée qui
 * n'en est pas, le rendu est défini et sûr mais n'a pas d'équivalent Rust). Aucune récursion :
 * mémoire bornée par MH_MD_MEM_MAX, sortie par le plafond de `out`.
 */
#ifndef MH_MARKDOWN_H
#define MH_MARKDOWN_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"

/* Plafond de la mémoire de travail d'un rendu (arbre, piles, chaînes produites). */
#define MH_MD_MEM_MAX ((size_t)512 * 1024 * 1024)

/* Ajoute à `out` le HTML de md[0..n). 0, ou -1 : mémoire de travail épuisée ou plafonnée
 * (MH_MD_MEM_MAX), ou plafond de `out` atteint (erreur collante de `out` posée). */
NODISCARD int mh_markdown_html(const char *md, size_t n, mh_buf *out);

#endif
