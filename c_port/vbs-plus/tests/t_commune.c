/* Essais de la hauteur des bases à troposphère commune (src/vp_commune.c), sur un réseau fabriqué : sept bases (une
 * au centre, six autour à 40 km), douze liaisons, douze satellites par liaison (six GPS, six Galileo). La part non
 * dispersive de chaque satellite est posée à la main : horloge de la liaison et de la constellation, différence de
 * hauteur des deux bases fois le sinus de l'élévation (en moins : une antenne qui monte se rapproche du satellite),
 * différence de retard zénithal divisée par ce sinus, bruit borné et répétable. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "vbs_plus/vp_commune.h"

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

#define N_BASES 7
#define N_LIENS 12
#define N_SATS 12
#define PI 3.14159265358979323846

static const size_t LIENS[N_LIENS][2] = {{0, 1}, {0, 2}, {0, 3}, {0, 4}, {0, 5}, {0, 6}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 6}, {6, 1}};
static const double ELEVATIONS[N_SATS] = {17.0, 22.0, 28.0, 35.0, 41.0, 48.0, 55.0, 62.0, 68.0, 74.0, 80.0, 86.0};
/* Est, nord, altitude (km) : le centre, puis six bases à 40 km, à des altitudes différentes. */
static const double ENH[N_BASES][3] = {{0.0, 0.0, 0.15},     {40.0, 0.0, 0.40},     {20.0, 34.64, 0.10}, {-20.0, 34.64, 0.90},
                                       {-40.0, 0.0, 0.25}, {-20.0, -34.64, 0.05}, {20.0, -34.64, 1.50}};

/* Bruit répétable, entre −1 et 1. */
static double bruit(uint64_t a, uint64_t b, uint64_t c)
{
    uint64_t x = a * 0x9E3779B97F4A7C15ull ^ (b + 0x632BE59BD9B4E019ull) * 0xD6E8FEB86659FD93ull ^ c * 0xA24BAED4963EE407ull;
    x ^= x >> 32;
    x *= 0xD6E8FEB86659FD93ull;
    x ^= x >> 29;
    return (double)(x % 2000001u) / 1.0e6 - 1.0;
}

typedef struct {
    ge_net_link liens[N_LIENS];
    ge_net_core core;
    ge_sat_correction sats[N_LIENS][N_SATS];
    ge_link_epoch le[N_LIENS];
    ge_net_epoch ep;
} reseau;

static void reseau_creer(reseau *r)
{
    memset(r, 0, sizeof *r);
    for (size_t q = 0; q < N_LIENS; q++) {
        r->liens[q].a = LIENS[q][0];
        r->liens[q].b = LIENS[q][1];
        r->liens[q].len_m = 40e3;
        r->le[q] = (ge_link_epoch){.link = q, .n_sats = N_SATS, .n_wl = N_SATS, .n_nl = N_SATS, .sats = r->sats[q], .n_corr = N_SATS};
    }
    r->core.links = r->liens;
    r->core.n_links = N_LIENS;
    r->ep.links = r->le;
    r->ep.n_links = N_LIENS;
}

/* Remplit l'époque `k` : hauteurs `h` des bases (m), retard zénithal `ztd` de chaque base (m), bruit d'amplitude
 * `sigma` (m). Une élévation qui dérive lentement, une horloge quelconque par liaison et par constellation. */
static void epoque(reseau *r, size_t k, const double *h, const double *ztd, double sigma)
{
    for (size_t q = 0; q < N_LIENS; q++) {
        size_t a = LIENS[q][0], b = LIENS[q][1];
        double horloge = 2866.0 + 7.0 * (double)q + 0.3 * sin(0.01 * (double)k);
        r->le[q].n_corr = N_SATS;
        for (size_t i = 0; i < N_SATS; i++) {
            double el = ELEVATIONS[i] + 0.002 * (double)k * (i % 2 ? 1.0 : -1.0);
            double se = sin(el * PI / 180.0);
            r->sats[q][i] = (ge_sat_correction){.sat = gc_sat_new(i % 2 ? GC_GALILEO : GC_GPS, (uint8_t)(1 + i)),
                                                .el_deg = el,
                                                .nondisp_m = horloge + (i % 2 ? 254.6 : 0.0) - (h[b] - h[a]) * se + (ztd[b] - ztd[a]) / se +
                                                             sigma * bruit(k, q, i)};
        }
    }
}

