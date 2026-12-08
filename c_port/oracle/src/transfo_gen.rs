//! Corpus de `crs::transfo` (1021, 1023, 1025, 1026, 1027).

use crate::tok::{Corpus, Rng, W};
use gnss_codec::crs::transfo::*;
use std::io::Write;

const SEC: f64 = 1.0 / 3600.0;

/// Valeur d'un champ à pas fixe : dans l'étendue, sur une borne, juste au-delà, non finie…
fn fv(r: &mut Rng, bits: u32, signe: bool, res: f64, decalage: f64, min: f64, max: f64) -> f64 {
    let (lo, hi) = if signe {
        let m = ((1u64 << (bits - 1)) - 1) as f64 * res;
        ((-m).max(min), m.min(max))
    } else {
        (decalage.max(min), (decalage + ((1u64 << bits) - 1) as f64 * res).min(max))
    };
    match r.below(14) {
        0 => r.f64_any(),
        1 => *r.pick(&[f64::NAN, f64::INFINITY, f64::NEG_INFINITY]),
        2 => hi,
        3 => hi + res,
        4 => lo,
        5 => lo - res,
        6 => hi + res * 0.49,
        7 => lo - res * 0.51,
        8 => decalage,
        _ => lo + (r.next() as f64 / u64::MAX as f64) * (hi - lo),
    }
}

fn name(r: &mut Rng) -> String {
    const P: &[&str] = &["ITRF2014", "RGF93", " ", "é", "ÿ", "Ā", "€", "\u{1F600}", "a", "\0", "ETRS89", "x"];
    let mut s = String::new();
    let n = if r.chance(1, 10) { 40 } else { r.below(6) };
    for _ in 0..n {
        s.push_str(r.pick(P));
    }
    if r.chance(1, 8) {
        s = "abcdefghijklmnopqrstuvwxyz01234".chars().take(30 + r.below(3) as usize).collect();
    }
    s
}

fn uint(r: &mut Rng, bits: u32, max: u64) -> u64 {
    match r.below(5) {
        0 => max,
        1 => (1u64 << bits) - 1,
        2 => (1u64 << bits).min(max),
        _ => r.below(max + 1),
    }
}

fn err_out(o: &mut W, e: &TransfoError) {
    o.t("E");
    match e {
        TransfoError::HorsPlage { champ, valeur } => o.t(0).x(champ.as_bytes()).f(*valeur).t(0).t(0).t(0),
        TransfoError::NonFini { champ } => o.t(1).x(champ.as_bytes()).f(0.0).t(0).t(0).t(0),
        TransfoError::EntierTropGrand { champ, valeur, bits } => o.t(2).x(champ.as_bytes()).f(0.0).t(valeur).t(bits).t(0),
        TransfoError::NomInvalide { champ } => o.t(3).x(champ.as_bytes()).f(0.0).t(0).t(0).t(0),
        TransfoError::Tronque => o.t(4).none().f(0.0).t(0).t(0).t(0),
        TransfoError::MauvaisType(t) => o.t(5).none().f(0.0).t(0).t(0).t(t),
    };
    o.x(e.to_string().as_bytes());
}

fn h_out(o: &mut W, m: &Helmert1021) {
    o.x(m.source_name.as_bytes()).x(m.target_name.as_bytes());
    o.t(m.system_id).t(m.utilized_msgs).t(m.plate_number).t(m.computation).t(m.height_indicator);
    for v in [
        m.validity_lat_deg,
        m.validity_lon_deg,
        m.validity_dlat_deg,
        m.validity_dlon_deg,
        m.dx_m,
        m.dy_m,
        m.dz_m,
        m.r1_arcsec,
        m.r2_arcsec,
        m.r3_arcsec,
        m.ds_ppm,
    ] {
        o.f(v);
    }
    o.of(m.source_a_m).of(m.source_b_m).of(m.target_a_m).of(m.target_b_m);
    o.t(m.hor_quality).t(m.ver_quality);
}

fn r_out(o: &mut W, m: &Residuals1023) {
    o.t(m.system_id).b(m.horizontal_shift).b(m.vertical_shift);
    for v in [
        m.origin_lat_deg,
        m.origin_lon_deg,
        m.spacing_lat_deg,
        m.spacing_lon_deg,
        m.mean_dlat_arcsec,
        m.mean_dlon_arcsec,
        m.mean_dh_m,
    ] {
        o.f(v);
    }
    for p in &m.points {
        o.f(p.dlat_arcsec).f(p.dlon_arcsec).f(p.dh_m);
    }
    o.t(m.hor_interp).t(m.ver_interp).t(m.hor_quality).t(m.ver_quality).t(m.mjd);
}

