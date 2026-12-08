#define _POSIX_C_SOURCE 200809L
#include "vp_scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"

#define PI 3.14159265358979323846
#define DEG (PI / 180.0)

const char *const VP_SCENARIOS[VP_N_SCENARIOS] = {"calme",       "agitee",      "gradient", "base-saute", "derive",
                                                  "horloge-sat", "multitrajet", "bas",      "coupure",    "saut-signal",
                                                  "signal-faux"};

int vp_scenario_de(const char *nom, vp_scenario *out)
{
    if (!nom || !out) return GC_ERR_NULL;
    for (size_t k = 0; k < VP_N_SCENARIOS; k++)
        if (strcmp(nom, VP_SCENARIOS[k]) == 0) {
            *out = (vp_scenario)k;
            return GC_OK;
        }
    return GC_NONE;
}

/* ---- Constellations ------------------------------------------------------------------------ */

unsigned vp_sys_bit(gc_constellation sys)
{
    switch (sys) {
    case GC_GPS: return VP_SYS_G;
    case GC_GALILEO: return VP_SYS_E;
    case GC_BEIDOU: return VP_SYS_C;
    case GC_GLONASS: return VP_SYS_R;
    default: return 0;
    }
}

int vp_sys_lire(const char *texte, unsigned *masque)
{
    if (!texte || !masque) return GC_ERR_NULL;
    unsigned m = 0;
    size_t n = 0;
    for (; texte[n]; n++) {
        if (n >= 4) return GC_ERR_ARG;
        unsigned bit = texte[n] == 'G' ? VP_SYS_G : texte[n] == 'E' ? VP_SYS_E : texte[n] == 'C' ? VP_SYS_C : texte[n] == 'R' ? VP_SYS_R : 0;
        if (bit == 0 || (m & bit)) return GC_ERR_ARG;
        m |= bit;
    }
    if (n == 0) return GC_ERR_ARG;
    *masque = m;
    return GC_OK;
}

void vp_sys_nom(unsigned masque, char out[8])
{
    size_t n = 0;
    if (masque & VP_SYS_G) out[n++] = 'G';
    if (masque & VP_SYS_E) out[n++] = 'E';
    if (masque & VP_SYS_C) out[n++] = 'C';
    if (masque & VP_SYS_R) out[n++] = 'R';
    out[n] = '\0';
}

int vp_profils_lire(const char *texte, unsigned out[VP_MAX_PROFILS], size_t *n)
{
    if (!texte || !out || !n) return GC_ERR_NULL;
    *n = 0;
    for (const char *q = texte; *q;) {
        size_t w = strcspn(q, ",");
        char lettres[8] = "";
        if (w == 0 || w > 4 || *n >= VP_MAX_PROFILS) return GC_ERR_ARG;
        memcpy(lettres, q, w);
        if (vp_sys_lire(lettres, &out[*n]) != GC_OK) return GC_ERR_ARG;
        (*n)++;
        q += w;
        if (*q == ',') {
            q++;
            if (!*q) return GC_ERR_ARG; /* virgule finale */
        }
    }
    return *n > 0 ? GC_OK : GC_ERR_ARG;
}

int vp_rover_lire(const char *texte, size_t longueur, char nom[5], unsigned *profil)
{
    if (!texte || !nom || !profil) return GC_ERR_NULL;
    *profil = 0;
    if (longueur != 4 && !(longueur > 5 && longueur <= 9 && texte[4] == ':')) return GC_ERR_ARG;
    for (size_t k = 0; k < 4; k++)
        if (texte[k] == '\0' || texte[k] == ',' || texte[k] == ':') return GC_ERR_ARG;
    memcpy(nom, texte, 4);
    nom[4] = '\0';
    if (longueur == 4) return GC_OK;
    char lettres[8] = "";
    memcpy(lettres, texte + 5, longueur - 5);
    return vp_sys_lire(lettres, profil);
}

/* Copie d'un récepteur où ne restent que les constellations du masque (mesures et vérité). Les tableaux de `dst`
 * sont à lui (libérés comme ceux du simulateur). */
[[nodiscard]] static int copier_filtre(const ge_receiver_run *src, unsigned masque, ge_receiver_run *dst)
{
    dst->receiver_seed = src->receiver_seed;
    dst->n = 0;
    dst->obs = calloc(src->n ? src->n : 1, sizeof *dst->obs);
    dst->truth = calloc(src->n ? src->n : 1, sizeof *dst->truth);
    if (!dst->obs || !dst->truth) return GC_ERR_NOMEM;
    dst->n = src->n;
    for (size_t k = 0; k < src->n; k++) {
        const ge_epoch_obs *e = &src->obs[k];
        dst->obs[k] = (ge_epoch_obs){.t = e->t, .station_id = e->station_id};
        for (size_t i = 0; i < e->n_sats; i++) {
            if (!(vp_sys_bit(e->sats[i].sat.sys) & masque)) continue;
            int rc = ge_epoch_obs_push(&dst->obs[k], &e->sats[i]);
            if (rc != GC_OK) return rc;
        }
        const ge_epoch_truth *t = &src->truth[k];
        dst->truth[k] = *t;
        dst->truth[k].sats = nullptr;
        dst->truth[k].n_sats = 0;
        if (t->n_sats == 0) continue;
        dst->truth[k].sats = calloc(t->n_sats, sizeof *t->sats);
        if (!dst->truth[k].sats) return GC_ERR_NOMEM;
        for (size_t i = 0; i < t->n_sats; i++) {
            if (!(vp_sys_bit(t->sats[i].sat.sys) & masque)) continue;
            ge_sat_truth *v = &dst->truth[k].sats[dst->truth[k].n_sats];
            *v = t->sats[i];
            v->ambiguities = nullptr;
            v->n_ambiguities = 0;
            if (t->sats[i].n_ambiguities) {
                v->ambiguities = malloc(t->sats[i].n_ambiguities * sizeof *v->ambiguities);
                if (!v->ambiguities) return GC_ERR_NOMEM;
                memcpy(v->ambiguities, t->sats[i].ambiguities, t->sats[i].n_ambiguities * sizeof *v->ambiguities);
                v->n_ambiguities = t->sats[i].n_ambiguities;
            }
            dst->truth[k].n_sats++;
        }
    }
    return GC_OK;
}

