/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : réglages du caster modifiables (src/castreg_reglages.c, propre au hub C).
 * Entrées extérieures : le corps de PUT /api/v1/caster/settings, la valeur gardée en base (clé
 * « caster:reglages ») et le fichier caster.yaml nommé par HUB_CASTER_YAML (bloc balisé).
 * Le premier octet choisit l'entrée ; le reste est le texte.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; un corps accepté ne
 * porte que des valeurs de la liste ; une valeur gardée relue puis réécrite redonne la même
 * valeur ; un bloc trouvé est entre les balises, et le remplacer garde le texte autour à l'octet
 * près ; le bloc écrit pour un choix est relu comme ce choix ; le suivi des sources muettes (sessions
 * lues du caster, par tours de 8 octets : id, octets reçus, point de montage, temps) ne coupe jamais
 * une session non éligible, ni deux fois le même point de montage en moins d'une minute.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "castreg_muette.h"
#include "castreg_reglages.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void corps(const char *s, size_t n)
{
	json_error_t e;
	json_t *v = json_loadb(s, n, JSON_DECODE_ANY, &e);
	mh_castreg_changement ch;
	char err[256];
	if (v && mh_castreg_put_analyser(v, &ch, err, sizeof err) == 0) {
		if (json_object_size(v) == 0 || (ch.a_ports && !mh_castreg_ports_nom(ch.ports)) ||
		    (ch.a_mdp && !mh_castreg_mdp_nom(ch.mots_de_passe)) || (ch.a_mfa && !mh_castreg_mfa_nom(ch.mfa)) ||
		    (ch.a_muette && ch.muette_s != 30 && ch.muette_s != 60) ||
		    (ch.a_action && !mh_castreg_action_nom(ch.action)))
			abort();
	}
	json_decref(v);
}

static void garde(const char *s, size_t n)
{
	mh_castreg_reglages r, r2;
	if (!mh_castreg_reglages_lire(s, n, &r))
		return;
	json_t *j = mh_castreg_reglages_json(&r);
	char *t = j ? json_dumps(j, JSON_COMPACT | JSON_SORT_KEYS) : nullptr;
	json_decref(j);
	if (!t)
		abort();
	if (!mh_castreg_reglages_lire(t, strlen(t), &r2) || r.mots_de_passe != r2.mots_de_passe || r.mfa != r2.mfa ||
	    r.muette_s != r2.muette_s || r.muette_action != r2.muette_action || strcmp(r.ports_ecrit, r2.ports_ecrit) != 0)
		abort();
	free(t);
}

static void yaml(const char *s, size_t n)
{
	size_t d = 0, f = 0;
	if (mh_castreg_bloc_trouver(s, n, &d, &f) != 0) {
		mh_buf o;
		mh_buf_init(&o, 0);
		char err[256];
		if (mh_castreg_bloc_remplacer(s, n, "x\n", 2, &o, err, sizeof err) == 0)
			abort();
		mh_buf_free(&o);
		return;
	}
	if (d > f || f > n)
		abort();
	(void)mh_castreg_bloc_ports(s + d, f - d);
	for (int p = MH_PORTS_2101; p <= MH_PORTS_DEUX; p++) {
		mh_buf b, o;
		mh_buf_init(&b, 0);
		mh_buf_init(&o, 0);
		char err[256];
		mh_castreg_bloc_ecrire((mh_ports)p, "/etc/rtkc/tls", &b);
		if (mh_buf_failed(&b) || mh_castreg_bloc_remplacer(s, n, b.data, b.len, &o, err, sizeof err) != 0)
			abort();
		/* Texte autour gardé à l'octet près, bloc relu comme le choix. */
		if (o.len != d + b.len + (n - f) || memcmp(o.data, s, d) != 0 || memcmp(o.data + d + b.len, s + f, n - f) != 0)
			abort();
		size_t d2 = 0, f2 = 0;
		if (mh_castreg_bloc_trouver(o.data, o.len, &d2, &f2) != 0 || d2 != d ||
		    mh_castreg_bloc_ports(o.data + d2, f2 - d2) != (mh_ports)p)
			abort();
		mh_buf_free(&b);
		mh_buf_free(&o);
	}
}

static void muettes(const uint8_t *d, size_t n)
{
	static const char *const MP[] = {"A", "B", "C", ""};
	mh_muette m = {0};
	mh_muette_session v[4];
	mh_muette_coupe out[4];
	int64_t now = 0, dernier[4] = {-1, -1, -1, -1};
	for (size_t i = 0; i + 8 <= n; i += 8) {
		size_t k = d[i] % 5u;
		for (size_t j = 0; j < k; j++) {
			const uint8_t *x = d + i + 1 + j;
			v[j] = (mh_muette_session){.id = x[0] % 6u, .mp = MP[x[1] % 4u], .mpn = strlen(MP[x[1] % 4u]),
						   .rx = x[2] % 3u, .eligible = (x[1] & 0x80u) != 0};
		}
		now += d[i + 6] * 500;
		size_t nc = 0;
		if (mh_muette_tour(&m, v, k, now, 30000, (d[i + 7] & 1u) != 0, out, 4, &nc) != 0)
			continue;
		for (size_t c = 0; c < nc; c++) {
			bool el = false;
			size_t r = 4;
			for (size_t j = 0; j < k; j++)
				if (v[j].id == out[c].id && v[j].eligible && v[j].mpn) {
					el = true;
					for (size_t q = 0; q < 4; q++)
						if (!strcmp(MP[q], out[c].mp))
							r = q;
				}
			if (!el || r == 4 || (dernier[r] >= 0 && now - dernier[r] < MH_MUETTE_ECART_MS))
				abort();
			dernier[r] = now;
		}
	}
	mh_muette_free(&m);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	switch (data[0] % 4) {
	case 0: corps(s, n); break;
	case 1: garde(s, n); break;
	case 2: yaml(s, n); break;
	default: muettes(data + 1, n); break;
	}
	return 0;
}
