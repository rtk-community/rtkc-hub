/* Service au contrat du caster : port de la logique de crates/gnss-vrs/src/service.rs
 * (requête, décision, réponse, triangle simulé de démonstration). */
#include "gnss_vrs/gv_service.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../../engine/src/ge_text.h"
#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_nmea.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_simnet.h"
#include "gnss_engine/ge_time.h"
#include "gv_outils.h"

const char GV_SOURCETABLE[] = "SOURCETABLE 200 OK\r\nServer: NTRIP gnss-vrs/0.1\r\nContent-Type: text/plain\r\n\r\n"
                              "STR;<LAT>/<LON>/<ALT>;VRS;RTCM 3.3;1005(1),1077(1),1097(1);2;GPS+GAL;VRS;XX;0.00;0.00;1;1;"
                              "gnss-vrs;none;B;N;3000;\r\nENDSOURCETABLE\r\n";
const size_t GV_SOURCETABLE_LEN = sizeof GV_SOURCETABLE - 1;

/* ---- Mémoire, triangle simulé -------------------------------------------------------------- */
void gv_memoire_free(gv_memoire *m)
{
    if (!m) return;
    ge_net_core_free(&m->core);
    ge_net_epoch_free(&m->epoch);
    ge_nav_store_free(&m->nav);
    free(m->coords);
    for (size_t i = 0; i < m->n_bases; i++)
        if (m->has_base[i]) ge_epoch_obs_free(&m->bases[i]);
    free(m->bases);
    free(m->has_base);
    memset(m, 0, sizeof *m);
}

void gv_exemple_free(gv_exemple *e)
{
    if (!e) return;
    gv_memoire_free(&e->memoire);
    ge_net_epoch_free(&e->debut);
}

bool gv_heure_memoire(const gv_memoire *m, int64_t *out)
{
    if (!m) return false;
    for (size_t i = 0; i < m->n_bases; i++)
        if (m->has_base[i]) {
            if (out) *out = gc_f64_as_i64(round(ge_epoch_to_unix_utc(m->bases[i].t, ge_leap_global())));
            return true;
        }
    return false;
}

static int clone_obs(const ge_epoch_obs *src, ge_epoch_obs *dst)
{
    *dst = (ge_epoch_obs){.t = src->t, .station_id = src->station_id};
    for (size_t i = 0; i < src->n_sats; i++)
        if (ge_epoch_obs_push(dst, &src->sats[i]) != GC_OK) {
            ge_epoch_obs_free(dst);
            return GC_ERR_NOMEM;
        }
    return GC_OK;
}

static int clone_epoch(const ge_net_epoch *s, ge_net_epoch *d)
{
    *d = (ge_net_epoch){0};
    d->links = calloc(s->n_links + 1, sizeof *d->links);
    d->failures = malloc((s->n_failures + 1) * sizeof *d->failures);
    if (!d->links || !d->failures) {
        ge_net_epoch_free(d);
        return GC_ERR_NOMEM;
    }
    for (size_t i = 0; i < s->n_links; i++) {
        d->links[i] = s->links[i];
        d->links[i].sats = malloc((s->links[i].n_corr + 1) * sizeof *d->links[i].sats);
        if (!d->links[i].sats) {
            d->n_links = i;
            ge_net_epoch_free(d);
            return GC_ERR_NOMEM;
        }
        if (s->links[i].n_corr) memcpy(d->links[i].sats, s->links[i].sats, s->links[i].n_corr * sizeof *d->links[i].sats);
        d->n_links = i + 1;
    }
    if (s->n_failures) memcpy(d->failures, s->failures, s->n_failures * sizeof *d->failures);
    d->n_failures = s->n_failures;
    return GC_OK;
}

static const ge_epoch_obs *obs_a(const ge_receiver_run *r, ge_epoch t)
{
    for (size_t k = 0; k < r->n; k++)
        if (fabs(ge_epoch_diff(r->obs[k].t, t)) < 1e-3) return &r->obs[k];
    return nullptr;
}

