/*
 * Banc VBS+ : programme.
 *
 *   vp_banc jouer --scenario NOM --maille KM --graine N --distances D1,D2,… [--chauffe S]
 *                 [--duree S] [--facteur F] --sortie FICHIER [--journal]
 *       joue un passage (un scénario, un réseau, une graine) et écrit ses compteurs ;
 *   vp_banc bilan FICHIER… [--par-scenario]
 *       additionne des fichiers de compteurs et écrit les tableaux Markdown.
 *   vp_banc scenarios
 *       liste les scénarios.
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "vbs_plus/vp_brouillage.h"
#include "vp_mesures.h"
#include "vp_perturber.h"
#include "vp_reel.h"
#include "vp_reseau.h"
#include "vp_scene.h"
#include "vp_voies.h"

static int usage(void)
{
    fprintf(stderr, "usage : vp_banc jouer --scenario NOM --maille KM --graine N --distances D1,D2,… [--chauffe S] "
                    "| jouer --reel DOSSIER --date AAAA-MM-JJ --heure HH:MM --stations B1,…,B7 --rovers R1[:PROFIL][,…] [--rover-complet] [--temoin-reel] [--sans-antennes] [--gps-seul|--galileo-seul] --scenario NOM "
                    "[--duree S] [--facteur F] --sortie FICHIER [--journal] [--diag FICHIER] [--sonde FICHIER] [--continuite 0|1|2] [--alterner-ancre S] [--sans-repli-plan] [--niveau-garder] [--plan-ecart M] [--plan-courbe M] [--plan-median M] [--plan-portee KM] [--proche KM] [--proche-toujours KM] [--bord-proche KM] [--masque-moyen DEG] [--sans-centre] [--hors-reseau] [--relief M] [--relief-rover M] [--humide F] [--bosse-humide M] [--sauts-cycles S [--sauts-sans-demi]] [--protection] [--protection-ratio R] [--protection-gonflement G] [--protection-risque P] [--protection-limites PLAN_CM,HAUT_CM] [--integrite FICHIER] [--ppp-rtk secours|partout|loin [--ppp-rtk-malgre-garde] [--ppp-rtk-iono-max MM] [--ppp-rtk-iono-mediane MM]] [--hauteur M [--hauteur-tropo-tenue] [--hauteur-lissage S] [--hauteur-duree S] [--hauteur-diag FICHIER]] [--rtcm|--sans-rtcm] [--sans-id-alterne] [--repli-immediat] [--pont KM] [--altitude] [--krigeage] [--krigeage-partout] [--krigeage-expo E] [--sans-bord-plan] [--bord-courbure M] [--bord-retour S] [--bord-gain G] [--bord-median M] [--loin KM --loin-mode base|rien|code] [--erreurs FICHIER] [--sonde-reelle FICHIER] [--rover2 FICHIER [--erreurs2 FICHIER] [--reglage2 nom=valeur]… [--sans-rover1]] [--erreurs1 FICHIER] [--erreurs-base-seule] [--fausses FICHIER] [--tranches SECONDES] [--cadence FICHIER] [--panne genre:BASE:début:durée:e:n:u]… [--sans-hauteur-antenne NOM[,NOM…]] [--deplacements FICHIER] [--veille-adaptative [--adapt-reseau]] [--hauteur-commune] [--reglage-adapt nom=valeur]… [--reglage-adapt-haut nom=valeur]… [--adapt-garde PLAN,HAUT] [--adapt-sans-effet] [--metriques FICHIER] [--etat FICHIER] [--silence BASE,DEBUT,DUREE] [--courbure] [--courbure-seuil M] [--temoin KM [--temoin-par-base] [--temoin-portee KM] [--temoin-biais-n N] [--temoin-sans-garde] [--temoin-coupe] [--temoin-fenetre N] [--temoin-depassements N] [--temoin-retour S]] [--refixer EL_DEG] [--direction est|nord|haut] [--base-visee K] [--liens-surveillance N] [--sans-multitrajet] [--surveillance-seule PAS] [--veille-au-pas] [--voisine-faible K] [--lien-inverse A-B] [--verite-reseau] [--reglage nom=valeur]… [--constellations LETTRES (G, E, C, R)] [--profils P1,P2,… (scène simulée)] [--par-rover FICHIER] [--glonass-ancre KM] [--rover1-entiers LETTRES] [--horloge-base K:MICROSECONDES] [--horloges-ramenees] [--horloges FICHIER] [--brouillage FICHIER_ETATS] [--perturber STATION:J1|…|L5:INTENSITE:DEBUT_S:DUREE_S:GRAINE[:AZIMUT_DEG]]\n"
                    "        vp_banc bilan FICHIER… [--par-scenario]\n"
                    "        vp_banc reseau --sourcetable FICHIER | --m3g FICHIER\n"
                    "        vp_banc iono FICHIER_OBS…\n"
                    "        vp_banc comparer FICHIER_OBS FICHIER_OBS\n"
                    "        vp_banc phases DOSSIER AAAA-MM-JJ HH:MM DUREE_S STATION1 STATION2\n"
                    "        vp_banc brouillage planchers DOSSIER AAAA-MM-JJ HEURE N_HEURES STATION…\n"
                    "        vp_banc brouillage instance DOSSIER AAAA-MM-JJ HH:MM STATION J1|J2|J3|J4|L1|L2|L3|L4|L5 INTENSITE DUREE_S GRAINE [AZIMUT_DEG]\n"
                    "        vp_banc scenarios\n");
    return 2;
}

static bool lire_double(const char *s, double *out)
{
    char *fin;
    errno = 0;
    double v = strtod(s, &fin);
    if (errno != 0 || fin == s || *fin != '\0') return false;
    *out = v;
    return true;
}

static bool lire_distances(const char *s, vp_reglages_scene *r)
{
    r->n_rovers = 0;
    while (*s) {
        char *fin;
        errno = 0;
        double v = strtod(s, &fin);
        if (errno != 0 || fin == s || r->n_rovers >= VP_MAX_ROVERS) return false;
        r->distances_km[r->n_rovers++] = v;
        if (*fin == ',') fin++;
        else if (*fin != '\0') return false;
        s = fin;
    }
    return r->n_rovers > 0;
}

/* Réglages de la veille modifiables depuis la ligne de commande (`--reglage nom=valeur`), pour
 * mesurer l'effet d'un seuil sans recompiler. */
/* Scène lue par tranches : le banc demande la tranche de l'époque `k`. */
typedef struct {
    vp_reel_flux *flux;
    vp_scene *scene;
} fil_de_l_eau;
static int avancer_tranche(void *ctx, size_t k)
{
    fil_de_l_eau *f = ctx;
    char err[300] = "";
    int rc = vp_reel_flux_avancer(f->flux, f->scene, k, err, sizeof err);
    if (rc != GC_OK) fprintf(stderr, "tranche de l'époque %zu impossible (code %d)%s%s\n", k, rc, err[0] ? " : " : "", err);
    return rc;
}

/* Panne libre : « genre:BASE:début_s:durée_s:est:nord:haut » (genre : saut, derive ou silence ; BASE : nom de la
 * station ; saut en mètres, dérive en mètres par heure). */
static bool lire_panne(const char *texte, vp_panne *p, char nom[5])
{
    char genre[12];
    double debut, duree, e, n, u;
    char base[8];
    if (sscanf(texte, "%11[a-z]:%7[A-Za-z0-9]:%lf:%lf:%lf:%lf:%lf", genre, base, &debut, &duree, &e, &n, &u) != 7) return false;
    if (strlen(base) != 4 || !(debut >= 0.0) || !(duree >= 0.0) || !isfinite(e) || !isfinite(n) || !isfinite(u)) return false;
    *p = (vp_panne){.base = 0, .debut_s = debut, .duree_s = duree, .enu = {e, n, u}};
    if (strcmp(genre, "saut") == 0) p->genre = VP_PANNE_SAUT;
    else if (strcmp(genre, "derive") == 0) {
        p->genre = VP_PANNE_DERIVE;
        for (int z = 0; z < 3; z++) p->enu[z] /= 3600.0;
    } else if (strcmp(genre, "silence") == 0) p->genre = VP_PANNE_SILENCE;
    else return false;
    for (int z = 0; z < 4; z++) nom[z] = (char)toupper((unsigned char)base[z]);
    nom[4] = '\0';
    return true;
}

/* Scénario de brouillage ou de leurre posé sur un récepteur d'une scène réelle :
 * « STATION:GENRE:INTENSITE:DEBUT_S:DUREE_S:GRAINE[:AZIMUT_DEG] », le début compté depuis celui de la fenêtre notée. */
typedef struct {
    char nom[5];
    vp_perturbation p; /* `debut` : encore compté depuis la fenêtre notée */
} perturbation_lue;
#define MAX_PERTURBATIONS 9
static bool lire_perturbation(const char *texte, perturbation_lue *out)
{
    char nom[8], genre[4];
    double x, debut, duree, az = 0.0;
    unsigned long long graine;
    int n = sscanf(texte, "%7[A-Za-z0-9]:%3[JL0-9]:%lf:%lf:%lf:%llu:%lf", nom, genre, &x, &debut, &duree, &graine, &az);
    if (n < 6 || strlen(nom) != 4 || !isfinite(x) || !(debut >= 0.0) || !(duree >= 1.0) || debut > 86400.0 || duree > 86400.0 || !isfinite(az)) return false;
    int g = -1;
    for (int q = 0; q < VP_PERT_N; q++)
        if (strcmp(genre, VP_PERT_NOMS[q]) == 0) g = q;
    if (g < 0) return false;
    for (int z = 0; z < 4; z++) out->nom[z] = (char)toupper((unsigned char)nom[z]);
    out->nom[4] = '\0';
    out->p = (vp_perturbation){.genre = (vp_pert_genre)g, .debut = (size_t)debut, .duree = (size_t)duree, .intensite = x, .azimut_rad = az * 3.14159265358979323846 / 180.0, .graine = graine};
    return true;
}

/* Mise en route du détecteur d'un récepteur d'une scène réelle : il lit, sans scénario, les mesures de la station
 * sur les deux heures qui précèdent la scène (moins si la journée commence plus tard : jamais la veille), pour que
 * ses seuils appris soient établis quand la scène commence, comme en service. Rend le nombre d'époques lues. */
#define BR_ELAN_S 7200
static size_t brouillage_elan(const vp_reel_demande *reel, const char *nom, vp_brouillage *b, char *err, size_t cap)
{
    size_t avant_s = (size_t)reel->heure * 3600 + (size_t)reel->minute * 60;
    if (avant_s > BR_ELAN_S) avant_s = BR_ELAN_S;
    if (avant_s < 60) return 0;
    ge_epoch debut = ge_epoch_from_gps_civil(reel->annee, (uint32_t)reel->mois, (uint32_t)reel->jour, (uint32_t)reel->heure, (uint32_t)reel->minute, 0.0);
    ge_epoch t0 = ge_epoch_add_secs(debut, -(double)avant_s);
    ge_civil c = ge_epoch_to_gps_civil(ge_epoch_add_secs(t0, 0.5));
    vp_reel_demande d = {.dossier = reel->dossier, .annee = (int)c.y, .mois = (int)c.m, .jour = (int)c.d, .heure = (int)c.h, .minute = (int)c.min, .duree_s = (double)avant_s, .n_rovers = 1,
                         .sans_antennes = reel->sans_antennes, .gps_seul = reel->gps_seul, .galileo_seul = reel->galileo_seul};
    d.rovers[0] = nom;
    vp_reel_station_seule st;
    if (vp_reel_station(&d, nullptr, &st, err, cap) != GC_OK) return 0;
    size_t lues = 0;
    for (size_t k = 0; k < st.n; k++) {
        vp_br_sortie e;
        if (vp_brouillage_epoque(b, ge_epoch_add_secs(t0, (double)k), &st.obs[k], &st.nav, &e) != GC_OK) break;
        lues++;
    }
    vp_reel_station_liberer(&st);
    return lues;
}

