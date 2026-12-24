/* VBS+ : journal des métriques et fichier d'état du contrat 22 (voir vp_telemetrie.h). */
#define _POSIX_C_SOURCE 200809L
#include "vbs_plus/vp_telemetrie.h"

#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_time.h"

/* Une liaison est « fixée » à quatre satellites en voie étroite (le seuil du cœur, contrat 22). */
#define LIAISON_FIXEE_SATS 4

typedef enum { BASE_EN_SERVICE = 0, BASE_MISE_DE_COTE, BASE_MUETTE } etat_base;

typedef struct {
    char *nom;
    double lat, lon;
    etat_base etat;
    vp_cause cause;
    bool has_depuis;
    ge_epoch depuis;
    uint64_t sauts, quarantaines, ecartements, repares;
    size_t en_cours; /* rejets pas encore libérés : la liste, bornée, peut en avoir perdu */
} base_t;

typedef struct {
    size_t base;
    gc_sat sat;
    uint8_t bande;
    vp_cause cause;
    ge_epoch depuis, fin;
    bool en_cours;
} rejet_t;

typedef struct {
    bool used, vu;
    char session[24];
    bool has_depuis;
    ge_epoch depuis;
    vp_tele_service s;
    bool has_fix, fixe;
    bool has_derniere_ancre; /* dernière ancre connue, même après un moment sans correction */
    size_t derniere_ancre;
    uint64_t epoques, servies, fixees, annoncees, transitions_regime, transitions_base, ruptures;
    uint64_t regimes[VP_N_REGIMES];
    uint64_t emises, trous, manquantes, hors_grille, retours, octets, sauts, references;
    double plus_long_trou_s;
    bool has_fenetre;
    ge_epoch fenetre;
    uint64_t f_epoques, f_servies, f_fixees, f_annoncees, f_octets;
} rover_t;

typedef struct {
    size_t a, b;
    double km;
    bool fixee;
    size_t n_fixes;
    bool has_depuis;
    ge_epoch depuis;
} liaison_t;

typedef struct {
    size_t bases[3];
    bool ferme, has_ecart;
    double ecart;
} triangle_t;

struct vp_telemetrie {
    FILE *journal;
    double cadence_s, demarre_unix;
    bool has_epoque;
    ge_epoch epoque;
    base_t *bases;
    size_t n_bases;
    rover_t *rovers;
    size_t n_rovers;
    liaison_t *liaisons;
    size_t n_liaisons;
    triangle_t *triangles;
    size_t n_triangles;
    rejet_t rejets[VP_TELE_REJETS];
    size_t n_rejets;
    uint64_t echecs_journal;
    uint64_t rejets_total, sauts_marques, sauts_repares, bases_ecartees;
    uint64_t ev_perdus; /* événements que la veille n'a pas pu garder : au premier, le compte des rejets en cours n'est plus connu */
    bool has_fermeture;
    uint64_t f_mesures, f_desaccords;
    double f_rms, f_max;
    bool has_temoin, temoin_retiree, temoin_has_ecart, temoin_has_depuis;
    double temoin_ecart_m;
    ge_epoch temoin_depuis;
    uint64_t temoin_verdicts, temoin_fixes, temoin_retraits;
};

static const char *const REGIMES[VP_N_REGIMES] = {"rien", "triangle", "plan", "bord", "proximite", "base_seule", "code_seul", "etat"};
static const char *const MOTIFS[VP_N_MOTIFS] = {"OK", "BASE", "TEMOIN", "PEU", "HORS", "COURBURE", "LOIN"};
/* `regle` du contrat 22 : liste fermée (OK, BASE, TEMOIN, PEU, HORS, PENTE, OUVERT). */
static const char *const REGLES[VP_N_MOTIFS] = {"OK", "BASE", "TEMOIN", "PEU", "HORS", "PENTE", "HORS"};

const char *vp_regime_nom(vp_regime r) { return (int)r >= 0 && r < VP_N_REGIMES ? REGIMES[r] : "rien"; }
const char *vp_motif_nom(vp_motif m) { return (int)m >= 0 && m < VP_N_MOTIFS ? MOTIFS[m] : "PEU"; }
const char *vp_motif_regle(vp_motif m) { return (int)m >= 0 && m < VP_N_MOTIFS ? REGLES[m] : "PEU"; }

/* ---- Texte ----------------------------------------------------------------------------------- */

typedef struct {
    char *p;
    size_t n, cap;
    bool echec;
} texte;

static bool reserver(texte *x, size_t de_plus)
{
    if (x->echec) return false;
    if (x->n + de_plus + 1 <= x->cap) return true;
    size_t cap = x->cap ? x->cap : 1024;
    while (cap < x->n + de_plus + 1) cap *= 2;
    char *p = realloc(x->p, cap);
    if (!p) {
        x->echec = true;
        return false;
    }
    x->p = p;
    x->cap = cap;
    return true;
}

