//! gnss_engine::models et gnss_engine::tides (lot 2c).

use crate::tok::{Corpus, Rng, W};
use gnss_codec::ssr::{Vtec, VtecLayer};
use gnss_engine::models::*;
use gnss_engine::sat::Sys;
use gnss_engine::tides::*;
use gnss_engine::time::Epoch;
use std::io::Write;

pub fn ep_in(w: &mut W, e: Epoch) {
    w.t(e.sec).f(e.frac);
}
pub fn v3_in(w: &mut W, v: &V3) {
    w.f(v[0]).f(v[1]).f(v[2]);
}
pub fn v3_out(w: &mut W, v: &V3) {
    w.fc(v[0]).fc(v[1]).fc(v[2]);
}
pub fn geo_in(w: &mut W, g: &Geodetic) {
    w.f(g.lat).f(g.lon).f(g.h);
}
pub fn sys_idx(s: Sys) -> u8 {
    s as u8
}
pub fn str_in(w: &mut W, s: &str) {
    w.x(s.as_bytes());
}

/// Époque réaliste (2020–2030) ou extrême.
pub fn epoch(g: &mut Rng) -> Epoch {
    match g.below(12) {
        0 => Epoch::new(*g.pick(&[0, -1, 1 << 40, -(1 << 40), 1_000_000_000]), g.f64_in(1.0).abs()),
        _ => Epoch::new(g.range_i(1_260_000_000, 1_600_000_000), g.below(1000) as f64 / 1000.0),
    }
}
/// Point au sol (ECEF) réaliste, parfois dégénéré.
pub fn ground(g: &mut Rng) -> V3 {
    match g.below(30) {
        0 => *g.pick(&[[0.0; 3], [0.0, 0.0, 6_356_752.0], [6_378_137.0, 0.0, 0.0], [f64::NAN, 1.0, 2.0], [0.5, 0.0, 0.0]]),
        _ => Geodetic {
            lat: g.f64_in(1.5),
            lon: g.f64_in(3.14),
            h: g.range_i(-100, 4000) as f64 + g.f64_in(1.0),
        }
        .to_ecef(),
    }
}
pub fn geodetic(g: &mut Rng) -> Geodetic {
    match g.below(20) {
        0 => Geodetic { lat: *g.pick(&[1.5707963267948966, -1.5707963267948966, 0.0, f64::NAN]), lon: g.f64_in(4.0), h: *g.pick(&[-600.0, 0.0, 12_000.0, f64::INFINITY]) },
        _ => Geodetic { lat: g.f64_in(1.55), lon: g.f64_in(3.14), h: g.range_i(-100, 3000) as f64 + g.f64_in(1.0) },
    }
}
pub fn sat_pos(g: &mut Rng) -> V3 {
    let r = 20_000_000.0 + g.f64_in(9_000_000.0).abs();
    let (a, b) = (g.f64_in(3.14), g.f64_in(1.5));
    [r * b.cos() * a.cos(), r * b.cos() * a.sin(), r * b.sin()]
}

fn vtec(g: &mut Rng) -> Vtec {
    let nl = if g.below(10) == 0 { 0 } else { 1 + g.below(2) as usize };
    let layers = (0..nl)
        .map(|_| {
            let dmax = if g.below(10) == 0 { 16 } else { 5 };
            let degree = g.below(dmax) as u8;
            let order = g.below(degree as u64 + 2) as u8;
            let rows = |g: &mut Rng| -> Vec<Vec<f64>> {
                let nr = if g.below(8) == 0 { g.below(degree as u64 + 1) as usize } else { degree as usize + 1 };
                (0..nr)
                    .map(|_| {
                        let nc = if g.below(8) == 0 { g.below(order as u64 + 2) as usize } else { order as usize + 1 };
                        (0..nc).map(|_| g.f64_in(20.0)).collect()
                    })
                    .collect()
            };
            VtecLayer { height_km: 450.0, degree, order, cos: rows(g), sin: rows(g) }
        })
        .collect();
    Vtec { quality_tecu: g.f64_in(3.0).abs(), layers }
}