int gv_reseau_triangle(gv_exemple *out)
{
    if (!out) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    ge_geodetic centre = {gc_to_radians(43.6), gc_to_radians(1.4), 150.0};
    ge_sim_config world;
    ge_sim_config_default(&world);
    world.duration_s = 1200.0;
    world.interval_s = 30.0;
    world.seed = 42;
    world.noise_code = 0.0;
    world.noise_phase = 0.0;
    world.tides = false;
    world.windup = true;
    world.clk_rcv_s = 0.0;
    world.clk_rcv_drift = 0.0;
    ge_simnet_config cfg;
    ge_simnet_config_new(&cfg, centre, &world);
    cfg.atmosphere.iono.rays = GE_IONO_RAYS_PARALLEL;
    cfg.atmosphere.iono.has_bump = false;
    cfg.atmosphere.iono.has_wave = false;
    ge_atmosphere atmo = cfg.atmosphere;
    double *tri;
    size_t nt;
    int rc = ge_simnet_triangle(30.0 * sqrt(3.0), &tri, &nt);
    if (rc != GC_OK) return rc;
    ge_net_receiver rs[3];
    memset(rs, 0, sizeof rs);
    size_t nr = nt < 3 ? nt : 3;
    const char *noms[3] = {"B001", "B002", "B003"};
    for (size_t k = 0; k < nr && rc == GC_OK; k++)
        rc = ge_net_receiver_base(noms[k], 4, ge_atmosphere_geodetic_at(&atmo, tri[2 * k], tri[2 * k + 1], 150.0), &rs[k]);
    free(tri);
    for (size_t k = 0; k < nr; k++) rs[k].has_clock_s = true, rs[k].clock_s = 0.0;
    ge_geodetic point = ge_atmosphere_geodetic_at(&atmo, 3.0, -2.0, 150.0);
    ge_network_run run = {0};
    bool have_run = false;
    if (rc == GC_OK) {
        cfg.receivers = rs;
        cfg.n_receivers = nr;
        rc = ge_simnet_simulate(&cfg, &run);
        have_run = rc == GC_OK;
    }
    gv_memoire *m = &out->memoire;
    ge_net_station st[3];
    bool have_core = false;
    if (rc == GC_OK) {
        for (size_t k = 0; k < nr; k++) {
            double mk[3];
            ge_geodetic_to_ecef(rs[k].marker, mk);
            ge_net_station_new(&st[k], rs[k].name.s, rs[k].name.len, mk);
        }
        ge_net_config nc;
        ge_net_config_default(&nc);
        rc = ge_net_core_new(&m->core, &nc, st, nr);
        have_core = rc == GC_OK;
    }
    size_t n = SIZE_MAX;
    for (size_t r = 0; rc == GC_OK && r < run.n_receivers; r++)
        if (run.receivers[r].n < n) n = run.receivers[r].n;
    bool servable = rc == GC_OK && run.n_receivers > 0 && n > 0 && n != SIZE_MAX;
    bool has_ep = false;
    for (size_t k = 0; servable && rc == GC_OK && k < n; k++) {
        ge_epoch t = run.receivers[0].truth[k].t;
        const ge_epoch_obs *obs[3] = {nullptr, nullptr, nullptr};
        for (size_t r = 0; r < run.n_receivers && r < 3; r++) obs[r] = obs_a(&run.receivers[r], t);
        ge_net_epoch ep;
        rc = ge_net_core_process(&m->core, t, obs, run.n_receivers, &run.nav, &ep);
        if (rc != GC_OK) break;
        if (k == 0) rc = clone_epoch(&ep, &out->debut);
        if (has_ep) ge_net_epoch_free(&m->epoch);
        m->epoch = ep;
        has_ep = true;
        if (k + 1 == n && rc == GC_OK) {
            m->n_bases = run.n_receivers;
            m->bases = calloc(m->n_bases + 1, sizeof *m->bases);
            m->has_base = calloc(m->n_bases + 1, sizeof *m->has_base);
            if (!m->bases || !m->has_base) rc = GC_ERR_NOMEM;
            for (size_t r = 0; rc == GC_OK && r < m->n_bases; r++)
                if (obs[r]) {
                    rc = clone_obs(obs[r], &m->bases[r]);
                    m->has_base[r] = rc == GC_OK;
                }
        }
    }
    if (rc == GC_OK && servable)
        for (size_t l = 0; l < m->core.n_links; l++)
            if (!m->core.links[l].stats.has_first_nl_s) servable = false;
    if (rc == GC_OK && servable) {
        double mk[3][3];
        for (size_t k = 0; k < m->core.n_stations && k < 3; k++) memcpy(mk[k], m->core.stations[k].marker, sizeof mk[k]);
        int r = gv_plan_du_reseau((const double (*)[3])mk, m->core.n_stations, &m->plan);
        if (r != GC_OK) servable = false;
        else {
            m->n_coords = m->core.n_stations;
            m->coords = malloc((2 * m->n_coords + 1) * sizeof *m->coords);
            if (!m->coords) rc = GC_ERR_NOMEM;
            else gv_coordonnees(&m->plan, (const double (*)[3])mk, m->n_coords, m->coords);
        }
    }
    if (rc == GC_OK && servable) {
        ge_nav_store_free(&m->nav);
        m->nav = run.nav;
        memset(&run.nav, 0, sizeof run.nav);
        ge_nav_store_default(&run.nav);
        out->lat_deg = gc_to_degrees(point.lat);
        out->lon_deg = gc_to_degrees(point.lon);
        out->alt_m = point.h;
    }
    if (have_run) ge_network_run_free(&run);
    /* Le cœur emprunte les noms des stations aux récepteurs : on les lui laisse. */
    if (rc != GC_OK || !servable) {
        if (!have_core) memset(&m->core, 0, sizeof m->core);
        gv_exemple_free(out);
        for (size_t k = 0; k < nr; k++) ge_net_receiver_free(&rs[k]);
        return rc != GC_OK ? rc : GC_NONE;
    }
    /* Noms : recopiés dans des chaînes possédées par l'exemple (les récepteurs sont libérés). */
    for (size_t k = 0; k < m->core.n_stations; k++) {
        static const char *const NOMS[3] = {"B001", "B002", "B003"};
        m->core.stations[k].name = NOMS[k];
        m->core.stations[k].name_len = 4;
    }
    for (size_t k = 0; k < nr; k++) ge_net_receiver_free(&rs[k]);
    return GC_OK;
}

