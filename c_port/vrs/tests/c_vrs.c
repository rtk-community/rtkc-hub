/* Contrôles propres au C du port de gnss-vrs : pointeurs nuls, tailles incohérentes, cœur vide,
 * triangle inconnu, valeurs non finies, libérations répétées. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gc_test/harness.h"
#include "gnss_vrs/gv_biais_site.h"
#include "gnss_vrs/gv_champ.h"
#include "gnss_vrs/gv_pavage.h"
#include "gnss_vrs/gv_temoin.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_synthese.h"
#include "gnss_vrs/gv_tropo.h"
#include "../src/gv_preuve.h"
#include "gnss_vrs/gv_commandes.h"
#include "gnss_vrs/gv_humide.h"
#include "gnss_vrs/gv_tuiles.h"
#include "gnss_vrs/gv_ecoute.h"

static void geometrie_checks(void)
{
    gv_plan p;
    C_CHECK(gv_plan_du_reseau(nullptr, 0, &p) == GC_NONE, "plan : aucun repère");
    C_CHECK(gv_plan_du_reseau(nullptr, 2, &p) == GC_ERR_NULL, "plan : repères nuls");
    const double m[1][3] = {{4.6e6, 3.6e5, 4.4e6}};
    C_CHECK(gv_plan_du_reseau(m, 1, nullptr) == GC_ERR_NULL, "plan : sortie nulle");
    C_CHECK(gv_plan_du_reseau(m, 1, &p) == GC_OK, "plan : un repère");
    double e, n;
    gv_plan_projeter(&p, m[0], &e, &n);
    C_CHECK(fabs(e) < 1e-6 && fabs(n) < 1e-6, "plan : le barycentre est l'origine");
    const double a[2] = {0, 0}, b[2] = {1, 0}, c[2] = {2, 0}, q[2] = {1, 1};
    double w[3] = {7, 7, 7};
    C_CHECK(gv_poids_barycentriques(a, b, c, q, w) == GC_NONE && w[0] == 7, "poids : sommets alignés, rien d'écrit");
    gv_ajustement aj;
    C_CHECK(gv_surface_ancree(a, nullptr, 0, &aj) == GC_NONE, "surface : aucune mesure");
}

static void tropo_checks(void)
{
    C_CHECK(gv_lire_l2(nullptr, 5).kind == GV_L2_INCONNU, "l2 : texte nul");
    C_CHECK(gv_lire_l2(" \t", 2).kind == GV_L2_INCONNU, "l2 : texte blanc");
    gv_lecture_l2 l = gv_lire_l2("E 1C+5Q, G 1C+2W", 16);
    C_CHECK(l.kind == GV_L2_CODE && l.attribut == 'W', "l2 : G après E");
    C_CHECK(gv_lire_l2("G 1C+5Q", 7).kind == GV_L2_ABSENT, "l2 : L5");
    C_CHECK(gv_lire_l2("G 1C+2", 6).kind == GV_L2_ABSENT, "l2 : attribut manquant");
    C_CHECK(gv_lire_l2("G 1C+2\xc3\xa9", 8).attribut == 0xe9, "l2 : attribut multioctet");
    ge_string r;
    gv_cote_l2 cotes[2] = {{"A-B", 3, {GV_L2_CODE, 'X'}}, {"B-C", 3, {GV_L2_ABSENT, 0}}};
    C_CHECK(gv_raison_codes(cotes, 2, &r) == GC_OK && r.len > 0 &&
                strstr(r.s, "A-B (2X), B-C (sans L2)") != nullptr,
            "raison : texte");
    ge_string_free(&r);
    C_CHECK(gv_raison_codes(nullptr, 1, &r) == GC_ERR_NULL, "raison : côtés nuls");
    C_CHECK(gv_raison_codes(cotes, 0, &r) == GC_OK && r.len == 0, "raison : aucun côté");
    double d[3] = {1e5, 1e5, 1e5}, pw[3] = {0, 0, 0};
    C_CHECK(gv_tropo_incertitude(d, pw, 0.0) == 0.001, "incertitude : poids nuls");
    C_CHECK(gv_tropo_incertitude(d, (double[3]){1, 0, 0}, 1e6) == 0.05, "incertitude : plafond");
}

static void champ_synthese_checks(void)
{
    ge_net_core core;
    ge_net_config cfg;
    ge_net_config_default(&cfg);
    C_CHECK(ge_net_core_new(&core, &cfg, nullptr, 0) == GC_OK, "cœur vide");
    ge_net_epoch ep = {0};
    gv_resultat r;
    C_CHECK(gv_interpoler(nullptr, &ep, 0, 0, nullptr, 0, GV_LINEAIRE, &r) == GC_ERR_NULL, "interpoler : cœur nul");
    C_CHECK(gv_interpoler(&core, &ep, 0, 0, nullptr, 0, GV_LINEAIRE, &r) == GC_OK && !r.has_ancrage, "interpoler : vide");
    gv_resultat_free(&r);
    gv_resultat_free(&r);
    C_CHECK(gv_interpoler(&core, &ep, NAN, 0, nullptr, 0, GV_MOINDRES_CARRES, &r) == GC_OK && !r.has_ancrage,
            "interpoler : point non fini");
    gv_resultat_free(&r);
    gv_erreur_triangle *et;
    size_t n;
    C_CHECK(gv_erreurs_triangle(&core, &ep, 5, &et, &n) == GC_OK && n == 0, "erreurs : triangle inconnu");
    free(et);
    ge_nav_store nav;
    ge_nav_store_new(&nav);
    gv_demande d = {.nav = &nav, .n_coords = 1, .n_bases = 0};
    double c2[2] = {0, 0};
    d.coords = c2;
    gv_decision dec;
    C_CHECK(gv_juger(&core, &ep, &d, &dec) == GC_NONE, "juger : tailles incohérentes");
    d.n_coords = 0;
    d.position[0] = INFINITY;
    C_CHECK(gv_juger(&core, &ep, &d, &dec) == GC_NONE, "juger : position non finie");
    d.position[0] = 0.0;
    C_CHECK(gv_juger(&core, &ep, &d, &dec) == GC_OK && !dec.sert && dec.motif == GV_HORS_DU_RESEAU, "juger : cœur vide");
    gv_decision_free(&dec);
    gv_decision_free(&dec);
    ge_msm7_encoder enc;
    ge_msm7_encoder_init(&enc);
    gv_synthese s;
    C_CHECK(gv_synthetiser(&core, &ep, &d, nullptr, &s) == GC_ERR_NULL, "synthétiser : encodeur nul");
    C_CHECK(gv_synthetiser(&core, &ep, &d, &enc, &s) == GC_NONE, "synthétiser : pas d'ancrage");
    C_CHECK(gv_servir(&core, &ep, &d, nullptr, &dec) == GC_ERR_NULL, "servir : encodeur nul");
    d.nav = nullptr;
    C_CHECK(gv_juger(&core, &ep, &d, &dec) == GC_ERR_NULL, "juger : éphémérides nulles");
    double range, pos[3];
    C_CHECK(gv_visee(&nav, (gc_sat){GC_GPS, 1}, ge_epoch_new(0, 0), c2[0] ? nullptr : (double[3]){NAN, 0, 0}, 2e7, &range,
                     pos) == GC_NONE,
            "visée : récepteur non fini");
    C_CHECK(gv_visee(&nav, (gc_sat){GC_GPS, 1}, ge_epoch_new(0, 0), (double[3]){6.4e6, 0, 0}, 2e7, &range, pos) == GC_NONE,
            "visée : pas d'éphéméride");
    C_CHECK(gv_horloge_virtuelle(nullptr, 0) == 0.0, "horloge : aucun satellite");
    gv_erreur_point pts[4] = {{{GC_GALILEO, 1}, 0, 1.0, 0, 0}, {{GC_GPS, 1}, 0, 3.0, 0, 0}, {{GC_GPS, 2}, 0, NAN, 0, 0},
                              {{GC_GALILEO, 2}, 0, 2.0, 0, 0}};
    C_CHECK(gv_horloge_virtuelle(pts, 4) == 1.5, "horloge : à égalité, la première constellation");
    ge_msm7_encoder_free(&enc);
    ge_nav_store_free(&nav);
    ge_net_core_free(&core);
}

static void pavage_temoin_site_checks(void)
{
    gv_pavage p;
    ge_geodetic o = {0.76, 0.068, 0.0};
    C_CHECK(gv_pavage_nouveau(o, 1e4, nullptr) == GC_ERR_NULL, "pavage : sortie nulle");
    C_CHECK(gv_pavage_nouveau(o, NAN, &p) == GC_NONE, "pavage : rayon NaN");
    C_CHECK(gv_pavage_nouveau(o, 1e4, &p) == GC_OK, "pavage");
    char nom[4];
    C_CHECK(gv_tuile_nom((gv_tuile){-12345, 678}, nom, sizeof nom) == 11 && nom[3] == 0, "tuile : nom tronqué");
    C_CHECK(gv_tuile_identifiant((gv_tuile){INT32_MIN, INT32_MIN}) >= 1, "tuile : identifiant extrême");
    gv_affectation a = {0};
    C_CHECK(!gv_affectation_suivre(&a, &p, NAN, 0, 0, nullptr, nullptr) && !a.has_tuile, "affectation : point non fini");
    C_CHECK(!gv_affectation_suivre(&a, &p, 0, 0, 0, nullptr, nullptr) && a.has_tuile, "affectation : première position");
    C_CHECK(gv_affectation_suivre(&a, &p, 1e5, 0, 0, nullptr, nullptr) && a.changements == 1,
            "affectation : sorties nulles admises");

    gv_reglages_site rs;
    gv_reglages_site_default(&rs);
    gv_biais_site *b;
    C_CHECK(gv_biais_site_new(nullptr, nullptr, 0, &b) == GC_ERR_NULL, "site : réglages nuls");
    C_CHECK(gv_biais_site_new(&rs, nullptr, 3, &b) == GC_ERR_NULL, "site : historique nul");
    C_CHECK(gv_biais_site_new(&rs, nullptr, 0, &b) == GC_OK, "site : vide");
    bool has;
    gv_fermeture f;
    C_CHECK(gv_biais_site_fermer(b, &has, &f) == GC_OK && !has, "site : rien à fermer");
    double z3[3] = {0, 0, 0};
    C_CHECK(gv_biais_site_noter(b, ge_epoch_new(0, 0), nullptr, 2, z3, z3, &has, &f) == GC_ERR_NULL, "site : mesures nulles");
    gv_biais_site_free(b);
    gv_biais_site_free(nullptr);
    gv_jour_site *h;
    size_t n;
    C_CHECK(gv_lire_historique(nullptr, 0, &h, &n) == GC_OK && n == 0, "site : historique vide");
    gv_jours_free(h, n);
    C_CHECK(gv_lire_historique("jour,2026-001,5,1,2,3,1\ncase,2026-001,1,2,3,4\n", 46, &h, &n) == GC_OK && n == 1 &&
                h[0].n_carte == 1 && h[0].carte[0].m == 0.003,
            "site : historique d'un jour");
    gv_jours_free(h, n);
    int64_t j;
    C_CHECK(gv_lire_jour("2026-367", 8, &j) == GC_NONE, "site : jour 367");

    gv_reglages_temoin rt;
    gv_reglages_temoin_default(&rt);
    gv_garde *g;
    C_CHECK(gv_garde_new(nullptr, &g) == GC_ERR_NULL, "garde : réglages nuls");
    C_CHECK(gv_garde_new(&rt, &g) == GC_OK, "garde");
    gv_constat c = {ge_epoch_new(10, 0), false, 1, 1, 1};
    gv_evenement_temoin ev;
    C_CHECK(gv_garde_noter(g, 0, &c, &has, &ev) == GC_OK && !has && !gv_garde_retiree(g, 0), "garde : époque flottante");
    C_CHECK(gv_garde_noter(g, 0, nullptr, &has, &ev) == GC_ERR_NULL, "garde : constat nul");
    C_CHECK(!gv_garde_prendre_relance(g, 5) && !gv_garde_prendre_relance(nullptr, 0), "garde : zone inconnue");
    gv_garde_free(g);
    gv_garde_free(nullptr);
    gv_temoin *t;
    C_CHECK(gv_temoin_new(nullptr, 3, &t) == GC_ERR_NULL, "témoin : nom nul");
    C_CHECK(gv_temoin_new("T", 1, &t) == GC_OK, "témoin");
    C_CHECK(gv_temoin_virtuelle(t, ge_epoch_new(0, 0), nullptr, 0, false, 0) == GC_OK, "témoin : trame vide");
    C_CHECK(gv_temoin_virtuelle(t, ge_epoch_new(0, 0), (const uint8_t *)"\xd3\x00", 2, false, 0) == GC_OK,
            "témoin : trame tronquée");
    ge_nav_store nav;
    ge_nav_store_new(&nav);
    gv_constat *cs;
    size_t *zs;
    C_CHECK(gv_temoin_calculer(t, &nav, nullptr, &cs, &zs, &n) == GC_OK && n == 0, "témoin : sans position connue");
    free(cs);
    free(zs);
    C_CHECK(gv_temoin_mesure(t, nullptr) == GC_ERR_NULL, "témoin : mesure nulle");
    C_CHECK(!gv_temoin_filtre_en_place(t) && gv_temoin_mesures_en_attente(t) == 0, "témoin : rien en attente");
    ge_nav_store_free(&nav);
    gv_temoin_free(t);
    gv_temoin_free(nullptr);
}

/* Lot 3b : lecture du catalogue (SINEX, placement, chemins, fichiers) et options. */
static void preuve_checks(void)
{
    gv_publies p;
    ge_ds err = {0};
    C_CHECK(gv_lire_sinex(nullptr, 3, &p, &err) == GC_ERR_NULL, "sinex : texte nul");
    C_CHECK(gv_lire_sinex("", 0, nullptr, &err) == GC_ERR_NULL, "sinex : sortie nulle");
    C_CHECK(gv_lire_sinex("", 0, &p, &err) == GC_ERR_DOMAIN && p.n == 0 && err.len > 0 &&
                strcmp(err.s, "SINEX sans coordonnées STAX/STAY/STAZ") == 0,
            "sinex : vide");
    const char *t = "+SITE/ECCENTRICITY\n ab A 1 P x y UNE 0.5 0 0\n-SITE/ECCENTRICITY\n+SOLUTION/ESTIMATE\n"
                    " 1 STAX ab A 1 e m 2 1.5 0\n 2 STAY AB A 1 e m 2 2.5 0\n 3 STAZ ab A 1 f m 2 3e0 0\n"
                    " 4 STAX cd A 1 e m 2 1 0\n-SOLUTION/ESTIMATE\n 5 STAY cd A 1 e m 2 1 0\n";
    C_CHECK(gv_lire_sinex(t, strlen(t), &p, &err) == GC_OK && p.n == 1 && strcmp(p.v[0].code.s, "AB") == 0 &&
                p.v[0].has_exc && p.v[0].exc_haut_m == 0.5 && p.v[0].xyz[2] == 3.0 && strcmp(p.v[0].epoque.s, "f") == 0,
            "sinex : majuscules, excentricité, fin du bloc");
    C_CHECK(gv_publies_get(&p, "AB", 2) == &p.v[0] && !gv_publies_get(&p, "ab", 2) && !gv_publies_get(nullptr, "AB", 2),
            "sinex : recherche");
    gv_points pts;
    const double hen[3] = {0.5, 0, 0};
    C_CHECK(gv_placer(nullptr, hen, false, 0, &pts, &err) == GC_ERR_NULL, "placer : nul");
    C_CHECK(gv_placer(&p.v[0], hen, false, 0, &pts, &err) == GC_OK && pts.note.len == 0, "placer : hauteurs égales");
    ge_string_free(&pts.note);
    const double hen2[3] = {0.0, 0, 0};
    err.len = 0;
    C_CHECK(gv_placer(&p.v[0], hen2, false, 0, &pts, &err) == GC_ERR_DOMAIN &&
                strcmp(err.s, "hauteur d'antenne : 0.0000 m dans le RINEX, 0.5000 m dans le SINEX") == 0,
            "placer : hauteur non inscrite");
    gv_publies_free(&p);
    gv_publies_free(nullptr);
    double dec = 0;
    C_CHECK(gv_decalage_inscrit("SET100FRA", 9, true, 0.0, 0.5, &dec) && dec == -0.5, "décalage : SET1");
    C_CHECK(!gv_decalage_inscrit("AGDE00FRA", 9, true, 0.0, 0.5, &dec), "décalage : autre station");
    C_CHECK(!gv_decalage_inscrit("SET100FRA", 9, false, 0.0, 0.5, &dec), "décalage : sans excentricité");
    C_CHECK(gv_reseau_de("rgp9", 4) && gv_reseau_de("rgp9", 4)->n_stations == 9 && !gv_reseau_de("rgp", 2) &&
                !gv_reseau_de(nullptr, 1) && GV_N_RESEAUX == 5,
            "réseaux du catalogue");
    ge_ds c = {0};
    gv_chemin_joindre(&c, ge_sv_cstr("a/"), ge_sv_cstr("b"));
    C_CHECK(strcmp(c.s, "a/b") == 0, "chemin : séparateur déjà là");
    gv_chemin_joindre(&c, ge_sv_cstr("a"), ge_sv_cstr("/b"));
    C_CHECK(strcmp(c.s, "/b") == 0, "chemin : absolu");
    gv_chemin_joindre(&c, ge_sv_cstr(""), ge_sv_cstr("b"));
    C_CHECK(strcmp(c.s, "b") == 0, "chemin : base vide");
    ge_ds_free(&c);
    ge_string tx;
    err.len = 0;
    C_CHECK(gv_lire_texte("/nulle/part/x", &tx, &err) == GC_ERR_DOMAIN &&
                strcmp(err.s, "/nulle/part/x : No such file or directory (os error 2)") == 0,
            "fichier absent : texte de l'erreur Rust");
    C_CHECK(gv_lire_texte(nullptr, &tx, &err) == GC_ERR_NULL, "fichier : chemin nul");
    C_CHECK(!gv_est_fichier("/") && !gv_est_fichier(nullptr), "is_file : dossier");
    gv_options o = {0};
    C_CHECK(gv_options_mettre(&o, ge_sv_cstr("b"), ge_sv_cstr("1")) == GC_OK &&
                gv_options_mettre(&o, ge_sv_cstr("a"), ge_sv_cstr("2")) == GC_OK &&
                gv_options_mettre(&o, ge_sv_cstr("b"), ge_sv_cstr("3")) == GC_OK && o.n == 2 &&
                ge_sv_eq(*gv_options_lire(&o, "b"), "3") && !gv_options_lire(&o, "c") && ge_sv_eq(o.v[0].cle, "a"),
            "options : dernière valeur, ordre des clés");
    gv_options_free(&o);
    ge_ds d = {0};
    gv_ds_plus(&d, -0.0, 2);
    gv_ds_plus(&d, NAN, 1);
    gv_ds_plus(&d, 0.5, 0);
    gv_ds_plus(&d, INFINITY, 3);
    C_CHECK(strcmp(d.s, "-0.00NaN+0+inf") == 0, "format {:+.p}");
    ge_ds_free(&d);
    ge_ds_free(&err);
    C_CHECK(gv_ligne_lancer(0, nullptr) == 1, "ligne : sans argument");
}