static void liberer_recepteur(ge_receiver_run *x)
{
    ge_net_receiver_free(&x->receiver);
    for (size_t k = 0; k < x->n; k++) {
        ge_epoch_obs_free(&x->obs[k]);
        ge_epoch_truth_free(&x->truth[k]);
    }
    free(x->obs);
    free(x->truth);
    memset(x, 0, sizeof *x);
}

/* Scène simulée : chaque rover (un par distance) est remplacé par une copie par profil, tirée des mêmes mesures.
 * À appeler en dernier, quand tous les dérangements sont posés. */
[[nodiscard]] static int dupliquer_profils(vp_scene *s)
{
    size_t nd = s->reglages.n_rovers, np = s->reglages.n_profils, total = nd * np;
    ge_receiver_run *nv = calloc(VP_N_BASES + total, sizeof *nv);
    if (!nv) return GC_ERR_NOMEM;
    ge_net_receiver nr[VP_MAX_ROVERS];
    memset(nr, 0, sizeof nr);
    double plan[VP_MAX_ROVERS][2], dist[VP_MAX_ROVERS];
    unsigned profils[VP_MAX_ROVERS];
    int rc = GC_OK;
    size_t faits = 0;
    for (size_t d = 0; d < nd && rc == GC_OK; d++)
        for (size_t q = 0; q < np && rc == GC_OK; q++) {
            size_t k = d * np + q;
            const ge_receiver_run *src = &s->run.receivers[VP_N_BASES + d];
            char nom[24];
            snprintf(nom, sizeof nom, "R%03zu", k);
            faits = k + 1;
            rc = copier_filtre(src, s->reglages.profils_liste[q], &nv[VP_N_BASES + k]);
            if (rc == GC_OK) rc = ge_net_receiver_rover(nom, 4, s->recepteurs[VP_N_BASES + d].marker, (ge_motion){.kind = GE_MOTION_STATIC}, &nv[VP_N_BASES + k].receiver);
            if (rc == GC_OK) rc = ge_net_receiver_rover(nom, 4, s->recepteurs[VP_N_BASES + d].marker, (ge_motion){.kind = GE_MOTION_STATIC}, &nr[k]);
            plan[k][0] = s->plan_km[VP_N_BASES + d][0];
            plan[k][1] = s->plan_km[VP_N_BASES + d][1];
            dist[k] = s->reglages.distances_km[d];
            profils[k] = s->reglages.profils_liste[q];
        }
    if (rc != GC_OK) {
        for (size_t k = 0; k < faits; k++) {
            liberer_recepteur(&nv[VP_N_BASES + k]);
            ge_net_receiver_free(&nr[k]);
        }
        free(nv);
        return rc;
    }
    for (size_t b = 0; b < VP_N_BASES; b++) nv[b] = s->run.receivers[b];
    for (size_t d = 0; d < nd; d++) {
        liberer_recepteur(&s->run.receivers[VP_N_BASES + d]);
        ge_net_receiver_free(&s->recepteurs[VP_N_BASES + d]);
    }
    free(s->run.receivers);
    s->run.receivers = nv;
    s->run.n_receivers = VP_N_BASES + total;
    for (size_t k = 0; k < total; k++) {
        s->recepteurs[VP_N_BASES + k] = nr[k];
        s->plan_km[VP_N_BASES + k][0] = plan[k][0];
        s->plan_km[VP_N_BASES + k][1] = plan[k][1];
        s->reglages.distances_km[k] = dist[k];
        s->reglages.profils[k] = profils[k];
    }
    s->n_recepteurs = VP_N_BASES + total;
    s->reglages.n_rovers = total;
    return GC_OK;
}

/* ---- Dérangements élémentaires ----------------------------------------------------------- */

static ge_sat_obs *sat_de(ge_epoch_obs *e, gc_sat sat)
{
    for (size_t i = 0; i < e->n_sats; i++)
        if (e->sats[i].sat.sys == sat.sys && e->sats[i].sat.prn == sat.prn) return &e->sats[i];
    return nullptr;
}

static void ajouter_signal(const ge_sat_obs *so, ge_obs_signal *sig, double dcode_m, double dphase_m)
{
    double f;
    if (gc_frequency(so->sat.sys, sig->sig.band, so->has_glo_channel, so->glo_channel, &f) != GC_OK) return;
    if (sig->has_code) sig->code += dcode_m;
    if (sig->has_phase) sig->phase += dphase_m * f / GC_C;
}

void vp_ajouter_portee(ge_epoch_obs *e, gc_sat sat, double dm)
{
    ge_sat_obs *so = e ? sat_de(e, sat) : nullptr;
    if (!so) return;
    for (size_t q = 0; q < so->n_signals; q++) ajouter_signal(so, &so->signals[q], dm, dm);
}

