/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Essais de mnet-gnss-net : les deux essais de crates/hub/src/bin/gnss_net.rs (`options`,
 * `triangle_simule_sur_fichiers`), assertion par assertion, plus les messages de serde_json
 * du fichier de vérité. Le triangle est simulé par c_port (ge_simnet), écrit comme le fait
 * l'essai Rust, dans un dossier temporaire (mkdtemp) effacé à la fin. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gnet.h"
#include "gnss_engine/ge_simnet.h"

static int checks, failed;

#define CHECK(cond, ...)                                                                          \
    do {                                                                                          \
        checks++;                                                                                 \
        if (!(cond)) {                                                                            \
            failed++;                                                                             \
            fprintf(stderr, "ÉCHEC %s:%d : ", __FILE__, __LINE__);                                \
            fprintf(stderr, __VA_ARGS__);                                                         \
            fputc('\n', stderr);                                                                  \
        }                                                                                         \
    } while (0)

static int parse(gnet_args *p, char *const *v)
{
    int n = 0;
    while (v[n]) n++;
    ge_ds e = {0};
    int r = gnet_parse_args(n, v, p, &e);
    ge_ds_free(&e);
    return r;
}

static bool parse_ok(char *const *v)
{
    gnet_args p = {0};
    int r = parse(&p, v);
    gnet_args_free(&p);
    return r == 0;
}

/* Texte serde_json (to_string_pretty) d'une valeur, pour la comparer à une constante. */
static bool is(const jv *v, const char *text)
{
    ge_ds d = {0};
    jv_pretty(v, &d, 0);
    bool ok = !d.oom && d.s && !strcmp(d.s, text);
    if (!ok) fprintf(stderr, "    lu : %s, attendu : %s\n", d.s ? d.s : "(vide)", text);
    ge_ds_free(&d);
    return ok;
}

static uint64_t u(const jv *v)
{
    uint64_t x = 0;
    if (!jv_as_u64(v, &x)) return UINT64_MAX;
    return x;
}

static double f(const jv *v)
{
    double x = NAN;
    if (!jv_as_f64(v, &x)) return NAN;
    return x;
}

/* ------------------------------------------------------------------ options */

static void options(void)
{
    CHECK(!parse_ok((char *[]){"--obs", "a.obs", nullptr}), "deux bases exigées");
    CHECK(!parse_ok((char *[]){"--obs", "a", "--obs", "b", "--nav", "n", nullptr}), "coordonnées exigées");
    gnet_args p = {0};
    int r = parse(&p, (char *[]){"--obs", "a", "--obs", "b", "--nav", "n", "--coords", "c.csv", "--max-km", "150",
                                 "--elev", "12", "--systems", "G", "--start", "10", "--end", "20", nullptr});
    CHECK(r == 0, "options complètes");
    if (r == 0) {
        CHECK(p.n_obs == 2 && !strcmp(p.obs[0], "a") && !strcmp(p.obs[1], "b"), "obs");
        CHECK(p.has_max_km && p.max_km == 150.0 && p.has_elev && p.elev == 12.0 && p.has_start && p.start == 10.0 &&
                  p.has_end && p.end == 20.0,
              "max_km, elev, start, end");
    }
    gnet_args_free(&p);
    CHECK(parse_ok((char *[]){"--obs", "a", "--obs", "b", "--nav", "n", "--approx", nullptr}), "--approx");
    CHECK(!parse_ok((char *[]){"--max-km", "loin", nullptr}), "--max-km loin");
    CHECK(!parse_ok((char *[]){"--inconnue", "1", nullptr}), "option inconnue");

    gc_constellation sys[8];
    size_t ns = 0;
    ge_ds e = {0};
    CHECK(gnet_parse_systems("G,E", sys, &ns, &e) == 0 && ns == 2 && sys[0] == GC_GPS && sys[1] == GC_GALILEO, "G,E");
    ge_ds_free(&e);
    CHECK(gnet_parse_systems("R", sys, &ns, &e) != 0, "R refusé");
    ge_ds_free(&e);

    const char *t = "station,x,y,z\n# commentaire\nTLSE00FRA, 1, 2, 3\n\nmars,4,5,6 # fin\n";
    gnet_coord *c = nullptr;
    size_t nc = 0;
    r = gnet_parse_coords(t, strlen(t), &c, &nc, &e);
    ge_ds_free(&e);
    CHECK(r == 0 && nc == 2, "coordonnées");
    if (r == 0 && nc == 2) {
        /* BTreeMap : MARS avant TLSE */
        CHECK(!strcmp(c[0].name, "MARS") && c[0].xyz[0] == 4.0 && c[0].xyz[1] == 5.0 && c[0].xyz[2] == 6.0, "MARS");
        CHECK(!strcmp(c[1].name, "TLSE") && c[1].xyz[0] == 1.0 && c[1].xyz[1] == 2.0 && c[1].xyz[2] == 3.0, "TLSE");
    }
    gnet_coords_free(c, nc);
    c = nullptr;
    nc = 0;
    r = gnet_parse_coords("TLSE,1,2\n", 9, &c, &nc, &e);
    ge_ds_free(&e);
    CHECK(r != 0, "trois coordonnées exigées");
    gnet_coords_free(c, nc);
}

