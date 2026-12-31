/* Nouveaux arcs après un saut d'un demi-cycle. */
#include <stdio.h>
#include <stdlib.h>

#include "vbs_plus/vp_veille.h"
#include "vp_scene.h"
#include "vp_voies.h"

enum reprise { PERTE, VERROU, TROU, ATTRIBUT, DEUX_ATTRIBUTS };

static ge_obs_signal *signal_de(const ge_epoch_obs *e, gc_sat sat, uint8_t bande)
{
    for (size_t i = 0; e && i < e->n_sats; i++) {
        if (gc_sat_cmp(e->sats[i].sat, sat) != 0) continue;
        for (size_t j = 0; j < e->sats[i].n_signals; j++)
            if (e->sats[i].signals[j].sig.band == bande) return &e->sats[i].signals[j];
    }
    return nullptr;
}

static gc_sat satellite(const ge_receiver_run *rx)
{
    gc_sat sat = {0};
    double el = 0.0;
    const ge_epoch_obs *obs = &rx->obs[160];
    for (size_t i = 0; i < obs->n_sats; i++) {
        gc_sat candidat = obs->sats[i].sat;
        if (candidat.sys != GC_GPS || !signal_de(obs, candidat, 1)) continue;
        for (size_t j = 0; j < rx->truth[160].n_sats; j++) {
            const ge_sat_truth *v = &rx->truth[160].sats[j];
            if (gc_sat_cmp(v->sat, candidat) == 0 && v->el > el) {
                sat = candidat;
                el = v->el;
            }
        }
    }
    return sat;
}

static int essai(vp_scene *s, enum reprise cause, const char *nom)
{
    vp_reglages_veille r;
    vp_reglages_veille_defaut(&r);
    double pos[1][3];
    ge_geodetic_to_ecef(s->recepteurs[2].marker, pos[0]);
    vp_veille *v = nullptr;
    if (vp_veille_creer(&v, &r, pos, 1, nullptr, 0) != GC_OK) return 1;
    const ge_receiver_run *rx = &s->run.receivers[2];
    gc_sat sat = satellite(rx);
    int echec = 1;
    size_t retour = cause == TROU || cause == ATTRIBUT ? 200 + (size_t)r.trou_max_s : 200;
    size_t entrees = 0, sorties = 0;
    size_t visibles_avant = 0, visibles_repris = 0, visibles_apres = 0;
    size_t quarantine_a_l_entree = 0, quarantine_au_retour = 0, quarantine_avant_sortie = 0;
    bool garde = cause == DEUX_ATTRIBUTS;
    size_t liberation = garde ? 247 : retour;
    bool faux_evenement = false;
    for (size_t k = 0; k < s->n; k++) {
        ge_epoch_obs *e = &rx->obs[k];
        ge_obs_signal *g = signal_de(e, sat, 1), *autre = signal_de(e, sat, 2);
        if (!g || !autre) goto fin;
        ge_obs_signal sauve = *g, sauve_autre = *autre;
        bool coupe = cause == TROU && k >= 200 && k < retour;
        g->has_lock = autre->has_lock = true;
        g->lock_ms = 1000 * (cause == VERROU && k >= retour ? k - retour : k + 30);
        autre->lock_ms = 1000 * (k == 180 ? 0 : k + 30);
        if (cause == PERTE && k == retour) g->slip = true;
        if ((k >= 160 && k < (cause == ATTRIBUT ? 200 : retour)) || k >= 240) g->phase += 0.5;
        if (coupe) g->has_phase = false;
        /* L'ancien signal disparaît et un autre attribut prend la même bande.
         * Le satellite reste retiré jusqu'au dépassement du délai de trou. */
        if (cause == ATTRIBUT && k >= 200) g->sig.attr = g->sig.attr == 'W' ? 'P' : 'W';
        ge_sat_obs *cible = (ge_sat_obs *)ge_epoch_obs_sat(e, sat);
        size_t rang_g = (size_t)(g - cible->signals), rang_autre = (size_t)(autre - cible->signals);
        bool coexistants = cause == DEUX_ATTRIBUTS && k >= 200;
        if (coexistants) {
            /* La veille lit le nouvel attribut en premier. L'ancien reste présent et décalé. */
            ge_obs_signal initial = *g;
            initial.phase = sauve.phase + (k < liberation ? 0.5 : 0.0);
            initial.slip = k == liberation;
            g->sig.attr = g->sig.attr == 'W' ? 'P' : 'W';
            if (ge_sat_obs_push(cible, &initial) != GC_OK) {
                *g = sauve;
                *autre = sauve_autre;
                goto fin;
            }
        }
        const ge_epoch_obs *obs[] = {e};
        int rc = vp_veille_epoque(v, rx->truth[k].t, obs, 1, &s->run.nav);
        if (coexistants) cible->n_signals--;
        cible->signals[rang_g] = sauve;
        cible->signals[rang_autre] = sauve_autre;
        if (rc != GC_OK) goto fin;

        size_t n;
        const vp_evenement *ev = vp_veille_evenements(v, &n);
        for (size_t i = 0; i < n; i++) {
            if (ev[i].cause != VP_CAUSE_DEMI_CYCLE || gc_sat_cmp(ev[i].sat, sat) != 0) continue;
            if (ev[i].kind == VP_EV_QUARANTAINE && (k == 160 || k == 240) && ev[i].bande == 1)
                entrees++;
            else if (ev[i].kind == VP_EV_LIBERE && k == liberation && ev[i].bande == 1 && ev[i].valeur_m == 0.0)
                sorties++;
            else
                faux_evenement = true;
        }
        if (k == 161) quarantine_a_l_entree = vp_veille_n_quarantaines(v);
        if (garde && k == liberation - 1) quarantine_avant_sortie = vp_veille_n_quarantaines(v);
        if (k == liberation + 1) quarantine_au_retour = vp_veille_n_quarantaines(v);
        bool visible = signal_de(vp_veille_propre(v, 0), sat, 1) != nullptr;
        if (k >= 160 && k < retour) visibles_avant += visible;
        if (k >= retour && k < 240) visibles_repris += visible;
        if (k >= 240) visibles_apres += visible;
    }
    size_t attendus = garde ? 0 : 240 - retour;
    echec = entrees != 2 || sorties != 1 || faux_evenement || visibles_avant != 0 ||
            visibles_repris != attendus || visibles_apres != 0 ||
            quarantine_a_l_entree != 1 || quarantine_au_retour != (garde ? 1u : 0u) ||
            (garde && quarantine_avant_sortie != 2);
    printf("%s %s (entrées %zu, sorties %zu, phase avant %zu, reprise %zu/%zu, après %zu, quarantaines %zu, %zu, %zu)\n",
           echec ? "ÉCHEC" : "ok", nom, entrees, sorties, visibles_avant, visibles_repris, attendus,
           visibles_apres, quarantine_a_l_entree, quarantine_avant_sortie, quarantine_au_retour);
fin:
    vp_veille_liberer(v);
    return echec;
}