/* Réglage de la veille à seuils adaptatifs : « nom=valeur ». */
static bool regler_adapt(vp_reglages_adapt *r, const char *texte)
{
    double voisines = (double)r->voisines_min, plan = r->plan ? 1.0 : 0.0, haut = r->haut ? 1.0 : 0.0;
    const struct {
        const char *nom;
        double *champ;
    } table[] = {
        {"pas_s", &r->pas_s},   {"fenetre_s", &r->fenetre_s}, {"retard_s", &r->retard_s}, {"etabli_s", &r->etabli_s}, {"plancher_m", &r->plancher_m},
        {"kappa", &r->kappa},   {"seuil", &r->seuil},         {"retour_s", &r->retour_s}, {"voisines_min", &voisines}, {"plan", &plan},
        {"haut", &haut},
    };
    const char *egal = strchr(texte, '=');
    if (!egal) return false;
    size_t n = (size_t)(egal - texte);
    char *fin = nullptr;
    double v = strtod(egal + 1, &fin);
    if (fin == egal + 1 || *fin != '\0' || !isfinite(v) || v < 0.0) return false;
    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
        if (strlen(table[i].nom) != n || strncmp(texte, table[i].nom, n) != 0) continue;
        *table[i].champ = v;
        r->voisines_min = (size_t)voisines;
        r->plan = plan != 0.0;
        r->haut = haut != 0.0;
        return true;
    }
    return false;
}

/* Réglage du second rover d'évaluation : « nom=valeur ». */
static bool regler2(vp_rover2_reglages *r, const char *texte)
{
    double sats = (double)r->sats_min, arc = (double)r->arc_min, tenir = r->tenir ? 1.0 : 0.0, tropo = r->tropo_residuelle ? 1.0 : 0.0;
    double bds = r->beidou_entiers ? 1.0 : 0.0, geo = r->beidou_geo_entiers ? 1.0 : 0.0, repli = r->beidou_repli ? 1.0 : 0.0;
    const struct {
        const char *nom;
        double *champ;
    } table[] = {
        {"masque_deg", &r->masque_deg},           {"masque_fix_deg", &r->masque_fix_deg},   {"sigma_code_m", &r->sigma_code_m},
        {"sigma_phase_m", &r->sigma_phase_m},     {"iono_sigma0_m", &r->iono_sigma0_m},     {"iono_sigma_km_m", &r->iono_sigma_km_m},
        {"iono_tau_s", &r->iono_tau_s},           {"ratio_min", &r->ratio_min},             {"succes_min", &r->succes_min},
        {"residu_fixe_m", &r->residu_fixe_m},     {"amb_q_cycles2_s", &r->amb_q_cycles2_s}, {"residu_sigmas", &r->residu_sigmas},
        {"saut_gf_m", &r->saut_gf_m},             {"tropo_sigma_m", &r->tropo_sigma_m},     {"sats_min", &sats},
        {"arc_min", &arc},                        {"tenir", &tenir},                        {"tropo_residuelle", &tropo},
        {"glonass_code_facteur", &r->glonass_code_facteur}, {"beidou_entiers", &bds},     {"beidou_geo_entiers", &geo},
        {"beidou_repli", &repli},
    };
    const char *egal = strchr(texte, '=');
    if (!egal) return false;
    size_t n = (size_t)(egal - texte);
    char *fin = nullptr;
    double v = strtod(egal + 1, &fin);
    if (fin == egal + 1 || *fin != '\0' || !isfinite(v) || v < 0.0) return false;
    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
        if (strlen(table[i].nom) != n || strncmp(texte, table[i].nom, n) != 0) continue;
        *table[i].champ = v;
        r->sats_min = (size_t)sats;
        r->arc_min = (size_t)arc;
        r->tenir = tenir != 0.0;
        r->tropo_residuelle = tropo != 0.0;
        r->beidou_entiers = bds != 0.0;
        r->beidou_geo_entiers = geo != 0.0;
        r->beidou_repli = repli != 0.0;
        return true;
    }
    return false;
}

static bool regler(vp_reglages_veille *r, const char *texte)
{
    const struct {
        const char *nom;
        double *champ;
    } table[] = {
        {"base_plan_m", &r->base_plan_m},       {"base_haut_m", &r->base_haut_m},
        {"q_haut_m2_s", &r->q_haut_m2_s},       {"q_dep_m2_s", &r->q_dep_m2_s},         {"q_zwd_m2_s", &r->q_zwd_m2_s},
        {"sigma_if_m", &r->sigma_if_m},         {"td_saut_m", &r->td_saut_m},
        {"td_pas_m", &r->td_pas_m},             {"td_pas_sigmas", &r->td_pas_sigmas},
        {"residu_sigmas", &r->residu_sigmas},   {"residu_min_m", &r->residu_min_m},
        {"residu_duree_s", &r->residu_duree_s}, {"cumul_k", &r->cumul_k},
        {"cumul_h", &r->cumul_h},               {"sortie_s", &r->sortie_s},
        {"base_retour_s", &r->base_retour_s},   {"masque_deg", &r->masque_deg},
        {"base_plan_anticipe_m", &r->base_plan_anticipe_m}, {"base_retard_s", &r->base_retard_s},
        {"base_vitesse_s", &r->base_vitesse_s},
        {"rattrapage_sigmas", &r->rattrapage_sigmas}, {"rattrapage_min_m", &r->rattrapage_min_m},
        {"base_zwd_m", &r->base_zwd_m},         {"base_zwd_s", &r->base_zwd_s},
        {"trou_max_s", &r->trou_max_s},
        {"gf_saut_m", &r->gf_saut_m},           {"code_porteuse_m", &r->code_porteuse_m},
        {"reparer_ecart_cycles", &r->reparer_ecart_cycles}, {"reparer_dt_max_s", &r->reparer_dt_max_s},
        {"horloge_seuil_s", &r->horloge_seuil_s},
    };
    const char *egal = strchr(texte, '=');
    if (!egal) return false;
    size_t n = (size_t)(egal - texte);
    /* Réglages à deux états (0 ou 1). */
    if (n == strlen("retirer_quarantaines") && strncmp(texte, "retirer_quarantaines", n) == 0) {
        r->retirer_quarantaines = egal[1] == '1';
        return egal[1] == '0' || egal[1] == '1';
    }
    if (n == strlen("td_seul_ecarte") && strncmp(texte, "td_seul_ecarte", n) == 0) {
        r->td_seul_ecarte = egal[1] == '1';
        return egal[1] == '0' || egal[1] == '1';
    }
    if (n == strlen("reparer_sauts") && strncmp(texte, "reparer_sauts", n) == 0) {
        r->reparer_sauts = egal[1] == '1';
        return egal[1] == '0' || egal[1] == '1';
    }
    if (n == strlen("td_seul_sauts") && strncmp(texte, "td_seul_sauts", n) == 0) {
        r->td_seul_sauts = egal[1] == '1';
        return egal[1] == '0' || egal[1] == '1';
    }
    if (n == strlen("quarantaine_satellite") && strncmp(texte, "quarantaine_satellite", n) == 0) {
        r->quarantaine_satellite = egal[1] == '1';
        return egal[1] == '0' || egal[1] == '1';
    }
    for (size_t k = 0; k < sizeof table / sizeof *table; k++)
        if (strlen(table[k].nom) == n && strncmp(table[k].nom, texte, n) == 0) return lire_double(egal + 1, table[k].champ);
    return false;
}

/* `--silence BASE,DEBUT,DUREE` : une base se tait (secondes depuis le début de la fenêtre notée). */
static bool lire_silence(const char *s, vp_reglages_scene *r)
{
    char *fin;
    errno = 0;
    double base = strtod(s, &fin);
    if (errno != 0 || fin == s || *fin != ',' || base < 0.0 || base >= VP_N_BASES) return false;
    s = fin + 1;
    double debut = strtod(s, &fin);
    if (errno != 0 || fin == s || *fin != ',' || debut < 0.0) return false;
    s = fin + 1;
    double duree = strtod(s, &fin);
    if (errno != 0 || fin == s || *fin != '\0' || !(duree > 0.0)) return false;
    r->has_silence = true;
    r->silence_base = (size_t)base;
    r->silence_debut_s = debut;
    r->silence_duree_s = duree;
    return true;
}

/* `--bases e,n;e,n;…` : sept bases (est, nord en km depuis le rover). */
static bool lire_bases(const char *s, vp_reglages_scene *r)
{
    for (size_t k = 0; k < VP_N_BASES; k++) {
        char *fin;
        errno = 0;
        double e = strtod(s, &fin);
        if (errno != 0 || fin == s || *fin != ',') return false;
        s = fin + 1;
        double n = strtod(s, &fin);
        if (errno != 0 || fin == s || (k + 1 < VP_N_BASES ? *fin != ';' : *fin != '\0')) return false;
        s = fin + 1;
        r->bases_km[k][0] = e;
        r->bases_km[k][1] = n;
    }
    r->reel = true;
    r->n_rovers = 1;
    r->distances_km[0] = hypot(r->bases_km[0][0], r->bases_km[0][1]);
    return true;
}

static bool lire_fichier(const char *chemin, uint8_t **out, size_t *n)
{
    FILE *f = fopen(chemin, "rb");
    if (!f) return false;
    size_t cap = 1 << 16, len = 0;
    uint8_t *b = malloc(cap);
    while (b) {
        size_t lu = fread(b + len, 1, cap - len, f);
        len += lu;
        if (lu == 0) break;
        if (len == cap) {
            if (cap > ((size_t)1 << 28)) break;
            cap *= 2;
            uint8_t *nb = realloc(b, cap);
            if (!nb) {
                free(b);
                b = nullptr;
            } else {
                b = nb;
            }
        }
    }
    fclose(f);
    if (!b) return false;
    *out = b;
    *n = len;
    return true;
}

