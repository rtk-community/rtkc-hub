#define _POSIX_C_SOURCE 200809L
#include "vbs_plus/vp_niveau.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "vbs_plus/vp_fabrique.h"

#define MAX_BASES 64
#define MAX_ENTREES 384  /* par base : satellites × signaux suivis */
#define MAX_MESURES 384  /* par liaison et par époque */
#define MAX_TOURS 4      /* tours « vérifier, poser » par époque */
#define DESACCORD_MAX_S 120.0 /* un désaccord qui dure plus que cela est un saut de la base resté sans drapeau : le niveau est reposé */

void vp_reglages_niveau_defaut(vp_reglages_niveau *r)
{
    if (!r) return;
    *r = (vp_reglages_niveau){.pose_cycles = 0.25, .conflit_cycles = 0.40, .oubli_s = 600.0};
}

typedef struct {
    bool used;
    gc_sat sat;
    gc_signal sig;
    bool valide;
    int64_t k;
    uint32_t serie;
    double vu_s;
    bool present;        /* mesuré à cette époque */
    bool has_lock;
    uint64_t lock_ms;
    /* État à la fin de l'époque précédente, pour le bilan. */
    bool etait_valide;
    uint32_t etait_serie;
    bool nouvelle_serie; /* référence créée à cette époque */
    bool tombe;          /* niveau perdu pendant cette époque (saut de la base, désaccord) */
    bool mesuree;        /* comparée à une voisine à cette époque */
    bool desaccord;      /* en désaccord avec ses voisines à cette époque, sans saut déclaré : non émise, niveau gardé */
    bool en_desaccord;   /* …et l'était à l'époque précédente */
    double desaccord_s;  /* début du désaccord en cours */
} entree;

typedef struct {
    gc_sat sat;
    gc_signal sig;
    double x;           /* phase de B portée sur A, moins phase de A (cycles) */
    entree *ea, *eb;
    bool conflit;
} mesure;

typedef struct {
    size_t a, b;
    mesure *m;
    size_t n;
} paire;

struct vp_niveau {
    vp_reglages_niveau r;
    size_t n_bases;
    entree (*bases)[MAX_ENTREES];
    paire *paires;
    size_t n_paires, cap_paires;
    uint32_t prochaine_serie;
    vp_bilan_niveau bilan;
};

int vp_niveau_creer(vp_niveau **out, const vp_reglages_niveau *r, size_t n_bases)
{
    if (!out) return GC_ERR_NULL;
    *out = nullptr;
    if (n_bases == 0 || n_bases > MAX_BASES) return GC_ERR_ARG;
    vp_niveau *n = calloc(1, sizeof *n);
    if (!n) return GC_ERR_NOMEM;
    n->bases = calloc(n_bases, sizeof *n->bases);
    if (!n->bases) {
        free(n);
        return GC_ERR_NOMEM;
    }
    if (r)
        n->r = *r;
    else
        vp_reglages_niveau_defaut(&n->r);
    n->n_bases = n_bases;
    n->prochaine_serie = 1;
    *out = n;
    return GC_OK;
}

static void vider_paires(vp_niveau *n)
{
    for (size_t i = 0; i < n->n_paires; i++) free(n->paires[i].m);
    n->n_paires = 0;
}

void vp_niveau_liberer(vp_niveau *n)
{
    if (!n) return;
    vider_paires(n);
    free(n->paires);
    free(n->bases);
    free(n);
}

void vp_niveau_bilan(const vp_niveau *n, vp_bilan_niveau *out)
{
    if (!out) return;
    *out = n ? n->bilan : (vp_bilan_niveau){0};
}

static bool meme(const entree *e, gc_sat sat, gc_signal sig)
{
    return e->used && gc_sat_cmp(e->sat, sat) == 0 && gc_signal_eq(e->sig, sig);
}

static entree *trouver(vp_niveau *n, size_t base, gc_sat sat, gc_signal sig)
{
    for (size_t i = 0; i < MAX_ENTREES; i++)
        if (meme(&n->bases[base][i], sat, sig)) return &n->bases[base][i];
    return nullptr;
}

static entree *trouver_ou_creer(vp_niveau *n, size_t base, gc_sat sat, gc_signal sig)
{
    entree *e = trouver(n, base, sat, sig);
    if (e) return e;
    for (size_t i = 0; i < MAX_ENTREES; i++)
        if (!n->bases[base][i].used) {
            n->bases[base][i] = (entree){.used = true, .sat = sat, .sig = sig};
            return &n->bases[base][i];
        }
    return nullptr;
}

