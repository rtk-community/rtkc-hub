/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef MH_VBS_RUNTIME_H
#define MH_VBS_RUNTIME_H
#include <jansson.h>
#include <stddef.h>

int mh_vbs_manifest(const char *cache, size_t nc, const char *coords, size_t nx, char out[512]);
json_t *mh_vbs_runtime(bool enabled, bool executable, const char *bin, const char *dir, double now);
/* État du moteur dit par le lanceur fourni (deploy/vbsd/entrypoint.sh, moteur-etat.json, dans le dossier du chemin `bin`),
 * que le VBS soit allumé ou non : « absent » (pas de programme), « unknown » (lanceur qui ne l'écrit pas),
 * « invalid », « silent » (lanceur arrêté, ou muet depuis plus de MH_VBS_LANCEUR_S), puis « off »,
 * « waiting » (références pas encore publiées), « starting », « running », « failed ». */
#define MH_VBS_LANCEUR_S 60.0
json_t *mh_vbs_engine(bool executable, const char *bin, double now);
/* Adresse et départ du dernier conteneur du moteur, en une ligne de commentaire YAML « # … » sans fin de
 * ligne, pour que le bloc du caster change avec lui ; chaîne vide si le lanceur ne les donne pas. */
void mh_vbs_engine_mark(const char *bin, char out[256]);
#endif
