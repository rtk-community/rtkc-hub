/* Parité de gnss_engine::simatmo (lot 2c). */
#include "ge_test/eng.h"
#include "gnss_engine/ge_simatmo.h"

bool tr_atmosphere(tr_t *in, ge_atmosphere *a)
{
    a->origin = tr_geo(in);
    a->t0 = tr_epoch(in);
    ge_iono_field *f = &a->iono;
    f->shell_km = tr_f(in);
    f->vtec_tecu = tr_f(in);
    f->grad_east = tr_f(in);
    f->grad_north = tr_f(in);
    f->drift_tecu_h = tr_f(in);
    f->has_bump = !tr_none(in);
    if (f->has_bump) {
        ge_iono_bump *b = &f->bump;
        b->amplitude_tecu = tr_f(in);
        b->east_km = tr_f(in);
        b->north_km = tr_f(in);
        b->radius_km = tr_f(in);
        b->speed_east_kmh = tr_f(in);
        b->speed_north_kmh = tr_f(in);
    }
    f->has_wave = !tr_none(in);
    if (f->has_wave) {
        f->wave.amplitude_tecu = tr_f(in);
        f->wave.wavelength_km = tr_f(in);
        f->wave.period_s = tr_f(in);
        f->wave.azimuth_deg = tr_f(in);
    }
    f->rays = tr_u(in) ? GE_IONO_RAYS_PARALLEL : GE_IONO_RAYS_SHELL;
    ge_tropo_field *t = &a->tropo;
    t->zwd_m = tr_f(in);
    t->grad_east = tr_f(in);
    t->grad_north = tr_f(in);
    t->zwd_amplitude = tr_f(in);
    t->zwd_period_s = tr_f(in);
    t->wet_scale_height_m = tr_f(in);
    t->pressure_hpa = tr_f(in);
    t->pressure_east = tr_f(in);
    t->pressure_north = tr_f(in);
    t->gradient_north_m = tr_f(in);
    t->gradient_east_m = tr_f(in);
    return !in->err;
}

static bool h_atm(tr_t *in, sb_t *out)
{
    ge_atmosphere a;
    if (!tr_atmosphere(in, &a)) return false;
    size_t nq = (size_t)tr_u(in);
    for (size_t q = 0; q < nq && !in->err; q++) {
        ge_epoch t = tr_epoch(in);
        ge_geodetic rcv = tr_geo(in);
        double az = tr_f(in), el = tr_f(in), sat[3];
        tr_v3(in, sat);
        double doy = tr_f(in), e, n;
        ge_atmosphere_plane_km(&a, rcv.lat, rcv.lon, &e, &n);
        sb_fc(out, e);
        sb_fc(out, n);
        ge_geodetic g = ge_atmosphere_geodetic_at(&a, e, n, rcv.h);
        sb_fc(out, g.lat);
        sb_fc(out, g.lon);
        sb_fc(out, g.h);
        sb_fc(out, ge_atmosphere_vtec(&a, t, e, n));
        ge_iono_sample s = ge_atmosphere_iono(&a, t, &rcv, az, el, sat);
        sb_fc(out, s.stec);
        sb_fc(out, s.vtec);
        sb_fc(out, s.mapping);
        sb_fc(out, s.pp_east_km);
        sb_fc(out, s.pp_north_km);
        sb_fc(out, ge_atmosphere_zwd_reference(&a, t, e, n));
        sb_fc(out, ge_atmosphere_wet_height_factor(&a, rcv.h));
        double zh, zw;
        ge_atmosphere_zenith(&a, t, &rcv, &zh, &zw);
        sb_fc(out, zh);
        sb_fc(out, zw);
        sb_fc(out, ge_atmosphere_tropo_gradient(&a, az, el));
        sb_fc(out, ge_atmosphere_tropo(&a, t, &rcv, az, el, doy));
    }
    return true;
}

const handler_t SIMATMO_HANDLERS[] = {{"sa_atm", h_atm}, {nullptr, nullptr}};
