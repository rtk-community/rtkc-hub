/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Banc WebAssembly : moteur wasm3. wasm3 n'a pas de plafond d'instructions : il appelle
 * seulement m3_Yield() (symbole faible, remplacé ici) à chaque appel de fonction, jamais dans
 * une boucle. Le seul plafond possible sans instrumenter le module est donc un nombre d'appels
 * de fonction par appel de l'hôte. Le plafond de mémoire passe par un champ interne
 * (IM3Runtime->memoryLimit, déclaré dans m3_env.h, pas dans l'interface publique wasm3.h).
 */
#include "moteur.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "m3_env.h"
#include "wasm3.h"

struct module {
	uint8_t *octets;
	size_t n;
};

struct instance {
	IM3Runtime rt;
	int32_t appels;
};

static IM3Environment environnement;
static _Thread_local int64_t appels_restants = -1;
static const char trop_d_appels[] = "plafond d'appels de fonction atteint";

/* Remplace le m3_Yield faible de wasm3 : appelé à chaque appel de fonction du module. */
M3Result m3_Yield(void) /* nodiscard: non, déclarée par wasm3.h */
{
	if (appels_restants < 0)
		return m3Err_none;
	if (appels_restants == 0)
		return trop_d_appels;
	appels_restants--;
	return m3Err_none;
}

[[nodiscard]] const char *moteur_nom(void)
{
	return "wasm3";
}

[[nodiscard]] const char *moteur_plafond(void)
{
	return "appels de fonction seulement (m3_Yield), rien dans les boucles";
}

[[nodiscard]] int moteur_borne_le_temps(void)
{
	return 0;
}

[[nodiscard]] int moteur_demarrer(void)
{
	environnement = m3_NewEnvironment();
	return environnement != NULL ? 0 : -1;
}

void moteur_arreter(void)
{
	m3_FreeEnvironment(environnement);
	environnement = NULL;
}

[[nodiscard]] struct module *module_charger(const uint8_t *octets, size_t n, char *err, size_t nerr)
{
	if (n > UINT32_MAX) {
		snprintf(err, nerr, "module trop grand");
		return NULL;
	}
	/* wasm3 lit le module à l'instanciation : un module par moteur d'exécution. On valide
	 * quand même ici, une fois, pour refuser tôt un module malformé. */
	IM3Module essai = NULL;
	M3Result r = m3_ParseModule(environnement, &essai, octets, (uint32_t)n);
	if (r != m3Err_none) {
		snprintf(err, nerr, "%s", r);
		return NULL;
	}
	m3_FreeModule(essai);
	struct module *m = calloc(1, sizeof *m);
	if (m == NULL || (m->octets = malloc(n > 0 ? n : 1)) == NULL) {
		free(m);
		snprintf(err, nerr, "mémoire");
		return NULL;
	}
	memcpy(m->octets, octets, n);
	m->n = n;
	return m;
}

void module_liberer(struct module *m)
{
	if (m == NULL)
		return;
	free(m->octets);
	free(m);
}

[[nodiscard]] struct instance *instance_creer(struct module *m, const struct bornes *b, char *err, size_t nerr)
{
	struct instance *i = calloc(1, sizeof *i);
	if (i == NULL) {
		snprintf(err, nerr, "mémoire");
		return NULL;
	}
	i->rt = m3_NewRuntime(environnement, b->pile, NULL);
	if (i->rt == NULL) {
		snprintf(err, nerr, "mémoire (moteur d'exécution)");
		free(i);
		return NULL;
	}
	i->rt->memoryLimit = b->pages_max * 65536u;
	IM3Module mod = NULL;
	M3Result r = m3_ParseModule(environnement, &mod, m->octets, (uint32_t)m->n);
	if (r == m3Err_none) {
		r = m3_LoadModule(i->rt, mod);
		if (r != m3Err_none)
			m3_FreeModule(mod);
	}
	if (r != m3Err_none) {
		snprintf(err, nerr, "%s", r);
		m3_FreeRuntime(i->rt);
		free(i);
		return NULL;
	}
	i->appels = b->instructions;
	return i;
}

void instance_liberer(struct instance *i)
{
	if (i == NULL)
		return;
	m3_FreeRuntime(i->rt);
	free(i);
}

void instance_regler_plafond(struct instance *i, int32_t plafond)
{
	i->appels = plafond;
}

[[nodiscard]] struct fonction *instance_fonction(struct instance *i, const char *nom)
{
	IM3Function f = NULL;
	if (m3_FindFunction(&f, i->rt, nom) != m3Err_none)
		return NULL;
	return (struct fonction *)f;
}

[[nodiscard]] int instance_appeler(struct instance *i, struct fonction *f, int nargs, const int32_t *args, int32_t *resultat,
		     char *err, size_t nerr)
{
	IM3Function g = (IM3Function)f;
	const void *a[3];
	if (nargs < 0 || nargs > 3 || (uint32_t)nargs != m3_GetArgCount(g) || m3_GetRetCount(g) != 1) {
		snprintf(err, nerr, "signature inattendue");
		return -1;
	}
	for (int k = 0; k < nargs; k++)
		a[k] = &args[k];
	appels_restants = i->appels > 0 ? i->appels : -1;
	M3Result r = m3_Call(g, (uint32_t)nargs, a);
	appels_restants = -1;
	if (r != m3Err_none) {
		snprintf(err, nerr, "%s", r);
		m3_ResetErrorInfo(i->rt);
		return -1;
	}
	int32_t v = 0;
	const void *res[1] = { &v };
	r = m3_GetResults(g, 1, res);
	if (r != m3Err_none) {
		snprintf(err, nerr, "%s", r);
		return -1;
	}
	*resultat = v;
	return 0;
}

[[nodiscard]] uint8_t *instance_adresse(struct instance *i, uint32_t decalage, uint32_t n)
{
	uint32_t taille = 0;
	uint8_t *base = m3_GetMemory(i->rt, &taille, 0);
	if (base == NULL || decalage > taille || n > taille - decalage)
		return NULL;
	return base + decalage;
}