pub fn vtec_in(w: &mut W, v: &Vtec) {
    w.f(v.quality_tecu).t(v.layers.len());
    for l in &v.layers {
        w.f(l.height_km).t(l.degree).t(l.order);
        for rows in [&l.cos, &l.sin] {
            w.t(rows.len());
            for r in rows {
                w.t(r.len());
                for x in r {
                    w.f(*x);
                }
            }
        }
    }
}

const ANT_SYS: [char; 9] = ['G', 'R', 'E', 'C', 'J', 'S', 'I', 'X', 'é'];

pub fn antenna(g: &mut Rng) -> AntennaModel {
    let mut a = AntennaModel { name: "ANT TEST".into(), ..Default::default() };
    let np = g.below(5);
    for _ in 0..np {
        let k = (*g.pick(&ANT_SYS), *g.pick(&[1u8, 2, 5, 7, 6, 3]));
        a.pco.insert(k, [g.f64_in(0.01), g.f64_in(0.01), g.f64_in(0.15)]);
    }
    a.zen = match g.below(12) {
        0 => (0.0, 90.0, 0.0),
        1 => (90.0, 0.0, 5.0),
        2 => (f64::NAN, 90.0, 5.0),
        3 => (0.0, 17.0, 1.0),
        _ => (0.0, 90.0, 5.0),
    };
    a.dazi = *g.pick(&[0.0, 0.0, 5.0, 10.0, 360.0, -5.0]);
    let nv = g.below(4);
    for _ in 0..nv {
        let k = (*g.pick(&ANT_SYS), *g.pick(&[1u8, 2, 5, 7]));
        let n = if g.below(6) == 0 { g.below(3) as usize } else { 19 };
        let noazi: Vec<f64> = (0..n).map(|_| g.f64_in(0.01)).collect();
        let nazi = if a.dazi > 0.0 && g.below(2) == 0 { (360.0 / a.dazi) as usize + 1 } else { g.below(3) as usize };
        let azi: Vec<Vec<f64>> = (0..nazi.min(80))
            .map(|_| {
                let m = if g.below(10) == 0 { g.below(25) as usize } else { 19 };
                (0..m).map(|_| g.f64_in(0.01)).collect()
            })
            .collect();
        a.pcv.insert(k, AntennaPcv { noazi, azi });
    }
    a
}

pub fn antenna_in(w: &mut W, a: &AntennaModel) {
    str_in(w, &a.name);
    let mut pco: Vec<_> = a.pco.iter().collect();
    pco.sort_by_key(|(k, _)| **k);
    w.t(pco.len());
    for ((s, b), v) in pco {
        w.t(*s as u32).t(*b);
        v3_in(w, v);
    }
    w.f(a.zen.0).f(a.zen.1).f(a.zen.2).f(a.dazi);
    let mut pcv: Vec<_> = a.pcv.iter().collect();
    pcv.sort_by_key(|(k, _)| **k);
    w.t(pcv.len());
    for ((s, b), p) in pcv {
        w.t(*s as u32).t(*b).t(p.noazi.len());
        for x in &p.noazi {
            w.f(*x);
        }
        w.t(p.azi.len());
        for r in &p.azi {
            w.t(r.len());
            for x in r {
                w.f(*x);
            }
        }
    }
}

const SYSS: [Sys; 7] = [Sys::Gps, Sys::Glonass, Sys::Galileo, Sys::Sbas, Sys::Qzss, Sys::Beidou, Sys::Navic];

fn ocean(g: &mut Rng) -> OceanLoading {
    let mut o = OceanLoading { station: "ZIM2".into(), amp: [[0.0; 11]; 3], phase_deg: [[0.0; 11]; 3], nodal: g.below(3) != 0 };
    for c in 0..3 {
        for j in 0..11 {
            o.amp[c][j] = g.f64_in(0.03).abs();
            o.phase_deg[c][j] = g.f64_in(180.0);
        }
    }
    if g.below(20) == 0 {
        o.amp[0][0] = f64::INFINITY;
    }
    o
}
fn ocean_in(w: &mut W, o: &OceanLoading) {
    str_in(w, &o.station);
    for c in 0..3 {
        for j in 0..11 {
            w.f(o.amp[c][j]);
        }
    }
    for c in 0..3 {
        for j in 0..11 {
            w.f(o.phase_deg[c][j]);
        }
    }
    w.b(o.nodal);
}

