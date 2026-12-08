/* libFuzzer : veille à seuils adaptatifs (src/vp_adapt.c) et hauteur à troposphère commune (src/vp_commune.c).
 *  - vp_adapt : réglages quelconques (refusés hors domaine), puis une suite d'époques aux instants et aux
 *    déplacements quelconques (non finis, temps qui recule, trous). Jamais de lecture hors bornes ; un état rendu est
 *    cohérent : bruit au moins égal au plancher, cumuls positifs ou nuls, une base signalée a une cause.
 *  - vp_commune : un réseau et une époque quelconques (liaisons vers des bases inconnues, élévations et mesures non
 *    finies, trop peu de satellites). Une époque résolue rend des hauteurs finies. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "vbs_plus/vp_adapt.h"
#include "vbs_plus/vp_commune.h"

static double valeur(const uint8_t *o)
{
    static const double speciales[6] = {0.0, 1e300, -1e300, 1e-300, 0.5, -0.02};
    if (o[0] < 6) return speciales[o[0]];
    if (o[0] == 6) return NAN;
    if (o[0] == 7) return INFINITY;
    if (o[0] == 8) return -INFINITY;
    return ((double)o[1] - 128.0) * pow(10.0, (double)(o[0] % 9) - 5.0);
}

static void adapt(const uint8_t *d, size_t n)
{
    if (n < 20) return;
    vp_reglages_adapt r;
    vp_reglages_adapt_defaut(&r);
    r.pas_s = 1.0 + (double)(d[0] % 30);
    r.fenetre_s = r.pas_s * (double)(2 + d[1] % 60);
    r.retard_s = r.pas_s * (double)(d[2] % 20);
    r.etabli_s = r.pas_s * (double)(d[3] % 40);
    r.kappa = 0.5 + (double)(d[4] % 8);
    r.seuil = 1.0 + (double)d[5];
    r.retour_s = r.pas_s * (double)(d[6] % 10);
    r.voisines_min = d[7] % 5;
    r.plan = d[8] & 1;
    r.haut = d[8] & 2;
    if (d[9] > 250) r.pas_s = valeur(d + 10); /* réglage hors domaine : refus attendu, ou accepté s'il est valable */
    size_t nb = 1 + d[12] % (VP_ADAPT_MAX_BASES + 1);
    vp_adapt *a = nullptr;
    int rc = vp_adapt_creer(&r, nb, &a);
    if (rc != GC_OK) {
        if (a) abort();
        return;
    }
    double t = 0.0;
    const uint8_t *p = d + 13;
    size_t reste = n - 13;
    while (reste >= 4) {
        /* Une époque : un pas de temps, puis par base un drapeau et trois valeurs tant qu'il reste des octets. */
        t += p[0] < 240 ? (double)(p[0] % 40) : (p[0] < 250 ? -(double)p[1] : valeur(p + 1));
        p += 3;
        reste -= 3;
        double enu[VP_ADAPT_MAX_BASES][3] = {{0.0}};
        bool lue[VP_ADAPT_MAX_BASES] = {false};
        for (size_t b = 0; b < nb && reste >= 7; b++) {
            lue[b] = p[0] & 1;
            for (int c = 0; c < 3; c++) enu[b][c] = valeur(p + 1 + 2 * c);
            p += 7;
            reste -= 7;
        }
        size_t nouvelles = 0;
        if (vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, &nouvelles) != GC_OK) abort();
        if (nouvelles > nb) abort();
        for (size_t b = 0; b < nb; b++) {
            vp_adapt_base e;
            if (!vp_adapt_etat(a, b, &e)) abort();
            if (!(e.cumul_plan >= 0.0) || !(e.cumul_haut >= 0.0)) abort();
            if (e.signalee && e.cause == VP_ADAPT_RIEN) abort();
            if (e.lue && e.etablie)
                for (int c = 0; c < 3; c++)
                    if (!(e.sigma_m[c] >= r.plancher_m)) abort();
        }
        if (reste > 0 && (p[0] & 0xF0) == 0xF0) vp_adapt_oublier(a, p[0] & 0x0F);
    }
    vp_adapt_liberer(a);
}

#define LIENS 12
#define SATS 10

static void commune(const uint8_t *d, size_t n)
{
    if (n < 30) return;
    size_t nb = 1 + d[0] % (VP_COMMUNE_MAX_BASES + 1);
    double enh[VP_COMMUNE_MAX_BASES + 1][3];
    for (size_t b = 0; b <= VP_COMMUNE_MAX_BASES; b++)
        for (int z = 0; z < 3; z++) enh[b][z] = d[1] & 1 ? valeur(d + 2 + (b + (size_t)z) % 10) : 30.0 * sin((double)(b * 3 + (size_t)z) + (double)d[2]);
    vp_reglages_commune r;
    vp_reglages_commune_defaut(&r);
    r.sats_min = d[12] % 12;
    r.liaisons_min = d[13] % 8;
    r.altitude = d[14] & 1;
    r.sans_tropo = d[14] & 2;
    r.masque_deg = (double)(d[15] % 40);
    vp_commune *c = nullptr;
    if (vp_commune_creer(&r, nb, (const double (*)[3])enh, &c) != GC_OK) {
        if (c) abort();
        return;
    }
    ge_net_link liens[LIENS];
    ge_sat_correction sats[LIENS][SATS];
    ge_link_epoch le[LIENS];
    memset(liens, 0, sizeof liens);
    memset(sats, 0, sizeof sats);
    const uint8_t *p = d + 16;
    size_t reste = n - 16, nl = 0;
    for (; nl < LIENS && reste >= 3; nl++) {
        liens[nl].a = p[0] % 20; /* parfois une base inconnue */
        liens[nl].b = p[1] % 20;
        size_t ns = p[2] % (SATS + 1);
        p += 3;
        reste -= 3;
        size_t i = 0;
        for (; i < ns && reste >= 5; i++) {
            sats[nl][i].sat = gc_sat_new(p[0] & 1 ? GC_GALILEO : GC_GPS, (uint8_t)(1 + p[0] % 30));
            sats[nl][i].el_deg = p[1] < 250 ? (double)(p[1] % 100) : valeur(p + 2);
            sats[nl][i].nondisp_m = valeur(p + 3);
            p += 5;
            reste -= 5;
        }
        le[nl] = (ge_link_epoch){.link = d[1] & 2 ? nl + (size_t)(d[3] % 3) : nl, .n_sats = i, .sats = sats[nl], .n_corr = i};
    }
    ge_net_core core = {0};
    core.links = liens;
    core.n_links = nl;
    ge_net_epoch ep = {.links = le, .n_links = nl};
    if (vp_commune_epoque(c, &core, &ep, nullptr, nullptr) != GC_OK) abort();
    if (vp_commune_resolue(c)) {
        double g[3], rms;
        size_t mesures;
        if (!vp_commune_tropo(c, g, &mesures, &rms) || mesures == 0 || !(rms >= 0.0)) abort();
        for (size_t b = 0; b < nb; b++) {
            double h, s;
            if (vp_commune_hauteur(c, b, &h, &s) && (!isfinite(h) || !(s >= 0.0))) abort();
        }
    }
    vp_commune_liberer(c);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1) return 0;
    if (data[0] & 1) adapt(data + 1, size - 1);
    else commune(data + 1, size - 1);
    return 0;
}
