/* Biais connu du site d'une station témoin : carte par direction de satellite, apprise chaque
 * jour sur les jours précédents. Port de crates/gnss-vrs/src/biais_site.rs. */
#ifndef GV_BIAIS_SITE_H
#define GV_BIAIS_SITE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_time.h"

/* `ReglagesSite` (+ `Default`). */
typedef struct {
    size_t jours, min_jours, min_epoques;
    double case_az_deg, case_el_deg;
    size_t min_case;
    double max_plan_m, max_haut_m, saut_plan_m, saut_haut_m;
} gv_reglages_site;
void gv_reglages_site_default(gv_reglages_site *r);

/* `Case` et une entrée de la carte d'un jour (moyenne, nombre de mesures). */
typedef struct {
    int32_t az, el;
} gv_case;
typedef struct {
    gv_case c;
    double m;
    size_t n;
} gv_case_jour;

/* `JourSite` : `carte` allouée, triée par case. */
typedef struct {
    int64_t jour;
    size_t epoques;
    double enu_m[3];
    gv_case_jour *carte;
    size_t n_carte;
    bool appris;
} gv_jour_site;
void gv_jour_site_free(gv_jour_site *j);
void gv_jours_free(gv_jour_site *v, size_t n);

/* `EtatSite`. */
typedef enum { GV_SITE_CONNU = 0, GV_SITE_APPRENTISSAGE = 1, GV_SITE_TROP_GRAND = 2 } gv_etat_site_kind;
typedef struct {
    gv_etat_site_kind kind;
    double enu_m[3];         /* Connu, TropGrand */
    size_t cases, jours;     /* Connu (jours : aussi Apprentissage) */
    int64_t premier, dernier; /* Connu */
    size_t requis;           /* Apprentissage */
} gv_etat_site;
bool gv_etat_site_connu(const gv_etat_site *e);
/* `texte()` : chaîne allouée. */
[[nodiscard]] int gv_etat_site_texte(const gv_etat_site *e, ge_string *out);

/* `Fermeture` : `jour` et `changement` possédés (gv_fermeture_free). */
typedef struct {
    gv_jour_site jour;
    bool has_reste;
    double reste_m[3];
    bool has_changement;
    ge_string changement;
    gv_etat_site etat;
} gv_fermeture;
void gv_fermeture_free(gv_fermeture *f);

/* `Mesure` : constellation (point de code de la lettre), azimut, élévation (degrés), erreur (m). */
typedef struct {
    uint32_t systeme;
    double az_deg, el_deg, e_m;
} gv_mesure_site;

/* `BiaisSite` : structure opaque. */
typedef struct gv_biais_site gv_biais_site;
/* `BiaisSite::new` : l'historique est recopié (n jours). GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_biais_site_new(const gv_reglages_site *r, const gv_jour_site *historique, size_t n,
                                    gv_biais_site **out);
void gv_biais_site_free(gv_biais_site *b);
gv_etat_site gv_biais_site_etat(const gv_biais_site *b);
const gv_reglages_site *gv_biais_site_reglages(const gv_biais_site *b);
/* `historique()` : emprunté, valable jusqu'à la prochaine modification. */
const gv_jour_site *gv_biais_site_historique(const gv_biais_site *b, size_t *n);
gv_case gv_biais_site_case(const gv_biais_site *b, double az_deg, double el_deg);
double gv_biais_site_corriger(const gv_biais_site *b, const gv_mesure_site *m);
/* `noter` : *has_fermeture vrai si l'époque ferme le jour précédent (alors *f à libérer). */
[[nodiscard]] int gv_biais_site_noter(gv_biais_site *b, ge_epoch t, const gv_mesure_site *mesures, size_t n,
                                      const double brut[3], const double reste[3], bool *has_fermeture, gv_fermeture *f);
/* `fermer`. */
[[nodiscard]] int gv_biais_site_fermer(gv_biais_site *b, bool *has_fermeture, gv_fermeture *f);

/* `jour_de`, `aaaa_jjj`, `lire_jour`. */
int64_t gv_jour_de(ge_epoch t);
[[nodiscard]] int gv_aaaa_jjj(int64_t jour, ge_string *out);
/* GC_OK (*jour) ou GC_NONE. */
[[nodiscard]] int gv_lire_jour(const char *s, size_t n, int64_t *jour);
/* `lire_historique` : jours alloués (gv_jours_free). */
[[nodiscard]] int gv_lire_historique(const char *texte, size_t n, gv_jour_site **out, size_t *nj);
/* `ecrire_historique`. */
[[nodiscard]] int gv_ecrire_historique(const gv_jour_site *jours, size_t n, ge_string *out);

#endif
