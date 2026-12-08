/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* espace-rover/rover (main.rs) : Rover de RTK Community pour ordinateur. Récepteur en série ou TCP,
 * corrections NTRIP, NMEA TCP et UDP pour QGIS, API locale ; `--check` vérifie la
 * configuration. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rover/rv_config.h"
#include "rover/rv_rt.h"

static const char USAGE[] =
    "usage : rtkc-rover [--config <rover.toml>] [--check]\n"
    "  --config   fichier de configuration (défaut : $ROVER_CONFIG, sinon ./rover.toml)\n"
    "  --check    vérifie la configuration (et la lecture du mot de passe, sans l'afficher) et s'arrête";

char *rv_parent_dir(const char *path);

static int fail(ge_ds *e)
{
    ge_ds o = {0};
    rv_err_debug(&o, e->s ? e->s : "", e->len);
    fprintf(stderr, "Error: %.*s\n", (int)o.len, o.s ? o.s : "");
    ge_ds_free(&o);
    ge_ds_free(e);
    return 1;
}

static bool load_secret(const rv_ostr *f, const rv_ostr *v, const char *base, ge_ds *err)
{
    bool has;
    ge_ds val = {0};
    bool ok = rv_secret_load(f, v, base, &has, &val, err);
    if (val.s) cp_memzero_secure(val.s, val.len);
    ge_ds_free(&val);
    return ok;
}

static int check_config(const char *path)
{
    rv_config c;
    ge_ds e = {0};
    if (!rv_config_load(path, &c, &e)) return fail(&e);
    if (!rv_config_validate(&c, &e)) {
        rv_config_free(&c);
        return fail(&e);
    }
    char *base = rv_parent_dir(path);
    ge_ds l = {0};
    printf("%s : configuration valide\n", path);
    rv_receiver_label(&l, &c.receiver);
    printf("  récepteur  %.*s\n", (int)l.len, l.s);
    ge_ds_free(&l);
    if (!c.has_ntrip)
        printf("  corrections  aucune\n");
    else {
        rv_ntrip_label(&l, &c.ntrip);
        printf("  corrections  %.*s\n", (int)l.len, l.s);
        ge_ds_free(&l);
        if (rv_secret_is_set(&c.ntrip.password_file, &c.ntrip.password_env)) {
            fflush(stdout);
            if (!load_secret(&c.ntrip.password_file, &c.ntrip.password_env, base, &e)) {
                free(base);
                rv_config_free(&c);
                return fail(&e);
            }
            printf("    mot de passe lisible\n");
        }
        if (c.ntrip.send_gga)
            printf("    position envoyée au caster toutes les %llu s (attente d'une position : %llu s au plus)\n",
                   (unsigned long long)c.ntrip.gga_interval_s, (unsigned long long)c.ntrip.wait_position_s);
        else
            printf("    position jamais envoyée au caster\n");
    }
    for (size_t i = 0; i < c.n_nmea; i++) {
        rv_nmea_out_label(&l, &c.nmea[i]);
        if (c.nmea[i].kind == RV_OUT_TCP_SERVER || c.nmea[i].kind == RV_OUT_GPSD)
            printf("  sortie  %.*s (%llu clients au plus)\n", (int)l.len, l.s, (unsigned long long)c.nmea[i].max_clients);
        else
            printf("  sortie  %.*s\n", (int)l.len, l.s);
        ge_ds_free(&l);
    }
    if (c.has_ntrip_server) {
        rv_ntrip_server_label(&l, &c.ntrip_server);
        printf("  sortie  %.*s%s\n", (int)l.len, l.s, c.ntrip_server.tls ? ", TLS" : "");
        ge_ds_free(&l);
        fflush(stdout);
        if (!load_secret(&c.ntrip_server.password_file, &c.ntrip_server.password_env, base, &e)) {
            free(base);
            rv_config_free(&c);
            return fail(&e);
        }
        printf("    mot de passe de la source lisible\n");
    }
    if (c.api.enabled) printf("  api  http://%.*s/api/v1/position\n", (int)c.api.listen_n, c.api.listen);
    if (c.has_hub) {
        rv_hub_label(&l, &c.hub);
        printf("  %.*s  événements %s\n", (int)l.len, l.s, c.hub.events ? "suivis" : "désactivés");
        ge_ds_free(&l);
    }
    ge_ds open = {0};
    (void)rv_config_open_to_network(&c, &open);
    for (size_t a = 0, k = 0; k < open.len; k++)
        if (open.s[k] == '\n') {
            printf("  attention : %.*s ouvert au réseau local\n", (int)(k - a), open.s + a);
            a = k + 1;
        }
    ge_ds_free(&open);
    free(base);
    rv_config_free(&c);
    return 0;
}

int main(int argc, char **argv)
{
    rv_log_init();
    const char *env = getenv("ROVER_CONFIG");
    const char *config = env ? env : "rover.toml";
    bool check = false;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--config") || !strcmp(a, "-c")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --config attend un chemin\n");
                return 1;
            }
            config = argv[++i];
        } else if (!strcmp(a, "--check"))
            check = true;
        else if (!strcmp(a, "--version") || !strcmp(a, "-V")) {
            printf("Rover de RTK Community %s\n", RV_VERSION);
            return 0;
        } else {
            fprintf(stderr, "%s\n", USAGE);
            return 2;
        }
    }
    if (check) return check_config(config);
    return rv_run(config);
}