void vp_ajouter_bande(ge_epoch_obs *e, gc_sat sat, uint8_t bande, double dcode_m, double dphase_m)
{
    ge_sat_obs *so = e ? sat_de(e, sat) : nullptr;
    if (!so) return;
    for (size_t q = 0; q < so->n_signals; q++)
        if (so->signals[q].sig.band == bande) ajouter_signal(so, &so->signals[q], dcode_m, dphase_m);
}

void vp_ajouter_cycles(ge_epoch_obs *e, gc_sat sat, uint8_t bande, double cycles)
{
    ge_sat_obs *so = e ? sat_de(e, sat) : nullptr;
    if (!so) return;
    for (size_t q = 0; q < so->n_signals; q++)
        if (so->signals[q].sig.band == bande && so->signals[q].has_phase) so->signals[q].phase += cycles;
}

double vp_ecart_deplacement(const ge_sat_truth *s, const double enu[3])
{
    double ce = cos(s->el);
    double los[3] = {sin(s->az) * ce, cos(s->az) * ce, sin(s->el)};
    /* L'antenne qui avance vers le satellite raccourcit la distance. */
    return -(los[0] * enu[0] + los[1] * enu[1] + los[2] * enu[2]);
}

/* Mélangeur de bits (SplitMix64) : graine des phases et des périodes du multitrajet. */
static uint64_t melanger(uint64_t x)
{
    x += 0x9e3779b97f4a7c15u;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9u;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebu;
    return x ^ (x >> 31);
}

/* Sauts de cycle semés sur toutes les bases (réglage `sauts_cycles_s`) : pour chaque base, un saut toutes
 * les … secondes, décalé d'une base à l'autre, à partir de 300 s après la chauffe. Satellite (au-dessus de
 * 15°), bande, taille et annonce tirés d'un mélangeur : répétables. Une fois sur cinq, un demi-cycle (qu'on
 * ne doit pas réparer) ; une fois sur deux, le récepteur l'annonce (drapeau, temps de verrouillage à zéro). */
static void semer_sauts(vp_scene *s)
{
    static const double tailles[8] = {1.0, -1.0, 2.0, -3.0, 5.0, -9.0, 4.0, -2.0};
    size_t pas = (size_t)s->reglages.sauts_cycles_s;
    if (pas == 0) pas = 1;
    size_t ecrit = strlen(s->journal), n_sauts = 0, n_demi = 0, n_annonces = 0;
    for (size_t b = 0; b < VP_N_BASES; b++) {
        ge_receiver_run *r = &s->run.receivers[b];
        for (size_t q = 0;; q++) {
            size_t k0 = s->chauffe + 300 + q * pas + b * pas / VP_N_BASES;
            if (k0 >= r->n) break;
            uint64_t h = melanger(s->reglages.graine * 1000003u + b * 7919u + q * 104729u + 17u);
            const ge_epoch_truth *t = &r->truth[k0];
            size_t hauts[64], nh = 0;
            for (size_t i = 0; i < t->n_sats && nh < 64; i++)
                if (t->sats[i].el > 15.0 * 3.14159265358979323846 / 180.0) hauts[nh++] = i;
            if (nh == 0) continue;
            gc_sat sat = t->sats[hauts[h % nh]].sat;
            const ge_sat_obs *so = sat_de(&r->obs[k0], sat);
            if (!so || so->n_signals == 0) continue;
            uint8_t bande = so->signals[(h >> 8) % so->n_signals].sig.band;
            bool demi = (h >> 16) % 5 == 0 && !s->reglages.sauts_sans_demi, annonce = (h >> 24) % 2 == 0;
            double cycles = demi ? 0.5 : tailles[(h >> 32) % 8];
            for (size_t k = k0; k < r->n; k++) vp_ajouter_cycles(&r->obs[k], sat, bande, cycles);
            if (annonce) {
                ge_sat_obs *m = sat_de(&r->obs[k0], sat);
                for (size_t z = 0; m && z < m->n_signals; z++)
                    if (m->signals[z].sig.band == bande) m->signals[z].slip = true;
                n_annonces++;
            }
            n_sauts++;
            if (demi) n_demi++;
        }
    }
    if (ecrit < sizeof s->journal)
        snprintf(s->journal + ecrit, sizeof s->journal - ecrit, "%ssauts de cycle semés sur les bases : %zu (dont %zu demi-cycles, %zu annoncés)",
                 ecrit ? " ; " : "", n_sauts, n_demi, n_annonces);
}

#define MP_CODE_M 0.8    /* amplitude du multitrajet de code à l'horizon */
#define MP_PHASE_M 0.012 /* amplitude du multitrajet de phase à l'horizon */

void vp_multitrajet(size_t recepteur, gc_sat sat, uint8_t bande, double t_s, double el, double *code_m,
                    double *phase_m)
{
    uint64_t h = melanger(((uint64_t)recepteur << 32) ^ ((uint64_t)sat.sys << 24) ^ ((uint64_t)sat.prn << 8) ^ bande);
    double periode = 120.0 + (double)(h % 481u);
    double phase0 = 2.0 * PI * (double)((h >> 16) % 1000u) / 1000.0;
    double c = cos(el);
    double poids = c * c;
    double a = 2.0 * PI * t_s / periode + phase0;
    *code_m = MP_CODE_M * poids * cos(a);
    *phase_m = MP_PHASE_M * poids * sin(a);
}

/* ---- Scénarios --------------------------------------------------------------------------- */

static const ge_sat_truth *verite_sat(const ge_epoch_truth *t, gc_sat sat)
{
    for (size_t i = 0; i < t->n_sats; i++)
        if (t->sats[i].sat.sys == sat.sys && t->sats[i].sat.prn == sat.prn) return &t->sats[i];
    return nullptr;
}

