/* Essais du journal des métriques et du fichier d'état (vp_telemetrie). */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "vbs_plus/vp_telemetrie.h"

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

/* ---- Un petit lecteur JSON : dit seulement si le texte est du JSON valide. ---------------------- */
static const char *blancs(const char *p)
{
    while (*p == ' ' || *p == '\n' || *p == '\t' || *p == '\r') p++;
    return p;
}
static const char *valeur(const char *p);
static const char *texte_json(const char *p)
{
    if (*p != '"') return nullptr;
    for (p++; *p && *p != '"'; p++) {
        if ((unsigned char)*p < 0x20) return nullptr;
        if (*p == '\\') {
            p++;
            if (!*p || !strchr("\"\\/bfnrtu", *p)) return nullptr;
        }
    }
    return *p == '"' ? p + 1 : nullptr;
}
static const char *valeur(const char *p)
{
    p = blancs(p);
    if (*p == '{' || *p == '[') {
        char fin = *p == '{' ? '}' : ']';
        bool objet = *p == '{';
        p = blancs(p + 1);
        if (*p == fin) return p + 1;
        for (;;) {
            if (objet) {
                p = texte_json(blancs(p));
                if (!p) return nullptr;
                p = blancs(p);
                if (*p != ':') return nullptr;
                p++;
            }
            p = valeur(p);
            if (!p) return nullptr;
            p = blancs(p);
            if (*p == fin) return p + 1;
            if (*p != ',') return nullptr;
            p++;
        }
    }
    if (*p == '"') return texte_json(p);
    if (strncmp(p, "true", 4) == 0) return p + 4;
    if (strncmp(p, "false", 5) == 0) return p + 5;
    if (strncmp(p, "null", 4) == 0) return p + 4;
    if (*p != '-' && (*p < '0' || *p > '9')) return nullptr; /* strtod lit aussi « nan » et « inf », que le JSON refuse */
    if (p[0] == '-' && (p[1] < '0' || p[1] > '9')) return nullptr;
    char *fin;
    strtod(p, &fin);
    return fin != p ? fin : nullptr;
}
static bool json_valide(const char *s)
{
    const char *p = valeur(s);
    return p && *blancs(p) == '\0';
}
static bool contient(const char *s, const char *motif) { return strstr(s, motif) != nullptr; }

#define T0 INT64_C(1447000000)
static ge_epoch a(int s) { return (ge_epoch){.sec = T0 + s}; }

static const vp_tele_base BASES[3] = {{"AGDE", 43.31, 3.47}, {"SET1", 43.40, 3.70}, {"MTP2", 43.61, 3.88}};

static char *etat(const vp_telemetrie *t)
{
    char *json = nullptr;
    size_t n = 0;
    VERIFIER(vp_telemetrie_json(t, 1795000000.0, &json, &n) == GC_OK);
    VERIFIER(json && strlen(json) == n && json_valide(json));
    return json;
}