/* ------------------------------------------------------------------ triangle simulé */

static bool write_file(const char *dir, const char *name, const char *s, size_t n)
{
    char path[4200];
    if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, name) >= sizeof path) return false;
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    bool ok = fwrite(s ? s : "", 1, n, fp) == n;
    ok = fclose(fp) == 0 && ok;
    return ok;
}

static void sig_text(ge_ds *d, char kind, gc_signal s)
{
    ge_ds_ch(d, kind);
    ge_ds_uint(d, s.band, 0, false);
    ge_ds_cp(d, s.attr);
}

/* `triangle(dir, duration_s)` de l'essai Rust : trois bases à 30 km, hauteurs d'antenne
 * 0, 1,5 et 3 m, position approchée fausse de 50 cm dans l'en-tête. */
static bool triangle(const char *dir, double duration_s)
{
    ge_sim_config world;
    ge_sim_config_default(&world);
    world.duration_s = duration_s;
    world.interval_s = 30.0;
    world.seed = 31;
    ge_geodetic centre = world.marker;
    ge_simnet_config cfg;
    ge_simnet_config_new(&cfg, centre, &world);
    ge_atmosphere a = cfg.atmosphere;
    double *pts = nullptr;
    size_t np = 0;
    if (ge_simnet_triangle(30.0, &pts, &np) != GC_OK || np != 3) {
        free(pts);
        return false;
    }
    ge_net_receiver rs[3] = {0};
    bool ok = true;
    for (size_t k = 0; k < 3 && ok; k++) {
        char name[8];
        snprintf(name, sizeof name, "B%03zu", k + 1);
        ok = ge_net_receiver_base(name, strlen(name), ge_atmosphere_geodetic_at(&a, pts[2 * k], pts[2 * k + 1], 100.0),
                                  &rs[k]) == GC_OK;
        rs[k].arp_h = 1.5 * (double)k;
    }
    free(pts);
    cfg.receivers = rs;
    cfg.n_receivers = 3;
    ge_network_run run = {0};
    ge_network_truth truth = {0};
    ok = ok && ge_simnet_simulate(&cfg, &run) == GC_OK;
    double created = ge_epoch_to_unix_utc(cfg.world.start, nullptr);
    ok = ok && ge_network_truth_from_run(&cfg, &run, &truth) == GC_OK;
    ge_ds coords = {0};
    ge_ds_cat(&coords, "station,x,y,z\n");
    for (size_t k = 0; ok && k < run.n_receivers; k++) {
        const ge_receiver_run *rr = &run.receivers[k];
        ge_sim_config w;
        ok = ge_simnet_receiver_config(&cfg, k, &w) == GC_OK;
        if (!ok) break;
        double m[3];
        ge_geodetic_to_ecef(rr->receiver.marker, m);
        ge_rinex_obs_header h = {0};
        const char *rname = rr->receiver.name.s ? rr->receiver.name.s : "";
        h.marker.s = strdup(rname);
        h.marker.len = strlen(rname);
        h.receiver_type.s = strdup("RTKC GNSS-SIM");
        h.receiver_type.len = strlen("RTKC GNSS-SIM");
        ok = h.marker.s && h.receiver_type.s;
        h.antenna_delta_hen[0] = w.arp_offset_enu[2];
        h.has_interval = true;
        h.interval = 30.0;
        h.has_approx_xyz = true;
        h.approx_xyz[0] = m[0] + 0.4;
        h.approx_xyz[1] = m[1];
        h.approx_xyz[2] = m[2] - 0.3;
        for (size_t si = 0; ok && si < w.n_signals; si++) {
            const ge_sim_signals *sg = &w.signals[si];
            ok = ge_rinex_obs_header_add_sys(&h, sg->sys) == GC_OK;
            for (size_t q = 0; ok && q < sg->n; q++)
                for (int z = 0; ok && z < 2; z++) {
                    ge_ds t = {0};
                    sig_text(&t, z ? 'L' : 'C', sg->sigs[q]);
                    ok = !t.oom && ge_rinex_obs_header_add_type(&h, sg->sys, t.s, t.len) == GC_OK;
                    ge_ds_free(&t);
                }
        }
        ge_string text = {0};
        ok = ok && ge_write_rinex_obs_dated(&h, rr->obs, rr->n, created, &text) == GC_OK;
        char fname[64];
        snprintf(fname, sizeof fname, "%s.obs", rname);
        ok = ok && write_file(dir, fname, text.s, text.len);
        ge_string_free(&text);
        ge_rinex_obs_header_free(&h);
        ge_ds_cat(&coords, rname);
        for (int z = 0; z < 3; z++) {
            ge_ds_ch(&coords, ',');
            ge_ds_fixed(&coords, m[z], 0, 4);
        }
        ge_ds_ch(&coords, '\n');
    }
    ge_string nav = {0}, tj = {0};
    ok = ok && ge_write_rinex_nav_dated(&run.nav, GE_RINEX_V304, created, &nav) == GC_OK &&
         write_file(dir, "brdc.nav", nav.s, nav.len);
    ok = ok && ge_network_truth_to_json(&truth, &tj) == GC_OK && write_file(dir, "truth.json", tj.s, tj.len);
    ok = ok && !coords.oom && write_file(dir, "coordonnees.csv", coords.s, coords.len);
    ge_string_free(&nav);
    ge_string_free(&tj);
    ge_ds_free(&coords);
    ge_network_truth_free(&truth);
    ge_network_run_free(&run);
    for (size_t k = 0; k < 3; k++) ge_net_receiver_free(&rs[k]);
    return ok;
}

