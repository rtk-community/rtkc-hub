/* Essais propres au C de la fabrication VBS+ (vp_fabrique) et du niveau commun des ambiguïtés
 * (vp_niveau), sur les scènes simulées du banc. */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_synthese.h"
#include "gnss_vrs/gv_tropo.h"
#include "vbs_plus/vp_tropo.h"
#include "vbs_plus/vp_champ.h"
#include "vbs_plus/vp_fabrique.h"
#include "vbs_plus/vp_niveau.h"
#include "vp_scene.h"

static int echecs, essais;
#define VERIFIER(cond)                                                                 \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "  échec %s:%d : %s\n", __FILE__, __LINE__, #cond);       \
            echecs++;                                                                  \
        }                                                                              \
    } while (0)
#define ESSAI(nom)                         \
    do {                                   \
        int avant = echecs;                \
        essais++;                          \
        nom();                             \
        printf("%s %s\n", avant == echecs ? "ok   " : "ÉCHEC", #nom); \
    } while (0)

/* Un réseau du banc porté jusqu'à une époque : scène, cœur réseau, coordonnées planes. */
typedef struct {
    vp_scene *s;
    ge_net_core core;
    bool has_core;
    double reperes[VP_N_BASES][3], coords[2 * VP_N_BASES];
    gv_plan plan;
    ge_net_epoch ep;
    bool has_ep;
    size_t k; /* rang de la dernière époque traitée */
    const ge_epoch_obs *bases[VP_N_BASES];
} reseau;

static void reseau_fermer(reseau *r)
{
    if (r->has_ep) ge_net_epoch_free(&r->ep);
    if (r->has_core) ge_net_core_free(&r->core);
    if (r->s) vp_scene_liberer(r->s);
    free(r->s);
    memset(r, 0, sizeof *r);
}

/* Avance le cœur d'une époque (les bases `muettes[q]` se taisent). */
static bool reseau_avancer(reseau *r, const bool *muettes)
{
    if (r->has_ep) ge_net_epoch_free(&r->ep);
    r->has_ep = false;
    r->k++;
    if (r->k >= r->s->n) return false;
    for (size_t q = 0; q < VP_N_BASES; q++) r->bases[q] = muettes && muettes[q] ? nullptr : vp_scene_base(r->s, q, r->k);
    if (ge_net_core_process(&r->core, r->s->run.receivers[0].truth[r->k].t, r->bases, VP_N_BASES, &r->s->run.nav, &r->ep) != GC_OK)
        return false;
    r->has_ep = true;
    return true;
}

static bool reseau_ouvrir_avec(reseau *r, const vp_reglages_scene *rs, size_t jusqu_a)
{
    memset(r, 0, sizeof *r);
    r->s = malloc(sizeof *r->s);
    if (!r->s) return false;
    if (vp_scene_creer(rs, r->s) != GC_OK) {
        free(r->s);
        r->s = nullptr;
        return false;
    }
    ge_net_station st[VP_N_BASES];
    for (size_t k = 0; k < VP_N_BASES; k++) {
        ge_geodetic_to_ecef(r->s->recepteurs[k].marker, r->reperes[k]);
        ge_net_station_new(&st[k], r->s->recepteurs[k].name.s, r->s->recepteurs[k].name.len, r->reperes[k]);
    }
    ge_net_config cfg;
    ge_net_config_default(&cfg);
    if (ge_net_core_new(&r->core, &cfg, st, VP_N_BASES) != GC_OK) return false;
    r->has_core = true;
    if (gv_plan_du_reseau((const double (*)[3])r->reperes, VP_N_BASES, &r->plan) != GC_OK) return false;
    gv_coordonnees(&r->plan, (const double (*)[3])r->reperes, VP_N_BASES, r->coords);
    r->k = SIZE_MAX;
    for (size_t k = 0; k <= jusqu_a; k++)
        if (!reseau_avancer(r, nullptr)) return false;
    return true;
}

static bool reseau_ouvrir(reseau *r, vp_scenario sc, double maille_km, double rover_km, double duree_s, size_t jusqu_a)
{
    vp_reglages_scene rs = {.scenario = sc, .maille_km = maille_km, .graine = 1, .chauffe_s = 0.0, .duree_s = duree_s,
                            .distances_km = {rover_km}, .n_rovers = 1};
    return reseau_ouvrir_avec(r, &rs, jusqu_a);
}

/* Demande pour le rover de la scène. */
static gv_demande demande_rover(const reseau *r, double pos[3])
{
    ge_geodetic_to_ecef(r->s->recepteurs[VP_N_BASES].marker, pos);
    gv_demande d = {.nav = &r->s->run.nav, .coords = r->coords, .n_coords = VP_N_BASES, .bases = r->bases, .n_bases = VP_N_BASES,
                    .station_id = 2101, .methode = GV_LINEAIRE};
    gv_plan_projeter(&r->plan, pos, &d.est_m, &d.nord_m);
    memcpy(d.position, pos, sizeof d.position);
    return d;
}

static const ge_obs_signal *signal_de(const ge_epoch_obs *e, gc_sat sat, gc_signal sig)
{
    const ge_sat_obs *so = ge_epoch_obs_sat(e, sat);
    if (!so) return nullptr;
    for (size_t q = 0; q < so->n_signals; q++)
        if (gc_signal_eq(so->signals[q].sig, sig)) return &so->signals[q];
    return nullptr;
}

static void la_fabrication_vbs_plus_est_identique_a_la_fabrication_portee(void)
{
    reseau r;
    bool ok = reseau_ouvrir(&r, VP_SC_CALME, 30.0, 12.5, 720.0, 700);
    VERIFIER(ok);
    if (ok) {
        double pos[3];
        gv_demande d = demande_rover(&r, pos);
        ge_msm7_encoder enc;
        ge_msm7_encoder_init(&enc);
        gv_synthese porte;
        int rc = gv_synthetiser(&r.core, &r.ep, &d, &enc, &porte);
        VERIFIER(rc == GC_OK);
        ge_epoch_obs moi;
        vp_fabrique_info info;
        int rm = vp_fabriquer_triangle(&r.core, &r.ep, &d, SIZE_MAX, &moi, &info);
        VERIFIER(rm == GC_OK);
        if (rc == GC_OK && rm == GC_OK) {
            VERIFIER(info.ancrage == porte.ancrage && info.has_triangle && info.triangle == porte.triangle && info.n_sat == porte.n_sat);
            VERIFIER(moi.n_sats == porte.epoch.n_sats && moi.n_sats >= 6);
            size_t signaux = 0;
            for (size_t i = 0; i < moi.n_sats && i < porte.epoch.n_sats; i++) {
                const ge_sat_obs *a = &moi.sats[i], *b = &porte.epoch.sats[i];
                VERIFIER(gc_sat_cmp(a->sat, b->sat) == 0 && a->n_signals == b->n_signals);
                for (size_t q = 0; q < a->n_signals && q < b->n_signals; q++) {
                    /* Bit à bit : mêmes opérations, dans le même ordre. */
                    VERIFIER(a->signals[q].code == b->signals[q].code && a->signals[q].phase == b->signals[q].phase);
                    VERIFIER(a->signals[q].lock_ms == b->signals[q].lock_ms && a->signals[q].slip == b->signals[q].slip);
                    signaux++;
                }
            }
            VERIFIER(signaux >= 20);
        }
        if (rc == GC_OK) gv_synthese_free(&porte);
        if (rm == GC_OK) ge_epoch_obs_free(&moi);
        ge_msm7_encoder_free(&enc);
    }
    reseau_fermer(&r);
}

/* Deuxième sommet du triangle du rover (autre que l'ancre par défaut). */
static size_t autre_sommet(const reseau *r, const vp_fabrique_info *info)
{
    const size_t *som = r->core.triangles[info->triangle].stations;
    for (int z = 0; z < 3; z++)
        if (som[z] != info->ancrage) return som[z];
    return SIZE_MAX;
}

/* Compare une époque émise à une époque de référence : pour chaque signal, l'écart de phase moins
 * la médiane des écarts de son groupe (constellation, signal). Rend le plus grand, et le nombre de
 * signaux comparés. Un rover élimine la part commune d'un groupe : seul ce reste compte pour lui. */
static double ecart_au_groupe(const ge_epoch_obs *ref, const ge_epoch_obs *e, size_t *compares)
{
    double pire = 0.0;
    *compares = 0;
    for (size_t i = 0; i < e->n_sats; i++)
        for (size_t q = 0; q < e->sats[i].n_signals; q++) {
            const ge_obs_signal *g = &e->sats[i].signals[q], *gr = signal_de(ref, e->sats[i].sat, g->sig);
            if (!g->has_phase || !gr || !gr->has_phase) continue;
            double v[64];
            size_t n = 0;
            for (size_t a = 0; a < e->n_sats && n < 64; a++) {
                if (e->sats[a].sat.sys != e->sats[i].sat.sys) continue;
                const ge_obs_signal *o = signal_de(e, e->sats[a].sat, g->sig), *orf = signal_de(ref, e->sats[a].sat, g->sig);
                if (o && orf && o->has_phase && orf->has_phase) v[n++] = o->phase - orf->phase;
            }
            /* Médiane (tri par insertion). */
            for (size_t a = 1; a < n; a++) {
                double x = v[a];
                size_t b = a;
                while (b > 0 && v[b - 1] > x) {
                    v[b] = v[b - 1];
                    b--;
                }
                v[b] = x;
            }
            double med = n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
            pire = fmax(pire, fabs(g->phase - gr->phase - med));
            (*compares)++;
        }
    return pire;
}

/* Un rover à une seule horloge voit, entre deux flux, un écart par signal. Les deux flux lui sont
 * équivalents si cet écart, en mètres, est le même sur tous les signaux d'une constellation (c'est
 * alors une horloge), code compris. Rend le plus grand désaccord entre signaux : phase, puis code
 * contre phase. */
static void desaccord_entre_signaux(const ge_epoch_obs *ref, const ge_epoch_obs *e, double *phase_m, double *code_m)
{
    *phase_m = 0.0;
    *code_m = 0.0;
    for (int sys = 0; sys < GC_N_CONSTELLATIONS; sys++) {
        double med_phase[16], med_code[16];
        gc_signal sigs[16];
        size_t ng = 0;
        for (size_t i = 0; i < e->n_sats; i++) {
            if ((int)e->sats[i].sat.sys != sys) continue;
            for (size_t q = 0; q < e->sats[i].n_signals; q++) {
                gc_signal sig = e->sats[i].signals[q].sig;
                bool deja = false;
                for (size_t g = 0; g < ng; g++) deja = deja || gc_signal_eq(sigs[g], sig);
                if (deja || ng == 16) continue;
                double vp[64], vc[64], lambda;
                size_t np = 0, nc = 0;
                if (gc_wavelength((gc_constellation)sys, sig.band, false, 0, &lambda) != GC_OK) continue;
                for (size_t a = 0; a < e->n_sats && np < 64; a++) {
                    if ((int)e->sats[a].sat.sys != sys) continue;
                    const ge_obs_signal *o = signal_de(e, e->sats[a].sat, sig), *orf = signal_de(ref, e->sats[a].sat, sig);
                    if (!o || !orf) continue;
                    if (o->has_phase && orf->has_phase) vp[np++] = lambda * (o->phase - orf->phase);
                    if (o->has_code && orf->has_code) vc[nc++] = o->code - orf->code;
                }
                if (np < 3 || nc < 3) continue;
                for (size_t a = 1; a < np; a++)
                    for (size_t c = a; c > 0 && vp[c - 1] > vp[c]; c--) {
                        double t = vp[c];
                        vp[c] = vp[c - 1];
                        vp[c - 1] = t;
                    }
                for (size_t a = 1; a < nc; a++)
                    for (size_t c = a; c > 0 && vc[c - 1] > vc[c]; c--) {
                        double t = vc[c];
                        vc[c] = vc[c - 1];
                        vc[c - 1] = t;
                    }
                sigs[ng] = sig;
                med_phase[ng] = vp[np / 2];
                med_code[ng] = vc[nc / 2];
                ng++;
            }
        }
        for (size_t g = 1; g < ng; g++) *phase_m = fmax(*phase_m, fabs(med_phase[g] - med_phase[0]));
        for (size_t g = 0; g < ng; g++) *code_m = fmax(*code_m, fabs(med_code[g] - med_phase[0]));
    }
}

static size_t sauts_de(const ge_epoch_obs *e)
{
    size_t n = 0;
    for (size_t i = 0; i < e->n_sats; i++)
        for (size_t q = 0; q < e->sats[i].n_signals; q++) n += e->sats[i].signals[q].has_phase && e->sats[i].signals[q].slip;
    return n;
}

static void la_proximite_est_la_base_seule_vue_du_point(void)
{
    reseau r;
    bool ok = reseau_ouvrir(&r, VP_SC_CALME, 30.0, 12.5, 720.0, 700);
    VERIFIER(ok);
    if (ok) {
        double pos[3];
        gv_demande d = demande_rover(&r, pos);
        ge_epoch_obs tri, pro, sur_place;
        vp_fabrique_info it, ip;
        int rt = vp_fabriquer_triangle(&r.core, &r.ep, &d, SIZE_MAX, &tri, &it);
        int rp = vp_fabriquer_proche(&r.core, &d, 0, &pro, &ip);
        VERIFIER(rt == GC_OK && rp == GC_OK);
        if (rt == GC_OK && rp == GC_OK) {
            /* Tous les satellites de la base (le réseau n'en ferme qu'une partie), sans aucune
             * correction : à 12,5 km par temps calme, l'écart à la station virtuelle du triangle
             * est une fraction de cycle, la même horloge à part. */
            VERIFIER(ip.appui == VP_APPUI_PROCHE && ip.ancrage == 0 && it.ancrage == 0);
            VERIFIER(pro.n_sats == r.bases[0]->n_sats && pro.n_sats >= tri.n_sats);
            size_t n;
            double e = ecart_au_groupe(&tri, &pro, &n);
            VERIFIER(n >= 20 && e < 0.5);
            /* Le code suit : quelques décimètres au plus. */
            double pire_code = 0.0;
            for (size_t i = 0; i < tri.n_sats; i++) {
                const ge_obs_signal *a = &tri.sats[i].signals[0], *b = signal_de(&pro, tri.sats[i].sat, a->sig);
                VERIFIER(b != nullptr);
                if (b && a->has_code && b->has_code) {
                    /* Contre le premier satellite de la même constellation (la part commune d'une
                     * constellation n'est pas la même que celle d'une autre). */
                    size_t i0 = i;
                    while (i0 > 0 && tri.sats[i0 - 1].sat.sys == tri.sats[i].sat.sys) i0--;
                    const ge_obs_signal *a0 = &tri.sats[i0].signals[0], *b0 = signal_de(&pro, tri.sats[i0].sat, a0->sig);
                    if (b0 && gc_signal_eq(a0->sig, a->sig)) pire_code = fmax(pire_code, fabs((b->code - a->code) - (b0->code - a0->code)));
                }
            }
            VERIFIER(pire_code < 1.0);
        }
        /* À la position de la base elle-même : ses mesures, telles quelles (antenne nulle au banc). */
        gv_demande ds = d;
        memcpy(ds.position, r.reperes[0], sizeof ds.position);
        int rs = vp_fabriquer_proche(&r.core, &ds, 0, &sur_place, nullptr);
        VERIFIER(rs == GC_OK);
        if (rs == GC_OK) {
            double pire = 0.0;
            for (size_t i = 0; i < sur_place.n_sats; i++)
                for (size_t q = 0; q < sur_place.sats[i].n_signals; q++) {
                    const ge_obs_signal *g = &sur_place.sats[i].signals[q], *o = signal_de(r.bases[0], sur_place.sats[i].sat, g->sig);
                    VERIFIER(o != nullptr);
                    if (o && g->has_phase) pire = fmax(pire, fabs(g->phase - o->phase));
                    if (o && g->has_code) pire = fmax(pire, fabs(g->code - o->code));
                }
            VERIFIER(pire < 1e-6);
            ge_epoch_obs_free(&sur_place);
        }
        /* Une base muette : rien. */
        const ge_epoch_obs *garde = r.bases[0];
        r.bases[0] = nullptr;
        ge_epoch_obs rien;
        VERIFIER(vp_fabriquer_proche(&r.core, &d, 0, &rien, nullptr) == GC_NONE);
        r.bases[0] = garde;
        if (rt == GC_OK) ge_epoch_obs_free(&tri);
        if (rp == GC_OK) ge_epoch_obs_free(&pro);
    }
    reseau_fermer(&r);
}

static void un_changement_d_ancre_ne_fait_sauter_aucune_phase(void)
{
    reseau r;
    bool ok = reseau_ouvrir(&r, VP_SC_CALME, 30.0, 12.5, 800.0, 0);
    vp_niveau *niv = nullptr;
    vp_session *fixe = nullptr, *alterne = nullptr, *sans = nullptr;
    VERIFIER(ok && vp_niveau_creer(&niv, nullptr, VP_N_BASES) == GC_OK);
    VERIFIER(vp_session_creer(&fixe) == GC_OK && vp_session_creer(&alterne) == GC_OK && vp_session_creer(&sans) == GC_OK);
    double pos[3], pire = 0.0, pire_brut = 0.0, pire_signaux_m = 0.0, pire_code_m = 0.0, brut_signaux_m = 0.0;
    size_t epoques = 0, changements = 0, sauts_alterne = 0, sauts_sans = 0, signaux_sans = 0, retires = 0;
    while (ok && niv && fixe && alterne && sans && r.k < 790) {
        if (!reseau_avancer(&r, nullptr)) break;
        VERIFIER(vp_niveau_epoque(niv, &r.core, &r.ep, r.bases, VP_N_BASES, &r.s->run.nav, (double)r.k) == GC_OK);
        if (r.k < 700) continue;
        gv_demande d = demande_rover(&r, pos);
        ge_epoch_obs ea, eb, ec;
        vp_fabrique_info ia, ib, ic;
        if (vp_fabriquer_triangle(&r.core, &r.ep, &d, SIZE_MAX, &ea, &ia) != GC_OK) continue;
        /* L'ancre change toutes les dix secondes entre deux sommets du triangle. */
        size_t autre = autre_sommet(&r, &ia), ancre = (r.k / 10) % 2 ? autre : ia.ancrage;
        int rb = vp_fabriquer_triangle(&r.core, &r.ep, &d, ancre, &eb, &ib);
        int rc = vp_fabriquer_triangle(&r.core, &r.ep, &d, ancre, &ec, &ic);
        VERIFIER(rb == GC_OK && rc == GC_OK);
        if (rb == GC_OK && rc == GC_OK) {
            VERIFIER(ib.ancrage == ancre);
            /* Brut : d'une ancre à l'autre, les phases diffèrent de milliers de cycles, un entier
             * différent par satellite. */
            size_t nb;
            if (ancre != ia.ancrage) {
                pire_brut = fmax(pire_brut, ecart_au_groupe(&ea, &eb, &nb));
                double bp, bc;
                desaccord_entre_signaux(&ea, &eb, &bp, &bc);
                brut_signaux_m = fmax(brut_signaux_m, bp);
            }
            vp_emission ma, mb, mc;
            VERIFIER(vp_session_emettre(fixe, niv, ia.ancrage, 0, (double)r.k, &ea, &ma) == GC_OK);
            VERIFIER(vp_session_emettre(alterne, niv, ancre, 0, (double)r.k, &eb, &mb) == GC_OK);
            VERIFIER(vp_session_emettre(sans, nullptr, ancre, 0, (double)r.k, &ec, &mc) == GC_OK);
            /* Au niveau commun : mêmes signaux, et l'écart à la session qui ne change jamais
             * d'ancre reste une fraction de cycle (bruit et multitrajet des deux bases). */
            size_t n;
            pire = fmax(pire, ecart_au_groupe(&ea, &eb, &n));
            VERIFIER(n == mb.signaux && mb.signaux == ma.signaux);
            /* Pour un rover à une seule horloge : après la première bascule, l'écart à la session
             * fixe est le même, en mètres, sur tous les signaux d'une constellation, et le code suit. */
            if (changements > 0) {
                double dp, dc;
                desaccord_entre_signaux(&ea, &eb, &dp, &dc);
                pire_signaux_m = fmax(pire_signaux_m, dp);
                pire_code_m = fmax(pire_code_m, dc);
            }
            retires += ma.retires + mb.retires;
            VERIFIER(ma.retires == mb.retires);
            /* Un saut n'est admis que là où la session à ancre fixe en a un aussi (satellite qui
             * entre dans la station virtuelle). */
            for (size_t i = 0; i < eb.n_sats && epoques > 0; i++)
                for (size_t q = 0; q < eb.sats[i].n_signals; q++) {
                    const ge_obs_signal *g = &eb.sats[i].signals[q], *gf = signal_de(&ea, eb.sats[i].sat, g->sig);
                    if (g->has_phase && g->slip && !(gf && gf->slip)) sauts_alterne++;
                }
            if (epoques > 0) {
                if (mb.ancre_changee) {
                    changements++;
                    /* Sans table : tout est marqué d'un saut à chaque changement d'ancre. */
                    sauts_sans += sauts_de(&ec);
                    signaux_sans += mc.signaux;
                }
            }
            epoques++;
        }
        ge_epoch_obs_free(&ea);
        if (rb == GC_OK) ge_epoch_obs_free(&eb);
        if (rc == GC_OK) ge_epoch_obs_free(&ec);
    }
    VERIFIER(epoques >= 80 && changements >= 8);
    VERIFIER(pire_brut > 100.0);
    VERIFIER(pire < 0.15);
    /* Brut, les signaux se décalent de dizaines de mètres les uns par rapport aux autres ; au niveau
     * commun, de moins de 2 cm, et le code reste à moins de 3 m de la phase. */
    VERIFIER(brut_signaux_m > 10.0);
    VERIFIER(pire_signaux_m < 0.02 && pire_code_m < 3.0);
    VERIFIER(sauts_alterne == 0 && retires == 0);
    VERIFIER(sauts_sans == signaux_sans && signaux_sans > 100);
    vp_bilan_niveau b;
    vp_niveau_bilan(niv, &b);
    VERIFIER(b.conflits == 0 && b.mesures > 10000 && b.ecart_max_cycles < 0.40);
    vp_session_liberer(fixe);
    vp_session_liberer(alterne);
    vp_session_liberer(sans);
    vp_niveau_liberer(niv);
    reseau_fermer(&r);
}

/* Deux réseaux identiques avancés ensemble : `propre` sert de référence, `autre` reçoit la panne. */
typedef struct {
    reseau r;
    vp_niveau *niv;
    vp_session *ses;
} banc_niveau;

static bool banc_ouvrir(banc_niveau *b, double duree_s)
{
    memset(b, 0, sizeof *b);
    return reseau_ouvrir(&b->r, VP_SC_CALME, 30.0, 12.5, duree_s, 0) && vp_niveau_creer(&b->niv, nullptr, VP_N_BASES) == GC_OK &&
           vp_session_creer(&b->ses) == GC_OK;
}

static void banc_fermer(banc_niveau *b)
{
    vp_session_liberer(b->ses);
    vp_niveau_liberer(b->niv);
    reseau_fermer(&b->r);
}

static bool banc_avancer(banc_niveau *b, const bool *muettes)
{
    if (!reseau_avancer(&b->r, muettes)) return false;
    return vp_niveau_epoque(b->niv, &b->r.core, &b->r.ep, b->r.bases, VP_N_BASES, &b->r.s->run.nav, (double)b->r.k) == GC_OK;
}

static void un_saut_de_cycle_de_l_ancre_n_est_jamais_emis_et_son_niveau_revient_juste(void)
{
    banc_niveau propre, saute;
    bool ok = banc_ouvrir(&propre, 1300.0) && banc_ouvrir(&saute, 1300.0);
    VERIFIER(ok);
    double pos[3], pire = 0.0;
    gc_sat cible = {0};
    bool has_cible = false;
    size_t emis_apres = 0, emis_fin = 0, sauts_cible = 0, absents = 0, ancre0 = SIZE_MAX;
    size_t retour_k = 0;
    while (ok && propre.r.k + 1 < 1290) {
        if (!banc_avancer(&propre, nullptr) || !banc_avancer(&saute, nullptr)) break;
        size_t k = propre.r.k;
        if (k < 700) continue;
        gv_demande dp = demande_rover(&propre.r, pos), ds = demande_rover(&saute.r, pos);
        ge_epoch_obs ep, es;
        vp_fabrique_info ip, is;
        int rp = vp_fabriquer_triangle(&propre.r.core, &propre.r.ep, &dp, SIZE_MAX, &ep, &ip);
        int rs = vp_fabriquer_triangle(&saute.r.core, &saute.r.ep, &ds, SIZE_MAX, &es, &is);
        VERIFIER(rp == GC_OK && rs == GC_OK);
        if (rp == GC_OK && rs == GC_OK) {
            ancre0 = ip.ancrage;
            VERIFIER(vp_session_emettre(propre.ses, propre.niv, ip.ancrage, 0, (double)k, &ep, nullptr) == GC_OK);
            VERIFIER(vp_session_emettre(saute.ses, saute.niv, is.ancrage, 0, (double)k, &es, nullptr) == GC_OK);
            if (k == 729) {
                /* Le satellite le plus haut placé dans la liste : un GPS qui a sa bande 1. À partir
                 * de 730 s, sa phase de bande 1 saute de trois cycles sur la base d'ancrage, sans
                 * aucun drapeau. */
                for (size_t i = 0; i < es.n_sats && !has_cible; i++)
                    if (es.sats[i].sat.sys == GC_GPS) {
                        cible = es.sats[i].sat;
                        has_cible = true;
                    }
                VERIFIER(has_cible);
                for (size_t q = 730; q < saute.r.s->n; q++) vp_ajouter_cycles(&saute.r.s->run.receivers[is.ancrage].obs[q], cible, 1, 3.0);
            }
            if (k >= 730 && has_cible) {
                const ge_sat_obs *so = ge_epoch_obs_sat(&es, cible);
                const ge_obs_signal *g = nullptr;
                for (size_t q = 0; so && q < so->n_signals; q++)
                    if (so->signals[q].sig.band == 1 && so->signals[q].has_phase) g = &so->signals[q];
                if (g) {
                    /* Émis, ce signal vaut ce qu'il vaut dans le réseau propre : jamais trois
                     * cycles d'écart. */
                    const ge_obs_signal *gp = signal_de(&ep, cible, g->sig);
                    VERIFIER(gp != nullptr);
                    if (gp) pire = fmax(pire, fabs(g->phase - gp->phase));
                    emis_apres++;
                    if (retour_k == 0) retour_k = k;
                    if (k >= 1280) emis_fin++;
                    if (g->slip) sauts_cible++;
                } else {
                    absents++;
                }
            }
        }
        if (rp == GC_OK) ge_epoch_obs_free(&ep);
        if (rs == GC_OK) ge_epoch_obs_free(&es);
    }
    VERIFIER(ancre0 != SIZE_MAX && has_cible);
    /* Le cœur réseau retire ce satellite le temps de le fixer de nouveau (huit minutes ici) :
     * pendant ce temps il n'est pas émis. Quand il revient, son niveau a été relu sur les voisines
     * (trois cycles de plus) : la phase émise est celle du réseau propre, à une fraction de cycle
     * près. Le rover reçoit un seul drapeau de saut, au retour, parce que l'absence a dépassé
     * une minute. */
    VERIFIER(pire < 0.2);
    VERIFIER(emis_fin >= 5 && emis_apres + absents == 560 && absents >= 1);
    VERIFIER(retour_k > 730 + 60 && sauts_cible == 1);
    vp_bilan_niveau b;
    vp_niveau_bilan(saute.niv, &b);
    VERIFIER(b.reparations >= 1);
    banc_fermer(&propre);
    banc_fermer(&saute);
}

static void une_ancre_qui_se_tait_est_remplacee_sans_saut_de_phase(void)
{
    banc_niveau propre, muet;
    bool ok = banc_ouvrir(&propre, 800.0) && banc_ouvrir(&muet, 800.0);
    VERIFIER(ok);
    double pos[3], pire = 0.0;
    size_t servies = 0, sauts_en_trop = 0, plans = 0, retours = 0, bases_plan_min = SIZE_MAX;
    while (ok && propre.r.k + 1 < 790) {
        size_t k = propre.r.k + 1;
        /* La base d'ancrage (la base centrale) se tait de 730 à 769 s. */
        bool muettes[VP_N_BASES] = {false};
        muettes[0] = k >= 730 && k < 770;
        if (!banc_avancer(&propre, nullptr) || !banc_avancer(&muet, muettes)) break;
        if (k < 700) continue;
        gv_demande dp = demande_rover(&propre.r, pos), dm = demande_rover(&muet.r, pos);
        ge_epoch_obs ep, em;
        vp_fabrique_info ip, im;
        if (vp_fabriquer_triangle(&propre.r.core, &propre.r.ep, &dp, SIZE_MAX, &ep, &ip) != GC_OK) continue;
        VERIFIER(ip.ancrage == 0);
        int rm;
        if (muettes[0]) {
            /* Plan sur les bases qui parlent, ancré sur la plus proche d'entre elles. */
            bool utiles[VP_N_BASES];
            size_t ancre = SIZE_MAX;
            double meilleure = 1e300;
            for (size_t q = 0; q < VP_N_BASES; q++) {
                utiles[q] = !muettes[q];
                double d2 = pow(muet.r.coords[2 * q] - dm.est_m, 2) + pow(muet.r.coords[2 * q + 1] - dm.nord_m, 2);
                if (utiles[q] && d2 < meilleure) {
                    meilleure = d2;
                    ancre = q;
                }
            }
            rm = vp_fabriquer_plan(&muet.r.core, &muet.r.ep, &dm, ancre, utiles, true, 0.05, 0.0, 0.0, &em, &im);
            if (rm == GC_OK) {
                plans++;
                VERIFIER(im.appui == VP_APPUI_PLAN && im.ancrage == ancre && ancre != 0);
                if (im.n_bases < bases_plan_min) bases_plan_min = im.n_bases;
            }
            /* La fabrication portée, elle, ne rend rien : son ancre est muette. */
            ge_epoch_obs rien;
            VERIFIER(vp_fabriquer_triangle(&muet.r.core, &muet.r.ep, &dm, SIZE_MAX, &rien, nullptr) == GC_NONE);
        } else {
            rm = vp_fabriquer_triangle(&muet.r.core, &muet.r.ep, &dm, SIZE_MAX, &em, &im);
            if (rm == GC_OK && k >= 770) retours++;
        }
        VERIFIER(vp_session_emettre(propre.ses, propre.niv, ip.ancrage, 0, (double)k, &ep, nullptr) == GC_OK);
        if (rm == GC_OK) {
            vp_emission bilan;
            VERIFIER(vp_session_emettre(muet.ses, muet.niv, im.ancrage, (int)im.appui, (double)k, &em, &bilan) == GC_OK);
            size_t n;
            pire = fmax(pire, ecart_au_groupe(&ep, &em, &n));
            for (size_t i = 0; i < em.n_sats && k > 700; i++)
                for (size_t q = 0; q < em.sats[i].n_signals; q++) {
                    const ge_obs_signal *g = &em.sats[i].signals[q], *gp = signal_de(&ep, em.sats[i].sat, g->sig);
                    if (g->has_phase && g->slip && !(gp && gp->slip)) sauts_en_trop++;
                }
            servies++;
            ge_epoch_obs_free(&em);
        }
        ge_epoch_obs_free(&ep);
    }
    /* Servi pendant le silence (40 époques) et au retour ; continu à l'aller comme au retour. */
    VERIFIER(plans >= 35 && retours >= 15 && servies >= 85);
    VERIFIER(bases_plan_min >= 3);
    VERIFIER(pire < 0.25);
    VERIFIER(sauts_en_trop == 0);
    banc_fermer(&propre);
    banc_fermer(&muet);
}

/* Constat sur le module porté (non corrigé ici : `c_port/` n'est pas modifiable dans cette mission).
 * L'interpolation « moindres carrés » de gv_champ (GV_MOINDRES_CARRES) ajuste les corrections
 * brutes des bases sans retirer la constante propre à chaque base (horloge de son récepteur :
 * plusieurs kilomètres). Avec des poids différents d'un satellite à l'autre, la station virtuelle
 * qu'elle donne s'écarte de celle de la méthode linéaire de dizaines de mètres, différemment
 * selon le satellite. Lancer : `t_fabrique constat-moindres-carres`. */
/* Le rover modélise la troposphère de sa station de référence à la position annoncée. Une base
 * portée 400 m plus haut doit donc perdre la troposphère de ces 400 m : sans cela un satellite bas
 * garderait plusieurs décimètres de trop (47 cm mesurés) par rapport à un satellite haut. */
static void la_proximite_porte_la_troposphere_du_point(void)
{
    reseau r;
    bool ok = reseau_ouvrir(&r, VP_SC_CALME, 30.0, 4.0, 60.0, 30);
    VERIFIER(ok);
    if (ok) {
        double bas[3], haut[3];
        gv_demande d = demande_rover(&r, bas);
        ge_geodetic g = ge_geodetic_from_ecef(bas);
        g.h += 400.0;
        ge_geodetic_to_ecef(g, haut);
        gv_demande dh = d;
        memcpy(dh.position, haut, sizeof dh.position);
        ge_epoch_obs eb, eh;
        int rb = vp_fabriquer_proche(&r.core, &d, 0, &eb, nullptr), rh = vp_fabriquer_proche(&r.core, &dh, 0, &eh, nullptr);
        VERIFIER(rb == GC_OK && rh == GC_OK);
        if (rb == GC_OK && rh == GC_OK) {
            ge_geodetic gb = ge_geodetic_from_ecef(bas);
            double doy = ge_day_of_year(eb.t), mini = 1e9, maxi = -1e9, sans_min = 1e9, sans_max = -1e9;
            size_t n = 0;
            for (size_t i = 0; i < eb.n_sats; i++) {
                const ge_obs_signal *a = &eb.sats[i].signals[0], *b = signal_de(&eh, eb.sats[i].sat, a->sig);
                double rho_b, rho_h, ps[3], az, el_b, el_h;
                if (!b || !a->has_code || !b->has_code) continue;
                if (gv_visee(&r.s->run.nav, eb.sats[i].sat, eb.t, bas, NAN, &rho_b, ps) != GC_OK) continue;
                ge_azimuth_elevation(&gb, bas, ps, &az, &el_b);
                if (gv_visee(&r.s->run.nav, eb.sats[i].sat, eb.t, haut, NAN, &rho_h, ps) != GC_OK) continue;
                ge_azimuth_elevation(&g, haut, ps, &az, &el_h);
                double sans = (b->code - a->code) - (rho_h - rho_b);
                double x = sans - (gv_tropo_incline(&g, el_h, doy) - gv_tropo_incline(&gb, el_b, doy));
                mini = fmin(mini, x);
                maxi = fmax(maxi, x);
                sans_min = fmin(sans_min, sans);
                sans_max = fmax(sans_max, sans);
                n++;
            }
            /* Une fois la troposphère du modèle retirée, il ne reste qu'une horloge commune… */
            VERIFIER(n >= 10 && maxi - mini < 0.002);
            /* …et elle pèse bien plusieurs décimètres entre satellites hauts et bas. */
            VERIFIER(sans_max - sans_min > 0.10);
        }
        if (rb == GC_OK) ge_epoch_obs_free(&eb);
        if (rh == GC_OK) ge_epoch_obs_free(&eh);
    }
    reseau_fermer(&r);
}

/* Réseau troué (pas de base centrale) : six bases en anneau, aucun triangle ne ferme. Le plan des
 * bases restantes sert quand même, sur les entiers fixés ; son écart brut mesure la courbure du
 * champ ; le niveau commun se pose sur des liaisons sans triangle. */
static void un_reseau_troue(vp_scenario sc, bool *plan_ok, vp_fabrique_info *info, vp_bilan_niveau *bn, size_t *n_fermes)
{
    reseau r;
    vp_reglages_scene rs = {.scenario = sc, .maille_km = 60.0, .graine = 1, .chauffe_s = 0.0, .duree_s = 1500.0,
                            .distances_km = {20.0}, .n_rovers = 1, .sans_centre = true};
    *plan_ok = false;
    *n_fermes = SIZE_MAX;
    memset(info, 0, sizeof *info);
    memset(bn, 0, sizeof *bn);
    vp_niveau *niv = nullptr;
    bool ok = reseau_ouvrir_avec(&r, &rs, 1300) && vp_niveau_creer(&niv, nullptr, VP_N_BASES) == GC_OK;
    VERIFIER(ok);
    for (size_t k = 0; ok && k < 100; k++) {
        ok = reseau_avancer(&r, nullptr) &&
             vp_niveau_epoque(niv, &r.core, &r.ep, r.bases, VP_N_BASES, &r.s->run.nav, (double)r.k) == GC_OK;
    }
    VERIFIER(ok);
    if (ok) {
        VERIFIER(r.bases[0] == nullptr);
        double pos[3];
        gv_demande d = demande_rover(&r, pos);
        bool utiles[VP_N_BASES];
        for (size_t q = 0; q < VP_N_BASES; q++) utiles[q] = r.bases[q] != nullptr;
        /* Entiers fermés : aucun (ou presque). */
        ge_epoch_obs ferme, fixe;
        vp_fabrique_info i_f;
        int rf = vp_fabriquer_plan(&r.core, &r.ep, &d, 1, utiles, true, 0.05, 0.0, 0.0, &ferme, &i_f);
        *n_fermes = rf == GC_OK ? i_f.n_sat : 0;
        if (rf == GC_OK) ge_epoch_obs_free(&ferme);
        int rc = vp_fabriquer_plan(&r.core, &r.ep, &d, 1, utiles, false, 0.05, 0.0, 0.0, &fixe, info);
        *plan_ok = rc == GC_OK;
        if (rc == GC_OK) ge_epoch_obs_free(&fixe);
        vp_niveau_bilan(niv, bn);
    }
    vp_niveau_liberer(niv);
    reseau_fermer(&r);
}

static void dans_un_reseau_troue_le_plan_sert_sans_triangle_et_mesure_la_courbure(void)
{
    bool ok;
    vp_fabrique_info info;
    vp_bilan_niveau bn;
    size_t fermes;
    un_reseau_troue(VP_SC_CALME, &ok, &info, &bn, &fermes);
    VERIFIER(ok && fermes == 0);
    VERIFIER(info.appui == VP_APPUI_PLAN && info.ancrage == 1 && info.n_bases >= 4 && info.n_sat >= 7);
    /* Temps calme : les bases tiennent sur un plan (mesuré : 2 à 3 cm pour le pire satellite). */
    VERIFIER(info.ecart_brut_iono_m < 0.08 && info.ecart_median_iono_m < 0.02 && info.ecart_median_iono_m <= info.ecart_brut_iono_m);
    /* Le niveau commun se pose sur les liaisons de l'anneau, sans conflit. */
    VERIFIER(bn.mesures > 1000 && bn.conflits == 0 && bn.ecart_max_cycles < 0.40);
    /* Atmosphère agitée : l'écart brut dit que le champ n'est pas plan (mesuré : 19 cm en moyenne). */
    un_reseau_troue(VP_SC_AGITEE, &ok, &info, &bn, &fermes);
    VERIFIER(ok);
    VERIFIER(info.ecart_brut_iono_m > 0.08 || info.ecart_median_iono_m > 0.02);
}

/* Bord du réseau : deux points hors d'un réseau de 30 km, à 10 et 19 km de son bord. Le gain
 * d'extrapolation du plan ne dépend que de la géométrie (0,35 et 0,44) ; la limite et le contrôle
 * de courbure au point écartent les satellites un par un. */
static void hors_du_reseau_le_plan_mesure_son_extrapolation(void)
{
    reseau r;
    vp_reglages_scene rs = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 0.0, .duree_s = 920.0,
                            .distances_km = {36.0, 45.0}, .n_rovers = 2, .hors_reseau = true};
    bool ok = reseau_ouvrir_avec(&r, &rs, 900);
    VERIFIER(ok);
    if (ok) {
        bool utiles[VP_N_BASES];
        for (size_t q = 0; q < VP_N_BASES; q++) utiles[q] = r.bases[q] != nullptr;
        double gain[2] = {0.0, 0.0};
        for (size_t i = 0; i < 2; i++) {
            double pos[3], premier[3];
            gv_demande d = demande_rover(&r, premier);
            ge_geodetic_to_ecef(r.s->recepteurs[VP_N_BASES + i].marker, pos);
            gv_plan_projeter(&r.plan, pos, &d.est_m, &d.nord_m);
            memcpy(d.position, pos, sizeof d.position);
            ge_epoch_obs e;
            vp_fabrique_info info;
            /* Sans contrôle : le plan se fabrique, et dit son gain. */
            int rc = vp_fabriquer_plan(&r.core, &r.ep, &d, 1, utiles, true, 0.05, 0.0, 0.0, &e, &info);
            VERIFIER(rc == GC_OK && info.n_sat >= 7 && info.n_lointains == 0 && info.n_courbes == 0);
            if (rc == GC_OK) ge_epoch_obs_free(&e);
            gain[i] = info.gain_point;
            /* Limite à 0,40 et courbure au point à 3 cm : le point proche garde ses satellites,
             * le point lointain les perd. */
            rc = vp_fabriquer_plan(&r.core, &r.ep, &d, 1, utiles, true, 0.05, 0.03, 0.40, &e, &info);
            if (i == 0) {
                VERIFIER(rc == GC_OK && info.n_sat >= 7 && info.courbure_point_m <= 0.03);
            } else {
                VERIFIER((rc == GC_NONE || info.n_sat < 7) && info.n_lointains >= 7);
            }
            if (rc == GC_OK) ge_epoch_obs_free(&e);
            /* Un seuil de courbure impossible à tenir : tous les satellites sont écartés, et `info` le dit. */
            rc = vp_fabriquer_plan(&r.core, &r.ep, &d, 1, utiles, true, 0.05, 1e-7, 0.0, &e, &info);
            VERIFIER(rc == GC_NONE && info.n_courbes >= 7);
            if (rc == GC_OK) ge_epoch_obs_free(&e);
        }
        VERIFIER(gain[0] > 0.30 && gain[0] < 0.40 && gain[1] > 0.40 && gain[1] < 0.50);
    }
    reseau_fermer(&r);
}

