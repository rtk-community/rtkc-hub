/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Coupure automatique des sources muettes (réglage « silent_source_action » = « cut », Réseau ›
 * Caster), PROPRE AU HUB C : partie sans base ni réseau, jouée par mh-poller à chaque relevé des
 * sessions du caster (toutes les 5 s).
 *
 * ÉTEINTE par défaut : elle coupe des flux réels, il faut l'accord du propriétaire. Elle n'agit que
 * si le hub est lancé avec HUB_CASTER_COUPURE_AUTO=1 ET que l'administrateur a choisi « cut ».
 *
 * Règle : une session « source » est muette quand son compteur d'octets reçus (received_bytes de
 * /net) n'a pas bougé depuis le délai (silent_source_s : 30 ou 60 s), compté depuis que le hub la
 * voit. Elle est coupée seulement si sa base est une base locale en service (« active » ou
 * « degraded » : jamais en quarantaine, en validation ni archivée), hors fenêtre de maintenance
 * en cours, et jamais deux fois en moins d'une minute pour le même point de montage.
 */
#ifndef MH_CASTREG_MUETTE_H
#define MH_CASTREG_MUETTE_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

/* Variable d'environnement qui permet la coupure automatique (« 1 » seulement). */
#define MH_CASTREG_COUPURE_ENV "HUB_CASTER_COUPURE_AUTO"
/* Délai minimal entre deux coupures du même point de montage. */
#define MH_MUETTE_ECART_MS 60000
/* Point de montage suivi : 100 octets au plus (plus long : jamais coupé). */
#define MH_MUETTE_MP_MAX 100

/* Vrai si la valeur de la variable permet la coupure (exactement « 1 »). */
bool mh_castreg_coupure_permise(const char *valeur);

/* Une session « source » du relevé : point de montage (pas forcément terminé par un nul). */
typedef struct {
	int64_t id;
	const char *mp;
	size_t mpn;
	int64_t rx; /* octets reçus de la source */
	bool eligible; /* base locale en service : seule une session éligible peut être coupée */
} mh_muette_session;

typedef struct {
	int64_t id;
	int64_t rx;
	int64_t depuis_ms; /* dernier changement de rx, ou première vue */
} mh_muette_suivi;

typedef struct {
	char mp[MH_MUETTE_MP_MAX + 1];
	int64_t coupe_ms;
} mh_muette_coupure;

typedef struct {
	mh_muette_suivi *s;
	size_t ns, caps;
	mh_muette_coupure *c;
	size_t nc, capc;
} mh_muette;

/* Session à couper. */
typedef struct {
	int64_t id;
	char mp[MH_MUETTE_MP_MAX + 1];
	int64_t muette_ms; /* depuis combien de temps rien n'est reçu */
	int64_t rx;
} mh_muette_coupe;

void mh_muette_free(mh_muette *m);

/* Un relevé : met à jour le suivi avec les sessions sources `v` (les autres sont oubliées) et, si
 * `couper`, écrit dans `out` (au plus `max`) les sessions à couper, notées comme coupées. Sans
 * `couper` (fenêtre de maintenance en cours), rien n'est coupé et le délai de chaque session
 * repart de zéro : une source muette pendant la fenêtre n'est coupée qu'un délai complet après
 * sa fin. *nout : leur nombre. 0, ou -1 (mémoire : suivi vidé, rien à couper). */
NODISCARD int mh_muette_tour(mh_muette *m, const mh_muette_session *v, size_t n, int64_t now_ms, int64_t seuil_ms,
			     bool couper, mh_muette_coupe *out, size_t max, size_t *nout);

#endif
