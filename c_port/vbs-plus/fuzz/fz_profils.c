/* Fuzz des entrées nouvelles de la mission « trois constellations » : constellations en lettres, liste de profils,
 * rover d'une scène réelle (« NOM:PROFIL »). Aucune ne doit lire hors du texte ni rendre un masque hors domaine. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "vp_scene.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char *texte = malloc(size + 1);
    if (!texte) return 0;
    memcpy(texte, data, size);
    texte[size] = '\0';
    unsigned masque = 0;
    if (vp_sys_lire(texte, &masque) == GC_OK) {
        if (masque == 0 || (masque & ~VP_SYS_TOUT)) abort();
        char nom[8];
        vp_sys_nom(masque, nom);
        unsigned relu = 0;
        if (vp_sys_lire(nom, &relu) != GC_OK || relu != masque) abort();
    }
    unsigned profils[VP_MAX_PROFILS];
    size_t n = 0;
    if (vp_profils_lire(texte, profils, &n) == GC_OK) {
        if (n == 0 || n > VP_MAX_PROFILS) abort();
        for (size_t k = 0; k < n; k++)
            if (profils[k] == 0 || (profils[k] & ~VP_SYS_TOUT)) abort();
    }
    /* Un rover : le premier mot d'une liste à virgules, comme la ligne de commande le découpe. */
    size_t w = strcspn(texte, ",");
    char station[5];
    unsigned profil = 0;
    if (vp_rover_lire(texte, w, station, &profil) == GC_OK) {
        if (strlen(station) != 4 || (profil & ~VP_SYS_TOUT)) abort();
    }
    free(texte);
    return 0;
}