fn p5_out(o: &mut W, m: &Projection1025) {
    o.t(m.system_id).t(m.projection_type);
    o.f(m.lat_origin_deg).f(m.lon_origin_deg).f(m.scale_ppm).f(m.false_easting_m).f(m.false_northing_m);
}

fn p6_out(o: &mut W, m: &Lcc2sp1026) {
    o.t(m.system_id).t(m.projection_type);
    o.f(m.lat_false_origin_deg).f(m.lon_false_origin_deg).f(m.lat_sp1_deg).f(m.lat_sp2_deg);
    o.f(m.easting_false_origin_m).f(m.northing_false_origin_m);
}

fn p7_out(o: &mut W, m: &ObliqueMercator1027) {
    o.t(m.system_id).t(m.projection_type).b(m.rectification);
    o.f(m.lat_center_deg).f(m.lon_center_deg).f(m.azimuth_deg).f(m.diff_arsg_deg).f(m.scale_ppm);
    o.f(m.easting_center_m).f(m.northing_center_m);
}

fn res_out<T>(o: &mut W, r: &Result<T, TransfoError>, f: impl Fn(&mut W, &T)) {
    match r {
        Ok(v) => f(o, v),
        Err(e) => err_out(o, e),
    }
}

fn enc_out(o: &mut W, r: &Result<Vec<u8>, TransfoError>) {
    match r {
        Ok(v) => {
            o.x(v);
        }
        Err(e) => err_out(o, e),
    }
}

fn lat(r: &mut Rng) -> f64 {
    fv(r, 34, true, 1.1e-8, 0.0, -90.0, 90.0)
}
fn lon(r: &mut Rng) -> f64 {
    fv(r, 35, true, 1.1e-8, 0.0, -180.0, 180.0)
}
fn echelle(r: &mut Rng) -> f64 {
    fv(r, 30, false, 0.000_01, 993_000.0, f64::NEG_INFINITY, f64::INFINITY)
}
fn est(r: &mut Rng) -> f64 {
    fv(r, 36, false, 0.001, 0.0, f64::NEG_INFINITY, f64::INFINITY)
}
fn nord(r: &mut Rng) -> f64 {
    fv(r, 35, true, 0.001, 0.0, f64::NEG_INFINITY, f64::INFINITY)
}
fn free(r: &mut Rng, bits: u32, signe: bool, res: f64) -> f64 {
    fv(r, bits, signe, res, 0.0, f64::NEG_INFINITY, f64::INFINITY)
}

/// Fait « le plus souvent valide » : chaque champ a une chance sur `p` d'être tiré au hasard.
fn mostly(r: &mut Rng, valid: f64, gen: impl FnOnce(&mut Rng) -> f64) -> f64 {
    if r.chance(1, 12) {
        gen(r)
    } else {
        valid
    }
}

fn decode_cases<O: Write>(c: &mut Corpus<O>, r: &mut Rng, p: &[u8], all_cuts: bool) {
    let mut payload = p.to_vec();
    if r.chance(1, 4) && !payload.is_empty() {
        let b = r.below(payload.len() as u64 * 8) as usize;
        payload[b / 8] ^= 0x80 >> (b % 8);
    }
    let cuts: Vec<usize> = if all_cuts { (0..=payload.len()).collect() } else { vec![payload.len()] };
    for cut in cuts {
        let pl = &payload[..cut];
        let mut o = W::new();
        res_out(&mut o, &decode_1021(pl), h_out);
        c.case("decode_1021", W::new().x(pl), &o);
        let mut o = W::new();
        res_out(&mut o, &decode_1023(pl), r_out);
        c.case("decode_1023", W::new().x(pl), &o);
        let mut o = W::new();
        res_out(&mut o, &decode_1025(pl), p5_out);
        c.case("decode_1025", W::new().x(pl), &o);
        let mut o = W::new();
        res_out(&mut o, &decode_1026(pl), p6_out);
        c.case("decode_1026", W::new().x(pl), &o);
        let mut o = W::new();
        res_out(&mut o, &decode_1027(pl), p7_out);
        c.case("decode_1027", W::new().x(pl), &o);
        let mut o = W::new();
        match decode_transfo(pl) {
            Ok(TransfoMessage::Helmert(m)) => {
                o.t(0);
                h_out(&mut o, &m);
            }
            Ok(TransfoMessage::Residuals(m)) => {
                o.t(1);
                r_out(&mut o, &m);
            }
            Ok(TransfoMessage::Projection(m)) => {
                o.t(2);
                p5_out(&mut o, &m);
            }
            Ok(TransfoMessage::Lcc2sp(m)) => {
                o.t(3);
                p6_out(&mut o, &m);
            }
            Ok(TransfoMessage::ObliqueMercator(m)) => {
                o.t(4);
                p7_out(&mut o, &m);
            }
            Err(e) => err_out(&mut o, &e),
        }
        c.case("decode_transfo", W::new().x(pl), &o);
    }
}