/* Déplace l'antenne d'un récepteur : `enu_de(k)` rend le déplacement à l'époque k. */
static void deplacer(ge_receiver_run *r, size_t k0, double facteur, int direction, void (*enu_de)(size_t k, size_t k0, double enu[3]))
{
    for (size_t k = k0; k < r->n; k++) {
        double enu[3];
        enu_de(k, k0, enu);
        for (int z = 0; z < 3; z++) enu[z] *= facteur;
        if (direction >= 1 && direction <= 3) {
            /* Même longueur, sur un seul axe. */
            double longueur = sqrt(enu[0] * enu[0] + enu[1] * enu[1] + enu[2] * enu[2]);
            for (int z = 0; z < 3; z++) enu[z] = z == direction - 1 ? longueur : 0.0;
        }
        const ge_epoch_truth *t = &r->truth[k];
        for (size_t i = 0; i < t->n_sats; i++)
            vp_ajouter_portee(&r->obs[k], t->sats[i].sat, vp_ecart_deplacement(&t->sats[i], enu));
    }
}

static void saut_17cm(size_t k, size_t k0, double enu[3])
{
    (void)k;
    (void)k0;
    enu[0] = 0.10;
    enu[1] = 0.08;
    enu[2] = 0.12;
}

#define DERIVE_M_PAR_S (0.003 / 60.0)
#define DERIVE_DUREE_S 1200.0
static void derive_lente(size_t k, size_t k0, double enu[3])
{
    double dt = (double)(k - k0);
    if (dt > DERIVE_DUREE_S) dt = DERIVE_DUREE_S;
    enu[0] = DERIVE_M_PAR_S * dt;
    enu[1] = 0.0;
    enu[2] = 0.0;
}

/* Satellite le plus haut d'une constellation à une époque. */
static bool plus_haut(const ge_epoch_truth *t, gc_constellation sys, gc_sat *out)
{
    double el = -1.0;
    for (size_t i = 0; i < t->n_sats; i++)
        if (t->sats[i].sat.sys == sys && t->sats[i].el > el) {
            el = t->sats[i].el;
            *out = t->sats[i].sat;
        }
    return el > 0.0;
}

static void multitrajet_sur(ge_receiver_run *r, size_t recepteur, double el_max, double facteur)
{
    for (size_t k = 0; k < r->n; k++) {
        const ge_epoch_truth *t = &r->truth[k];
        ge_epoch_obs *e = &r->obs[k];
        for (size_t i = 0; i < e->n_sats; i++) {
            ge_sat_obs *so = &e->sats[i];
            const ge_sat_truth *v = verite_sat(t, so->sat);
            if (!v || v->el > el_max) continue;
            for (size_t q = 0; q < so->n_signals; q++) {
                double c, p;
                vp_multitrajet(recepteur, so->sat, so->signals[q].sig.band, (double)k, v->el, &c, &p);
                ajouter_signal(so, &so->signals[q], facteur * c, facteur * p);
            }
        }
    }
}

/* Retire une bande d'une constellation des mesures d'un récepteur. */
static void retirer_bande(ge_receiver_run *r, gc_constellation sys, uint8_t bande)
{
    for (size_t k = 0; k < r->n; k++)
        for (size_t i = 0; i < r->obs[k].n_sats; i++) {
            ge_sat_obs *so = &r->obs[k].sats[i];
            if (so->sat.sys != sys) continue;
            size_t garde = 0;
            for (size_t q = 0; q < so->n_signals; q++)
                if (so->signals[q].sig.band != bande) so->signals[garde++] = so->signals[q];
            so->n_signals = garde;
        }
}

/* Réalisme commun à tous les scénarios : le simulateur seul (bruit blanc, trois fréquences
 * partout) fixe à 98 % jusqu'à 34 km d'une base seule, ce qu'aucun récepteur réel ne fait.
 *  - rover à deux fréquences, comme un récepteur courant (GPS L1 + L2, Galileo E1 + E5b) ;
 *  - multitrajet de site sur chaque récepteur : entier sur le rover, 30 % sur une base (antenne
 *    de référence, site dégagé). */
const double VP_RELIEF[VP_N_BASES] = {0.0, 1.0, 0.3, 0.8, 0.1, 0.6, 0.45};

/* Cellule humide immobile : un délai zénithal de plus, en cloche, que le simulateur ne sait pas
 * faire (son humidité est un plan). Projection en 1/sin(élévation), sur le code et la phase de
 * tous les signaux, pour tous les récepteurs (sondes comprises : c'est l'atmosphère). */
static void bosse_humide(vp_scene *s)
{
    double cote = s->reglages.reel ? 30.0 : s->reglages.maille_km;
    double rayon = 0.5 * cote, e0 = 0.5 * cote * cos(30.0 * DEG), n0 = 0.5 * cote * sin(30.0 * DEG);
    for (size_t r = 0; r < s->run.n_receivers; r++) {
        double de = s->plan_km[r][0] - e0, dn = s->plan_km[r][1] - n0;
        double z = s->reglages.bosse_humide_m * exp(-(de * de + dn * dn) / (rayon * rayon));
        ge_receiver_run *rr = &s->run.receivers[r];
        for (size_t k = 0; k < rr->n; k++) {
            const ge_epoch_truth *t = &rr->truth[k];
            ge_epoch_obs *e = &rr->obs[k];
            for (size_t i = 0; i < e->n_sats; i++) {
                const ge_sat_truth *v = verite_sat(t, e->sats[i].sat);
                if (!v || !(v->el > 0.0)) continue;
                vp_ajouter_portee(e, e->sats[i].sat, z / fmax(sin(v->el), 0.05));
            }
        }
    }
}

