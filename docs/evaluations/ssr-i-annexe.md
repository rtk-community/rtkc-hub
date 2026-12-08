# Annexe de l'évaluation de ssr-i : programmes de reproduction et cibles de fuzz

Annexe de `docs/evaluations/ssr-i.md`. **Texte seulement** : ces programmes ne sont pas compilés par le dépôt, et aucun fichier de ssr-i n'est importé ici. Ils ont été écrits pour l'évaluation (07/12/2026) et ne contiennent aucun code de ssr-i : ils n'appellent que ses fonctions publiques (`include/ssr.h`). Licence AGPL-3.0-or-later.

## Pour les rejouer (hors du dépôt, sur une copie de ssr-i)

Copier chaque bloc dans un fichier du même nom, dans un dossier à part, puis, avec `SRC` = dossier de ssr-i :

```bash
gcc-14 -std=c23 -g -fsanitize=address,undefined -I$SRC/include -I$SRC/src t1.c $SRC/src/*.c -lm -o t1 && ./t1
```

```bash
clang-18 -std=c23 -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -I$SRC/include -I$SRC/src fz_ssrt.c $SRC/src/*.c -lm -o fz_ssrt && ./fz_ssrt -max_total_time=60 -max_len=4096 corpus graines
```

| Fichier | Défauts de la note |
|---|---|
| `t1.c` | C2 (menace NaN ou infinie), C3 (horloge, phase, vTEC NaN) |
| `t2.c` | C6 (`nb_biais` 161), C7 (cascade), C8 (relief NaN), C9 (vent NaN, astre infini) |
| `t3.c` | C1 (entiers gardés après changement de référence), C4 (filtre bloqué après une phase NaN) |
| `t4.c` | C5 (voies larges d'un satellite menacé) |
| `sonde.c` | L1 à L4 (lecteur SSRT/1) |
| `fz_ssrt.c`, `fz_krig.c` | cibles libFuzzer, 60 s chacune |

Sorties constatées (ASan et UBSan actifs) : voir le § 2 de la note.

## Fichier trouvé par le fuzz (défaut L1)

```
SSRT/1
datum 2020 GPS_L1 GPS_L2 GPS_L1
noyau 50000 0.15
base 421 800000 800000 0. 0.004
base 4200012 200000 4800000 0.01 0.004
base 4200013 200000 4800000 0.01 0.004
base 4200014 200000 4800000 0.01 0.004
base 4200015 200000 4800000 0.01 0.004
base 4200016 200000  200000 4800777777777777777777777777777777777777777777777777777000 0.01 0.004
base 4200011 200000 4800000 0.01 0.004
base 4200012 200000 4800000 0.01 0.004
base 4200013 200000 4800000 0.01 0.004
base 4200014 200000 4800000 0.01 0.004
base 4200015 200000 4800000 0.01 0.004
base 4200016 200000 4800000 0.01 0.004
base 4200017 200000 4800000 0.01 0.004
```

## Programmes de reproduction

### `scene.h`

```c
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ssr.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void vers_ecef(double la, double lo, double h, double e[3]) {
    double a = 6378137.0, f = 1.0 / 298.257223563, e2 = f * (2.0 - f);
    double sl = sin(la), cl = cos(la), so = sin(lo), co = cos(lo);
    double r = a / sqrt(1.0 - e2 * sl * sl);
    e[0] = (r + h) * cl * co; e[1] = (r + h) * cl * so; e[2] = (r * (1.0 - e2) + h) * sl;
}
static void en_ciel(const double u[3], double la, double lo, double el, double az, double p, double s[3]) {
    double sl = sin(la), cl = cos(la), so = sin(lo), co = cos(lo);
    double est[3] = {-so, co, 0.0}, nord[3] = {-sl * co, -sl * so, cl}, haut[3] = {cl * co, cl * so, sl};
    double e = p * cos(el) * sin(az), n = p * cos(el) * cos(az), up = p * sin(el);
    for (int i = 0; i < 3; ++i) s[i] = u[i] + est[i] * e + nord[i] * n + haut[i] * up;
}
static void scene_gps(SsrFlux *flux, SsrObservation *obs, double u[3], const int *amb, size_t nb) {
    memset(flux, 0, sizeof *flux); memset(obs, 0, nb * sizeof *obs);
    double la = 48.8 * SSR_PI / 180.0, lo = 2.3 * SSR_PI / 180.0;
    vers_ecef(la, lo, 150.0, u);
    flux->datum.horloge_a = SSR_GPS_L1; flux->datum.horloge_b = SSR_GPS_L2; flux->datum.iono = SSR_GPS_L1;
    flux->datum.itrf = 2020; flux->epoque_s = 1000.0; flux->nb_satellites = nb;
    double els[5] = {75, 55, 40, 32, 20}, azs[5] = {15, 90, 170, 250, 320};
    double lambda = ssr_longueur_onde_m(SSR_GPS_L1);
    for (size_t i = 0; i < nb; ++i) {
        double el = els[i] * SSR_PI / 180.0, az = azs[i] * SSR_PI / 180.0;
        en_ciel(u, la, lo, el, az, 22000000.0, flux->satellites[i].orbite.position_m);
        flux->satellites[i].iono.seuil_menace = 0.5;
        flux->satellites[i].nb_biais = 1;
        flux->satellites[i].biais[0].signal = SSR_GPS_L1;
        double p = 0.0;
        if (ssr_portee_m(u, flux->satellites[i].orbite.position_m, NULL, &p, NULL) != SSR_OK) abort();
        obs[i].indice_satellite = i; obs[i].signal = SSR_GPS_L1; obs[i].elevation_rad = el; obs[i].azimut_rad = az;
        obs[i].sigma_mesure_m = 0.002; obs[i].phase_m = p + lambda * (double)amb[i];
    }
}
enum { NS = 5, NBD = 4, NOBS = 20 };
static void scene_gal(SsrFlux *flux, SsrObservation *obs, double u[3]) {
    const SsrSignal bandes[NBD] = {SSR_GAL_E1, SSR_GAL_E6, SSR_GAL_E5B, SSR_GAL_E5A};
    const int ent[NBD] = {10, 20, 30, 34};
    const double els[NS] = {78, 64, 52, 44, 36}, azs[NS] = {20, 95, 170, 245, 320};
    double la = 48.8 * SSR_PI / 180.0, lo = 2.3 * SSR_PI / 180.0;
    memset(flux, 0, sizeof *flux); memset(obs, 0, NOBS * sizeof *obs);
    vers_ecef(la, lo, 150.0, u);
    flux->datum.horloge_a = SSR_GPS_L1; flux->datum.horloge_b = SSR_GPS_L2; flux->datum.iono = SSR_GPS_L1;
    flux->datum.itrf = 2020; flux->epoque_s = 1000.0; flux->nb_satellites = NS;
    for (size_t s = 0; s < NS; ++s) {
        double el = els[s] * SSR_PI / 180.0, az = azs[s] * SSR_PI / 180.0;
        en_ciel(u, la, lo, el, az, 23000000.0, flux->satellites[s].orbite.position_m);
        flux->satellites[s].constellation = SSR_CONST_GALILEO;
        flux->satellites[s].iono.seuil_menace = 0.5;
        flux->satellites[s].nb_biais = NBD;
        double p = 0.0;
        if (ssr_portee_m(u, flux->satellites[s].orbite.position_m, NULL, &p, NULL) != SSR_OK) abort();
        for (size_t b = 0; b < NBD; ++b) {
            size_t i = s * NBD + b;
            int a = (s == 0) ? 0 : ent[b] * (int)s;
            flux->satellites[s].biais[b].signal = bandes[b];
            obs[i].indice_satellite = s; obs[i].signal = bandes[b]; obs[i].elevation_rad = el; obs[i].azimut_rad = az;
            obs[i].sigma_mesure_m = 0.001; obs[i].phase_m = p + ssr_longueur_onde_m(bandes[b]) * (double)a;
        }
    }
}
```

### `t1.c`

```c
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "scene.h"
int main(void) {
    /* T1 menace NaN / inf */
    SsrDatum d = {SSR_GPS_L1, SSR_GPS_L2, SSR_GPS_L1, 2020};
    SsrIono io; memset(&io, 0, sizeof io);
    io.seuil_menace = 0.5;
    double r, s; bool fx;
    io.indice_menace = NAN;
    SsrStatut st = ssr_iono_retard_m(&d, &io, SSR_GPS_L1, 0.8, 0.0, &r, &s, &fx);
    printf("T1a indice NaN: statut %d fixer_autorise %d sigma %g\n", st, fx, s);
    io.indice_menace = INFINITY;
    st = ssr_iono_retard_m(&d, &io, SSR_GPS_L1, 0.8, 0.0, &r, &s, &fx);
    printf("T1b indice +inf: statut %d fixer_autorise %d sigma %g\n", st, fx, s);
    io.indice_menace = 0.0; io.couches[0].vtec_tecu.valeur = NAN; io.couches[0].hauteur_m = 350e3;
    st = ssr_iono_retard_m(&d, &io, SSR_GPS_L1, 0.8, 0.0, &r, &s, &fx);
    printf("T1c vtec NaN: statut %d retard %g fixer %d\n", st, r, fx);

    /* T2 utilisateur: satellite 4 menace NaN */
    const int amb[5] = {10, 22, 35, 48, 61};
    SsrFlux f; SsrObservation o[5]; double u[3];
    scene_gps(&f, o, u, amb, 5);
    SsrReglage rg; ssr_reglage_defaut(&rg); rg.sigma_position_priori_m = 0.01;
    SsrSolution sol;
    f.satellites[4].iono.indice_menace = 0.95;
    st = ssr_utilisateur_resoudre(&f, o, 5, u, 1000.0, &rg, &sol);
    printf("T2 indice 0.95: statut %d decision sat4 %d (2=MENACE)\n", st, sol.decisions[4].decision);
    f.satellites[4].iono.indice_menace = NAN;
    st = ssr_utilisateur_resoudre(&f, o, 5, u, 1000.0, &rg, &sol);
    printf("T2 indice NaN : statut %d decision sat4 %d (0=FIXE) nb_fixes %zu\n", st, sol.decisions[4].decision, sol.nb_fixes);

    /* T3 NaN horloge d'un satellite -> SSR_OK, position NaN */
    scene_gps(&f, o, u, amb, 5);
    f.satellites[3].horloge.biais_m.valeur = NAN;
    st = ssr_utilisateur_resoudre(&f, o, 5, u, 1000.0, &rg, &sol);
    printf("T3 horloge NaN: statut %d pos %g %g %g sigma_h %g PL_h %g service %d\n", st, sol.position_m[0],
        sol.position_m[1], sol.position_m[2], sol.sigma_horizontal_m, sol.niveau_protection_h_m, ssr_service_equivalent(&sol));
    scene_gps(&f, o, u, amb, 5);
    o[2].phase_m = NAN;
    st = ssr_utilisateur_resoudre(&f, o, 5, u, 1000.0, &rg, &sol);
    printf("T3 phase NaN  : statut %d pos %g sigma_h %g\n", st, sol.position_m[0], sol.sigma_horizontal_m);
    /* Galileo 4 bandes, NaN sur un satellite: voies larges des autres -> service ? */
    SsrFlux g; SsrObservation og[NOBS];
    for (double pr = 0.01; pr <= 1.01; pr *= 3) {
        scene_gal(&g, og, u);
        g.satellites[4].horloge.biais_m.valeur = NAN;
        rg.sigma_position_priori_m = pr;
        st = ssr_utilisateur_resoudre(&g, og, NOBS, u, 1000.0, &rg, &sol);
        printf("T3 gal NaN priori %g: statut %d pos %g sigma_h %g voies_larges %zu fixes %zu service %d\n", pr, st,
            sol.position_m[0], sol.sigma_horizontal_m, sol.nb_voies_larges, sol.nb_fixes, ssr_service_equivalent(&sol));
    }
    return 0;
}
```

### `t2.c`

```c
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "scene.h"
int main(int argc, char **argv) {
    (void)argv;
    /* T5 cascade: aucune paire utile -> phases[0],[1] inutilisables servent */
    SsrPhaseBande ph[4]; memset(ph, 0, sizeof ph);
    ph[0].signal = SSR_GPS_L1; ph[0].utilisable = false; ph[0].sigma_m = 0.001; ph[0].phase_reduite_m = 0.0;
    ph[1].signal = SSR_GPS_L2; ph[1].utilisable = false; ph[1].sigma_m = 0.001; ph[1].phase_reduite_m = 0.0;
    ph[2].signal = SSR_GPS_L5; ph[2].utilisable = true; ph[2].sigma_m = 0.001;
    ph[3].signal = SSR_GAL_E5A; ph[3].utilisable = true; ph[3].sigma_m = 0.001;
    SsrCascade c;
    SsrStatut st = ssr_cascade_evaluer(ph, 4, 0.0, 0.0, 4.0, &c);
    printf("T5 cascade: statut %d ewl porte %d (0=FIXEE) haut %s bas %s\n", st, c.ewl.porte, ssr_nom_signal(c.ewl.signal_haut),
        ssr_nom_signal(c.ewl.signal_bas));
    /* T6 lien relief NaN */
    SsrSituation si; ssr_situation_defaut(&si);
    si.distance_base_min_m = 5000; si.distance_cote_m = 100000; si.sigma_iono_m = 0.01; si.nb_satellites = 10;
    si.flux_disponible = true; si.nb_bases_pres = 3; si.longueur_correlation_m = 50000;
    SsrConsigneLien cl;
    si.relief = 1.0; st = ssr_lien_choisir(&si, &cl);
    printf("T6 relief 1.0: lien %d absolu %d\n", cl.lien, cl.absolu_possible);
    si.relief = NAN; st = ssr_lien_choisir(&si, &cl);
    printf("T6 relief NaN: lien %d absolu %d masque %g\n", cl.lien, cl.absolu_possible, cl.masque_elevation_rad);
    /* T8 orbite valeur inf */
    SsrOrbite ob; memset(&ob, 0, sizeof ob);
    ob.position_m[0] = 26e6; ob.vitesse_m_s[1] = 3900; ob.radial_m.valeur = INFINITY; ob.radial_m.sigma = 0.01;
    double u[3] = {6378137, 0, 0}, pc[3], sg;
    st = ssr_orbite_corriger(&ob, u, 0.0, pc, &sg);
    printf("T8 orbite radial inf: statut %d pos %g sigma %g\n", st, pc[0], sg);
    /* T9 geodesie */
    SsrApportGeodesie ap; memset(&ap, 0, sizeof ap); ap.elevation_rad = 0.5; ap.frequence_hz = 1.5e9; ap.vent_cycles = NAN;
    double corr; st = ssr_geodesie_metres(&ap, &corr);
    printf("T9 vent NaN: statut %d correction %g\n", st, corr);
    double sol_[3] = {INFINITY, 0, 0}, dep[3];
    st = ssr_maree_solide_m(u, sol_, NULL, dep);
    printf("T9 soleil inf: statut %d dep %g %g %g\n", st, dep[0], dep[1], dep[2]);
    /* T4 reseau_ecrire_biais nb_biais hors borne */
    SsrProduitReseau *p = calloc(1, sizeof *p);
    SsrFlux f; memset(&f, 0, sizeof f); f.nb_satellites = 1; f.satellites[0].nb_biais = 1;
    p->nb_biais = (argc > 1) ? 100000 : SSR_RESEAU_INCONNUES_MAX + 1;
    st = ssr_reseau_ecrire_biais(&f, p);
    printf("T4 ecrire_biais nb_biais %zu: statut %d\n", p->nb_biais, st);
    free(p);
    return 0;
}
```

### `t3.c`

```c
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "scene.h"
static void montrer(const char *t, SsrStatut st, const SsrSolution *s, const int *amb, int ref) {
    printf("%s statut %d ref %zu fixes %zu\n", t, st, s->indice_reference, s->nb_fixes);
    for (int i = 0; i < 5; ++i)
        printf("  sat%d dec %d flott %.3f sig %.3f ent %d vrai %d\n", i, s->decisions[i].decision,
            s->decisions[i].ambiguite_flottante, s->decisions[i].sigma_cycles, s->decisions[i].ambiguite_entiere, amb[i] - amb[ref]);
}
int main(void) {
    const int amb[5] = {10, 22, 35, 48, 61};
    SsrFlux f; SsrObservation o[5]; double u[3];
    scene_gps(&f, o, u, amb, 5);
    SsrReglage rg; ssr_reglage_defaut(&rg); rg.sigma_position_priori_m = 0.01;
    SsrMarcheFiltre m; ssr_marche_defaut(&m);
    SsrBilanFiltre b; SsrSolution s;
    SsrFiltre *fl = ssr_filtre_creer();
    SsrStatut st = ssr_filtre_epoque(fl, &f, o, 5, u, 1000.0, &rg, &m, &b, &s);
    montrer("T7 epoque1", st, &s, amb, 0);
    /* le satellite de reference perd son biais : nouvelle reference = sat1 */
    f.satellites[0].nb_biais = 0;
    rg.sigma_position_priori_m = 30.0;
    st = ssr_filtre_epoque(fl, &f, o, 5, u, 1001.0, &rg, &m, &b, &s);
    montrer("T7 epoque2", st, &s, amb, 1);
    double dx = s.position_m[0] - u[0], dy = s.position_m[1] - u[1], dz = s.position_m[2] - u[2];
    printf("  erreur position %.3f m, sigma_h %.4f, solution_fixe %d\n", sqrt(dx*dx+dy*dy+dz*dz), s.sigma_horizontal_m, s.solution_fixe);
    /* comparaison sans filtre */
    st = ssr_utilisateur_resoudre(&f, o, 5, u, 1001.0, &rg, &s);
    printf("T7 sans memoire: statut %d fixes %zu\n", st, s.nb_fixes);
    ssr_filtre_detruire(fl);

    /* T10 empoisonnement du filtre par une phase NaN */
    scene_gps(&f, o, u, amb, 5);
    rg.sigma_position_priori_m = 0.01;
    fl = ssr_filtre_creer();
    st = ssr_filtre_epoque(fl, &f, o, 5, u, 1000.0, &rg, &m, &b, &s);
    printf("T10 e1 statut %d\n", st);
    double ph = o[2].phase_m; o[2].phase_m = NAN;
    st = ssr_filtre_epoque(fl, &f, o, 5, u, 1001.0, &rg, &m, &b, &s);
    printf("T10 e2 (phase NaN) statut %d pos %g sauts %zu\n", st, s.position_m[0], b.nb_sauts);
    o[2].phase_m = ph;
    for (int e = 2; e < 6; ++e) {
        st = ssr_filtre_epoque(fl, &f, o, 5, u, 1000.0 + e, &rg, &m, &b, &s);
        printf("T10 e%d (mesures saines) statut %d\n", e + 1, st);
    }
    ssr_filtre_detruire(fl);
    return 0;
}
```

### `t4.c`

```c
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "scene.h"
int main(void) {
    SsrFlux g; SsrObservation og[NOBS]; double u[3]; SsrSolution s;
    SsrReglage rg; ssr_reglage_defaut(&rg); rg.sigma_position_priori_m = 0.03;
    scene_gal(&g, og, u);
    SsrStatut st = ssr_utilisateur_resoudre(&g, og, NOBS, u, 1000.0, &rg, &s);
    printf("T11 sans menace: statut %d voies_larges %zu\n", st, s.nb_voies_larges);
    g.satellites[4].iono.indice_menace = 0.95;
    st = ssr_utilisateur_resoudre(&g, og, NOBS, u, 1000.0, &rg, &s);
    printf("T11 sat4 menace: statut %d voies_larges %zu dec sat4 obs %d %d %d %d\n", st, s.nb_voies_larges,
        s.decisions[16].decision, s.decisions[17].decision, s.decisions[18].decision, s.decisions[19].decision);
    /* T12 antibrouillage rho > 1 */
    enum { N = 4096 };
    SsrEchantillon *e = malloc(N * sizeof *e);
    for (int i = 0; i < N; ++i) { e[i].re = cos(0.3 * i); e[i].im = sin(0.7 * i); }
    SsrReglageAntibrouillage ra; ssr_antibrouillage_defaut(&ra); ra.rho = 1.2;
    SsrBilanAntibrouillage bl;
    st = ssr_antibrouillage_traiter(e, N, 1e6, &ra, &bl);
    printf("T12 rho 1.2: statut %d p_in %g p_out %g utilisable %d\n", st, bl.puissance_entree, bl.puissance_sortie, bl.bande_utilisable);
    free(e);
    return 0;
}
```

### `sonde.c`

```c
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "ssr.h"
#include <stdio.h>
#include <string.h>
static const char *E="SSRT/1\ndatum 2020 GPS_L1 GPS_L2 GPS_L1\nnoyau 50000 0.15\n";
static void essai(const char *nom, const char *suite){
  char t[4096]; snprintf(t,sizeof t,"%s%s",E,suite);
  SsrReseau r; SsrStatut s=ssr_ssrt_lire(t,strlen(t),&r);
  char o[8192]; size_t n=0; int e=-1, re=-1;
  if(s==SSR_OK){ e=ssr_ssrt_ecrire(&r,o,sizeof o,&n); SsrReseau r2; if(e==SSR_OK) re=ssr_ssrt_lire(o,n,&r2);}
  printf("%-28s lire=%d ecrire=%d relire=%d nb_bases=%zu\n",nom,s,e,re,s==SSR_OK?r.nb_bases:0);
}
int main(void){
  essai("jetons en trop", "base 1 2 3 0.01 0.004 999 n'importe quoi\n");
  essai("residu 1e53 m", "base 1 2 3 4800777777777777777777777777777777777777777777777777777000 0.004\n");
  essai("noyau negatif", "noyau -5 -1\n");
  essai("sigma base negatif", "base 1 2 3 0.01 -1\n");
  essai("datum en double", "datum 2014 GAL_E1 GAL_E5A GAL_E1\n");
  essai("base en double", "base 1 2 3 0.01 0.004\nbase 1 2 3 -0.5 0\n");
  essai("menace hors bornes", "menace -7 1e300\n");
  essai("horloges A=B", "datum 2020 GPS_L1 GPS_L1 GPS_L1\n");
  essai("datum 3 signaux en trop", "datum 2020 GPS_L1 GPS_L2 GPS_L1 GAL_E1\n");
  essai("hexadecimal", "base 0x1p20 2 3 0.01 0.004\n");
  return 0;
}
```

## Cibles de fuzz

### `fz_ssrt.c`

```c
// SPDX-License-Identifier: AGPL-3.0-or-later
/* Cible libFuzzer : lecteur SSRT/1, puis aller-retour lire -> ecrire -> lire. */
#include "ssr.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    SsrReseau r;
    if (ssr_ssrt_lire((const char *)data, size, &r) != SSR_OK) {
        return 0;
    }
    if (r.nb_bases > SSR_NB_BASES_MAX) abort();
    char texte[8192];
    size_t n = 0;
    SsrStatut s = ssr_ssrt_ecrire(&r, texte, sizeof texte, &n);
    if (s != SSR_OK) abort(); /* un reseau lu doit pouvoir etre reecrit */
    SsrReseau r2;
    if (ssr_ssrt_lire(texte, n, &r2) != SSR_OK) abort(); /* aller-retour */
    if (r2.nb_bases != r.nb_bases || r2.datum.itrf != r.datum.itrf) abort();
    SsrBureau *b = ssr_bureau_creer();
    if (b != NULL) {
        if (ssr_bureau_importer_ssrt(b, (const char *)data, size) == SSR_OK) {
            double u[3] = {4200000.0, 200000.0, 4800000.0};
            SsrIonoFusion f;
            if (ssr_iono_fusionner(r.bases, r.nb_bases, u, &r.noyau, &f) == SSR_OK) {
                if (!isfinite(f.moyenne_m) || !isfinite(f.sigma_m) || f.sigma_m < 0.0) abort();
            }
        }
        ssr_bureau_detruire(b);
    }
    return 0;
}
```

### `fz_krig.c`

```c
// SPDX-License-Identifier: AGPL-3.0-or-later
/* Cible libFuzzer : krigeage ionospherique avec bases proches et doublons.
 * Les octets donnent des ecarts (metres) autour du rover : les bases tombent
 * dans le rayon de correlation, comme dans un flux reseau reel. */
#include "ssr.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static double lire_d(const uint8_t **p, size_t *reste, double echelle) {
    if (*reste < 2) return 0.0;
    int16_t v; memcpy(&v, *p, 2); *p += 2; *reste -= 2;
    return (double)v * echelle;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 5) return 0;
    const uint8_t *p = data; size_t reste = size;
    size_t nb = (size_t)(p[0] % (SSR_NB_BASES_MAX + 1)); ++p; --reste;
    SsrNoyauIono noyau = {0};
    noyau.longueur_correlation_m = fabs(lire_d(&p, &reste, 10.0)) + 1.0;
    noyau.ecart_type_champ_m = fabs(lire_d(&p, &reste, 1e-4)) + 1e-4;
    double u[3] = {4200000.0, 200000.0, 4800000.0};
    SsrBaseIono bases[SSR_NB_BASES_MAX];
    memset(bases, 0, sizeof bases);
    for (size_t i = 0; i < nb; ++i) {
        for (int k = 0; k < 3; ++k) bases[i].position_m[k] = u[k] + lire_d(&p, &reste, 1.0);
        bases[i].residu_m = lire_d(&p, &reste, 1e-4);
        bases[i].sigma_m = fabs(lire_d(&p, &reste, 1e-6));
    }
    SsrIonoFusion f;
    if (ssr_iono_fusionner(bases, nb, u, &noyau, &f) == SSR_OK) {
        if (!isfinite(f.moyenne_m) || !isfinite(f.sigma_m) || f.sigma_m < 0.0) abort();
        if (f.sigma_m > noyau.ecart_type_champ_m * (1.0 + 1e-9)) abort();
        /* la moyenne krigee ne doit pas sortir grossierement de l'enveloppe des residus */
        double mx = 0.0;
        for (size_t i = 0; i < nb; ++i) if (fabs(bases[i].residu_m) > mx) mx = fabs(bases[i].residu_m);
        if (fabs(f.moyenne_m) > 10.0 * mx + 1e-6) abort();
    }
    return 0;
}
```

## Graines de `fz_ssrt` (textes)

Également : en-tête `MZ`, shebang `#!/bin/sh`, octet nul dans la ligne `datum`, nom de signal de 50 caractères, mot inconnu `foo`, 16 puis 17 bases, et 3 Mo de `#`.

```
SSRT/1
datum 2020 GPS_L1 GPS_L2 GPS_L1
noyau 50000.000 0.150000
menace 0.200 0.500
base 4200000.000 200000.000 4800000.000 0.010000 0.004000
```
