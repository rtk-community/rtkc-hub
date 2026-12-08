/* Écoute du service au contrat du caster (`ecouter_avec_etat`, `traiter_inscrit` de
 * crates/gnss-vrs/src/service.rs), sur une event_base libevent. Le Rust a un fil par
 * connexion ; ici une seule boucle d'événements sert toutes les connexions, avec les mêmes
 * lectures (1 024 octets au plus par lecture), les mêmes délais (2 s par lecture de l'en-tête,
 * 200 ms pour la GGA suivante) et les mêmes octets écrits. */
#ifndef GV_ECOUTE_H
#define GV_ECOUTE_H

#include <stdint.h>

#include "gnss_vrs/gv_service.h"

struct event_base;

/* Inscription des rovers servis (registre de l'état du moteur) : facultative. `inscrire` rend un
 * numéro de session non nul, rappelé par `modifier` (nouvelle tuile) et `desinscrire`
 * (fin de la connexion). */
typedef struct {
    void *ctx;
    uint64_t (*inscrire)(void *ctx, const gv_reponse *rep);
    void (*modifier)(void *ctx, uint64_t session, const gv_reponse *rep);
    void (*desinscrire)(void *ctx, uint64_t session);
} gv_serveur_rappels;

typedef struct gv_serveur gv_serveur;
/* `TcpListener::bind(adresse)` (adresse numérique, ou hôte:port résolu par evdns) : GC_OK,
 * GC_ERR_DOMAIN (*err : texte de l'erreur Rust, à libérer), GC_ERR_NOMEM, GC_ERR_NULL.
 * `mem` nul : toute position répond 404, règle VIDE. `mem` et `rappels->ctx` empruntés. */
[[nodiscard]] int gv_serveur_nouveau(const char *adresse, const gv_memoire *mem, const gv_serveur_rappels *rappels,
                                     gv_serveur **out, ge_string *err);
/* `local_addr()` : « 127.0.0.1:2102 », « [::1]:2102 ». */
[[nodiscard]] int gv_serveur_adresse(const gv_serveur *s, ge_string *out);
/* La boucle d'événements (pour y ajouter une minuterie). */
struct event_base *gv_serveur_base(gv_serveur *s);
/* Fait tourner la boucle (ne revient que si on l'arrête). */
[[nodiscard]] int gv_serveur_tourner(gv_serveur *s);
void gv_serveur_free(gv_serveur *s);

#endif