static void realisme(vp_scene *s)
{
    for (size_t r = 0; r < s->run.n_receivers; r++) {
        bool rover = r >= VP_N_BASES;
        if (r >= VP_N_BASES + s->reglages.n_rovers) continue; /* une sonde reste propre */
        /* La station témoin est une base : toutes ses fréquences, multitrajet d'une base. */
        if (s->reglages.temoin && r + 1 == VP_N_BASES + s->reglages.n_rovers) rover = false;
        if (rover) {
            retirer_bande(&s->run.receivers[r], GC_GPS, 5);
            retirer_bande(&s->run.receivers[r], GC_GALILEO, 5);
            /* BeiDou : B1I + B3I. GLONASS n'a que deux fréquences. */
            if (s->reglages.systemes & VP_SYS_C) retirer_bande(&s->run.receivers[r], GC_BEIDOU, 7);
        }
        if (!s->reglages.sans_multitrajet) multitrajet_sur(&s->run.receivers[r], r, PI, rover ? VP_MP_ROVER : VP_MP_BASE);
    }
}

static void taire(vp_scene *s, size_t base, size_t k0, size_t duree)
{
    for (size_t k = k0; k < k0 + duree && k < s->n; k++) s->muet[base * s->n + k] = true;
}

/* Pannes libres : par le temps du jeu entier, sur les époques en mémoire. */
static void pannes_libres(vp_scene *s)
{
    for (size_t q = 0; q < s->reglages.n_pannes && q < VP_MAX_PANNES; q++) {
        const vp_panne *p = &s->reglages.pannes[q];
        if (p->base >= VP_N_BASES || !(p->debut_s >= 0.0)) continue;
        size_t debut = s->chauffe + (size_t)p->debut_s;
        ge_receiver_run *r = &s->run.receivers[p->base];
        for (size_t i = 0; i < s->n_stock && i < r->n; i++) {
            size_t k = s->k0 + i;
            if (k < debut) continue;
            double dt = (double)(k - debut);
            if (p->genre == VP_PANNE_SILENCE) {
                if (dt < p->duree_s) s->muet[p->base * s->n_stock + i] = true;
                continue;
            }
            double enu[3];
            if (p->genre == VP_PANNE_SAUT) {
                memcpy(enu, p->enu, sizeof enu);
            } else {
                double d = p->duree_s > 0.0 && dt > p->duree_s ? p->duree_s : dt;
                for (int z = 0; z < 3; z++) enu[z] = p->enu[z] * d;
            }
            const ge_epoch_truth *t = &r->truth[i];
            for (size_t j = 0; j < t->n_sats; j++) vp_ajouter_portee(&r->obs[i], t->sats[j].sat, vp_ecart_deplacement(&t->sats[j], enu));
        }
    }
}

