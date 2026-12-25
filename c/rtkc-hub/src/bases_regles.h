/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Règles automatiques des bases, PROPRES AU HUB C (décision D7 du propriétaire du 16/12/2026 :
 * « coder le manque » ; page Vigie Bases › Modération). Table base_rules (migration 0164) : une
 * ligne par règle réglée ; sans ligne, la règle est ÉTEINTE (défaut : les nouveautés sont
 * désactivées par défaut, règle du propriétaire) ; l'administrateur l'allume dans la page Bases ›
 * Modération.
 *
 *   muette       base active muette depuis 30 min → dégradée ; rétablie seule à son retour
 *                (mh-poller, poller.c ; table base_rule_actions)
 *   deplacee     antenne déplacée : actions de la surveillance automatique (rétrogradation,
 *                quarantaine selon ses réglages ; watch_db.c) ; coupée, la surveillance ne fait que
 *                signaler
 *   hors_plaque  bouge autrement que ses voisines ou sa plaque (mouvement.h) → à regarder ; la base
 *                continue de diffuser (calculé à la lecture, routes_bases_regles.c)
 *   altitude     hauteur déclarée et mesurée (PPP, RTK ou réseau) à plus de 50 m → à regarder
 *   mobile       base de situation « mobile » (navire) : jamais dans le VBS (vbs.c) ni dans Ginan
 *                (ginan_db.c)
 *   mer          base en validation dont la position tombe en mer (milieu au sol des fonds de
 *                carte du hub, comme pour les rovers : rover_type.h), sans situation « en mer » ni
 *                « mobile » déclarée → reste en validation (routes_bases_w.c)
 *
 * Fonctions pures, essayées par tests/test_bases_regles.c et fuzzées (fuzz/fuzz_bases_regles.c).
 */
#ifndef MH_BASES_REGLES_H
#define MH_BASES_REGLES_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

enum { MH_BR_N = 6 };
#define MH_BR_VU_JOURS 120
#define MH_BR_VU_MM_AN 5.0
#define MH_BR_CURSEUR 200

typedef struct {
	char us[20], seq[20], mp[MH_BR_CURSEUR / 2 + 1];
} mh_br_page;

NODISCARD bool mh_br_curseur(const char *s, size_t n, mh_br_page *p);
NODISCARD bool mh_br_vu(double age_s, double avant, double actuel);
NODISCARD const char *mh_br_action(bool active, bool degrade, bool coupe);

/* Codes des règles, dans l'ordre de la page Modération. */
extern const char *const MH_BR_CODES[MH_BR_N];

/* Seuils fixés (pas de réglage : la page les nomme). */
#define MH_BR_MUETTE_S 1800.0  /* silence avant la rétrogradation (s) */
#define MH_BR_ALTITUDE_M 50.0  /* écart de hauteur déclarée et mesurée (m) */

/* Indice de la règle dont le code est `code` (n octets), ou -1. */
NODISCARD int mh_br_indice(const char *code, size_t n);

/* Vrai si la règle `code` (chaîne C) est coupée dans le masque `coupes` (bit i = MH_BR_CODES[i]
 * coupée). Un code inconnu n'est jamais coupé. */
NODISCARD bool mh_br_coupe(uint32_t coupes, const char *code);

/* Vrai si l'écart de hauteur du = mesurée − déclarée (m) dépasse le seuil de la règle « altitude ».
 * Valeur non finie : faux. */
NODISCARD bool mh_br_altitude_hors(double du);

/* Vrai si la situation déclarée `situation` (code de bases_situation.h, ou nul) lève la règle
 * « mer » : « offshore » (plateforme fixe) ou « mobile » (navire). */
NODISCARD bool mh_br_mer_declaree(const char *situation);

#endif