/* `reseau --sourcetable F | --m3g F` : couverture du territoire et trois sites types. */
static int reseau(int argc, char **argv)
{
    if (argc != 2 || (strcmp(argv[0], "--sourcetable") != 0 && strcmp(argv[0], "--m3g") != 0)) return usage();
    uint8_t *b;
    size_t n;
    if (!lire_fichier(argv[1], &b, &n)) {
        fprintf(stderr, "fichier illisible : %s\n", argv[1]);
        return 1;
    }
    vp_reseau r;
    int rc = strcmp(argv[0], "--m3g") == 0 ? vp_reseau_lire_m3g(b, n, &r) : vp_reseau_lire_sourcetable(b, n, &r);
    free(b);
    if (rc != GC_OK) return 1;
    printf("stations lues : %zu ; écartées : %zu ; gardées : %zu\n", r.lues, r.ecartees, r.n);
    vp_couverture c;
    vp_site sites[VP_N_SITES];
    if (vp_reseau_couverture(&r, &c) != GC_OK || vp_reseau_sites(&r, sites) != GC_OK) {
        vp_reseau_liberer(&r);
        fprintf(stderr, "réseau vide ou trop petit\n");
        return 1;
    }
    printf("territoire (France métropolitaine continentale, contour approché, %zu cellules de 0,05°) :\n", c.cellules);
    printf("  à moins de 15 km d'une base : %.1f %% ; de 15 à 50 km : %.1f %% ; à plus de 50 km : %.1f %%\n", 100.0 * c.part_proche,
           100.0 * c.part_moyenne, 100.0 * c.part_loin);
    printf("  distance à la base la plus proche : médiane %.1f km, 90e centile %.1f km, maximum %.1f km\n", c.distance_mediane_km,
           c.distance_p90_km, c.distance_max_km);
    printf("  bases sur le territoire : %zu ; voisine la plus proche : médiane %.1f km, 90e centile %.1f km, maximum %.1f km\n",
           c.bases_du_pays, c.voisine_mediane_km, c.voisine_p90_km, c.voisine_max_km);
    static const double rayons[] = {2.0, 5.0, 10.0};
    for (size_t q = 0; q < sizeof rayons / sizeof *rayons; q++) {
        vp_temoins t;
        if (vp_reseau_temoins(&r, rayons[q], &t) != GC_OK) continue;
        printf("stations témoins, base libre si une autre est à moins de %.0f km : %zu témoins sur %zu bases ; %zu zones (triangles) sur le territoire, dont %zu avec un témoin (%.1f %%) ; "
               "part du territoire dans une zone : %.1f %%, dans une zone à témoin : %.1f %% ; bases surveillées (sommets d'une zone à témoin) : %zu sur %zu ; zones qui ont une base surveillée : %zu (%.1f %% du territoire) ; "
               "à moins de 15 km d'une base : %.1f %% avant, %.1f %% après\n",
               t.rayon_km, t.temoins, t.bases, t.zones, t.zones_avec_temoin, t.zones ? 100.0 * (double)t.zones_avec_temoin / (double)t.zones : 0.0,
               100.0 * t.part_zones, 100.0 * t.part_avec_temoin, t.bases_surveillees, t.bases_gardees, t.zones_voisines, 100.0 * t.part_voisines,
               100.0 * t.part_proche_avant, 100.0 * t.part_proche_apres);
    }
    for (int k = 0; k < VP_N_SITES; k++) {
        const vp_site *s = &sites[k];
        if (!s->trouve) {
            printf("site %s : aucun\n", VP_SITES[k]);
            continue;
        }
        printf("site %s : base la plus proche à %.1f km ; %zu bases à moins de 30 km ; %.0f° d'azimut sans base ; sept bases de %.1f à %.1f km\n",
               VP_SITES[k], s->proche_km, s->bases_30km, s->secteur_vide_deg, s->distance_km[0], s->distance_km[VP_SITE_BASES - 1]);
        printf("  --bases ");
        for (int q = 0; q < VP_SITE_BASES; q++) printf("%s%.2f,%.2f", q ? ";" : "", s->est_km[q], s->nord_km[q]);
        printf("\n");
    }
    vp_reseau_liberer(&r);
    return 0;
}