static void appliquer(vp_scene *s)
{
    size_t iv = s->reglages.base_visee < VP_N_BASES ? s->reglages.base_visee : VP_BASE_VISEE;
    ge_receiver_run *visee = &s->run.receivers[iv];
    size_t c = s->chauffe, n = s->n;
    double f = s->reglages.facteur > 0.0 ? s->reglages.facteur : 1.0;
    /* Voisine faible : une base au fort multitrajet (celui du scénario multitrajet), dont les liaisons lisent mal. */
    if (s->reglages.voisine_faible >= 1 && s->reglages.voisine_faible < VP_N_BASES)
        multitrajet_sur(&s->run.receivers[s->reglages.voisine_faible], 3000 + s->reglages.voisine_faible, PI, 1.5);
    if (s->reglages.sans_centre) taire(s, 0, 0, n);
    if (s->reglages.has_silence && s->reglages.silence_base < VP_N_BASES && s->reglages.silence_debut_s >= 0.0 &&
        s->reglages.silence_duree_s > 0.0)
        taire(s, s->reglages.silence_base, c + (size_t)s->reglages.silence_debut_s, (size_t)s->reglages.silence_duree_s);
    switch (s->reglages.scenario) {
    case VP_SC_BASE_SAUTE:
        if (c + 1200 < n) deplacer(visee, c + 1200, f, s->reglages.direction, saut_17cm);
        snprintf(s->journal, sizeof s->journal, "base centrale : saut de %.1f cm à 1200 s", 17.55 * f);
        break;
    case VP_SC_DERIVE:
        if (c + 600 < n) deplacer(visee, c + 600, f, s->reglages.direction, derive_lente);
        snprintf(s->journal, sizeof s->journal, "base centrale : dérive de %.1f mm/min vers l'est de 600 à 1800 s (%.1f cm)",
                 3.0 * f, 6.0 * f);
        break;
    case VP_SC_HORLOGE_SAT: {
        gc_sat sat;
        size_t k0 = c + 1000;
        if (k0 < n && plus_haut(&visee->truth[k0], GC_GPS, &sat)) {
            for (size_t r = 0; r < s->run.n_receivers; r++)
                for (size_t k = k0; k < s->run.receivers[r].n; k++) vp_ajouter_portee(&s->run.receivers[r].obs[k], sat, 3.0);
            char nom[8];
            gc_sat_format(sat, nom, sizeof nom);
            snprintf(s->journal, sizeof s->journal, "satellite %s : saut de 3 m à 1000 s, tous récepteurs", nom);
        }
        break;
    }
    case VP_SC_MULTITRAJET:
        /* Phases propres (autre « récepteur ») : s'ajoute au multitrajet de site, sans le doubler. */
        multitrajet_sur(visee, 1000 + iv, PI, 1.5);
        snprintf(s->journal, sizeof s->journal, "base centrale : fort multitrajet (code 1,2 m, phase 18 mm à l'horizon)");
        break;
    case VP_SC_BAS:
        for (size_t r = 0; r < VP_N_BASES + s->reglages.n_rovers; r++) multitrajet_sur(&s->run.receivers[r], 2000 + r, 25.0 * DEG, 1.5);
        snprintf(s->journal, sizeof s->journal, "tous récepteurs : multitrajet des satellites sous 25°");
        break;
    case VP_SC_COUPURE:
        taire(s, iv, c + 900, 30);
        taire(s, iv, c + 2000, 300);
        snprintf(s->journal, sizeof s->journal, "base centrale : muette 30 s à 900 s, puis 300 s à 2000 s");
        break;
    case VP_SC_SAUT_SIGNAL: {
        size_t ecrit = 0;
        for (size_t q = 0; q < 4; q++) {
            size_t k0 = c + 700 + 800 * q;
            gc_constellation sys = q % 2 ? GC_GALILEO : GC_GPS;
            uint8_t bande = q % 2 ? 5 : 2;
            gc_sat sat;
            if (k0 >= n || !plus_haut(&visee->truth[k0], sys, &sat)) continue;
            for (size_t k = k0; k < visee->n; k++) vp_ajouter_cycles(&visee->obs[k], sat, bande, 1.0);
            char nom[8];
            gc_sat_format(sat, nom, sizeof nom);
            if (ecrit < sizeof s->journal) {
                int w = snprintf(s->journal + ecrit, sizeof s->journal - ecrit, "%s%s bande %u à %zu s",
                                 ecrit ? ", " : "base centrale, saut d'un cycle : ", nom, (unsigned)bande, k0 - c);
                if (w > 0) ecrit += (size_t)w;
            }
        }
        break;
    }
    case VP_SC_SIGNAL_FAUX: {
        /* Un signal d'une base devient faux peu à peu : la phase d'une seule bande d'un satellite
         * haut glisse, sans saut ni drapeau. Le code n'est pas touché.
         *  - GPS, bande 1 : +0,5 mm/s à partir de 800 s jusqu'à 8 cm, tenu, puis retour à zéro
         *    de 2 000 à 2 160 s ;
         *  - Galileo, bande 7 : +0,3 mm/s à partir de 2 400 s jusqu'à 6 cm, tenu jusqu'à la fin. */
        const struct {
            gc_constellation sys;
            uint8_t bande;
            size_t debut, retour; /* retour : 0 = jamais */
            double pente, plafond;
        } fautes[2] = {{GC_GPS, 1, 800, 2000, 0.0005, 0.08}, {GC_GALILEO, 7, 2400, 0, 0.0003, 0.06}};
        size_t ecrit = 0;
        for (size_t q = 0; q < 2; q++) {
            size_t k0 = c + fautes[q].debut;
            gc_sat sat;
            if (k0 >= n || !plus_haut(&visee->truth[k0], fautes[q].sys, &sat)) continue;
            for (size_t k = k0; k < visee->n; k++) {
                double biais = fmin(fautes[q].pente * (double)(k - k0), fautes[q].plafond);
                if (fautes[q].retour && k >= c + fautes[q].retour)
                    biais = fmax(0.0, fautes[q].plafond - fautes[q].pente * (double)(k - c - fautes[q].retour));
                vp_ajouter_bande(&visee->obs[k], sat, fautes[q].bande, 0.0, biais);
            }
            char nom[8];
            gc_sat_format(sat, nom, sizeof nom);
            if (ecrit < sizeof s->journal) {
                int w = snprintf(s->journal + ecrit, sizeof s->journal - ecrit, "%s%s bande %u : phase qui glisse jusqu'à %.0f cm à partir de %zu s",
                                 ecrit ? " ; " : "base centrale, ", nom, (unsigned)fautes[q].bande, 100.0 * fautes[q].plafond,
                                 fautes[q].debut);
                if (w > 0) ecrit += (size_t)w;
            }
        }
        break;
    }
    case VP_SC_CALME:
    case VP_SC_AGITEE:
    case VP_SC_GRADIENT:
    case VP_N_SCENARIOS:
        break;
    }
}

void vp_scene_deranger(vp_scene *s)
{
    if (!s || !s->muet || s->n == 0) return;
    if (s->n_stock == 0) s->n_stock = s->n;
    snprintf(s->journal, sizeof s->journal, "aucun dérangement");
    /* La panne du scénario et les sauts semés supposent la scène entière en mémoire. */
    if (s->k0 == 0 && s->n_stock == s->n) {
        appliquer(s);
        if (s->reglages.sauts_cycles_s > 0.0) semer_sauts(s);
    }
    if (s->reglages.n_pannes > 0) {
        pannes_libres(s);
        size_t ecrit = strlen(s->journal);
        if (ecrit < sizeof s->journal) snprintf(s->journal + ecrit, sizeof s->journal - ecrit, " ; pannes libres : %zu", s->reglages.n_pannes);
    }
}

static void atmosphere_de(vp_scenario sc, ge_atmosphere *a)
{
    a->iono.has_bump = false;
    a->iono.has_wave = false;
    if (sc == VP_SC_AGITEE) {
        a->iono.grad_east = 3.5;
        a->iono.grad_north = -2.0;
        a->iono.has_wave = true;
        a->iono.wave = (ge_iono_wave){.amplitude_tecu = 0.6, .wavelength_km = 150.0, .period_s = 900.0, .azimuth_deg = 60.0};
    } else if (sc == VP_SC_GRADIENT) {
        a->iono.grad_east = 4.0;
        a->iono.grad_north = -3.0;
        a->iono.has_bump = true;
        a->iono.bump = (ge_iono_bump){.amplitude_tecu = 4.0,
                                      .east_km = -80.0,
                                      .north_km = 0.0,
                                      .radius_km = 40.0,
                                      .speed_east_kmh = 120.0,
                                      .speed_north_kmh = 0.0};
    }
}