bool vp_niveau_de(const vp_niveau *n, size_t base, gc_sat sat, gc_signal sig, int64_t *k, uint32_t *serie)
{
    if (!n || base >= n->n_bases) return false;
    for (size_t i = 0; i < MAX_ENTREES; i++) {
        const entree *e = &n->bases[base][i];
        if (!meme(e, sat, sig) || !e->valide || e->desaccord) continue;
        if (k) *k = e->k;
        if (serie) *serie = e->serie;
        return true;
    }
    return false;
}

bool vp_niveau_satellite_sain(const vp_niveau *n, const size_t *bases, size_t n_bases, gc_sat sat)
{
    if (!n || (!bases && n_bases)) return true;
    for (size_t ip = 0; ip < n->n_paires; ip++) {
        const paire *p = &n->paires[ip];
        bool a = false, b = false;
        for (size_t q = 0; q < n_bases; q++) {
            a = a || bases[q] == p->a;
            b = b || bases[q] == p->b;
        }
        if (!a || !b) continue;
        for (size_t i = 0; i < p->n; i++)
            if (p->m[i].conflit && gc_sat_cmp(p->m[i].sat, sat) == 0) return false;
    }
    return true;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double mediane(double *v, size_t n)
{
    if (n == 0) return 0.0;
    qsort(v, n, sizeof *v, cmp_double);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

/* Vrai si les deux mesures sont du même signal de la même constellation (même part commune). */
static bool meme_groupe(const mesure *a, const mesure *b) { return a->sat.sys == b->sat.sys && gc_signal_eq(a->sig, b->sig); }

/* Part commune d'un groupe de mesures d'une liaison : médiane, sur les satellites dont les deux
 * bases tiennent le niveau dans la même série, de « écart − différence des niveaux ». Sans aucun
 * satellite établi : la partie entière de la médiane des écarts, plus la partie fractionnaire
 * que partagent les satellites (moyenne circulaire). `etablis` : nombre de satellites établis. */
static double part_commune(const paire *p, size_t premier, size_t *etablis)
{
    double v[MAX_MESURES];
    size_t n = 0;
    for (size_t i = 0; i < p->n; i++) {
        const mesure *m = &p->m[i];
        if (!meme_groupe(m, &p->m[premier])) continue;
        if (m->ea->valide && m->eb->valide && m->ea->serie == m->eb->serie && !m->conflit) v[n++] = m->x - (double)(m->eb->k - m->ea->k);
    }
    *etablis = n;
    if (n > 0) return mediane(v, n);
    double sc = 0.0, ss = 0.0;
    for (size_t i = 0; i < p->n; i++) {
        const mesure *m = &p->m[i];
        if (!meme_groupe(m, &p->m[premier])) continue;
        v[n++] = m->x;
        sc += cos(2.0 * 3.14159265358979323846 * m->x);
        ss += sin(2.0 * 3.14159265358979323846 * m->x);
    }
    if (n == 0) return 0.0;
    double frac = atan2(ss, sc) / (2.0 * 3.14159265358979323846); /* dans ]−0,5 ; 0,5] */
    double med = mediane(v, n);
    return round(med - frac) + frac;
}

/* Mesure toutes les liaisons du réseau dont les deux bases parlent. */
[[nodiscard]] static int mesurer_paires(vp_niveau *n, const ge_net_core *core, const ge_net_epoch *epoch, const ge_epoch_obs *const *bases,
                                        size_t n_bases, const ge_nav_store *nav)
{
    vider_paires(n);
    for (size_t il = 0; il < core->n_links; il++) {
        size_t a = core->links[il].a, b = core->links[il].b;
        if (a >= n_bases || b >= n_bases || a >= n->n_bases || b >= n->n_bases || !bases[a] || !bases[b]) continue;
        ge_epoch_obs db, da;
        /* Entiers fermés sur un triangle d'abord ; dans un réseau sans triangle (trou, bord), les
         * entiers fixés : l'accord entre liaisons, vérifié ici, tient lieu de fermeture. */
        int rc = vp_fabriquer_direct(core, epoch, nav, bases, n_bases, b, a, nullptr, 0, true, &db);
        if (rc == GC_NONE) {
            /* Cette liaison appartient-elle à un triangle dont les trois bases parlent ? Alors on
             * attend que le cœur le ferme. Sinon aucune fermeture ne viendra jamais. */
            bool triangle = false;
            for (size_t t = 0; t < core->n_triangles && !triangle; t++) {
                const size_t *som = core->triangles[t].stations;
                bool has_a = false, has_b = false, tous = true;
                for (int z = 0; z < 3; z++) {
                    has_a = has_a || som[z] == a;
                    has_b = has_b || som[z] == b;
                    tous = tous && som[z] < n_bases && bases[som[z]];
                }
                triangle = has_a && has_b && tous;
            }
            if (!triangle) rc = vp_fabriquer_direct(core, epoch, nav, bases, n_bases, b, a, nullptr, 0, false, &db);
        }
        if (rc == GC_NONE) continue;
        if (rc != GC_OK) return rc;
        gc_sat liste[128];
        size_t nl = 0;
        for (size_t i = 0; i < db.n_sats && nl < 128; i++) liste[nl++] = db.sats[i].sat;
        rc = vp_fabriquer_direct(core, epoch, nav, bases, n_bases, a, a, liste, nl, true, &da);
        if (rc != GC_OK) {
            ge_epoch_obs_free(&db);
            if (rc == GC_NONE) continue;
            return rc;
        }
        if (n->n_paires == n->cap_paires) {
            size_t cap = n->cap_paires ? 2 * n->cap_paires : 16;
            paire *np = realloc(n->paires, cap * sizeof *np);
            if (!np) {
                ge_epoch_obs_free(&db);
                ge_epoch_obs_free(&da);
                return GC_ERR_NOMEM;
            }
            n->paires = np;
            n->cap_paires = cap;
        }
        paire *p = &n->paires[n->n_paires];
        *p = (paire){.a = a, .b = b, .m = malloc(MAX_MESURES * sizeof *p->m)};
        if (!p->m) {
            ge_epoch_obs_free(&db);
            ge_epoch_obs_free(&da);
            return GC_ERR_NOMEM;
        }
        n->n_paires++;
        for (size_t i = 0; i < db.n_sats; i++) {
            const ge_sat_obs *sb = &db.sats[i];
            /* GLONASS à division de fréquence : l'écart entre récepteurs n'est pas entier. */
            if (sb->sat.sys == GC_GLONASS) continue;
            const ge_sat_obs *sa = ge_epoch_obs_sat(&da, sb->sat);
            if (!sa) continue;
            for (size_t q = 0; q < sb->n_signals && p->n < MAX_MESURES; q++) {
                const ge_obs_signal *gb = &sb->signals[q], *ga = nullptr;
                if (!gb->has_phase) continue;
                for (size_t w = 0; w < sa->n_signals; w++)
                    if (gc_signal_eq(sa->signals[w].sig, gb->sig) && sa->signals[w].has_phase) ga = &sa->signals[w];
                if (!ga) continue;
                entree *ea = trouver(n, a, sb->sat, gb->sig), *eb = trouver(n, b, sb->sat, gb->sig);
                if (!ea || !eb || !ea->present || !eb->present) continue;
                ea->mesuree = eb->mesuree = true;
                p->m[p->n++] = (mesure){.sat = sb->sat, .sig = gb->sig, .x = gb->phase - ga->phase, .ea = ea, .eb = eb};
            }
        }
        ge_epoch_obs_free(&db);
        ge_epoch_obs_free(&da);
        n->bilan.liaisons++;
    }
    return GC_OK;
}

/* Référence nouvelle pour tout signal présent qu'aucune base ne tient : la base de plus petit
 * rang qui le mesure le prend, à zéro. */
static bool nouvelles_references(vp_niveau *n)
{
    bool change = false;
    for (size_t b = 0; b < n->n_bases; b++)
        for (size_t i = 0; i < MAX_ENTREES; i++) {
            entree *e = &n->bases[b][i];
            if (!e->used || !e->present || e->valide) continue;
            bool tenu = false;
            for (size_t c = 0; c < n->n_bases && !tenu; c++) {
                const entree *o = c == b ? nullptr : trouver(n, c, e->sat, e->sig);
                if (o && o->present && o->valide) tenu = true;
            }
            if (tenu) continue;
            e->valide = true;
            e->k = 0;
            e->serie = n->prochaine_serie++;
            e->nouvelle_serie = true;
            change = true;
        }
    return change;
}

/* Pose sur une base le niveau lu chez sa voisine, liaison par liaison, jusqu'à ne plus rien
 * changer. */
static void propager(vp_niveau *n)
{
    for (size_t passe = 0; passe < n->n_bases + 2; passe++) {
        bool change = false;
        for (size_t ip = 0; ip < n->n_paires; ip++) {
            paire *p = &n->paires[ip];
            for (size_t i = 0; i < p->n; i++) {
                /* Une fois par groupe (constellation, signal). */
                bool deja = false;
                for (size_t j = 0; j < i && !deja; j++) deja = meme_groupe(&p->m[j], &p->m[i]);
                if (deja) continue;
                size_t etablis;
                double c = part_commune(p, i, &etablis);
                for (size_t j = i; j < p->n; j++) {
                    mesure *m = &p->m[j];
                    if (!meme_groupe(m, &p->m[i])) continue;
                    entree *ea = m->ea, *eb = m->eb;
                    bool va = ea->valide, vb = eb->valide;
                    if (va && vb && ea->serie == eb->serie) continue;
                    if (!va && !vb) continue;
                    /* Un autre signal de ce satellite est en désaccord sur cette liaison : les entiers
                     * du réseau y sont douteux, rien ne s'y pose. */
                    bool douteux = false;
                    for (size_t q = 0; q < p->n && !douteux; q++) douteux = p->m[q].conflit && gc_sat_cmp(p->m[q].sat, m->sat) == 0;
                    if (douteux) continue;
                    /* Deux séries pour un même signal : la plus ancienne l'emporte. */
                    bool vers_b = va && (!vb || ea->serie < eb->serie);
                    double ecart = m->x - c, entier = round(ecart);
                    if (fabs(ecart - entier) > n->r.pose_cycles) continue;
                    if (vers_b) {
                        eb->k = ea->k + (int64_t)entier;
                        eb->serie = ea->serie;
                        eb->valide = true;
                    } else {
                        ea->k = eb->k - (int64_t)entier;
                        ea->serie = eb->serie;
                        ea->valide = true;
                    }
                    change = true;
                }
            }
        }
        if (!change) break;
    }
}

/* Cherche les désaccords : une mesure dont l'écart à « différence des niveaux + part commune »
 * dépasse la tolérance. Un saut déclaré de la base a déjà fait tomber son niveau (il sera relu sur
 * les voisines). Un désaccord **sans** saut déclaré dit autre chose : les entiers que le réseau
 * vient de fixer pour ce satellite sur cette liaison sont faux (la fermeture d'un triangle ne le
 * voit pas quand les deux liaisons d'une base se trompent ensemble). Le niveau est alors gardé, et
 * le satellite n'est plus émis tant que le désaccord dure ; au-delà de DESACCORD_MAX_S, c'est un
 * saut de la base resté sans drapeau, et le niveau est reposé. La base en cause est celle qu'aucune
 * autre liaison ne confirme ; sans départage, les deux. Rend le nombre de niveaux retombés. */
static size_t marquer_desaccords(vp_niveau *n, double t_s, bool compter)
{
    size_t retombes = 0;
    for (size_t b = 0; b < n->n_bases; b++)
        for (size_t i = 0; i < MAX_ENTREES; i++) n->bases[b][i].desaccord = false;
    /* 1. Marquer les mesures. */
    for (size_t ip = 0; ip < n->n_paires; ip++) {
        paire *p = &n->paires[ip];
        for (size_t i = 0; i < p->n; i++) p->m[i].conflit = false;
        for (int passe = 0; passe < 2; passe++)
            for (size_t i = 0; i < p->n; i++) {
                bool deja = false;
                for (size_t j = 0; j < i && !deja; j++) deja = meme_groupe(&p->m[j], &p->m[i]);
                if (deja) continue;
                size_t etablis;
                double c = part_commune(p, i, &etablis);
                for (size_t j = i; j < p->n; j++) {
                    mesure *m = &p->m[j];
                    if (!meme_groupe(m, &p->m[i])) continue;
                    if (!m->ea->valide || !m->eb->valide || m->ea->serie != m->eb->serie) continue;
                    double ecart = m->x - (double)(m->eb->k - m->ea->k) - c;
                    /* Un seul satellite établi : il définit la part commune, il ne se juge pas. */
                    if (etablis >= 2 && fabs(ecart) > n->r.conflit_cycles) {
                        m->conflit = true;
                    } else if (compter && passe == 1 && !m->conflit) {
                        n->bilan.mesures++;
                        n->bilan.ecart_carre += ecart * ecart;
                        if (fabs(ecart) > n->bilan.ecart_max_cycles) n->bilan.ecart_max_cycles = fabs(ecart);
                    }
                }
            }
    }
    /* 2. Départager : la base qu'une autre liaison confirme n'est pas en cause. */
    for (size_t ip = 0; ip < n->n_paires; ip++) {
        paire *p = &n->paires[ip];
        for (size_t i = 0; i < p->n; i++) {
            mesure *m = &p->m[i];
            if (!m->conflit) continue;
            size_t ok[2] = {0, 0};
            for (size_t iq = 0; iq < n->n_paires; iq++) {
                if (iq == ip) continue;
                const paire *q = &n->paires[iq];
                for (size_t j = 0; j < q->n; j++) {
                    const mesure *o = &q->m[j];
                    if (o->conflit || !o->ea->valide || !o->eb->valide || o->ea->serie != o->eb->serie) continue;
                    if (o->ea == m->ea || o->eb == m->ea) ok[0]++;
                    if (o->ea == m->eb || o->eb == m->eb) ok[1]++;
                }
            }
            entree *cause[2] = {ok[0] == 0 || ok[1] > 0 ? m->ea : nullptr, ok[1] == 0 || ok[0] > 0 ? m->eb : nullptr};
            for (int z = 0; z < 2; z++) {
                entree *e = cause[z];
                if (!e || e->desaccord) continue;
                if (!n->r.garder_en_desaccord) {
                    /* Réglage livré : le niveau retombe tout de suite et se relit sur les voisines. */
                    if (e->valide) retombes++;
                    e->valide = false;
                    e->tombe = true;
                    continue;
                }
                e->desaccord = true;
                if (!e->en_desaccord) e->desaccord_s = t_s;
                if (t_s - e->desaccord_s > DESACCORD_MAX_S && e->valide) {
                    /* Désaccord installé : saut de la base sans drapeau. Le niveau retombe et sera relu. */
                    e->valide = false;
                    e->tombe = true;
                    e->desaccord = false;
                    retombes++;
                }
            }
        }
    }
    return retombes;
}

int vp_niveau_epoque(vp_niveau *n, const ge_net_core *core, const ge_net_epoch *epoch, const ge_epoch_obs *const *bases, size_t n_bases,
                     const ge_nav_store *nav, double t_s)
{
    if (!n || !core || !epoch || !bases || !nav) return GC_ERR_NULL;
    /* 1. Mesures de l'époque : présence, sauts déclarés, oubli. */
    for (size_t b = 0; b < n->n_bases; b++) {
        for (size_t i = 0; i < MAX_ENTREES; i++) {
            entree *e = &n->bases[b][i];
            if (!e->used) continue;
            e->present = false;
            e->nouvelle_serie = false;
            e->tombe = false;
            e->mesuree = false;
            e->en_desaccord = e->desaccord;
            e->desaccord = false;
            e->etait_valide = e->valide;
            e->etait_serie = e->serie;
            if (t_s - e->vu_s > n->r.oubli_s || t_s < e->vu_s) e->used = false;
        }
        const ge_epoch_obs *o = b < n_bases ? bases[b] : nullptr;
        if (!o) continue;
        for (size_t i = 0; i < o->n_sats; i++)
            for (size_t q = 0; q < o->sats[i].n_signals; q++) {
                const ge_obs_signal *g = &o->sats[i].signals[q];
                if (!g->has_phase) continue;
                entree *e = trouver_ou_creer(n, b, o->sats[i].sat, g->sig);
                if (!e) continue;
                bool saut = g->slip || (g->has_lock && e->has_lock && g->lock_ms < e->lock_ms);
                if (saut && e->valide) {
                    e->valide = false;
                    e->tombe = true;
                }
                e->present = true;
                e->vu_s = t_s;
                e->has_lock = g->has_lock;
                e->lock_ms = g->lock_ms;
            }
    }
    /* 2. Liaisons. */
    int rc = mesurer_paires(n, core, epoch, bases, n_bases, nav);
    if (rc != GC_OK) return rc;
    /* 3. Vérifier ce qui est établi, puis poser ce qui manque ; recommencer tant qu'un niveau posé ou
     * retombé change la donne. */
    for (int tour = 0; tour < MAX_TOURS; tour++) {
        size_t retombes = marquer_desaccords(n, t_s, false);
        bool change = false;
        for (size_t passe = 0; passe < n->n_bases + 2; passe++) {
            propager(n);
            if (!nouvelles_references(n)) break;
            change = true;
        }
        if (retombes == 0 && !change) break;
    }
    /* Dernier passage : état final des désaccords, et écarts comptés. */
    marquer_desaccords(n, t_s, true);
    /* 4. Bilan. */
    for (size_t b = 0; b < n->n_bases; b++)
        for (size_t i = 0; i < MAX_ENTREES; i++) {
            const entree *e = &n->bases[b][i];
            if (!e->used || !e->present) continue;
            if (!e->valide || e->desaccord) {
                /* Sans niveau faute de voisine pour le lire : ce n'est pas un désaccord. */
                if (e->mesuree) n->bilan.conflits++;
            } else if (e->nouvelle_serie) {
                n->bilan.references++;
            } else if (!e->etait_valide) {
                n->bilan.poses++;
            } else if (e->etait_serie != e->serie) {
                n->bilan.poses++;
            } else if (e->tombe) {
                /* Tombé puis relu sur les voisines dans la même série : continu pour le rover. */
                n->bilan.reparations++;
            }
        }
    return GC_OK;
}

/* ---- Session ----------------------------------------------------------------------------- */

#define MAX_SUIVIS 384
#define MAX_COMMUNS 32
#define MAX_TRAVAIL 512
#define TROU_SESSION_S 60.0  /* au-delà, le rover a de toute façon repris ses ambiguïtés */
#define SAUT_COMMUN_PHASE_M 0.015 /* part commune d'un signal : saut de phase retiré au-delà (par seconde écoulée) */
#define SAUT_COMMUN_CODE_M 3.0    /* …et saut de code */

typedef struct {
    bool used;
    gc_sat sat;
    gc_signal sig;
    bool nivele;
    uint32_t serie;
    double t_dernier, t_debut;
    /* Ce qui a été émis à t_dernier. */
    bool has_phase, has_code;
    double phase, code;
    /* Temps de verrouillage reçu avec la phase (celui de l'ancre), avant d'être remplacé par celui de la session. */
    bool has_verrou;
    uint64_t verrou_ms;
} suivi;

/* Décalage tenu par la session pour un signal d'une constellation : phase (cycles) et code (m). */
typedef struct {
    bool used;
    gc_constellation sys;
    gc_signal sig;
    double phase, code;
} commun;

struct vp_session {
    bool has_ancre;
    size_t ancre;
    int appui;
    suivi e[MAX_SUIVIS];
    commun c[MAX_COMMUNS];
};

int vp_session_creer(vp_session **out)
{
    if (!out) return GC_ERR_NULL;
    *out = calloc(1, sizeof **out);
    return *out ? GC_OK : GC_ERR_NOMEM;
}

void vp_session_liberer(vp_session *s) { free(s); }

void vp_session_rompre(vp_session *s)
{
    if (!s) return;
    /* Les signaux suivis sont oubliés : la prochaine émission les verra comme nouveaux. Les
     * décalages de part commune sont gardés (ils ne dépendent pas des ambiguïtés du rover). */
    for (size_t i = 0; i < MAX_SUIVIS; i++) s->e[i].used = false;
}

static suivi *suivi_de(vp_session *s, gc_sat sat, gc_signal sig, double t_s)
{
    suivi *libre = nullptr;
    for (size_t i = 0; i < MAX_SUIVIS; i++) {
        suivi *e = &s->e[i];
        if (e->used && gc_sat_cmp(e->sat, sat) == 0 && gc_signal_eq(e->sig, sig)) return e;
        /* Oubli des signaux qui ne sont plus émis ; une case prise à cette époque (instant très ancien)
         * n'est pas encore datée et ne s'oublie pas. */
        if (e->used && e->t_dernier > -1e17 && t_s - e->t_dernier > 10.0 * TROU_SESSION_S) e->used = false;
        if (!e->used && !libre) libre = e;
    }
    /* Case prise tout de suite : deux signaux nouveaux de la même époque ne doivent pas la partager.
     * L'instant très ancien dit qu'il n'a encore jamais été émis. */
    if (libre) *libre = (suivi){.used = true, .sat = sat, .sig = sig, .t_dernier = -1e18};
    return libre;
}

static commun *commun_de(vp_session *s, gc_constellation sys, gc_signal sig)
{
    commun *libre = nullptr;
    for (size_t i = 0; i < MAX_COMMUNS; i++) {
        commun *c = &s->c[i];
        if (c->used && c->sys == sys && gc_signal_eq(c->sig, sig)) return c;
        if (!c->used && !libre) libre = c;
    }
    if (libre) *libre = (commun){.used = true, .sys = sys, .sig = sig};
    return libre;
}

/* Un signal de l'époque en cours d'émission. */
typedef struct {
    size_t i, q;     /* rang du satellite et du signal dans l'époque */
    suivi *e;
    bool comparable; /* émis à l'époque précédente dans la même série : sert à mesurer la part commune */
    double lambda;
    double d_phase_m, d_code_m; /* variation depuis l'émission précédente (m) */
    bool has_d_code;
} travail;

int vp_session_emettre(vp_session *s, const vp_niveau *niveau, size_t ancrage, int appui, double t_s, ge_epoch_obs *epoque,
                       vp_emission *bilan)
{
    if (!s || !epoque) return GC_ERR_NULL;
    vp_emission b = {.ancre_changee = s->has_ancre && s->ancre != ancrage};
    bool evenement = s->has_ancre && (s->ancre != ancrage || s->appui != appui);
    travail *w = malloc(MAX_TRAVAIL * sizeof *w);
    if (!w) return GC_ERR_NOMEM;
    size_t nw = 0;
    double dt_max = 1.0;

    /* 1. Niveau entier, décalages déjà tenus, continuité de chaque signal ; signaux sans niveau retirés. */
    size_t sats_gardes = 0;
    for (size_t i = 0; i < epoque->n_sats; i++) {
        ge_sat_obs *so = &epoque->sats[i];
        bool table = niveau && so->sat.sys != GC_GLONASS;
        size_t gardes = 0;
        for (size_t q = 0; q < so->n_signals; q++) {
            ge_obs_signal g = so->signals[q];
            if (g.has_phase) {
                suivi *e = suivi_de(s, so->sat, g.sig, t_s);
                bool connu = e && e->used && t_s - e->t_dernier <= TROU_SESSION_S;
                bool continu;
                uint32_t serie = 0;
                if (table) {
                    int64_t k;
                    if (!vp_niveau_de(niveau, ancrage, so->sat, g.sig, &k, &serie)) {
                        /* Niveau inconnu ou en désaccord : le signal n'est pas émis. */
                        b.retires++;
                        if (e) e->used = false;
                        continue;
                    }
                    g.phase -= (double)k;
                    const commun *c = commun_de(s, so->sat.sys, g.sig);
                    if (c) {
                        g.phase -= c->phase;
                        if (g.has_code) g.code -= c->code;
                    }
                    continu = connu && e->nivele && e->serie == serie;
                } else {
                    /* Sans table : la phase de l'ancre telle quelle ; tout change avec l'ancre, et un verrouillage
                     * qui recule, ou plus court que l'absence du signal, est un saut même sans drapeau (un MSM n'a pas
                     * de drapeau). À une époque d'écart, les paliers du MSM4 ne permettent que le contrôle du recul. */
                    double dt = connu ? t_s - e->t_dernier : 0.0;
                    bool rompu = connu && g.has_lock && ((e->has_verrou && g.lock_ms < e->verrou_ms) || (dt > 1.5 && (double)g.lock_ms < 900.0 * dt));
                    continu = connu && !e->nivele && !b.ancre_changee && !g.slip && !rompu;
                }
                if (e) {
                    e->has_verrou = g.has_lock;
                    e->verrou_ms = g.lock_ms;
                }
                double lambda = 0.0;
                bool has_l = gc_wavelength(so->sat.sys, g.sig.band, so->has_glo_channel, so->glo_channel, &lambda) == GC_OK && lambda > 0.0;
                if (e && nw < MAX_TRAVAIL) {
                    travail *x = &w[nw++];
                    *x = (travail){.i = sats_gardes, .q = gardes, .e = e, .lambda = lambda};
                    x->comparable = table && continu && has_l && e->has_phase;
                    if (x->comparable) {
                        x->d_phase_m = lambda * (g.phase - e->phase);
                        x->has_d_code = g.has_code && e->has_code;
                        x->d_code_m = x->has_d_code ? g.code - e->code : 0.0;
                        dt_max = fmax(dt_max, t_s - e->t_dernier);
                    }
                    /* Rangé en attendant la passe 3. */
                    e->nivele = table;
                    e->serie = serie;
                    if (!continu) e->t_debut = t_s;
                }
                g.slip = !continu;
            } else if (table && g.has_code) {
                const commun *c = commun_de(s, so->sat.sys, g.sig);
                if (c) g.code -= c->code;
            }
            so->signals[gardes++] = g;
        }
        so->n_signals = gardes;
        if (gardes == 0) {
            ge_sat_obs_free(so);
            /* Les signaux de ce satellite ne sont pas dans la liste de travail (tous retirés). */
            continue;
        }
        if (sats_gardes != i) {
            epoque->sats[sats_gardes] = *so;
            memset(so, 0, sizeof *so);
        }
        sats_gardes++;
    }
    epoque->n_sats = sats_gardes;

    /* 2. Part commune de chaque signal, par rapport au signal de référence de sa constellation (la
     * plus petite bande) : elle ne doit pas sauter d'une émission à la suivante. On la mesure sur
     * les signaux continus, satellite par satellite, en différence de variations : la géométrie et
     * l'horloge s'annulent, il reste le saut. À un changement d'ancre ou d'appui il est retiré
     * tel quel ; le reste du temps, seulement s'il dépasse le bruit. */
    for (int sys = 0; niveau && sys < GC_N_CONSTELLATIONS; sys++) {
        /* Signal de référence : le plus petit signal comparable de la constellation. */
        const travail *ref = nullptr;
        for (size_t a = 0; a < nw; a++) {
            const ge_sat_obs *so = &epoque->sats[w[a].i];
            if ((int)so->sat.sys != sys || !w[a].comparable) continue;
            if (!ref || gc_signal_cmp(so->signals[w[a].q].sig, epoque->sats[ref->i].signals[ref->q].sig) < 0) ref = &w[a];
        }
        if (!ref) continue;
        gc_signal sig0 = epoque->sats[ref->i].signals[ref->q].sig;
        double lambda0 = ref->lambda, v[MAX_TRAVAIL / 2], vc[MAX_TRAVAIL / 2];
        /* Écart entre l'horloge de la phase et celle du code, sur le signal de référence : retiré en
         * cycles entiers, et seulement aux changements (le bruit du code ne permet pas mieux). */
        size_t n = 0;
        for (size_t a = 0; a < nw && n < MAX_TRAVAIL / 2; a++) {
            const ge_sat_obs *so = &epoque->sats[w[a].i];
            if ((int)so->sat.sys != sys || !w[a].comparable || !w[a].has_d_code || !gc_signal_eq(so->signals[w[a].q].sig, sig0)) continue;
            v[n++] = w[a].d_phase_m - w[a].d_code_m;
        }
        double entiers = evenement && n >= 3 ? round(mediane(v, n) / lambda0) : 0.0;
        /* Chaque signal de la constellation. */
        for (size_t a = 0; a < nw; a++) {
            const ge_sat_obs *sa = &epoque->sats[w[a].i];
            if ((int)sa->sat.sys != sys) continue;
            gc_signal sig = sa->signals[w[a].q].sig;
            bool deja = false;
            for (size_t c = 0; c < a && !deja; c++)
                deja = (int)epoque->sats[w[c].i].sat.sys == sys && gc_signal_eq(epoque->sats[w[c].i].signals[w[c].q].sig, sig);
            if (deja) continue;
            bool est_ref = gc_signal_eq(sig, sig0);
            /* Saut de la part commune de ce signal contre la référence, même satellite. */
            size_t np = 0, nc = 0;
            for (size_t c = a; c < nw; c++) {
                const ge_sat_obs *sc = &epoque->sats[w[c].i];
                if ((int)sc->sat.sys != sys || !w[c].comparable || !gc_signal_eq(sc->signals[w[c].q].sig, sig)) continue;
                for (size_t r = 0; r < nw; r++) {
                    if (w[r].i != w[c].i || !w[r].comparable || !gc_signal_eq(sc->signals[w[r].q].sig, sig0)) continue;
                    if (np < MAX_TRAVAIL / 2) v[np++] = w[c].d_phase_m - w[r].d_phase_m;
                    if (w[c].has_d_code && w[r].has_d_code && nc < MAX_TRAVAIL / 2) vc[nc++] = w[c].d_code_m - w[r].d_code_m;
                    break;
                }
            }
            double saut_phase_m = !est_ref && np >= 3 ? mediane(v, np) : 0.0, saut_code_m = !est_ref && nc >= 3 ? mediane(vc, nc) : 0.0;
            bool agir_phase = evenement || fabs(saut_phase_m) > SAUT_COMMUN_PHASE_M * dt_max;
            bool agir_code = evenement || fabs(saut_code_m) > SAUT_COMMUN_CODE_M;
            double d_phase = (agir_phase ? saut_phase_m : 0.0) + entiers * lambda0, d_code = agir_code ? saut_code_m : 0.0;
            double lambda = w[a].lambda;
            if ((d_phase == 0.0 && d_code == 0.0) || !(lambda > 0.0)) continue;
            commun *cm = commun_de(s, (gc_constellation)sys, sig);
            if (!cm) continue;
            cm->phase += d_phase / lambda;
            cm->code += d_code;
            if (agir_phase && saut_phase_m != 0.0) {
                b.recalages++;
                b.recalage_max_m = fmax(b.recalage_max_m, fabs(saut_phase_m));
            }
            /* L'époque en cours reçoit le même retrait. */
            for (size_t i = 0; i < epoque->n_sats; i++) {
                ge_sat_obs *so = &epoque->sats[i];
                if ((int)so->sat.sys != sys) continue;
                for (size_t q = 0; q < so->n_signals; q++) {
                    if (!gc_signal_eq(so->signals[q].sig, sig)) continue;
                    if (so->signals[q].has_phase) so->signals[q].phase -= d_phase / lambda;
                    if (so->signals[q].has_code) so->signals[q].code -= d_code;
                }
            }
        }
    }

    /* 3. Drapeaux, temps de verrouillage de la session, et mémoire de ce qui est émis. */
    for (size_t a = 0; a < nw; a++) {
        ge_obs_signal *g = &epoque->sats[w[a].i].signals[w[a].q];
        suivi *e = w[a].e;
        e->used = true;
        e->t_dernier = t_s;
        e->has_phase = g->has_phase;
        e->phase = g->phase;
        e->has_code = g->has_code;
        e->code = g->code;
        g->has_lock = true;
        g->lock_ms = (uint64_t)fmax(0.0, (t_s - e->t_debut) * 1000.0);
        b.signaux++;
        if (g->slip)
            b.sauts++;
        else
            b.continus++;
    }
    free(w);
    s->has_ancre = true;
    s->ancre = ancrage;
    s->appui = appui;
    if (bilan) *bilan = b;
    return GC_OK;
}