/* ---- Requête -------------------------------------------------------------------------------- */
void gv_tuile_deg(double lat_deg, double lon_deg, double *tlat, double *tlon)
{
    if (tlat) *tlat = round(lat_deg / GV_TUILE_DEG) * GV_TUILE_DEG;
    if (tlon) *tlon = round(lon_deg / GV_TUILE_DEG) * GV_TUILE_DEG;
}

uint16_t gv_identifiant_tuile(double lat_deg, double lon_deg)
{
    double la, lo;
    gv_tuile_deg(lat_deg, lon_deg, &la, &lo);
    uint64_t ilat = (uint64_t)gc_f64_as_i64(round(la / GV_TUILE_DEG));
    uint64_t ilon = (uint64_t)gc_f64_as_i64(round(lo / GV_TUILE_DEG));
    uint64_t h = (ilat * UINT64_C(0x9E3779B97F4A7C15)) ^ (ilon * UINT64_C(0xBF58476D1CE4E5B9));
    return (uint16_t)(h % 4094 + 1);
}

static bool commence_insensible(ge_sv s, const char *lit)
{
    size_t k = strlen(lit);
    if (s.n < k) return false;
    for (size_t i = 0; i < k; i++) {
        char c = s.p[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != lit[i]) return false;
    }
    return true;
}