/* L'édition de liens de cet essai fait passer ici chaque malloc (voir le Makefile). `refus` : allocations encore
 * accordées avant d'en refuser une, une seule fois ; SIZE_MAX : toutes sont accordées. */
void *__real_malloc(size_t n);
void *__wrap_malloc(size_t n);
static size_t refus = SIZE_MAX;
static bool refuse;
void *__wrap_malloc(size_t n)
{
    if (refus != SIZE_MAX && refus-- == 0) {
        refus = SIZE_MAX;
        refuse = true;
        return nullptr;
    }
    return __real_malloc(n);
}

/* Septième piste : avec du relief (800 m entre la base la plus basse et la plus haute), le reste
 * troposphérique du réseau dépend de l'altitude. Le module en estime la pente ; sans relief, il
 * n'estime rien. Avec la pente, la station virtuelle d'un rover à une autre altitude que ses
 * bases reçoit la part d'altitude qui lui manque. */
static void la_pente_d_altitude_se_mesure_avec_du_relief_et_pas_sans(void)
{
    reseau r;
    vp_reglages_scene rs = {.scenario = VP_SC_CALME, .maille_km = 60.0, .graine = 1, .chauffe_s = 0.0, .duree_s = 920.0,
                            .distances_km = {34.0}, .n_rovers = 1, .relief_m = 800.0, .relief_rover_m = 600.0};
    bool ok = reseau_ouvrir_avec(&r, &rs, 800);
    VERIFIER(ok);
    if (ok) {
        /* Une époque seule est bruitée (6 mm/km d'écart-type) : le banc lisse sur cinq minutes.
         * Ici, la moyenne de cent époques, vue de deux bases différentes. */
        vp_altitude alt = {0}, autre = {0};
        double somme = 0.0, somme_autre = 0.0, pire = 0.0;
        size_t n = 0;
        ge_epoch t = r.s->run.receivers[0].truth[r.k].t;
        for (size_t k = 0; ok && k < 100; k++) {
            ok = reseau_avancer(&r, nullptr);
            if (!ok) break;
            t = r.s->run.receivers[0].truth[r.k].t;
            int ra = vp_tropo_altitude(&r.core, &r.ep, t, 0, nullptr, r.coords, VP_N_BASES, true, &alt);
            int rb = vp_tropo_altitude(&r.core, &r.ep, t, 3, nullptr, r.coords, VP_N_BASES, true, &autre);
            VERIFIER(ra == GC_OK && rb == GC_OK);
            if (ra != GC_OK || rb != GC_OK) continue;
            somme += alt.pente;
            somme_autre += autre.pente;
            pire = fmax(pire, alt.ecart_m);
            n++;
        }
        VERIFIER(ok && n == 100);
        VERIFIER(alt.n_bases == VP_N_BASES && fabs(alt.etendue_m - 800.0) < 1.0);
        /* Mesuré au banc : −26 mm de reste zénithal par kilomètre d'altitude (de −29 à −23). */
        double moyenne = n ? somme / (double)n : 0.0, moyenne_autre = n ? somme_autre / (double)n : 0.0;
        VERIFIER(moyenne < -15e-6 && moyenne > -40e-6 && pire < 0.03);
        VERIFIER(fabs(moyenne_autre - moyenne) < 8e-6);
        alt.pente = moyenne;
        /* Trop peu de bases : rien. */
        bool peu[VP_N_BASES] = {true, true, true, true, false, false, false};
        vp_altitude rien;
        VERIFIER(vp_tropo_altitude(&r.core, &r.ep, t, 0, peu, r.coords, VP_N_BASES, true, &rien) == GC_NONE);
        /* Mémoire refusée, une allocation après l'autre : c'est dit, au lieu d'une base oubliée en silence. */
        size_t refusees = 0;
        for (size_t a = 0; a < 1000; a++) {
            refuse = false;
            refus = a;
            int rm = vp_tropo_altitude(&r.core, &r.ep, t, 0, nullptr, r.coords, VP_N_BASES, true, &rien);
            refus = SIZE_MAX;
            if (!refuse) {
                VERIFIER(rm == GC_OK);
                break;
            }
            VERIFIER(rm == GC_ERR_NOMEM);
            refusees++;
        }
        VERIFIER(refusees >= 1 + 3 * (VP_N_BASES - 1));
        /* La fabrication : le rover est 600 m au-dessus de la base centrale. Avec la pente, chaque
         * satellite reçoit la part d'altitude du point moins celle que le triangle a déjà portée ;
         * un satellite bas en reçoit plus qu'un satellite haut. */
        double pos[3];
        gv_demande d = demande_rover(&r, pos);
        vp_modele mod = {.pente_altitude = alt.pente};
        ge_epoch_obs sans, avec;
        vp_fabrique_info is, ia;
        int r1 = vp_fabriquer_triangle(&r.core, &r.ep, &d, SIZE_MAX, &sans, &is);
        int r2 = vp_fabriquer_triangle_m(&r.core, &r.ep, &d, SIZE_MAX, &mod, &avec, &ia);
        VERIFIER(r1 == GC_OK && r2 == GC_OK);
        if (r1 == GC_OK && r2 == GC_OK) {
            VERIFIER(sans.n_sats == avec.n_sats && sans.n_sats >= 7);
            double mini = 1e9, maxi = -1e9;
            for (size_t i = 0; i < sans.n_sats && i < avec.n_sats; i++) {
                const ge_obs_signal *a = &sans.sats[i].signals[0], *c = signal_de(&avec, sans.sats[i].sat, a->sig);
                VERIFIER(c != nullptr);
                if (c && a->has_code && c->has_code) {
                    mini = fmin(mini, c->code - a->code);
                    maxi = fmax(maxi, c->code - a->code);
                }
            }
            /* Quelques millimètres au zénith, quelques centimètres vers l'horizon ; jamais plus. */
            VERIFIER(maxi - mini > 0.003 && maxi - mini < 0.15 && fabs(mini) < 0.15 && fabs(maxi) < 0.15);
        }
        /* Le plan des bases restantes, sur ce relief (la base centrale mise de côté). Il s'ajuste
         * sur le reste au modèle troposphérique : l'écart d'altitude du modèle entre les bases
         * (20 cm de retard zénithal pour 800 m) n'est pas pris pour une faute. Avec la pente, plus
         * aucun satellite n'est écarté, et la station virtuelle du plan s'accorde avec celle du
         * triangle à une fraction de cycle. */
        bool utiles[VP_N_BASES];
        for (size_t q = 0; q < VP_N_BASES; q++) utiles[q] = q != 0 && r.bases[q] != nullptr;
        ge_epoch_obs plan_sans, plan_avec;
        vp_fabrique_info ps, pa;
        int r3 = vp_fabriquer_plan(&r.core, &r.ep, &d, 1, utiles, true, 0.05, 0.0, 0.0, &plan_sans, &ps);
        int r4 = vp_fabriquer_plan_m(&r.core, &r.ep, &d, 1, utiles, true, 0.05, 0.0, 0.0, &mod, &plan_avec, &pa);
        VERIFIER(r3 == GC_OK && r4 == GC_OK);
        if (r3 == GC_OK && r4 == GC_OK) {
            VERIFIER(ps.n_sat >= 7 && pa.n_sat >= ps.n_sat && pa.n_ecartes == 0 && pa.n_bases == VP_N_BASES - 1);
            /* Même ancre (la base 1) pour comparer les phases. */
            ge_epoch_obs tri1;
            int r5 = vp_fabriquer_triangle_m(&r.core, &r.ep, &d, 1, &mod, &tri1, nullptr);
            VERIFIER(r5 == GC_OK);
            if (r5 == GC_OK) {
                size_t n;
                double e = ecart_au_groupe(&tri1, &plan_avec, &n);
                VERIFIER(n >= 14 && e < 0.25);
                ge_epoch_obs_free(&tri1);
            }
        }
        if (r3 == GC_OK) ge_epoch_obs_free(&plan_sans);
        if (r4 == GC_OK) ge_epoch_obs_free(&plan_avec);
        if (r1 == GC_OK) ge_epoch_obs_free(&sans);
        if (r2 == GC_OK) ge_epoch_obs_free(&avec);
    }
    reseau_fermer(&r);
    /* Terrain plat : pas d'estimation. */
    ok = reseau_ouvrir(&r, VP_SC_CALME, 60.0, 34.0, 720.0, 700);
    VERIFIER(ok);
    if (ok) {
        vp_altitude alt;
        VERIFIER(vp_tropo_altitude(&r.core, &r.ep, r.s->run.receivers[0].truth[r.k].t, 0, nullptr, r.coords, VP_N_BASES, true, &alt) == GC_NONE);
        VERIFIER(alt.etendue_m < 1.0);
    }
    reseau_fermer(&r);
}