/* Retard zénithal d'un plan : pentes est et nord et terme d'altitude (m par km). */
static void plan(const double pente[3], double ztd[N_BASES])
{
    for (size_t b = 0; b < N_BASES; b++) ztd[b] = 2.3 + pente[0] * ENH[b][0] + pente[1] * ENH[b][1] + pente[2] * ENH[b][2];
}

static double moyenne(const double *h)
{
    double m = 0.0;
    for (size_t b = 0; b < N_BASES; b++) m += h[b];
    return m / N_BASES;
}

static void les_hauteurs_et_la_troposphere_commune_sont_retrouvees(void)
{
    reseau r;
    reseau_creer(&r);
    vp_commune *c = nullptr;
    VERIFIER(vp_commune_creer(nullptr, N_BASES, ENH, &c) == GC_OK);
    if (!c) return;
    VERIFIER(!vp_commune_resolue(c));
    /* Sans bruit : les hauteurs (à leur moyenne près) et les trois termes de la troposphère sont exacts, quelles que
     * soient les horloges des liaisons. */
    const double h[N_BASES] = {0.030, -0.012, 0.045, 0.0, -0.070, 0.021, 0.008}, pente[3] = {0.0006, -0.0004, -0.045};
    double ztd[N_BASES], g[3], rms;
    size_t mesures;
    plan(pente, ztd);
    epoque(&r, 7, h, ztd, 0.0);
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_resolue(c));
    for (size_t b = 0; b < N_BASES; b++) {
        double x = 0.0, s = 0.0;
        VERIFIER(vp_commune_hauteur(c, b, &x, &s) && fabs(x - (h[b] - moyenne(h))) < 1e-9 && s > 0.0 && s < 5e-3); /* plancher d'un millimètre de bruit supposé */
    }
    VERIFIER(vp_commune_tropo(c, g, &mesures, &rms) && mesures == N_LIENS * N_SATS && rms < 1e-6);
    for (int z = 0; z < 3; z++) VERIFIER(fabs(g[z] - pente[z]) < 1e-9);
    /* Avec 3 mm de bruit par satellite : hauteurs au centimètre près à chaque époque (la hauteur et la troposphère se
     * ressemblent : le bruit est amplifié), écart-type annoncé de quelques millimètres. */
    double pire = 0.0, sigma_max = 0.0;
    for (size_t k = 0; k < 200; k++) {
        epoque(&r, k, h, ztd, 0.003);
        VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_resolue(c));
        for (size_t b = 0; b < N_BASES; b++) {
            double x = 0.0, s = 0.0;
            VERIFIER(vp_commune_hauteur(c, b, &x, &s));
            pire = fmax(pire, fabs(x - (h[b] - moyenne(h))));
            sigma_max = fmax(sigma_max, s);
        }
    }
    VERIFIER(pire < 0.02 && pire > 0.002 && sigma_max > 0.0003 && sigma_max < 0.006);
    VERIFIER(vp_commune_tropo(c, g, &mesures, &rms) && rms > 0.0005 && rms < 0.003);
    VERIFIER(!vp_commune_hauteur(c, N_BASES, nullptr, nullptr) && vp_commune_hauteur(c, 0, nullptr, nullptr));
    vp_commune_liberer(c);
}

