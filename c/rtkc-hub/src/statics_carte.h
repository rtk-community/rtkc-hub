/*
 * Carte de couverture VBS : Apache ECharts (vendor/echarts/) et fonds de carte (geo/), servis par
 * le hub C SEULEMENT (différence voulue avec le hub Rust, décision du 02/12/2026 : aucune fonction
 * nouvelle en Rust ; le hub Rust répond 404 et la page garde l'ancienne carte).
 *
 * Fichiers lus une fois au démarrage, depuis MH_STATIC_DIR, comme les autres fichiers statiques :
 * contenu fixé pour la vie du programme, aucun chemin construit à partir d'une requête (on cherche
 * le nom demandé dans une liste en mémoire). Liste fermée : les cinq fichiers d'ECharts, et
 * geo/index.json avec les fichiers qu'il nomme, chacun contrôlé par sa taille et son empreinte
 * SHA-256 (celles de l'index). Absents (dossier vendor/echarts ou geo/index.json) : ce groupe est
 * coupé (404), le hub démarre. Présents mais incomplets ou altérés : le hub ne démarre pas.
 */
#ifndef MH_STATICS_CARTE_H
#define MH_STATICS_CARTE_H

#include <stddef.h>

#include "compat.h"

/* MH_CARTE_MAPLIBRE : MapLibre GL JS (vendor/maplibre/), fond de carte OpenFreeMap des cartes de
 * Vigie (fond_carte.h) ; liste fermée de ses quatre fichiers, comme ECharts. */
typedef enum { MH_CARTE_ECHARTS, MH_CARTE_GEO, MH_CARTE_MAPLIBRE, MH_CARTE_NGROUPES } mh_carte_groupe;

typedef struct {
	char *name;       /* nom sous le groupe (« echarts.min.js », « pays/FRA.json ») */
	char *data;
	size_t len;
	const char *mime;
} mh_carte_file;

/* 0 (groupes absents compris), ou -1 et le message. `static_dir` : MH_STATIC_DIR. */
NODISCARD int mh_carte_load(const char *static_dir, char *err, size_t el);
void mh_carte_free(void);
/* Fichier du groupe dont le nom (déjà décodé) est exactement name[0..n), ou nullptr. */
const mh_carte_file *mh_carte_find(mh_carte_groupe g, const char *name, size_t n);
/* Numéro de chargement : change à chaque mh_carte_load et mh_carte_free (pour invalider ce qui a
 * été déduit des fichiers, voir bases_lieux.h). */
unsigned long mh_carte_generation(void);
/* Nombre de fichiers chargés dans le groupe (0 : groupe coupé). */
size_t mh_carte_count(mh_carte_groupe g);
/* Nom acceptable dans geo/index.json : [A-Za-z0-9_-] et « / » « . », relatif, sans « .. » ni
 * « // », fini par « .json », 96 octets au plus, autre que « index.json ». Fonction pure. */
bool mh_carte_geo_name_ok(const char *s);

#endif