/* Septième piste : krigeage à dérive plane dans la fabrication « plan ». Il passe exactement par
 * les bases (au point d'une base, la station virtuelle est cette base portée par le réseau), et
 * par temps calme il reste à quelques millimètres du plan des moindres carrés. */
static void le_krigeage_du_plan_passe_par_les_bases_et_suit_le_plan_par_temps_calme(void)
{
    reseau r;
    bool ok = reseau_ouvrir(&r, VP_SC_CALME, 60.0, 34.0, 820.0, 800);
    VERIFIER(ok);
    if (ok) {
        bool utiles[VP_N_BASES];
        for (size_t q = 0; q < VP_N_BASES; q++) utiles[q] = r.bases[q] != nullptr;
        vp_modele krige = {.krigeage = true};
        double pos[3];
        gv_demande d = demande_rover(&r, pos);
        /* Au point du rover : tous les satellites krigés ; écart au plan : une fraction de cycle. */
        ge_epoch_obs plan, kr;
        vp_fabrique_info ip, ik;
        int r1 = vp_fabriquer_plan(&r.core, &r.ep, &d, 0, utiles, true, 0.05, 0.0, 0.0, &plan, &ip);
        int r2 = vp_fabriquer_plan_m(&r.core, &r.ep, &d, 0, utiles, true, 0.05, 0.0, 0.0, &krige, &kr, &ik);
        VERIFIER(r1 == GC_OK && r2 == GC_OK);
        if (r1 == GC_OK && r2 == GC_OK) {
            VERIFIER(ip.n_kriges == 0 && ik.n_kriges == ik.n_sat && ik.n_sat == ip.n_sat && ik.n_sat >= 7);
            size_t n;
            double e = ecart_au_groupe(&plan, &kr, &n);
            VERIFIER(n >= 14 && e < 0.15);
        }
        if (r1 == GC_OK) ge_epoch_obs_free(&plan);
        if (r2 == GC_OK) ge_epoch_obs_free(&kr);
        /* Au point de la base 2 : le krigeage rend la base 2 vue du réseau (transport direct de
         * l'ancre vers elle), au centième de cycle ; le plan des moindres carrés, lui, s'en écarte. */
        gv_demande db = d;
        memcpy(db.position, r.reperes[2], sizeof db.position);
        db.est_m = r.coords[4];
        db.nord_m = r.coords[5];
        ge_epoch_obs direct;
        int r3 = vp_fabriquer_direct(&r.core, &r.ep, &r.s->run.nav, r.bases, VP_N_BASES, 0, 2, nullptr, 0, true, &direct);
        r1 = vp_fabriquer_plan(&r.core, &r.ep, &db, 0, utiles, true, 0.0, 0.0, 0.0, &plan, &ip);
        r2 = vp_fabriquer_plan_m(&r.core, &r.ep, &db, 0, utiles, true, 0.0, 0.0, 0.0, &krige, &kr, &ik);
        VERIFIER(r1 == GC_OK && r2 == GC_OK && r3 == GC_OK);
        if (r1 == GC_OK && r2 == GC_OK && r3 == GC_OK) {
            size_t n, np;
            double ek = ecart_au_groupe(&direct, &kr, &n), ep = ecart_au_groupe(&direct, &plan, &np);
            VERIFIER(n >= 14 && ek < 0.01);
            VERIFIER(ep > ek);
        }
        if (r1 == GC_OK) ge_epoch_obs_free(&plan);
        if (r2 == GC_OK) ge_epoch_obs_free(&kr);
        if (r3 == GC_OK) ge_epoch_obs_free(&direct);
    }
    reseau_fermer(&r);
}