static int jouer(int argc, char **argv)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 900.0, .duree_s = 3600.0};
    const char *sortie = nullptr;
    bool journal = false, has_distances = false, courbure = false;
    const char *diag = nullptr, *sonde = nullptr;
    double courbure_seuil = VP_COURBURE_SEUIL_M, refixer_el = -1.0, liens_surv = 0.0, pas_ref = 0.0, temoin_km = 0.0;
    bool temoin_par_base = false, bord_plan = true, altitude = false, krigeage = false, krigeage_partout = false, rtcm = true, repli_immediat = false, sans_id_alterne = false, hauteur_tropo_tenue = false;
    double krigeage_expo = 0.0, bord_proche = VP_PROCHE_KM;
    double loin_km = VP_LOIN_KM, bord_gain = VP_BORD_GAIN_MAX, bord_median = VP_PLAN_MEDIAN_M; double pont_km = 0.0;
    int loin_mode = 2;
    double temoin_portee = 0.0;
    bool temoin_sans_garde = false, temoin_coupe = false, repli_plan = true, niveau_garder = false;
    int continuite = 2;
    double plan_courbe = 0.0, plan_median = 0.0, bord_courbure = VP_BORD_COURBURE_M, bord_retour = VP_BORD_RETOUR_S;
    double alterner_s = 0.0, plan_ecart = 0.0, plan_portee = 0.0, proche_km = VP_PROCHE_KM, proche_toujours = 0.0, masque_moyen = 0.0;
    const char *chemin_par_rover = nullptr, *chemin_erreurs = nullptr, *chemin_metriques = nullptr, *chemin_etat = nullptr, *chemin_hauteur = nullptr, *chemin_integrite = nullptr, *chemin_sonde_reelle = nullptr, *chemin_rover2 = nullptr, *chemin_erreurs2 = nullptr, *chemin_erreurs1 = nullptr, *chemin_fausses = nullptr, *chemin_cadence = nullptr;
    size_t tranches_s = 0;
    const char *chemin_deplacements = nullptr;
    const char *chemin_brouillage = nullptr;
    perturbation_lue perturbations[MAX_PERTURBATIONS];
    size_t n_perturbations = 0;
    char noms_sans_hauteur[40] = "";
    bool adaptative = false, hauteur_commune = false, adapt_sans_effet = false, adapt_reseau = false;
    double adapt_garde[2] = {0.0, 0.0};
    vp_reglages_adapt ra, ra_haut;
    vp_reglages_adapt_defaut(&ra);
    vp_reglages_adapt_defaut(&ra_haut);
    ra_haut.kappa = VP_ADAPT_KAPPA_HAUT;
    char noms_pannes[VP_MAX_PANNES][5];
    fil_de_l_eau fil = {0};
    bool protection = false;
    double y_lim = 0.0;
    ri_reglages rp;
    ri_reglages_defaut(&rp);
    double hauteur_seuil = 0.0, hauteur_lissage = 0.0, hauteur_duree = 0.0;
    int etat_mode = 0;
    bool etat_malgre_garde = false;
    double etat_iono_max = 0.0, etat_iono_mediane = 0.0;
    gv_reglages_temoin rtm;
    gv_reglages_temoin_default(&rtm);
    bool veille_au_pas = false, has_inverse = false, has_bases = false;
    size_t inverse[2] = {0, 0};
    vp_reglages_veille rv;
    vp_rover2_reglages rv2;
    vp_rover2_reglages_defaut(&rv2);
    bool sans_rover1 = false, erreurs_base_seule = false;
    double glonass_ancre_km = 0.0;
    unsigned rover1_entiers = 0;
    vp_reglages_veille_defaut(&rv);
    /* Scène réelle (vp_reel) : dossier des données, instant, stations. */
    vp_reel_demande reel = {0};
    char noms_reels[VP_N_BASES + VP_MAX_ROVERS][5];
    size_t n_bases_reelles = 0;
    for (int i = 0; i < argc; i++) {
        const char *o = argv[i];
        if (strcmp(o, "--rover-complet") == 0) {
            reel.rover_complet = true;
            continue;
        }
        if (strcmp(o, "--temoin-reel") == 0) {
            reel.temoin = true;
            continue;
        }
        if (strcmp(o, "--sans-antennes") == 0) {
            reel.sans_antennes = true;
            continue;
        }
        if (strcmp(o, "--horloges-ramenees") == 0) {
            reel.horloges_ramenees = true;
            continue;
        }
        if (strcmp(o, "--horloges") == 0 && i + 1 < argc) {
            reel.horloges = fopen(argv[++i], "w");
            if (!reel.horloges) return usage();
            fprintf(reel.horloges, "station,t_s,ecart_s\n");
            continue;
        }
        if (strcmp(o, "--gps-seul") == 0) {
            reel.gps_seul = true;
            continue;
        }
        if (strcmp(o, "--galileo-seul") == 0) {
            reel.galileo_seul = true;
            continue;
        }
        if (strcmp(o, "--journal") == 0) {
            journal = true;
            continue;
        }
        if (strcmp(o, "--protection") == 0) {
            protection = true;
            continue;
        }
        if (strcmp(o, "--temoin-sans-garde") == 0) {
            temoin_sans_garde = true;
            continue;
        }
        if (strcmp(o, "--erreurs-base-seule") == 0) {
            erreurs_base_seule = true;
            continue;
        }
        if (strcmp(o, "--sans-rover1") == 0) {
            sans_rover1 = true;
            continue;
        }
        if (strcmp(o, "--veille-adaptative") == 0) {
            adaptative = true;
            continue;
        }
        if (strcmp(o, "--adapt-reseau") == 0) {
            adapt_reseau = true;
            continue;
        }
        if (strcmp(o, "--hauteur-commune") == 0) {
            hauteur_commune = true;
            continue;
        }
        if (strcmp(o, "--adapt-sans-effet") == 0) {
            adapt_sans_effet = true;
            continue;
        }
        if (strcmp(o, "--sans-centre") == 0) {
            r.sans_centre = true;
            continue;
        }
        if (strcmp(o, "--hors-reseau") == 0) {
            r.hors_reseau = true;
            continue;
        }
        if (strcmp(o, "--sans-id-alterne") == 0) {
            sans_id_alterne = true;
            continue;
        }
        if (strcmp(o, "--ppp-rtk-malgre-garde") == 0) {
            etat_malgre_garde = true;
            continue;
        }
        if (strcmp(o, "--sauts-sans-demi") == 0) {
            r.sauts_sans_demi = true;
            continue;
        }
        if (strcmp(o, "--hauteur-tropo-tenue") == 0) {
            hauteur_tropo_tenue = true;
            continue;
        }
        if (strcmp(o, "--repli-immediat") == 0) {
            repli_immediat = true;
            continue;
        }
        if (strcmp(o, "--rtcm") == 0 || strcmp(o, "--sans-rtcm") == 0) {
            rtcm = o[2] == 'r';
            continue;
        }
        if (strcmp(o, "--altitude") == 0) {
            altitude = true;
            continue;
        }
        if (strcmp(o, "--krigeage") == 0) {
            krigeage = true;
            continue;
        }
        if (strcmp(o, "--krigeage-partout") == 0) {
            krigeage_partout = true;
            continue;
        }
        if (strcmp(o, "--sans-bord-plan") == 0) {
            bord_plan = false;
            continue;
        }
        if (strcmp(o, "--niveau-garder") == 0) {
            niveau_garder = true;
            continue;
        }
        if (strcmp(o, "--repli-plan") == 0) {
            repli_plan = true;
            continue;
        }
        if (strcmp(o, "--sans-repli-plan") == 0) {
            repli_plan = false;
            continue;
        }
        if (strcmp(o, "--temoin-par-base") == 0) {
            temoin_par_base = true;
            continue;
        }
        if (strcmp(o, "--temoin-coupe") == 0) {
            temoin_coupe = true;
            continue;
        }
        if (strcmp(o, "--courbure") == 0) {
            courbure = true;
            continue;
        }
        if (strcmp(o, "--veille-au-pas") == 0) {
            veille_au_pas = true;
            continue;
        }
        if (strcmp(o, "--sans-multitrajet") == 0) {
            r.sans_multitrajet = true;
            continue;
        }
        if (strcmp(o, "--verite-reseau") == 0) {
            r.verite_reseau = true;
            continue;
        }
        if (i + 1 >= argc) return usage();
        const char *v = argv[++i];
        double x;
        if (strcmp(o, "--reel") == 0) {
            reel.dossier = v;
        } else if (strcmp(o, "--date") == 0 && sscanf(v, "%d-%d-%d", &reel.annee, &reel.mois, &reel.jour) == 3) {
        } else if (strcmp(o, "--heure") == 0 && sscanf(v, "%d:%d", &reel.heure, &reel.minute) == 2) {
        } else if (strcmp(o, "--stations") == 0 || strcmp(o, "--rovers") == 0) {
            /* Noms de quatre caractères séparés par des virgules : sept bases, ou un à vingt rovers. Un rover peut
             * porter un profil de constellations (« NOM:GEC ») ; la même station peut alors revenir sous un autre. */
            bool rovers = o[2] == 'r';
            size_t nb = 0, max = rovers ? VP_MAX_ROVERS : VP_N_BASES;
            for (const char *q = v; *q;) {
                size_t w = strcspn(q, ",");
                unsigned profil = 0;
                if (nb >= max) return usage();
                char *dst = noms_reels[rovers ? VP_N_BASES + nb : nb];
                if (vp_rover_lire(q, w, dst, &profil) != GC_OK || (!rovers && w != 4)) return usage();
                if (rovers) {
                    reel.rovers[nb] = dst;
                    reel.profils[nb] = profil;
                } else {
                    reel.bases[nb] = dst;
                }
                nb++;
                q += w;
                if (*q == ',') q++;
            }
            if (rovers) reel.n_rovers = nb;
            else n_bases_reelles = nb;
        } else if (strcmp(o, "--scenario") == 0) {
            if (vp_scenario_de(v, &r.scenario) != GC_OK) {
                fprintf(stderr, "scénario inconnu : %s\n", v);
                return 2;
            }
        } else if (strcmp(o, "--maille") == 0 && lire_double(v, &x)) {
            r.maille_km = x;
        } else if (strcmp(o, "--graine") == 0 && lire_double(v, &x) && x >= 0.0 && x < 1e15) {
            r.graine = (uint64_t)x;
        } else if (strcmp(o, "--chauffe") == 0 && lire_double(v, &x)) {
            r.chauffe_s = x;
        } else if (strcmp(o, "--duree") == 0 && lire_double(v, &x)) {
            r.duree_s = x;
        } else if (strcmp(o, "--direction") == 0 && (strcmp(v, "est") == 0 || strcmp(v, "nord") == 0 || strcmp(v, "haut") == 0)) {
            r.direction = v[0] == 'e' ? 1 : v[0] == 'n' ? 2 : 3;
        } else if (strcmp(o, "--facteur") == 0 && lire_double(v, &x) && x > 0.0) {
            r.facteur = x;
        } else if (strcmp(o, "--distances") == 0 && lire_distances(v, &r)) {
            has_distances = true;
        } else if (strcmp(o, "--constellations") == 0 && vp_sys_lire(v, &r.systemes) == GC_OK) {
            reel.systemes = r.systemes;
        } else if (strcmp(o, "--profils") == 0 && vp_profils_lire(v, r.profils_liste, &r.n_profils) == GC_OK) {
        } else if (strcmp(o, "--par-rover") == 0) {
            chemin_par_rover = v;
        } else if (strcmp(o, "--rover1-entiers") == 0 && vp_sys_lire(v, &rover1_entiers) == GC_OK) {
        } else if (strcmp(o, "--glonass-ancre") == 0 && lire_double(v, &x)) {
            glonass_ancre_km = x > 0.0 ? x : -1.0; /* 0 : GLONASS jamais servi depuis l'ancre hors proximité */
        } else if (strcmp(o, "--sortie") == 0) {
            sortie = v;
        } else if (strcmp(o, "--diag") == 0) {
            diag = v;
        } else if (strcmp(o, "--surveillance-seule") == 0 && lire_double(v, &x) && x >= 1.0 && x <= 300.0) {
            pas_ref = x;
        } else if (strcmp(o, "--bases") == 0 && lire_bases(v, &r)) {
            has_bases = true;
        } else if (strcmp(o, "--voisine-faible") == 0 && lire_double(v, &x) && x >= 1.0 && x < (double)VP_N_BASES) {
            r.voisine_faible = (size_t)x;
        } else if (strcmp(o, "--lien-inverse") == 0 && strlen(v) == 3 && v[1] == '-' && v[0] >= '0' && v[0] <= '6' && v[2] >= '0' &&
                   v[2] <= '6') {
            has_inverse = true;
            inverse[0] = (size_t)(v[0] - '0');
            inverse[1] = (size_t)(v[2] - '0');
        } else if (strcmp(o, "--horloge-base") == 0) {
            char *fin = nullptr;
            unsigned long kb = strtoul(v, &fin, 10);
            if (!fin || fin == v || *fin != ':' || kb >= VP_N_BASES || !lire_double(fin + 1, &x)) return usage();
            r.horloge_base = (size_t)kb + 1; /* rang de la base (0 : la centrale), plus un */
            r.horloge_s = x * 1e-6; /* donnée en microsecondes */
        } else if (strcmp(o, "--base-visee") == 0 && lire_double(v, &x) && x >= 0.0 && x < (double)VP_N_BASES) {
            r.base_visee = (size_t)x;
        } else if (strcmp(o, "--liens-surveillance") == 0 && lire_double(v, &x) && x >= 0.0 && x <= 3.0) {
            liens_surv = x;
        } else if (strcmp(o, "--refixer") == 0 && lire_double(v, &x)) {
            refixer_el = x;
        } else if (strcmp(o, "--continuite") == 0 && (strcmp(v, "0") == 0 || strcmp(v, "1") == 0 || strcmp(v, "2") == 0)) {
            continuite = v[0] - '0';
        } else if (strcmp(o, "--bord-proche") == 0 && lire_double(v, &x) && x >= 0.0) {
            bord_proche = x;
        } else if (strcmp(o, "--rover2") == 0) {
            chemin_rover2 = v;
        } else if (strcmp(o, "--erreurs2") == 0) {
            chemin_erreurs2 = v;
        } else if (strcmp(o, "--erreurs1") == 0) {
            chemin_erreurs1 = v;
        } else if (strcmp(o, "--fausses") == 0) {
            chemin_fausses = v;
        } else if (strcmp(o, "--cadence") == 0) {
            chemin_cadence = v;
        } else if (strcmp(o, "--sans-hauteur-antenne") == 0) {
            /* Stations (quatre au plus, séparées par des virgules) dont la hauteur d'antenne de l'en-tête est ignorée. */
            size_t nq = 0;
            snprintf(noms_sans_hauteur, sizeof noms_sans_hauteur, "%s", v);
            for (char *p = strtok(noms_sans_hauteur, ","); p && nq < 4; p = strtok(nullptr, ",")) reel.sans_hauteur[nq++] = p;
        } else if (strcmp(o, "--deplacements") == 0) {
            chemin_deplacements = v;
        } else if (strcmp(o, "--brouillage") == 0) {
            chemin_brouillage = v;
        } else if (strcmp(o, "--perturber") == 0) {
            if (n_perturbations >= MAX_PERTURBATIONS || !lire_perturbation(v, &perturbations[n_perturbations])) {
                fprintf(stderr, "perturbation illisible (STATION:GENRE:INTENSITE:DEBUT_S:DUREE_S:GRAINE[:AZIMUT_DEG]) : %s\n", v);
                return 2;
            }
            n_perturbations++;
        } else if (strcmp(o, "--reglage-adapt") == 0 || strcmp(o, "--reglage-adapt-haut") == 0) {
            if (!regler_adapt(o[15] == '-' ? &ra_haut : &ra, v)) {
                fprintf(stderr, "réglage de la veille adaptative inconnu ou illisible : %s\n", v);
                return 2;
            }
        } else if (strcmp(o, "--adapt-garde") == 0) {
            if (sscanf(v, "%lf,%lf", &adapt_garde[0], &adapt_garde[1]) != 2 || !(adapt_garde[0] > 0.0) || !(adapt_garde[1] > 0.0)) return usage();
        } else if (strcmp(o, "--tranches") == 0) {
            tranches_s = strtoul(v, nullptr, 10);
            if (tranches_s < 60) return usage();
        } else if (strcmp(o, "--panne") == 0) {
            if (r.n_pannes >= VP_MAX_PANNES || !lire_panne(v, &r.pannes[r.n_pannes], noms_pannes[r.n_pannes])) {
                fprintf(stderr, "panne illisible (genre:BASE:début_s:durée_s:est:nord:haut) : %s\n", v);
                return 2;
            }
            r.n_pannes++;
        } else if (strcmp(o, "--erreurs") == 0) {
            chemin_erreurs = v;
        } else if (strcmp(o, "--sonde-reelle") == 0) {
            chemin_sonde_reelle = v;
        } else if (strcmp(o, "--pont") == 0 && lire_double(v, &x) && x >= 0.0) {
            pont_km = x;
        } else if (strcmp(o, "--ppp-rtk") == 0 && (strcmp(v, "secours") == 0 || strcmp(v, "partout") == 0 || strcmp(v, "loin") == 0 || strcmp(v, "non") == 0)) {
            etat_mode = v[0] == 's' ? 1 : v[0] == 'p' ? 2 : v[0] == 'l' ? 3 : 0;
        } else if (strcmp(o, "--ppp-rtk-iono-max") == 0 && lire_double(v, &x) && x > 0.0) {
            etat_iono_max = 1e-3 * x;
        } else if (strcmp(o, "--ppp-rtk-iono-mediane") == 0 && lire_double(v, &x) && x > 0.0) {
            etat_iono_mediane = 1e-3 * x;
        } else if (strcmp(o, "--hauteur") == 0 && lire_double(v, &x) && x >= 0.0) {
            hauteur_seuil = x;
        } else if (strcmp(o, "--hauteur-lissage") == 0 && lire_double(v, &x) && x >= 0.0) {
            hauteur_lissage = x;
        } else if (strcmp(o, "--hauteur-duree") == 0 && lire_double(v, &x) && x >= 0.0) {
            hauteur_duree = x;
        } else if (strcmp(o, "--integrite") == 0) {
            chemin_integrite = v;
            protection = true;
        } else if (strcmp(o, "--protection-ratio") == 0 && lire_double(v, &x) && x >= 0.0) {
            rp.ratio_min = x;
            protection = true;
        } else if (strcmp(o, "--protection-gonflement") == 0 && lire_double(v, &x) && x > 0.0) {
            rp.gonflement_fixe = x;
            protection = true;
        } else if (strcmp(o, "--protection-risque") == 0 && lire_double(v, &x) && x > 0.0 && x < 1.0) {
            rp.risque = x;
            protection = true;
        } else if (strcmp(o, "--protection-limites") == 0 && sscanf(v, "%lf,%lf", &x, &y_lim) == 2 && x > 0.0 && y_lim > 0.0) {
            rp.limite_plan_m = 0.01 * x;
            rp.limite_haut_m = 0.01 * y_lim;
            protection = true;
        } else if (strcmp(o, "--hauteur-diag") == 0) {
            chemin_hauteur = v;
        } else if (strcmp(o, "--metriques") == 0) {
            chemin_metriques = v;
        } else if (strcmp(o, "--etat") == 0) {
            chemin_etat = v;
        } else if (strcmp(o, "--krigeage-expo") == 0 && lire_double(v, &x) && x > 0.0 && x < 2.0) {
            krigeage_expo = x;
        } else if (strcmp(o, "--bord-median") == 0 && lire_double(v, &x) && x >= 0.0) {
            bord_median = x;
        } else if (strcmp(o, "--bord-gain") == 0 && lire_double(v, &x) && x >= 0.0) {
            bord_gain = x;
        } else if (strcmp(o, "--loin") == 0 && lire_double(v, &x) && x >= 0.0) {
            loin_km = x;
        } else if (strcmp(o, "--loin-mode") == 0 && (strcmp(v, "base") == 0 || strcmp(v, "rien") == 0 || strcmp(v, "code") == 0)) {
            loin_mode = v[0] == 'b' ? 0 : v[0] == 'r' ? 1 : 2;
        } else if (strcmp(o, "--masque-moyen") == 0 && lire_double(v, &x) && x > 0.0 && x < 90.0) {
            masque_moyen = x;
        } else if (strcmp(o, "--proche-toujours") == 0 && lire_double(v, &x) && x > 0.0) {
            proche_toujours = x;
        } else if (strcmp(o, "--proche") == 0 && lire_double(v, &x)) {
            proche_km = x > 0.0 ? x : x < 0.0 ? -1.0 : 0.0;
        } else if (strcmp(o, "--plan-portee") == 0 && lire_double(v, &x)) {
            plan_portee = x > 0.0 ? x : -1.0;
        } else if (strcmp(o, "--relief") == 0 && lire_double(v, &x) && x >= 0.0) {
            r.relief_m = x;
        } else if (strcmp(o, "--relief-rover") == 0 && lire_double(v, &x)) {
            r.relief_rover_m = x;
        } else if (strcmp(o, "--humide") == 0 && lire_double(v, &x) && x >= 0.0) {
            r.humide = x;
        } else if (strcmp(o, "--bosse-humide") == 0 && lire_double(v, &x) && x >= 0.0) {
            r.bosse_humide_m = x;
        } else if (strcmp(o, "--sauts-cycles") == 0 && lire_double(v, &x) && x >= 0.0) {
            r.sauts_cycles_s = x;
        } else if (strcmp(o, "--bord-courbure") == 0 && lire_double(v, &x) && x >= 0.0) {
            bord_courbure = x;
        } else if (strcmp(o, "--bord-retour") == 0 && lire_double(v, &x) && x >= 0.0) {
            bord_retour = x;
        } else if (strcmp(o, "--plan-courbe") == 0 && lire_double(v, &x)) {
            plan_courbe = x > 0.0 ? x : -1.0;
        } else if (strcmp(o, "--plan-median") == 0 && lire_double(v, &x) && x >= 0.0) {
            plan_median = x;
        } else if (strcmp(o, "--plan-ecart") == 0 && lire_double(v, &x) && x > 0.0) {
            plan_ecart = x;
        } else if (strcmp(o, "--alterner-ancre") == 0 && lire_double(v, &x) && x >= 1.0) {
            alterner_s = x;
        } else if (strcmp(o, "--silence") == 0 && lire_silence(v, &r)) {
        } else if (strcmp(o, "--temoin") == 0 && lire_double(v, &x) && x > 0.0) {
            temoin_km = x;
        } else if (strcmp(o, "--temoin-biais-n") == 0 && lire_double(v, &x) && x >= 1.0) {
            rtm.biais_n = (size_t)x;
        } else if (strcmp(o, "--temoin-portee") == 0 && lire_double(v, &x) && x > 0.0) {
            temoin_portee = x;
        } else if (strcmp(o, "--temoin-fenetre") == 0 && lire_double(v, &x) && x >= 1.0) {
            rtm.fenetre = (size_t)x;
        } else if (strcmp(o, "--temoin-depassements") == 0 && lire_double(v, &x) && x >= 1.0) {
            rtm.depassements = (size_t)x;
        } else if (strcmp(o, "--temoin-retour") == 0 && lire_double(v, &x) && x >= 0.0) {
            rtm.retour_s = x;
        } else if (strcmp(o, "--courbure-seuil") == 0 && lire_double(v, &x) && x >= 0.0) {
            courbure_seuil = x;
        } else if (strcmp(o, "--sonde") == 0) {
            sonde = v;
            r.sondes = true;
        } else if (strcmp(o, "--reglage2") == 0) {
            if (!regler2(&rv2, v)) {
                fprintf(stderr, "réglage du second rover inconnu ou illisible : %s\n", v);
                return 2;
            }
        } else if (strcmp(o, "--reglage") == 0) {
            if (!regler(&rv, v)) {
                fprintf(stderr, "réglage inconnu ou illisible : %s\n", v);
                return 2;
            }
        } else {
            return usage();
        }
    }
    if (reel.dossier) {
        if (!sortie || has_distances || has_bases || temoin_km > 0.0 || n_bases_reelles != VP_N_BASES || reel.n_rovers == 0 || reel.annee == 0) return usage();
    } else if (!sortie || (!has_distances && !has_bases)) {
        return usage();
    }
    if ((n_perturbations > 0 || chemin_brouillage) && (!reel.dossier || tranches_s > 0)) {
        fprintf(stderr, "--perturber et --brouillage : sur une scène réelle lue en entier seulement\n");
        return 2;
    }
    if (temoin_km > 0.0) {
        /* La station témoin s'ajoute après les rovers. */
        if (has_bases || r.n_rovers >= VP_MAX_ROVERS) return usage();
        r.distances_km[r.n_rovers++] = temoin_km;
        r.temoin = true;
    }
    vp_scene *s = malloc(sizeof *s);
    vp_table *t = calloc(1, sizeof *t);
    int rc = GC_ERR_NOMEM;
    char err_reel[600] = "";
    vp_reel_bilan *lu = reel.dossier ? calloc(1, sizeof *lu) : nullptr;
    if (s && t && reel.dossier && lu) {
        reel.chauffe_s = r.chauffe_s;
        reel.duree_s = r.duree_s;
        reel.scenario = r.scenario;
        reel.pannes = &r;
        for (size_t q = 0; q < r.n_pannes; q++) reel.pannes_noms[q] = noms_pannes[q];
        if (tranches_s > 0) {
            rc = vp_reel_flux_ouvrir(&reel, tranches_s, s, lu, &fil.flux, err_reel, sizeof err_reel);
            fil.scene = s;
        } else {
            rc = vp_reel_creer(&reel, s, lu, err_reel, sizeof err_reel);
        }
    } else if (s && t && !reel.dossier) {
        rc = vp_scene_creer(&r, s);
    }
    if (rc != GC_OK) {
        fprintf(stderr, "scène impossible (code %d)%s%s\n", rc, err_reel[0] ? " : " : "", err_reel);
        free(s);
        free(t);
        free(lu);
        return 1;
    }
    if (journal && reel.dossier) {
        fprintf(stderr, "%s, scène réelle du %04d-%02d-%02d à %02d:%02d (temps GPS), coordonnées %s à l'époque %s, %zu éphémérides : %s\n",
                VP_SCENARIOS[r.scenario], reel.annee, reel.mois, reel.jour, reel.heure, reel.minute, lu->repere, lu->epoque, lu->ephemerides, s->journal);
        if (err_reel[0]) fprintf(stderr, "  fichier écarté : %s\n", err_reel);
        for (size_t k = 0; k < lu->n_st; k++)
            fprintf(stderr, "  %s %s : à %.1f km de la première base, récepteur %s, antenne %s%s, %zu époques, %zu sans mesure, en-tête à %.2f m de la coordonnée publiée\n",
                    k < VP_N_BASES ? "base " : "rover", lu->st[k].nom, hypot(s->plan_km[k][0], s->plan_km[k][1]), lu->st[k].recepteur, lu->st[k].antenne,
                    !lu->st[k].antenne_trouvee ? (reel.sans_antennes ? " (non corrigée)" : " (ABSENTE du fichier d'antennes)") : (lu->st[k].sans_radome ? " (modèle sans radôme)" : ""),
                    lu->st[k].epoques, lu->st[k].manquantes, lu->st[k].ecart_entete_m);
        fprintf(stderr, "  plus grand écart d'horloge par station (ms)%s :", reel.horloges_ramenees ? ", mesures ramenées à l'instant nominal (--horloges-ramenees)" : "");
        for (size_t k = 0; k < lu->n_st; k++) fprintf(stderr, " %s %.4f", lu->st[k].nom, 1e3 * lu->st[k].horloge_max_s);
        fprintf(stderr, "\n");
        for (size_t k = 0; k < lu->n_st; k++)
            if (lu->st[k].coordonnee_de_complement) fprintf(stderr, "  %s : coordonnée prise dans le fichier de complément (absente de la combinaison de la semaine)\n", lu->st[k].nom);
    } else if (journal) {
        fprintf(stderr, "%s, maille %.0f km, graine %llu : %s\n", VP_SCENARIOS[r.scenario], r.maille_km,
                (unsigned long long)r.graine, s->journal);
    }
    free(lu);
    /* Scénarios de brouillage ou de leurre posés sur les mesures d'un récepteur de la scène (bases puis rovers). */
    for (size_t q = 0; q < n_perturbations; q++) {
        /* Le rang est celui de la scène, qui range les bases par distance au premier rover. */
        size_t rang = vp_reel_rang(s, perturbations[q].nom);
        if (rang == SIZE_MAX) {
            fprintf(stderr, "--perturber : %s n'est pas dans la scène\n", perturbations[q].nom);
            return 2;
        }
        vp_perturbation p = perturbations[q].p;
        p.debut += s->chauffe;
        vp_pert_bilan bilan;
        int rp = vp_perturber(&p, s->run.receivers[rang].obs, s->run.receivers[rang].truth, s->n, 1.0, &bilan);
        if (rp != GC_OK && rp != GC_NONE) {
            fprintf(stderr, "--perturber : scénario refusé pour %s (code %d)\n", perturbations[q].nom, rp);
            return 2;
        }
        if (journal)
            fprintf(stderr, "  perturbation %s sur %s %s (rang %zu), intensité %g, de %zu à %zu s : %zu époques touchées, %zu mesures changées, %zu retirées%s\n", VP_PERT_NOMS[p.genre],
                    rang < VP_N_BASES ? "la base" : "le rover", perturbations[q].nom, rang < VP_N_BASES ? rang : rang - VP_N_BASES, p.intensite, perturbations[q].p.debut,
                    perturbations[q].p.debut + p.duree, bilan.epoques, bilan.mesures, bilan.perdus, rp == GC_NONE ? " : RIEN N'A PU ÊTRE POSÉ" : "");
    }
    /* Détecteur d'interférences et de leurres : un par récepteur, mis en route sur les deux heures d'avant. */
    vp_brouillage *detecteurs[VP_N_BASES + VP_MAX_ROVERS] = {nullptr};
    FILE *fbr = nullptr;
    if (chemin_brouillage) {
        fbr = fopen(chemin_brouillage, "w");
        if (!fbr) {
            fprintf(stderr, "vp_banc : impossible d'écrire %s\n", chemin_brouillage);
            return 2;
        }
        vp_reglages_brouillage rb;
        vp_reglages_brouillage_defaut(&rb);
        for (size_t q = 0; q < VP_N_BASES + reel.n_rovers; q++) {
            /* Le détecteur de rang k dans la scène lit les mesures de la station qui y tient ce rang. */
            const char *nom = q < VP_N_BASES ? reel.bases[q] : reel.rovers[q - VP_N_BASES];
            size_t k = vp_reel_rang(s, nom);
            if (k == SIZE_MAX || detecteurs[k]) {
                fprintf(stderr, "vp_banc : %s n'est pas dans la scène, ou y est deux fois\n", nom ? nom : "(station sans nom)");
                return 2;
            }
            double pos[3];
            ge_geodetic_to_ecef(s->recepteurs[k].marker, pos);
            if (vp_brouillage_creer(&rb, pos, &detecteurs[k]) != GC_OK) {
                fprintf(stderr, "vp_banc : détecteur impossible pour %s\n", nom);
                return 2;
            }
            char err_elan[600] = "";
            size_t lues = brouillage_elan(&reel, nom, detecteurs[k], err_elan, sizeof err_elan);
            if (journal) fprintf(stderr, "  détecteur d'interférences de %s : mis en route sur %zu s avant la scène%s%s\n", nom, lues, err_elan[0] ? " ; " : "", err_elan);
        }
    }
    FILE *fd = diag ? fopen(diag, "w") : nullptr;
    FILE *fs = sonde ? fopen(sonde, "w") : nullptr;
    FILE *fm = chemin_metriques ? fopen(chemin_metriques, "w") : nullptr;
    if (chemin_metriques && !fm) {
        fprintf(stderr, "vp_banc : impossible d'écrire %s\n", chemin_metriques);
        return 2;
    }
    FILE *fh = chemin_hauteur ? fopen(chemin_hauteur, "w") : nullptr;
    FILE *fi = chemin_integrite ? fopen(chemin_integrite, "w") : nullptr;
    FILE *fe = chemin_erreurs ? fopen(chemin_erreurs, "w") : nullptr;
    if (fe) fprintf(fe, "t_s,rover,correction,solution,fixe,err_plan_m,err_haut_m\n");
    vp_table *t2 = chemin_rover2 ? calloc(1, sizeof *t2) : nullptr;
    FILE *fe2 = chemin_erreurs2 ? fopen(chemin_erreurs2, "w") : nullptr;
    if (fe2) fprintf(fe2, "t_s,rover,voie,position,fixe,tenue,err_e,err_n,err_u,ratio,succes,n_sat,n_amb\n");
    FILE *fe1 = chemin_erreurs1 ? fopen(chemin_erreurs1, "w") : nullptr;
    if (fe1) fprintf(fe1, "t_s,rover,voie,position,fixe,tenue,err_e,err_n,err_u,ratio,succes,n_sat,n_amb\n");
    FILE *fdp = chemin_deplacements ? fopen(chemin_deplacements, "w") : nullptr;
    FILE *fca = chemin_cadence ? fopen(chemin_cadence, "w") : nullptr;
    if (fca) fprintf(fca, "epoque,calcul_us,rovers_us,memoire_ko,memoire_max_ko\n");
    FILE *fpr = chemin_par_rover ? fopen(chemin_par_rover, "w") : nullptr;
    if (chemin_par_rover && !fpr) {
        fprintf(stderr, "vp_banc : impossible d'écrire %s\n", chemin_par_rover);
        return 2;
    }
    FILE *ffa = chemin_fausses ? fopen(chemin_fausses, "w") : nullptr;
    if (ffa) fprintf(ffa, "evaluateur,t_s,rover,tranche,voie,err_e,err_n,err_u,ratio,n_sat\n");
    FILE *fsr = chemin_sonde_reelle ? fopen(chemin_sonde_reelle, "w") : nullptr;
    if (fsr) fprintf(fsr, "t_s,rover,voie,sat,bande,elevation_deg,ecart_cycles,ecart_m,entier,saut,reference\n");
    vp_options_jeu oj = {.par_rover = fpr, .glonass_ancre_km = glonass_ancre_km, .rover1_entiers = rover1_entiers, .journal = journal ? stderr : nullptr, .diag = fd, .veille = &rv, .sonde = fs, .erreurs = fe, .table2 = t2, .rover2 = &rv2, .sans_rover1 = sans_rover1, .erreurs2 = fe2, .erreurs1 = fe1, .erreurs_base_seule = erreurs_base_seule, .fausses = ffa, .cadence = fca, .deplacements = fdp, .brouillage = chemin_brouillage ? detecteurs : nullptr, .brouillage_etats = fbr, .adapt = adaptative ? &ra : nullptr, .adapt_reseau = adapt_reseau, .adapt_haut = hauteur_commune ? &ra_haut : nullptr, .adapt_garde_plan_m = adapt_garde[0], .adapt_garde_haut_m = adapt_garde[1], .adapt_sans_effet = adapt_sans_effet, .avancer = fil.flux ? avancer_tranche : nullptr, .avancer_ctx = &fil, .sonde_reelle = fsr, .bord_proche_km = bord_proche, .metriques = fm, .etat = chemin_etat, .temoin = &rtm, .continuite = continuite, .alterner_s = alterner_s, .repli_plan = repli_plan, .niveau_garder = niveau_garder, .plan_ecart_sat_m = plan_ecart, .plan_portee_km = plan_portee, .plan_courbe_m = plan_courbe, .bord_courbure_m = bord_courbure, .bord_retour_s = bord_retour, .bord_gain_max = bord_gain, .bord_median_m = bord_median, .altitude = altitude, .protection = protection ? &rp : nullptr, .integrite = fi, .etat_mode = etat_mode, .etat_malgre_garde = etat_malgre_garde, .etat_iono_max_m = etat_iono_max, .etat_iono_mediane_m = etat_iono_mediane, .hauteur_seuil_m = hauteur_seuil, .hauteur_tropo_tenue = hauteur_tropo_tenue, .hauteur_lissage_s = hauteur_lissage, .hauteur_duree_s = hauteur_duree, .hauteur_diag = fh, .rtcm = rtcm, .sans_id_alterne = sans_id_alterne, .repli_immediat = repli_immediat, .pont_km = pont_km, .krigeage = krigeage, .krigeage_partout = krigeage_partout, .krigeage_expo = krigeage_expo, .plan_median_m = plan_median, .proche_km = proche_km, .proche_toujours_km = proche_toujours, .masque_moyen_deg = masque_moyen, .loin_km = loin_km, .loin_mode = loin_mode, .bord_plan = bord_plan, .temoin_par_base = temoin_par_base, .temoin_portee_km = temoin_portee, .temoin_sans_garde = temoin_sans_garde, .temoin_coupe = temoin_coupe, .courbure = courbure, .courbure_seuil_m = courbure_seuil,
                         .refixer = refixer_el >= 0.0, .refixer_el_deg = refixer_el >= 0.0 ? refixer_el : 0.0,
                         .liens_surveillance = (size_t)liens_surv, .sans_rovers = pas_ref >= 1.0, .pas_reference = (size_t)pas_ref,
                         .veille_au_pas = veille_au_pas, .has_lien_inverse = has_inverse, .lien_inverse = {inverse[0], inverse[1]}};
    rc = vp_jouer_avec(s, t, &oj);
    if (fd) fclose(fd);
    if (fs) fclose(fs);
    if (fe) fclose(fe);
    if (fsr) fclose(fsr);
    if (fe2) fclose(fe2);
    if (fe1) fclose(fe1);
    if (ffa) fclose(ffa);
    if (fpr && fclose(fpr) != 0) rc = rc == GC_OK ? GC_ERR_DOMAIN : rc;
    if (fca) fclose(fca);
    if (fdp) fclose(fdp);
    if (fbr) fclose(fbr);
    for (size_t k = 0; k < VP_N_BASES + VP_MAX_ROVERS; k++) vp_brouillage_liberer(detecteurs[k]);
    vp_reel_flux_fermer(fil.flux);
    bool journal_perdu = false;
    if (fm) {
        journal_perdu = ferror(fm) != 0;
        journal_perdu = fclose(fm) != 0 || journal_perdu;
    }
    if (fh) fclose(fh);
    if (fi) fclose(fi);
    vp_scene_liberer(s);
    free(s);
    int code = 0;
    if (rc != GC_OK) {
        fprintf(stderr, "passage interrompu (code %d)\n", rc);
        code = 1;
    } else {
        if (journal_perdu) {
            fprintf(stderr, "journal des métriques incomplet : %s\n", chemin_metriques);
            code = 1;
        }
        FILE *f = fopen(sortie, "w");
        if (!f || vp_table_ecrire(t, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, f) != GC_OK) {
            fprintf(stderr, "écriture impossible : %s\n", sortie);
            code = 1;
        }
        if (f && fclose(f) != 0) code = 1;
        if (t2) {
            /* Les compteurs du second rover, dans le même format. */
            FILE *f2 = fopen(chemin_rover2, "w");
            if (!f2 || vp_table_ecrire(t2, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, f2) != GC_OK) {
                fprintf(stderr, "écriture impossible : %s\n", chemin_rover2);
                code = 1;
            }
            if (f2 && fclose(f2) != 0) code = 1;
        }
    }
    free(t);
    free(t2);
    return code;
}