static void l_etat_garde_les_champs_du_contrat_22_et_ajoute_ceux_du_vbs_plus(void)
{
    vp_telemetrie *t = nullptr;
    VERIFIER(vp_telemetrie_creer(BASES, 3, 1.0, nullptr, &t) == GC_OK);
    /* Avant la première époque : `epoque` et `cadence_s` nuls, listes vides. */
    char *j = etat(t);
    VERIFIER(contient(j, "\"schema\":\"rtkc.reseau.etat/1\"") && contient(j, "\"epoque\":null,\"cadence_s\":null"));
    VERIFIER(contient(j, "\"rovers\":[]") && contient(j, "\"rovers_tronques\":0"));
    free(j);
    size_t r = 99;
    vp_telemetrie_epoque(t, a(0));
    VERIFIER(vp_telemetrie_rover(t, "r-7f3a09c1", &r) == GC_OK && r == 0);
    for (size_t b = 0; b < 3; b++) vp_telemetrie_base(t, b, b != 2, false, VP_CAUSE_AUCUNE);
    vp_tele_service s = {.regime = VP_REGIME_TRIANGLE, .motif = VP_MOTIF_OK, .has_ancre = true, .ancre = 1, .ancre_km = 12.34,
                         .n_sat = 17, .has_sigma = true, .sigma_iono_m = 0.0123, .sigma_nondisp_m = 0.004};
    vp_telemetrie_service(t, r, &s, nullptr);
    j = etat(t);
    /* Les champs d'origine du contrat, à la racine, par base et par rover. */
    const char *racine[] = {"\"moteur\":{\"nom\":\"vbs-plus\"", "\"ecrit_le\":\"2026-11-", "\"epoque\":\"2025-11-", "\"cadence_s\":1,",
                            "\"reglages\":{\"mode\":\"vrs\"", "\"bases\":[", "\"liaisons\":[", "\"triangles\":[", "\"temoins\":[",
                            "\"tuiles\":[]", "\"rovers\":[", "\"rovers_tronques\":0", "\"charge\":{\"rovers\":1,\"flux_tuiles\":0,\"flux_personnels\":1"};
    for (size_t k = 0; k < sizeof racine / sizeof racine[0]; k++) VERIFIER(contient(j, racine[k]));
    VERIFIER(contient(j, "{\"nom\":\"AGDE\",\"lat\":43.310000,\"lon\":3.470000,\"dans_le_reseau\":true,\"etat\":\"en_service\",\"raison\":null,\"raison_code\":null,\"depuis\":\""));
    VERIFIER(contient(j, "\"liaisons\":0,\"liaisons_fixees\":0,\"position_proposee\":null"));
    VERIFIER(contient(j, "{\"nom\":\"MTP2\",\"lat\":43.610000,\"lon\":3.880000,\"dans_le_reseau\":true,\"etat\":\"muette\",\"raison\":\"aucune mesure reçue récemment\",\"raison_code\":\"muette\""));
    VERIFIER(contient(j, "{\"session\":\"r-7f3a09c1\",\"mode\":\"vrs\",\"tuile\":null,\"regle\":\"OK\",\"servi_par\":\"personnelle\",\"depuis\":\""));
    VERIFIER(contient(j, "\"fixe_annonce\":null"));
    /* Les champs ajoutés. */
    VERIFIER(contient(j, "\"vbs_plus\":{\"regime\":\"triangle\",\"motif\":\"OK\",\"degrade\":false,\"ancre\":\"SET1\",\"ancre_km\":12.3,\"satellites\":17,\"sigma_iono_cm\":1.23,\"sigma_nondisp_cm\":0.40"));
    VERIFIER(contient(j, "\"vbs_plus\":{\"champs\":1,\"rejets\":[],\"rejets_en_cours\":0"));
    VERIFIER(contient(j, "\"fermeture\":null,\"temoin\":null"));
    /* Rien de personnel : ni adresse, ni position de rover (les seules coordonnées sont celles des bases). */
    VERIFIER(!contient(j, "\"ip\"") && !contient(j, "\"position\""));
    free(j);
    /* Fin de session : le rover sort de l'état. */
    vp_telemetrie_rover_fin(t, r);
    j = etat(t);
    VERIFIER(contient(j, "\"rovers\":[]") && !contient(j, "r-7f3a09c1"));
    free(j);
    vp_telemetrie_liberer(t);
}

static size_t lignes(FILE *f, const char *motif, bool *toutes_valides)
{
    char ligne[1024];
    size_t n = 0;
    rewind(f);
    while (fgets(ligne, sizeof ligne, f)) {
        if (!json_valide(ligne)) *toutes_valides = false;
        if (contient(ligne, motif)) n++;
    }
    return n;
}

