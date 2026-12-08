/*
 * Essais du contrôle croisé sur des flux fabriqués par le simulateur du moteur : même antenne
 * (ligne de base nulle, verdict conforme), récepteur décalé (1 m, puis 3 cm), saut de cycle non
 * signalé, bande affaiblie, même récepteur lu deux fois, GLONASS, découpage des lectures, octets
 * parasites. CR_COURT=1 : durées réduites (valgrind).
 */
#include <math.h>
#include <string.h>

#include "controle_recepteurs/cr_controle.h"
#include "gnss_engine/ge_models.h"
#include "t_commun.h"

static double DUREE = 1200.0;

typedef struct {
    cr_resultat r;
    cr_verdict v;
    cr_octets o[CR_MAX_RECEPTEURS];
} cas;

static void cas_liberer(cas *c)
{
    cr_resultat_liberer(&c->r);
    cr_verdict_liberer(&c->v);
    for (size_t i = 0; i < CR_MAX_RECEPTEURS; i++) cr_octets_liberer(&c->o[i]);
}

static const char *NOMS[] = {"R1", "R2", "R3", "R4"};

/* Analyse des flux fabriqués (ordre[i] : flux lu comme récepteur i ; pas : octets par lecture). */
static int analyser(cas *c, size_t n, const size_t *ordre, size_t pas, const cr_seuils *s)
{
    cr_memoire m[CR_MAX_RECEPTEURS];
    cr_source src[CR_MAX_RECEPTEURS];
    for (size_t i = 0; i < n; i++) {
        size_t k = ordre ? ordre[i] : i;
        m[i] = (cr_memoire){c->o[k].b, c->o[k].n, 0, pas};
        src[i] = (cr_source){cr_lire_memoire, &m[i], NOMS[i]};
    }
    int rc = cr_analyser(src, n, ge_epoch_from_utc(2026, 10, 31, 12, 0, 0.0), s, &c->r);
    if (rc != GC_OK) return rc;
    return cr_conclure(&c->r, s, &c->v);
}

static int jouer(cas *c, const cr_fab_config *f, const cr_seuils *s)
{
    memset(c, 0, sizeof *c);
    int rc = cr_fabriquer(f, c->o);
    return rc == GC_OK ? analyser(c, f->n, nullptr, 0, s) : rc;
}

static const cr_critere *critere(const cr_verdict *v, const char *quoi, const char *qui)
{
    for (size_t i = 0; i < v->n; i++)
        if (!strcmp(v->c[i].quoi, quoi) && !strcmp(v->c[i].qui, qui)) return &v->c[i];
    return nullptr;
}

static bool tenu(const cr_verdict *v, const char *quoi, const char *qui)
{
    const cr_critere *c = critere(v, quoi, qui);
    return c && c->evalue && c->ok;
}

static bool paire_conforme(const cr_verdict *v, const char *qui)
{
    size_t n = 0;
    for (size_t i = 0; i < v->n; i++)
        if (!strcmp(v->c[i].qui, qui)) {
            n++;
            if (!v->c[i].ok) return false;
        }
    return n > 0;
}

static void base(cr_fab_config *f, size_t n)
{
    cr_fab_config_defaut(f, n);
    f->duree_s = DUREE;
}

static void essai_meme_antenne(const cr_seuils *s)
{
    cr_fab_config f;
    base(&f, 3);
    cas c;
    VERIFIE(jouer(&c, &f, s) == GC_OK);
    VERIFIE(c.r.epoques_communes + 1 >= (uint64_t)DUREE);
    VERIFIE(c.v.conclu && c.v.conforme);
    for (size_t k = 0; k < c.r.n_paires; k++) {
        const cr_paire *p = &c.r.p[k];
        double enu[3], sg[3];
        VERIFIE(cr_ligne_code(p, c.r.reference, enu, sg) && ge_norm(enu) < 0.05);
        VERIFIE(cr_ligne_phase(p, c.r.reference, enu, sg) && ge_norm(enu) < 0.002);
        VERIFIE(cr_stat_rms(&p->dd_phase) < 0.007); /* bruit de phase du simulateur : 2 mm par récepteur */
        VERIFIE(cr_stat_rms(&p->dd_code) < 1.0);
        VERIFIE(p->sauts == 0 && p->tests_saut > 1000);
        VERIFIE(p->horloge_max_s > 100e-6); /* les horloges diffèrent : la correction joue */
        VERIFIE(p->avec_correction > 0);
    }
    for (size_t i = 0; i < 3; i++) {
        VERIFIE(c.r.r[i].has_annonce && c.r.r[i].has_materiel && c.r.r[i].has_spp_mediane);
        VERIFIE(c.r.r[i].constat_meme == 0 && c.r.r[i].constat_bande == 0 && c.r.r[i].constat_manquants == 0);
        VERIFIE(c.r.r[i].crc_faux == 0 && c.r.r[i].hors_ordre == 0);
    }
    VERIFIE(c.r.instantanes >= (uint64_t)(DUREE / 60.0) - 1);
    char *t = nullptr, *j = nullptr;
    VERIFIE(cr_texte(&c.r, s, &c.v, &t) == GC_OK && strstr(t, "CONFORME"));
    VERIFIE(cr_json(&c.r, s, &c.v, &j) == GC_OK && strstr(j, "\"conforme\":true"));
    free(t);
    free(j);
    cas_liberer(&c);
}