static void une_hauteur_qui_change_se_lit_sur_sa_base_et_la_troposphere_qui_change_ne_touche_pas_les_hauteurs(void)
{
    reseau r;
    reseau_creer(&r);
    vp_commune *c = nullptr;
    VERIFIER(vp_commune_creer(nullptr, N_BASES, ENH, &c) == GC_OK);
    if (!c) return;
    double h[N_BASES] = {0}, ztd[N_BASES], avant[N_BASES] = {0}, apres[N_BASES] = {0};
    const double p0[3] = {0.0002, 0.0001, -0.03}, p1[3] = {-0.0009, 0.0012, -0.06};
    plan(p0, ztd);
    epoque(&r, 0, h, ztd, 0.0);
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK);
    for (size_t b = 0; b < N_BASES; b++) VERIFIER(vp_commune_hauteur(c, b, &avant[b], nullptr));
    /* La base 3 monte de 5 cm, et le plan de la troposphère change du tout au tout (un front passe) : la base 3 lit
     * ses 5 cm (moins un septième, la moyenne), les autres ne bougent que de la moyenne. */
    h[3] = 0.05;
    plan(p1, ztd);
    epoque(&r, 1, h, ztd, 0.0);
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK);
    for (size_t b = 0; b < N_BASES; b++) {
        VERIFIER(vp_commune_hauteur(c, b, &apres[b], nullptr));
        double attendu = (b == 3 ? 0.05 : 0.0) - 0.05 / N_BASES;
        VERIFIER(fabs(apres[b] - avant[b] - attendu) < 1e-9);
    }
    /* Écart propre à la base 3 par rapport à la médiane des autres : les 5 cm entiers. */
    VERIFIER(fabs((apres[3] - avant[3]) - (apres[0] - avant[0]) - 0.05) < 1e-9);
    vp_commune_liberer(c);
}

