/* Gestionnaires du corpus : crs/transfo (1021, 1023, 1025, 1026, 1027). */
#include "gc_test/harness.h"

#include <string.h>

static void err_write(sb_t *out, const gc_transfo_error *e)
{
    sb_tok(out, "E");
    sb_u(out, (uint64_t)e->kind);
    bool has_champ = e->kind == GC_TRANSFO_HORS_PLAGE || e->kind == GC_TRANSFO_NON_FINI ||
                     e->kind == GC_TRANSFO_ENTIER_TROP_GRAND || e->kind == GC_TRANSFO_NOM_INVALIDE;
    if (has_champ)
        sb_xs(out, e->champ);
    else
        sb_none(out);
    sb_f(out, e->kind == GC_TRANSFO_HORS_PLAGE ? e->valeur : 0.0);
    sb_u(out, e->kind == GC_TRANSFO_ENTIER_TROP_GRAND ? e->valeur_u : 0);
    sb_u(out, e->kind == GC_TRANSFO_ENTIER_TROP_GRAND ? e->bits : 0);
    sb_u(out, e->kind == GC_TRANSFO_MAUVAIS_TYPE ? e->msg_type : 0);
    char msg[1024];
    size_t n = gc_transfo_error_format(e, msg, sizeof msg);
    sb_x(out, msg, n < sizeof msg ? n : sizeof msg - 1);
}

static void name_read(tr_t *in, char *dst, size_t *len)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    if (n >= GC_TRANSFO_NAME_CAP) {
        /* Nom trop long pour la structure C : invalide de toute façon (voir gc_transfo.h). */
        n = GC_TRANSFO_NAME_CAP;
        memcpy(dst, d, GC_TRANSFO_NAME_CAP);
        *len = n;
        return;
    }
    memcpy(dst, d, n);
    dst[n] = 0;
    *len = n;
}

static void h_read(tr_t *in, gc_helmert1021 *m)
{
    memset(m, 0, sizeof *m);
    name_read(in, m->source_name, &m->source_name_len);
    name_read(in, m->target_name, &m->target_name_len);
    m->system_id = (uint8_t)tr_u(in);
    m->utilized_msgs = (uint16_t)tr_u(in);
    m->plate_number = (uint8_t)tr_u(in);
    m->computation = (uint8_t)tr_u(in);
    m->height_indicator = (uint8_t)tr_u(in);
    double *f[11] = {&m->validity_lat_deg, &m->validity_lon_deg, &m->validity_dlat_deg,
                     &m->validity_dlon_deg, &m->dx_m, &m->dy_m, &m->dz_m, &m->r1_arcsec,
                     &m->r2_arcsec, &m->r3_arcsec, &m->ds_ppm};
    for (int k = 0; k < 11; k++) *f[k] = tr_f(in);
    bool *h[4] = {&m->has_source_a_m, &m->has_source_b_m, &m->has_target_a_m, &m->has_target_b_m};
    double *v[4] = {&m->source_a_m, &m->source_b_m, &m->target_a_m, &m->target_b_m};
    for (int k = 0; k < 4; k++) {
        *h[k] = !tr_none(in);
        if (*h[k]) *v[k] = tr_f(in);
    }
    m->hor_quality = (uint8_t)tr_u(in);
    m->ver_quality = (uint8_t)tr_u(in);
}

static void h_write(sb_t *out, const gc_helmert1021 *m)
{
    sb_x(out, m->source_name, m->source_name_len);
    sb_x(out, m->target_name, m->target_name_len);
    sb_u(out, m->system_id);
    sb_u(out, m->utilized_msgs);
    sb_u(out, m->plate_number);
    sb_u(out, m->computation);
    sb_u(out, m->height_indicator);
    const double f[11] = {m->validity_lat_deg, m->validity_lon_deg, m->validity_dlat_deg,
                          m->validity_dlon_deg, m->dx_m, m->dy_m, m->dz_m, m->r1_arcsec,
                          m->r2_arcsec, m->r3_arcsec, m->ds_ppm};
    for (int k = 0; k < 11; k++) sb_f(out, f[k]);
    sb_of(out, m->has_source_a_m, m->source_a_m);
    sb_of(out, m->has_source_b_m, m->source_b_m);
    sb_of(out, m->has_target_a_m, m->target_a_m);
    sb_of(out, m->has_target_b_m, m->target_b_m);
    sb_u(out, m->hor_quality);
    sb_u(out, m->ver_quality);
}