static int constat_moindres_carres(void)
{
    reseau r;
    if (!reseau_ouvrir(&r, VP_SC_CALME, 30.0, 12.5, 720.0, 700)) return 1;
    double pos[3];
    gv_demande d = demande_rover(&r, pos);
    ge_msm7_encoder e1, e2;
    ge_msm7_encoder_init(&e1);
    ge_msm7_encoder_init(&e2);
    gv_synthese lin, mc;
    int r1 = gv_synthetiser(&r.core, &r.ep, &d, &e1, &lin);
    d.methode = GV_MOINDRES_CARRES;
    int r2 = gv_synthetiser(&r.core, &r.ep, &d, &e2, &mc);
    printf("Réseau du banc (7 bases, côté 30 km), temps calme, rover à 12,5 km, époque 700 s.\n");
    printf("gv_synthetiser, méthode linéaire : code %d ; méthode moindres carrés : code %d\n", r1, r2);
    if (r1 == GC_OK && r2 == GC_OK) {
        size_t n;
        double e = ecart_au_groupe(&lin.epoch, &mc.epoch, &n);
        printf("Station virtuelle « moindres carrés » moins station « linéaire », premier signal de chaque satellite :\n");
        for (size_t i = 0; i < mc.epoch.n_sats; i++) {
            const ge_obs_signal *g = &mc.epoch.sats[i].signals[0], *gl = signal_de(&lin.epoch, mc.epoch.sats[i].sat, g->sig);
            char nom[8];
            gc_sat_format(mc.epoch.sats[i].sat, nom, sizeof nom);
            if (gl) printf("  %s bande %u : code %+.3f m, phase %+.3f cycles\n", nom, g->sig.band, g->code - gl->code, g->phase - gl->phase);
        }
        printf("Plus grand écart de phase entre satellites d'un même signal (un rover ne l'élimine pas) : %.1f cycles sur %zu signaux.\n", e, n);
        printf("Attendu si les deux méthodes s'accordaient : une fraction de cycle.\n");
    }
    if (r1 == GC_OK) gv_synthese_free(&lin);
    if (r2 == GC_OK) gv_synthese_free(&mc);
    ge_msm7_encoder_free(&e1);
    ge_msm7_encoder_free(&e2);
    reseau_fermer(&r);
    return 0;
}