gv_lecture gv_lire_requete(const char *s, size_t n)
{
    if (!s) s = "", n = 0;
    gv_lecture out = {.kind = GV_LECTURE_CHEMIN, .ntrip1 = true};
    size_t fin = 0;
    while (fin < n && s[fin] != '\n') fin++;
    ge_sv premiere = ge_sv_trim(ge_sv_of(s, fin));
    bool ntrip1 = true, apres = false, has_gga = false;
    gc_gga gga = {0};
    for (size_t a = fin + 1; fin < n && a <= n;) {
        size_t b = a;
        while (b < n && s[b] != '\n') b++;
        ge_sv ligne = ge_sv_trim(ge_sv_of(s + a, b - a));
        a = b + 1;
        if (ligne.n == 0) {
            apres = true;
        } else {
            if (!apres && commence_insensible(ligne, "ntrip-version:")) ntrip1 = false;
            if (apres && gc_parse_gga(ligne.p, ligne.n, &gga) == GC_OK) {
                has_gga = true;
                break;
            }
        }
        if (b >= n) break;
    }
    out.ntrip1 = ntrip1;
    ge_ws_iter w = ge_ws(premiere);
    ge_sv mot;
    if (!ge_ws_next(&w, &mot) || !ge_sv_eq(mot, "GET")) return out;
    ge_sv uri;
    if (!ge_ws_next(&w, &uri)) uri = ge_sv_cstr("/");
    size_t q = 0;
    while (q < uri.n && uri.p[q] != '?') q++;
    ge_sv chemin = ge_sv_of(uri.p, q);
    while (chemin.n && chemin.p[0] == '/') chemin.p++, chemin.n--;
    if (chemin.n == 0) {
        out.kind = GV_LECTURE_TABLE;
        return out;
    }
    ge_sv m[3];
    size_t nm = 0;
    for (size_t a = 0, b = 0; b <= chemin.n; b++)
        if (b == chemin.n || chemin.p[b] == '/') {
            if (nm < 3) m[nm] = ge_sv_of(chemin.p + a, b - a);
            nm++;
            a = b + 1;
        }
    if (nm < 2) return out;
    double lat, lon, alt = 100.0;
    if (!ge_parse_f64(m[0], &lat) || !(lat >= -90.0 && lat <= 90.0)) return out;
    if (!ge_parse_f64(m[1], &lon) || !(lon >= -180.0 && lon <= 180.0)) return out;
    double x;
    if (nm >= 3 && ge_parse_f64(m[2], &x)) alt = x;
    if (has_gga) {
        out.kind = GV_LECTURE_POINT;
        out.pos = (gv_position){gga.lat, gga.lon, gga.has_alt ? gga.alt_m : alt, ntrip1, true};
        return out;
    }
    if (!isfinite(alt)) return out;
    out.kind = GV_LECTURE_POINT;
    out.pos = (gv_position){lat, lon, alt, ntrip1, false};
    return out;
}

/* ---- Réponse --------------------------------------------------------------------------------- */
void gv_reponse_free(gv_reponse *r)
{
    if (!r) return;
    ge_string_free(&r->raison);
    if (r->has_qualite) gv_qualite_free(&r->qualite);
    free(r->rtcm);
    memset(r, 0, sizeof *r);
}

static int raison(gv_reponse *r, const char *prefixe, const char *t, size_t n)
{
    ge_ds d = {0};
    ge_ds_cat(&d, prefixe);
    ge_ds_catn(&d, t, n);
    ge_string_free(&r->raison);
    return gv_ds_give(&d, &r->raison);
}

static int appliquer_motif(gv_reponse *rep, gv_motif motif, const gv_qualite *q)
{
    switch (motif) {
    case GV_HORS_DU_RESEAU:
        rep->regle = "HORS";
        return raison(rep, "", "point hors du triangle", 22);
    case GV_TRIANGLE_OUVERT:
        rep->regle = "OUVERT";
        return raison(rep, "", "triangle non ferme", 18);
    case GV_TROP_PEU_DE_SATELLITES:
        rep->regle = "PEU";
        if (q->raison.len == 0) return raison(rep, "", "pas assez de satellites", 23);
        return raison(rep, "", q->raison.s, q->raison.len);
    }
    return GC_OK;
}