static void essai_decale(const cr_seuils *s, double h, const char *critere_attendu)
{
    cr_fab_config f;
    base(&f, 3);
    f.r[1].decalage_enu[2] = h;
    cas c;
    VERIFIE(jouer(&c, &f, s) == GC_OK);
    VERIFIE(c.v.conclu && !c.v.conforme);
    VERIFIE(!tenu(&c.v, critere_attendu, "R1 / R2"));
    VERIFIE(!tenu(&c.v, critere_attendu, "R2 / R3"));
    VERIFIE(paire_conforme(&c.v, "R1 / R3"));
    double enu[3], sg[3];
    const cr_paire *p12 = &c.r.p[0];
    if (h > 0.5) {
        VERIFIE(cr_ligne_code(p12, c.r.reference, enu, sg) && fabs(enu[2] - h) < 0.1 && fabs(enu[0]) < 0.1 &&
                fabs(enu[1]) < 0.1);
    } else {
        VERIFIE(cr_ligne_phase(p12, c.r.reference, enu, sg) && fabs(enu[2] - h) < 0.01);
        VERIFIE(cr_stat_rms(&p12->dd_phase) > 0.007);
    }
    cas_liberer(&c);
}

static void essai_saut(const cr_seuils *s)
{
    cr_fab_config f;
    base(&f, 3);
    /* Un cycle de plus sur la phase de quelques satellites GPS du 3e récepteur, sans le signaler. */
    for (uint8_t prn = 1; prn <= 8; prn++)
        f.sauts[f.n_sauts++] = (cr_fab_saut){2, gc_sat_new(GC_GPS, prn), DUREE / 2.0, 1};
    cas c;
    VERIFIE(jouer(&c, &f, s) == GC_OK);
    VERIFIE(c.r.p[0].sauts == 0);                  /* R1 / R2 */
    VERIFIE(c.r.p[1].sauts > 0 && c.r.p[2].sauts > 0); /* R1 / R3, R2 / R3 */
    VERIFIE(c.r.p[1].n_evenements > 0 && fabs(fabs(c.r.p[1].evenements[0].cycles) - 1.0) < 0.1);
    VERIFIE(fabs(c.r.p[1].evenements[0].t_s - DUREE / 2.0) < 1.5);
    VERIFIE(c.r.r[2].sauts_annonces == 0); /* le récepteur ne l'a pas signalé */
    cas_liberer(&c);
}

static void essai_affaibli(const cr_seuils *s)
{
    cr_fab_config f;
    base(&f, 3);
    f.r[1].bande_affaiblie = 2;
    f.r[1].affaiblissement_db = 8.0;
    cas c;
    VERIFIE(jouer(&c, &f, s) == GC_OK);
    VERIFIE(c.r.r[1].constat_bande > 0 && c.r.r[0].constat_bande == 0 && c.r.r[2].constat_bande == 0);
    VERIFIE(!tenu(&c.v, "cn0_ecart_db", "R1 / R2") && !tenu(&c.v, "constats_bande_affaiblie", "R2"));
    VERIFIE(tenu(&c.v, "cn0_ecart_db", "R1 / R3"));
    VERIFIE(!c.v.conforme);
    cas_liberer(&c);
}

static void essai_meme_recepteur(const cr_seuils *s)
{
    cr_fab_config f;
    base(&f, 2);
    cas c;
    memset(&c, 0, sizeof c);
    VERIFIE(cr_fabriquer(&f, c.o) == GC_OK);
    size_t ordre[2] = {0, 0};
    VERIFIE(analyser(&c, 2, ordre, 0, s) == GC_OK);
    VERIFIE(c.r.r[1].constat_meme > 0);
    VERIFIE(!tenu(&c.v, "constats_meme_recepteur", "R2"));
    VERIFIE(cr_stat_rms(&c.r.p[0].dd_phase) < 1e-9 && c.r.p[0].sauts == 0);
    cas_liberer(&c);
}

static void essai_quatre_glonass(const cr_seuils *s)
{
    cr_fab_config f;
    base(&f, 4);
    f.glonass = true;
    cas c;
    VERIFIE(jouer(&c, &f, s) == GC_OK);
    VERIFIE(c.r.n_paires == 6 && c.v.conclu && c.v.conforme);
    VERIFIE(c.r.r[3].sats_systeme[GC_GLONASS] > 0);
    for (size_t k = 0; k < 6; k++) {
        VERIFIE(c.r.p[k].sauts == 0);
        for (size_t i = 0; i < c.r.p[k].dd_phase.n; i++) VERIFIE(c.r.p[k].dd_phase.v[i].cle[0] != 'R');
    }
    cas_liberer(&c);
}