static size_t compter_sys(const ge_epoch_obs *e, gc_constellation sys)
{
    size_t n = 0;
    for (size_t i = 0; i < e->n_sats; i++) n += e->sats[i].sat.sys == sys ? 1 : 0;
    return n;
}

/* Vrai si tous les signaux du satellite `i` de `a` sont dans `b`, aux mêmes valeurs exactement. */
static bool memes_signaux(const ge_epoch_obs *a, size_t i, const ge_epoch_obs *b)
{
    const ge_sat_obs *sa = &a->sats[i], *sb = ge_epoch_obs_sat(b, sa->sat);
    if (!sb || sb->n_signals != sa->n_signals || sb->has_glo_channel != sa->has_glo_channel || sb->glo_channel != sa->glo_channel) return false;
    for (size_t q = 0; q < sa->n_signals; q++) {
        const ge_obs_signal *x = &sa->signals[q], *y = ge_sat_obs_signal(sb, x->sig);
        if (!y || x->has_code != y->has_code || x->has_phase != y->has_phase || x->code != y->code || x->phase != y->phase) return false;
    }
    return true;
}

static void glonass_est_porte_depuis_l_ancre_sans_correction_de_reseau(void)
{
    /* Scène à quatre constellations. Le cœur réseau du dépôt ne traite pas GLONASS : la station virtuelle du
     * triangle n'en porte pas. Avec `glonass_ancre`, les satellites GLONASS de l'ancre s'ajoutent, portés au point
     * comme le fait la proximité (aucune correction de réseau) ; les autres satellites ne changent pas d'un bit ; au-delà
     * de la distance limite, rien n'est ajouté. */
    vp_reglages_scene rs = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 0.0, .duree_s = 720.0,
                            .distances_km = {12.5}, .n_rovers = 1, .systemes = VP_SYS_TOUT};
    reseau r;
    bool ok = reseau_ouvrir_avec(&r, &rs, 700);
    VERIFIER(ok);
    if (ok) {
        double pos[3];
        gv_demande d = demande_rover(&r, pos);
        ge_epoch_obs sans, avec, proche, loin, plan;
        vp_fabrique_info is, ia, il, ip;
        vp_modele m0 = {0}, m1 = {.glonass_ancre = true}, m2 = {.glonass_ancre = true, .glonass_ancre_max_m = 5000.0};
        int r0 = vp_fabriquer_triangle_m(&r.core, &r.ep, &d, SIZE_MAX, &m0, &sans, &is);
        int r1 = vp_fabriquer_triangle_m(&r.core, &r.ep, &d, SIZE_MAX, &m1, &avec, &ia);
        int r2 = vp_fabriquer_triangle_m(&r.core, &r.ep, &d, SIZE_MAX, &m2, &loin, &il);
        VERIFIER(r0 == GC_OK && r1 == GC_OK && r2 == GC_OK);
        if (r0 == GC_OK && r1 == GC_OK && r2 == GC_OK) {
            int rp = vp_fabriquer_proche(&r.core, &d, ia.ancrage, &proche, nullptr);
            VERIFIER(rp == GC_OK && is.ancrage == ia.ancrage);
            /* Sans l'option : aucun satellite GLONASS, alors que l'ancre en voit. */
            size_t glo_ancre = compter_sys(r.bases[ia.ancrage], GC_GLONASS);
            VERIFIER(glo_ancre >= 4 && compter_sys(&sans, GC_GLONASS) == 0 && compter_sys(&sans, GC_GPS) >= 4);
            /* Avec : les mêmes satellites du réseau, au bit près, et ceux de GLONASS en plus. */
            VERIFIER(compter_sys(&avec, GC_GLONASS) == glo_ancre && avec.n_sats == sans.n_sats + glo_ancre);
            for (size_t i = 0; i < sans.n_sats; i++) VERIFIER(memes_signaux(&sans, i, &avec));
            /* Les satellites GLONASS ajoutés sont ceux de la proximité, exactement : géométrie, troposphère du modèle,
             * antenne, et rien du réseau. Leur canal de fréquence suit. */
            if (rp == GC_OK) {
                for (size_t i = 0; i < avec.n_sats; i++) {
                    if (avec.sats[i].sat.sys != GC_GLONASS) continue;
                    VERIFIER(avec.sats[i].has_glo_channel && avec.sats[i].n_signals == 2);
                    VERIFIER(memes_signaux(&avec, i, &proche));
                }
                ge_epoch_obs_free(&proche);
            }
            /* Le bilan (incertitudes du réseau) ne compte pas ces satellites. */
            VERIFIER(ia.sigma_iono_m == is.sigma_iono_m && ia.sigma_nondisp_m == is.sigma_nondisp_m && ia.n_sat == avec.n_sats);
            /* Limite de 5 km, rover à 12,5 km : comme sans l'option. */
            VERIFIER(loin.n_sats == sans.n_sats && compter_sys(&loin, GC_GLONASS) == 0);
            /* Le plan des bases fait de même. */
            bool utiles[VP_N_BASES];
            for (size_t q = 0; q < VP_N_BASES; q++) utiles[q] = true;
            int rpl = vp_fabriquer_plan_m(&r.core, &r.ep, &d, ia.ancrage, utiles, true, 0.0, 0.0, 0.0, &m1, &plan, &ip);
            VERIFIER(rpl == GC_OK);
            if (rpl == GC_OK) {
                VERIFIER(compter_sys(&plan, GC_GLONASS) == glo_ancre && ip.appui == VP_APPUI_PLAN);
                for (size_t i = 0; i < plan.n_sats; i++)
                    if (plan.sats[i].sat.sys == GC_GLONASS) VERIFIER(memes_signaux(&plan, i, &avec));
                ge_epoch_obs_free(&plan);
            }
        }
        if (r0 == GC_OK) ge_epoch_obs_free(&sans);
        if (r1 == GC_OK) ge_epoch_obs_free(&avec);
        if (r2 == GC_OK) ge_epoch_obs_free(&loin);
    }
    reseau_fermer(&r);
}