fn blq_text(g: &mut Rng) -> String {
    let mut s = String::new();
    if g.below(2) == 0 {
        s.push_str("$$ Ocean loading displacement\r\n$$\n");
    }
    let ns = g.below(6);
    for k in 0..ns {
        let name = *g.pick(&["ZIM2", "ZIM200CHE", "  onsa   ", "Brest é", "WTZR", "GRAS", "ab", "X".repeat(70).leak()]);
        s.push_str(&format!("  {name}\n"));
        if g.below(3) == 0 {
            s.push_str("$$ commentaire\n   \n");
        }
        let nl = if g.below(6) == 0 { g.below(7) } else { 6 };
        for r in 0..nl {
            let ncol = if g.below(15) == 0 { *g.pick(&[10u64, 12, 0]) } else { 11 };
            let mut line = String::from(" ");
            for _ in 0..ncol {
                let v = match g.below(60) {
                    0 => "nan".to_string(),
                    1 => "inf".to_string(),
                    2 => "1.5".to_string(),
                    3 => "-0.001".to_string(),
                    4 => "400.0".to_string(),
                    5 => "abc".to_string(),
                    _ => {
                        if r < 3 {
                            format!("{:.5}", g.f64_in(0.05).abs())
                        } else {
                            format!("{:.1}", g.f64_in(359.0))
                        }
                    }
                };
                line.push_str(&format!(" {v}"));
            }
            s.push_str(&line);
            s.push_str(if g.below(5) == 0 { "\r\n" } else { "\n" });
        }
        if k % 3 == 2 {
            s.push_str(" 0.1 0.2 0.3\n");
        }
    }
    if g.below(10) == 0 {
        s.push_str("\u{3000}DOUBLE\u{00a0}\r\r\n 1 2 3 4 5 6 7 8 9 10 11\n");
    }
    s
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x2c_0d_e1_5);
    // Vecteurs, géodésie, géométrie.
    for _ in 0..3000 {
        let (a, b) = if g.below(10) == 0 {
            ([g.f64_any(), g.f64_any(), g.f64_any()], [g.f64_any(), 0.0, -0.0])
        } else {
            (sat_pos(&mut g), ground(&mut g))
        };
        let k = g.f64_any();
        let mut i = W::new();
        v3_in(&mut i, &a);
        v3_in(&mut i, &b);
        i.f(k);
        let mut o = W::new();
        o.fc(dot(&a, &b)).fc(norm(&a));
        v3_out(&mut o, &cross(&a, &b));
        v3_out(&mut o, &sub(&a, &b));
        v3_out(&mut o, &add(&a, &b));
        v3_out(&mut o, &scale(&a, k));
        v3_out(&mut o, &unit(&b));
        c.case("m_vec", &i, &o);
    }
    for _ in 0..4000 {
        let p = ground(&mut g);
        let geo = geodetic(&mut g);
        let s = sat_pos(&mut g);
        let tau = g.f64_in(0.09);
        let mut i = W::new();
        v3_in(&mut i, &p);
        geo_in(&mut i, &geo);
        v3_in(&mut i, &s);
        i.f(tau);
        let mut o = W::new();
        let fg = Geodetic::from_ecef(&p);
        o.fc(fg.lat).fc(fg.lon).fc(fg.h);
        v3_out(&mut o, &geo.to_ecef());
        let (e, n, u) = geo.enu_axes();
        v3_out(&mut o, &e);
        v3_out(&mut o, &n);
        v3_out(&mut o, &u);
        v3_out(&mut o, &geo.to_enu(&s));
        v3_out(&mut o, &geo.from_enu(&p));
        let (az, el) = azimuth_elevation(&fg, &p, &s);
        o.fc(az).fc(el);
        v3_out(&mut o, &sagnac_rotate(&s, tau));
        let (r, e, sr) = geometric_range(&p, &s);
        o.fc(r);
        v3_out(&mut o, &e);
        v3_out(&mut o, &sr);
        c.case("m_geom", &i, &o);
    }
    // Troposphère, ionosphère.
    for _ in 0..4000 {
        let geo = geodetic(&mut g);
        let rh = if g.below(10) == 0 { g.f64_any() } else { g.f64_in(1.0).abs() };
        let el = match g.below(15) {
            0 => *g.pick(&[0.0, -0.1, 1.5707963267948966, f64::NAN, 1e-9]),
            _ => g.f64_in(1.57).abs(),
        };
        let doy = if g.below(15) == 0 { g.f64_any() } else { 1.0 + g.f64_in(365.0).abs() };
        let az = g.f64_in(7.0);
        let hk = *g.pick(&[350.0, 450.0, 506.7, 0.0]);
        let mut i = W::new();
        geo_in(&mut i, &geo);
        i.f(rh).f(el).f(doy).f(az).f(hk);
        let mut o = W::new();
        let (zh, zw) = saastamoinen_zenith(&geo, rh);
        o.fc(zh).fc(zw);
        let (mh, mw) = niell_mapping(&geo, el, doy);
        o.fc(mh).fc(mw).fc(gradient_mapping(el));
        let (a, b, m) = pierce_point(&geo, az, el, hk);
        o.fc(a).fc(b).fc(m);
        o.fc(iono_delay_m(rh * 50.0, 1.57542e9 + doy));
        c.case("m_atm", &i, &o);
    }
    for _ in 0..2500 {
        let t = epoch(&mut g);
        let st = ground(&mut g);
        let theta = g.f64_in(10.0);
        let v = sat_pos(&mut g);
        let mut i = W::new();
        ep_in(&mut i, t);
        v3_in(&mut i, &st);
        i.f(theta);
        v3_in(&mut i, &v);
        let mut o = W::new();
        o.fc(day_of_year(t));
        let (s, m) = sun_moon_ecef(t);
        v3_out(&mut o, &s);
        v3_out(&mut o, &m);
        v3_out(&mut o, &rotz(&v, theta));
        v3_out(&mut o, &solid_tide_body(&st, &s, GM_SUN));
        v3_out(&mut o, &solid_tide_body(&st, &m, GM_MOON));
        v3_out(&mut o, &gnss_engine::models::solid_tide(&st, t));
        let (ex, ey, ez) = satellite_axes(&v, &s);
        v3_out(&mut o, &ex);
        v3_out(&mut o, &ey);
        v3_out(&mut o, &ez);
        c.case("m_sun", &i, &o);
    }
    for _ in 0..2500 {
        let st = ground(&mut g);
        let geo = Geodetic::from_ecef(&st);
        let sat = sat_pos(&mut g);
        let sun = sun_moon_ecef(epoch(&mut g)).0;
        let prev = match g.below(3) {
            0 => None,
            1 => Some(g.f64_in(1000.0)),
            _ => Some(*g.pick(&[f64::NAN, 0.5, -0.5, 1e300])),
        };
        let mut i = W::new();
        v3_in(&mut i, &st);
        geo_in(&mut i, &geo);
        v3_in(&mut i, &sat);
        v3_in(&mut i, &sun);
        i.of(prev);
        let mut o = W::new();
        o.fc(phase_windup(&st, &geo, &sat, &sun, prev));
        c.case("m_windup", &i, &o);
    }
    for _ in 0..600 {
        let n = if g.below(10) == 0 { g.below(40) as usize } else { g.below(9) as usize };
        let x = if g.below(8) == 0 { g.f64_any() } else { g.f64_in(1.0) };
        let mut i = W::new();
        i.t(n).f(x);
        let mut o = W::new();
        let p = legendre_normalized(n, x);
        for r in &p {
            for v in r {
                o.fc(*v);
            }
        }
        c.case("m_legendre", &i, &o);
    }
    for _ in 0..1500 {
        let v = vtec(&mut g);
        let (la, lo) = (g.f64_in(1.5), g.f64_in(3.2));
        let sod = if g.below(10) == 0 { g.f64_any() } else { g.f64_in(86400.0).abs() };
        let mut i = W::new();
        vtec_in(&mut i, &v);
        i.f(la).f(lo).f(sod);
        let mut o = W::new();
        match vtec_eval(&v, la, lo, sod) {
            Some(x) => o.fc(x),
            None => o.none(),
        };
        c.case("m_vtec", &i, &o);
    }
    // Antennes.
    for _ in 0..2500 {
        let a = antenna(&mut g);
        let nq = 1 + g.below(12) as usize;
        let mut i = W::new();
        antenna_in(&mut i, &a);
        i.t(nq);
        let mut o = W::new();
        let copy = a.clone();
        o.b(copy == a);
        for _ in 0..nq {
            let sys = *g.pick(&SYSS);
            let band = *g.pick(&[1u8, 2, 5, 7, 6, 3, 8, 9, 0, 12]);
            let (az, el) = (g.f64_in(7.0), if g.below(20) == 0 { g.f64_any() } else { g.f64_in(1.6) });
            let sat = sat_pos(&mut g);
            let rcv = ground(&mut g);
            let sun = sun_moon_ecef(epoch(&mut g)).0;
            i.t(sys_idx(sys)).t(band).f(az).f(el);
            v3_in(&mut i, &sat);
            v3_in(&mut i, &rcv);
            v3_in(&mut i, &sun);
            match a.lookup(sys, band) {
                Some(((s, b), f)) => o.t(s as u32).t(b).b(f),
                None => o.none(),
            };
            match a.fallback_for(sys, band) {
                Some(f) => o.t(f.sys as u32).t(f.band).t(f.used_sys as u32).t(f.used_band),
                None => o.none(),
            };
            // La copie partage le journal.
            o.fc(copy.receiver_correction(sys, band, az, el));
            o.fc(a.satellite_correction(sys, band, &sat, &rcv, &sun));
        }
        let used = a.fallbacks_used();
        o.t(used.len());
        for f in &used {
            o.t(f.sys as u32).t(f.band).t(f.used_sys as u32).t(f.used_band);
        }
        let e = copy.fallback_log.entries();
        o.t(e.len());
        for (s, b) in &e {
            o.t(*s as u32).t(*b);
        }
        a.fallback_log.clear();
        o.t(copy.fallbacks_used().len());
        c.case("m_antenna", &i, &o);
    }
    tides(c, &mut g);
}