/* Rejoue le détecteur adaptatif sur une série écrite par « jouer --deplacements » (mise au point hors ligne) :
 *   vp_banc adapt SERIE.csv [--reseau] [--hauteur] [--reglage-adapt nom=valeur]…
 * Sans option : le déplacement estimé par la veille des liaisons (plan et hauteur) ; --reseau : celui du réseau à
 * troposphère commune (ambiguïtés fixées) ; --hauteur : sa hauteur seule.
 * Écrit une ligne par base signalée ou revenue, puis un bilan (bases, heures-base jugées, signalements). */
static int adapt(int argc, char **argv)
{
    if (argc < 1) return usage();
    vp_reglages_adapt ra;
    vp_reglages_adapt_defaut(&ra);
    bool hauteur = false, du_reseau = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--hauteur") == 0) hauteur = true;
        else if (strcmp(argv[i], "--reseau") == 0) du_reseau = true;
        else if (strcmp(argv[i], "--reglage-adapt") == 0 && i + 1 < argc && regler_adapt(&ra, argv[i + 1])) i++;
        else return usage();
    }
    if (hauteur) ra.plan = false;
    FILE *f = fopen(argv[0], "r");
    if (!f) {
        fprintf(stderr, "lecture impossible : %s\n", argv[0]);
        return 1;
    }
    vp_adapt *a = nullptr;
    if (vp_adapt_creer(&ra, VP_N_BASES, &a) != GC_OK) {
        fclose(f);
        fprintf(stderr, "réglages de la veille adaptative hors domaine\n");
        return 2;
    }
    char l[256];
    double enu[VP_N_BASES][3] = {{0.0}}, t_courant = 0.0, jugees_s = 0.0;
    bool lue[VP_N_BASES] = {false}, has_t = false, has_echantillon = false;
    double t_echantillon = 0.0;
    unsigned long signalements = 0, retours = 0;
    int code = 0;
    for (;;) {
        bool fin = !fgets(l, sizeof l, f);
        double t = 0.0, e = 0.0, n = 0.0, u = 0.0, re = 0.0, rn = 0.0, ru = 0.0, rs = 0.0;
        unsigned long base = 0;
        int est_lue = 0, ecartee = 0, r_lue = 0;
        bool ligne = !fin && sscanf(l, "%lf,%lu,%d,%lf,%lf,%lf,%d,%d,%lf,%lf,%lf,%lf", &t, &base, &est_lue, &e, &n, &u, &ecartee, &r_lue, &re, &rn, &ru, &rs) == 12 && base < VP_N_BASES;
        if (has_t && (fin || (ligne && t != t_courant))) {
            /* Toutes les bases de l'instant sont lues : une époque du détecteur. */
            /* Le détecteur ne prend un échantillon que tous les `pas_s` : le temps jugé se compte à ces instants. */
            bool nouvel_echantillon = !has_echantillon || t_courant - t_echantillon >= ra.pas_s || t_courant < t_echantillon;
            if (nouvel_echantillon) {
                has_echantillon = true;
                t_echantillon = t_courant;
            }
            if (vp_adapt_epoque(a, t_courant, (const double (*)[3])enu, lue, nullptr) != GC_OK) {
                code = 1;
                break;
            }
            for (size_t q = 0; q < VP_N_BASES; q++) {
                vp_adapt_base st;
                if (!vp_adapt_etat(a, q, &st)) continue;
                if (nouvel_echantillon && st.lue && st.etablie && !st.signalee) jugees_s += ra.pas_s;
                if (vp_adapt_vient_de_signaler(a, q)) {
                    signalements++;
                    printf("signalee,%.0f,%zu,%s,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f\n", t_courant, q, st.cause == VP_ADAPT_PLAN ? "plan" : "hauteur", st.ecart_m[0], st.ecart_m[1],
                           st.ecart_m[2], st.sigma_m[0], st.sigma_m[1], st.sigma_m[2]);
                }
                if (vp_adapt_vient_de_revenir(a, q)) {
                    retours++;
                    printf("revenue,%.0f,%zu\n", t_courant, q);
                }
                lue[q] = false;
            }
        }
        if (fin) break;
        if (!ligne) continue;
        has_t = true;
        t_courant = t;
        bool reseau = hauteur || du_reseau;
        lue[base] = reseau ? r_lue != 0 : est_lue != 0;
        enu[base][0] = hauteur ? 0.0 : (reseau ? re : e);
        enu[base][1] = hauteur ? 0.0 : (reseau ? rn : n);
        enu[base][2] = reseau ? ru : u;
    }
    printf("bilan,%d,%.2f,%lu,%lu\n", VP_N_BASES, jugees_s / 3600.0, signalements, retours);
    vp_adapt_liberer(a);
    fclose(f);
    return code;
}