/* `juger_geo` / `servir_geo`. */
static int geo(const gv_memoire *mem, double lat, double lon, double alt, uint16_t id, ge_msm7_encoder *enc,
               gv_decision *out)
{
    ge_geodetic g = {gc_to_radians(lat), gc_to_radians(lon), alt};
    gv_demande d = {.nav = &mem->nav,
                    .coords = mem->coords,
                    .n_coords = mem->n_coords,
                    .station_id = id,
                    .methode = GV_LINEAIRE};
    gv_plan_projeter_geo(&mem->plan, &g, &d.est_m, &d.nord_m);
    ge_geodetic_to_ecef(g, d.position);
    const ge_epoch_obs **refs = calloc(mem->n_bases + 1, sizeof *refs);
    if (!refs) return GC_ERR_NOMEM;
    for (size_t k = 0; k < mem->n_bases; k++) refs[k] = mem->has_base[k] ? &mem->bases[k] : nullptr;
    d.bases = refs;
    d.n_bases = mem->n_bases;
    int rc = enc ? gv_servir(&mem->core, &mem->epoch, &d, enc, out) : gv_juger(&mem->core, &mem->epoch, &d, out);
    free(refs);
    return rc;
}

int gv_repondre(const gv_memoire *mem, const gv_position *pos, ge_msm7_encoder *enc, gv_reponse *out)
{
    if (!pos || !enc || !out) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    double tlat, tlon;
    gv_tuile_deg(pos->lat_deg, pos->lon_deg, &tlat, &tlon);
    out->statut = 404;
    out->ntrip1 = pos->ntrip1;
    out->regle = "VIDE";
    out->station_id = gv_identifiant_tuile(pos->lat_deg, pos->lon_deg);
    out->tuile_lat_deg = tlat;
    out->tuile_lon_deg = tlon;
    int rc = raison(out, "", "pas de reseau", 13);
    if (rc != GC_OK || !mem) return rc;
    gv_decision exacte;
    rc = geo(mem, pos->lat_deg, pos->lon_deg, pos->alt_m, 0, nullptr, &exacte);
    if (rc == GC_NONE) return raison(out, "", "demande illisible", 17);
    if (rc != GC_OK) goto erreur;
    rc = gv_decision_qualite(&exacte, &out->qualite);
    if (rc != GC_OK) {
        gv_decision_free(&exacte);
        goto erreur;
    }
    out->has_qualite = true;
    if (!exacte.sert) {
        rc = appliquer_motif(out, exacte.motif, &exacte.qualite);
        gv_decision_free(&exacte);
        if (rc != GC_OK) goto erreur;
        return GC_OK;
    }
    gv_decision_free(&exacte);
    gv_decision tuile;
    rc = geo(mem, tlat, tlon, pos->alt_m, out->station_id, nullptr, &tuile);
    if (rc == GC_NONE) return raison(out, "", "tuile illisible", 15);
    if (rc != GC_OK) goto erreur;
    if (!tuile.sert) {
        rc = appliquer_motif(out, tuile.motif, &tuile.qualite);
        gv_decision_free(&tuile);
        if (rc == GC_OK) {
            ge_string r0 = out->raison;
            out->raison = (ge_string){0};
            rc = raison(out, "tuile : ", r0.s ? r0.s : "", r0.len);
            ge_string_free(&r0);
        }
        if (rc != GC_OK) goto erreur;
        return GC_OK;
    }
    gv_decision_free(&tuile);
    gv_decision faite;
    rc = geo(mem, tlat, tlon, pos->alt_m, out->station_id, enc, &faite);
    if (rc == GC_NONE || (rc == GC_OK && !faite.sert)) {
        if (rc == GC_OK) gv_decision_free(&faite);
        return raison(out, "", "trame impossible", 16);
    }
    if (rc != GC_OK) goto erreur;
    out->statut = 200;
    out->regle = "VRS";
    out->rtcm = faite.synthese.rtcm;
    out->rtcm_len = faite.synthese.rtcm_len;
    faite.synthese.rtcm = nullptr;
    gv_decision_free(&faite);
    return raison(out, "", "station virtuelle", 17);
erreur:
    gv_reponse_free(out);
    return rc;
}