static void r_read(tr_t *in, gc_residuals1023 *m)
{
    memset(m, 0, sizeof *m);
    m->system_id = (uint8_t)tr_u(in);
    m->horizontal_shift = tr_b(in);
    m->vertical_shift = tr_b(in);
    double *f[7] = {&m->origin_lat_deg, &m->origin_lon_deg, &m->spacing_lat_deg,
                    &m->spacing_lon_deg, &m->mean_dlat_arcsec, &m->mean_dlon_arcsec,
                    &m->mean_dh_m};
    for (int k = 0; k < 7; k++) *f[k] = tr_f(in);
    for (int k = 0; k < GC_POINTS_GRILLE; k++) {
        m->points[k].dlat_arcsec = tr_f(in);
        m->points[k].dlon_arcsec = tr_f(in);
        m->points[k].dh_m = tr_f(in);
    }
    m->hor_interp = (uint8_t)tr_u(in);
    m->ver_interp = (uint8_t)tr_u(in);
    m->hor_quality = (uint8_t)tr_u(in);
    m->ver_quality = (uint8_t)tr_u(in);
    m->mjd = (uint16_t)tr_u(in);
}

static void r_write(sb_t *out, const gc_residuals1023 *m)
{
    sb_u(out, m->system_id);
    sb_b(out, m->horizontal_shift);
    sb_b(out, m->vertical_shift);
    const double f[7] = {m->origin_lat_deg,   m->origin_lon_deg,   m->spacing_lat_deg,
                         m->spacing_lon_deg,  m->mean_dlat_arcsec, m->mean_dlon_arcsec,
                         m->mean_dh_m};
    for (int k = 0; k < 7; k++) sb_f(out, f[k]);
    for (int k = 0; k < GC_POINTS_GRILLE; k++) {
        sb_f(out, m->points[k].dlat_arcsec);
        sb_f(out, m->points[k].dlon_arcsec);
        sb_f(out, m->points[k].dh_m);
    }
    sb_u(out, m->hor_interp);
    sb_u(out, m->ver_interp);
    sb_u(out, m->hor_quality);
    sb_u(out, m->ver_quality);
    sb_u(out, m->mjd);
}

static void p5_read(tr_t *in, gc_projection1025 *m)
{
    m->system_id = (uint8_t)tr_u(in);
    m->projection_type = (uint8_t)tr_u(in);
    m->lat_origin_deg = tr_f(in);
    m->lon_origin_deg = tr_f(in);
    m->scale_ppm = tr_f(in);
    m->false_easting_m = tr_f(in);
    m->false_northing_m = tr_f(in);
}

static void p5_write(sb_t *out, const gc_projection1025 *m)
{
    sb_u(out, m->system_id);
    sb_u(out, m->projection_type);
    sb_f(out, m->lat_origin_deg);
    sb_f(out, m->lon_origin_deg);
    sb_f(out, m->scale_ppm);
    sb_f(out, m->false_easting_m);
    sb_f(out, m->false_northing_m);
}

static void p6_read(tr_t *in, gc_lcc2sp1026 *m)
{
    m->system_id = (uint8_t)tr_u(in);
    m->projection_type = (uint8_t)tr_u(in);
    m->lat_false_origin_deg = tr_f(in);
    m->lon_false_origin_deg = tr_f(in);
    m->lat_sp1_deg = tr_f(in);
    m->lat_sp2_deg = tr_f(in);
    m->easting_false_origin_m = tr_f(in);
    m->northing_false_origin_m = tr_f(in);
}

static void p6_write(sb_t *out, const gc_lcc2sp1026 *m)
{
    sb_u(out, m->system_id);
    sb_u(out, m->projection_type);
    sb_f(out, m->lat_false_origin_deg);
    sb_f(out, m->lon_false_origin_deg);
    sb_f(out, m->lat_sp1_deg);
    sb_f(out, m->lat_sp2_deg);
    sb_f(out, m->easting_false_origin_m);
    sb_f(out, m->northing_false_origin_m);
}

static void p7_read(tr_t *in, gc_oblique_mercator1027 *m)
{
    m->system_id = (uint8_t)tr_u(in);
    m->projection_type = (uint8_t)tr_u(in);
    m->rectification = tr_b(in);
    m->lat_center_deg = tr_f(in);
    m->lon_center_deg = tr_f(in);
    m->azimuth_deg = tr_f(in);
    m->diff_arsg_deg = tr_f(in);
    m->scale_ppm = tr_f(in);
    m->easting_center_m = tr_f(in);
    m->northing_center_m = tr_f(in);
}

static void p7_write(sb_t *out, const gc_oblique_mercator1027 *m)
{
    sb_u(out, m->system_id);
    sb_u(out, m->projection_type);
    sb_b(out, m->rectification);
    sb_f(out, m->lat_center_deg);
    sb_f(out, m->lon_center_deg);
    sb_f(out, m->azimuth_deg);
    sb_f(out, m->diff_arsg_deg);
    sb_f(out, m->scale_ppm);
    sb_f(out, m->easting_center_m);
    sb_f(out, m->northing_center_m);
}