static int bilan(int argc, char **argv)
{
    vp_table *t = calloc(1, sizeof *t);
    if (!t) return 1;
    bool par_scenario = false;
    int lus = 0, code = 0;
    for (int i = 0; i < argc && code == 0; i++) {
        if (strcmp(argv[i], "--par-scenario") == 0) {
            par_scenario = true;
            continue;
        }
        FILE *f = fopen(argv[i], "r");
        if (!f || vp_table_lire(t, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, f) != GC_OK) {
            fprintf(stderr, "fichier illisible : %s\n", argv[i]);
            code = 1;
        }
        if (f) fclose(f);
        lus++;
    }
    if (code == 0 && lus == 0) code = usage();
    if (code == 0) {
        printf("### Par tranche de distance, scénarios lus additionnés\n\n");
        if (vp_table_markdown(t, SIZE_MAX, VP_VOIES, VP_N_VOIES, stdout) != GC_OK) code = 1;
        printf("\n### Par scénario, toutes distances\n\n");
        if (vp_table_markdown_scenarios(t, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, stdout) != GC_OK) code = 1;
        for (size_t s = 0; par_scenario && code == 0 && s < VP_N_SCENARIOS; s++) {
            printf("\n### Scénario « %s »\n\n", VP_SCENARIOS[s]);
            if (vp_table_markdown(t, s, VP_VOIES, VP_N_VOIES, stdout) != GC_OK) code = 1;
        }
    }
    free(t);
    return code;
}

