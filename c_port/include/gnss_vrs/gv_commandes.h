/* Commandes de l'exécutable gnss-vrs (port de crates/gnss-vrs/src/bin/gnss-vrs.rs et des
 * fonctions `lancer` des modules) : chacune lit ses arguments (après le nom de la commande),
 * écrit sur la sortie standard et la sortie d'erreur exactement ce qu'écrit le Rust, et rend le
 * code de sortie du processus (`ExitCode`). */
#ifndef GV_COMMANDES_H
#define GV_COMMANDES_H

#include <stddef.h>

/* `ligne::lancer` : diagnostic d'une ligne de base. 0 ou 1. */
int gv_ligne_lancer(size_t argc, char *const *argv);
/* `humide::lancer` : sonde du retard humide par station. 0 ou 1. */
int gv_humide_lancer(size_t argc, char *const *argv);
/* `preuve::lancer` : banc « une station retirée ». 0 ou 1. */
int gv_preuve_lancer(size_t argc, char *const *argv);

/* `repetition::lancer` : répétition du temps réel (rejeu, reseau, jumeau, mobile, position,
 * fusionner, fabrique). 0, 1, ou 75 (relance après une coupure). */
int gv_repetition_lancer(size_t argc, char *const *argv);
/* `tuiles::banc::lancer` : fabrique, parcours, charge. 0 ou 1. */
int gv_tuiles_banc_lancer(size_t argc, char *const *argv);

#endif
