/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Actions planifiées de l'agent hôte (src/planif.c) : réglage gardé, fichier des fenêtres et
 * corps de POST /api/v1/host/scheduled quelconques. L'entrée est coupée aux octets NUL : fichier
 * des fenêtres, réglage gardé (JSON), action, identifiant de fenêtre. Rien ne doit planter ; une
 * action transmise est toujours connue, jamais hub-update sans signature, jamais avec une demande
 * en attente, et jamais avec le réglage désactivé.
 */
#include <stdint.h>
#include <string.h>

#include "planif.h"

static const char *morceau(const char **s, size_t *n, size_t *len)
{
	const char *d = *s;
	const char *nul = memchr(d, '\0', *n);
	*len = nul ? (size_t)(nul - d) : *n;
	*s = nul ? nul + 1 : d + *n;
	*n -= nul ? *len + 1 : *len;
	return d;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	size_t n = size, lf, ls, la, lw;
	const char *fen = morceau(&s, &n, &lf);
	const char *st = morceau(&s, &n, &ls);
	const char *act = morceau(&s, &n, &la);
	const char *win = morceau(&s, &n, &lw);
	mh_fenetres l = {0};
	if (mh_fen_analyser(fen, lf, &l) != 0)
		return 0;
	json_t *stock = json_loadb(st, ls, 0, nullptr);
	int64_t t = 1796385600 + (int64_t)(size % 7200);
	for (int sig = 0; sig < 2; sig++)
		for (int att = 0; att < 2; att++) {
			json_t *liv = nullptr, *ab = nullptr, *out = nullptr;
			if (mh_planif_echeances(stock, &l, t, sig, att, &liv, &ab, &out) == 0 && liv) {
				const char *a = json_string_value(json_object_get(liv, "action"));
				if (!a || !mh_planif_action_connue(a, strlen(a)) || att || !mh_planif_active(stock) ||
				    (!sig && !strcmp(a, "hub-update")) || !out)
					__builtin_trap();
			}
			json_decref(liv);
			json_decref(ab);
			json_decref(out);
		}
	json_t *out = nullptr;
	const char *r = mh_planif_ajouter(stock, act, la, win, lw, &l, t, size & 1, 1, "2026-12-04T12:00:00Z",
					  "p-00000000", &out);
	if (!r && (!out || !mh_planif_active(stock) || !mh_planif_action_connue(act, la)))
		__builtin_trap();
	if (r && out)
		__builtin_trap();
	json_decref(out);
	json_t *o2 = nullptr;
	if (mh_planif_regler(stock, false, 1, "x", &o2) >= 0 && json_array_size(json_object_get(o2, "planned")) != 0)
		__builtin_trap();
	json_decref(o2);
	json_decref(stock);
	mh_fenetres_free(&l);
	return 0;
}