/* Indice d'agitation de l'ionosphère d'un fichier d'observations par ligne : sert à choisir les jours. */
static int iono(int argc, char **argv)
{
    printf("fichier,epoques,pas_s,fenetres,roti_median,roti_p95,roti_max,rot_moyen\n");
    int code = 0;
    for (int i = 0; i < argc; i++) {
        uint8_t *b = nullptr;
        size_t n = 0;
        ge_rinex_obs o;
        char err[160];
        int rc = vp_reel_lire_fichier(argv[i], &b, &n);
        if (rc == GC_OK) rc = vp_reel_lire_obs(b, n, &o, err, sizeof err);
        else snprintf(err, sizeof err, "fichier illisible");
        free(b);
        if (rc != GC_OK) {
            fprintf(stderr, "%s : %s\n", argv[i], err);
            code = 1;
            continue;
        }
        vp_reel_iono x;
        rc = vp_reel_indice_iono(&o, &x);
        const char *nom = strrchr(argv[i], '/');
        nom = nom ? nom + 1 : argv[i];
        if (rc == GC_OK)
            printf("%s,%zu,%.0f,%zu,%.4f,%.4f,%.4f,%.4f\n", nom, x.epoques, x.pas_s, x.fenetres, x.roti_median, x.roti_p95, x.roti_max, x.rot_moyen);
        else
            printf("%s,%zu,,,,,,\n", nom, o.n_epochs);
        ge_rinex_obs_free(&o);
    }
    return code;
}

/* Compare deux fichiers d'observations de la même station (par exemple le même quart d'heure en RINEX 2
 * et en RINEX 3) : écarts de code et de phase par système et par bande, sur les époques communes. */
static int comparer(int argc, char **argv)
{
    if (argc != 2) return usage();
    ge_rinex_obs o[2];
    for (int i = 0; i < 2; i++) {
        uint8_t *b = nullptr;
        size_t n = 0;
        char err[160] = "fichier illisible";
        int rc = vp_reel_lire_fichier(argv[i], &b, &n);
        if (rc == GC_OK) rc = vp_reel_lire_obs(b, n, &o[i], err, sizeof err);
        free(b);
        if (rc != GC_OK) {
            fprintf(stderr, "%s : %s\n", argv[i], err);
            if (i == 1) ge_rinex_obs_free(&o[0]);
            return 1;
        }
    }
    struct {
        size_t n;
        double code_max, phase_min, phase_max;
    } st[GC_N_CONSTELLATIONS][10];
    memset(st, 0, sizeof st);
    size_t communes = 0, j = 0;
    for (size_t i = 0; i < o[0].n_epochs; i++) {
        const ge_epoch_obs *a = &o[0].epochs[i];
        while (j < o[1].n_epochs && ge_epoch_diff(o[1].epochs[j].t, a->t) < -1e-4) j++;
        if (j >= o[1].n_epochs) break;
        const ge_epoch_obs *c = &o[1].epochs[j];
        if (fabs(ge_epoch_diff(c->t, a->t)) > 1e-4) continue;
        communes++;
        for (size_t q = 0; q < a->n_sats; q++) {
            const ge_sat_obs *sb = ge_epoch_obs_sat(c, a->sats[q].sat);
            if (!sb || (int)a->sats[q].sat.sys < 0 || (int)a->sats[q].sat.sys >= GC_N_CONSTELLATIONS) continue;
            for (size_t z = 0; z < a->sats[q].n_signals; z++) {
                const ge_obs_signal *x = &a->sats[q].signals[z], *y = ge_sat_obs_signal(sb, x->sig);
                if (!y || x->sig.band > 9) continue;
                typeof(st[0][0]) *w = &st[a->sats[q].sat.sys][x->sig.band];
                if (x->has_code && y->has_code && fabs(x->code - y->code) > w->code_max) w->code_max = fabs(x->code - y->code);
                if (x->has_phase && y->has_phase) {
                    double d = x->phase - y->phase;
                    if (w->n == 0 || d < w->phase_min) w->phase_min = d;
                    if (w->n == 0 || d > w->phase_max) w->phase_max = d;
                    w->n++;
                }
            }
        }
    }
    printf("époques : %zu et %zu, communes %zu\n", o[0].n_epochs, o[1].n_epochs, communes);
    for (int sys = 0; sys < GC_N_CONSTELLATIONS; sys++)
        for (int b = 0; b < 10; b++)
            if (st[sys][b].n)
                printf("%c bande %d : %zu phases communes, écart de phase de %+.4f à %+.4f cycle, écart de code au plus %.4f m\n",
                       gc_sys_letter((gc_constellation)sys), b, st[sys][b].n, st[sys][b].phase_min, st[sys][b].phase_max, st[sys][b].code_max);
    ge_rinex_obs_free(&o[0]);
    ge_rinex_obs_free(&o[1]);
    return 0;
}

/* ---- Détection d'interférences : planchers de bruit ------------------------------------------- */