[[gnu::format(printf, 2, 3)]] static void ajouter(texte *x, const char *fmt, ...)
{
    char court[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(court, sizeof court, fmt, ap);
    va_end(ap);
    if (n < 0) {
        x->echec = true;
        return;
    }
    if (!reserver(x, (size_t)n)) return;
    if ((size_t)n < sizeof court) {
        memcpy(x->p + x->n, court, (size_t)n + 1);
    } else {
        va_start(ap, fmt);
        vsnprintf(x->p + x->n, (size_t)n + 1, fmt, ap);
        va_end(ap);
    }
    x->n += (size_t)n;
}

/* Chaîne JSON, guillemets compris. */
static void chaine(texte *x, const char *s)
{
    if (!s) {
        ajouter(x, "null");
        return;
    }
    ajouter(x, "\"");
    for (const unsigned char *c = (const unsigned char *)s; *c; c++) {
        if (*c == '"' || *c == '\\')
            ajouter(x, "\\%c", *c);
        else if (*c < 0x20)
            ajouter(x, "\\u%04x", *c);
        else
            ajouter(x, "%c", *c);
    }
    ajouter(x, "\"");
}

static void nombre(texte *x, bool has, double v, int decimales)
{
    if (!has || !isfinite(v))
        ajouter(x, "null");
    else
        ajouter(x, "%.*f", decimales, v);
}

static void instant_unix(texte *x, double unix_s)
{
    if (!isfinite(unix_s)) {
        ajouter(x, "null");
        return;
    }
    double j = floor(unix_s / 86400.0);
    int64_t reste = (int64_t)floor(unix_s - j * 86400.0);
    int64_t an;
    uint32_t mois, jour;
    ge_civil_from_days((int64_t)j, &an, &mois, &jour);
    ajouter(x, "\"%04lld-%02u-%02uT%02lld:%02lld:%02lldZ\"", (long long)an, mois, jour, (long long)(reste / 3600),
            (long long)(reste / 60 % 60), (long long)(reste % 60));
}

/* Temps des données (GPS) en UTC. */
static void instant(texte *x, bool has, ge_epoch e)
{
    if (!has) {
        ajouter(x, "null");
        return;
    }
    instant_unix(x, (double)(e.sec + GE_GPS_EPOCH_UNIX - ge_table_leap_seconds(e.sec)));
}

static void satellite(texte *x, gc_sat sat)
{
    char nom[8];
    gc_sat_format(sat, nom, sizeof nom);
    chaine(x, nom);
}

/* ---- Journal --------------------------------------------------------------------------------- */

static void ligne_debut(const vp_telemetrie *t, texte *x, const char *ev)
{
    ajouter(x, "{\"t\":");
    instant(x, t->has_epoque, t->epoque);
    ajouter(x, ",\"ev\":\"%s\"", ev);
}

static void ligne_fin(vp_telemetrie *t, texte *x)
{
    ajouter(x, "}\n");
    if (t->journal && (x->echec || fputs(x->p, t->journal) == EOF)) t->echecs_journal++;
    free(x->p);
    *x = (texte){0};
}

/* Nombre de rejets en cours, ou null si des événements de la veille ont été perdus. */
static void compte_en_cours(const vp_telemetrie *t, texte *x, size_t n)
{
    if (t->ev_perdus > 0)
        ajouter(x, "null");
    else
        ajouter(x, "%zu", n);
}

static const char *nom_base(const vp_telemetrie *t, size_t b) { return b < t->n_bases ? t->bases[b].nom : nullptr; }

uint64_t vp_telemetrie_echecs_journal(const vp_telemetrie *t) { return t ? t->echecs_journal : 0; }

/* ---- Vie ------------------------------------------------------------------------------------- */

int vp_telemetrie_creer(const vp_tele_base *bases, size_t n_bases, double cadence_s, FILE *journal, vp_telemetrie **out)
{
    if (!out || (!bases && n_bases)) return GC_ERR_NULL;
    *out = nullptr;
    vp_telemetrie *t = calloc(1, sizeof *t);
    if (!t) return GC_ERR_NOMEM;
    t->journal = journal;
    t->cadence_s = cadence_s;
    t->demarre_unix = (double)time(nullptr);
    t->bases = calloc(n_bases ? n_bases : 1, sizeof *t->bases);
    if (!t->bases) {
        vp_telemetrie_liberer(t);
        return GC_ERR_NOMEM;
    }
    t->n_bases = n_bases;
    for (size_t i = 0; i < n_bases; i++) {
        const char *nom = bases[i].nom ? bases[i].nom : "";
        t->bases[i].nom = malloc(strlen(nom) + 1);
        if (!t->bases[i].nom) {
            vp_telemetrie_liberer(t);
            return GC_ERR_NOMEM;
        }
        strcpy(t->bases[i].nom, nom);
        t->bases[i].lat = bases[i].lat_deg;
        t->bases[i].lon = bases[i].lon_deg;
    }
    *out = t;
    return GC_OK;
}

void vp_telemetrie_liberer(vp_telemetrie *t)
{
    if (!t) return;
    for (size_t i = 0; i < t->n_bases; i++) free(t->bases[i].nom);
    free(t->bases);
    free(t->rovers);
    free(t->liaisons);
    free(t->triangles);
    free(t);
}

int vp_telemetrie_rover(vp_telemetrie *t, const char *session, size_t *index)
{
    if (!t || !session || !index) return GC_ERR_NULL;
    size_t k = t->n_rovers;
    for (size_t i = 0; i < t->n_rovers; i++)
        if (!t->rovers[i].used) {
            k = i;
            break;
        }
    if (k == t->n_rovers) {
        rover_t *p = realloc(t->rovers, (t->n_rovers + 1) * sizeof *p);
        if (!p) return GC_ERR_NOMEM;
        t->rovers = p;
        t->n_rovers++;
    }
    rover_t *r = &t->rovers[k];
    memset(r, 0, sizeof *r);
    r->used = true;
    snprintf(r->session, sizeof r->session, "%s", session);
    r->has_depuis = t->has_epoque;
    r->depuis = t->epoque;
    *index = k;
    return GC_OK;
}

void vp_telemetrie_rover_fin(vp_telemetrie *t, size_t index)
{
    if (!t || index >= t->n_rovers) return;
    memset(&t->rovers[index], 0, sizeof t->rovers[index]);
}

void vp_telemetrie_epoque(vp_telemetrie *t, ge_epoch e)
{
    if (!t) return;
    t->has_epoque = true;
    t->epoque = e;
}

void vp_telemetrie_base(vp_telemetrie *t, size_t base, bool parle, bool ecartee, vp_cause cause)
{
    if (!t || base >= t->n_bases) return;
    base_t *b = &t->bases[base];
    etat_base e = ecartee ? BASE_MISE_DE_COTE : parle ? BASE_EN_SERVICE : BASE_MUETTE;
    if (e != b->etat || !b->has_depuis) {
        b->has_depuis = t->has_epoque;
        b->depuis = t->epoque;
    }
    b->etat = e;
    b->cause = ecartee ? cause : VP_CAUSE_AUCUNE;
}

static rejet_t *nouveau_rejet(vp_telemetrie *t)
{
    if (t->n_rejets < VP_TELE_REJETS) return &t->rejets[t->n_rejets++];
    /* Plein : le plus ancien rejet terminé s'en va ; à défaut, le plus ancien. */
    size_t k = 0;
    bool trouve = false;
    for (size_t i = 0; i < t->n_rejets; i++)
        if (!t->rejets[i].en_cours) {
            k = i;
            trouve = true;
            break;
        }
    if (!trouve) k = 0;
    memmove(&t->rejets[k], &t->rejets[k + 1], (t->n_rejets - k - 1) * sizeof t->rejets[0]);
    return &t->rejets[t->n_rejets - 1];
}

int vp_telemetrie_veille(vp_telemetrie *t, const vp_evenement *ev, size_t n)
{
    if (!t || (!ev && n)) return GC_ERR_NULL;
    for (size_t i = 0; i < n; i++) {
        const vp_evenement *e = &ev[i];
        texte x = {0};
        if (e->kind == VP_EV_PERDUS) {
            t->ev_perdus += (uint64_t)e->valeur_m;
            ligne_debut(t, &x, "evenements_perdus");
            ajouter(&x, ",\"nombre\":%.0f", e->valeur_m);
            ligne_fin(t, &x);
            continue;
        }
        if (e->base >= t->n_bases) continue;
        base_t *b = &t->bases[e->base];
        switch (e->kind) {
        case VP_EV_SAUT:
            b->sauts++;
            t->sauts_marques++;
            ligne_debut(t, &x, "saut");
            break;
        case VP_EV_QUARANTAINE: {
            b->quarantaines++;
            b->en_cours++;
            t->rejets_total++;
            rejet_t *r = nouveau_rejet(t);
            *r = (rejet_t){.base = e->base, .sat = e->sat, .bande = e->bande, .cause = e->cause, .depuis = t->epoque, .en_cours = true};
            ligne_debut(t, &x, "rejet");
            break;
        }
        case VP_EV_LIBERE:
            if (b->en_cours > 0) b->en_cours--;
            for (size_t q = 0; q < t->n_rejets; q++) {
                rejet_t *r = &t->rejets[q];
                /* Un même signal peut être rejeté pour deux causes : seule la cause nommée prend fin. */
                if (r->en_cours && r->base == e->base && gc_sat_cmp(r->sat, e->sat) == 0 && r->bande == e->bande && r->cause == e->cause) {
                    r->en_cours = false;
                    r->fin = t->epoque;
                }
            }
            ligne_debut(t, &x, "libere");
            break;
        case VP_EV_BASE_ECARTEE:
            b->ecartements++;
            t->bases_ecartees++;
            ligne_debut(t, &x, "base_ecartee");
            break;
        case VP_EV_REPARE:
            b->repares++;
            t->sauts_repares++;
            ligne_debut(t, &x, "repare");
            break;
        case VP_EV_BASE_REVENUE: ligne_debut(t, &x, "base_revenue"); break;
        case VP_EV_BASE_PAS_SEULE: ligne_debut(t, &x, "base_pas"); break;
        default: continue;
        }
        ajouter(&x, ",\"base\":");
        chaine(&x, b->nom);
        if (e->kind == VP_EV_SAUT || e->kind == VP_EV_QUARANTAINE || e->kind == VP_EV_LIBERE || e->kind == VP_EV_REPARE) {
            ajouter(&x, ",\"sat\":");
            satellite(&x, e->sat);
            ajouter(&x, ",\"bande\":%u", (unsigned)e->bande);
        }
        if (e->cause != VP_CAUSE_AUCUNE) {
            ajouter(&x, ",\"cause\":");
            chaine(&x, vp_cause_nom(e->cause));
        }
        ligne_fin(t, &x);
    }
    return GC_OK;
}

int vp_telemetrie_reseau(vp_telemetrie *t, const ge_net_core *core, const ge_net_epoch *ep)
{
    if (!t || !core || !ep) return GC_ERR_NULL;
    if (t->n_liaisons != core->n_links) {
        liaison_t *p = calloc(core->n_links ? core->n_links : 1, sizeof *p);
        if (!p) return GC_ERR_NOMEM;
        free(t->liaisons);
        t->liaisons = p;
        t->n_liaisons = core->n_links;
    }
    if (t->n_triangles != core->n_triangles) {
        triangle_t *p = calloc(core->n_triangles ? core->n_triangles : 1, sizeof *p);
        if (!p) return GC_ERR_NOMEM;
        free(t->triangles);
        t->triangles = p;
        t->n_triangles = core->n_triangles;
    }
    for (size_t i = 0; i < core->n_links; i++) {
        liaison_t *l = &t->liaisons[i];
        size_t n_nl = 0;
        for (size_t q = 0; q < ep->n_links; q++)
            if (ep->links[q].link == i) n_nl = ep->links[q].n_nl;
        bool fixee = n_nl >= LIAISON_FIXEE_SATS;
        if (!l->has_depuis || fixee != l->fixee) {
            l->has_depuis = t->has_epoque;
            l->depuis = t->epoque;
        }
        l->a = core->links[i].a;
        l->b = core->links[i].b;
        l->km = core->links[i].len_m / 1e3;
        l->fixee = fixee;
        l->n_fixes = n_nl;
    }
    for (size_t i = 0; i < core->n_triangles; i++) {
        triangle_t *g = &t->triangles[i];
        const ge_triangle *c = &core->triangles[i];
        bool fixees = true;
        for (int z = 0; z < 3; z++) {
            g->bases[z] = c->stations[z];
            if (c->link[z] >= t->n_liaisons || !t->liaisons[c->link[z]].fixee) fixees = false;
        }
        double pire = 0.0;
        for (size_t q = 0; q < ep->n_failures; q++)
            if (ep->failures[q].triangle == i) pire = fmax(pire, fabs((double)ep->failures[q].misclosure));
        g->ferme = fixees && pire == 0.0;
        g->has_ecart = fixees;
        g->ecart = pire;
    }
    return GC_OK;
}

void vp_telemetrie_fermeture(vp_telemetrie *t, uint64_t mesures, double ecart_rms_cycles, double ecart_max_cycles, uint64_t desaccords)
{
    if (!t) return;
    t->has_fermeture = true;
    t->f_mesures = mesures;
    t->f_rms = ecart_rms_cycles;
    t->f_max = ecart_max_cycles;
    t->f_desaccords = desaccords;
}

void vp_telemetrie_temoin(vp_telemetrie *t, bool fixe, double ecart_m, bool zone_retiree)
{
    if (!t) return;
    bool change = !t->has_temoin || zone_retiree != t->temoin_retiree;
    t->has_temoin = true;
    t->temoin_verdicts++;
    if (fixe) {
        t->temoin_fixes++;
        t->temoin_has_ecart = true;
        t->temoin_ecart_m = ecart_m;
    }
    if (zone_retiree && change) t->temoin_retraits++;
    if (change) {
        t->temoin_has_depuis = t->has_epoque;
        t->temoin_depuis = t->epoque;
        texte x = {0};
        ligne_debut(t, &x, "temoin");
        ajouter(&x, ",\"zone_retiree\":%s,\"ecart_cm\":", zone_retiree ? "true" : "false");
        nombre(&x, t->temoin_has_ecart, 100.0 * t->temoin_ecart_m, 1);
        ligne_fin(t, &x);
    }
    t->temoin_retiree = zone_retiree;
}

static void bilan_rover(vp_telemetrie *t, rover_t *r)
{
    texte x = {0};
    ligne_debut(t, &x, "bilan");
    ajouter(&x, ",\"session\":");
    chaine(&x, r->session);
    ajouter(&x, ",\"epoques\":%llu,\"servies\":%llu,\"fixees\":%llu,\"taux_fix\":", (unsigned long long)r->f_epoques,
            (unsigned long long)r->f_servies, (unsigned long long)r->f_fixees);
    nombre(&x, r->f_annoncees > 0, r->f_annoncees ? (double)r->f_fixees / (double)r->f_annoncees : 0.0, 3);
    ajouter(&x, ",\"regime\":\"%s\",\"satellites\":%zu,\"sigma_iono_cm\":", vp_regime_nom(r->s.regime), r->s.n_sat);
    nombre(&x, r->s.has_sigma, 100.0 * r->s.sigma_iono_m, 2);
    ajouter(&x, ",\"sigma_nondisp_cm\":");
    nombre(&x, r->s.has_sigma, 100.0 * r->s.sigma_nondisp_m, 2);
    ajouter(&x, ",\"octets_par_s\":");
    nombre(&x, r->f_epoques > 0 && t->cadence_s > 0.0, r->f_epoques ? (double)r->f_octets / ((double)r->f_epoques * t->cadence_s) : 0.0, 0);
    ligne_fin(t, &x);
    r->f_epoques = r->f_servies = r->f_fixees = r->f_annoncees = r->f_octets = 0;
}

void vp_telemetrie_service(vp_telemetrie *t, size_t rover, const vp_tele_service *s, const vp_sortie_bilan *sortie)
{
    if (!t || !s || rover >= t->n_rovers || !t->rovers[rover].used) return;
    rover_t *r = &t->rovers[rover];
    if (!r->has_depuis) {
        r->has_depuis = t->has_epoque;
        r->depuis = t->epoque;
    }
    if (r->has_fenetre && t->has_epoque && ge_epoch_diff(t->epoque, r->fenetre) >= VP_TELE_BILAN_S) {
        bilan_rover(t, r);
        r->has_fenetre = false;
    }
    if (!r->has_fenetre && t->has_epoque) {
        r->has_fenetre = true;
        r->fenetre = t->epoque;
    }
    vp_regime reg = (int)s->regime >= 0 && s->regime < VP_N_REGIMES ? s->regime : VP_REGIME_RIEN;
    if (r->vu && reg != r->s.regime) {
        r->transitions_regime++;
        texte x = {0};
        ligne_debut(t, &x, "regime");
        ajouter(&x, ",\"session\":");
        chaine(&x, r->session);
        ajouter(&x, ",\"de\":\"%s\",\"vers\":\"%s\",\"motif\":\"%s\",\"ancre\":", vp_regime_nom(r->s.regime), vp_regime_nom(reg),
                vp_motif_nom(s->motif));
        chaine(&x, s->has_ancre ? nom_base(t, s->ancre) : nullptr);
        ligne_fin(t, &x);
    }
    if (r->has_derniere_ancre && s->has_ancre && s->ancre != r->derniere_ancre) {
        r->transitions_base++;
        if (reg == r->s.regime) {
            texte x = {0};
            ligne_debut(t, &x, "ancre");
            ajouter(&x, ",\"session\":");
            chaine(&x, r->session);
            ajouter(&x, ",\"de\":");
            chaine(&x, nom_base(t, r->derniere_ancre));
            ajouter(&x, ",\"vers\":");
            chaine(&x, nom_base(t, s->ancre));
            ligne_fin(t, &x);
        }
    }
    if (s->repartir) {
        r->ruptures++;
        texte x = {0};
        ligne_debut(t, &x, "rupture");
        ajouter(&x, ",\"session\":");
        chaine(&x, r->session);
        ligne_fin(t, &x);
    }
    if (s->has_ancre) {
        r->has_derniere_ancre = true;
        r->derniere_ancre = s->ancre;
    }
    r->vu = true;
    r->s = *s;
    r->s.regime = reg;
    r->epoques++;
    r->f_epoques++;
    r->regimes[reg]++;
    if (reg != VP_REGIME_RIEN) {
        r->servies++;
        r->f_servies++;
    }
    if (sortie) {
        switch (sortie->verdict) {
        case VP_SORTIE_EMISE:
            r->emises++;
            r->octets += sortie->n_octets;
            r->f_octets += sortie->n_octets;
            r->sauts += sortie->n_sauts;
            if (sortie->reference_changee) r->references++;
            if (sortie->epoques_manquantes > 0) {
                r->trous++;
                r->manquantes += sortie->epoques_manquantes;
                r->plus_long_trou_s = fmax(r->plus_long_trou_s, (double)sortie->epoques_manquantes * t->cadence_s);
                texte x = {0};
                ligne_debut(t, &x, "trou");
                ajouter(&x, ",\"session\":");
                chaine(&x, r->session);
                ajouter(&x, ",\"epoques\":%zu", sortie->epoques_manquantes);
                ligne_fin(t, &x);
            }
            break;
        case VP_SORTIE_HORS_GRILLE: r->hors_grille++; break;
        case VP_SORTIE_RETOUR: r->retours++; break;
        default: break;
        }
    }
}

void vp_telemetrie_fix(vp_telemetrie *t, size_t rover, bool fixe)
{
    if (!t || rover >= t->n_rovers || !t->rovers[rover].used) return;
    rover_t *r = &t->rovers[rover];
    r->has_fix = true;
    r->fixe = fixe;
    r->annoncees++;
    r->f_annoncees++;
    if (fixe) {
        r->fixees++;
        r->f_fixees++;
    }
}

/* ---- État (contrat 22) ------------------------------------------------------------------------ */

static void etat_rover(const vp_telemetrie *t, const rover_t *r, texte *x)
{
    bool virtuelle = r->s.regime == VP_REGIME_TRIANGLE || r->s.regime == VP_REGIME_PLAN || r->s.regime == VP_REGIME_BORD ||
                     r->s.regime == VP_REGIME_PROXIMITE || r->s.regime == VP_REGIME_RIEN || r->s.regime == VP_REGIME_ETAT;
    ajouter(x, "{\"session\":");
    chaine(x, r->session);
    ajouter(x, ",\"mode\":\"vrs\",\"tuile\":null,\"regle\":\"%s\",\"servi_par\":\"%s\",\"depuis\":", vp_motif_regle(r->s.motif),
            virtuelle ? "personnelle" : "base_proche");
    instant(x, r->has_depuis, r->depuis);
    ajouter(x, ",\"fixe_annonce\":%s", !r->has_fix ? "null" : r->fixe ? "true" : "false");
    ajouter(x, ",\"vbs_plus\":{\"regime\":\"%s\",\"motif\":\"%s\",\"degrade\":%s,\"ancre\":", vp_regime_nom(r->s.regime),
            vp_motif_nom(r->s.motif), r->s.regime == VP_REGIME_CODE || r->s.regime == VP_REGIME_RIEN ? "true" : "false");
    chaine(x, r->s.has_ancre ? nom_base(t, r->s.ancre) : nullptr);
    ajouter(x, ",\"ancre_km\":");
    nombre(x, r->s.has_ancre, r->s.ancre_km, 1);
    ajouter(x, ",\"satellites\":%zu,\"sigma_iono_cm\":", r->s.n_sat);
    nombre(x, r->s.has_sigma, 100.0 * r->s.sigma_iono_m, 2);
    ajouter(x, ",\"sigma_nondisp_cm\":");
    nombre(x, r->s.has_sigma, 100.0 * r->s.sigma_nondisp_m, 2);
    ajouter(x, ",\"epoques\":%llu,\"epoques_servies\":%llu,\"epoques_fixees\":%llu,\"taux_fix\":", (unsigned long long)r->epoques,
            (unsigned long long)r->servies, (unsigned long long)r->fixees);
    nombre(x, r->annoncees > 0, r->annoncees ? (double)r->fixees / (double)r->annoncees : 0.0, 4);
    ajouter(x, ",\"transitions_regime\":%llu,\"transitions_base\":%llu,\"ruptures\":%llu,\"regimes\":{",
            (unsigned long long)r->transitions_regime, (unsigned long long)r->transitions_base, (unsigned long long)r->ruptures);
    for (int k = 0; k < VP_N_REGIMES; k++) ajouter(x, "%s\"%s\":%llu", k ? "," : "", REGIMES[k], (unsigned long long)r->regimes[k]);
    ajouter(x, "},\"flux\":{\"epoques_emises\":%llu,\"trous\":%llu,\"epoques_manquantes\":%llu,\"plus_long_trou_s\":%.1f,"
               "\"hors_grille\":%llu,\"retours\":%llu,\"references\":%llu,\"sauts_signales\":%llu,\"octets\":%llu}}}",
            (unsigned long long)r->emises, (unsigned long long)r->trous, (unsigned long long)r->manquantes, r->plus_long_trou_s,
            (unsigned long long)r->hors_grille, (unsigned long long)r->retours, (unsigned long long)r->references,
            (unsigned long long)r->sauts, (unsigned long long)r->octets);
}

int vp_telemetrie_json(const vp_telemetrie *t, double ecrit_le_unix, char **out, size_t *len)
{
    if (!t || !out || !len) return GC_ERR_NULL;
    *out = nullptr;
    *len = 0;
    texte x = {0};
    ajouter(&x, "{\"schema\":\"" VP_TELE_SCHEMA "\",\"moteur\":{\"nom\":\"vbs-plus\",\"version\":\"" VP_TELE_VERSION "\",\"demarre_le\":");
    instant_unix(&x, t->demarre_unix);
    ajouter(&x, "},\"ecrit_le\":");
    instant_unix(&x, ecrit_le_unix);
    ajouter(&x, ",\"epoque\":");
    instant(&x, t->has_epoque, t->epoque);
    ajouter(&x, ",\"cadence_s\":");
    nombre(&x, t->has_epoque, t->cadence_s, t->cadence_s == floor(t->cadence_s) ? 0 : 3);
    ajouter(&x, ",\"reglages\":{\"mode\":\"vrs\",\"tuile_km\":null,\"pente_max_cm\":null,\"refus_avant_renvoi_s\":null,\"tuiles\":null}");

    /* Bases. */
    ajouter(&x, ",\"bases\":[");
    for (size_t i = 0; i < t->n_bases; i++) {
        const base_t *b = &t->bases[i];
        size_t liaisons = 0, fixees = 0;
        bool dans_triangle = t->n_triangles == 0;
        for (size_t q = 0; q < t->n_liaisons; q++)
            if (t->liaisons[q].a == i || t->liaisons[q].b == i) {
                liaisons++;
                if (t->liaisons[q].fixee) fixees++;
            }
        for (size_t q = 0; q < t->n_triangles; q++)
            for (int z = 0; z < 3; z++)
                if (t->triangles[q].bases[z] == i) dans_triangle = true;
        ajouter(&x, "%s{\"nom\":", i ? "," : "");
        chaine(&x, b->nom);
        ajouter(&x, ",\"lat\":");
        nombre(&x, true, b->lat, 6);
        ajouter(&x, ",\"lon\":");
        nombre(&x, true, b->lon, 6);
        ajouter(&x, ",\"dans_le_reseau\":%s,\"etat\":", dans_triangle ? "true" : "false");
        if (b->etat == BASE_MISE_DE_COTE)
            ajouter(&x, "\"mise_de_cote\",\"raison\":\"mise de côté par la surveillance des bases\",\"raison_code\":\"mise_de_cote\"");
        else if (!dans_triangle)
            ajouter(&x, "\"hors_reseau\",\"raison\":\"dans aucun triangle du maillage\",\"raison_code\":\"hors_maillage\"");
        else if (b->etat == BASE_MUETTE)
            ajouter(&x, "\"muette\",\"raison\":\"aucune mesure reçue récemment\",\"raison_code\":\"muette\"");
        else
            ajouter(&x, "\"en_service\",\"raison\":null,\"raison_code\":null");
        ajouter(&x, ",\"depuis\":");
        instant(&x, b->has_depuis, b->depuis);
        ajouter(&x, ",\"liaisons\":%zu,\"liaisons_fixees\":%zu,\"position_proposee\":null,\"vbs_plus\":{\"cause\":", liaisons, fixees);
        chaine(&x, b->etat == BASE_MISE_DE_COTE && b->cause != VP_CAUSE_AUCUNE ? vp_cause_nom(b->cause) : nullptr);
        ajouter(&x, ",\"sauts_marques\":%llu,\"quarantaines\":%llu,\"rejets_en_cours\":", (unsigned long long)b->sauts, (unsigned long long)b->quarantaines);
        compte_en_cours(t, &x, b->en_cours);
        ajouter(&x, ",\"ecartements\":%llu,\"sauts_repares\":%llu}}", (unsigned long long)b->ecartements, (unsigned long long)b->repares);
    }
    ajouter(&x, "],\"liaisons\":[");
    for (size_t i = 0; i < t->n_liaisons; i++) {
        const liaison_t *l = &t->liaisons[i];
        ajouter(&x, "%s{\"a\":", i ? "," : "");
        chaine(&x, nom_base(t, l->a));
        ajouter(&x, ",\"b\":");
        chaine(&x, nom_base(t, l->b));
        ajouter(&x, ",\"km\":");
        nombre(&x, true, l->km, 1);
        ajouter(&x, ",\"fixee\":%s,\"satellites_fixes\":%zu,\"depuis\":", l->fixee ? "true" : "false", l->n_fixes);
        instant(&x, l->has_depuis, l->depuis);
        ajouter(&x, "}");
    }
    ajouter(&x, "],\"triangles\":[");
    for (size_t i = 0; i < t->n_triangles; i++) {
        const triangle_t *g = &t->triangles[i];
        ajouter(&x, "%s{\"bases\":[", i ? "," : "");
        for (int z = 0; z < 3; z++) {
            if (z) ajouter(&x, ",");
            chaine(&x, nom_base(t, g->bases[z]));
        }
        ajouter(&x, "],\"ferme\":%s,\"ecart_max_cycles\":", g->ferme ? "true" : "false");
        nombre(&x, g->has_ecart, g->ecart, 1);
        ajouter(&x, "}");
    }
    ajouter(&x, "],\"temoins\":[");
    if (t->has_temoin) {
        ajouter(&x, "{\"nom\":\"temoin\",\"lat\":null,\"lon\":null,\"zone_retiree\":%s,\"ecart_cm\":", t->temoin_retiree ? "true" : "false");
        nombre(&x, t->temoin_has_ecart, 100.0 * t->temoin_ecart_m, 1);
        ajouter(&x, ",\"depuis\":");
        instant(&x, t->temoin_has_depuis, t->temoin_depuis);
        ajouter(&x, "}");
    }
    ajouter(&x, "],\"tuiles\":[]");

    /* Champs du VBS+ à la racine. */
    size_t rejets_en_cours = 0;
    for (size_t i = 0; i < t->n_bases; i++) rejets_en_cours += t->bases[i].en_cours;
    ajouter(&x, ",\"vbs_plus\":{\"champs\":1,\"rejets\":[");
    for (size_t q = 0; q < t->n_rejets; q++) {
        const rejet_t *r = &t->rejets[q];
        ajouter(&x, "%s{\"base\":", q ? "," : "");
        chaine(&x, nom_base(t, r->base));
        ajouter(&x, ",\"sat\":");
        satellite(&x, r->sat);
        ajouter(&x, ",\"bande\":%u,\"cause\":", (unsigned)r->bande);
        chaine(&x, vp_cause_nom(r->cause));
        ajouter(&x, ",\"depuis\":");
        instant(&x, true, r->depuis);
        ajouter(&x, ",\"en_cours\":%s,\"fin\":", r->en_cours ? "true" : "false");
        instant(&x, !r->en_cours, r->fin);
        ajouter(&x, "}");
    }
    ajouter(&x, "],\"rejets_en_cours\":");
    compte_en_cours(t, &x, rejets_en_cours);
    ajouter(&x, ",\"rejets_total\":%llu,\"sauts_marques\":%llu,\"sauts_repares\":%llu,\"bases_ecartees\":%llu,\"evenements_perdus\":%llu,\"fermeture\":",
            (unsigned long long)t->rejets_total, (unsigned long long)t->sauts_marques, (unsigned long long)t->sauts_repares,
            (unsigned long long)t->bases_ecartees, (unsigned long long)t->ev_perdus);
    if (t->has_fermeture) {
        ajouter(&x, "{\"mesures\":%llu,\"ecart_rms_cycles\":", (unsigned long long)t->f_mesures);
        nombre(&x, true, t->f_rms, 3);
        ajouter(&x, ",\"ecart_max_cycles\":");
        nombre(&x, true, t->f_max, 3);
        ajouter(&x, ",\"desaccords\":%llu}", (unsigned long long)t->f_desaccords);
    } else {
        ajouter(&x, "null");
    }
    ajouter(&x, ",\"temoin\":");
    if (t->has_temoin)
        ajouter(&x, "{\"verdicts\":%llu,\"fixes\":%llu,\"retraits\":%llu}", (unsigned long long)t->temoin_verdicts,
                (unsigned long long)t->temoin_fixes, (unsigned long long)t->temoin_retraits);
    else
        ajouter(&x, "null");
    ajouter(&x, "}");

    /* Rovers : tronqués pour tenir dans 4 Mio. */
    size_t total = 0, personnels = 0, ecrits = 0;
    for (size_t i = 0; i < t->n_rovers; i++)
        if (t->rovers[i].used) {
            total++;
            const vp_regime g = t->rovers[i].s.regime;
            if (g == VP_REGIME_TRIANGLE || g == VP_REGIME_PLAN || g == VP_REGIME_BORD || g == VP_REGIME_PROXIMITE || g == VP_REGIME_ETAT) personnels++;
        }
    ajouter(&x, ",\"rovers\":[");
    const size_t marge = 512;
    for (size_t i = 0; i < t->n_rovers && !x.echec; i++) {
        if (!t->rovers[i].used) continue;
        size_t avant = x.n;
        if (ecrits) ajouter(&x, ",");
        etat_rover(t, &t->rovers[i], &x);
        if (x.n + marge > VP_TELE_MAX_OCTETS) {
            x.n = avant;
            x.p[x.n] = '\0';
            break;
        }
        ecrits++;
    }
    ajouter(&x, "],\"rovers_tronques\":%zu,\"charge\":{\"rovers\":%zu,\"flux_tuiles\":0,\"flux_personnels\":%zu,\"cpu_ms_par_s\":null,"
                "\"memoire_mio\":null}}",
            total - ecrits, total, personnels);
    if (x.echec) {
        free(x.p);
        return GC_ERR_NOMEM;
    }
    *out = x.p;
    *len = x.n;
    return GC_OK;
}

int vp_telemetrie_ecrire(const vp_telemetrie *t, const char *chemin, double ecrit_le_unix)
{
    if (!t || !chemin) return GC_ERR_NULL;
    char *json = nullptr;
    size_t n = 0;
    int rc = vp_telemetrie_json(t, ecrit_le_unix, &json, &n);
    if (rc != GC_OK) return rc;
    /* Fichier temporaire caché du même dossier : « dossier/.NOM.<pid>.tmp ». */
    const char *barre = strrchr(chemin, '/');
    size_t n_dossier = barre ? (size_t)(barre - chemin) + 1 : 0;
    const char *nom = chemin + n_dossier;
    size_t cap = strlen(chemin) + 48;
    char *tmp = malloc(cap), *dossier = malloc(n_dossier + 2);
    rc = GC_ERR_DOMAIN;
    int fd = -1;
    if (!tmp || !dossier || !*nom) {
        if (!tmp || !dossier) rc = GC_ERR_NOMEM;
        goto fin;
    }
    snprintf(tmp, cap, "%.*s.%s.%ld.tmp", (int)n_dossier, chemin, nom, (long)getpid());
    if (n_dossier) {
        memcpy(dossier, chemin, n_dossier);
        dossier[n_dossier] = '\0';
    } else {
        strcpy(dossier, ".");
    }
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0640);
    if (fd < 0) goto fin;
    size_t ecrit = 0;
    while (ecrit < n) {
        ssize_t w = write(fd, json + ecrit, n - ecrit);
        if (w <= 0) break;
        ecrit += (size_t)w;
    }
    bool ok = ecrit == n && fsync(fd) == 0 && fchmod(fd, 0640) == 0;
    ok = close(fd) == 0 && ok;
    fd = -1;
    if (!ok || rename(tmp, chemin) != 0) {
        unlink(tmp);
        goto fin;
    }
    int fdd = open(dossier, O_RDONLY);
    if (fdd >= 0) {
        fsync(fdd);
        close(fdd);
    }
    rc = GC_OK;
fin:
    if (fd >= 0) close(fd);
    free(tmp);
    free(dossier);
    free(json);
    return rc;
}