static void remove_dir(const char *dir)
{
    const char *names[] = {"B001.obs", "B002.obs", "B003.obs", "brdc.nav", "truth.json", "coordonnees.csv",
                           "corrections.csv"};
    char path[4200];
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, names[i]) >= sizeof path) continue;
        if (unlink(path) != 0 && errno != ENOENT) fprintf(stderr, "unlink %s : %s\n", path, strerror(errno));
    }
    if (rmdir(dir) != 0) fprintf(stderr, "rmdir %s : %s\n", dir, strerror(errno));
}

static void triangle_simule_sur_fichiers(void)
{
    const char *base = getenv("TMPDIR");
    char dir[4096];
    snprintf(dir, sizeof dir, "%s/gnet-essai-XXXXXX", base && *base ? base : "/tmp");
    if (!mkdtemp(dir)) {
        CHECK(false, "mkdtemp : %s", strerror(errno));
        return;
    }
    CHECK(triangle(dir, 2400.0), "triangle simulé écrit");
    char csv[4200];
    snprintf(csv, sizeof csv, "%s/corrections.csv", dir);
    gnet_args p = {0};
    int r = parse(&p, (char *[]){"--dir", dir, "--corrections", csv, nullptr});
    CHECK(r == 0, "--dir");
    CHECK(p.n_obs == 3, "trois bases");
    CHECK(p.truth != nullptr, "vérité trouvée");
    jv *rep = nullptr;
    bool accepted = false;
    ge_ds e = {0};
    r = r == 0 ? gnet_run(&p, &rep, &accepted, &e) : -1;
    CHECK(r == 0, "run : %s", e.s ? e.s : "");
    ge_ds_free(&e);
    double start = NAN;
    if (r == 0) {
        ge_ds s = {0};
        gnet_summary(rep, &s);
        fputs(s.s ? s.s : "", stderr);
        ge_ds_free(&s);
        CHECK(accepted, "accepté");
        CHECK(is(jv_get(rep, "accepted"), "true"), "accepted");
        CHECK(is(jv_get(rep, "l2_plan"), "\"W\""), "l2_plan");
        CHECK(is(jv_get(rep, "l2_rule"), "\"suivi\""), "l2_rule");
        CHECK(is(jv_get(rep, "l2_stations"), "{}"), "l2_stations");
        const jv *suivi = jv_get(rep, "l2_tracked");
        CHECK(jv_is_obj(suivi) && jv_len(suivi) == 3, "l2_tracked");
        for (size_t i = 0; i < jv_len(suivi); i++) {
            const jv *v = jv_at(suivi, i);
            CHECK(u(jv_at(v, 0)) > 500 && u(jv_at(v, 0)) != UINT64_MAX && u(jv_at(v, 1)) > 500 &&
                      u(jv_at(v, 1)) != UINT64_MAX,
                  "l2_tracked %zu", i);
        }
        CHECK(is(jv_get(rep, "epochs"), "81"), "epochs");
        CHECK(is(jv_get(rep, "interval_s"), "30.0"), "interval_s");
        CHECK(jv_len(jv_get(rep, "links")) == 3, "links");
        CHECK(jv_len(jv_get(rep, "triangles")) == 1, "triangles");
        const jv *t = jv_get(rep, "truth");
        CHECK(u(jv_get(t, "wl_wrong")) == 0 && u(jv_get(t, "nl_wrong")) == 0, "aucun entier faux");
        CHECK(u(jv_get(t, "corrections")) > 500 && u(jv_get(t, "corrections")) != UINT64_MAX, "corrections");
        CHECK(f(jv_get(t, "iono_rms_m")) < 0.015, "iono_rms_m");
        CHECK(f(jv_get(t, "nondisp_rms_m")) < 0.020, "nondisp_rms_m");
        const jv *cl = jv_get(rep, "closure");
        CHECK(is(jv_get(cl, "nl_failed"), "0"), "nl_failed");
        CHECK(is(jv_get(cl, "wl_no_majority"), "0"), "wl_no_majority");
        CHECK(is(jv_get(cl, "no_majority"), "{}"), "no_majority");
        const jv *tri0 = jv_at(jv_get(rep, "triangles"), 0);
        CHECK(is(jv_get(tri0, "nl_no_majority"), "0"), "nl_no_majority");
        const char *ks[2] = {"wl_too_few", "nl_too_few"};
        for (size_t i = 0; i < 2; i++) {
            const jv *tf = jv_get(cl, "too_few");
            CHECK(jv_is_obj(tf), "too_few");
            uint64_t sum = 0;
            for (size_t q = 0; q < jv_len(tf); q++) sum += u(jv_at(jv_at(tf, q), i));
            CHECK(u(jv_get(cl, ks[i])) == sum, "%s = somme par constellation", ks[i]);
            CHECK(u(jv_get(tri0, ks[i])) == u(jv_get(cl, ks[i])), "%s du triangle", ks[i]);
        }
        CHECK(u(jv_get(cl, "nl_checked")) > 300 && u(jv_get(cl, "nl_checked")) != UINT64_MAX, "nl_checked");
        const jv *links = jv_get(rep, "links");
        for (size_t i = 0; i < jv_len(links); i++) {
            const jv *l = jv_at(links, i);
            CHECK(f(jv_get(l, "nl_pct")) > 40.0, "nl_pct");
            CHECK(is(jv_get(l, "signals"), "\"G 1C+2W, E 1C+5Q\""), "signals");
            CHECK(is(jv_get(l, "in_triangle"), "true"), "in_triangle");
        }
        CHECK(f(jv_get(jv_get(rep, "cost"), "ms_per_epoch")) > 0.0, "ms_per_epoch");
        start = f(jv_get(rep, "start_gps_s"));
        FILE *fp = fopen(csv, "rb");
        CHECK(fp != nullptr, "corrections.csv");
        if (fp) {
            char line[512];
            size_t n = 0;
            bool head = false;
            while (fgets(line, sizeof line, fp)) {
                if (n == 0) head = !strncmp(line, "gps_s,base_a,base_b,sat,ref,wl,n1,", 34);
                if (strchr(line, '\n')) n++;
            }
            CHECK(!ferror(fp), "lecture de corrections.csv");
            CHECK(fclose(fp) == 0, "fclose");
            CHECK(n > 500, "lignes de corrections : %zu", n);
            CHECK(head, "en-tête des corrections");
        }
    }
    jv_free(rep);
    rep = nullptr;
    /* Sans coordonnées publiées : refus. */
    char coords[4200];
    snprintf(coords, sizeof coords, "%s/coordonnees.csv", dir);
    CHECK(unlink(coords) == 0, "unlink coordonnees.csv");
    r = gnet_run(&p, &rep, &accepted, &e);
    CHECK(r != 0, "refus sans coordonnées");
    ge_ds_free(&e);
    jv_free(rep);
    rep = nullptr;
    gnet_args_free(&p);
    /* Fenêtre : la première demi-heure seulement. */
    CHECK(triangle(dir, 2400.0), "triangle réécrit");
    char end[64];
    snprintf(end, sizeof end, "%.17g", start + 600.0);
    gnet_args p2 = {0};
    r = parse(&p2, (char *[]){"--dir", dir, "--end", end, nullptr});
    CHECK(r == 0, "--end");
    r = r == 0 ? gnet_run(&p2, &rep, &accepted, &e) : -1;
    CHECK(r == 0, "run fenêtre : %s", e.s ? e.s : "");
    ge_ds_free(&e);
    if (r == 0) CHECK(is(jv_get(rep, "epochs"), "21"), "21 époques");
    jv_free(rep);
    gnet_args_free(&p2);
    remove_dir(dir);
}