static int comparer_valeurs(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* Valeur que la série ne dépasse que dans la part (1 − q) des cas ; la série doit être triée. */
static double quantile(const double *v, size_t n, double q)
{
    if (n == 0) return NAN;
    double r = q * (double)(n - 1);
    size_t i = (size_t)r;
    return i + 1 < n ? v[i] + (r - (double)i) * (v[i + 1] - v[i]) : v[n - 1];
}

#define BR_N_IND 9
static const char *const BR_IND[BR_N_IND] = {"chute commune du rapport signal/bruit (dB)", "part des satellites perdus", "part des satellites en saut",
                                             "bruit du code (m)", "bruit de la phase (m)", "écart commun code − phase (m)", "saut d'horloge (m)",
                                             "résidu de code (m)", "écart de phase d'un satellite (m)"};

/* Plancher de bruit du détecteur sur les mesures réelles d'une station, sans scénario, heure par heure (le détecteur
 * garde son état d'une heure à l'autre) :
 *   vp_banc brouillage planchers DOSSIER AAAA-MM-JJ HEURE N_HEURES STATION…
 * Sortie CSV : pour chaque station et chaque indicateur, le nombre de valeurs, la médiane, les quantiles à 99 % et
 * 99,9 % et le maximum ; le seuil en service de cet indicateur sur la journée (nombre d'époques, médiane, minimum :
 * lignes « seuil ») ; puis les épisodes où le détecteur, avec ses seuils par défaut, a quitté l'état sain :
 *   episode;station;recepteur;cause;debut_s;duree_s;depassements;valeur;seuil;trou
 * `trou` vaut 1 si, à la première époque de l'épisode, le fichier ne contient aucune mesure de la station (époque
 * manquante : le détecteur ne peut pas la distinguer d'une perte de tous les satellites). */
/* Niveau 1 du protocole : un scénario posé sur les mesures réelles d'une station, lu par le détecteur seul.
 *   vp_banc brouillage instance DOSSIER AAAA-MM-JJ HH:MM STATION GENRE INTENSITE DUREE_S GRAINE [AZIMUT_DEG]
 * L'événement commence à HH:MM (temps GPS). Le détecteur lit, sans scénario, les deux heures d'avant (moins si la
 * journée commence plus tard : jamais la veille), l'événement, et les dix minutes d'après : ses seuils appris sont
 * alors établis, comme en service. Une ligne CSV :
 *   station;genre;intensite;duree_s;graine;pose;alarme_avant;detecte;delai_s;cause;etat;retour_s;epoques_touchees;tenue_s
 * `detecte` : le détecteur quitte l'état sain entre le début de l'événement et sa fin plus 30 s. `alarme_avant` : il
 * n'était pas sain à l'époque qui précède l'événement (l'instance ne dit alors rien du scénario). `retour_s` : délai
 * entre la fin de l'événement et le retour à l'état sain (−1 : pas revenu dans les dix minutes). `tenue_s` : époques
 * de l'événement passées hors de l'état sain. */
#define BR_AVANT_S 7200
#define BR_APRES_S 600
static int brouillage_instance(int argc, char **argv)
{
    int annee, mois, jour, heure, minute;
    double intensite, duree, azimut = 0.0;
    unsigned long long graine;
    if (argc < 8 || argc > 9 || sscanf(argv[1], "%d-%d-%d", &annee, &mois, &jour) != 3 || sscanf(argv[2], "%d:%d", &heure, &minute) != 2 || strlen(argv[3]) != 4 ||
        !lire_double(argv[5], &intensite) || !lire_double(argv[6], &duree) || sscanf(argv[7], "%llu", &graine) != 1 || !(duree >= 1.0) || duree > 3600.0 ||
        (argc == 9 && !lire_double(argv[8], &azimut)))
        return usage();
    int genre = -1;
    for (int g = 0; g < VP_PERT_N; g++)
        if (strcmp(argv[4], VP_PERT_NOMS[g]) == 0) genre = g;
    if (genre < 0) return usage();
    ge_epoch t_evt = ge_epoch_from_gps_civil(annee, (uint32_t)mois, (uint32_t)jour, (uint32_t)heure, (uint32_t)minute, 0.0);
    if (heure < 0 || heure > 23 || minute < 0 || minute > 59 || heure * 60 + minute < 1) return usage();
    size_t avant_s = (size_t)heure * 3600 + (size_t)minute * 60;
    if (avant_s > BR_AVANT_S) avant_s = BR_AVANT_S;
    ge_civil c = ge_epoch_to_gps_civil(ge_epoch_add_secs(t_evt, -(double)avant_s + 0.5));
    size_t n_evt = (size_t)duree, total = avant_s + n_evt + BR_APRES_S;
    vp_reel_demande d = {.dossier = argv[0], .annee = (int)c.y, .mois = (int)c.m, .jour = (int)c.d, .heure = (int)c.h, .minute = (int)c.min, .duree_s = (double)total, .n_rovers = 1};
    d.rovers[0] = argv[3];
    vp_reel_station_seule st;
    char err[600];
    int rc = vp_reel_station(&d, nullptr, &st, err, sizeof err);
    if (rc != GC_OK) {
        fprintf(stderr, "%s : lecture impossible (code %d) %s\n", argv[3], rc, err);
        return 1;
    }
    vp_perturbation p = {.genre = (vp_pert_genre)genre, .debut = avant_s, .duree = n_evt, .intensite = intensite, .azimut_rad = azimut * 3.14159265358979323846 / 180.0, .graine = graine};
    vp_pert_bilan bilan;
    int rp = vp_perturber(&p, st.obs, st.verite, st.n, 1.0, &bilan);
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    vp_brouillage *b = nullptr;
    int code = (rp == GC_OK || rp == GC_NONE) && vp_brouillage_creer(&r, st.pos, &b) == GC_OK ? 0 : 1;
    ge_epoch t0 = ge_epoch_add_secs(t_evt, -(double)avant_s);
    size_t fin = genre == VP_PERT_L2 ? avant_s + 1 : avant_s + n_evt;
    bool avant = false, detecte = false, revenu = false;
    double delai = -1.0, retour = -1.0;
    size_t tenue = 0;
    vp_br_cause cause = VP_BR_AUCUNE;
    vp_br_etat etat = VP_BR_SAIN;
    for (size_t k = 0; k < st.n && code == 0; k++) {
        vp_br_sortie s;
        if (vp_brouillage_epoque(b, ge_epoch_add_secs(t0, (double)k), &st.obs[k], &st.nav, &s) != GC_OK) {
            code = 1;
            break;
        }
        if (k == avant_s - 1) avant = s.etat != VP_BR_SAIN;
        if (k >= avant_s && k < fin + 30 && s.etat != VP_BR_SAIN && !detecte) {
            detecte = true;
            delai = (double)(k - avant_s);
            cause = s.cause;
        }
        if (k >= avant_s && s.etat > etat) etat = s.etat;
        if (k >= avant_s && k < fin && s.etat != VP_BR_SAIN) tenue++;
        if (detecte && k >= fin && s.etat == VP_BR_SAIN && !revenu) {
            revenu = true;
            retour = (double)(k - fin);
        }
    }
    if (code == 0)
        printf("%s;%s;%g;%zu;%llu;%d;%d;%d;%.0f;%s;%d;%.0f;%zu;%zu\n", argv[3], VP_PERT_NOMS[genre], intensite, n_evt, graine, rp == GC_OK ? 1 : 0, avant ? 1 : 0, detecte ? 1 : 0, delai,
               VP_BR_CAUSES[cause], (int)etat, retour, bilan.epoques, tenue);
    vp_brouillage_liberer(b);
    vp_reel_station_liberer(&st);
    return code;
}

static int brouillage(int argc, char **argv)
{
    if (argc >= 1 && strcmp(argv[0], "instance") == 0) return brouillage_instance(argc - 1, argv + 1);
    int annee, mois, jour, heure, n_heures;
    if (argc < 6 || strcmp(argv[0], "planchers") != 0 || sscanf(argv[2], "%d-%d-%d", &annee, &mois, &jour) != 3 || sscanf(argv[3], "%d", &heure) != 1 ||
        sscanf(argv[4], "%d", &n_heures) != 1 || heure < 0 || heure > 23 || n_heures < 1 || n_heures > 48)
        return usage();
    for (int a = 5; a < argc; a++)
        if (strlen(argv[a]) != 4) return usage();
    ge_epoch t0 = ge_epoch_from_gps_civil(annee, (uint32_t)mois, (uint32_t)jour, (uint32_t)heure, 0, 0.0);
    size_t cap = (size_t)n_heures * 3600;
    /* x[] et seuil[] ne suivent pas le même ordre : 0 S, 2 sauts, 3 code, 4 phase, 5 commun, 6 horloge, 7 résidu de code, 8 phase d'un satellite. */
    static const int appris_de[BR_N_IND] = {VP_BR_A_SNR, -1, VP_BR_A_SAUTS, VP_BR_A_BRUIT_CODE, VP_BR_A_BRUIT_PHASE, VP_BR_A_COMMUN, VP_BR_A_HORLOGE, VP_BR_A_RES_CODE, VP_BR_A_RES_PHASE};
    double *v[BR_N_IND], *w[BR_N_IND]; /* valeurs de l'indicateur ; seuil en service aux mêmes époques */
    for (int i = 0; i < BR_N_IND; i++) {
        v[i] = malloc(cap * sizeof(double));
        w[i] = malloc(cap * sizeof(double));
    }
    int code = 0;
    for (int i = 0; i < BR_N_IND; i++)
        if (!v[i] || !w[i]) code = 1;
    printf("genre;station;recepteur;indicateur;n;mediane;p99;p999;max\n");
    for (int a = 5; a < argc && code == 0; a++) {
        vp_reglages_brouillage r;
        vp_reglages_brouillage_defaut(&r);
        vp_brouillage *b = nullptr;
        size_t n[BR_N_IND] = {0}, nw[BR_N_IND] = {0}, heures_lues = 0, epoques = 0;
        char recepteur[24] = "";
        void *suite = nullptr; /* temps de verrouillage, d'une heure à la suivante */
        /* Épisodes d'alarme. */
        bool en_alarme = false, trou = false;
        vp_br_cause cause = VP_BR_AUCUNE;
        uint32_t depassements = 0;
        double valeur = 0.0, seuil = 0.0; /* de l'indicateur appris en cause, au début de l'épisode */
        double debut_s = 0.0, secondes[VP_BR_N_CAUSES] = {0.0};
        size_t episodes[VP_BR_N_CAUSES] = {0};
        for (int h = 0; h < n_heures && code == 0; h++) {
            ge_civil c = ge_epoch_to_gps_civil(ge_epoch_add_secs(t0, 3600.0 * h + 0.5));
            vp_reel_demande d = {.dossier = argv[1], .annee = (int)c.y, .mois = (int)c.m, .jour = (int)c.d, .heure = (int)c.h, .minute = 0, .duree_s = 3600.0, .n_rovers = 1};
            d.rovers[0] = argv[a];
            vp_reel_station_seule st;
            char err[600];
            int rc = vp_reel_station(&d, &suite, &st, err, sizeof err);
            if (rc == GC_NONE) {
                fprintf(stderr, "%s, heure %d : %s\n", argv[a], h, err[0] ? err : "rien à lire");
                free(suite); /* une heure manque : les temps de verrouillage repartent */
                suite = nullptr;
                continue;
            }
            if (rc != GC_OK) {
                fprintf(stderr, "%s, heure %d : lecture impossible (code %d) %s\n", argv[a], h, rc, err);
                code = 1;
                break;
            }
            if (!b && vp_brouillage_creer(&r, st.pos, &b) != GC_OK) code = 1;
            if (!recepteur[0]) snprintf(recepteur, sizeof recepteur, "%s", st.recepteur);
            heures_lues++;
            for (size_t k = 0; k < st.n && code == 0; k++) {
                vp_br_sortie s;
                ge_epoch t = ge_epoch_add_secs(t0, 3600.0 * h + (double)k);
                if (vp_brouillage_epoque(b, t, &st.obs[k], &st.nav, &s) != GC_OK) {
                    code = 1;
                    break;
                }
                if (st.obs[k].n_sats) epoques++;
                const double x[BR_N_IND] = {-s.s_chute_db, s.n_perdus_part, s.n_sauts_part, s.c_bruit_code_m, s.c_bruit_phase_m, fabs(s.c_commun_m),
                                            fabs(s.h_saut_m), s.r_code_m, s.r_phase_m};
                for (int i = 0; i < BR_N_IND; i++) {
                    if (isfinite(x[i]) && n[i] < cap) v[i][n[i]++] = x[i];
                    double seuil_i = appris_de[i] >= 0 ? s.seuil[appris_de[i]] : r.pertes_part;
                    if (isfinite(seuil_i) && nw[i] < cap) w[i][nw[i]++] = seuil_i;
                }
                double ts = 3600.0 * h + (double)k;
                if (s.etat != VP_BR_SAIN && !en_alarme) {
                    en_alarme = true;
                    cause = s.cause;
                    depassements = s.depassements;
                    debut_s = ts;
                    trou = st.obs[k].n_sats == 0;
                    valeur = seuil = 0.0;
                    for (int i = 0; i < BR_N_IND; i++) {
                        if (appris_de[i] >= 0 && isfinite(x[i]) && x[i] >= s.seuil[appris_de[i]] && (seuil == 0.0 || x[i] / s.seuil[appris_de[i]] > valeur / seuil)) {
                            valeur = x[i];
                            seuil = s.seuil[appris_de[i]];
                        }
                    }
                } else if (s.etat == VP_BR_SAIN && en_alarme) {
                    en_alarme = false;
                    episodes[cause]++;
                    secondes[cause] += ts - debut_s;
                    printf("episode;%s;%s;%s;%.0f;%.0f;%#x;%.3f;%.3f;%d\n", argv[a], recepteur, VP_BR_CAUSES[cause], debut_s, ts - debut_s, depassements, valeur, seuil, trou ? 1 : 0);
                }
            }
            vp_reel_station_liberer(&st);
        }
        if (en_alarme) {
            episodes[cause]++;
            secondes[cause] += 3600.0 * n_heures - debut_s;
            printf("episode;%s;%s;%s;%.0f;%.0f;%#x;%.3f;%.3f;%d\n", argv[a], recepteur, VP_BR_CAUSES[cause], debut_s, 3600.0 * n_heures - debut_s, depassements, valeur, seuil, trou ? 1 : 0);
        }
        for (int i = 0; i < BR_N_IND && code == 0; i++) {
            qsort(v[i], n[i], sizeof(double), comparer_valeurs);
            printf("plancher;%s;%s;%s;%zu;%.4f;%.4f;%.4f;%.4f\n", argv[a], recepteur, BR_IND[i], n[i], quantile(v[i], n[i], 0.5), quantile(v[i], n[i], 0.99),
                   quantile(v[i], n[i], 0.999), n[i] ? v[i][n[i] - 1] : NAN);
            qsort(w[i], nw[i], sizeof(double), comparer_valeurs);
            printf("seuil;%s;%s;%s;%zu;%.4f;%.4f;;\n", argv[a], recepteur, BR_IND[i], nw[i], quantile(w[i], nw[i], 0.5), nw[i] ? w[i][0] : NAN);
        }
        for (int c = 1; c < VP_BR_N_CAUSES && code == 0; c++)
            printf("alarmes;%s;%s;%s;%zu;%.0f;;;\n", argv[a], recepteur, VP_BR_CAUSES[c], episodes[c], secondes[c]);
        printf("lu;%s;%s;heures et époques;%zu;%zu;;;\n", argv[a], recepteur, heures_lues, epoques);
        fflush(stdout);
        free(suite);
        vp_brouillage_liberer(b);
    }
    for (int i = 0; i < BR_N_IND; i++) {
        free(v[i]);
        free(w[i]);
    }
    return code;
}

/* Contrôle des phases entre deux stations proches : vp_banc phases DOSSIER AAAA-MM-JJ HH:MM DUREE_S STA1 STA2. */
static int phases(int argc, char **argv)
{
    vp_reel_demande d = {0};
    double duree;
    if (argc != 6 || sscanf(argv[1], "%d-%d-%d", &d.annee, &d.mois, &d.jour) != 3 || sscanf(argv[2], "%d:%d", &d.heure, &d.minute) != 2 ||
        !lire_double(argv[3], &duree) || strlen(argv[4]) != 4 || strlen(argv[5]) != 4)
        return usage();
    d.dossier = argv[0];
    d.duree_s = duree;
    d.rovers[0] = argv[4];
    d.rovers[1] = argv[5];
    d.n_rovers = 2;
    char err[600];
    int rc = vp_reel_phases(&d, stdout, err, sizeof err);
    if (rc != GC_OK) fprintf(stderr, "contrôle impossible (code %d)%s%s\n", rc, err[0] ? " : " : "", err);
    return rc == GC_OK ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) return usage();
    if (strcmp(argv[1], "jouer") == 0) return jouer(argc - 2, argv + 2);
    if (strcmp(argv[1], "bilan") == 0) return bilan(argc - 2, argv + 2);
    if (strcmp(argv[1], "adapt") == 0) return adapt(argc - 2, argv + 2);
    if (strcmp(argv[1], "reseau") == 0) return reseau(argc - 2, argv + 2);
    if (strcmp(argv[1], "iono") == 0) return iono(argc - 2, argv + 2);
    if (strcmp(argv[1], "comparer") == 0) return comparer(argc - 2, argv + 2);
    if (strcmp(argv[1], "phases") == 0) return phases(argc - 2, argv + 2);
    if (strcmp(argv[1], "brouillage") == 0) return brouillage(argc - 2, argv + 2);
    if (strcmp(argv[1], "scenarios") == 0) {
        for (size_t k = 0; k < VP_N_SCENARIOS; k++) printf("%s\n", VP_SCENARIOS[k]);
        return 0;
    }
    return usage();
}