/* Encodeurs : sortie, puis contrôle des tampons trop petits sur un succès. */
#define ENC_HANDLER(NAME, T, READ, FN)                                                         \
    static int NAME##_ctx(const void *ctx, uint8_t *out, size_t cap, size_t *len)             \
    {                                                                                          \
        gc_transfo_error e;                                                                    \
        return FN(ctx, out, cap, len, &e);                                                     \
    }                                                                                          \
    static bool NAME(tr_t *in, sb_t *out)                                                      \
    {                                                                                          \
        T *m = case_alloc(sizeof *m);                                                          \
        memset(m, 0, sizeof *m);                                                               \
        READ(in, m);                                                                           \
        uint8_t buf[GC_TRANSFO_MAX_LEN];                                                       \
        size_t len;                                                                            \
        gc_transfo_error e;                                                                    \
        int rc = FN(m, buf, sizeof buf, &len, &e);                                             \
        if (rc == GC_OK) {                                                                     \
            sb_x(out, buf, len);                                                               \
            check_caps(#FN, NAME##_ctx, m, len);                                               \
        } else if (rc == GC_ERR_DOMAIN) {                                                      \
            err_write(out, &e);                                                                \
            /* Une erreur du domaine l'emporte sur un tampon nul. */                           \
            size_t l2;                                                                         \
            C_CHECK(FN(m, nullptr, 0, &l2, &e) == GC_ERR_DOMAIN, #FN " : erreur avant tampon");   \
        } else {                                                                               \
            return false;                                                                      \
        }                                                                                      \
        return true;                                                                           \
    }

ENC_HANDLER(h_enc1021, gc_helmert1021, h_read, gc_encode_1021)
ENC_HANDLER(h_enc1023, gc_residuals1023, r_read, gc_encode_1023)
ENC_HANDLER(h_enc1025, gc_projection1025, p5_read, gc_encode_1025)
ENC_HANDLER(h_enc1026, gc_lcc2sp1026, p6_read, gc_encode_1026)
ENC_HANDLER(h_enc1027, gc_oblique_mercator1027, p7_read, gc_encode_1027)

#define DEC_HANDLER(NAME, T, WRITE, FN)                                                        \
    static bool NAME(tr_t *in, sb_t *out)                                                      \
    {                                                                                          \
        size_t n;                                                                              \
        uint8_t *d = tr_x(in, &n);                                                             \
        T *m = case_alloc(sizeof *m);                                                          \
        gc_transfo_error e;                                                                    \
        int rc = FN(d, n, m, &e);                                                              \
        if (rc == GC_OK)                                                                       \
            WRITE(out, m);                                                                     \
        else if (rc == GC_ERR_DOMAIN)                                                          \
            err_write(out, &e);                                                                \
        else                                                                                   \
            return false;                                                                      \
        return true;                                                                           \
    }

DEC_HANDLER(h_dec1021, gc_helmert1021, h_write, gc_decode_1021)
DEC_HANDLER(h_dec1023, gc_residuals1023, r_write, gc_decode_1023)
DEC_HANDLER(h_dec1025, gc_projection1025, p5_write, gc_decode_1025)
DEC_HANDLER(h_dec1026, gc_lcc2sp1026, p6_write, gc_decode_1026)
DEC_HANDLER(h_dec1027, gc_oblique_mercator1027, p7_write, gc_decode_1027)

static bool h_dec_transfo(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_transfo_message *m = case_alloc(sizeof *m);
    gc_transfo_error e;
    int rc = gc_decode_transfo(d, n, m, &e);
    if (rc == GC_ERR_DOMAIN) {
        err_write(out, &e);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_u(out, (uint64_t)m->kind);
    switch (m->kind) {
    case GC_TRANSFO_HELMERT: h_write(out, &m->u.helmert); break;
    case GC_TRANSFO_RESIDUALS: r_write(out, &m->u.residuals); break;
    case GC_TRANSFO_PROJECTION: p5_write(out, &m->u.projection); break;
    case GC_TRANSFO_LCC2SP: p6_write(out, &m->u.lcc2sp); break;
    case GC_TRANSFO_OBLIQUE_MERCATOR: p7_write(out, &m->u.oblique_mercator); break;
    default: return false;
    }
    return true;
}

const handler_t TRANSFO_HANDLERS[] = {
    {"encode_1021", h_enc1021}, {"encode_1023", h_enc1023}, {"encode_1025", h_enc1025},
    {"encode_1026", h_enc1026}, {"encode_1027", h_enc1027}, {"decode_1021", h_dec1021},
    {"decode_1023", h_dec1023}, {"decode_1025", h_dec1025}, {"decode_1026", h_dec1026},
    {"decode_1027", h_dec1027}, {"decode_transfo", h_dec_transfo}, {nullptr, nullptr},
};