/* ------------------------------------------------------------------ messages de serde_json */

static void serde(void)
{
    struct {
        const char *json, *msg;
    } cas[] = {
        /* relevés sur gnss-net (Rust) le 28/11/2026, fichier de vérité abîmé */
        {"{\"format\": 3}", "invalid type: integer `3`, expected a string at line 1 column 12"},
        {"", "EOF while parsing a value at line 1 column 0"},
        {"{\"format\": 1.5}", "invalid type: floating point `1.5`, expected a string at line 1 column 14"},
        {"{}", "missing field `format` at line 1 column 2"},
        {"[]", "invalid length 0, expected struct NetworkTruth with 15 elements at line 1 column 2"},
        {"{\"format\":\"a\",\"format\":\"b\"}", "duplicate field `format` at line 1 column 22"},
        {"{\"format\":\"a\"\n,\"start_utc\":-0}", "invalid type: floating point `-0.0`, expected a string at line 2 column 15"},
        {"{\"zz\":[1,{\"a\":[]}],\"format\":\"\\ud800\"}", "unexpected end of hex escape at line 1 column 36"},
        {"{\"format\":\"x\"} x", "missing field `start_utc` at line 1 column 14"},
        {"nul", "EOF while parsing a value at line 1 column 3"},
        {"{\"format\":\"\xff\"}", "invalid unicode code point at line 1 column 12"},
    };
    for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
        ge_ds m = {0};
        int r = gnet_truth_serde_check((const uint8_t *)cas[i].json, strlen(cas[i].json), &m);
        CHECK(r == -1 && m.s && !strcmp(m.s, cas[i].msg), "serde %zu : %s (attendu %s)", i, m.s ? m.s : "(accepté)",
              cas[i].msg);
        ge_ds_free(&m);
    }
    struct {
        double v;
        const char *s;
    } z[] = {{1.5, "1.5"}, {-0.0, "-0.0"}, {3.0, "3.0"}, {1e16, "1e+16"}, {1e15, "1000000000000000.0"},
             {1e-5, "0.00001"}, {1e-6, "1e-6"}, {5e-324, "5e-324"}, {6.62607015e-34, "6.62607015e-34"},
             {5.444310685350916e+14, "544431068535091.6"}, {1.7976931348623157e308, "1.7976931348623157e+308"},
             {0.1, "0.1"}, {123456.789, "123456.789"}};
    for (size_t i = 0; i < sizeof z / sizeof z[0]; i++) {
        ge_ds d = {0};
        gnet_zmij(&d, z[i].v);
        CHECK(d.s && !strcmp(d.s, z[i].s), "zmij %s : %s", z[i].s, d.s ? d.s : "");
        ge_ds_free(&d);
    }
}

int main(void)
{
    options();
    serde();
    triangle_simule_sur_fichiers();
    printf("test-gnss-net : %d vérifications, %d échec(s)\n", checks, failed);
    return failed ? 1 : 0;
}