fn tides<O: Write>(c: &mut Corpus<O>, g: &mut Rng) {
    for _ in 0..3000 {
        let h = if g.below(10) == 0 { g.f64_any() } else { g.f64_in(24.0).abs() };
        let t = if g.below(10) == 0 { g.f64_any() } else { g.f64_in(0.4) };
        let st = ground(g);
        let (sun, moon) = match g.below(15) {
            0 => ([0.0; 3], [1.0, 2.0, 3.0]),
            1 => ([f64::INFINITY, 0.0, 0.0], [4e8, 0.0, 0.0]),
            _ => sun_moon_ecef(epoch(g)),
        };
        let lat = g.f64_in(1.6);
        let mut i = W::new();
        i.f(h).f(t);
        v3_in(&mut i, &st);
        v3_in(&mut i, &sun);
        v3_in(&mut i, &moon);
        i.f(lat);
        let mut o = W::new();
        let a = ArgumentsMaree::new(h, t);
        o.fc(a.tau).fc(a.s).fc(a.s_date).fc(a.h).fc(a.p).fc(a.n_prime).fc(a.ps);
        v3_out(&mut o, &solid_tide_iers(&st, &sun, &moon, h, t));
        v3_out(&mut o, &permanent_tide_enu(lat));
        let nod = corrections_nodales(lat * 3.0);
        for (f, u) in nod {
            o.fc(f).fc(u);
        }
        c.case("t_iers", &i, &o);
    }
    for _ in 0..2500 {
        let t = epoch(g);
        let st = ground(g);
        let geo = geodetic(g);
        let (xp, yp) = match g.below(10) {
            0 => (f64::NAN, 0.3),
            _ => (g.f64_in(0.3), 0.3 + g.f64_in(0.2)),
        };
        let annee = if g.below(10) == 0 { g.f64_any() } else { 2020.0 + g.f64_in(10.0) };
        let oc = ocean(g);
        let has_ocean = g.below(3) != 0;
        let has_pole = g.below(2) == 0;
        let mut i = W::new();
        ep_in(&mut i, t);
        v3_in(&mut i, &st);
        geo_in(&mut i, &geo);
        i.f(xp).f(yp).f(annee);
        ocean_in(&mut i, &oc);
        i.b(has_ocean).b(has_pole);
        let mut o = W::new();
        let a = ArgumentsMaree::from_epoch(t);
        o.fc(a.tau).fc(a.s).fc(a.s_date).fc(a.h).fc(a.p).fc(a.n_prime).fc(a.ps);
        for x in arguments_blq(t) {
            o.fc(x);
        }
        v3_out(&mut o, &gnss_engine::tides::solid_tide(&st, t));
        let (xm, ym) = mean_pole_arcsec(annee);
        o.fc(xm).fc(ym).fc(annee_decimale(t));
        v3_out(&mut o, &pole_tide_enu(geo.lat, geo.lon, xp, yp, annee));
        v3_out(&mut o, &oc.displacement_enu(t));
        v3_out(&mut o, &oc.displacement(&geo, t));
        let stt = StationTides { ocean: has_ocean.then(|| oc.clone()), pole_arcsec: has_pole.then_some((xp, yp)) };
        v3_out(&mut o, &stt.displacement(&geo, t));
        c.case("t_epoch", &i, &o);
    }
    for _ in 0..1500 {
        let text = blq_text(g);
        let queries: Vec<String> = (0..g.below(5))
            .map(|_| g.pick(&["ZIM2", "zim2", "ZIM200CHE", " onsa ", "ONSA", "WTZRXXX", "Brest é", "Bres", "", "  ", "ab", "GRASSE", "XXXXXXXX"]).to_string())
            .collect();
        let mut i = W::new();
        str_in(&mut i, &text);
        i.t(queries.len());
        for q in &queries {
            str_in(&mut i, q);
        }
        let mut o = W::new();
        let b = parse_blq(&text);
        o.t(b.stations.len());
        for s in &b.stations {
            o.x(s.station.as_bytes());
            for cc in 0..3 {
                for j in 0..11 {
                    o.f(s.amp[cc][j]);
                }
            }
            for cc in 0..3 {
                for j in 0..11 {
                    o.f(s.phase_deg[cc][j]);
                }
            }
            o.b(s.nodal);
        }
        o.t(b.rejets.len());
        for r in &b.rejets {
            o.x(r.as_bytes());
        }
        for q in &queries {
            match b.station(q) {
                Some(s) => o.t(b.stations.iter().position(|x| std::ptr::eq(x, s)).unwrap()),
                None => o.none(),
            };
        }
        c.case("t_blq", &i, &o);
    }
}

