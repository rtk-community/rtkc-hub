/* Exécutable gnss-vrs : port de crates/gnss-vrs/src/bin/gnss-vrs.rs (mêmes commandes, mêmes
 * options, mêmes sorties).
 *
 * Comme tout exécutable Rust, SIGPIPE est ignoré au démarrage : une écriture sur une connexion
 * fermée rend EPIPE, dit sur la sortie d'erreur. */
#define _POSIX_C_SOURCE 200809L
#include <event2/event.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rs.h"
#include "gnss_vrs/gv_commandes.h"
#include "gnss_vrs/gv_ecoute.h"
#include "gnss_vrs/gv_etat.h"
#include "gnss_vrs/gv_service.h"

static const char USAGE[] =
    "usage : gnss-vrs ecoute|simule ADRESSE [--etat-service FICHIER [--etat-cadence-s S]] | gnss-vrs preuve --reseau "
    "NOM --jour AAAA-JJJ --donnees DOSSIER | gnss-vrs repetition rejeu|reseau|mobile --cle valeur… | gnss-vrs tuiles "
    "fabrique|parcours|charge --cle valeur…\n";

/* SIGTERM, SIGINT : la boucle s'arrête, tout est libéré, puis le signal est relevé avec sa
 * disposition par défaut (même fin, vue du parent, qu'un processus Rust tué). */
static int SIGNAL_RECU = 0;
static void sur_signal(evutil_socket_t sig, short what, void *arg)
{
    (void)what;
    SIGNAL_RECU = (int)sig;
    event_base_loopbreak(arg);
}

/* L'écrivain de l'état du moteur (fil de `ecouter_avec_etat`) : une fois par seconde au plus,
 * toutes les `--etat-cadence-s` secondes. */
typedef struct {
    gv_ecrivain *ecrivain;
    gv_registre *registre;
    gv_suivi *suivi;
    const gv_memoire *mem;
} etat_ctx;

static void etat_passage(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    etat_ctx *c = arg;
    if (!gv_ecrivain_du(c->ecrivain, "")) return;
    gv_rover_vu *rv;
    size_t n;
    if (gv_registre_rovers(c->registre, &rv, &n) != GC_OK) return;
    gv_etat_reseau e;
    if (gv_etat_de_la_memoire(c->mem, rv, n, c->suivi, &e) == GC_OK) (void)gv_ecrivain_ecrire(c->ecrivain, &e, "");
    free(rv);
}