static void une_troposphere_qui_n_est_pas_un_plan_passe_en_partie_dans_la_hauteur(void)
{
    /* Limite connue, mesurée ici : 1 cm de retard zénithal de plus sur une seule base (une cellule humide), que le
     * plan ne peut pas décrire, se lit pour l'essentiel comme une hauteur de cette base (le retard divisé par le
     * sinus de l'élévation ressemble à une hauteur fois ce sinus, au signe près, sur la plage des élévations) et
     * déplace un peu les autres. */
    reseau r;
    reseau_creer(&r);
    vp_commune *c = nullptr;
    VERIFIER(vp_commune_creer(nullptr, N_BASES, ENH, &c) == GC_OK);
    if (!c) return;
    double h[N_BASES] = {0}, ztd[N_BASES], x0 = 0.0, x1 = 0.0, autre0 = 0.0, autre1 = 0.0;
    const double p[3] = {0.0, 0.0, 0.0};
    plan(p, ztd);
    epoque(&r, 0, h, ztd, 0.0);
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_hauteur(c, 2, &x0, nullptr) && vp_commune_hauteur(c, 5, &autre0, nullptr));
    ztd[2] += 0.01;
    epoque(&r, 0, h, ztd, 0.0);
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_hauteur(c, 2, &x1, nullptr) && vp_commune_hauteur(c, 5, &autre1, nullptr));
    double propre = (x1 - x0) - (autre1 - autre0);
    VERIFIER(fabs(propre) > 0.005 && fabs(propre) < 0.05);
    /* Sans aucune troposphère estimée, le même centimètre pèse autant : le plan n'aggrave rien. */
    vp_reglages_commune rg;
    vp_reglages_commune_defaut(&rg);
    rg.sans_tropo = true;
    vp_commune *nu = nullptr;
    VERIFIER(vp_commune_creer(&rg, N_BASES, ENH, &nu) == GC_OK);
    if (nu) {
        double y0 = 0.0, y1 = 0.0;
        ztd[2] -= 0.01;
        epoque(&r, 0, h, ztd, 0.0);
        VERIFIER(vp_commune_epoque(nu, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_hauteur(nu, 2, &y0, nullptr));
        ztd[2] += 0.01;
        epoque(&r, 0, h, ztd, 0.0);
        VERIFIER(vp_commune_epoque(nu, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_hauteur(nu, 2, &y1, nullptr));
        VERIFIER(fabs(y1 - y0) > 0.005);
        /* …mais sans troposphère estimée, un simple plan incliné passe tout entier dans les hauteurs : c'est ce que la
         * troposphère commune retire. */
        const double incline[3] = {0.0010, 0.0, 0.0};
        double hb[N_BASES] = {0};
        plan(incline, ztd);
        epoque(&r, 0, h, ztd, 0.0);
        VERIFIER(vp_commune_epoque(nu, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK);
        double pire_nu = 0.0, pire_plan = 0.0;
        for (size_t b = 0; b < N_BASES; b++) {
            VERIFIER(vp_commune_hauteur(nu, b, &hb[b], nullptr));
            pire_nu = fmax(pire_nu, fabs(hb[b]));
            VERIFIER(vp_commune_hauteur(c, b, &hb[b], nullptr));
            pire_plan = fmax(pire_plan, fabs(hb[b]));
        }
        VERIFIER(pire_nu > 0.03 && pire_plan < 1e-9);
    }
    vp_commune_liberer(nu);
    vp_commune_liberer(c);
}

static void les_liaisons_non_lues_et_les_bases_isolees(void)
{
    reseau r;
    reseau_creer(&r);
    vp_commune *c = nullptr;
    VERIFIER(vp_commune_creer(nullptr, N_BASES, ENH, &c) == GC_OK);
    if (!c) return;
    double h[N_BASES] = {0.0, 0.01, 0.02, 0.03, 0.04, 0.05, 0.06}, ztd[N_BASES];
    const double p[3] = {0.0003, 0.0002, -0.02};
    plan(p, ztd);
    epoque(&r, 0, h, ztd, 0.0);
    /* La base 6 perd ses trois liaisons (trop peu de satellites) : elle n'est pas lue, les autres le sont, et leur
     * moyenne (sans elle) est nulle. */
    r.le[5].n_corr = 3;
    r.le[10].n_corr = 3;
    r.le[11].n_corr = 3;
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_resolue(c));
    double somme = 0.0, x = 0.0;
    VERIFIER(!vp_commune_hauteur(c, 6, &x, nullptr));
    for (size_t b = 0; b < 6; b++) {
        VERIFIER(vp_commune_hauteur(c, b, &x, nullptr));
        VERIFIER(fabs(x - (h[b] - 0.025)) < 1e-9);
        somme += x;
    }
    VERIFIER(fabs(somme) < 1e-9);
    /* Un satellite sous le masque, une valeur non finie, une constellation à un seul satellite : écartés sans
     * erreur. */
    epoque(&r, 0, h, ztd, 0.0);
    r.sats[0][0].el_deg = 9.0;
    r.sats[0][2].nondisp_m = NAN;
    r.sats[1][3].sat = gc_sat_new(GC_BEIDOU, 5);
    r.sats[1][4].el_deg = 120.0;
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_resolue(c));
    for (size_t b = 0; b < N_BASES; b++) VERIFIER(vp_commune_hauteur(c, b, &x, nullptr) && fabs(x - (h[b] - moyenne(h))) < 1e-9);
    size_t mesures;
    VERIFIER(vp_commune_tropo(c, nullptr, &mesures, nullptr) && mesures == N_LIENS * N_SATS - 4);
    /* Trop peu de liaisons lues : l'époque n'est pas résolue, rien n'est rendu. */
    for (size_t q = 3; q < N_LIENS; q++) r.le[q].n_corr = 2;
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK && !vp_commune_resolue(c));
    VERIFIER(!vp_commune_hauteur(c, 0, &x, nullptr) && !vp_commune_tropo(c, nullptr, nullptr, nullptr));
    /* Une liaison qui désigne une base inconnue, une liaison hors du cœur, une liaison d'une base avec elle-même :
     * ignorées. */
    epoque(&r, 0, h, ztd, 0.0);
    r.liens[0].b = 99;
    r.le[1].link = 500;
    r.liens[2].b = r.liens[2].a;
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_resolue(c));
    vp_commune_liberer(c);
}

/* Azimut fabriqué d'un satellite : 30° par numéro (le même vu de toutes les bases). Le satellite 5 est inconnu si
 * `ctx` le demande. */
static bool azimut(void *ctx, size_t base, gc_sat sat, double *az)
{
    (void)base;
    if (ctx && sat.prn == 5) return false;
    *az = 30.0 * (double)sat.prn * PI / 180.0;
    return true;
}