int vp_scene_creer(const vp_reglages_scene *r, vp_scene *s)
{
    if (!r || !s) return GC_ERR_NULL;
    memset(s, 0, sizeof *s);
    if (r->n_rovers == 0 || r->n_rovers > VP_MAX_ROVERS || (!r->reel && !(r->maille_km > 0.0)) || !(r->duree_s > 0.0) ||
        !(r->chauffe_s >= 0.0) || r->scenario >= VP_N_SCENARIOS)
        return GC_ERR_ARG;
    if (r->reel && r->n_rovers != 1) return GC_ERR_ARG;
    if (r->temoin && (r->reel || r->n_rovers < 2)) return GC_ERR_ARG;
    unsigned systemes = r->systemes ? r->systemes : VP_SYS_DEFAUT;
    if ((systemes & ~VP_SYS_TOUT) || r->n_profils > VP_MAX_PROFILS) return GC_ERR_ARG;
    if (r->n_profils > 0) {
        if (r->sondes || r->temoin || r->reel || r->n_rovers * r->n_profils > VP_MAX_ROVERS) return GC_ERR_ARG;
        for (size_t q = 0; q < r->n_profils; q++)
            if (r->profils_liste[q] == 0 || (r->profils_liste[q] & ~systemes)) return GC_ERR_ARG;
    }
    for (size_t k = 0; k < r->n_rovers && !r->reel; k++)
        if (!(r->distances_km[k] > 0.0) || r->distances_km[k] > (r->hors_reseau ? 2.0 * r->maille_km : r->maille_km / sqrt(3.0)) + 1e-9)
            return GC_ERR_ARG;
    s->reglages = *r;
    s->reglages.systemes = systemes;
    for (size_t k = 0; k < VP_MAX_ROVERS; k++) s->reglages.profils[k] = systemes;

    ge_geodetic centre = {43.6 * DEG, 1.4 * DEG, 150.0};
    ge_sim_config monde;
    ge_sim_config_default(&monde);
    /* Constellations : le simulateur du dépôt tire par défaut le GPS et Galileo (trois fréquences chacun). */
    if (systemes != VP_SYS_DEFAUT) {
        monde.n_systems = 0;
        monde.n_signals = 0;
        if (systemes & VP_SYS_G) {
            monde.systems[monde.n_systems++] = GC_GPS;
            monde.signals[monde.n_signals++] = (ge_sim_signals){GC_GPS, {{1, 'C'}, {2, 'W'}, {5, 'Q'}}, 3};
        }
        if (systemes & VP_SYS_E) {
            monde.systems[monde.n_systems++] = GC_GALILEO;
            monde.signals[monde.n_signals++] = (ge_sim_signals){GC_GALILEO, {{1, 'C'}, {5, 'Q'}, {7, 'Q'}}, 3};
        }
        if (systemes & VP_SYS_C) {
            monde.systems[monde.n_systems++] = GC_BEIDOU;
            monde.signals[monde.n_signals++] = (ge_sim_signals){GC_BEIDOU, {{2, 'I'}, {6, 'I'}, {7, 'I'}}, 3};
        }
        if (systemes & VP_SYS_R) {
            monde.systems[monde.n_systems++] = GC_GLONASS;
            monde.signals[monde.n_signals++] = (ge_sim_signals){GC_GLONASS, {{1, 'C'}, {2, 'C'}}, 2};
        }
    }
    monde.duration_s = r->chauffe_s + r->duree_s;
    monde.interval_s = 1.0;
    monde.seed = r->graine;
    monde.clk_rcv_s = 50e-6;
    monde.clk_rcv_drift = 2e-9;
    ge_simnet_config cfg;
    ge_simnet_config_new(&cfg, centre, &monde);
    atmosphere_de(r->scenario, &cfg.atmosphere);
    if (r->humide > 0.0) {
        cfg.atmosphere.tropo.grad_east = 0.05 * r->humide;
        cfg.atmosphere.tropo.grad_north = -0.03 * r->humide;
        cfg.atmosphere.tropo.gradient_north_m = 0.005 * r->humide;
        cfg.atmosphere.tropo.gradient_east_m = -0.003 * r->humide;
    }

    int rc = GC_OK;
    /* Bases : le centre, puis six sommets à 0°, 60°… (est = 0°, sens trigonométrique). */
    for (size_t b = 0; b < VP_N_BASES && rc == GC_OK; b++) {
        double e = 0.0, nn = 0.0;
        if (r->reel) {
            e = r->bases_km[b][0];
            nn = r->bases_km[b][1];
        } else if (b > 0) {
            double a = (double)(b - 1) * 60.0 * DEG;
            e = r->maille_km * cos(a);
            nn = r->maille_km * sin(a);
        }
        char nom[24]; /* quatre caractères utiles ; la place évite toute troncature */
        snprintf(nom, sizeof nom, "B%03zu", b);
        s->plan_km[b][0] = e;
        s->plan_km[b][1] = nn;
        rc = ge_net_receiver_base(nom, 4, ge_atmosphere_geodetic_at(&cfg.atmosphere, e, nn, 150.0 + r->relief_m * VP_RELIEF[b]), &s->recepteurs[b]);
        if (rc == GC_OK) s->n_recepteurs++;
    }
    /* Rovers : sur la bissectrice du triangle (centre, B001, B002), à 30°. */
    ge_motion immobile = {.kind = GE_MOTION_STATIC};
    for (size_t k = 0; k < r->n_rovers && rc == GC_OK; k++) {
        double d = r->reel ? 0.0 : r->distances_km[k];
        /* La station témoin est dans le même triangle, à l'écart de la ligne des rovers. */
        double az = (r->temoin && k + 1 == r->n_rovers ? 50.0 : 30.0) * DEG;
        char nom[24]; /* quatre caractères utiles ; la place évite toute troncature */
        snprintf(nom, sizeof nom, "R%03zu", k);
        s->plan_km[VP_N_BASES + k][0] = d * cos(az);
        s->plan_km[VP_N_BASES + k][1] = d * sin(az);
        rc = ge_net_receiver_rover(nom, 4, ge_atmosphere_geodetic_at(&cfg.atmosphere, d * cos(az), d * sin(az), 150.0 + r->relief_rover_m),
                                   immobile, &s->recepteurs[VP_N_BASES + k]);
        if (rc == GC_OK) s->n_recepteurs++;
    }
    for (size_t k = 0; r->sondes && k < r->n_rovers && rc == GC_OK; k++) {
        double d = r->reel ? 0.0 : r->distances_km[k];
        char nom[24]; /* quatre caractères utiles ; la place évite toute troncature */
        snprintf(nom, sizeof nom, "S%03zu", k);
        s->plan_km[VP_N_BASES + r->n_rovers + k][0] = d * cos(30.0 * DEG);
        s->plan_km[VP_N_BASES + r->n_rovers + k][1] = d * sin(30.0 * DEG);
        rc = ge_net_receiver_rover(nom, 4,
                                   ge_atmosphere_geodetic_at(&cfg.atmosphere, d * cos(30.0 * DEG), d * sin(30.0 * DEG), 150.0 + r->relief_rover_m),
                                   immobile, &s->recepteurs[VP_N_BASES + r->n_rovers + k]);
        if (rc == GC_OK) s->n_recepteurs++;
    }
    if (rc == GC_OK && r->horloge_base > 0) {
        if (r->horloge_base > VP_N_BASES || !isfinite(r->horloge_s) || fabs(r->horloge_s) > 1.0e-3) rc = GC_ERR_ARG;
        else {
            s->recepteurs[r->horloge_base - 1].has_clock_s = true;
            s->recepteurs[r->horloge_base - 1].clock_s = r->horloge_s;
        }
    }
    if (rc == GC_OK) {
        cfg.receivers = s->recepteurs;
        cfg.n_receivers = s->n_recepteurs;
        rc = ge_simnet_simulate(&cfg, &s->run);
    }
    /* La vérité se relève avant tout dérangement : elle décrit ce que le simulateur a tiré. */
    if (rc == GC_OK && r->verite_reseau) {
        rc = ge_network_truth_from_run(&cfg, &s->run, &s->verite);
        s->has_verite = rc == GC_OK;
    }
    if (rc == GC_OK) {
        s->n = SIZE_MAX;
        for (size_t q = 0; q < s->run.n_receivers; q++)
            if (s->run.receivers[q].n < s->n) s->n = s->run.receivers[q].n;
        s->chauffe = (size_t)r->chauffe_s;
        /* Le simulateur rend aussi l'époque de fin : la fenêtre notée s'arrête juste avant. */
        size_t voulu = s->chauffe + (size_t)r->duree_s;
        if (s->n > voulu) s->n = voulu;
        if (s->run.n_receivers != s->n_recepteurs || s->n == 0 || s->chauffe >= s->n) rc = GC_ERR_ARG;
    }
    if (rc == GC_OK) {
        s->muet = calloc(VP_N_BASES * s->n, sizeof *s->muet);
        if (!s->muet) rc = GC_ERR_NOMEM;
        s->k0 = 0;
        s->n_stock = s->n;
    }
    if (rc == GC_OK) {
        snprintf(s->journal, sizeof s->journal, "aucun dérangement");
        if (r->bosse_humide_m > 0.0) bosse_humide(s);
        realisme(s);
        appliquer(s);
        if (r->sauts_cycles_s > 0.0) semer_sauts(s);
        if (r->n_pannes > 0) pannes_libres(s);
        if (r->n_profils > 0) rc = dupliquer_profils(s);
    }
    if (rc != GC_OK) vp_scene_liberer(s);
    return rc;
}

void vp_scene_liberer(vp_scene *s)
{
    if (!s) return;
    ge_network_run_free(&s->run);
    if (s->has_verite) ge_network_truth_free(&s->verite);
    for (size_t k = 0; k < s->n_recepteurs; k++) ge_net_receiver_free(&s->recepteurs[k]);
    free(s->muet);
    memset(s, 0, sizeof *s);
}

const ge_epoch_obs *vp_scene_base(const vp_scene *s, size_t b, size_t k)
{
    if (!s || b >= VP_N_BASES || k < s->k0 || k - s->k0 >= s->n_stock || s->muet[b * s->n_stock + (k - s->k0)]) return nullptr;
    return &s->run.receivers[b].obs[k - s->k0];
}

const ge_receiver_run *vp_scene_sonde(const vp_scene *s, size_t ir)
{
    if (!s || !s->reglages.sondes || ir >= s->reglages.n_rovers) return nullptr;
    size_t r = VP_N_BASES + s->reglages.n_rovers + ir;
    return r < s->run.n_receivers ? &s->run.receivers[r] : nullptr;
}