pub fn all<O: Write>(c: &mut Corpus<O>) {
    let mut r = Rng(12);
    for k in 0..2500 {
        let m = Helmert1021 {
            source_name: if r.chance(1, 4) { name(&mut r) } else { "ITRF2014".into() },
            target_name: if r.chance(1, 4) { name(&mut r) } else { "RGF93 v2b".into() },
            system_id: r.next() as u8,
            utilized_msgs: if r.chance(1, 6) { uint(&mut r, 10, 65535) as u16 } else { r.below(1024) as u16 },
            plate_number: if r.chance(1, 6) { uint(&mut r, 5, 255) as u8 } else { r.below(32) as u8 },
            computation: if r.chance(1, 6) { uint(&mut r, 4, 255) as u8 } else { r.below(16) as u8 },
            height_indicator: if r.chance(1, 6) { uint(&mut r, 2, 255) as u8 } else { r.below(4) as u8 },
            validity_lat_deg: mostly(&mut r, 46.0, |r| fv(r, 19, true, 2.0 * SEC, 0.0, -90.0, 90.0)),
            validity_lon_deg: mostly(&mut r, 2.5, |r| fv(r, 20, true, 2.0 * SEC, 0.0, -180.0, 180.0)),
            validity_dlat_deg: mostly(&mut r, 6.0, |r| free(r, 14, false, 2.0 * SEC)),
            validity_dlon_deg: mostly(&mut r, 0.0, |r| free(r, 14, false, 2.0 * SEC)),
            dx_m: mostly(&mut r, 0.0521, |r| free(r, 23, true, 0.001)),
            dy_m: mostly(&mut r, -0.0493, |r| free(r, 23, true, 0.001)),
            dz_m: mostly(&mut r, -0.0585, |r| free(r, 23, true, 0.001)),
            r1_arcsec: mostly(&mut r, 0.000891, |r| free(r, 32, true, 0.000_02)),
            r2_arcsec: mostly(&mut r, -0.00539, |r| free(r, 32, true, 0.000_02)),
            r3_arcsec: mostly(&mut r, 0.008712, |r| free(r, 32, true, 0.000_02)),
            ds_ppm: mostly(&mut r, -0.00134, |r| free(r, 25, true, 0.000_01)),
            source_a_m: if r.chance(1, 2) { Some(fv(&mut r, 24, false, 0.001, 6_370_000.0, f64::NEG_INFINITY, f64::INFINITY)) } else { None },
            source_b_m: if r.chance(1, 2) { Some(fv(&mut r, 25, false, 0.001, 6_350_000.0, f64::NEG_INFINITY, f64::INFINITY)) } else { None },
            target_a_m: if r.chance(1, 2) { Some(6_378_137.0) } else { None },
            target_b_m: if r.chance(1, 3) { Some(6_356_752.314) } else { None },
            hor_quality: if r.chance(1, 6) { uint(&mut r, 3, 255) as u8 } else { r.below(8) as u8 },
            ver_quality: r.below(9) as u8,
        };
        let mut i = W::new();
        h_out(&mut i, &m);
        let e = encode_1021(&m);
        let mut o = W::new();
        enc_out(&mut o, &e);
        c.case("encode_1021", &i, &o);
        if let Ok(p) = e {
            decode_cases(c, &mut r, &p, k % 40 == 0);
        }
    }
    for k in 0..2500 {
        let mut points = [GridResidual::default(); POINTS_GRILLE];
        for p in points.iter_mut() {
            let (a, b, h) = (r.f64_in(0.0076), r.f64_in(0.0076), r.f64_in(0.255));
            p.dlat_arcsec = mostly(&mut r, a, |r| free(r, 9, true, 0.000_03));
            p.dlon_arcsec = mostly(&mut r, b, |r| free(r, 9, true, 0.000_03));
            p.dh_m = mostly(&mut r, h, |r| free(r, 9, true, 0.001));
        }
        let m = Residuals1023 {
            system_id: r.next() as u8,
            horizontal_shift: r.chance(1, 2),
            vertical_shift: r.chance(1, 2),
            origin_lat_deg: mostly(&mut r, 46.5, |r| fv(r, 21, true, 0.5 * SEC, 0.0, -90.0, 90.0)),
            origin_lon_deg: mostly(&mut r, 2.25, |r| fv(r, 22, true, 0.5 * SEC, 0.0, -180.0, 180.0)),
            spacing_lat_deg: mostly(&mut r, 0.1, |r| free(r, 12, false, 0.5 * SEC)),
            spacing_lon_deg: mostly(&mut r, 0.1, |r| free(r, 12, false, 0.5 * SEC)),
            mean_dlat_arcsec: mostly(&mut r, 0.012, |r| free(r, 8, true, 0.001)),
            mean_dlon_arcsec: mostly(&mut r, -0.05, |r| free(r, 8, true, 0.001)),
            mean_dh_m: mostly(&mut r, 51.23, |r| free(r, 15, true, 0.01)),
            points,
            hor_interp: if r.chance(1, 6) { uint(&mut r, 2, 255) as u8 } else { r.below(4) as u8 },
            ver_interp: r.below(5) as u8,
            hor_quality: r.below(8) as u8,
            ver_quality: if r.chance(1, 6) { uint(&mut r, 3, 255) as u8 } else { r.below(8) as u8 },
            mjd: r.next() as u16,
        };
        let mut i = W::new();
        r_out(&mut i, &m);
        let e = encode_1023(&m);
        let mut o = W::new();
        enc_out(&mut o, &e);
        c.case("encode_1023", &i, &o);
        if let Ok(p) = e {
            decode_cases(c, &mut r, &p, k % 40 == 0);
        }
    }
    for k in 0..2500 {
        let st = r.next() as u8;
        let pt = if r.chance(1, 6) { uint(&mut r, 6, 255) as u8 } else { r.below(64) as u8 };
        let m5 = Projection1025 {
            system_id: st,
            projection_type: pt,
            lat_origin_deg: mostly(&mut r, 46.5, lat),
            lon_origin_deg: mostly(&mut r, 3.0, lon),
            scale_ppm: mostly(&mut r, 999_600.0, echelle),
            false_easting_m: mostly(&mut r, 700_000.0, est),
            false_northing_m: mostly(&mut r, 6_600_000.0, nord),
        };
        let m6 = Lcc2sp1026 {
            system_id: st,
            projection_type: pt,
            lat_false_origin_deg: mostly(&mut r, 46.5, lat),
            lon_false_origin_deg: mostly(&mut r, 3.0, lon),
            lat_sp1_deg: mostly(&mut r, 49.0, lat),
            lat_sp2_deg: mostly(&mut r, 44.0, lat),
            easting_false_origin_m: mostly(&mut r, 700_000.0, est),
            northing_false_origin_m: mostly(&mut r, 6_600_000.0, nord),
        };
        let m7 = ObliqueMercator1027 {
            system_id: st,
            projection_type: pt,
            rectification: r.chance(1, 2),
            lat_center_deg: mostly(&mut r, 4.0, lat),
            lon_center_deg: mostly(&mut r, 115.0, lon),
            azimuth_deg: mostly(&mut r, 53.315820472, |r| fv(r, 35, false, 1.1e-8, 0.0, 0.0, 360.0)),
            diff_arsg_deg: mostly(&mut r, -36.868989694, |r| free(r, 26, true, 1.1e-8)),
            scale_ppm: mostly(&mut r, 999_840.0, echelle),
            easting_center_m: mostly(&mut r, 590_476.87, est),
            northing_center_m: mostly(&mut r, -442_857.65, nord),
        };
        let mut i = W::new();
        p5_out(&mut i, &m5);
        let e = encode_1025(&m5);
        let mut o = W::new();
        enc_out(&mut o, &e);
        c.case("encode_1025", &i, &o);
        if let Ok(p) = e {
            decode_cases(c, &mut r, &p, k % 60 == 0);
        }
        let mut i = W::new();
        p6_out(&mut i, &m6);
        let e = encode_1026(&m6);
        let mut o = W::new();
        enc_out(&mut o, &e);
        c.case("encode_1026", &i, &o);
        if let Ok(p) = e {
            decode_cases(c, &mut r, &p, k % 60 == 1);
        }
        let mut i = W::new();
        p7_out(&mut i, &m7);
        let e = encode_1027(&m7);
        let mut o = W::new();
        enc_out(&mut o, &e);
        c.case("encode_1027", &i, &o);
        if let Ok(p) = e {
            decode_cases(c, &mut r, &p, k % 60 == 2);
        }
    }
    // Charges quelconques et autres types.
    for _ in 0..1500 {
        let n = r.below(130) as usize;
        let mut p = r.bytes(n);
        if p.len() >= 2 && r.chance(3, 4) {
            let t = *r.pick(&[1021u16, 1023, 1025, 1026, 1027, 1022, 1005]);
            p[0] = (t >> 4) as u8;
            p[1] = (p[1] & 0x0F) | ((t & 0x0F) << 4) as u8;
        }
        decode_cases(c, &mut r, &p, false);
    }
}