/* L'en-tête de vp_champ_courbure : un point hors du triangle est accepté, et une surface n'est rendue que si son gain
 * reste sous la limite (constat : le comportement n'a pas changé). */
static void la_courbure_accepte_un_point_hors_du_triangle_dans_la_limite_du_gain(void)
{
    reseau r;
    bool ok = reseau_ouvrir(&r, VP_SC_CALME, 30.0, 12.5, 720.0, 700);
    VERIFIER(ok);
    size_t dehors = 0;
    for (size_t t = 0; ok && t < r.core.n_triangles; t++) {
        const size_t *som = r.core.triangles[t].stations;
        const double *a = &r.coords[2 * som[0]], *b = &r.coords[2 * som[1]], *c = &r.coords[2 * som[2]];
        /* Près du triangle, puis très loin ; de l'autre côté du milieu de [b, c] à chaque fois. */
        for (int loin = 0; loin < 2; loin++) {
            double pas = loin ? 20.0 : 0.05;
            double p[2] = {0.5 * (b[0] + c[0]) + pas * (0.5 * (b[0] + c[0]) - a[0]), 0.5 * (b[1] + c[1]) + pas * (0.5 * (b[1] + c[1]) - a[1])};
            double w[3];
            VERIFIER(gv_poids_barycentriques(a, b, c, p, w) == GC_OK && w[0] < 0.0);
            vp_courbure_sat *cs = nullptr;
            size_t n = 0;
            VERIFIER(vp_champ_courbure(&r.core, &r.ep, r.coords, VP_N_BASES, t, p[0], p[1], &cs, &n) == GC_OK);
            for (size_t i = 0; i < n; i++) VERIFIER(cs[i].gain <= VP_CHAMP_GAIN_MAX);
            if (loin)
                VERIFIER(n == 0);
            else
                dehors += n;
            free(cs);
        }
    }
    VERIFIER(dehors > 0);
    if (ok) {
        vp_courbure_sat *cs = nullptr;
        size_t n = 0;
        VERIFIER(vp_champ_courbure(&r.core, &r.ep, r.coords, VP_N_BASES, r.core.n_triangles, 0.0, 0.0, &cs, &n) == GC_NONE);
    }
    reseau_fermer(&r);
}