/* Les six attributs GPS L1 des tables MSM restent présents pendant les changements
 * d'ordre. Chacun prend son propre décalage, puis chacun retrouve son verrou. */
static int six_attributs(vp_scene *s)
{
    const char attrs[] = "CPWSLX";
    const ge_receiver_run *rx = &s->run.receivers[2];
    gc_sat sat = satellite(rx);
    vp_reglages_veille r;
    vp_reglages_veille_defaut(&r);
    r.sauts_fenetre_s = 1.0; /* isoler le compteur de demi-cycles de celui des sauts répétés */
    double pos[1][3];
    ge_geodetic_to_ecef(s->recepteurs[2].marker, pos[0]);
    vp_veille *v = nullptr;
    if (vp_veille_creer(&v, &r, pos, 1, nullptr, 0) != GC_OK) return 1;
    int echec = 1;
    for (size_t t = 0; t < 235; t++) {
        const ge_epoch_obs *e = &rx->obs[t];
        ge_sat_obs *cible = (ge_sat_obs *)ge_epoch_obs_sat(e, sat);
        ge_obs_signal *g = signal_de(e, sat, 1);
        if (!g) goto fin;
        size_t rang = (size_t)(g - cible->signals), n = cible->n_signals;
        ge_obs_signal initial = *g;
        size_t premier = t < 160 ? 0 : (t - 160) / 10;
        if (premier > 5) premier = 5;
        int rc = GC_OK;
        for (size_t i = 0; i < 6; i++) {
            size_t j = (premier + i) % 6;
            ge_obs_signal x = initial;
            x.sig.attr = (uint32_t)attrs[j];
            if (t >= 165 + 10 * j && t < 225 + j) x.phase += 0.5;
            x.slip = t == 225 + j;
            if (!i) *g = x;
            else if ((rc = ge_sat_obs_push(cible, &x)) != GC_OK) break;
        }
        const ge_epoch_obs *obs[] = {e};
        if (rc == GC_OK) rc = vp_veille_epoque(v, rx->truth[t].t, obs, 1, &s->run.nav);
        cible->n_signals = n;
        cible->signals[rang] = initial;
        if (rc != GC_OK) goto fin;
        size_t attendus = t < 165 ? 0 : t < 215 ? 1 + (t - 165) / 10 : t < 225 ? 6 : t < 230 ? 230 - t : 0;
        size_t compte = vp_veille_n_quarantaines(v);
        if (compte != attendus || (attendus && signal_de(vp_veille_propre(v, 0), sat, 1))) {
            printf("à %zu s, %zu retraits au lieu de %zu\n", t, compte, attendus);
            goto fin;
        }
    }
    echec = 0;
fin:
    printf("%s six attributs GPS L1\n", echec ? "ÉCHEC" : "ok");
    vp_veille_liberer(v);
    return echec;
}

int main(void)
{
    vp_scene *s = malloc(sizeof *s);
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 5201, .duree_s = 255,
                          .distances_km = {5.0}, .n_rovers = 1, .facteur = 1.0};
    if (!s || vp_scene_creer(&r, s) != GC_OK) {
        free(s);
        return EXIT_FAILURE;
    }
    int echecs = 0;
    echecs += essai(s, PERTE, "perte déclarée");
    echecs += essai(s, VERROU, "recul du verrou");
    echecs += essai(s, TROU, "trou de phase sur la seule bande");
    echecs += essai(s, ATTRIBUT, "autre attribut sur la même bande");
    echecs += essai(s, DEUX_ATTRIBUTS, "demi-cycles sur deux attributs coexistants");
    echecs += six_attributs(s);
    vp_scene_liberer(s);
    free(s);
    return echecs ? EXIT_FAILURE : EXIT_SUCCESS;
}