static void les_transitions_les_ruptures_les_trous_et_le_taux_de_fix_sont_comptes(void)
{
    FILE *journal = tmpfile();
    VERIFIER(journal != nullptr);
    if (!journal) return;
    vp_telemetrie *t = nullptr;
    VERIFIER(vp_telemetrie_creer(BASES, 3, 1.0, journal, &t) == GC_OK);
    size_t r = 0;
    vp_telemetrie_epoque(t, a(0));
    VERIFIER(vp_telemetrie_rover(t, "r-00000001", &r) == GC_OK);
    /* 100 s en triangle (fixé 90 fois), 20 s sur le plan, 10 s sur la base seule (rupture au passage),
     * 5 s sans rien, 5 s en code seul. Un trou de 3 époques dans le flux à 50 s. */
    for (int k = 0; k < 140; k++) {
        vp_telemetrie_epoque(t, a(k));
        vp_tele_service s = {.n_sat = 15};
        if (k < 100)
            s = (vp_tele_service){.regime = VP_REGIME_TRIANGLE, .motif = VP_MOTIF_OK, .has_ancre = true, .ancre = 0, .n_sat = 16, .has_sigma = true, .sigma_iono_m = 0.01};
        else if (k < 120)
            s = (vp_tele_service){.regime = VP_REGIME_PLAN, .motif = VP_MOTIF_BASE, .has_ancre = true, .ancre = 1, .n_sat = 14, .has_sigma = true, .sigma_iono_m = 0.02};
        else if (k < 130)
            s = (vp_tele_service){.regime = VP_REGIME_BASE, .motif = VP_MOTIF_COURBURE, .has_ancre = true, .ancre = 1, .n_sat = 18, .repartir = k == 120};
        else if (k < 135)
            s = (vp_tele_service){.regime = VP_REGIME_RIEN, .motif = VP_MOTIF_PEU};
        else
            s = (vp_tele_service){.regime = VP_REGIME_CODE, .motif = VP_MOTIF_LOIN, .has_ancre = true, .ancre = 2, .ancre_km = 61.0, .n_sat = 12};
        vp_sortie_bilan b = {.verdict = s.regime == VP_REGIME_RIEN ? VP_SORTIE_RIEN : VP_SORTIE_EMISE, .n_octets = 450, .epoques_manquantes = k == 50 ? 3 : 0};
        vp_telemetrie_service(t, r, &s, &b);
        if (s.regime != VP_REGIME_RIEN) vp_telemetrie_fix(t, r, k >= 10 && k < 100);
    }
    char *j = etat(t);
    VERIFIER(contient(j, "\"regime\":\"code_seul\",\"motif\":\"LOIN\",\"degrade\":true,\"ancre\":\"MTP2\",\"ancre_km\":61.0"));
    /* Le contrat n'a pas de règle « trop loin » : la plus proche de sa liste fermée. */
    VERIFIER(contient(j, "\"regle\":\"HORS\",\"servi_par\":\"base_proche\""));
    VERIFIER(contient(j, "\"fixe_annonce\":false"));
    VERIFIER(contient(j, "\"epoques\":140,\"epoques_servies\":135,\"epoques_fixees\":90,\"taux_fix\":0.6667"));
    VERIFIER(contient(j, "\"transitions_regime\":4,\"transitions_base\":2,\"ruptures\":1"));
    VERIFIER(contient(j, "\"regimes\":{\"rien\":5,\"triangle\":100,\"plan\":20,\"bord\":0,\"proximite\":0,\"base_seule\":10,\"code_seul\":5,\"etat\":0}"));
    VERIFIER(contient(j, "\"flux\":{\"epoques_emises\":135,\"trous\":1,\"epoques_manquantes\":3,\"plus_long_trou_s\":3.0"));
    VERIFIER(contient(j, "\"octets\":60750"));
    free(j);
    bool valides = true;
    VERIFIER(lignes(journal, "\"ev\":\"regime\"", &valides) == 4);
    VERIFIER(lignes(journal, "\"ev\":\"rupture\"", &valides) == 1);
    VERIFIER(lignes(journal, "\"ev\":\"trou\",\"session\":\"r-00000001\",\"epoques\":3", &valides) == 1);
    VERIFIER(lignes(journal, "\"de\":\"triangle\",\"vers\":\"plan\",\"motif\":\"BASE\",\"ancre\":\"SET1\"", &valides) == 1);
    /* Un bilan par minute : 60 s et 120 s. Le premier a 60 époques, 50 fixées. */
    VERIFIER(lignes(journal, "\"ev\":\"bilan\"", &valides) == 2);
    VERIFIER(lignes(journal, "\"ev\":\"bilan\",\"session\":\"r-00000001\",\"epoques\":60,\"servies\":60,\"fixees\":50,\"taux_fix\":0.833,\"regime\":\"triangle\",\"satellites\":16,\"sigma_iono_cm\":1.00", &valides) == 1);
    VERIFIER(valides);
    vp_telemetrie_liberer(t);
    fclose(journal);
}