/* Lectures octet par octet ou par blocs : mêmes résultats ; octets parasites : comptés, sans effet. */
static void essai_decoupage(const cr_seuils *s)
{
    cr_fab_config f;
    base(&f, 2);
    f.duree_s = 120.0;
    cas a, b;
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    VERIFIE(cr_fabriquer(&f, a.o) == GC_OK && cr_fabriquer(&f, b.o) == GC_OK);
    VERIFIE(analyser(&a, 2, nullptr, 0, s) == GC_OK);
    VERIFIE(analyser(&b, 2, nullptr, 1, s) == GC_OK);
    VERIFIE(a.r.epoques_communes == b.r.epoques_communes && a.r.p[0].tests_saut == b.r.p[0].tests_saut);
    VERIFIE(cr_stat_rms(&a.r.p[0].dd_phase) == cr_stat_rms(&b.r.p[0].dd_phase));
    VERIFIE(cr_stat_rms(&a.r.p[0].dd_code) == cr_stat_rms(&b.r.p[0].dd_code));
    cas_liberer(&b);
    /* Parasites : 0xD3 et octets quelconques au milieu du flux 2. */
    memset(&b, 0, sizeof b);
    VERIFIE(cr_fabriquer(&f, b.o) == GC_OK);
    size_t m = b.o[1].n / 2, k = 300;
    uint8_t *x = malloc(b.o[1].n + k);
    VERIFIE(x != nullptr);
    if (x) {
        memcpy(x, b.o[1].b, m);
        for (size_t i = 0; i < k; i++) x[m + i] = (uint8_t)(i % 7 == 0 ? 0xD3 : i * 37u);
        memcpy(x + m + k, b.o[1].b + m, b.o[1].n - m);
        free(b.o[1].b);
        b.o[1].b = x;
        b.o[1].n += k;
        b.o[1].cap = b.o[1].n;
        VERIFIE(analyser(&b, 2, nullptr, 4096, s) == GC_OK);
        VERIFIE(b.r.r[1].octets_ecartes > 0);
        VERIFIE(b.r.epoques_communes + 2 >= a.r.epoques_communes);
        VERIFIE(cr_stat_rms(&b.r.p[0].dd_phase) < 0.007);
    }
    cas_liberer(&a);
    cas_liberer(&b);
}

static void essai_bornes(const cr_seuils *s)
{
    cr_source src[5] = {0};
    cr_resultat r;
    VERIFIE(cr_analyser(src, 1, ge_epoch_from_utc(2026, 1, 1, 0, 0, 0.0), s, &r) == GC_ERR_ARG);
    VERIFIE(cr_analyser(src, 5, ge_epoch_from_utc(2026, 1, 1, 0, 0, 0.0), s, &r) == GC_ERR_ARG);
    VERIFIE(cr_analyser(src, 2, ge_epoch_from_utc(2026, 1, 1, 0, 0, 0.0), s, &r) == GC_ERR_NULL);
    /* Flux vides : rien de commun, non concluant. */
    cr_memoire m[2] = {{nullptr, 0, 0, 0}, {nullptr, 0, 0, 0}};
    cr_source v[2] = {{cr_lire_memoire, &m[0], "a"}, {cr_lire_memoire, &m[1], "b"}};
    VERIFIE(cr_analyser(v, 2, ge_epoch_from_utc(2026, 1, 1, 0, 0, 0.0), s, &r) == GC_OK);
    cr_verdict vd;
    VERIFIE(cr_conclure(&r, s, &vd) == GC_OK && !vd.conclu && !vd.conforme);
    char *t = nullptr, *j = nullptr;
    VERIFIE(cr_texte(&r, s, &vd, &t) == GC_OK && strstr(t, "NON CONCLUANT"));
    VERIFIE(cr_json(&r, s, &vd, &j) == GC_OK);
    free(t);
    free(j);
    cr_verdict_liberer(&vd);
    cr_resultat_liberer(&r);
    cr_fab_config f;
    cr_fab_config_defaut(&f, 1);
    cr_octets o[CR_MAX_RECEPTEURS];
    VERIFIE(cr_fabriquer(&f, o) == GC_ERR_ARG);
}

int main(void)
{
    const char *court = getenv("CR_COURT");
    cr_seuils s;
    cr_seuils_defaut(&s);
    if (court && *court) {
        DUREE = 300.0;
        s.epoques_min = 200.0;
    }
    essai_bornes(&s);
    essai_meme_antenne(&s);
    essai_decale(&s, 1.0, "ligne_code_m");
    essai_decale(&s, 0.03, "ligne_phase_m");
    essai_saut(&s);
    essai_affaibli(&s);
    essai_meme_recepteur(&s);
    essai_quatre_glonass(&s);
    essai_decoupage(&s);
    BILAN("t_controle");
}