int gv_reponse_chemin(bool ntrip1, gv_reponse *out)
{
    if (!out) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    out->statut = 404;
    out->ntrip1 = ntrip1;
    out->regle = "CHEMIN";
    return raison(out, "", "le chemin doit etre /LAT/LON/ALT", 32);
}

static void qualite_entete(ge_ds *d, const gv_qualite *q)
{
    ge_ds_cat(d, "X-VBS-Quality: interieur=");
    gv_ds_u(d, q->interieur);
    ge_ds_cat(d, ";ferme=");
    gv_ds_u(d, q->ferme);
    ge_ds_cat(d, ";n_sat=");
    gv_ds_u(d, q->n_sat);
    ge_ds_cat(d, ";fermes_min=");
    gv_ds_u(d, q->fermes_min);
    ge_ds_cat(d, ";sigma_iono_m=");
    gv_ds_f(d, q->sigma_iono_m, 4);
    ge_ds_cat(d, ";sigma_nondisp_m=");
    gv_ds_f(d, q->sigma_nondisp_m, 4);
    ge_ds_cat(d, ";sigma_tropo_m=");
    gv_ds_f(d, q->sigma_tropo_m, 4);
    ge_ds_cat(d, ";triangle=");
    if (q->has_triangle) gv_ds_u(d, q->triangle);
    else ge_ds_ch(d, '-');
    ge_ds_cat(d, ";ancrage=");
    if (q->has_ancrage) gv_ds_u(d, q->ancrage);
    else ge_ds_ch(d, '-');
    ge_ds_cat(d, "\r\n");
}

int gv_reponse_octets(const gv_reponse *r, ge_string *out)
{
    if (!r || !out) return GC_ERR_NULL;
    ge_ds d = {0};
    if (r->statut == 200 && r->ntrip1) {
        ge_ds_cat(&d, "ICY 200 OK\r\n\r\n");
        ge_ds_catn(&d, (const char *)r->rtcm, r->rtcm_len);
        return gv_ds_give(&d, out);
    }
    if (r->statut == 200) {
        ge_ds_cat(&d, "HTTP/1.1 200 OK\r\nNtrip-Version: Ntrip/2.0\r\nServer: NTRIP gnss-vrs/0.1\r\nContent-Type: "
                      "gnss/data\r\nX-VBS-Rule: ");
        ge_ds_cat(&d, r->regle);
        ge_ds_cat(&d, "\r\nX-VBS-Station: ");
        gv_ds_u(&d, r->station_id);
        ge_ds_cat(&d, "\r\n");
        if (r->has_qualite) qualite_entete(&d, &r->qualite);
        ge_ds_cat(&d, "\r\n");
        ge_ds_catn(&d, (const char *)r->rtcm, r->rtcm_len);
        return gv_ds_give(&d, out);
    }
    ge_ds_cat(&d, "HTTP/1.1 ");
    gv_ds_u(&d, r->statut);
    ge_ds_cat(&d, " Not Found\r\nNtrip-Version: Ntrip/2.0\r\nServer: NTRIP gnss-vrs/0.1\r\nX-VBS-Rule: ");
    ge_ds_cat(&d, r->regle);
    ge_ds_cat(&d, "\r\nX-VBS-Reason: ");
    ge_ds_catn(&d, r->raison.s ? r->raison.s : "", r->raison.len);
    ge_ds_cat(&d, "\r\nContent-Length: 0\r\nConnection: close\r\n");
    if (r->has_qualite) qualite_entete(&d, &r->qualite);
    ge_ds_cat(&d, "\r\n");
    return gv_ds_give(&d, out);
}