static void un_signal_rejete_entre_dans_l_etat_et_en_sort(void)
{
    FILE *journal = tmpfile();
    VERIFIER(journal != nullptr);
    if (!journal) return;
    vp_telemetrie *t = nullptr;
    VERIFIER(vp_telemetrie_creer(BASES, 3, 1.0, journal, &t) == GC_OK);
    vp_telemetrie_epoque(t, a(10));
    vp_evenement ev[4] = {{.kind = VP_EV_SAUT, .cause = VP_CAUSE_SOURCE_GF, .base = 1, .sat = gc_sat_new(GC_GPS, 5), .bande = 1},
                          {.kind = VP_EV_QUARANTAINE, .cause = VP_CAUSE_BIAIS, .base = 1, .sat = gc_sat_new(GC_GALILEO, 12), .bande = 5},
                          {.kind = VP_EV_BASE_ECARTEE, .cause = VP_CAUSE_PAS, .base = 2},
                          {.kind = VP_EV_REPARE, .cause = VP_CAUSE_SOURCE_TD, .base = 1, .sat = gc_sat_new(GC_GPS, 5), .bande = 1, .valeur_m = 0.19}};
    VERIFIER(vp_telemetrie_veille(t, ev, 4) == GC_OK);
    vp_telemetrie_base(t, 2, true, true, VP_CAUSE_PAS);
    char *j = etat(t);
    VERIFIER(contient(j, "\"rejets\":[{\"base\":\"SET1\",\"sat\":\"E12\",\"bande\":5,\"cause\":"));
    VERIFIER(contient(j, "\"en_cours\":true,\"fin\":null}],\"rejets_en_cours\":1,\"rejets_total\":1,\"sauts_marques\":1,\"sauts_repares\":1,\"bases_ecartees\":1"));
    VERIFIER(contient(j, "\"sauts_marques\":1,\"quarantaines\":1,\"rejets_en_cours\":1,\"ecartements\":0,\"sauts_repares\":1}"));
    /* La base écartée garde un état et un code de la liste fermée du contrat ; la cause précise est un champ ajouté. */
    VERIFIER(contient(j, "\"etat\":\"mise_de_cote\",\"raison\":\"mise de côté par la surveillance des bases\",\"raison_code\":\"mise_de_cote\""));
    VERIFIER(contient(j, "\"vbs_plus\":{\"cause\":\""));
    free(j);
    vp_telemetrie_epoque(t, a(500));
    vp_evenement fin = {.kind = VP_EV_LIBERE, .cause = VP_CAUSE_BIAIS, .base = 1, .sat = gc_sat_new(GC_GALILEO, 12), .bande = 5};
    VERIFIER(vp_telemetrie_veille(t, &fin, 1) == GC_OK);
    j = etat(t);
    VERIFIER(contient(j, "\"en_cours\":false,\"fin\":\"") && contient(j, "\"rejets_en_cours\":0,\"rejets_total\":1"));
    free(j);
    /* La liste est bornée : les rejets terminés les plus anciens s'en vont. */
    for (int k = 0; k < 3 * VP_TELE_REJETS; k++) {
        vp_evenement q = {.kind = VP_EV_QUARANTAINE, .cause = VP_CAUSE_CNR, .base = 0, .sat = gc_sat_new(GC_GPS, (uint8_t)(1 + k % 30)), .bande = 2};
        VERIFIER(vp_telemetrie_veille(t, &q, 1) == GC_OK);
        q.kind = VP_EV_LIBERE;
        if (k % 2) VERIFIER(vp_telemetrie_veille(t, &q, 1) == GC_OK);
    }
    j = etat(t);
    size_t n = 0;
    for (const char *p = j; (p = strstr(p, "\"en_cours\":")) != nullptr; p++) n++;
    VERIFIER(n == VP_TELE_REJETS);
    VERIFIER(contient(j, "\"rejets_total\":193"));
    free(j);
    bool valides = true;
    VERIFIER(lignes(journal, "\"ev\":\"rejet\",\"base\":\"SET1\",\"sat\":\"E12\",\"bande\":5", &valides) == 1);
    VERIFIER(lignes(journal, "\"ev\":\"saut\",\"base\":\"SET1\",\"sat\":\"G05\"", &valides) == 1);
    VERIFIER(lignes(journal, "\"ev\":\"repare\",\"base\":\"SET1\",\"sat\":\"G05\",\"bande\":1", &valides) == 1);
    VERIFIER(lignes(journal, "\"ev\":\"base_ecartee\",\"base\":\"MTP2\"", &valides) == 1);
    VERIFIER(lignes(journal, "\"ev\":\"libere\"", &valides) == 1 + 3 * VP_TELE_REJETS / 2);
    VERIFIER(valides);
    vp_telemetrie_liberer(t);
    fclose(journal);
}