/* Sans table des niveaux (GLONASS, ou aucun niveau), le seul signe d'un saut venu d'un MSM est le temps de
 * verrouillage qui recule. */
static void un_verrouillage_qui_recule_est_un_saut_pour_la_session(void)
{
    vp_session *s = nullptr;
    VERIFIER(vp_session_creer(&s) == GC_OK);
    static const uint64_t recu[4] = {500000, 501000, 0, 1000};
    for (int k = 0; s && k < 4; k++) {
        ge_epoch_obs e = {.t = {.sec = 1447000000 + k}};
        ge_sat_obs so = {.sat = gc_sat_new(GC_GLONASS, 5), .has_glo_channel = true, .glo_channel = 1};
        ge_obs_signal g = {.sig = gc_signal_new(1, 'C'), .has_code = true, .code = 2.1e7, .has_phase = true, .phase = 1.12e8 + (k >= 2 ? 1234.5 : 0.0),
                           .has_lock = true, .lock_ms = recu[k]};
        VERIFIER(ge_sat_obs_push(&so, &g) == GC_OK && ge_epoch_obs_push(&e, &so) == GC_OK);
        ge_sat_obs_free(&so);
        vp_emission b;
        VERIFIER(vp_session_emettre(s, nullptr, 0, 0, (double)k, &e, &b) == GC_OK && b.signaux == 1);
        const ge_obs_signal *x = &e.sats[0].signals[0];
        VERIFIER(x->slip == (k == 0 || k == 2) && b.sauts == (x->slip ? 1u : 0u));
        VERIFIER(x->has_lock && x->lock_ms == (k % 2 ? 1000u : 0u));
        ge_epoch_obs_free(&e);
    }
    vp_session_liberer(s);
}