/* Comme `epoque`, avec un déplacement complet (est, nord, hauteur) de chaque base. */
static void epoque_plan(reseau *r, size_t k, const double (*d)[3], const double *ztd, double sigma)
{
    for (size_t q = 0; q < N_LIENS; q++) {
        size_t a = LIENS[q][0], b = LIENS[q][1];
        double horloge = -512.0 + 3.0 * (double)q;
        r->le[q].n_corr = N_SATS;
        for (size_t i = 0; i < N_SATS; i++) {
            double el = ELEVATIONS[i], se = sin(el * PI / 180.0), ce = cos(el * PI / 180.0), az = 30.0 * (double)(1 + i) * PI / 180.0;
            double los[3] = {ce * sin(az), ce * cos(az), se}, geo = 0.0;
            for (int z = 0; z < 3; z++) geo += los[z] * (d[b][z] - d[a][z]);
            r->sats[q][i] = (ge_sat_correction){.sat = gc_sat_new(i % 2 ? GC_GALILEO : GC_GPS, (uint8_t)(1 + i)),
                                                .el_deg = el,
                                                .nondisp_m = horloge + (i % 2 ? 17.0 : 0.0) - geo + (ztd[b] - ztd[a]) / se + sigma * bruit(k, q, i)};
        }
    }
}

static void avec_les_azimuts_le_deplacement_en_plan_de_chaque_base_est_lu(void)
{
    reseau r;
    reseau_creer(&r);
    vp_commune *c = nullptr;
    VERIFIER(vp_commune_creer(nullptr, N_BASES, ENH, &c) == GC_OK);
    if (!c) return;
    /* La base 4 est 3 cm à l'est et 2 cm au sud de ses coordonnées, la base 1 est 4 cm trop haut ; troposphère en
     * plan incliné. Sans bruit, tout est retrouvé, à la moyenne des bases près sur chaque composante. */
    double d[N_BASES][3] = {{0}}, ztd[N_BASES], enu[3] = {0}, sg[3] = {0};
    const double pente[3] = {0.0004, -0.0007, -0.05};
    d[4][0] = 0.03;
    d[4][1] = -0.02;
    d[1][2] = 0.04;
    plan(pente, ztd);
    epoque_plan(&r, 0, d, ztd, 0.0);
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, azimut, nullptr) == GC_OK && vp_commune_resolue(c));
    for (size_t b = 0; b < N_BASES; b++) {
        VERIFIER(vp_commune_deplacement(c, b, enu, sg));
        VERIFIER(fabs(enu[0] - (d[b][0] - 0.03 / N_BASES)) < 1e-7 && fabs(enu[1] - (d[b][1] + 0.02 / N_BASES)) < 1e-7 && fabs(enu[2] - (d[b][2] - 0.04 / N_BASES)) < 1e-7);
        VERIFIER(sg[0] > 0.0 && sg[0] < 5e-3 && sg[1] > 0.0 && sg[2] > sg[0]); /* la hauteur est la moins sûre */
    }
    double g[3] = {0}, h = 0.0;
    VERIFIER(vp_commune_tropo(c, g, nullptr, nullptr) && fabs(g[0] - pente[0]) < 1e-7 && fabs(g[2] - pente[2]) < 1e-7);
    VERIFIER(vp_commune_hauteur(c, 1, &h, nullptr) && fabs(h - (0.04 - 0.04 / N_BASES)) < 1e-7);
    /* Avec 3 mm de bruit : le plan est lu à quelques millimètres près, cinq fois mieux que la hauteur. */
    double pire_plan = 0.0, pire_haut = 0.0;
    for (size_t k = 0; k < 100; k++) {
        epoque_plan(&r, k, d, ztd, 0.003);
        VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, azimut, nullptr) == GC_OK);
        for (size_t b = 0; b < N_BASES; b++) {
            VERIFIER(vp_commune_deplacement(c, b, enu, sg));
            pire_plan = fmax(pire_plan, hypot(enu[0] - (d[b][0] - 0.03 / N_BASES), enu[1] - (d[b][1] + 0.02 / N_BASES)));
            pire_haut = fmax(pire_haut, fabs(enu[2] - (d[b][2] - 0.04 / N_BASES)));
        }
    }
    if (!(pire_plan < 0.01 && pire_haut > pire_plan && pire_haut < 0.05)) fprintf(stderr, "  pire plan %.4f, pire hauteur %.4f\n", pire_plan, pire_haut);
    VERIFIER(pire_plan < 0.01 && pire_haut > pire_plan && pire_haut < 0.05);
    /* Un satellite dont l'azimut est inconnu n'est pas utilisé ; le reste suffit. */
    size_t avec = 0, sans = 0;
    int inconnu = 1;
    epoque_plan(&r, 0, d, ztd, 0.0);
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, azimut, nullptr) == GC_OK && vp_commune_tropo(c, nullptr, &avec, nullptr));
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, azimut, &inconnu) == GC_OK && vp_commune_tropo(c, nullptr, &sans, nullptr));
    VERIFIER(avec == N_LIENS * N_SATS && sans == N_LIENS * (N_SATS - 1));
    VERIFIER(vp_commune_deplacement(c, 4, enu, nullptr) && fabs(enu[0] - (0.03 - 0.03 / N_BASES)) < 1e-7);
    /* Sans azimuts : la hauteur seule ; le déplacement en plan n'est pas rendu. Le déplacement en plan de la base 4,
     * qui n'est plus modélisé, reste dans les résidus et fausse un peu les hauteurs. */
    double rms = 0.0;
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_resolue(c));
    if (!(vp_commune_hauteur(c, 1, &h, nullptr) && fabs(h - 0.04) < 0.05)) fprintf(stderr, "  hauteur seule : %.4f\n", h);
    VERIFIER(!vp_commune_deplacement(c, 4, enu, sg) && vp_commune_hauteur(c, 1, &h, nullptr) && fabs(h - 0.04) < 0.05);
    VERIFIER(vp_commune_tropo(c, nullptr, nullptr, &rms) && rms > 0.001);
    VERIFIER(!vp_commune_deplacement(nullptr, 0, enu, sg) && !vp_commune_deplacement(c, N_BASES, enu, sg));
    vp_commune_liberer(c);
}