static void un_signal_rejete_pour_deux_causes_n_est_libere_que_de_celle_nommee(void)
{
    vp_telemetrie *t = nullptr;
    VERIFIER(vp_telemetrie_creer(BASES, 3, 1.0, nullptr, &t) == GC_OK);
    vp_telemetrie_epoque(t, a(10));
    vp_evenement ev[3] = {{.kind = VP_EV_QUARANTAINE, .cause = VP_CAUSE_BIAIS, .base = 1, .sat = gc_sat_new(GC_GPS, 5), .bande = 1},
                          {.kind = VP_EV_QUARANTAINE, .cause = VP_CAUSE_CNR, .base = 1, .sat = gc_sat_new(GC_GPS, 5), .bande = 1},
                          {.kind = VP_EV_LIBERE, .cause = VP_CAUSE_BIAIS, .base = 1, .sat = gc_sat_new(GC_GPS, 5), .bande = 1}};
    VERIFIER(vp_telemetrie_veille(t, ev, 3) == GC_OK);
    char *j = etat(t);
    VERIFIER(contient(j, "\"en_cours\":true") && contient(j, "\"rejets_en_cours\":1,\"rejets_total\":2"));
    free(j);
    vp_telemetrie_liberer(t);
}

static void le_compte_des_rejets_en_cours_ne_depend_pas_de_la_liste_bornee(void)
{
    vp_telemetrie *t = nullptr;
    VERIFIER(vp_telemetrie_creer(BASES, 3, 1.0, nullptr, &t) == GC_OK);
    vp_telemetrie_epoque(t, a(10));
    const size_t n = VP_TELE_REJETS + 6;
    char attendu[64];
    for (int tour = 0; tour < 2; tour++) {
        for (size_t k = 0; k < n; k++) {
            vp_evenement e = {.kind = tour ? VP_EV_LIBERE : VP_EV_QUARANTAINE, .cause = VP_CAUSE_CNR, .base = 1, .sat = gc_sat_new(GC_GPS, (uint8_t)(1 + k % 30)), .bande = (uint8_t)(1 + k / 30)};
            VERIFIER(vp_telemetrie_veille(t, &e, 1) == GC_OK);
        }
        char *j = etat(t);
        snprintf(attendu, sizeof attendu, "],\"rejets_en_cours\":%zu,", tour ? 0 : n);
        VERIFIER(contient(j, attendu));
        snprintf(attendu, sizeof attendu, "\"quarantaines\":%zu,\"rejets_en_cours\":%zu,", n, tour ? 0 : n);
        VERIFIER(contient(j, attendu));
        free(j);
    }
    vp_telemetrie_liberer(t);
}

static void une_position_ou_une_longueur_non_finie_s_ecrit_null(void)
{
    const vp_tele_base bases[2] = {{"BASA", strtod("nan", nullptr), 20.5}, {"BASB", 10.25, strtod("-inf", nullptr)}};
    vp_telemetrie *t = nullptr;
    VERIFIER(vp_telemetrie_creer(bases, 2, 1.0, nullptr, &t) == GC_OK);
    vp_telemetrie_epoque(t, a(0));
    ge_net_link lien = {.a = 0, .b = 1, .len_m = strtod("nan", nullptr)};
    ge_net_core core = {.links = &lien, .n_links = 1};
    ge_net_epoch ep = {0};
    VERIFIER(vp_telemetrie_reseau(t, &core, &ep) == GC_OK);
    char *j = etat(t); /* contrôle que le texte est du JSON */
    VERIFIER(contient(j, "\"nom\":\"BASA\",\"lat\":null,\"lon\":20.500000") && contient(j, "\"nom\":\"BASB\",\"lat\":10.250000,\"lon\":null"));
    VERIFIER(contient(j, "\"km\":null"));
    free(j);
    vp_telemetrie_liberer(t);
}

static void les_lignes_du_journal_perdues_sont_comptees(void)
{
    FILE *plein = fopen("/dev/full", "w"); /* disque plein simulé : chaque écriture échoue */
    VERIFIER(plein != nullptr);
    if (!plein) return;
    setvbuf(plein, nullptr, _IONBF, 0);
    vp_telemetrie *t = nullptr;
    VERIFIER(vp_telemetrie_creer(BASES, 3, 1.0, plein, &t) == GC_OK);
    vp_telemetrie_epoque(t, a(0));
    VERIFIER(vp_telemetrie_echecs_journal(t) == 0);
    vp_evenement e = {.kind = VP_EV_SAUT, .cause = VP_CAUSE_SOURCE_GF, .base = 1, .sat = gc_sat_new(GC_GPS, 5), .bande = 1};
    for (int k = 0; k < 3; k++) VERIFIER(vp_telemetrie_veille(t, &e, 1) == GC_OK);
    VERIFIER(vp_telemetrie_echecs_journal(t) == 3 && vp_telemetrie_echecs_journal(nullptr) == 0);
    vp_telemetrie_liberer(t);
    fclose(plein);
}

