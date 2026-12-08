/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
/*
 * Interface commune aux moteurs WebAssembly essayés par le banc de choix
 * (docs/extensions/wasm-moteur.md). Une mise en œuvre par moteur : moteur_wamr.c,
 * moteur_wasm3.c, et moteur_natif.c (référence : les modules compilés en natif, sans bac à
 * sable). Rien de ceci n'entre dans le caster.
 */
#ifndef BANC_WASM_MOTEUR_H
#define BANC_WASM_MOTEUR_H

#include <stddef.h>
#include <stdint.h>

/* Bornes d'une instance. */
struct bornes {
	uint32_t pages_max;      /* pages de 64 Kio de mémoire linéaire, au plus */
	uint32_t pile;           /* octets de pile du moteur pour cette instance */
	int32_t instructions;    /* plafond par appel (0 : aucun) ; wasm3 : appels de fonction */
};

struct module;
struct instance;
struct fonction;

/* Nom du moteur et de sa variante (pour les tableaux). */
[[nodiscard]] const char *moteur_nom(void);
/* Comment le moteur borne le temps d'un appel (texte court). */
[[nodiscard]] const char *moteur_plafond(void);
/* 1 si le moteur promet d'arrêter tout appel trop long (boucle sans fin comprise) : le banc
 * échoue alors si un module n'est pas arrêté ; 0 sinon (le banc le montre, sans échouer). */
[[nodiscard]] int moteur_borne_le_temps(void);
[[nodiscard]] int moteur_demarrer(void);
void moteur_arreter(void);

/* Lit et valide le module (copie des octets gardée par le module). NULL et message en cas
 * de refus. */
[[nodiscard]] struct module *module_charger(const uint8_t *octets, size_t n, char *err, size_t nerr);
void module_liberer(struct module *m);

[[nodiscard]] struct instance *instance_creer(struct module *m, const struct bornes *b, char *err,
					      size_t nerr);
void instance_liberer(struct instance *i);

/* Change le plafond par appel (même sens que bornes.instructions). */
void instance_regler_plafond(struct instance *i, int32_t plafond);

/* Fonction exportée, ou NULL. */
[[nodiscard]] struct fonction *instance_fonction(struct instance *i, const char *nom);
/* Appel avec 0 à 3 arguments i32 et un résultat i32 ; 0 si l'appel s'est terminé, -1 si le
 * module a été arrêté (piège, plafond), avec le message dans err. */
[[nodiscard]] int instance_appeler(struct instance *i, struct fonction *f, int nargs, const int32_t *args,
				   int32_t *resultat, char *err, size_t nerr);
/* Adresse dans l'hôte de [decalage, decalage + n) dans la mémoire du module, ou NULL si
 * hors de sa mémoire. */
[[nodiscard]] uint8_t *instance_adresse(struct instance *i, uint32_t decalage, uint32_t n);

#endif
