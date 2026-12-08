/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Banc WebAssembly : moteur WAMR (interprète seulement ; voir docs/extensions/wasm-moteur.md
 * pour les options de construction). Plafond d'instructions par appel :
 * wasm_runtime_set_instruction_count_limit (option WAMR_BUILD_INSTRUCTION_METERING).
 */
#include "moteur.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wasm_export.h"

#ifndef VARIANTE_WAMR
#define VARIANTE_WAMR "wamr"
#endif

struct module {
	uint8_t *octets;
	wasm_module_t m;
};

struct instance {
	wasm_module_inst_t inst;
	wasm_exec_env_t env;
	int32_t instructions;
};

[[nodiscard]] const char *moteur_nom(void)
{
	return VARIANTE_WAMR;
}

[[nodiscard]] const char *moteur_plafond(void)
{
#ifdef WAMR_SANS_COMPTEUR
	return "aucun (construit sans compteur d'instructions)";
#else
	return "instructions comptées par l'interprète";
#endif
}

[[nodiscard]] int moteur_borne_le_temps(void)
{
#ifdef WAMR_SANS_COMPTEUR
	return 0;
#else
	return 1;
#endif
}

[[nodiscard]] int moteur_demarrer(void)
{
	RuntimeInitArgs a;
	memset(&a, 0, sizeof a);
	a.mem_alloc_type = Alloc_With_System_Allocator;
	if (!wasm_runtime_full_init(&a))
		return -1;
	wasm_runtime_set_log_level(WASM_LOG_LEVEL_FATAL);
	return 0;
}

void moteur_arreter(void)
{
	wasm_runtime_destroy();
}

[[nodiscard]] struct module *module_charger(const uint8_t *octets, size_t n, char *err, size_t nerr)
{
	if (n > UINT32_MAX) {
		snprintf(err, nerr, "module trop grand");
		return NULL;
	}
	struct module *m = calloc(1, sizeof *m);
	if (m == NULL || (m->octets = malloc(n > 0 ? n : 1)) == NULL) {
		free(m);
		snprintf(err, nerr, "mémoire");
		return NULL;
	}
	memcpy(m->octets, octets, n);
	char e[128] = "";
	m->m = wasm_runtime_load(m->octets, (uint32_t)n, e, sizeof e);
	if (m->m == NULL) {
		snprintf(err, nerr, "%s", e);
		free(m->octets);
		free(m);
		return NULL;
	}
	return m;
}

void module_liberer(struct module *m)
{
	if (m == NULL)
		return;
	wasm_runtime_unload(m->m);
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
	InstantiationArgs a;
	memset(&a, 0, sizeof a);
	a.default_stack_size = b->pile;
	a.host_managed_heap_size = 0;
	a.max_memory_pages = b->pages_max;
	char e[128] = "";
	i->inst = wasm_runtime_instantiate_ex(m->m, &a, e, sizeof e);
	if (i->inst == NULL) {
		snprintf(err, nerr, "%s", e);
		free(i);
		return NULL;
	}
	i->env = wasm_runtime_create_exec_env(i->inst, b->pile);
	if (i->env == NULL) {
		snprintf(err, nerr, "environnement d'exécution");
		wasm_runtime_deinstantiate(i->inst);
		free(i);
		return NULL;
	}
	i->instructions = b->instructions;
	return i;
}

void instance_liberer(struct instance *i)
{
	if (i == NULL)
		return;
	wasm_runtime_destroy_exec_env(i->env);
	wasm_runtime_deinstantiate(i->inst);
	free(i);
}

void instance_regler_plafond(struct instance *i, int32_t plafond)
{
	i->instructions = plafond;
}

[[nodiscard]] struct fonction *instance_fonction(struct instance *i, const char *nom)
{
	return (struct fonction *)wasm_runtime_lookup_function(i->inst, nom);
}

[[nodiscard]] int instance_appeler(struct instance *i, struct fonction *f, int nargs, const int32_t *args, int32_t *resultat,
		     char *err, size_t nerr)
{
	wasm_val_t a[3];
	wasm_val_t r[1];
	if (nargs < 0 || nargs > 3) {
		snprintf(err, nerr, "trop d'arguments");
		return -1;
	}
	for (int k = 0; k < nargs; k++) {
		a[k].kind = WASM_I32;
		a[k].of.i32 = args[k];
	}
	r[0].kind = WASM_I32;
	r[0].of.i32 = 0;
#ifndef WAMR_SANS_COMPTEUR
	wasm_runtime_set_instruction_count_limit(i->env, i->instructions > 0 ? i->instructions : -1);
#endif
	if (!wasm_runtime_call_wasm_a(i->env, (wasm_function_inst_t)f, 1, r, (uint32_t)nargs, a)) {
		const char *x = wasm_runtime_get_exception(i->inst);
		snprintf(err, nerr, "%s", x != NULL ? x : "erreur sans message");
		wasm_runtime_clear_exception(i->inst);
		return -1;
	}
	*resultat = r[0].of.i32;
	return 0;
}

[[nodiscard]] uint8_t *instance_adresse(struct instance *i, uint32_t decalage, uint32_t n)
{
	if (!wasm_runtime_validate_app_addr(i->inst, decalage, n)) {
		wasm_runtime_clear_exception(i->inst);
		return NULL;
	}
	return wasm_runtime_addr_app_to_native(i->inst, decalage);
}