static void le_reseau_donne_les_liaisons_les_triangles_et_le_temoin(void)
{
    vp_telemetrie *t = nullptr;
    VERIFIER(vp_telemetrie_creer(BASES, 3, 1.0, nullptr, &t) == GC_OK);
    vp_telemetrie_epoque(t, a(0));
    ge_net_link liens[3] = {{.a = 0, .b = 1, .len_m = 22200.0}, {.a = 1, .b = 2, .len_m = 27400.0}, {.a = 0, .b = 2, .len_m = 46900.0}};
    ge_triangle tri = {.stations = {0, 1, 2}, .link = {0, 1, 2}, .sign = {1, 1, -1}};
    ge_net_core core = {.links = liens, .n_links = 3, .triangles = &tri, .n_triangles = 1};
    ge_link_epoch le[3] = {{.link = 0, .n_nl = 14}, {.link = 1, .n_nl = 9}, {.link = 2, .n_nl = 3}};
    ge_net_epoch ep = {.links = le, .n_links = 3};
    VERIFIER(vp_telemetrie_reseau(t, &core, &ep) == GC_OK);
    char *j = etat(t);
    VERIFIER(contient(j, "{\"a\":\"AGDE\",\"b\":\"SET1\",\"km\":22.2,\"fixee\":true,\"satellites_fixes\":14,\"depuis\":\""));
    VERIFIER(contient(j, "{\"a\":\"AGDE\",\"b\":\"MTP2\",\"km\":46.9,\"fixee\":false,\"satellites_fixes\":3"));
    /* Une liaison n'est pas fixée : on ne peut rien dire de la fermeture. */
    VERIFIER(contient(j, "{\"bases\":[\"AGDE\",\"SET1\",\"MTP2\"],\"ferme\":false,\"ecart_max_cycles\":null}"));
    VERIFIER(contient(j, "\"liaisons\":2,\"liaisons_fixees\":1,\"position_proposee\":null"));
    free(j);
    le[2].n_nl = 11;
    vp_telemetrie_epoque(t, a(1));
    VERIFIER(vp_telemetrie_reseau(t, &core, &ep) == GC_OK);
    j = etat(t);
    VERIFIER(contient(j, "\"ferme\":true,\"ecart_max_cycles\":0.0}"));
    free(j);
    ge_closure_failure echec = {.triangle = 0, .sat = gc_sat_new(GC_GPS, 7), .stage = GE_STAGE_NARROW_LANE, .misclosure = -2};
    ep.failures = &echec;
    ep.n_failures = 1;
    VERIFIER(vp_telemetrie_reseau(t, &core, &ep) == GC_OK);
    vp_telemetrie_fermeture(t, 1507617, 0.054, 0.312, 0);
    vp_telemetrie_temoin(t, true, 0.012, false);
    vp_telemetrie_temoin(t, true, 0.081, true);
    vp_telemetrie_temoin(t, false, 0.0, true);
    j = etat(t);
    VERIFIER(contient(j, "\"ferme\":false,\"ecart_max_cycles\":2.0}"));
    VERIFIER(contient(j, "\"fermeture\":{\"mesures\":1507617,\"ecart_rms_cycles\":0.054,\"ecart_max_cycles\":0.312,\"desaccords\":0}"));
    VERIFIER(contient(j, "\"temoins\":[{\"nom\":\"temoin\",\"lat\":null,\"lon\":null,\"zone_retiree\":true,\"ecart_cm\":8.1,\"depuis\":\""));
    VERIFIER(contient(j, "\"temoin\":{\"verdicts\":3,\"fixes\":2,\"retraits\":1}"));
    free(j);
    vp_telemetrie_liberer(t);
}