/* Lot 3b : humide et tuiles, cas propres au C. */
static void humide_tuiles_checks(void)
{
    double dz, p;
    C_CHECK(gv_ecart_zenithal(nullptr, 3, &dz, &p) == GC_ERR_NULL, "zénith : nul");
    C_CHECK(gv_ecart_zenithal(nullptr, 0, &dz, &p) == GC_NONE, "zénith : vide");
    bool has[2];
    double z[2];
    gv_ecart_liaison l = {0, 7, 1.0, 1.0};
    C_CHECK(gv_ajuster(2, &l, 1, 0, has, z) == GC_OK && has[0] && !has[1], "ajuster : liaison hors bornes ignorée");
    C_CHECK(gv_ajuster(2, nullptr, 1, 0, has, z) == GC_ERR_NULL, "ajuster : liaisons nulles");
    C_CHECK(gv_ajuster(0, nullptr, 0, 0, nullptr, nullptr) == GC_OK, "ajuster : aucune station");
    double out[4];
    size_t np;
    C_CHECK(gv_decalage(nullptr, 0, out, &np) == GC_NONE, "décalage : aucune visée");
    C_CHECK(gv_decalage(nullptr, 1, out, &np) == GC_ERR_NULL, "décalage : nul");
    C_CHECK(gv_refus_regle(GV_REFUS_PENTE) && strcmp(gv_refus_regle(GV_REFUS_PENTE), "PENTE") == 0 &&
                gv_refus_regle((gv_refus)9) == nullptr,
            "règles des refus");
    uint8_t b[GV_TRAMES_STATION_MAX];
    size_t n;
    const double pos[3] = {4.6e6, 3.6e5, 4.4e6};
    C_CHECK(gv_trames_station(1, pos, nullptr, 0, &n) == GC_ERR_BUF && n > 0 && n <= sizeof b, "trames : taille demandée");
    C_CHECK(gv_trames_station(1, nullptr, b, sizeof b, &n) == GC_ERR_NULL, "trames : position nulle");
    C_CHECK(gv_encode_1008(1, nullptr, 2, b, sizeof b, &n) == GC_ERR_NULL, "1008 : nom nul");
    C_CHECK(gv_encode_1008(1, "", 0, b, sizeof b, &n) == GC_OK && n == 6, "1008 : nom vide");
    gv_service_tuiles *s;
    gv_reglages_tuiles r;
    gv_reglages_tuiles_default(&r);
    C_CHECK(r.has_ecart_max && r.ecart_max_m == GV_ECART_MAX_M && r.marge_m == 1000.0, "réglages par défaut");
    gv_pavage pv;
    C_CHECK(gv_pavage_nouveau((ge_geodetic){0.76, 0.02, 100}, 5000, &pv) == GC_OK, "pavage");
    C_CHECK(gv_service_tuiles_nouveau(&pv, &r, nullptr, &s) == GC_ERR_NULL, "service : cœur nul");
    ge_net_core core;
    ge_net_config cfg;
    ge_net_config_default(&cfg);
    C_CHECK(ge_net_core_new(&core, &cfg, nullptr, 0) == GC_OK, "cœur vide");
    C_CHECK(gv_service_tuiles_nouveau(&pv, &r, &core, &s) == GC_NONE, "service : aucune station");
    ge_net_core_free(&core);
    gv_pentes pe = {0}, pp;
    C_CHECK(gv_pentes_pire(&pe, &pe, &pp) == GC_OK && pp.n_par == 0 && gv_pentes_ecart_m(&pp, 10) == 0.0, "pentes vides");
    gv_pentes_free(&pp);
    gv_pentes_free(nullptr);
    gv_envois_free(nullptr, 3);
    gv_service_tuiles_free(nullptr);
    C_CHECK(gv_humide_lancer(0, nullptr) == 1, "humide : sans argument");

    /* Service : requêtes limites, réponses, écoute (sans échange : voir vrs/banc/reseau.py). */
    gv_lecture lr = gv_lire_requete(nullptr, 5);
    C_CHECK(lr.kind == GV_LECTURE_CHEMIN && lr.ntrip1, "requête nulle : chemin");
    lr = gv_lire_requete("GET /", 5);
    C_CHECK(lr.kind == GV_LECTURE_TABLE, "requête : table");
    gv_reponse rep;
    gv_position gp = {43.5, 1.5, 100, true, false};
    ge_msm7_encoder enc;
    ge_msm7_encoder_init(&enc);
    C_CHECK(gv_repondre(nullptr, &gp, nullptr, &rep) == GC_ERR_NULL, "répondre : encodeur nul");
    C_CHECK(gv_repondre(nullptr, &gp, &enc, &rep) == GC_OK && rep.statut == 404 && strcmp(rep.regle, "VIDE") == 0,
            "répondre : mémoire vide");
    ge_string oc;
    C_CHECK(gv_reponse_octets(&rep, &oc) == GC_OK && oc.len > 0 && memcmp(oc.s, "HTTP/1.1 404", 12) == 0, "404 VIDE");
    ge_string_free(&oc);
    gv_reponse_free(&rep);
    gv_reponse_free(nullptr);
    ge_msm7_encoder_free(&enc);
    gv_serveur *sv;
    ge_string err = {0};
    C_CHECK(gv_serveur_nouveau(nullptr, nullptr, nullptr, &sv, &err) == GC_ERR_NULL, "écoute : adresse nulle");
    C_CHECK(gv_serveur_nouveau("abc", nullptr, nullptr, &sv, &err) == GC_ERR_DOMAIN && err.len &&
                strcmp(err.s, "invalid socket address") == 0,
            "écoute : adresse invalide");
    ge_string_free(&err);
    C_CHECK(gv_serveur_nouveau("127.0.0.1:0", nullptr, nullptr, &sv, &err) == GC_OK, "écoute : port libre");
    ge_string ad;
    C_CHECK(gv_serveur_adresse(sv, &ad) == GC_OK && strncmp(ad.s, "127.0.0.1:", 10) == 0, "écoute : adresse locale");
    ge_string_free(&ad);
    gv_serveur_free(sv);
    gv_serveur_free(nullptr);
}

void run_c_materiel(void);

void run_c_specific(void)
{
    run_c_materiel();
    humide_tuiles_checks();
    preuve_checks();
    pavage_temoin_site_checks();
    geometrie_checks();
    tropo_checks();
    champ_synthese_checks();
}