static int ecouter(const char *adresse, const gv_memoire *mem, gv_ecrivain *ecrivain)
{
    etat_ctx ec = {ecrivain, nullptr, nullptr, mem};
    gv_serveur_rappels rap;
    if (ecrivain) {
        if (gv_registre_nouveau(mem, &ec.registre) != GC_OK) {
            fprintf(stderr, "gnss-vrs : mémoire insuffisante\n");
            return 1;
        }
        rap = gv_registre_rappels(ec.registre);
    }
    gv_serveur *s;
    ge_string err = {0};
    int rc = gv_serveur_nouveau(adresse, mem, ecrivain ? &rap : nullptr, &s, &err);
    if (rc != GC_OK) {
        fprintf(stderr, "gnss-vrs : %.*s\n", (int)err.len, rc == GC_ERR_DOMAIN && err.s ? err.s : "mémoire insuffisante");
        ge_string_free(&err);
        gv_registre_free(ec.registre);
        return 1;
    }
    ge_string a;
    if (gv_serveur_adresse(s, &a) == GC_OK) {
        fprintf(stderr, "gnss-vrs écoute sur %.*s\n", (int)a.len, a.s);
        ge_string_free(&a);
    }
    struct event_base *base = gv_serveur_base(s);
    struct event *minuterie = nullptr;
    if (ecrivain) {
        fprintf(stderr, "gnss-vrs : état du moteur dans %s, toutes les %llu s\n", gv_ecrivain_chemin(ecrivain),
                (unsigned long long)gv_ecrivain_cadence_s(ecrivain));
        if (gv_suivi_nouveau(&ec.suivi) == GC_OK) {
            etat_passage(-1, 0, &ec);
            minuterie = event_new(base, -1, EV_PERSIST, etat_passage, &ec);
            struct timeval un = {1, 0};
            if (minuterie) event_add(minuterie, &un);
        }
    }
    struct event *st = evsignal_new(base, SIGTERM, sur_signal, base);
    struct event *si = evsignal_new(base, SIGINT, sur_signal, base);
    if (st) event_add(st, nullptr);
    if (si) event_add(si, nullptr);
    rc = gv_serveur_tourner(s);
    if (st) event_free(st);
    if (si) event_free(si);
    if (minuterie) event_free(minuterie);
    gv_serveur_free(s);
    gv_suivi_free(ec.suivi);
    gv_registre_free(ec.registre);
    return rc == GC_OK ? 0 : 1;
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    const char *commande = argc > 1 ? argv[1] : nullptr;
    size_t reste = argc > 2 ? (size_t)argc - 2 : 0;
    char *const *args = argv + 2;
    if (commande && strcmp(commande, "preuve") == 0) return gv_preuve_lancer(reste, args);
    if (commande && strcmp(commande, "ligne") == 0) return gv_ligne_lancer(reste, args);
    if (commande && strcmp(commande, "humide") == 0) return gv_humide_lancer(reste, args);
    if (commande && strcmp(commande, "repetition") == 0) return gv_repetition_lancer(reste, args);
    if (commande && strcmp(commande, "tuiles") == 0) return gv_tuiles_banc_lancer(reste, args);
    const char *adresse = argc > 2 ? argv[2] : nullptr;
    int na = argc > 3 ? argc - 3 : 0;
    gv_ecrivain *ecrivain = nullptr;
    ge_string err = {0};
    int rc = gv_ecrivain_lire_ligne((size_t)na, argv + 3, &ecrivain, &err);
    if (rc == GC_ERR_DOMAIN || rc == GC_ERR_NOMEM) {
        fprintf(stderr, "gnss-vrs : %.*s\n", (int)err.len, rc == GC_ERR_DOMAIN && err.s ? err.s : "mémoire insuffisante");
        ge_string_free(&err);
        return 2;
    }
    if (commande && adresse && strcmp(commande, "ecoute") == 0) {
        fprintf(stderr, "mémoire vide : toute position répond 404, règle VIDE. vbsd n'est pas remplacé.\n");
        int r = ecouter(adresse, nullptr, ecrivain);
        gv_ecrivain_free(ecrivain);
        if (SIGNAL_RECU) signal(SIGNAL_RECU, SIG_DFL), raise(SIGNAL_RECU);
        return r;
    }
    if (commande && adresse && strcmp(commande, "simule") == 0) {
        gv_exemple ex;
        rc = gv_reseau_triangle(&ex);
        if (rc != GC_OK) {
            fprintf(stderr, "le triangle simulé n'a rien pu servir\n");
            gv_ecrivain_free(ecrivain);
            return 1;
        }
        char la[64], lo[64];
        gc_fmt_fixed(la, sizeof la, ex.lat_deg, 5, 0, false);
        gc_fmt_fixed(lo, sizeof lo, ex.lon_deg, 5, 0, false);
        fprintf(stderr, "triangle simulé, rover de démonstration %s %s. vbsd n'est pas remplacé.\n", la, lo);
        int r = ecouter(adresse, &ex.memoire, ecrivain);
        gv_ecrivain_free(ecrivain);
        gv_exemple_free(&ex);
        if (SIGNAL_RECU) signal(SIGNAL_RECU, SIG_DFL), raise(SIGNAL_RECU);
        return r;
    }
    gv_ecrivain_free(ecrivain);
    fputs(USAGE, stderr);
    return 2;
}