static void l_ecriture_est_atomique_et_en_0640(void)
{
    char dossier[] = "t_telemetrie_XXXXXX";
    VERIFIER(mkdtemp(dossier) != nullptr);
    char chemin[64];
    snprintf(chemin, sizeof chemin, "%s/etat.json", dossier);
    vp_telemetrie *t = nullptr;
    VERIFIER(vp_telemetrie_creer(BASES, 3, 1.0, nullptr, &t) == GC_OK);
    mode_t masque = umask(0);
    for (int k = 0; k < 3; k++) {
        vp_telemetrie_epoque(t, a(k));
        VERIFIER(vp_telemetrie_ecrire(t, chemin, 1795000000.0 + k) == GC_OK);
        struct stat st;
        VERIFIER(stat(chemin, &st) == 0 && (st.st_mode & 0777) == 0640);
        FILE *f = fopen(chemin, "rb");
        VERIFIER(f != nullptr);
        if (f) {
            static char lu[1 << 16];
            size_t n = fread(lu, 1, sizeof lu - 1, f);
            lu[n] = '\0';
            fclose(f);
            VERIFIER(json_valide(lu) && contient(lu, "\"schema\":\"rtkc.reseau.etat/1\""));
        }
    }
    umask(masque);
    /* Il ne reste que le fichier : aucun fichier temporaire. */
    size_t n = 0;
    DIR *d = opendir(dossier);
    VERIFIER(d != nullptr);
    if (d) {
        for (struct dirent *e; (e = readdir(d)) != nullptr;)
            if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0) n++;
        closedir(d);
    }
    VERIFIER(n == 1);
    /* Un dossier qui n'existe pas : refus, sans plantage. */
    VERIFIER(vp_telemetrie_ecrire(t, "t_telemetrie_absent/etat.json", 0.0) == GC_ERR_DOMAIN);
    VERIFIER(vp_telemetrie_ecrire(t, nullptr, 0.0) == GC_ERR_NULL);
    unlink(chemin);
    rmdir(dossier);
    vp_telemetrie_liberer(t);
}

static void l_etat_tient_dans_4_mio_meme_avec_trop_de_rovers(void)
{
    vp_telemetrie *t = nullptr;
    VERIFIER(vp_telemetrie_creer(BASES, 3, 1.0, nullptr, &t) == GC_OK);
    vp_telemetrie_epoque(t, a(0));
    const size_t n_rovers = 12000;
    for (size_t k = 0; k < n_rovers; k++) {
        char session[16];
        size_t r;
        snprintf(session, sizeof session, "r-%08zx", k);
        VERIFIER(vp_telemetrie_rover(t, session, &r) == GC_OK);
        vp_tele_service s = {.regime = VP_REGIME_TRIANGLE, .has_ancre = true, .ancre = k % 3, .n_sat = 15};
        vp_telemetrie_service(t, r, &s, nullptr);
    }
    char *j = nullptr;
    size_t n = 0;
    VERIFIER(vp_telemetrie_json(t, 1795000000.0, &j, &n) == GC_OK);
    VERIFIER(j && n <= VP_TELE_MAX_OCTETS && n > VP_TELE_MAX_OCTETS / 2 && json_valide(j));
    size_t ecrits = 0;
    for (const char *p = j; (p = strstr(p, "\"session\":")) != nullptr; p++) ecrits++;
    char attendu[96];
    snprintf(attendu, sizeof attendu, "\"rovers_tronques\":%zu,\"charge\":{\"rovers\":%zu,", n_rovers - ecrits, n_rovers);
    VERIFIER(ecrits > 0 && ecrits < n_rovers && contient(j, attendu));
    free(j);
    vp_telemetrie_liberer(t);
}

int main(void)
{
    ESSAI(l_etat_garde_les_champs_du_contrat_22_et_ajoute_ceux_du_vbs_plus);
    ESSAI(les_transitions_les_ruptures_les_trous_et_le_taux_de_fix_sont_comptes);
    ESSAI(un_signal_rejete_entre_dans_l_etat_et_en_sort);
    ESSAI(un_signal_rejete_pour_deux_causes_n_est_libere_que_de_celle_nommee);
    ESSAI(le_compte_des_rejets_en_cours_ne_depend_pas_de_la_liste_bornee);
    ESSAI(une_position_ou_une_longueur_non_finie_s_ecrit_null);
    ESSAI(les_lignes_du_journal_perdues_sont_comptees);
    ESSAI(le_reseau_donne_les_liaisons_les_triangles_et_le_temoin);
    ESSAI(l_ecriture_est_atomique_et_en_0640);
    ESSAI(l_etat_tient_dans_4_mio_meme_avec_trop_de_rovers);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