// ---------------------------------------------------------------------------------------------
// simatmo

use gnss_engine::simatmo::*;

pub fn atmosphere(g: &mut Rng) -> Atmosphere {
    let origin = Geodetic { lat: g.f64_in(1.4), lon: g.f64_in(3.14), h: g.f64_in(500.0).abs() };
    let mut a = Atmosphere::new(origin, epoch(g));
    if g.below(4) != 0 {
        a.iono.shell_km = *g.pick(&[350.0, 450.0, 0.0]);
        a.iono.vtec_tecu = g.f64_in(40.0);
        a.iono.grad_east = g.f64_in(3.0);
        a.iono.grad_north = g.f64_in(3.0);
        a.iono.drift_tecu_h = g.f64_in(2.0);
        if g.below(2) == 0 {
            a.iono.bump = Some(IonoBump {
                amplitude_tecu: g.f64_in(10.0),
                east_km: g.f64_in(50.0),
                north_km: g.f64_in(50.0),
                radius_km: *g.pick(&[0.0, 10.0, 30.0, -5.0]),
                speed_east_kmh: g.f64_in(100.0),
                speed_north_kmh: g.f64_in(100.0),
            });
        }
        if g.below(2) == 0 {
            a.iono.wave = Some(IonoWave {
                amplitude_tecu: g.f64_in(2.0),
                wavelength_km: *g.pick(&[0.0, 150.0, 300.0]),
                period_s: *g.pick(&[0.0, 1800.0, 3600.0]),
                azimuth_deg: g.f64_in(360.0),
            });
        }
        a.iono.rays = if g.below(2) == 0 { IonoRays::Shell } else { IonoRays::Parallel };
        a.tropo.zwd_m = g.f64_in(0.3).abs();
        a.tropo.grad_east = g.f64_in(0.01);
        a.tropo.grad_north = g.f64_in(0.01);
        a.tropo.zwd_amplitude = g.f64_in(0.05);
        a.tropo.zwd_period_s = *g.pick(&[0.0, 21_600.0, 3600.0]);
        a.tropo.wet_scale_height_m = *g.pick(&[0.0, 2000.0, 1500.0]);
        a.tropo.pressure_hpa = g.f64_in(20.0);
        a.tropo.pressure_east = g.f64_in(2.0);
        a.tropo.pressure_north = g.f64_in(2.0);
        if g.below(2) == 0 {
            a.tropo.gradient_north_m = g.f64_in(0.001);
            a.tropo.gradient_east_m = g.f64_in(0.001);
        }
    }
    a
}