/* Même règle au retour d'une absence : 15 s de verrouillage après 30 s sans phase, c'est un arc neuf, même si elles
 * dépassent le dernier verrouillage vu (10 s) ; 40 s, c'est le même arc. */
static void un_verrouillage_plus_court_que_l_absence_est_un_saut_pour_la_session(void)
{
    static const uint64_t retour_ms[2] = {15000, 40000};
    for (int essai = 0; essai < 2; essai++) {
        vp_session *s = nullptr;
        VERIFIER(vp_session_creer(&s) == GC_OK);
        for (int k = 0; s && k <= 42; k++) {
            if (k > 10 && k < 40) continue;
            ge_epoch_obs e = {.t = {.sec = 1447000000 + k}};
            ge_sat_obs so = {.sat = gc_sat_new(GC_GLONASS, 5), .has_glo_channel = true, .glo_channel = 1};
            ge_obs_signal g = {.sig = gc_signal_new(1, 'C'), .has_code = true, .code = 2.1e7, .has_phase = true,
                               .phase = 1.12e8 + (k >= 40 && essai == 0 ? 777.0 : 0.0), .has_lock = true,
                               .lock_ms = k <= 10 ? 1000u * (uint64_t)k : retour_ms[essai] + 1000u * (uint64_t)(k - 40)};
            VERIFIER(ge_sat_obs_push(&so, &g) == GC_OK && ge_epoch_obs_push(&e, &so) == GC_OK);
            ge_sat_obs_free(&so);
            vp_emission b;
            VERIFIER(vp_session_emettre(s, nullptr, 0, 0, (double)k, &e, &b) == GC_OK && b.signaux == 1);
            const ge_obs_signal *x = &e.sats[0].signals[0];
            VERIFIER(x->slip == (k == 0 || (k == 40 && essai == 0)));
            VERIFIER(x->has_lock && x->lock_ms == 1000u * (uint64_t)(k >= 40 && essai == 0 ? k - 40 : k));
            ge_epoch_obs_free(&e);
        }
        vp_session_liberer(s);
    }
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "constat-moindres-carres") == 0) return constat_moindres_carres();
    ESSAI(la_fabrication_vbs_plus_est_identique_a_la_fabrication_portee);
    ESSAI(la_proximite_est_la_base_seule_vue_du_point);
    ESSAI(un_changement_d_ancre_ne_fait_sauter_aucune_phase);
    ESSAI(un_saut_de_cycle_de_l_ancre_n_est_jamais_emis_et_son_niveau_revient_juste);
    ESSAI(une_ancre_qui_se_tait_est_remplacee_sans_saut_de_phase);
    ESSAI(la_proximite_porte_la_troposphere_du_point);
    ESSAI(dans_un_reseau_troue_le_plan_sert_sans_triangle_et_mesure_la_courbure);
    ESSAI(hors_du_reseau_le_plan_mesure_son_extrapolation);
    ESSAI(la_pente_d_altitude_se_mesure_avec_du_relief_et_pas_sans);
    ESSAI(le_krigeage_du_plan_passe_par_les_bases_et_suit_le_plan_par_temps_calme);
    ESSAI(glonass_est_porte_depuis_l_ancre_sans_correction_de_reseau);
    ESSAI(la_courbure_accepte_un_point_hors_du_triangle_dans_la_limite_du_gain);
    ESSAI(un_verrouillage_qui_recule_est_un_saut_pour_la_session);
    ESSAI(un_verrouillage_plus_court_que_l_absence_est_un_saut_pour_la_session);
    printf("%d essais, %d vérifications en échec\n", essais, echecs);
    return echecs ? 1 : 0;
}