static void les_arguments_faux_sont_refuses(void)
{
    reseau r;
    reseau_creer(&r);
    vp_commune *c = nullptr;
    vp_reglages_commune rg;
    vp_reglages_commune_defaut(&rg);
    VERIFIER(rg.masque_deg == 15.0 && rg.altitude && !rg.sans_tropo && rg.sats_min == 6 && rg.liaisons_min == 4);
    vp_reglages_commune_defaut(nullptr);
    VERIFIER(vp_commune_creer(&rg, 0, ENH, &c) == GC_ERR_ARG && c == nullptr);
    VERIFIER(vp_commune_creer(&rg, VP_COMMUNE_MAX_BASES + 1, ENH, &c) == GC_ERR_ARG);
    VERIFIER(vp_commune_creer(&rg, N_BASES, nullptr, &c) == GC_ERR_NULL);
    VERIFIER(vp_commune_creer(&rg, N_BASES, ENH, nullptr) == GC_ERR_NULL);
    double faux[N_BASES][3];
    memcpy(faux, ENH, sizeof faux);
    faux[4][1] = INFINITY;
    VERIFIER(vp_commune_creer(&rg, N_BASES, faux, &c) == GC_ERR_ARG && c == nullptr);
    VERIFIER(vp_commune_creer(&rg, N_BASES, ENH, &c) == GC_OK);
    VERIFIER(vp_commune_epoque(nullptr, &r.core, &r.ep, nullptr, nullptr) == GC_ERR_NULL && vp_commune_epoque(c, nullptr, &r.ep, nullptr, nullptr) == GC_ERR_NULL &&
             vp_commune_epoque(c, &r.core, nullptr, nullptr, nullptr) == GC_ERR_NULL);
    VERIFIER(!vp_commune_resolue(nullptr) && !vp_commune_hauteur(nullptr, 0, nullptr, nullptr) && !vp_commune_tropo(nullptr, nullptr, nullptr, nullptr));
    /* Sans terme d'altitude : deux termes de troposphère, le troisième rendu nul. */
    rg.altitude = false;
    vp_commune *plat = nullptr;
    VERIFIER(vp_commune_creer(&rg, N_BASES, ENH, &plat) == GC_OK);
    if (plat) {
        double h[N_BASES] = {0}, ztd[N_BASES], g[3];
        const double p[3] = {0.0007, -0.0002, 0.0};
        plan(p, ztd);
        epoque(&r, 0, h, ztd, 0.0);
        VERIFIER(vp_commune_epoque(plat, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_tropo(plat, g, nullptr, nullptr));
        VERIFIER(fabs(g[0] - 0.0007) < 1e-9 && fabs(g[1] + 0.0002) < 1e-9 && g[2] == 0.0);
    }
    vp_commune_liberer(plat);
    vp_commune_liberer(c);
    vp_commune_liberer(nullptr);
}

static void des_mesures_demesurees_ne_donnent_pas_de_solution_a_variance_non_finie(void)
{
    /* Autour du correctif du 26/11/2026 (défaut trouvé par le fuzz : des mesures démesurées font déborder la somme des
     * carrés, la variance n'est plus finie). Aucune hauteur ne doit sortir avec un écart-type non fini, et le module
     * doit se remettre à rendre une solution dès que les mesures redeviennent saines.
     * À dire : cet essai tient avec ou sans la ligne du correctif (vérifié en la retirant) ; l'entrée exacte trouvée
     * par le fuzz n'est pas reproduite à la main. C'est la cible fuzz/fz_adapt.c qui garde ce défaut. */
    reseau r;
    reseau_creer(&r);
    vp_commune *c = nullptr;
    VERIFIER(vp_commune_creer(nullptr, N_BASES, ENH, &c) == GC_OK);
    if (!c) return;
    const double h[N_BASES] = {0.030, -0.012, 0.045, 0.0, -0.070, 0.021, 0.008}, pente[3] = {0.0006, -0.0004, -0.045};
    double ztd[N_BASES];
    plan(pente, ztd);
    static const double DEMESURES[4] = {1e300, -1e300, 1e200, 1e160};
    for (size_t cas = 0; cas < 4; cas++) {
        epoque(&r, 7 + cas, h, ztd, 0.001);
        for (size_t q = 0; q < N_LIENS; q++)
            for (size_t i = 0; i < N_SATS; i += 3) r.sats[q][i].nondisp_m = DEMESURES[cas] * (q % 2 ? 1.0 : -1.0);
        VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK);
        for (size_t b = 0; b < N_BASES; b++) {
            double x = 0.0, sg = 0.0;
            if (vp_commune_hauteur(c, b, &x, &sg)) VERIFIER(isfinite(x) && isfinite(sg));
        }
    }
    /* Toutes les mesures démesurées : la somme des carrés déborde. Soit aucune solution n'est retenue, soit ce qui
     * sort est fini ; jamais un écart-type qui n'est pas un nombre. */
    epoque(&r, 20, h, ztd, 0.001);
    for (size_t q = 0; q < N_LIENS; q++)
        for (size_t i = 0; i < N_SATS; i++) r.sats[q][i].nondisp_m *= 1e160;
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK);
    for (size_t b = 0; b < N_BASES; b++) {
        double x = 0.0, sg = 0.0;
        if (vp_commune_resolue(c) && vp_commune_hauteur(c, b, &x, &sg)) VERIFIER(isfinite(x) && isfinite(sg));
    }
    epoque(&r, 21, h, ztd, 0.001);
    VERIFIER(vp_commune_epoque(c, &r.core, &r.ep, nullptr, nullptr) == GC_OK && vp_commune_resolue(c));
    double x = 0.0, sg = 0.0;
    VERIFIER(vp_commune_hauteur(c, 2, &x, &sg) && fabs(x - (h[2] - moyenne(h))) < 0.005 && isfinite(sg));
    vp_commune_liberer(c);
}

int main(void)
{
    ESSAI(les_hauteurs_et_la_troposphere_commune_sont_retrouvees);
    ESSAI(une_hauteur_qui_change_se_lit_sur_sa_base_et_la_troposphere_qui_change_ne_touche_pas_les_hauteurs);
    ESSAI(une_troposphere_qui_n_est_pas_un_plan_passe_en_partie_dans_la_hauteur);
    ESSAI(les_liaisons_non_lues_et_les_bases_isolees);
    ESSAI(avec_les_azimuts_le_deplacement_en_plan_de_chaque_base_est_lu);
    ESSAI(les_arguments_faux_sont_refuses);
    ESSAI(des_mesures_demesurees_ne_donnent_pas_de_solution_a_variance_non_finie);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