pub fn atmosphere_in(w: &mut W, a: &Atmosphere) {
    geo_in(w, &a.origin);
    ep_in(w, a.t0);
    let f = &a.iono;
    w.f(f.shell_km).f(f.vtec_tecu).f(f.grad_east).f(f.grad_north).f(f.drift_tecu_h);
    match &f.bump {
        Some(b) => w.f(b.amplitude_tecu).f(b.east_km).f(b.north_km).f(b.radius_km).f(b.speed_east_kmh).f(b.speed_north_kmh),
        None => w.none(),
    };
    match &f.wave {
        Some(v) => w.f(v.amplitude_tecu).f(v.wavelength_km).f(v.period_s).f(v.azimuth_deg),
        None => w.none(),
    };
    w.t(f.rays as u8);
    let t = &a.tropo;
    w.f(t.zwd_m).f(t.grad_east).f(t.grad_north).f(t.zwd_amplitude).f(t.zwd_period_s).f(t.wet_scale_height_m);
    w.f(t.pressure_hpa).f(t.pressure_east).f(t.pressure_north).f(t.gradient_north_m).f(t.gradient_east_m);
}

pub fn simatmo_all<O: Write>(c: &mut Corpus<O>) {
    let mut g = Rng(0x51a7_0);
    for _ in 0..3000 {
        let a = atmosphere(&mut g);
        let nq = 1 + g.below(5);
        let mut i = W::new();
        atmosphere_in(&mut i, &a);
        i.t(nq);
        let mut o = W::new();
        for _ in 0..nq {
            let t = Epoch::new(a.t0.sec + g.range_i(-3600, 86_400), g.below(10) as f64 / 10.0);
            let rcv = Geodetic { lat: a.origin.lat + g.f64_in(0.02), lon: a.origin.lon + g.f64_in(0.02), h: g.f64_in(800.0) };
            let (az, el) = (g.f64_in(7.0), if g.below(20) == 0 { *g.pick(&[0.0, -0.1, f64::NAN]) } else { g.f64_in(1.5).abs() });
            let sat = sat_pos(&mut g);
            let doy = 1.0 + g.f64_in(365.0).abs();
            ep_in(&mut i, t);
            geo_in(&mut i, &rcv);
            i.f(az).f(el);
            v3_in(&mut i, &sat);
            i.f(doy);
            let (e, n) = a.plane_km(rcv.lat, rcv.lon);
            o.fc(e).fc(n);
            let q = a.geodetic_at(e, n, rcv.h);
            o.fc(q.lat).fc(q.lon).fc(q.h);
            o.fc(a.vtec(t, e, n));
            let s = a.iono(t, &rcv, az, el, &sat);
            o.fc(s.stec).fc(s.vtec).fc(s.mapping).fc(s.pp_east_km).fc(s.pp_north_km);
            o.fc(a.zwd_reference(t, e, n)).fc(a.wet_height_factor(rcv.h));
            let (zh, zw) = a.zenith(t, &rcv);
            o.fc(zh).fc(zw).fc(a.tropo_gradient(az, el)).fc(a.tropo(t, &rcv, az, el, doy));
        }
        c.case("sa_atm", &i, &o);
    }
}
